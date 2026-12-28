// Flickerless: the live refresh rate of each screen, from the graphics kernel's vsync events.
// See vsync.h.
#include "vsync.h"

#include <windows.h>
#include <evntcons.h>
#include <evntrace.h>
#include <tdh.h>

#include <climits>
#include <map>
#include <vector>

#include "core.h"
#include "util.h"

#ifndef EVENT_FILTER_TYPE_EVENT_ID
#define EVENT_FILTER_TYPE_EVENT_ID 0x80000200
#endif

namespace vsync {
namespace {

// Microsoft-Windows-DxgKrnl
const GUID kDxgKrnl = { 0x802ec45a, 0x1e99, 0x4b83, { 0x99, 0x20, 0x87, 0xc9, 0x82, 0x77, 0xba, 0x9d } };
// VSyncDPC_Info, and VSyncDPCMultiPlane_Info, which newer Windows writes instead
const USHORT kVsyncEvents[] = { 0x0011, 0x0111 };
const wchar_t kSessionName[] = L"Flickerless live refresh rate";

const size_t kKeep = 512;              // refresh times kept per screen (2 s at 240 Hz)
const double kWindowSeconds = 0.5;     // the rate is worked out over this much
const uint64_t kStaleMs = 2000;        // no refresh seen for this long: no rate

struct Screen {
    std::vector<int64_t> times;        // QPC ticks, oldest first
    uint64_t seenAt = 0;               // GetTickCount64 of the newest
};

SRWLOCK g_lock = SRWLOCK_INIT;
std::map<uint32_t, Screen> g_screens;
State g_state = State::Off;
TRACEHANDLE g_session = 0;
TRACEHANDLE g_trace = INVALID_PROCESSTRACE_HANDLE;
HANDLE g_thread = nullptr;
int64_t g_frequency = 0;

#ifdef FLICKERLESS_TEST
// FLICKERLESS_TEST_VSYNC: "denied" (as without permission) or a rate in Hz to report for
// every screen, for the end-to-end test; Wine has no kernel vsync events.
std::wstring TestValue() {
    wchar_t value[32] = L"";
    return GetEnvironmentVariableW(L"FLICKERLESS_TEST_VSYNC", value, 32) ? value : L"";
}
#endif

// The properties block StartTrace and ControlTrace want: the struct, then the session name.
struct Properties {
    EVENT_TRACE_PROPERTIES p;
    wchar_t name[64];
};

void Fill(Properties* props) {
    ZeroMemory(props, sizeof(*props));
    props->p.Wnode.BufferSize = sizeof(*props);
    props->p.Wnode.Flags = WNODE_FLAG_TRACED_GUID;
    props->p.Wnode.ClientContext = 1;          // time stamps in QPC ticks
    props->p.LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
    props->p.BufferSize = 4;                   // KB: small buffers reach us quickly
    props->p.MinimumBuffers = 4;
    props->p.MaximumBuffers = 16;
    props->p.FlushTimer = 1;                   // s
    props->p.LoggerNameOffset = offsetof(Properties, name);
}

void StopSessionNamed() {
    Properties props;
    Fill(&props);
    ControlTraceW(0, kSessionName, &props.p, EVENT_TRACE_CONTROL_STOP);
}

void WINAPI OnEvent(PEVENT_RECORD record) {
    USHORT id = record->EventHeader.EventDescriptor.Id;
    if (id != kVsyncEvents[0] && id != kVsyncEvents[1]) return;
    if (!IsEqualGUID(record->EventHeader.ProviderId, kDxgKrnl)) return;
    uint32_t target = 0;
    PROPERTY_DATA_DESCRIPTOR property = {};
    property.PropertyName = (ULONGLONG)L"VidPnTargetId";
    property.ArrayIndex = ULONG_MAX;
    if (TdhGetProperty(record, 0, nullptr, 1, &property, sizeof(target), (PBYTE)&target) != ERROR_SUCCESS) return;
    int64_t time = record->EventHeader.TimeStamp.QuadPart;
    AcquireSRWLockExclusive(&g_lock);
    Screen& screen = g_screens[target];
    if (screen.times.empty() || time > screen.times.back()) {
        screen.times.push_back(time);
        if (screen.times.size() > kKeep) screen.times.erase(screen.times.begin(), screen.times.begin() + (screen.times.size() - kKeep));
        screen.seenAt = GetTickCount64();
    }
    ReleaseSRWLockExclusive(&g_lock);
}

DWORD WINAPI ReadEvents(LPVOID) {
    ULONG result = ProcessTrace(&g_trace, 1, nullptr, nullptr);   // returns when the session stops
    if (result != ERROR_SUCCESS && result != ERROR_CANCELLED) Log(L"overlay: reading vsync events stopped, code %lu", result);
    return 0;
}

// Asks the graphics kernel for its vsync events only. Windows filters them at the source,
// so the session costs nearly nothing; without the filter (Windows 10 before 1607) every
// DxgKrnl event would come in, so then nothing is enabled at all.
bool EnableVsyncEvents() {
    struct {
        BOOLEAN FilterIn;
        UCHAR Reserved;
        USHORT Count;
        USHORT Events[2];
    } ids = { TRUE, 0, 2, { kVsyncEvents[0], kVsyncEvents[1] } };
    EVENT_FILTER_DESCRIPTOR filter = {};
    filter.Ptr = (ULONGLONG)&ids;
    filter.Size = sizeof(ids);
    filter.Type = EVENT_FILTER_TYPE_EVENT_ID;
    ENABLE_TRACE_PARAMETERS parameters = {};
    parameters.Version = ENABLE_TRACE_PARAMETERS_VERSION_2;
    parameters.EnableFilterDesc = &filter;
    parameters.FilterDescCount = 1;
    ULONG result = EnableTraceEx2(g_session, &kDxgKrnl, EVENT_CONTROL_CODE_ENABLE_PROVIDER, TRACE_LEVEL_VERBOSE, 0, 0, 0, &parameters);
    if (result != ERROR_SUCCESS) Log(L"overlay: the graphics kernel's vsync events could not be switched on, code %lu", result);
    return result == ERROR_SUCCESS;
}

}  // namespace

bool Start() {
    if (g_state == State::Running) return true;
#ifdef FLICKERLESS_TEST
    std::wstring test = TestValue();
    if (test == L"denied") {
        g_state = State::NoPermission;
        Log(L"overlay: Windows refused the vsync event session (code 5): not an administrator or Performance Log User");
        return false;
    }
    if (!test.empty()) {
        g_state = State::Running;
        Log(L"overlay: reading vsync events (test: %ls Hz)", test.c_str());
        return true;
    }
#endif
    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    g_frequency = frequency.QuadPart;
    Properties props;
    Fill(&props);
    ULONG result = StartTraceW(&g_session, kSessionName, &props.p);
    if (result == ERROR_ALREADY_EXISTS) {   // left behind by a crash: take it down and start afresh
        StopSessionNamed();
        Fill(&props);
        result = StartTraceW(&g_session, kSessionName, &props.p);
    }
    if (result == ERROR_ACCESS_DENIED) {
        g_state = State::NoPermission;
        Log(L"overlay: Windows refused the vsync event session (code 5): not an administrator or Performance Log User");
        return false;
    }
    if (result != ERROR_SUCCESS) {
        g_state = State::Failed;
        Log(L"overlay: the vsync event session could not start, code %lu", result);
        return false;
    }
    if (!EnableVsyncEvents()) {
        Stop();
        g_state = State::Failed;
        return false;
    }
    EVENT_TRACE_LOGFILEW logfile = {};
    logfile.LoggerName = (LPWSTR)kSessionName;
    logfile.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD | PROCESS_TRACE_MODE_RAW_TIMESTAMP;
    logfile.EventRecordCallback = OnEvent;
    g_trace = OpenTraceW(&logfile);
    if (g_trace == INVALID_PROCESSTRACE_HANDLE) {
        DWORD error = GetLastError();
        Log(L"overlay: the vsync event session could not be opened, code %lu", error);
        Stop();
        g_state = error == ERROR_ACCESS_DENIED ? State::NoPermission : State::Failed;
        return false;
    }
    g_thread = CreateThread(nullptr, 0, ReadEvents, nullptr, 0, nullptr);
    g_state = State::Running;
    Log(L"overlay: reading vsync events");
    return true;
}

void Stop() {
#ifdef FLICKERLESS_TEST
    if (!TestValue().empty()) {
        g_state = State::Off;
        return;
    }
#endif
    if (g_session) {
        EnableTraceEx2(g_session, &kDxgKrnl, EVENT_CONTROL_CODE_DISABLE_PROVIDER, 0, 0, 0, 0, nullptr);
        Properties props;
        Fill(&props);
        ControlTraceW(g_session, nullptr, &props.p, EVENT_TRACE_CONTROL_STOP);
        g_session = 0;
    }
    if (g_trace != INVALID_PROCESSTRACE_HANDLE) {
        CloseTrace(g_trace);
        g_trace = INVALID_PROCESSTRACE_HANDLE;
    }
    if (g_thread) {
        WaitForSingleObject(g_thread, 3000);
        CloseHandle(g_thread);
        g_thread = nullptr;
    }
    AcquireSRWLockExclusive(&g_lock);
    g_screens.clear();
    ReleaseSRWLockExclusive(&g_lock);
    if (g_state == State::Running) Log(L"overlay: stopped reading vsync events");
    g_state = State::Off;
}

State Current() { return g_state; }

double Hz(uint32_t target) {
#ifdef FLICKERLESS_TEST
    std::wstring test = TestValue();
    if (!test.empty() && test != L"denied") return _wtof(test.c_str());
#endif
    double hz = 0;
    AcquireSRWLockShared(&g_lock);
    auto found = g_screens.find(target);
    if (found != g_screens.end() && !found->second.times.empty() && GetTickCount64() - found->second.seenAt < kStaleMs) {
        const std::vector<int64_t>& times = found->second.times;
        // events come in batches, so the window ends at the newest refresh, not at "now"
        hz = core::RefreshHz(times.data(), times.size(), times.back(), g_frequency, (int64_t)(kWindowSeconds * g_frequency));
    }
    ReleaseSRWLockShared(&g_lock);
    return hz;
}

bool TargetIdFor(const std::wstring& device, uint32_t* target) {
    UINT32 paths = 0, modes = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &paths, &modes) != ERROR_SUCCESS || !paths) return false;
    std::vector<DISPLAYCONFIG_PATH_INFO> path(paths);
    std::vector<DISPLAYCONFIG_MODE_INFO> mode(modes);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &paths, path.data(), &modes, mode.data(), nullptr) != ERROR_SUCCESS) return false;
    for (UINT32 i = 0; i < paths; i++) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source = {};
        source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        source.header.size = sizeof(source);
        source.header.adapterId = path[i].sourceInfo.adapterId;
        source.header.id = path[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS) continue;
        if (lstrcmpiW(source.viewGdiDeviceName, device.c_str()) != 0) continue;
        *target = path[i].targetInfo.id;
        return true;
    }
    return false;
}

}  // namespace vsync
