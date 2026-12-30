// Flickerless: the in-game overlay. See overlay.h.
#include "overlay.h"

#include <windows.h>
#include <gdiplus.h>

#include <algorithm>

#include "util.h"

using namespace Gdiplus;

namespace overlay {
namespace {

const wchar_t kClass[] = L"FlickerlessOverlay";
HWND g_window = nullptr;
ULONG_PTR g_gdiplus = 0;
std::wstring g_device, g_text, g_note;
Dot g_dot = Dot::None;

LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCHITTEST) return HTTRANSPARENT;   // clicks go through to the game
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(window, message, wParam, lParam);
}

bool Create() {
    if (g_window) return true;
    if (!g_gdiplus) {
        GdiplusStartupInput input;
        GdiplusStartup(&g_gdiplus, &input, nullptr);
    }
    WNDCLASSW wc = {};
    wc.lpfnWndProc = Proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kClass;
    RegisterClassW(&wc);
    g_window = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kClass,
                               L"Flickerless overlay", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, wc.hInstance, nullptr);
    return g_window != nullptr;
}

// The top left corner of that screen, and its scale (1.0 at 96 dpi).
void Corner(const std::wstring& device, POINT* at, double* scale) {
    *at = { 0, 0 };
    *scale = 1.0;
    DEVMODEW mode = {};
    mode.dmSize = sizeof(mode);
    if (EnumDisplaySettingsW(device.c_str(), ENUM_CURRENT_SETTINGS, &mode)) *at = { mode.dmPosition.x, mode.dmPosition.y };
    HMONITOR monitor = MonitorFromPoint({ at->x + 1, at->y + 1 }, MONITOR_DEFAULTTOPRIMARY);
    *scale = MonitorDpi(monitor) / 96.0;
}

void Draw() {
    if (!g_window) return;
    POINT corner;
    double scale;
    Corner(g_device, &corner, &scale);
    auto S = [&](double v) { return (REAL)(v * scale); };

    FontFamily segoe(L"Segoe UI");
    // without Segoe UI (not on every Windows edition) the generic sans serif font
    const FontFamily* family = segoe.GetLastStatus() == Ok ? &segoe : FontFamily::GenericSansSerif();
    Font big(family, S(22), FontStyleBold, UnitPixel);
    Font small(family, S(11), FontStyleRegular, UnitPixel);
    RectF bigBox, smallBox;
    {
        Bitmap probe(1, 1);
        Graphics measure(&probe);
        measure.MeasureString(g_text.c_str(), -1, &big, PointF(0, 0), &bigBox);
        if (!g_note.empty()) measure.MeasureString(g_note.c_str(), -1, &small, PointF(0, 0), &smallBox);
    }
    REAL pad = S(10);
    REAL dotRoom = g_dot == Dot::None ? 0 : S(18);
    int width = (int)(std::max(dotRoom + bigBox.Width, smallBox.Width) + pad * 2 + 1);
    int height = (int)(bigBox.Height + (g_note.empty() ? 0 : smallBox.Height) + pad * 1.6f + 1);

    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = SelectObject(dc, bitmap);
    {
        Bitmap canvas(width, height, width * 4, PixelFormat32bppPARGB, (BYTE*)bits);
        Graphics g(&canvas);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        g.Clear(Color(0, 0, 0, 0));
        // a dark rounded badge, see-through enough not to hide the game
        REAL r = S(8), w = (REAL)width - 1, h = (REAL)height - 1;
        GraphicsPath path;
        path.AddArc(0.0f, 0.0f, r * 2, r * 2, 180, 90);
        path.AddArc(w - r * 2, 0.0f, r * 2, r * 2, 270, 90);
        path.AddArc(w - r * 2, h - r * 2, r * 2, r * 2, 0, 90);
        path.AddArc(0.0f, h - r * 2, r * 2, r * 2, 90, 90);
        path.CloseFigure();
        SolidBrush fill(Color(170, 16, 16, 20));
        g.FillPath(&fill, &path);
        SolidBrush text(Color(255, 255, 255, 255)), note(Color(220, 190, 190, 200));
        if (g_dot != Dot::None) {
            SolidBrush colour(g_dot == Dot::Green ? Color(255, 46, 204, 64) : Color(255, 255, 149, 0));
            REAL d = S(12);
            g.FillEllipse(&colour, pad + S(2), pad * 0.6f + (bigBox.Height - d) / 2, d, d);
        }
        g.DrawString(g_text.c_str(), -1, &big, PointF(pad + dotRoom, pad * 0.6f), &text);
        if (!g_note.empty()) g.DrawString(g_note.c_str(), -1, &small, PointF(pad, pad * 0.6f + bigBox.Height - S(2)), &note);
    }
    POINT at = { corner.x + (LONG)S(16), corner.y + (LONG)S(16) }, from = { 0, 0 };
    SIZE size = { width, height };
    BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(g_window, screen, &at, &size, dc, &from, 0, &blend, ULW_ALPHA);
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
    // a game in borderless mode may be topmost too: put the badge back on top of it
    SetWindowPos(g_window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

}  // namespace

void Show(const std::wstring& device, const std::wstring& text, const std::wstring& note, Dot dot) {
    bool wasVisible = Visible();
    bool moved = device != g_device;
    if (wasVisible && !moved && text == g_text && note == g_note && dot == g_dot) {
        SetWindowPos(g_window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        return;
    }
    if (!Create()) return;
    g_device = device;
    g_text = text;
    g_note = note;
    bool dotChanged = dot != g_dot;
    g_dot = dot;
    Draw();
    if (dotChanged || !wasVisible)
        Log(L"overlay: %ls%ls%ls", dot == Dot::Green ? L"green dot" : dot == Dot::Orange ? L"orange dot" : L"no dot", note.empty() ? L"" : L", ",
            note.c_str());
    if (!wasVisible || moved) Log(L"overlay: shown on %ls: %ls", device.c_str(), text.c_str());
}

void Hide() {
    if (!Visible()) return;
    ShowWindow(g_window, SW_HIDE);
    g_device.clear();
    Log(L"overlay: hidden");
}

bool Visible() { return g_window && IsWindowVisible(g_window); }

void Shutdown() {
    if (g_window) DestroyWindow(g_window);
    g_window = nullptr;
    if (g_gdiplus) GdiplusShutdown(g_gdiplus);
    g_gdiplus = 0;
}

}  // namespace overlay
