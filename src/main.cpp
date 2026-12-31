// Flickerless: a tray app that stops the brightness flicker VRR displays (G-SYNC,
// FreeSync) show while the focused program draws at a low or unsteady frame rate.
// Based on VRR De-Flickerer by SnakeTech (Apache License 2.0). Modified for Flickerless
// (LankyFranky89, 2026): new name, a window listing the installed games with an on/off
// switch each (ui.h, games.h), and the fixes not yet tested on real hardware (AMD, frame
// doubling) hidden unless settings.ini has experimental=1.
//
// While a program on the user's list has focus, the display is kept from following it:
//   NVIDIA: a refresh floor on the display. G-SYNC stays on, but the panel's refresh rate
//           cannot drop: not at all for desktop programs, not below a floor that leaves VRR
//           working for games (nvidia.h, core::FloorMode). No blanking, so it is on by default.
//   AMD:    FreeSync switched off on the display (amd.h). The screen may blank at each
//           switch, so the user has to opt in.
// And, opt-in, for games running near 60 fps on NVIDIA: a driver setting that makes frame
// doubling start only at the display's own minimum (lfc.h). Needs administrator rights and
// a driver restart, so it is a choice in the menu with an explanation first.
//
// This file is the app itself: tray icon, menu, hotkey, and following the focus.
#include <windows.h>
#include <shellapi.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <vector>

#include "amd.h"
#include "config.h"
#include "core.h"
#include "flicker_test.h"
#include "gpu.h"
#include "overlay.h"
#include "vsync.h"
#include "lfc.h"
#include "nvidia.h"
#include "ui.h"
#include "update.h"
#include "util.h"

namespace {

const wchar_t* kAppName = L"Flickerless";
const wchar_t* kWindowClass = L"FlickerlessMain";
const wchar_t* kMutexName = L"FlickerlessSingleInstance";

const UINT WM_TRAY = WM_APP + 1;
const UINT WM_FOCUS_EVENT = WM_APP + 2;
const UINT WM_OPEN_WINDOW = WM_APP + 4;  // a second start of the exe asks the running one to show its window
const int kHotkeyId = 1;
// The app sleeps until Windows reports a focus change, an edit to apps.txt (a change
// notification on its folder) or the end of the driver setting's helper. Timers fill the gaps
// (from VRR De-Flickerer 1.2.0):
const UINT_PTR kSafetyTimerId = 1;          // slow and coalescable: anything an event missed, a held floor
const UINT kSafetyTimerMs = 5000;           // still in place, retrying a driver that stopped answering
const UINT_PTR kOverlayTimerId = 4;         // while the overlay shows: its live refresh rate, 4 times a second
const UINT kOverlayEveryMs = 250;
const UINT_PTR kUpdateTimerId = 3;          // looks for a new version: soon after start, then once a day
const UINT kUpdateFirstMs = 20 * 1000, kUpdateEveryMs = 24 * 60 * 60 * 1000;
const UINT_PTR kFollowUpTimerId = 2;        // one-shot, set for the next moment something is due
// While focus moves, Windows can briefly report no or the previous window, so the focus is
// read again this long after a focus change.
const uint64_t kSettleStepsMs[] = { 250, 1000 };
// The NVIDIA driver library stays loaded this long after its last use, so going back and
// forth between programs does not load and start the driver every time.
const uint64_t kNvapiIdleMs = 60000;
// A driver that stopped answering is asked again after this long, twice as long each time.
const uint64_t kRetryFirstMs = 10000;
const uint64_t kRetryLongestMs = 300000;
// While a listed program is on a screen without G-SYNC, that is checked again this often:
// G-SYNC can come on (or the driver finish starting) without Windows announcing it.
const uint64_t kVrrLookMs = 60000;
// The NVIDIA refresh floor is not a mode change, so it can follow the focus closely. The
// short release delay covers the moment Windows reports no window while focus moves.
const uint64_t kFloorEngageDelayMs = 0;
const uint64_t kFloorReleaseDelayMs = 1500;
// Switching FreeSync is a mode change, so quick visits should not cause one.
const uint64_t kAmdEngageDelayMs = 700;
const uint64_t kAmdReleaseDelayMs = 3000;

enum MenuId : UINT {
    ID_TOGGLE_PROGRAM = 100,
    ID_EDIT_LIST,
    ID_NVIDIA_FIX,
    ID_AMD_FIX,
    ID_LFC_FIX,
    ID_AUTOSTART,
    ID_OPEN_LOG,
    ID_EXIT,
    ID_OPEN_WINDOW,
    ID_FLICKER_TEST,
    ID_INSTALL_UPDATE,
    // One block of ids per program in the open menu: a floor mode (its enum value) or removing it.
    ID_PROGRAM_BASE = 1000,
};
const UINT kProgramIdBlock = 8;
const UINT kProgramRemove = 7;

struct App {
    HINSTANCE instance = nullptr;
    HWND window = nullptr;              // hidden owner of the tray icon
    NOTIFYICONDATAW tray = {};
    UINT taskbarCreated = 0;
    bool hotkeyOk = false;

    Config config;

    HWND focusedWindow = nullptr;
    DWORD focusedProcess = 0;
    std::wstring focusedExe;            // focused program, lower-case file name ("" for ourselves)
    std::wstring focusedDevice;         // the monitor it is on, e.g. \\.\DISPLAY1
    std::wstring lastProgram;           // last focused program that is neither us nor the shell
    vsync::State lastVsyncState = vsync::State::Off;   // how the last try to read the live refresh rate went
    std::wstring lastGameDevice;        // the monitor the last listed program was on, for the window's numbers
    bool lastProgramFullscreen = false; // its window covered the whole screen, as a game's does
    std::vector<std::wstring> menuPrograms;   // the programs the open menu's id blocks stand for

    std::vector<gpu::Adapter> gpus;     // the graphics cards in the PC, whatever their drivers can do
    bool nvidiaPresent = false;         // an NVIDIA driver that can hold the refresh floor
    nvidia::Status nvidiaStatus = nvidia::Status::NoDriver;
    int nvidiaDisplays = 0;             // displays an NVIDIA card drives
    int vrrDisplays = 0;                // of those, how many have G-SYNC on
    core::FocusHold floorHold{kFloorEngageDelayMs, kFloorReleaseDelayMs};
    core::Floor wantedFloor;            // the floor of the listed program that last had focus
    std::wstring wantedDevice;          // and the monitor it was on
    core::Floor appliedFloor;           // the floor last put on a display
    std::wstring appliedDevice;         // and that display
    std::vector<nvidia::DisplayInfo> displays;   // the NVIDIA displays, as last surveyed
    nvidia::DisplayInfo bestDisplay = {};        // one with G-SYNC on if there is one, the fastest of those (modeHz 0: none)
    uint64_t retryAt = 0, retryDelay = 0;        // when a driver that does not answer is asked again
    bool amdRetry = false;              // the AMD driver stopped answering: it is asked again later
    HANDLE appsWatch = INVALID_HANDLE_VALUE;     // change notification for the folder of apps.txt
    bool amdPresent = false;            // an AMD driver that can switch FreeSync
    core::FocusHold amdHold{kAmdEngageDelayMs, kAmdReleaseDelayMs};
    bool amdWarned = false;
    bool listedNow = false;             // a listed program (or the test) is in front, on a screen that is worked on
    HWND vrrLookWindow = nullptr;       // the program for which a screen without G-SYNC was last looked at again,
    std::wstring vrrLookDevice;         // that screen,
    uint64_t vrrLookedAt = 0;           // and when
    std::wstring overlayDevice;         // the screen overlayTarget belongs to, "" if not looked up yet
    uint32_t overlayTarget = 0;
    lfc::State lfc;                     // the frame doubling driver setting on the NVIDIA adapters
    bool lfcBusy = false;               // its helper is running (and may be restarting the driver)
    HANDLE lfcProcess = nullptr;        // the running helper; the message loop waits for it
    bool lfcTurningOn = false;          // what the running helper does
    bool balloonReapplies = false;      // a click on the current notification sets the driver setting again

    // the flicker test (flicker_test.h): its window, and what the user chose in it
    HWND testWindow = nullptr;
    bool testFix = true;                // the fix on for the test
    core::FloorMode testMode = core::FloorMode::Steady;

    std::wstring lastStatus;            // what was last written to the log about the focused program
    // updates (update.h)
    update::Release newer;              // a newer release, once a check found one (version "" if none)
    bool updateChecking = false, updateInstalling = false;
    std::wstring updateNote;            // what the last check or install said, for the window

    std::wstring fixFor;                // the program the fix is held for now, as last announced ("" none)
    std::map<std::wstring, ULONGLONG> announcedAt;   // "on:game.exe" / "off:game.exe" -> when, so alt-tabbing
                                                     // does not bring a notification every time
    uint64_t focusEventAt = 0;          // when focus last changed (GetTickCount64), to read it again shortly after
};
App g;

std::wstring HotkeyText() { return core::FormatHotkey(g.config.hotkey); }
// While the driver setting's helper runs the driver may restart, so the floor waits.
bool NvidiaFixOn() { return g.nvidiaPresent && g.config.nvidiaFloor && !g.lfcBusy; }
bool AmdFixOn() { return g.amdPresent && g.config.amdFix; }
// The frame doubling driver setting is in place on every NVIDIA adapter.
bool LfcActive() { return g.lfc.adapters > 0 && g.lfc.fixed == g.lfc.adapters; }

// ---------------------------------------------------------------- tray icon

void SetTip(const std::wstring& fullText) {
    std::wstring text = fullText.substr(0, ARRAYSIZE(g.tray.szTip) - 1);
    if (text == g.tray.szTip) return;
    lstrcpynW(g.tray.szTip, text.c_str(), ARRAYSIZE(g.tray.szTip));
    g.tray.uFlags = NIF_TIP;
    Shell_NotifyIconW(NIM_MODIFY, &g.tray);
}

// What the tray icon shows: idle, working for the program in front (a green dot), or a
// listed program in front that nothing can be done for right now (an orange dot).
enum class TrayState { Idle, Active, Warning };
HICON g_trayIcons[3] = {};
TrayState g_trayState = TrayState::Idle;

// The app's icon with a round dot in its bottom right corner, drawn at the tray's size.
HICON MakeDotIcon(HICON base, int size, COLORREF color) {
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = size;
    info.bmiHeader.biHeight = -size;   // top-down
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    HBITMAP color32 = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screen);
    if (!color32) return nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HGDIOBJ old = SelectObject(dc, color32);
    DrawIconEx(dc, 0, 0, base, size, size, 0, nullptr, DI_NORMAL);
    SelectObject(dc, old);
    DeleteDC(dc);
    GdiFlush();
    uint8_t* px = (uint8_t*)bits;   // BGRA, premultiplied after DrawIconEx
    double radius = size * 0.23, ring = std::max(1.0, size / 16.0);
    double cx = size - radius - ring - 0.5, cy = cx;
    double cr = GetRValue(color), cg = GetGValue(color), cb = GetBValue(color);
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            uint8_t* p = px + (y * size + x) * 4;
            double a = p[3];
            double b = p[0], g2 = p[1], r2 = p[2];
            if (a > 0) { b = b * 255 / a; g2 = g2 * 255 / a; r2 = r2 * 255 / a; }   // straight alpha, as icons want
            double d = std::hypot(x + 0.5 - cx, y + 0.5 - cy);
            // a dark ring keeps the dot visible on any taskbar colour, then the coloured dot
            double ringCover = std::clamp(radius + ring + 0.5 - d, 0.0, 1.0);
            double dotCover = std::clamp(radius + 0.5 - d, 0.0, 1.0);
            auto over = [&](double sr, double sg, double sb, double cover) {
                if (cover <= 0) return;
                double na = cover * 255 + a * (1 - cover);
                if (na > 0) {
                    r2 = (sr * cover * 255 + r2 * a * (1 - cover)) / na;
                    g2 = (sg * cover * 255 + g2 * a * (1 - cover)) / na;
                    b = (sb * cover * 255 + b * a * (1 - cover)) / na;
                }
                a = na;
            };
            over(24, 24, 24, ringCover);
            over(cr, cg, cb, dotCover);
            p[0] = (uint8_t)std::lround(b); p[1] = (uint8_t)std::lround(g2); p[2] = (uint8_t)std::lround(r2); p[3] = (uint8_t)std::lround(a);
        }
    std::vector<uint8_t> zeros(((size + 15) / 16) * 2 * size, 0);
    HBITMAP mask = CreateBitmap(size, size, 1, 1, zeros.data());
    ICONINFO icon = { TRUE, 0, 0, mask, color32 };
    HICON result = CreateIconIndirect(&icon);
    DeleteObject(mask);
    DeleteObject(color32);
    return result;
}

void SetTrayState(TrayState state) {
    HICON icon = g_trayIcons[(int)state] ? g_trayIcons[(int)state] : g_trayIcons[0];
    if (state == g_trayState || !icon) return;
    g_trayState = state;
    g.tray.hIcon = icon;
    g.tray.uFlags = NIF_ICON;
    Shell_NotifyIconW(NIM_MODIFY, &g.tray);
    Log(L"tray icon: %ls", state == TrayState::Active ? L"working (green dot)" : state == TrayState::Warning ? L"cannot work now (orange dot)" : L"idle");
}

void AddTrayIcon() {
    g.tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    Shell_NotifyIconW(NIM_ADD, &g.tray);
}

// A notification from the tray icon.
void Notify(const std::wstring& text, bool warning = false) {
    Log(L"notify: %ls", text.c_str());
    g.balloonReapplies = false;
    g.tray.uFlags = NIF_INFO;
    lstrcpynW(g.tray.szInfo, text.c_str(), ARRAYSIZE(g.tray.szInfo));
    lstrcpynW(g.tray.szInfoTitle, kAppName, ARRAYSIZE(g.tray.szInfoTitle));
    g.tray.dwInfoFlags = warning ? NIIF_WARNING : NIIF_INFO;
    Shell_NotifyIconW(NIM_MODIFY, &g.tray);
}

void ShowDialog(const std::wstring& text) {
    Log(L"dialog: %ls", text.c_str());
    MessageBoxW(nullptr, text.c_str(), kAppName, MB_OK | MB_SETFOREGROUND | MB_ICONINFORMATION);
}

// A question with Yes and No. FLICKERLESS_TEST_ANSWER (yes or no) answers it without
// showing it, for the end-to-end test (the test build only).
bool AskYesNo(const std::wstring& text, bool warning = false) {
    Log(L"question: %ls", text.c_str());
    bool yes;
#ifdef FLICKERLESS_TEST
    wchar_t test[8] = L"";
    if (GetEnvironmentVariableW(L"FLICKERLESS_TEST_ANSWER", test, 8) && test[0]) yes = test[0] == L'y';
    else
#endif
    yes = MessageBoxW(nullptr, text.c_str(), kAppName, MB_YESNO | MB_SETFOREGROUND | (warning ? MB_ICONWARNING : MB_ICONQUESTION)) == IDYES;
    Log(L"answer: %ls", yes ? L"yes" : L"no");
    return yes;
}

// ---------------------------------------------------------------- focus tracking

// Windows' own surfaces: never worth listing, and focusing them should not count as
// "the program the user was just in".
bool IsShellProcess(const std::wstring& exe) {
    static const wchar_t* kShell[] = { L"explorer.exe", L"shellexperiencehost.exe", L"searchhost.exe", L"searchapp.exe",
                                       L"startmenuexperiencehost.exe", L"textinputhost.exe", L"lockapp.exe",
                                       L"applicationframehost.exe" };   // a Store app's frame whose app was not found
    for (const wchar_t* name : kShell)
        if (exe == name) return true;
    return false;
}

// True for a window that fills its whole screen without being a maximised ordinary window:
// how games run, fullscreen or borderless.
bool LooksLikeGame(HWND window) {
    RECT area;
    MONITORINFO monitor = {};
    monitor.cbSize = sizeof(monitor);
    if (!window || IsZoomed(window) || !GetWindowRect(window, &area)) return false;
    if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) return false;
    const RECT& screen = monitor.rcMonitor;
    return area.left <= screen.left && area.top <= screen.top && area.right >= screen.right && area.bottom >= screen.bottom;
}

uint64_t NvapiIdleMs() {
#ifdef FLICKERLESS_TEST
    wchar_t test[16] = L"";
    if (GetEnvironmentVariableW(L"FLICKERLESS_TEST_NVAPI_IDLE_MS", test, 16) && test[0]) return (uint64_t)_wtoi(test);
#endif
    return kNvapiIdleMs;
}

void ReadFocus() {
    HWND window = GetForegroundWindow();
    DWORD pid = 0;
    if (window) GetWindowThreadProcessId(window, &pid);
    g.focusedDevice = MonitorDevice(window);   // every time: the window may have been moved to another monitor
    // Same window of the same process: the program has not changed, no need to look it up
    // again, also when it could not be read. Only a Store app's frame is looked at again
    // until the app inside it shows up.
    if (window == g.focusedWindow && pid == g.focusedProcess && g.focusedExe != L"applicationframehost.exe") return;
    g.focusedWindow = window;
    g.focusedProcess = pid;
    g.focusedExe = pid == GetCurrentProcessId() ? L"" : Lower(core::BaseName(WindowExePath(window)));
    if (!g.focusedExe.empty() && !IsShellProcess(g.focusedExe)) {
        g.lastProgram = g.focusedExe;
        g.lastProgramFullscreen = LooksLikeGame(window);
    }
}

void ScheduleDriverRetry() {
    g.retryDelay = g.retryDelay ? std::min(g.retryDelay * 2, kRetryLongestMs) : kRetryFirstMs;
    g.retryAt = GetTickCount64() + g.retryDelay;
}

// ---------------------------------------------------------------- NVIDIA: refresh floor

// Takes the refresh floor off every display we still owe it to.
void NvidiaRelease() {
    auto& owed = g.config.nvidiaFloorDisplays;
    if (owed.empty() || !g.nvidiaPresent) return;
    int error = 0;
    int restored = nvidia::FloorOff(&owed, &g.config.nvidiaOwnIntervals, &error);
    Log(L"nvidia: refresh floor off for %d display(s), %d still owed, code %d", restored, (int)owed.size(), error);
    g.config.SaveSettings();
    if (restored < 0 || error)
        Notify(L"The NVIDIA driver did not take the refresh floor back (see the log). Flickerless tries again when the displays change.", true);
}

// Puts the floor the focused program wants on the display it is on, or changes the one held.
void NvidiaEngage() {
    g.appliedFloor = g.wantedFloor;
    g.appliedDevice = g.wantedDevice;
    int error = 0;
    int count = nvidia::FloorOn(g.appliedFloor, g.appliedDevice, &g.config.nvidiaFloorDisplays, &g.config.nvidiaOwnIntervals, &error);
    g.config.SaveSettings();   // on disk before anything else, so a crash cannot strand the floor
    Log(L"nvidia: refresh floor on for %d display(s) (%ls), code %d", count, g.appliedDevice.empty() ? L"all" : g.appliedDevice.c_str(),
        error);
    if (count < 0) {
        g.nvidiaPresent = false;
        g.nvidiaStatus = nvidia::Status::NotAnswering;
        g.floorHold.Reset();
        ScheduleDriverRetry();
        Notify(L"The NVIDIA driver stopped answering, so flicker reduction is paused. Flickerless asks it again every few seconds "
               L"to minutes, and when the driver restarts.", true);
    }
}

// While the floor is held: puts it back if the driver dropped it or the display changed mode.
void NvidiaKeep() {
    if (g.nvidiaPresent && g.floorHold.Engaged() && !g.config.nvidiaFloorDisplays.empty())
        nvidia::FloorKeep(g.appliedFloor, g.config.nvidiaOwnIntervals);
}

// Looks at the displays: for the log, and for the numbers the window shows.
void SurveyDisplays() {
    g.displays.clear();
    g.bestDisplay = {};
    g.nvidiaDisplays = g.vrrDisplays = 0;
    if (!g.nvidiaPresent) return;
    core::Pairs before = g.config.nvidiaOwnIntervals;
    g.displays = nvidia::Survey(&g.config.nvidiaOwnIntervals, g.config.nvidiaFloorDisplays);
    for (const nvidia::DisplayInfo& display : g.displays) {
        g.nvidiaDisplays++;
        if (display.vrr) g.vrrDisplays++;
        const nvidia::DisplayInfo& best = g.bestDisplay;
        bool better = !best.modeHz || (display.vrr && !best.vrr) || (display.vrr == best.vrr && display.modeHz > best.modeHz);
        if (better) g.bestDisplay = display;
    }
    if (g.config.nvidiaOwnIntervals != before) g.config.SaveSettings();
    g.config.displayMinHz = g.bestDisplay.ownMinHz;
    g.config.displayMaxHz = g.bestDisplay.modeHz;
    if (!g.nvidiaDisplays) Log(L"nvidia: no display is connected to an NVIDIA card");
    else if (!g.vrrDisplays) Log(L"nvidia: no display is in G-SYNC mode");
}

// The NVIDIA display on that monitor, null if it is none of them.
const nvidia::DisplayInfo* FindDisplay(const std::wstring& device) {
    for (const nvidia::DisplayInfo& display : g.displays)
        if (!device.empty() && lstrcmpiW(display.device.c_str(), device.c_str()) == 0) return &display;
    return nullptr;
}

// The same, or the best one if it is none of them.
const nvidia::DisplayInfo& DisplayOn(const std::wstring& device) {
    const nvidia::DisplayInfo* display = FindDisplay(device);
    return display ? *display : g.bestDisplay;
}

// The name to show for a program: the game's, or its exe's if it is no game found.
std::wstring NameOrExe(const std::wstring& exe) {
    std::wstring name = ui::NameFor(exe);
    return name.empty() ? exe : name;
}

std::wstring FloorShortText(const core::Floor& floor);

bool OverlayOnFor(const std::wstring& exe) {
    const auto& exes = g.config.overlayExes;
    return !exe.empty() && std::find(exes.begin(), exes.end(), exe) != exes.end();
}

// The overlay: shown while a program it is switched on for is in front, also one whose fix is
// off, with that screen's live refresh rate and whether flicker is reduced. The vsync events
// are only read while it shows.
void UpdateOverlay(bool show) {
    show = show && !g.focusedDevice.empty();
    if (!show) {
        if (overlay::Visible()) {
            overlay::Hide();
            KillTimer(g.window, kOverlayTimerId);
        }
        if (vsync::Current() == vsync::State::Running) vsync::Stop();
        return;
    }
    if (vsync::Current() == vsync::State::Off) {
        vsync::Start();
        g.lastVsyncState = vsync::Current();
        if (g.lastVsyncState != vsync::State::Running) ui::Refresh();   // Settings says why
    }
    // the same state as the tray icon, which Windows may hide, with the setting in use
    overlay::Dot dot = overlay::Dot::None;
    std::wstring text, note;
    if (g_trayState == TrayState::Active) {
        dot = overlay::Dot::Green;
        if (g.floorHold.Engaged()) note = FloorShortText(g.appliedFloor);
    } else if (g_trayState == TrayState::Warning) {
        dot = overlay::Dot::Orange;
        note = L"not reducing flicker";
    } else if (!g.listedNow) {
        note = L"flicker reduction off";
    }
    switch (vsync::Current()) {
    case vsync::State::Running: {
        if (g.overlayDevice != g.focusedDevice)
            g.overlayDevice = DisplayTarget(g.focusedDevice, &g.overlayTarget, nullptr) ? g.focusedDevice : L"";
        text = core::HzText(g.overlayDevice.empty() ? 0 : vsync::Hz(g.overlayTarget));
        break;
    }
    case vsync::State::NoPermission:
        text = L"-- Hz";
        note += (note.empty() ? L"" : L" \x00B7 ") + std::wstring(L"no permission for Hz: see Settings");
        break;
    default:
        text = L"-- Hz";
        note += (note.empty() ? L"" : L" \x00B7 ") + std::wstring(L"Hz unavailable");
        break;
    }
    bool was = overlay::Visible();
    overlay::Show(g.focusedDevice, text, note, dot);
    if (!was) SetTimer(g.window, kOverlayTimerId, kOverlayEveryMs, nullptr);
}

// Whether the screen with that Windows name cannot do G-SYNC (a TV, a plain monitor, a screen
// on another graphics card): Flickerless leaves programs on it alone. Not known yet (no NVIDIA
// driver answering, no displays surveyed): false, so nothing changes until it is.
bool ScreenWithoutVrr(const std::wstring& device) {
    if (!g.nvidiaPresent || g.displays.empty() || device.empty()) return false;
    const nvidia::DisplayInfo* display = FindDisplay(device);
    return !display || !display->vrr;   // null: not on the NVIDIA card at all
}

// Whether the user switched flicker reduction off for the screen with that Windows name.
bool ScreenIdOff(uint64_t id) {
    return std::find(g.config.screensOff.begin(), g.config.screensOff.end(), id) != g.config.screensOff.end();
}
bool ScreenOff(const std::wstring& device) {
    const nvidia::DisplayInfo* display = FindDisplay(device);
    return display && ScreenIdOff(display->id);
}

// Looks at the displays again when a listed program comes to the front on a screen that had no
// G-SYNC, and every kVrrLookMs while it stays there: what was read at the start or at the last
// display change may be out of date, and would keep the program left alone for good.
void LookAgainForVrr(bool wanted) {
    if (!wanted || !NvidiaFixOn() || !ScreenWithoutVrr(g.focusedDevice)) {
        g.vrrLookWindow = nullptr;
        return;
    }
    uint64_t now = GetTickCount64();
    if (g.vrrLookWindow == g.focusedWindow && g.vrrLookDevice == g.focusedDevice && now - g.vrrLookedAt < kVrrLookMs) return;
    g.vrrLookWindow = g.focusedWindow;
    g.vrrLookDevice = g.focusedDevice;
    g.vrrLookedAt = now;
    SurveyDisplays();
    ui::Refresh();
}

// The display the window's numbers are worked out for: the one the last listed program (a
// game, mostly) was on, else the best one (G-SYNC on, the highest refresh rate). Not simply
// the last program's: a browser or chat on a second screen or the TV would show that one.
// The floor itself goes on the display of the program in front (UpdateState).
// Only a G-SYNC screen: Flickerless does nothing on the others, so their numbers would mislead.
const nvidia::DisplayInfo& PanelDisplay() {
    const nvidia::DisplayInfo& last = DisplayOn(g.lastGameDevice);
    return last.vrr || !g.bestDisplay.vrr ? last : g.bestDisplay;
}

// Whether the per-program floor choices can be offered: an NVIDIA display to work them out for.
bool FloorChoices() { return g.nvidiaPresent && PanelDisplay().modeHz != 0; }

unsigned FloorHzOn(const nvidia::DisplayInfo& display, const core::Floor& floor) {
    return core::FloorHz(floor, display.modeHz, display.ownMinHz);
}
unsigned FloorHzHere(const core::Floor& floor) { return FloorHzOn(PanelDisplay(), floor); }

// False for a floor that changes nothing here because the display does not go lower anyway.
bool FloorUseful(core::FloorMode mode) { return FloorHzHere({ mode, 0 }) > PanelDisplay().ownMinHz; }

// "steady 165 Hz" or "never below 82 Hz"
std::wstring FloorShortText(const core::Floor& floor) {
    return (floor.mode == core::FloorMode::Steady ? L"steady " : L"never below ") + std::to_wstring(FloorHzHere(floor)) + L" Hz";
}

// Above half the full rate, a frame rate between half the full rate and the floor has no
// multiple left in the range the display may use, so it is paced as without VRR.
std::wstring Uneven(const core::Floor& floor) {
    unsigned floorHz = FloorHzHere(floor), modeHz = PanelDisplay().modeHz;
    if (core::FloorKeepsVrr(floorHz, modeHz)) return L"";
    return L"; from " + std::to_wstring(modeHz / 2) + L" to " + std::to_wstring(floorHz) + L" fps games may stutter";
}

// The same with what it means for the user, for the menu.
std::wstring FloorMenuText(const core::Floor& floor) {
    std::wstring hz = std::to_wstring(FloorHzHere(floor));
    switch (floor.mode) {
    case core::FloorMode::Steady: return L"Steady " + hz + L" Hz: no flicker, no VRR (best for desktop programs)";
    case core::FloorMode::Game:
        if (LfcActive()) return L"Never below " + hz + L" Hz: VRR keeps working (for games that still flicker, e.g. on loading screens)";
        return L"Never below " + hz + L" Hz: VRR keeps working (best for games)";
    case core::FloorMode::Strong: return L"Never below " + hz + L" Hz: less flicker, VRR only above " + hz + L" fps" + Uneven(floor);
    case core::FloorMode::Custom: return L"Never below " + hz + L" Hz (set by hand in the program list)" + Uneven(floor);
    }
    return L"";
}

void SetNvidiaFix(bool enabled) {
    g.config.nvidiaFloor = enabled;
    g.config.SaveSettings();
    if (!enabled) {
        g.floorHold.Reset();
        NvidiaRelease();
    }
    ui::Refresh();
}

// ---------------------------------------------------------------- AMD: FreeSync switch

// Gives FreeSync back to every display we still owe it to.
void AmdRelease() {
    auto& owed = g.config.amdOffDisplays;
    if (owed.empty() || !g.amdPresent) return;
    int count = (int)owed.size(), error = 0;
    int restored = AmdFreeSyncOn(owed.data(), &count, &error);
    Log(L"amd: FreeSync back on for %d display(s), %d still owed, code %d", restored, restored < 0 ? (int)owed.size() : count, error);
    if (restored >= 0) owed.resize(count);
    g.config.SaveSettings();
    if (restored < 0 || error) Notify(L"FreeSync could not be switched back on. Please check AMD Software > Gaming > Display.", true);
}

void AmdEngage() {
    unsigned long long ids[16];
    int error = 0;
    int count = AmdFreeSyncOff(ids, ARRAYSIZE(ids), &error);
    Log(L"amd: FreeSync off for %d display(s), code %d", count, error);
    if (count < 0) {
        g.amdPresent = false;
        g.amdRetry = true;
        g.amdHold.Reset();
        AmdShutdown();   // started afresh when it is asked again
        ScheduleDriverRetry();
        Notify(L"The AMD driver stopped answering, so flicker reduction is paused until it answers again.", true);
        return;
    }
    auto& owed = g.config.amdOffDisplays;
    for (int i = 0; i < count; i++)
        if (std::find(owed.begin(), owed.end(), ids[i]) == owed.end()) owed.push_back(ids[i]);
    g.config.SaveSettings();   // on disk before anything else, so a crash cannot strand FreeSync off
    if (error && !g.amdWarned) {
        g.amdWarned = true;
        Notify(L"The AMD driver refused to switch FreeSync off (code " + std::to_wstring(error) + L").", true);
    }
}

void SetAmdFix(bool enabled) {
    g.config.amdFix = enabled;
    g.config.SaveSettings();
    if (enabled) {
        Notify(L"FreeSync now switches off while a listed program has focus and back on a few seconds after. "
               L"The screen may blank briefly at each switch.");
    } else {
        g.amdHold.Reset();
        AmdRelease();
        AmdShutdown();   // the driver library is only kept loaded while the fix is in use
    }
}

// ---------------------------------------------------------------- which drivers can be used

// Finds out which drivers can reduce flicker. At start everything is asked and logged. Later, on
// a display change (which is what installing, updating or restarting a graphics driver looks
// like), only a driver that was not usable is asked again. True if that changed anything.
bool ProbeDrivers(bool atStart) {
    bool hadNvidia = g.nvidiaPresent, hadAmd = g.amdPresent, amdWasStuck = g.amdRetry;
    bool wantAmd = g.config.experimental;   // the FreeSync switch is not yet tested on real hardware
    nvidia::Status nvidiaBefore = g.nvidiaStatus;
    if (!atStart && hadNvidia && (hadAmd || !wantAmd)) return false;
    g.gpus = gpu::List();
    if (!hadNvidia) {
        g.nvidiaStatus = nvidia::Probe();
        g.nvidiaPresent = g.nvidiaStatus == nvidia::Status::Ready;
    }
    if (!hadAmd && wantAmd) {
        AmdShutdown();   // asks afresh
        g.amdPresent = AmdAvailable() != 0;
        if (!AmdFixOn()) AmdShutdown();   // the driver library is only kept loaded while the fix is in use
        if (g.amdPresent) g.amdRetry = false;
    }
    // A driver that is there but does not answer is asked again later; one that is not there
    // only shows up with a display change (which installing a driver brings).
    bool waiting = (!g.nvidiaPresent && g.nvidiaStatus == nvidia::Status::NotAnswering) || (!g.amdPresent && g.amdRetry);
    if (!waiting) g.retryAt = g.retryDelay = 0;
    else if (!g.retryAt) ScheduleDriverRetry();
    if (atStart) {
        for (const gpu::Adapter& adapter : g.gpus)
            Log(L"graphics card: %ls (%ls, driver %ls, %ls)", adapter.name.empty() ? L"?" : adapter.name.c_str(), gpu::VendorName(adapter.vendor),
                adapter.driverVersion.empty() ? L"unknown" : adapter.driverVersion.c_str(),
                adapter.disabled ? L"disabled" : adapter.drivesDisplay ? L"drives a display" : L"no display connected");
        if (g.gpus.empty()) Log(L"graphics card: none found");
        if (g.nvidiaStatus == nvidia::Status::TooOld) Log(L"nvidia: the driver is too old for the refresh floor; an update is needed");
        if (g.nvidiaStatus == nvidia::Status::NotAnswering) Log(L"nvidia: the driver does not answer yet; it is asked again shortly");
        return false;
    }
    if (g.nvidiaPresent == hadNvidia && g.amdPresent == hadAmd) return false;
    Log(L"drivers changed: nvidia %d, amd %d", g.nvidiaPresent, g.amdPresent);
    if (g.nvidiaPresent && !hadNvidia) {
        Log(L"nvidia: the driver answers%ls", nvidiaBefore == nvidia::Status::NotAnswering ? L" again" : L"");
        Notify(L"The NVIDIA driver is ready: the games you switched on get their flicker reduced again.");
    } else if (g.amdPresent && !hadAmd) {
        Notify(amdWasStuck && g.config.amdFix ? L"The AMD driver answers again: listed programs get their flicker reduced again."
                                              : L"An AMD driver was found. Switch the AMD fix on in the tray menu.");
    }
    return true;
}

// ---------------------------------------------------------------- deciding what to do

void DriveHold(core::FocusHold& hold, bool listedFocused, void (*engage)(), void (*release)()) {
    switch (hold.Update(listedFocused, GetTickCount64())) {
    case core::FocusHold::Engage: engage(); break;
    case core::FocusHold::Release: release(); break;
    case core::FocusHold::None: break;
    }
}

// What is being done for the focused program, for the tooltip and the log.
std::wstring StatusText(const std::wstring& exe, bool listed) {
    if (!listed) return L"Idle";
    bool floorHeld = g.floorHold.Engaged() && !g.config.nvidiaFloorDisplays.empty();
    bool freeSyncOff = g.amdHold.Engaged() && !g.config.amdOffDisplays.empty();
    std::wstring floor = g.appliedFloor.mode == core::FloorMode::Steady
                             ? L"refresh rate held steady"
                             : L"refresh rate kept at " + std::to_wstring(FloorHzOn(DisplayOn(g.appliedDevice), g.appliedFloor)) + L" Hz or more";
    if (floorHeld && freeSyncOff) return exe + L": " + floor + L", FreeSync held off";
    if (floorHeld) return exe + L": " + floor;
    if (freeSyncOff) return exe + L": FreeSync held off";
    if (AmdFixOn() && g.amdHold.Pending()) return exe + L": FreeSync about to be switched off";
    if (!g.nvidiaPresent && !g.amdPresent) return exe + L": listed, but no NVIDIA or AMD driver was found";
    if (!NvidiaFixOn() && !AmdFixOn()) return exe + L": listed, but the fix is switched off";
    if (NvidiaFixOn() && !AmdFixOn() && !g.nvidiaDisplays) return exe + L": listed, but no display is connected to the NVIDIA card";
    return exe + L": listed, but no display is in VRR mode";
}

void UpdateTestStatus(bool testing);
void UpdateOverlay(bool show);
void AnnounceFix(const std::wstring& exe, bool held);

// The next moment something is due without a focus change: an engage or release delay
// running out, or a second look at a focus that is still settling. 0 if nothing is.
uint64_t NextDue(uint64_t now) {
    uint64_t due = 0;
    auto sooner = [&](uint64_t at) { if (!due || at < due) due = at; };
    if (NvidiaFixOn() && g.floorHold.Pending()) sooner(now + g.floorHold.DueInMs(now));
    if (AmdFixOn() && g.amdHold.Pending()) sooner(now + g.amdHold.DueInMs(now));
    for (uint64_t step : kSettleStepsMs)
        if (g.focusEventAt && g.focusEventAt + step > now) { sooner(g.focusEventAt + step); break; }
    return due;
}

void UpdateState() {
    ReadFocus();
    const core::App* app = g.config.FindApp(g.focusedExe);
    // the flicker test in front, with its fix on, counts as a listed program with its own floor
    bool testing = g.testWindow && g.focusedWindow == g.testWindow;
    bool overlay = OverlayOnFor(g.focusedExe);
    LookAgainForVrr(app || testing || overlay);
    // a screen switched off in the Monitors tab: nothing is done for what is on it
    bool screenOff = (app || testing || overlay) && ScreenOff(g.focusedDevice);
    // and only screens with G-SYNC are worked on
    bool noVrrScreen = (app || testing || overlay) && !screenOff && !AmdFixOn() && ScreenWithoutVrr(g.focusedDevice);
    screenOff = screenOff || noVrrScreen;
    bool listed = (app != nullptr || (testing && g.testFix)) && !screenOff;
    g.listedNow = listed;
    if (NvidiaFixOn()) {
        if (app) g.wantedFloor = app->floor;
        else if (testing && g.testFix) g.wantedFloor = { g.testMode, 0 };
        if (listed) g.wantedDevice = g.focusedDevice;
        if (app && !ScreenWithoutVrr(g.focusedDevice)) g.lastGameDevice = g.focusedDevice;
        DriveHold(g.floorHold, listed, NvidiaEngage, NvidiaRelease);
        // focus went straight to a program with another floor or on another monitor, or its
        // floor was changed in the window
        if (listed && g.floorHold.Engaged() && (g.wantedFloor != g.appliedFloor || g.wantedDevice != g.appliedDevice)) NvidiaEngage();
    }
    if (AmdFixOn()) DriveHold(g.amdHold, listed, AmdEngage, AmdRelease);

    std::wstring status = StatusText(testing ? L"flicker test" : g.focusedExe, listed);
    if (screenOff && (app || testing))
        status = (testing ? std::wstring(L"flicker test") : g.focusedExe) +
                 (noVrrScreen ? L": listed, but its screen has no G-SYNC, so it is left alone"
                              : L": listed, but its screen is switched off in Monitors");
    if (testing && !g.testFix) status = L"flicker test: fix off, VRR follows the frame rate";
    if (g.testWindow) UpdateTestStatus(testing);
    AnnounceFix(g.focusedExe, app && g.floorHold.Engaged() && !g.config.nvidiaFloorDisplays.empty());
    // The tray icon and its tooltip: working (with the game's name), or why it cannot.
    bool working = listed && ((g.floorHold.Engaged() && !g.config.nvidiaFloorDisplays.empty()) ||
                              (g.amdHold.Engaged() && !g.config.amdOffDisplays.empty()));
    bool settling = listed && ((NvidiaFixOn() && g.floorHold.Pending()) || (AmdFixOn() && g.amdHold.Pending()));
    std::wstring tip = status;
    if (working && app) {
        tip = L"Reducing flicker: " + NameOrExe(g.focusedExe) +
              (g.floorHold.Engaged() ? L" (" + FloorShortText(g.appliedFloor) + L")" : L"");
    }
    SetTrayState(working ? TrayState::Active : listed && !settling ? TrayState::Warning : TrayState::Idle);
    SetTip(std::wstring(kAppName) + L"\n" + tip);
    UpdateOverlay(overlay && !screenOff);
    if (status != g.lastStatus) {   // one log line per change, to see afterwards what was done when
        g.lastStatus = status;
        Log(L"focus: %ls", status.c_str());
        ui::Refresh();   // the Monitors tab says what is done on each screen
    }

    // One timer, set for exactly the next moment something is due, rather than one that
    // keeps firing while anything is.
    uint64_t now = GetTickCount64();
    uint64_t due = NextDue(now);
    if (due) SetTimer(g.window, kFollowUpTimerId, (UINT)std::max<uint64_t>(due - now, USER_TIMER_MINIMUM), nullptr);
    else KillTimer(g.window, kFollowUpTimerId);
    nvidia::UnloadIfIdle(NvapiIdleMs());
}

// A short notification when the fix starts or stops for a program (Settings: notifyFix).
// Not for the flicker test, which shows it itself, and not again for the same program
// within a minute.
void AnnounceFix(const std::wstring& exe, bool held) {
    std::wstring now = held ? exe : L"";
    if (now == g.fixFor) return;
    std::wstring was = g.fixFor;
    g.fixFor = now;
    if (!g.config.notifyFix) return;
    std::wstring who = held ? exe : was;
    if (who.empty()) return;
    std::wstring name = NameOrExe(who);
    ULONGLONG tick = GetTickCount64();
    std::wstring key = (held ? L"on:" : L"off:") + who;
    auto last = g.announcedAt.find(key);
    if (last != g.announcedAt.end() && tick - last->second < 60000) return;
    g.announcedAt[key] = tick;
    if (held) Notify(L"Fix on for " + name + L": " + FloorShortText(g.appliedFloor) + L".");
    else Notify(L"Fix off: " + name + L" no longer has focus.");
}

// What the flicker test shows about what the app does for it.
void UpdateTestStatus(bool testing) {
    std::wstring fix, floor, driver;
    bool held = g.floorHold.Engaged() && !g.config.nvidiaFloorDisplays.empty();
    if (!testing) fix = L"the test window does not have focus";
    else if (!g.nvidiaPresent) fix = L"no NVIDIA graphics driver was found, so nothing can be fixed";
    else if (!g.config.nvidiaFloor) fix = L"the fix is switched off in Settings, so it stays off here too";
    else if (!g.testFix) fix = held ? L"taking the refresh floor off..." : L"refresh floor off: VRR follows the frame rate, so the panel may flicker";
    else if (ScreenWithoutVrr(g.focusedDevice)) fix = L"this screen has no G-SYNC: move the mouse to your G-SYNC screen and start the test again";
    else if (held) fix = L"refresh floor on: " + FloorShortText(g.appliedFloor) + L" while the test has focus";
    else if (g.floorHold.Pending()) fix = L"putting the refresh floor on...";
    else fix = L"no display is in G-SYNC mode, so there is nothing to hold (is G-SYNC switched on?)";
    if (::FloorChoices() && g.testFix) floor = L"Floor: " + FloorShortText({ g.testMode, 0 });
    if (PanelDisplay().modeHz)
        driver = L"Display: " + std::to_wstring(PanelDisplay().modeHz) + L" Hz" +
                 (PanelDisplay().ownMinHz ? L", goes down to " + std::to_wstring(PanelDisplay().ownMinHz) + L" Hz by itself" : L"") +
                 (PanelDisplay().vrr ? L", G-SYNC on" : L", G-SYNC looks off");
    flicker_test::SetStatus(fix, floor, driver);
}

void StartFlickerTest() {
    if (!g.nvidiaPresent) Log(L"flicker test: starting without an NVIDIA driver; it can show flicker but not fix it");
    flicker_test::Start(g.instance, g.window);
}

// A message from the flicker test's thread.
void OnFlickerTest(WPARAM code, LPARAM value) {
    switch (code) {
    case flicker_test::kStarted:
        g.testWindow = (HWND)value;
        g.testFix = true;
        g.testMode = core::FloorMode::Steady;
        break;
    case flicker_test::kEnded: g.testWindow = nullptr; break;
    case flicker_test::kFix: g.testFix = value != 0; break;
    case flicker_test::kNextFloor: {
        // steady, then each floor that changes something on this display, then steady again
        core::FloorMode order[] = { core::FloorMode::Steady, core::FloorMode::Game, core::FloorMode::Strong };
        int at = 0;
        for (int i = 0; i < 3; i++)
            if (order[i] == g.testMode) at = i;
        for (int step = 1; step <= 3; step++) {
            core::FloorMode next = order[(at + step) % 3];
            if (next == core::FloorMode::Steady || (::FloorChoices() && FloorUseful(next))) { g.testMode = next; break; }
        }
        Log(L"flicker test: floor %ls", FloorShortText({ g.testMode, 0 }).c_str());
        break;
    }
    }
    g.focusEventAt = GetTickCount64();
    UpdateState();
}

// Adds the program to the list, or removes it if it is already there. A program that was
// running like a game starts with the floor for games, every other one with a steady rate.
void ToggleProgram(const std::wstring& exe, bool likeGame, bool fromHotkey = false) {
    if (exe.empty() || IsShellProcess(exe)) {
        MessageBeep(MB_ICONWARNING);
        Notify(L"Click into the program or game first, then press " + HotkeyText() + L".");
        return;
    }
    g.config.ReloadAppsIfChanged();
    auto& apps = g.config.apps;
    bool adding = !g.config.FindApp(exe);
    if (adding && likeGame && fromHotkey && LfcActive() && NvidiaFixOn()) {
        // A floor would bring frame doubling back above the display's minimum (see OnLfcDone).
        MessageBeep(MB_ICONASTERISK);
        Log(L"%ls not added: a game, and the frame doubling setting is on", exe.c_str());
        Notify(exe + L" was not added: \"Reduce flicker in games near 60 fps\" already covers games. If it still flickers, "
               L"for example on loading screens, add it from the tray menu.");
        return;
    }
    core::Floor floor;
    if (likeGame && FloorChoices() && FloorUseful(core::FloorMode::Game)) floor.mode = core::FloorMode::Game;
    if (adding) apps.push_back({ exe, floor });
    else apps.erase(std::remove_if(apps.begin(), apps.end(), [&](const core::App& app) { return app.exe == exe; }), apps.end());
    g.config.SaveApps();
    Log(L"%ls %ls%ls", adding ? L"added" : L"removed", exe.c_str(), adding && floor.mode == core::FloorMode::Game ? L" as a game" : L"");
    MessageBeep(adding ? MB_OK : MB_ICONASTERISK);   // audible, because a game may hide notifications
    UpdateState();
    ui::Refresh();

    if (!adding) Notify(exe + L" removed from the list.");
    else if (NvidiaFixOn() && floor.mode == core::FloorMode::Game)
        Notify(exe + L" added as a game: while it has focus the refresh rate never drops below " + std::to_wstring(FloorHzHere(floor)) +
               L" Hz, and VRR keeps working. You can change this in the tray menu.");
    else if (NvidiaFixOn() || AmdFixOn()) Notify(exe + L" added. Its flicker is fixed while it has focus.");
    else if (g.nvidiaPresent || g.amdPresent) Notify(exe + L" added, but the fix is switched off. Switch it on in the tray menu.", true);
    else Notify(exe + L" added, but no NVIDIA or AMD driver was found, so there is nothing to fix it with.", true);
}

// Changes how far the refresh rate may drop for a listed program.
void SetProgramFloor(const std::wstring& exe, core::FloorMode mode) {
    g.config.ReloadAppsIfChanged();
    for (core::App& app : g.config.apps) {
        if (app.exe != exe) continue;
        app.floor = { mode, 0 };
        g.config.SaveApps();
        Log(L"%ls: %ls", exe.c_str(), FloorShortText(app.floor).c_str());
    }
    UpdateState();
    ui::Refresh();
}

void OpenInNotepad(const std::wstring& path) {
    ShellExecuteW(nullptr, L"open", L"notepad.exe", (L"\"" + path + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
}

// Asks GitHub for the latest release; OnUpdateChecked gets the answer.
void CheckForUpdate() {
    if (g.updateChecking || g.updateInstalling) return;
    g.updateChecking = true;
    g.updateNote = L"Looking for a new version...";
    update::Check(g.window);
    ui::Refresh();
}

void OnUpdateChecked(update::CheckResult result, update::Release* found) {
    g.updateChecking = false;
    if (!found) {
        g.updateNote = result == update::CheckResult::NoRelease ? L"No release has been published on GitHub yet."
                                                                 : L"Could not reach GitHub to look for a new version. See the log.";
        Log(L"update: %ls", g.updateNote.c_str());
    } else if (update::Newer(found->version, update::kVersion)) {
        g.newer = *found;
        std::wstring version = update::ParseVersion(found->version).empty() ? found->version : found->version.substr(found->version[0] == L'v' ? 1 : 0);
        g.updateNote = L"Version " + version + L" is available.";
        if (g.config.updateAnnounced != found->version) {   // one notification per new version
            g.config.updateAnnounced = found->version;
            g.config.SaveSettings();
            Notify(L"Flickerless " + version + L" is available. Open Flickerless and choose Update in Settings.");
        }
    } else {
        g.newer = update::Release();
        g.updateNote = L"Flickerless is up to date.";
    }
    delete found;
    ui::Refresh();
}

void InstallUpdate() {
    if (g.newer.version.empty() || g.updateInstalling) return;
    g.updateInstalling = true;
    g.updateNote = L"Downloading " + g.newer.version + L"...";
    update::Install(g.window, g.newer);
    ui::Refresh();
}

void OnUpdateInstalled(bool started, std::wstring* message) {
    g.updateInstalling = false;
    if (started) {
        DestroyWindow(g.window);   // the new version takes over once this one has exited (and released the floor)
    } else {
        g.updateNote = L"The update did not work: " + *message + L".";
        Notify(L"The update did not work: " + *message + L".", true);
        ui::Refresh();
    }
    delete message;
}

bool ReloadApps() {
    if (!g.config.ReloadAppsIfChanged()) return false;
    Log(L"app list reloaded, %d programs", (int)g.config.apps.size());
    ui::Refresh();
    return true;
}

// The folder of apps.txt changed (the log and settings.ini are there too).
void OnAppsFolderChanged() {
    if (!FindNextChangeNotification(g.appsWatch)) {
        FindCloseChangeNotification(g.appsWatch);
        g.appsWatch = INVALID_HANDLE_VALUE;   // the safety timer looks at the file instead
    }
    if (ReloadApps()) UpdateState();
}

void CheckLfc();

// The displays changed (mode, G-SYNC switched, monitor connected, driver installed, restarted
// or updated) or the PC woke up.
void OnDisplaysChanged() {
    g.overlayDevice.clear();   // the screens may have been numbered anew
    nvidia::UnloadIfIdle(0);   // a driver that was restarted is best started afresh
    ProbeDrivers(false);
    SurveyDisplays();
    CheckLfc();   // a driver update restarts the driver, which changes the display mode
    // A display that was not connected or not in VRR mode when its floor came off, or its
    // FreeSync was due back on, is owed that still: now may be the moment. (Not while the
    // driver setting's helper restarts the driver: OnLfcDone tries when it is done.)
    if (!g.floorHold.Engaged() && !g.lfcBusy) NvidiaRelease();
    if (!g.amdHold.Engaged() && g.amdPresent && !g.config.amdOffDisplays.empty()) {
        AmdRelease();
        if (!AmdFixOn()) AmdShutdown();
    }
    UpdateState();
    // While a listed program has focus: put the floor on again. A mode change can reset it,
    // a new refresh rate needs a new one, and G-SYNC may just have been switched on.
    if (NvidiaFixOn() && g.floorHold.Engaged()) {
        if (g.listedNow) NvidiaEngage();
        else NvidiaKeep();
    }
    ui::Refresh();   // the window shows the display's refresh rate
}

// Asks a driver that did not answer again, when that is due.
void RetryDrivers() {
    if (!g.retryAt || GetTickCount64() < g.retryAt) return;
    g.retryAt = 0;   // ProbeDrivers schedules the next try if it is still needed
    OnDisplaysChanged();
}

// The follow-up timer drives the engage and release delays; the safety timer catches
// anything no event announced, checks a held floor, and asks a driver that stopped
// answering again.
void OnTimer(UINT_PTR id) {
    if (id == kOverlayTimerId) {
        UpdateOverlay(overlay::Visible());
        return;
    }
    if (id == kUpdateTimerId) {
        SetTimer(g.window, kUpdateTimerId, kUpdateEveryMs, nullptr);   // from now on once a day
        if (g.config.autoUpdate) CheckForUpdate();
        return;
    }
    if (id == kFollowUpTimerId) KillTimer(g.window, kFollowUpTimerId);   // one-shot: UpdateState sets the next
    if (id == kSafetyTimerId && g.appsWatch == INVALID_HANDLE_VALUE) ReloadApps();   // no change notification
    UpdateState();
    if (id == kSafetyTimerId) {
        NvidiaKeep();
        RetryDrivers();
    }
}

// ---------------------------------------------------------------- NVIDIA: when frame doubling starts

// The frame rates where this display starts and stops doubling frames with the driver's own
// setting, and the rate it only doubles below with the fix. Zeros if the range is unknown.
core::DoublingPoint OwnDoubling() {
    if (!FloorChoices()) return {};
    return core::DoublingFps(PanelDisplay().modeHz, PanelDisplay().ownMinHz, core::kFrameSplitDefault);
}

std::wstring Fps(double fps) { return std::to_wstring((int)(fps + 0.5)); }

// "54 to 57 fps" on this display, "about 60 fps" if its range is not known.
std::wstring OwnDoublingText() {
    core::DoublingPoint own = OwnDoubling();
    if (!own.starts) return L"about 60 fps";
    if (Fps(own.starts) == Fps(own.stops)) return Fps(own.starts) + L" fps";
    return Fps(own.starts) + L" to " + Fps(own.stops) + L" fps";
}

// Listed programs whose floor makes the driver double frames again below the floor's rate.
std::vector<std::wstring> ProgramsWithLowFloor() {
    std::vector<std::wstring> found;
    if (!FloorChoices()) return found;
    for (const core::App& app : g.config.apps)
        if (app.floor.mode != core::FloorMode::Steady && FloorHzHere(app.floor) > PanelDisplay().ownMinHz) found.push_back(app.exe);
    return found;
}

// Reads what the adapters have now. Notices a driver update, and a setting the user wants
// that is gone (a clean driver install removes it), and offers to set it again, once per
// driver version.
void CheckLfc() {
    if (!g.config.experimental || g.lfcBusy) return;   // hidden: not yet tested on real hardware
    g.lfc = lfc::Read();
    if (!g.lfc.adapters) return;
    bool save = false;
    if (g.lfc.driverVersion != g.config.lfcDriver) {
        Log(L"driver setting: NVIDIA driver %ls%ls%ls; frame doubling setting %ls", g.lfc.driverVersion.c_str(),
            g.config.lfcDriver.empty() ? L"" : L", before ", g.config.lfcDriver.c_str(),
            LfcActive() ? L"set (doubles only below the display's minimum)" : g.lfc.valuePresent ? L"present, not the fix" : L"absent (the driver's own)");
        g.config.lfcDriver = g.lfc.driverVersion;
        save = true;
    }
    if (g.config.lfcFix && !LfcActive() && g.config.lfcNoticed != g.lfc.driverVersion) {
        g.config.lfcNoticed = g.lfc.driverVersion;
        save = true;
        Notify(L"The NVIDIA driver was updated or reinstalled, and that reset \"Reduce flicker in games near 60 fps\". "
               L"Click here to set it again.", true);
        g.balloonReapplies = true;
    }
    if (save) g.config.SaveSettings();
}

// Starts the helper that writes (on) or deletes (off) the driver setting.
void RunLfcHelper(bool on) {
    if (on && g.config.lfcBefore.empty()) {   // the first time only: what to put back on undo
        wchar_t hex[16];
        swprintf(hex, 16, L"%08X", g.lfc.value);
        g.config.lfcBefore = g.lfc.valuePresent ? hex : L"none";
        Log(L"driver setting: before the change %ls (kept for the undo)", g.config.lfcBefore.c_str());
    }
    std::wstring arguments = lfc::DeleteArguments();
    uint32_t before = 0;
    if (on) arguments = lfc::SetArguments(core::kFrameSplitFix);
    else if (core::FrameSplitUndo(g.config.lfcBefore, &before)) arguments = lfc::SetArguments(before);
    // the floor comes off first: the driver restart would drop it anyway
    g.floorHold.Reset();
    NvidiaRelease();
    g.lfcBusy = true;
    g.lfcTurningOn = on;
    int result = 0;
    g.lfcProcess = lfc::StartHelper(g.window, arguments, &result);   // the message loop waits for it
    if (!g.lfcProcess) {
        g.lfcBusy = false;
        Notify(result == lfc::kCancelled ? L"Nothing was changed: Windows did not get administrator permission."
                                         : L"The driver setting could not be changed: the helper did not start (see the log).", true);
    }
}

// The menu item: explains what will happen, and asks.
void OnLfcCommand() {
    if (!g.config.experimental) return;
    if (g.lfcBusy) { Notify(L"The driver setting is still being changed. This takes a few seconds."); return; }
    g.lfc = lfc::Read();
    if (!g.lfc.adapters) { Notify(L"No NVIDIA graphics card was found, so there is no driver setting to change.", true); return; }
    std::wstring range = OwnDoublingText();
    std::wstring minimum = FloorChoices() && PanelDisplay().ownMinHz ? std::to_wstring(PanelDisplay().ownMinHz) : L"";
    if (LfcActive()) {
        if (!AskYesNo(L"Go back to the NVIDIA driver's own frame doubling?\n\n"
                      L"Games running at " + range + L" can flicker again.\n\n"
                      L"Windows asks for administrator permission, and all screens go black for a few seconds while the "
                      L"graphics driver restarts. Close running games and videos first.\n\nUndo the setting now?")) return;
        RunLfcHelper(false);
        return;
    }
    std::wstring display = minimum.empty() || !OwnDoubling().starts
        ? L"On most fast displays the NVIDIA driver starts showing every frame twice at about 60 fps, long before the "
          L"display's own lowest refresh rate."
        : L"Your " + std::to_wstring(PanelDisplay().modeHz) + L" Hz display can go down to " + minimum + L" Hz, but the NVIDIA driver "
          L"starts showing every frame twice when a game drops below " + Fps(OwnDoubling().starts) + L" fps, and only stops again above " +
          Fps(OwnDoubling().stops) + L" fps.";
    std::wstring after = minimum.empty() ? L"only below the display's own lowest refresh rate, where it is needed"
                                         : L"only below " + minimum + L" fps, where it is needed";
    if (!AskYesNo(L"Reduce flicker in games near 60 fps\n\n" + display + L" A game running near that keeps jumping between two "
                  L"refresh rates, about one and two times its frame rate, and an OLED panel shows every jump as a change in brightness.\n\n"
                  L"This changes a hidden setting of the graphics driver so that it doubles frames " + after + L".\n\n"
                  L"\x2022 It applies to all games and programs, also while this app is closed.\n"
                  L"\x2022 Windows asks for administrator permission.\n"
                  L"\x2022 The graphics driver restarts: all screens go black for a few seconds. Close running games and videos first.\n"
                  L"\x2022 You can undo it here at any time. A driver update can reset it; the app tells you when that happens.\n"
                  L"\x2022 The setting is not documented by NVIDIA. It comes from public analysis of the driver.\n\n"
                  L"Change the setting now?")) return;
    RunLfcHelper(true);
}

// The helper is done.
void OnLfcDone(int result) {
    g.lfcBusy = false;
    bool on = g.lfcTurningOn;
    Log(L"driver setting: helper finished with code %d", result);
    g.lfc = lfc::Read();
    g.config.lfcDriver = g.lfc.driverVersion;
    if (result == lfc::kDone || result == lfc::kNeedsReboot) {
        g.config.lfcFix = on;
        g.config.lfcNoticed.clear();
        if (!on) g.config.lfcBefore.clear();   // the next "on" notes the value afresh
    }
    g.config.SaveSettings();
    SurveyDisplays();
    UpdateState();
    std::wstring minimum = FloorChoices() && PanelDisplay().ownMinHz ? std::to_wstring(PanelDisplay().ownMinHz) + L" fps" : L"the display's own minimum";
    if (result == lfc::kNoAdapter) { Notify(L"No NVIDIA graphics card was found, so nothing was changed.", true); return; }
    if (result != lfc::kDone && result != lfc::kNeedsReboot) { Notify(L"The driver setting could not be changed (see the log).", true); return; }
    bool reboot = result == lfc::kNeedsReboot;
    std::wstring done = reboot ? L"The setting is saved, but the driver could not be restarted, so it takes effect after you restart Windows. "
                                 L"From then on, frames"
                               : L"Done: frames";
    if (!on) {
        Notify(reboot ? L"The driver's own frame doubling is back after you restart Windows: the driver could not be restarted now."
                      : L"Done: the NVIDIA driver uses its own frame doubling again.", reboot);
        return;
    }
    done += L" are only doubled below " + minimum + L".";
    std::vector<std::wstring> floored = ProgramsWithLowFloor();
    if (floored.empty()) {
        Notify(done + L" You can undo it in the tray menu.", reboot);
        return;
    }
    std::wstring names;
    for (const std::wstring& exe : floored) {
        const core::App* app = g.config.FindApp(exe);
        names += L"\n\x2022 " + exe + L" (" + FloorShortText(app->floor) + L")";
    }
    if (!AskYesNo(done + L"\n\n"
                  L"These programs on your list keep the refresh rate above a floor while they have focus:" + names + L"\n\n"
                  L"Below its floor the driver has to double frames again, so for these programs the switching comes back at the floor's "
                  L"rate instead of " + minimum + L".\n\nTake them off the list? You can add a game back if it still flickers, for "
                  L"example on loading screens."))
        return;
    g.config.ReloadAppsIfChanged();
    auto& apps = g.config.apps;
    apps.erase(std::remove_if(apps.begin(), apps.end(),
                              [&](const core::App& app) { return std::find(floored.begin(), floored.end(), app.exe) != floored.end(); }),
               apps.end());
    g.config.SaveApps();
    Log(L"removed %d program(s) with a floor from the list", (int)floored.size());
    UpdateState();
}

// ---------------------------------------------------------------- menu

// One of a group of choices; the chosen one gets the round mark of a radio button.
void AppendChoice(HMENU menu, UINT id, const std::wstring& text, bool chosen) {
    MENUITEMINFOW item = {};
    item.cbSize = sizeof item;
    item.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_STRING;
    item.fType = MFT_STRING | MFT_RADIOCHECK;
    item.fState = chosen ? MFS_CHECKED : MFS_UNCHECKED;
    item.wID = id;
    item.dwTypeData = const_cast<wchar_t*>(text.c_str());
    InsertMenuItemW(menu, (UINT)GetMenuItemCount(menu), TRUE, &item);
}

// The submenu for one listed program: how far the refresh rate may drop while it has focus,
// and taking it off the list. `block` is its place in g.menuPrograms.
HMENU ProgramMenu(size_t block, const core::App& app, bool withHotkey) {
    HMENU menu = CreatePopupMenu();
    UINT base = ID_PROGRAM_BASE + (UINT)block * kProgramIdBlock;
    if (FloorChoices()) {
        std::wstring range = L"While it has focus, on your " + std::to_wstring(PanelDisplay().modeHz) + L" Hz display";
        if (PanelDisplay().ownMinHz) range += L" (which can go down to " + std::to_wstring(PanelDisplay().ownMinHz) + L" Hz)";
        AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, (range + L":").c_str());
        if (LfcActive() && app.floor.mode != core::FloorMode::Steady)
            AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"(With \"Reduce flicker in games near 60 fps\" on, frames are doubled again below this floor)");
        for (core::FloorMode mode : { core::FloorMode::Steady, core::FloorMode::Game, core::FloorMode::Strong }) {
            bool chosen = app.floor.mode == mode;
            if (!chosen && mode != core::FloorMode::Steady && !FloorUseful(mode)) continue;   // would change nothing on this display
            AppendChoice(menu, base + (UINT)mode, FloorMenuText({ mode, 0 }), chosen);
        }
        if (app.floor.mode == core::FloorMode::Custom) AppendChoice(menu, 0, FloorMenuText(app.floor), true);
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }
    std::wstring remove = L"Remove from the list";
    if (withHotkey) remove += L"\t" + HotkeyText();
    AppendMenuW(menu, MF_STRING, base + kProgramRemove, remove.c_str());
    return menu;
}

void ShowMenu() {
    static bool open = false;
    if (open) return;
    open = true;

    HMENU menu = CreatePopupMenu();
    auto note = [menu](const std::wstring& text) { AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, text.c_str()); };
    const auto& apps = g.config.apps;
    AppendMenuW(menu, MF_STRING, ID_OPEN_WINDOW, L"Open Flickerless (games and settings)");
    SetMenuDefaultItem(menu, ID_OPEN_WINDOW, FALSE);
    if (!g.newer.version.empty() && !g.updateInstalling) AppendMenuW(menu, MF_STRING, ID_INSTALL_UPDATE, (L"Update to " + g.newer.version).c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    note(L"Watching " + std::to_wstring(apps.size()) + (apps.size() == 1 ? L" program" : L" programs"));
    if (!g.nvidiaPresent && !g.amdPresent) note(L"No NVIDIA or AMD driver found: nothing to reduce flicker with");
    if (g.config.hotkey.key && !g.hotkeyOk) note(L"Hotkey " + HotkeyText() + L" is taken by another program");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    g.menuPrograms.clear();
    for (const core::App& app : apps) g.menuPrograms.push_back(app.exe);
    std::wstring hotkey = g.hotkeyOk ? L"\t" + HotkeyText() : L"";
    const core::App* last = g.config.FindApp(g.lastProgram);
    if (last && FloorChoices())   // the program the user was just in: its choices are one click away
        AppendMenuW(menu, MF_POPUP, (UINT_PTR)ProgramMenu((size_t)(last - apps.data()), *last, g.hotkeyOk),
                    (last->exe + L": " + FloorShortText(last->floor)).c_str());
    else if (last) AppendMenuW(menu, MF_STRING, ID_TOGGLE_PROGRAM, (L"Remove " + g.lastProgram + L" from the list" + hotkey).c_str());
    else if (!g.lastProgram.empty()) AppendMenuW(menu, MF_STRING, ID_TOGGLE_PROGRAM, (L"Add " + g.lastProgram + L" to the list" + hotkey).c_str());

    if (FloorChoices() && !apps.empty()) {
        HMENU all = CreatePopupMenu();
        for (size_t i = 0; i < apps.size(); i++)
            AppendMenuW(all, MF_POPUP, (UINT_PTR)ProgramMenu(i, apps[i], false), (apps[i].exe + L"\t" + FloorShortText(apps[i].floor)).c_str());
        AppendMenuW(all, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(all, MF_STRING, ID_EDIT_LIST, L"Edit the list as text...");
        AppendMenuW(menu, MF_POPUP, (UINT_PTR)all, L"Listed programs");
    } else {
        AppendMenuW(menu, MF_STRING, ID_EDIT_LIST, L"Edit program list...");
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    // One switch per graphics driver found; the vendor is only named when there are two.
    bool both = g.nvidiaPresent && g.amdPresent;
    if (g.nvidiaPresent)
        AppendMenuW(menu, MF_STRING | (g.config.nvidiaFloor ? MF_CHECKED : 0), ID_NVIDIA_FIX,
                    both ? L"NVIDIA: reduce flicker for listed programs" : L"Reduce flicker for listed programs");
    if (g.amdPresent)
        AppendMenuW(menu, MF_STRING | (g.config.amdFix ? MF_CHECKED : 0), ID_AMD_FIX,
                    both ? L"AMD: reduce flicker for listed programs (switches FreeSync off)"
                         : L"Reduce flicker for listed programs (switches FreeSync off)");
    if (g.lfc.adapters) {
        std::wstring text = L"Reduce flicker in games near 60 fps...";
        if (g.lfcBusy) text = L"Reduce flicker in games near 60 fps: changing the driver setting...";
        else if (g.config.lfcFix && !LfcActive()) text = L"Reduce flicker in games near 60 fps: reset by a driver update, click to set again...";
        AppendMenuW(menu, MF_STRING | (LfcActive() && !g.lfcBusy ? MF_CHECKED : 0) | (g.lfcBusy ? MF_GRAYED : 0), ID_LFC_FIX, text.c_str());
    }
    if (g.nvidiaPresent || g.amdPresent || g.lfc.adapters) AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(menu, MF_STRING, ID_FLICKER_TEST, L"Flicker test...");
    AppendMenuW(menu, MF_STRING | (AutostartEnabled() ? MF_CHECKED : 0), ID_AUTOSTART, L"Start with Windows");
    AppendMenuW(menu, MF_STRING, ID_OPEN_LOG, L"Open log");
    AppendMenuW(menu, MF_STRING, ID_EXIT, L"Exit");

    POINT cursor;
    GetCursorPos(&cursor);
    SetForegroundWindow(g.window);   // otherwise the menu does not close on a click elsewhere
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, cursor.x, cursor.y, 0, g.window, nullptr);
    PostMessageW(g.window, WM_NULL, 0, 0);
    DestroyMenu(menu);   // takes the submenus with it
    open = false;
}

// A click in a program's submenu. The program is looked up by name: the list may have
// changed since the menu was built.
void OnProgramCommand(UINT id) {
    size_t block = (id - ID_PROGRAM_BASE) / kProgramIdBlock;
    UINT action = (id - ID_PROGRAM_BASE) % kProgramIdBlock;
    if (block >= g.menuPrograms.size()) return;
    const std::wstring& exe = g.menuPrograms[block];
    if (!g.config.FindApp(exe)) return;
    if (action == kProgramRemove) ToggleProgram(exe, false);
    else if (action <= (UINT)core::FloorMode::Strong) SetProgramFloor(exe, (core::FloorMode)action);
}

void OnCommand(UINT id) {
    if (id >= ID_PROGRAM_BASE) { OnProgramCommand(id); return; }
    switch (id) {
    case ID_TOGGLE_PROGRAM: ToggleProgram(g.lastProgram, g.lastProgramFullscreen); break;
    case ID_EDIT_LIST: OpenInNotepad(g.config.appsPath); break;
    case ID_NVIDIA_FIX:
        SetNvidiaFix(!g.config.nvidiaFloor);
        UpdateState();
        break;
    case ID_AMD_FIX:
        if (!g.amdPresent) break;
        SetAmdFix(!g.config.amdFix);
        UpdateState();
        break;
    case ID_LFC_FIX: OnLfcCommand(); break;
    case ID_AUTOSTART: SetAutostart(!AutostartEnabled()); break;
    case ID_OPEN_LOG: OpenInNotepad(g.config.logPath); break;
    case ID_EXIT: DestroyWindow(g.window); break;
    case ID_OPEN_WINDOW: ui::Open(g.instance); break;
    case ID_FLICKER_TEST: StartFlickerTest(); break;
    case ID_INSTALL_UPDATE: InstallUpdate(); break;
    }
}

// ---------------------------------------------------------------- window

// Called by Windows (on our own thread, nothing is injected into other programs) when the
// focused window changes, or a window is restored, minimised or dropped after a move.
void CALLBACK OnFocusEvent(HWINEVENTHOOK, DWORD, HWND, LONG object, LONG, DWORD, DWORD) {
    if (object == OBJID_WINDOW) PostMessageW(g.window, WM_FOCUS_EVENT, 0, 0);
}

// Never leave the floor on or FreeSync off behind.
void ReleaseEverything() {
    NvidiaRelease();
    AmdRelease();
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_TRAY:
        if (LOWORD(lParam) == WM_RBUTTONUP) ShowMenu();
        if (LOWORD(lParam) == WM_LBUTTONUP) ui::Open(g.instance);   // a click on the icon opens the window
        if (LOWORD(lParam) == NIN_BALLOONUSERCLICK && g.balloonReapplies) {
            g.balloonReapplies = false;
            OnLfcCommand();
        }
        return 0;
    case WM_OPEN_WINDOW:
        ui::Open(g.instance);
        return 0;
    case update::WM_UPDATE_CHECKED:
        OnUpdateChecked((update::CheckResult)wParam, (update::Release*)lParam);
        return 0;
    case update::WM_UPDATE_INSTALLED:
        OnUpdateInstalled(wParam != 0, (std::wstring*)lParam);
        return 0;
    case flicker_test::WM_FLICKER_TEST:
        OnFlickerTest(wParam, lParam);
        return 0;
    case WM_COMMAND:
        OnCommand(LOWORD(wParam));
        return 0;
    case WM_HOTKEY:
        ReadFocus();
        ToggleProgram(g.focusedExe, LooksLikeGame(g.focusedWindow), true);
        return 0;
    case WM_TIMER:
        OnTimer(wParam);
        return 0;
    case WM_FOCUS_EVENT:
        // While focus moves, Windows can briefly report no or the previous window, so the
        // focus is read again shortly after (kSettleStepsMs).
        g.focusEventAt = GetTickCount64();
        UpdateState();
        return 0;
    case WM_DISPLAYCHANGE:   // also what a driver installed, updated or restarted looks like
        OnDisplaysChanged();
        return 0;
    case WM_POWERBROADCAST:
        // Waking up can reset the driver's adaptive sync state without a display change.
        if (wParam == PBT_APMRESUMEAUTOMATIC) {
            Log(L"resumed from sleep");
            OnDisplaysChanged();
        }
        return TRUE;
    case WM_ENDSESSION:
        if (wParam) ReleaseEverything();   // shutdown or sign-out
        return 0;
    case WM_DESTROY:
        flicker_test::Stop();
        ui::Close();
        ReleaseEverything();
        nvidia::Shutdown();
        overlay::Shutdown();
        vsync::Stop();
        Shell_NotifyIconW(NIM_DELETE, &g.tray);
        PostQuitMessage(0);
        return 0;
    }
    if (g.taskbarCreated && message == g.taskbarCreated) AddTrayIcon();   // Explorer restarted
    return DefWindowProcW(window, message, wParam, lParam);
}

bool CreateTrayWindow() {
    WNDCLASSW windowClass = {};
    windowClass.hInstance = g.instance;
    windowClass.lpfnWndProc = WindowProc;
    windowClass.lpszClassName = kWindowClass;
    RegisterClassW(&windowClass);
    // an ordinary (never shown) top-level window, so it receives broadcasts such as
    // TaskbarCreated, WM_DISPLAYCHANGE and WM_ENDSESSION
    g.window = CreateWindowExW(0, kWindowClass, kAppName, WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr, g.instance, nullptr);
    if (!g.window) return false;

    g.tray.cbSize = sizeof(g.tray);
    g.tray.hWnd = g.window;
    g.tray.uID = 1;
    g.tray.uCallbackMessage = WM_TRAY;
    g.tray.hIcon = (HICON)LoadImageW(g.instance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                     GetSystemMetrics(SM_CYSMICON), 0);
    if (!g.tray.hIcon) g.tray.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    g_trayIcons[0] = g.tray.hIcon;
    int iconSize = GetSystemMetrics(SM_CXSMICON);
    g_trayIcons[1] = MakeDotIcon(g.tray.hIcon, iconSize, RGB(46, 204, 64));    // green: working
    g_trayIcons[2] = MakeDotIcon(g.tray.hIcon, iconSize, RGB(255, 149, 0));    // orange: cannot work now
    lstrcpynW(g.tray.szTip, kAppName, ARRAYSIZE(g.tray.szTip));
    g.taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    AddTrayIcon();
    return true;
}

// First run: the window opens with the games found, and this note says where the app lives.
void ShowWelcome() {
    std::wstring text = L"Flickerless runs in the system tray, next to the clock. Switch on the games that flicker in its window.";
    if (g.hotkeyOk) text += L" " + HotkeyText() + L" adds the program in front.";
    if (!g.nvidiaPresent) text = L"Flickerless runs in the system tray. No NVIDIA graphics driver was found, so there is nothing to reduce flicker with.";
    Notify(text, !g.nvidiaPresent);
}

// Finds the drivers and puts right whatever an earlier run left behind.
void StartFixes() {
    ProbeDrivers(true);
    Log(L"started: %d programs, nvidia %d (refresh floor %ls), amd %d (FreeSync switch %ls)", (int)g.config.apps.size(),
        g.nvidiaPresent, g.config.nvidiaFloor ? L"on" : L"off", g.amdPresent, g.config.amdFix ? L"on" : L"off");
    if (g.nvidiaPresent && !g.config.nvidiaFloorDisplays.empty()) {
        Log(L"nvidia: a previous run ended while holding the refresh floor; taking it off");
        NvidiaRelease();
    }
    SurveyDisplays();
    if (!g.config.amdOffDisplays.empty()) {
        Log(L"amd: a previous run ended while holding FreeSync off; restoring it");
        AmdRelease();
    }
    if (!AmdFixOn()) AmdShutdown();   // the driver library is only kept loaded while the fix is in use
    CheckLfc();
}

// What the whole run cost, for the log.
void LogRunCost() {
    FILETIME created, exited, kernel, user, now;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) { Log(L"stopped"); return; }
    GetSystemTimeAsFileTime(&now);
    auto ticks = [](const FILETIME& t) { return ((unsigned long long)t.dwHighDateTime << 32) | t.dwLowDateTime; };
    Log(L"stopped after %.0f s, used %.2f s of CPU time", (ticks(now) - ticks(created)) / 1e7, (ticks(kernel) + ticks(user)) / 1e7);
}

int RunApp() {
    update::FinishUpdate(GetCommandLineW());   // started by an update: let the old copy exit first
    HANDLE mutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        // started again, from the Start menu say: the running one shows its window
        HWND running = FindWindowW(kWindowClass, nullptr);
        if (running) {
            DWORD pid = 0;
            GetWindowThreadProcessId(running, &pid);
            AllowSetForegroundWindow(pid);
            PostMessageW(running, WM_OPEN_WINDOW, 0, 0);
        } else {
            ShowDialog(L"Flickerless is already running. Look for its icon in the system tray, next to the clock.");
        }
        return 0;
    }
    g.config.LoadSettings();
    if (!g.config.hotkeyInFile) g.config.SaveSettings();   // so the hotkey can be found and changed there
    g.config.LoadApps();
    g.config.MoveOldOverlaySetting();
    RefreshAutostart();   // the exe may have been moved since autostart was switched on
    // apps.txt edited by hand is picked up at once, without polling the file
    g.appsWatch = FindFirstChangeNotificationW(g.config.dirPath.c_str(), FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_FILE_NAME);
    if (!CreateTrayWindow()) return 1;
    StartFixes();

    const core::Hotkey& hotkey = g.config.hotkey;
    if (hotkey.key) {
        g.hotkeyOk = RegisterHotKey(g.window, kHotkeyId, hotkey.modifiers | MOD_NOREPEAT, hotkey.key) != 0;
        if (!g.hotkeyOk) Log(L"hotkey %ls is taken by another program", HotkeyText().c_str());
    }

    // Out-of-context hooks: Windows calls us, nothing is loaded into other programs. Each
    // hook covers only the events needed, so the app is not woken for anything else.
    const DWORD events[][2] = { { EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND },
                                { EVENT_SYSTEM_MOVESIZEEND, EVENT_SYSTEM_MOVESIZEEND },
                                { EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND } };
    HWINEVENTHOOK hooks[ARRAYSIZE(events)];
    for (size_t i = 0; i < ARRAYSIZE(events); i++)
        hooks[i] = SetWinEventHook(events[i][0], events[i][1], nullptr, OnFocusEvent, 0, 0, WINEVENT_OUTOFCONTEXT);
    // a tolerance lets Windows fold this wake-up into ones it has anyway
    SetCoalescableTimer(g.window, kSafetyTimerId, kSafetyTimerMs, nullptr, kSafetyTimerMs / 2);
    UpdateState();

    ui::Rescan(g.instance);   // the games' names, for notifications
    SetTimer(g.window, kUpdateTimerId, kUpdateFirstMs, nullptr);
    if (!g.config.welcomed) {
        g.config.welcomed = true;
        g.config.SaveSettings();
        ShowWelcome();
        ui::Open(g.instance);
    }

    // Waits for window messages, the driver setting's helper and edits to apps.txt at once.
    for (bool quit = false; !quit;) {
        HANDLE handles[2];
        DWORD count = 0;
        if (g.lfcProcess) handles[count++] = g.lfcProcess;
        if (g.appsWatch != INVALID_HANDLE_VALUE) handles[count++] = g.appsWatch;
        DWORD woke = MsgWaitForMultipleObjectsEx(count, handles, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (woke < WAIT_OBJECT_0 + count) {
            HANDLE signalled = handles[woke - WAIT_OBJECT_0];
            if (signalled == g.lfcProcess) {
                g.lfcProcess = nullptr;
                OnLfcDone(lfc::HelperResult(signalled));
                ui::Refresh();
            } else {
                OnAppsFolderChanged();
            }
            continue;
        }
        if (woke == WAIT_FAILED && g.appsWatch != INVALID_HANDLE_VALUE) {   // never spin: drop the folder watch
            FindCloseChangeNotification(g.appsWatch);
            g.appsWatch = INVALID_HANDLE_VALUE;
        }
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) { quit = true; break; }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    if (g.appsWatch != INVALID_HANDLE_VALUE) FindCloseChangeNotification(g.appsWatch);

    for (HWINEVENTHOOK hook : hooks)
        if (hook) UnhookWinEvent(hook);
    AmdShutdown();
    if (mutex) CloseHandle(mutex);
    LogRunCost();
    return 0;
}

}  // namespace

// ---------------------------------------------------------------- what the window (ui.h) asks of the app

namespace host {

std::wstring Status() {
    if (!g.nvidiaPresent) {
        if (g.amdPresent) return L"AMD graphics found (experimental FreeSync switch, in the tray menu)";
        return L"No NVIDIA graphics driver found, so there is nothing to reduce flicker with";
    }
    std::wstring text = L"NVIDIA graphics found";
    if (PanelDisplay().modeHz) {
        text += L"  \x00B7  " + std::to_wstring(PanelDisplay().modeHz) + L" Hz display";
        if (PanelDisplay().ownMinHz) text += L", goes down to " + std::to_wstring(PanelDisplay().ownMinHz) + L" Hz by itself";
        if (!PanelDisplay().vrr) text += L"  \x00B7  G-SYNC looks switched off";
        // the other G-SYNC screens, so it is clear which one the numbers are for (screens
        // without G-SYNC, such as a TV, have nothing to flicker and are left out)
        std::wstring others;
        for (const nvidia::DisplayInfo& display : g.displays) {
            if (display.id == PanelDisplay().id || !display.vrr) continue;
            others += (others.empty() ? L"" : L", ") + std::to_wstring(display.modeHz) + L" Hz (G-SYNC)";
        }
        if (!others.empty()) text += L"  \x00B7  other screens: " + others;
    }
    if (!g.config.nvidiaFloor) text += L"  \x00B7  the fix is switched off";
    return text;
}

bool NvidiaFound() { return g.nvidiaPresent; }

std::vector<Screen> Screens() {
    std::vector<Screen> screens;
    int number = 0;
    for (const nvidia::DisplayInfo& display : g.displays) {
        number++;
        if (!display.vrr) continue;   // only screens that can flicker are worth a card
        Screen screen;
        screen.id = display.id;
        DisplayTarget(display.device, nullptr, &screen.name);
        if (screen.name.empty()) screen.name = L"Screen " + std::to_wstring(number);
        screen.details = std::to_wstring(display.modeHz) + L" Hz, G-SYNC on";
        if (display.ownMinHz) screen.details += L", goes down to " + std::to_wstring(display.ownMinHz) + L" Hz by itself";
        screen.on = !ScreenIdOff(display.id);
        // g.fixFor, not the focused program: the floor stays a moment after the game lost focus
        if (!g.fixFor.empty() && FindDisplay(g.appliedDevice) == &display)
            screen.now = L"Reducing flicker now: " + NameOrExe(g.fixFor) + L", " +
                         std::to_wstring(FloorHzOn(display, g.appliedFloor)) + L" Hz or more";
        screens.push_back(screen);
    }
    return screens;
}

void SetScreenOn(uint64_t id, bool on) {
    auto& off = g.config.screensOff;
    off.erase(std::remove(off.begin(), off.end(), id), off.end());
    if (!on) off.push_back(id);
    g.config.SaveSettings();
    Log(L"monitors: screen %08X switched %ls", (unsigned)id, on ? L"on" : L"off");
    UpdateState();   // a game on that screen gets the floor, or loses it, at once
}
bool FixOn() { return g.config.nvidiaFloor; }

void SetFixOn(bool on) {
    SetNvidiaFix(on);
    UpdateState();
}

std::wstring HotkeyText() { return g.config.hotkey.key ? ::HotkeyText() : L""; }

std::vector<core::App> Apps() {
    if (g.config.ReloadAppsIfChanged()) Log(L"app list reloaded, %d programs", (int)g.config.apps.size());
    return g.config.apps;
}

static void AddToList(const std::wstring& exe, const core::Floor& floor) {
    g.config.ReloadAppsIfChanged();
    if (exe.empty() || g.config.FindApp(exe)) return;
    g.config.apps.push_back({ exe, floor });
    g.config.SaveApps();
    Log(L"added %ls%ls (in the window)", exe.c_str(), floor.mode == core::FloorMode::Game ? L" as a game" : L"");
    UpdateState();
}

void Enable(const std::wstring& exe) {
    core::Floor floor;   // a game keeps VRR above half the full rate, where that changes anything
    if (::FloorChoices() && FloorUseful(core::FloorMode::Game)) floor.mode = core::FloorMode::Game;
    AddToList(exe, floor);
}

void AddProgram(const std::wstring& exe) { AddToList(exe, core::Floor()); }

void Disable(const std::wstring& exe) {
    g.config.ReloadAppsIfChanged();
    auto& apps = g.config.apps;
    size_t before = apps.size();
    apps.erase(std::remove_if(apps.begin(), apps.end(), [&](const core::App& app) { return app.exe == exe; }), apps.end());
    if (apps.size() == before) return;
    g.config.SaveApps();
    Log(L"removed %ls (in the window)", exe.c_str());
    UpdateState();
}

void SwapExe(const std::wstring& from, const std::wstring& to) {
    g.config.ReloadAppsIfChanged();
    auto& apps = g.config.apps;
    if (from == to || to.empty()) return;
    bool toListed = g.config.FindApp(to) != nullptr;
    for (size_t i = 0; i < apps.size(); i++) {
        if (apps[i].exe != from) continue;
        if (toListed) apps.erase(apps.begin() + (std::ptrdiff_t)i);   // already there with its own floor
        else apps[i].exe = to;
        break;
    }
    g.config.SaveApps();
    Log(L"%ls replaced by %ls (in the window)", from.c_str(), to.c_str());
    UpdateState();
}

bool FloorChoices() { return ::FloorChoices(); }
std::wstring FloorShort(const core::Floor& floor) { return FloorShortText(floor); }

std::vector<Choice> Choices(const core::App& app) {
    std::vector<Choice> choices;
    if (!::FloorChoices()) return choices;
    for (core::FloorMode mode : { core::FloorMode::Steady, core::FloorMode::Game, core::FloorMode::Strong }) {
        bool chosen = app.floor.mode == mode;
        if (!chosen && mode != core::FloorMode::Steady && !FloorUseful(mode)) continue;   // would change nothing here
        choices.push_back({ mode, FloorMenuText({ mode, 0 }) });
    }
    if (app.floor.mode == core::FloorMode::Custom) choices.push_back({ core::FloorMode::Custom, FloorMenuText(app.floor) });
    return choices;
}

void SetFloor(const std::wstring& exe, core::FloorMode mode) { SetProgramFloor(exe, mode); }

std::wstring GameName(const std::wstring& folder) {
    auto it = g.config.gameNames.find(Lower(folder));
    return it == g.config.gameNames.end() ? L"" : it->second;
}

void SetGameName(const std::wstring& folder, const std::wstring& name) {
    g.config.SaveGameName(folder, name);
    Log(L"game %ls named %ls", folder.c_str(), name.empty() ? L"(as found)" : name.c_str());
}

std::vector<std::wstring> AddedGames() { return g.config.gameExes; }

void SetAddedGames(const std::vector<std::wstring>& exes) {
    g.config.gameExes = exes;
    g.config.SaveSettings();
}

UpdateInfo Updates() {
    UpdateInfo info;
    info.current = update::kVersion;
    info.available = g.newer.version;
    info.busy = g.updateChecking || g.updateInstalling;
    info.note = g.updateNote;
    info.automatic = g.config.autoUpdate;
    return info;
}
void CheckUpdates() { CheckForUpdate(); }
void InstallUpdate() { ::InstallUpdate(); }
void SetAutoUpdate(bool on) {
    g.config.autoUpdate = on;
    g.config.SaveSettings();
    Log(L"looking for updates once a day: %ls", on ? L"on" : L"off");
}

bool OverlayOn(const std::wstring& exe) { return OverlayOnFor(exe); }
void SetOverlay(const std::wstring& exe, bool on) {
    if (exe.empty() || on == OverlayOnFor(exe)) return;
    auto& exes = g.config.overlayExes;
    if (on) exes.push_back(exe);
    else exes.erase(std::remove(exes.begin(), exes.end(), exe), exes.end());
    g.config.SaveSettings();
    Log(L"overlay: switched %ls for %ls", on ? L"on" : L"off", exe.c_str());
    // A quick try now, so Settings says at once whether Windows lets the rate be read. The
    // events are then only read while the overlay shows.
    if (on && vsync::Current() == vsync::State::Off) {
        vsync::Start();
        g.lastVsyncState = vsync::Current();
        vsync::Stop();
    }
    UpdateState();
    ui::Refresh();
}
const wchar_t* const kPermissionCommand = L"Add-LocalGroupMember -SID S-1-5-32-559 -Member $env:USERNAME";
std::wstring OverlayCommand() {
    return !g.config.overlayExes.empty() && g.lastVsyncState == vsync::State::NoPermission ? kPermissionCommand : L"";
}
std::wstring OverlayNote() {
    if (g.config.overlayExes.empty()) return L"";
    if (g.lastVsyncState == vsync::State::NoPermission)
        return std::wstring(L"Windows does not let Flickerless read the refresh rate yet, so the overlay says \"no permission\". To "
                            L"allow it, run this once in PowerShell as administrator, then sign out and in again: ") + kPermissionCommand;
    if (g.lastVsyncState == vsync::State::Failed) return L"The live refresh rate could not be read on this PC; see the log.";
    return L"";
}
bool NotifyOn() { return g.config.notifyFix; }
void SetNotify(bool on) {
    g.config.notifyFix = on;
    g.config.SaveSettings();
    Log(L"notifications when the fix starts or stops: %ls", on ? L"on" : L"off");
}
void OpenLog() { OpenInNotepad(g.config.logPath); }
void StartFlickerTest() { ::StartFlickerTest(); }
void EditList() { OpenInNotepad(g.config.appsPath); }

void OpenConfigFolder() {
    ShellExecuteW(nullptr, L"open", g.config.dirPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

}  // namespace host

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR commandLine, int) {
    g.instance = instance;
    g.config.InitPaths();
    LogInit(g.config.logPath);
    if (lfc::IsHelperCommand(commandLine)) return lfc::HelperMain(commandLine);   // started by RunLfcHelper, elevated
    return RunApp();
}
