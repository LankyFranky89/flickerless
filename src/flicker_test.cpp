// Flickerless: the flicker test (see flicker_test.h).
#include "flicker_test.h"
#include "util.h"

#include <windows.h>
#include <d3d11.h>
#include <dxgi1_5.h>
#include <d2d1.h>
#include <dwrite.h>
#include <mmsystem.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace flicker_test {
namespace {

const wchar_t* kClass = L"FlickerlessTest";

template <class T> void SafeRelease(T*& p) {
    if (p) { p->Release(); p = nullptr; }
}

// The status text the app sends, read by the render thread.
CRITICAL_SECTION g_lock;
bool g_lockReady = false;
std::wstring g_fix = L"", g_floor = L"", g_driver = L"";

void EnsureLock() {
    if (!g_lockReady) { InitializeCriticalSection(&g_lock); g_lockReady = true; }
}

// One running test at a time.
volatile LONG g_running = 0;
HWND g_window = nullptr;

enum Pattern { Jumping, Bursts, Steady30, Sweep, PatternCount };
const wchar_t* kPatternNames[] = { L"Jumping between 20 and 60 fps", L"Loading-screen bursts (fast, then 24 fps)",
                                   L"Steady 30 fps", L"Slow sweep between 40 and 70 fps" };

struct Test {
    HINSTANCE instance;
    HWND app;
    HWND window = nullptr;
    int width = 0, height = 0;

    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    IDXGISwapChain1* swap = nullptr;
    bool tearing = false;
    ID2D1Factory* d2d = nullptr;
    ID2D1RenderTarget* target = nullptr;
    IDWriteFactory* dwrite = nullptr;
    IDWriteTextFormat* title = nullptr;
    IDWriteTextFormat* body = nullptr;

    // what the user chose
    int pattern = Jumping;
    bool fix = true;
    int grey = 15;   // percent
    bool panel = true;
    bool quit = false;

    // pacing
    LARGE_INTEGER frequency = {};
    double heldFps = 40;
    int heldFrames = 0;
    unsigned rng = 12345;
    double startTime = 0;
    double presents[128] = {};   // recent present times, for the measured frame rate
    int presentCount = 0;
    double barX = 0;
};
Test* g_test = nullptr;   // the render thread's test, for the window procedure

double Now(const Test& t) {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return (double)now.QuadPart / (double)t.frequency.QuadPart;
}

double Random(Test& t) {
    t.rng = t.rng * 1664525u + 1013904223u;
    return (t.rng >> 8) / 16777216.0;
}

// How long the next frame takes, in seconds: the heart of the test.
double NextInterval(Test& t, double now) {
    double time = now - t.startTime;
    switch (t.pattern) {
    case Jumping:   // a new random rate every 3 to 12 frames: the panel's rate keeps jumping
        if (t.heldFrames-- <= 0) {
            t.heldFps = 20 + Random(t) * 40;
            t.heldFrames = 3 + (int)(Random(t) * 10);
        }
        return 1.0 / t.heldFps;
    case Bursts:    // 0.6 s as fast as the display goes, then 0.5 s at 24 fps
        return std::fmod(time, 1.1) < 0.6 ? 1.0 / 240 : 1.0 / 24;
    case Steady30: return 1.0 / 30;
    case Sweep: return 1.0 / (55 + 15 * std::sin(time * 2 * 3.14159265 / 8));
    }
    return 1.0 / 60;
}

void Wait(const Test& t, double until) {
    for (;;) {
        double left = until - Now(t);
        if (left <= 0) return;
        if (left > 0.002) Sleep((DWORD)((left - 0.0015) * 1000));
        else YieldProcessor();
    }
}

double MeasuredFps(const Test& t) {
    int n = std::min(t.presentCount, 128);
    if (n < 2) return 0;
    double newest = t.presents[(t.presentCount - 1) % 128];
    int counted = 0;
    double oldest = newest;
    for (int i = 1; i < n; i++) {   // the frames of the last half second
        double at = t.presents[(t.presentCount - 1 - i) % 128];
        if (newest - at > 0.5) break;
        oldest = at;
        counted = i;
    }
    return counted && newest > oldest ? counted / (newest - oldest) : 0;
}

void Tell(const Test& t, Code code, LPARAM value) { PostMessageW(t.app, WM_FLICKER_TEST, code, value); }

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    Test* t = g_test;
    switch (message) {
    case WM_KEYDOWN:
        if (!t) break;
        if (wParam == VK_ESCAPE) t->quit = true;
        if (wParam == VK_SPACE) {
            t->fix = !t->fix;
            Tell(*t, kFix, t->fix);
            Log(L"flicker test: fix %ls", t->fix ? L"on" : L"off");
        }
        if (wParam == 'F') Tell(*t, kNextFloor, 0);
        if (wParam >= '1' && wParam < '1' + PatternCount) {
            t->pattern = (int)(wParam - '1');
            t->startTime = Now(*t);
            Log(L"flicker test: pattern %ls", kPatternNames[t->pattern]);
        }
        if (wParam == VK_UP) t->grey = std::min(60, t->grey + 5);
        if (wParam == VK_DOWN) t->grey = std::max(5, t->grey - 5);
        if (wParam == 'H') t->panel = !t->panel;
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT) { SetCursor(nullptr); return TRUE; }
        break;
    case WM_ACTIVATE:
        // Windows announces focus changes; say so for this window too, so the app sees it at once
        if (LOWORD(wParam) != WA_INACTIVE) NotifyWinEvent(EVENT_SYSTEM_FOREGROUND, window, OBJID_WINDOW, CHILDID_SELF);
        break;
    case WM_CLOSE:
        if (t) t->quit = true;
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

bool CreateDevice(Test& t) {
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;   // for Direct2D text
    D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, 3, D3D11_SDK_VERSION, &t.device,
                                 nullptr, &t.context)))
        return false;
    IDXGIDevice* dxgiDevice = nullptr;
    IDXGIAdapter* adapter = nullptr;
    IDXGIFactory2* factory = nullptr;
    bool ok = SUCCEEDED(t.device->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgiDevice)) &&
              SUCCEEDED(dxgiDevice->GetAdapter(&adapter)) && SUCCEEDED(adapter->GetParent(__uuidof(IDXGIFactory2), (void**)&factory));
    if (ok) {
        // Tearing allowed: a frame goes to the display when it is ready, which is what VRR follows.
        IDXGIFactory5* factory5 = nullptr;
        if (SUCCEEDED(factory->QueryInterface(__uuidof(IDXGIFactory5), (void**)&factory5))) {
            BOOL allow = FALSE;
            if (SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allow, sizeof allow))) t.tearing = allow;
            factory5->Release();
        }
        DXGI_SWAP_CHAIN_DESC1 desc = {};
        desc.Width = (UINT)t.width;
        desc.Height = (UINT)t.height;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;   // flip mode: a full-screen window is shown like a game
        desc.Flags = t.tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
        ok = SUCCEEDED(factory->CreateSwapChainForHwnd(t.device, t.window, &desc, nullptr, nullptr, &t.swap));
        if (!ok) {   // older systems: the classic flip-sequential model
            desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
            desc.Flags = 0;
            t.tearing = false;
            ok = SUCCEEDED(factory->CreateSwapChainForHwnd(t.device, t.window, &desc, nullptr, nullptr, &t.swap));
        }
        if (ok) factory->MakeWindowAssociation(t.window, DXGI_MWA_NO_ALT_ENTER);
    }
    SafeRelease(factory);
    SafeRelease(adapter);
    SafeRelease(dxgiDevice);
    if (!ok) return false;

    // Direct2D on the back buffer (D3D11 flip mode: buffer 0 is always the one being drawn)
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr, (void**)&t.d2d))) return false;
    IDXGISurface* surface = nullptr;
    if (FAILED(t.swap->GetBuffer(0, __uuidof(IDXGISurface), (void**)&surface))) return false;
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96, 96);
    HRESULT hr = t.d2d->CreateDxgiSurfaceRenderTarget(surface, &props, &t.target);
    surface->Release();
    if (FAILED(hr)) return false;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)&t.dwrite))) return false;
    float scale = (float)t.height / 1080.0f;
    t.dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               28 * scale, L"en-us", &t.title);
    t.dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               18 * scale, L"en-us", &t.body);
    return t.title && t.body;
}

void Release(Test& t) {
    SafeRelease(t.title);
    SafeRelease(t.body);
    SafeRelease(t.dwrite);
    SafeRelease(t.target);
    SafeRelease(t.d2d);
    if (t.context) t.context->ClearState();
    SafeRelease(t.swap);
    SafeRelease(t.context);
    SafeRelease(t.device);
}

void Draw(Test& t, double fps) {
    float g = t.grey / 100.0f;
    t.target->BeginDraw();
    t.target->Clear(D2D1::ColorF(g, g, g));
    float w = (float)t.width, h = (float)t.height, s = h / 1080.0f;
    ID2D1SolidColorBrush* brush = nullptr;
    t.target->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.9f), &brush);
    if (!brush) { t.target->EndDraw(); return; }

    // a bar that moves across the bottom: it stutters with the frame rate, which is meant to be
    t.barX = std::fmod(t.barX + 7 * s, w + 120 * s);
    brush->SetColor(D2D1::ColorF(g + 0.08f, g + 0.08f, g + 0.08f));
    t.target->FillRectangle(D2D1::RectF((float)t.barX - 120 * s, h - 60 * s, (float)t.barX, h - 30 * s), brush);

    if (t.panel) {
        std::wstring fix, floor, driver;
        EnterCriticalSection(&g_lock);
        fix = g_fix;
        floor = g_floor;
        driver = g_driver;
        LeaveCriticalSection(&g_lock);
        wchar_t line[160];
        std::wstring text;
        for (int i = 0; i < PatternCount; i++) {
            swprintf(line, 160, L"%ls %d   %ls\n", i == t.pattern ? L">" : L"  ", i + 1, kPatternNames[i]);
            text += line;
        }
        swprintf(line, 160, L"\nFrame rate now: %.0f fps\n\n", fps);
        text += line;
        text += (t.fix ? L"Fix ON for this test  (Space: switch off)\n" : L"Fix OFF for this test  (Space: switch on)\n");
        if (!floor.empty()) text += floor + L"  (F: change)\n";
        text += L"Flickerless: " + (fix.empty() ? std::wstring(L"waiting...") : fix) + L"\n";
        if (!driver.empty()) text += driver + L"\n";
        swprintf(line, 160, L"\nBackground %d%% grey  (Up / Down)    H: hide this text    Esc: end the test", t.grey);
        text += line;

        D2D1_RECT_F panel = D2D1::RectF(60 * s, 60 * s, std::min(w - 60 * s, 1100 * s), 470 * s);
        brush->SetColor(D2D1::ColorF(0, 0, 0, 0.55f));
        t.target->FillRoundedRectangle(D2D1::RoundedRect(panel, 12 * s, 12 * s), brush);
        brush->SetColor(D2D1::ColorF(1, 1, 1, 0.95f));
        std::wstring head = L"Flickerless flicker test";
        t.target->DrawText(head.c_str(), (UINT32)head.size(), t.title, D2D1::RectF(panel.left + 28 * s, panel.top + 20 * s, panel.right - 28 * s, panel.top + 64 * s), brush);
        std::wstring how = L"Watch the grey screen, not this text. With the fix off, an OLED or VA panel with G-SYNC "
                           L"flickers in brightness. With the fix on, it should stay even.";
        brush->SetColor(D2D1::ColorF(1, 1, 1, 0.75f));
        t.target->DrawText(how.c_str(), (UINT32)how.size(), t.body, D2D1::RectF(panel.left + 28 * s, panel.top + 68 * s, panel.right - 28 * s, panel.top + 130 * s), brush);
        brush->SetColor(D2D1::ColorF(1, 1, 1, 0.95f));
        t.target->DrawText(text.c_str(), (UINT32)text.size(), t.body, D2D1::RectF(panel.left + 28 * s, panel.top + 138 * s, panel.right - 28 * s, panel.bottom - 16 * s), brush);
    }
    brush->Release();
    t.target->EndDraw();
}

DWORD WINAPI Run(LPVOID parameter) {
    Test& t = *(Test*)parameter;
    g_test = &t;
    QueryPerformanceFrequency(&t.frequency);
    t.rng ^= GetTickCount();

    // full screen on the monitor the cursor is on
    POINT cursor;
    GetCursorPos(&cursor);
    MONITORINFO monitor = {};
    monitor.cbSize = sizeof monitor;
    GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY), &monitor);
    const RECT& r = monitor.rcMonitor;
    t.width = r.right - r.left;
    t.height = r.bottom - r.top;
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = t.instance;
    wc.lpszClassName = kClass;
    wc.hIcon = LoadIconW(t.instance, MAKEINTRESOURCEW(1));
    RegisterClassExW(&wc);
    t.window = CreateWindowExW(0, kClass, L"Flickerless flicker test", WS_POPUP, r.left, r.top, t.width, t.height, nullptr,
                               nullptr, t.instance, nullptr);
    bool ok = t.window && CreateDevice(t);
    if (!ok) {
        Log(L"flicker test: Direct3D 11 could not be set up on this display");
        if (t.window) DestroyWindow(t.window);
        Release(t);
        MessageBoxW(nullptr, L"The flicker test could not start: Direct3D 11 is not available on this display.", L"Flickerless",
                    MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
        g_test = nullptr;
        delete &t;
        InterlockedExchange(&g_running, 0);
        return 0;
    }
    g_window = t.window;
    ShowWindow(t.window, SW_SHOW);
    SetForegroundWindow(t.window);
    Log(L"flicker test: started, %dx%d, tearing %ls", t.width, t.height, t.tearing ? L"allowed (VRR follows each frame)" : L"not available");
    Tell(t, kStarted, (LPARAM)t.window);
    Tell(t, kFix, t.fix);

    timeBeginPeriod(1);
    t.startTime = Now(t);
    double next = Now(t);
    while (!t.quit) {
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) t.quit = true;
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (t.quit) break;
        Draw(t, MeasuredFps(t));
        next += NextInterval(t, next);
        double now = Now(t);
        if (next < now - 0.1) next = now;   // fell behind (window hidden, say): start afresh
        Wait(t, next);
        HRESULT hr = t.swap->Present(0, t.tearing ? DXGI_PRESENT_ALLOW_TEARING : 0);
        t.presents[t.presentCount++ % 128] = Now(t);
        if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
            Log(L"flicker test: the graphics device was lost, ending the test");
            break;
        }
    }
    timeEndPeriod(1);
    Log(L"flicker test: ended");
    g_window = nullptr;
    Release(t);
    DestroyWindow(t.window);
    Tell(t, kEnded, 0);
    g_test = nullptr;
    delete &t;
    InterlockedExchange(&g_running, 0);
    return 0;
}

}  // namespace

void Start(HINSTANCE instance, HWND app) {
    EnsureLock();
    if (InterlockedCompareExchange(&g_running, 1, 0) != 0) {
        if (g_window) SetForegroundWindow(g_window);
        return;
    }
    Test* t = new Test();
    t->instance = instance;
    t->app = app;
    HANDLE thread = CreateThread(nullptr, 0, Run, t, 0, nullptr);
    if (thread) CloseHandle(thread);
    else {
        delete t;
        InterlockedExchange(&g_running, 0);
    }
}

bool Running() { return g_running != 0; }

void Stop() {
    HWND window = g_window;
    if (window) PostMessageW(window, WM_CLOSE, 0, 0);
}

void SetStatus(const std::wstring& fix, const std::wstring& floor, const std::wstring& driver) {
    EnsureLock();
    EnterCriticalSection(&g_lock);
    g_fix = fix;
    g_floor = floor;
    g_driver = driver;
    LeaveCriticalSection(&g_lock);
}

}  // namespace flicker_test
