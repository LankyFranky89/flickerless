// Flickerless: the main window (see ui.h). Drawn by hand in the style of Windows 11: GDI+
// for smooth shapes, GDI for ClearType text, the system's light or dark theme and accent
// colour, and the Segoe Fluent Icons font where Windows has it.
#include "ui.h"
#include "config.h"
#include "games.h"
#include "update_core.h"
#include "util.h"

#include <windows.h>
#include <windowsx.h>
#include <objidl.h>
#include <shellapi.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <dwmapi.h>
#include <gdiplus.h>

#include <algorithm>
#include <map>
#include <memory>
#include <set>

namespace ui {
namespace {

using namespace Gdiplus;

const wchar_t* kClass = L"FlickerlessWindow";
const UINT WM_SCAN_DONE = WM_APP + 20;   // wParam: scan number, lParam: ScanResult*
const int kSearchId = 10;
const int kRenameId = 11;

enum Tab { TabGames, TabPrograms, TabMonitors, TabSettings, TabCount };

enum Kind {
    HitNone,
    HitTab,          // a: tab
    HitToggle,       // a: game index (b 0), a setting (b 1), or a screen (b 2)
    HitPill,         // a: game index (b 0) or list index (b 1): how far the rate may drop
    HitExeMenu,      // a: game index: which exe is the game's
    HitButton,       // a: Button
    HitRemove,       // a: list index (programs)
    HitRemoveAdded,  // a: index in the games the user added
    HitThumb,        // the scroll bar's thumb
    HitRow,          // a: game index: the rest of a game's row (right-click: its menu)
    HitName,         // a: game index: its name (double-click: rename)
};
enum Button { BtnRescan, BtnAddGame, BtnAddProgram, BtnEditList, BtnOpenLog, BtnOpenFolder, BtnFlickerTest, BtnCheckUpdate, BtnInstallUpdate, BtnCopyCommand };
enum Setting { SettingFix, SettingAutostart, SettingNotify, SettingAutoUpdate, SettingOverlay };

struct Hit {
    RECT r;
    Kind kind;
    int a, b;
};
bool Same(const Hit& x, Kind kind, int a, int b) { return x.kind == kind && x.a == a && x.b == b; }

struct Theme {
    bool dark = false;
    COLORREF bg, card, cardHover, stroke, input, text, text2, text3, accent, onAccent, toggleOffKnob;
};

// What a scan hands the window: the games, and each one's icon (null where its exe has none).
struct ScanResult {
    std::vector<games::Game> games;
    std::vector<HICON> icons;
};

struct State {
    HINSTANCE instance = nullptr;
    HWND window = nullptr, search = nullptr;
    HWND rename = nullptr;     // the edit box over a game's name while it is renamed
    int renaming = -1;         // that game's index
    HWND sink = nullptr;   // a hidden window that receives scan results, open or closed
    UINT dpi = 96;
    Theme t;
    HBRUSH inputBrush = nullptr;
    HFONT title = nullptr, body = nullptr, strong = nullptr, small = nullptr, tabFont = nullptr, icon = nullptr, iconSmall = nullptr;
    bool iconFont = false;
    ULONG_PTR gdiplus = 0;
    bool comReady = false;

    int tab = TabGames;
    int scroll[TabCount] = {};
    int contentHeight = 0;     // of the scrolling part of the current page
    RECT listArea = {};        // where the scrolling part is drawn
    std::vector<Hit> hits;
    Hit hover = { {}, HitNone, 0, 0 };
    bool tracking = false;
    bool dragging = false;
    int dragY = 0, dragScroll = 0;
    bool searchFocused = false;
    std::wstring filter;

    std::vector<games::Game> games;   // the last scan, kept while the window is closed
    std::vector<HICON> icons;         // games[i]'s icon, or null
    bool scanning = false, scanned = false;
    unsigned scanNumber = 0;
    std::map<std::wstring, std::wstring> chosenExe;   // game folder -> exe picked for it while it is off
};
State s;

int S(int v) { return MulDiv(v, (int)s.dpi, 96); }

// ---------------------------------------------------------------- theme

COLORREF Mix(COLORREF a, COLORREF b, double t) {
    return RGB((int)(GetRValue(a) * (1 - t) + GetRValue(b) * t), (int)(GetGValue(a) * (1 - t) + GetGValue(b) * t),
               (int)(GetBValue(a) * (1 - t) + GetBValue(b) * t));
}

bool SystemDark() {
    DWORD value = 1, size = sizeof value;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme",
                     RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS)
        return false;
    return value == 0;
}

// The accent colour as Windows 11 uses it: a light shade on dark backgrounds, a dark one on light.
COLORREF Accent(bool dark) {
    BYTE palette[32];
    DWORD size = sizeof palette;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent", L"AccentPalette",
                     RRF_RT_REG_BINARY, nullptr, palette, &size) == ERROR_SUCCESS && size >= 32) {
        int i = dark ? 1 : 4;   // "light 2" or "dark 1"
        return RGB(palette[i * 4], palette[i * 4 + 1], palette[i * 4 + 2]);
    }
    return dark ? RGB(0x60, 0xCD, 0xFF) : RGB(0x00, 0x5F, 0xB8);
}

void LoadTheme() {
    Theme& t = s.t;
    t.dark = SystemDark();
    if (t.dark) {
        t.bg = RGB(0x20, 0x20, 0x20);
        t.card = RGB(0x2B, 0x2B, 0x2B);
        t.cardHover = RGB(0x32, 0x32, 0x32);
        t.stroke = RGB(0x1C, 0x1C, 0x1C);
        t.input = RGB(0x2D, 0x2D, 0x2D);
        t.text = RGB(0xFF, 0xFF, 0xFF);
        t.text2 = RGB(0xC5, 0xC5, 0xC5);
        t.text3 = RGB(0x9A, 0x9A, 0x9A);
        t.onAccent = RGB(0x00, 0x00, 0x00);
        t.toggleOffKnob = RGB(0xCE, 0xCE, 0xCE);
    } else {
        t.bg = RGB(0xF3, 0xF3, 0xF3);
        t.card = RGB(0xFB, 0xFB, 0xFB);
        t.cardHover = RGB(0xF6, 0xF6, 0xF6);
        t.stroke = RGB(0xE5, 0xE5, 0xE5);
        t.input = RGB(0xFF, 0xFF, 0xFF);
        t.text = RGB(0x1A, 0x1A, 0x1A);
        t.text2 = RGB(0x5D, 0x5D, 0x5D);
        t.text3 = RGB(0x8A, 0x8A, 0x8A);
        t.onAccent = RGB(0xFF, 0xFF, 0xFF);
        t.toggleOffKnob = RGB(0x5D, 0x5D, 0x5D);
    }
    t.accent = Accent(t.dark);
    if (s.inputBrush) DeleteObject(s.inputBrush);
    s.inputBrush = CreateSolidBrush(t.input);
}

// Dark title bar, rounded corners, and a caption in the window's own colour (Windows 11).
void ApplyFrame() {
    BOOL dark = s.t.dark;
    DwmSetWindowAttribute(s.window, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
    int round = 2 /* DWMWCP_ROUND */;
    DwmSetWindowAttribute(s.window, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round, sizeof round);
    COLORREF caption = s.t.bg;
    DwmSetWindowAttribute(s.window, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof caption);
}

// Popup menus in the dark theme too. Undocumented uxtheme entries that Windows 10 1903 and
// later have; where they are missing the menus simply stay light.
void DarkMenus(bool dark) {
    HMODULE uxtheme = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!uxtheme) return;
    typedef int(WINAPI * SetMode)(int);
    typedef void(WINAPI * Flush)();
    auto setMode = (SetMode)(void*)GetProcAddress(uxtheme, MAKEINTRESOURCEA(135));
    auto flush = (Flush)(void*)GetProcAddress(uxtheme, MAKEINTRESOURCEA(136));
    if (setMode) setMode(dark ? 2 /* force dark */ : 3 /* force light */);
    if (flush) flush();
}

bool FontExists(const wchar_t* face) {
    LOGFONTW font = {};
    font.lfCharSet = DEFAULT_CHARSET;
    lstrcpynW(font.lfFaceName, face, LF_FACESIZE);
    bool found = false;
    HDC dc = GetDC(nullptr);
    EnumFontFamiliesExW(dc, &font, [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM p) -> int { *(bool*)p = true; return 0; },
                        (LPARAM)&found, 0);
    ReleaseDC(nullptr, dc);
    return found;
}

void LoadFonts() {
    for (HFONT f : { s.title, s.body, s.strong, s.small, s.tabFont, s.icon, s.iconSmall })
        if (f) DeleteObject(f);
    static const wchar_t* text = FontExists(L"Segoe UI Variable Text") ? L"Segoe UI Variable Text" : L"Segoe UI";
    static const wchar_t* display = FontExists(L"Segoe UI Variable Display") ? L"Segoe UI Variable Display" : L"Segoe UI";
    static const wchar_t* icons = FontExists(L"Segoe Fluent Icons") ? L"Segoe Fluent Icons"
                                : FontExists(L"Segoe MDL2 Assets") ? L"Segoe MDL2 Assets" : nullptr;
    auto make = [](int px, int weight, const wchar_t* face) {
        return CreateFontW(-S(px), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
    };
    s.title = make(28, FW_SEMIBOLD, display);
    s.body = make(14, FW_NORMAL, text);
    s.strong = make(14, FW_SEMIBOLD, text);
    s.small = make(12, FW_NORMAL, text);
    s.tabFont = make(14, FW_NORMAL, text);
    s.iconFont = icons != nullptr;
    s.icon = make(16, FW_NORMAL, icons ? icons : text);
    s.iconSmall = make(10, FW_NORMAL, icons ? icons : text);
    if (s.search) SendMessageW(s.search, WM_SETFONT, (WPARAM)s.body, TRUE);
}

// Icons from Segoe Fluent Icons, with plain characters where the font is missing.
const wchar_t* Glyph(wchar_t icon, const wchar_t* fallback) {
    static wchar_t buffer[8][2];
    static int next = 0;
    if (!s.iconFont) return fallback;
    wchar_t* out = buffer[next++ % 8];
    out[0] = icon;
    out[1] = 0;
    return out;
}
const wchar_t* kChevron() { return Glyph(0xE70D, L"\x25BE"); }
const wchar_t* kSearch() { return Glyph(0xE721, L""); }
const wchar_t* kRefresh() { return Glyph(0xE72C, L""); }
const wchar_t* kAdd() { return Glyph(0xE710, L"+"); }
const wchar_t* kDelete() { return Glyph(0xE74D, L"\x2715"); }

// ---------------------------------------------------------------- drawing

Color C(COLORREF c, BYTE alpha = 255) { return Color(alpha, GetRValue(c), GetGValue(c), GetBValue(c)); }

struct Painter {
    HDC dc;
    Graphics g;
    explicit Painter(HDC hdc) : dc(hdc), g(hdc) {
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        SetBkMode(dc, TRANSPARENT);
    }

    static void Rounded(GraphicsPath& path, REAL x, REAL y, REAL w, REAL h, REAL r) {
        REAL d = std::min(r * 2, std::min(w, h));
        path.AddArc(x, y, d, d, 180, 90);
        path.AddArc(x + w - d, y, d, d, 270, 90);
        path.AddArc(x + w - d, y + h - d, d, d, 0, 90);
        path.AddArc(x, y + h - d, d, d, 90, 90);
        path.CloseFigure();
    }

    void Box(const RECT& r, int radius, COLORREF fill, COLORREF stroke, bool withStroke = true, BYTE alpha = 255) {
        GraphicsPath path;
        Rounded(path, (REAL)r.left + 0.5f, (REAL)r.top + 0.5f, (REAL)(r.right - r.left) - 1, (REAL)(r.bottom - r.top) - 1, (REAL)radius);
        SolidBrush brush(C(fill, alpha));
        g.FillPath(&brush, &path);
        if (withStroke) {
            Pen pen(C(stroke, alpha), 1.0f);
            g.DrawPath(&pen, &path);
        }
    }

    void Circle(REAL cx, REAL cy, REAL radius, COLORREF fill) {
        SolidBrush brush(C(fill));
        g.FillEllipse(&brush, cx - radius, cy - radius, radius * 2, radius * 2);
    }

    // Splits text into lines no wider than `width`, at spaces (a word longer than a line
    // stands on a line of its own). Done here rather than by DrawText, so that measuring
    // and drawing always agree.
    std::vector<std::wstring> Wrap(const std::wstring& text, int width, HFONT font) {
        std::vector<std::wstring> lines;
        HGDIOBJ old = SelectObject(dc, font);
        std::wstring line;
        size_t pos = 0;
        while (pos < text.size()) {
            size_t end = text.find(L' ', pos);
            if (end == std::wstring::npos) end = text.size();
            std::wstring word = text.substr(pos, end - pos);
            pos = end + 1;
            std::wstring tried = line.empty() ? word : line + L" " + word;
            SIZE size = {};
            GetTextExtentPoint32W(dc, tried.c_str(), (int)tried.size(), &size);
            if (size.cx > width && !line.empty()) {
                lines.push_back(line);
                line = word;
            } else {
                line = tried;
            }
        }
        if (!line.empty()) lines.push_back(line);
        SelectObject(dc, old);
        return lines;
    }

    int LineHeight(HFONT font) {
        HGDIOBJ old = SelectObject(dc, font);
        TEXTMETRICW tm = {};
        GetTextMetricsW(dc, &tm);
        SelectObject(dc, old);
        return tm.tmHeight + tm.tmExternalLeading;
    }

    // GDI text on top of what GDI+ has drawn so far. With DT_WORDBREAK: wrapped from the top.
    void Text(const std::wstring& text, RECT r, HFONT font, COLORREF color, UINT format = DT_LEFT | DT_VCENTER | DT_SINGLELINE) {
        g.Flush(FlushIntentionSync);
        if (format & DT_WORDBREAK) {
            int lineH = LineHeight(font), y = r.top;
            for (const std::wstring& line : Wrap(text, r.right - r.left, font)) {
                // measured to fit, so never cut: a renderer can draw a few pixels wider than it measures
                Text(line, { r.left, y, r.right, y + lineH }, font, color, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOCLIP);
                y += lineH;
            }
            return;
        }
        HGDIOBJ old = SelectObject(dc, font);
        SetTextColor(dc, color);
        if (!(format & (DT_PATH_ELLIPSIS | DT_NOCLIP))) format |= DT_END_ELLIPSIS;
        DrawTextW(dc, text.c_str(), (int)text.size(), &r, format | DT_NOPREFIX);
        SelectObject(dc, old);
    }

    int Width(const std::wstring& text, HFONT font) {
        HGDIOBJ old = SelectObject(dc, font);
        SIZE size = {};
        GetTextExtentPoint32W(dc, text.c_str(), (int)text.size(), &size);
        SelectObject(dc, old);
        return size.cx;
    }

    // Height of wrapped text in a given width.
    int Height(const std::wstring& text, int width, HFONT font) { return (int)Wrap(text, width, font).size() * LineHeight(font); }
};

bool Hovered(Kind kind, int a, int b = 0) { return Same(s.hover, kind, a, b); }

void AddHit(const RECT& r, Kind kind, int a, int b = 0) { s.hits.push_back({ r, kind, a, b }); }

// A Windows 11 toggle switch with "On" or "Off" to its left. Returns the left edge used.
int DrawToggle(Painter& p, int right, int centerY, bool on, bool enabled, Kind kind, int a, int b) {
    int w = S(40), h = S(20);
    RECT r = { right - w, centerY - h / 2, right, centerY + h / 2 };
    bool hot = enabled && Hovered(kind, a, b);
    BYTE alpha = enabled ? 255 : 110;
    GraphicsPath path;
    Painter::Rounded(path, (REAL)r.left + 0.5f, (REAL)r.top + 0.5f, (REAL)w - 1, (REAL)h - 1, (REAL)h / 2);
    if (on) {
        SolidBrush fill(C(hot ? Mix(s.t.accent, s.t.dark ? RGB(0, 0, 0) : RGB(255, 255, 255), 0.1) : s.t.accent, alpha));
        p.g.FillPath(&fill, &path);
    } else {
        SolidBrush fill(C(hot ? s.t.cardHover : s.t.card, alpha));
        p.g.FillPath(&fill, &path);
        Pen pen(C(s.t.text2, alpha), 1.0f);
        p.g.DrawPath(&pen, &path);
    }
    REAL knob = (REAL)S(hot ? 7 : 6);
    REAL cx = on ? (REAL)(r.right - h / 2) : (REAL)(r.left + h / 2);
    SolidBrush knobBrush(C(on ? s.t.onAccent : s.t.toggleOffKnob, alpha));
    p.g.FillEllipse(&knobBrush, cx - knob, (REAL)centerY - knob, knob * 2, knob * 2);
    std::wstring label = on ? L"On" : L"Off";
    int lw = p.Width(L"Off", s.body);
    RECT lr = { r.left - S(12) - lw, r.top - S(4), r.left - S(12), r.bottom + S(4) };
    p.Text(label, lr, s.body, enabled ? s.t.text : s.t.text3, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    RECT hit = { lr.left - S(4), r.top - S(6), r.right + S(4), r.bottom + S(6) };
    if (enabled) AddHit(hit, kind, a, b);
    return lr.left;
}

// A standard button (or, with a chevron, a drop-down button). Returns its left edge.
int DrawButton(Painter& p, int right, int centerY, const std::wstring& text, const wchar_t* icon, bool chevron, Kind kind, int a,
               int b = 0, int height = 32) {
    int h = S(height);
    int textW = p.Width(text, s.body);
    int iconW = icon && *icon ? S(16) + S(8) : 0;
    int chevronW = chevron ? S(8) + S(12) : 0;
    int w = S(12) + iconW + textW + chevronW + S(12);
    RECT r = { right - w, centerY - h / 2, right, centerY + h / 2 };
    bool hot = Hovered(kind, a, b);
    p.Box(r, S(4), hot ? s.t.cardHover : (s.t.dark ? RGB(0x37, 0x37, 0x37) : RGB(0xFE, 0xFE, 0xFE)),
          s.t.dark ? RGB(0x40, 0x40, 0x40) : RGB(0xD9, 0xD9, 0xD9));
    int x = r.left + S(12);
    if (iconW) {
        p.Text(icon, { x, r.top, x + S(16), r.bottom }, s.icon, s.t.text, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        x += iconW;
    }
    p.Text(text, { x, r.top, x + textW + S(2), r.bottom }, s.body, s.t.text);
    if (chevron) p.Text(kChevron(), { r.right - S(12) - S(12), r.top, r.right - S(12), r.bottom }, s.iconSmall, s.t.text2,
                        DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    AddHit(r, kind, a, b);
    return r.left;
}

// A card: the rounded panel each row sits on.
void DrawCard(Painter& p, const RECT& r) { p.Box(r, S(6), s.t.card, s.t.dark ? RGB(0x1D, 0x1D, 0x1D) : RGB(0xE5, 0xE5, 0xE5)); }

// ---------------------------------------------------------------- what the pages show

// The exe of this game that is on the fix list, "" if none is.
std::wstring ListedExe(const games::Game& game, const std::vector<core::App>& apps) {
    for (const std::wstring& exe : game.exes)
        if (core::FindApp(apps, exe)) return exe;
    return L"";
}

std::wstring ChosenExe(const games::Game& game) {
    auto it = s.chosenExe.find(game.folder);
    if (it != s.chosenExe.end() && std::find(game.exes.begin(), game.exes.end(), it->second) != game.exes.end()) return it->second;
    return game.exes[0];
}

// The game's name as shown: the user's own, or the one found.
std::wstring Shown(const games::Game& game) {
    std::wstring own = host::GameName(game.folder);
    return own.empty() ? game.name : own;
}

bool MatchesFilter(const games::Game& game) {
    if (s.filter.empty()) return true;
    std::wstring f = Lower(s.filter);
    return Lower(Shown(game)).find(f) != std::wstring::npos || Lower(game.exes[0]).find(f) != std::wstring::npos ||
           Lower(games::SourceName(game.source)).find(f) != std::wstring::npos;
}

// Programs on the list that are not one of the games found.
std::vector<core::App> OtherPrograms(const std::vector<core::App>& apps) {
    std::set<std::wstring> gameExes;
    for (const games::Game& game : s.games)
        for (const std::wstring& exe : game.exes) gameExes.insert(exe);
    std::vector<core::App> others;
    for (const core::App& app : apps)
        if (!gameExes.count(app.exe)) others.push_back(app);
    return others;
}

// ---------------------------------------------------------------- scanning

const int kIconPx = 48;   // drawn at 32 px, sharp up to 150 % scaling

DWORD WINAPI ScanThread(LPVOID parameter) {
    auto* job = (std::pair<unsigned, std::vector<std::wstring>>*)parameter;
    auto* found = new ScanResult();
    found->games = games::Scan(job->second);
    for (const games::Game& game : found->games) {
        HICON icon = nullptr;
        for (const std::wstring& path : game.paths) {   // the likeliest exe first; a starter exe often has the icon
            if (SHDefExtractIconW(path.c_str(), 0, 0, &icon, nullptr, MAKELONG(kIconPx, 0)) == S_OK && icon) break;
            icon = nullptr;
        }
        found->icons.push_back(icon);
    }
    HWND window = s.sink;
    if (!window || !PostMessageW(window, WM_SCAN_DONE, job->first, (LPARAM)found)) {
        for (HICON icon : found->icons)
            if (icon) DestroyIcon(icon);
        delete found;
    }
    delete job;
    return 0;
}

void StartScan() {
    if (s.scanning || !s.sink) return;
    s.scanning = true;
    auto* job = new std::pair<unsigned, std::vector<std::wstring>>(++s.scanNumber, host::AddedGames());
    HANDLE thread = CreateThread(nullptr, 0, ScanThread, job, 0, nullptr);
    if (thread) CloseHandle(thread);
    else {
        delete job;
        s.scanning = false;
    }
    if (s.window) InvalidateRect(s.window, nullptr, FALSE);
}

// ---------------------------------------------------------------- pages

const int kMargin = 24;

// Top of the window: title, what was found, and the page tabs. Returns where content starts.
int DrawHeader(Painter& p, const RECT& client) {
    int x = S(kMargin);
    p.Text(L"Flickerless", { x, S(18), client.right - x, S(18) + S(40) }, s.title, s.t.text);
    p.Text(host::Status(), { x, S(58), client.right - x, S(58) + S(20) }, s.small, s.t.text2);
    static const wchar_t* kTabs[] = { L"Games", L"Programs", L"Monitors", L"Settings" };
    int tx = x, top = S(92), h = S(36);
    for (int i = 0; i < TabCount; i++) {
        int w = p.Width(kTabs[i], s.strong);   // room for the bold label of the selected tab
        RECT r = { tx - S(8), top, tx + w + S(8), top + h };
        bool selected = s.tab == i;
        if (!selected && Hovered(HitTab, i)) p.Box(r, S(4), s.t.cardHover, 0, false);
        p.Text(kTabs[i], { tx, top, tx + w + S(2), top + h }, selected ? s.strong : s.tabFont, selected || Hovered(HitTab, i) ? s.t.text : s.t.text2);
        if (selected) {
            int bw = S(16), cx = (r.left + r.right) / 2;
            p.Box({ cx - bw / 2, top + h - S(3), cx + bw / 2, top + h }, S(1), s.t.accent, 0, false);
        }
        AddHit(r, HitTab, i);
        tx += w + S(24);
    }
    return top + h + S(16);
}

// The scroll bar of the scrolling part, when it does not fit.
void DrawScrollBar(Painter& p) {
    const RECT& a = s.listArea;
    int visible = a.bottom - a.top;
    if (s.contentHeight <= visible) return;
    int track = visible - S(8);
    int thumb = std::max(S(32), track * visible / s.contentHeight);
    int range = s.contentHeight - visible;
    int y = a.top + S(4) + (track - thumb) * s.scroll[s.tab] / std::max(1, range);
    bool hot = Hovered(HitThumb, 0) || s.dragging;
    int w = hot ? S(6) : S(3);
    int x = a.right + S(10);
    p.Box({ x - w / 2, y, x + w / 2 + 1, y + thumb }, w, s.t.text3, 0, false, hot ? 255 : 160);
    AddHit({ x - S(8), y, x + S(8), y + thumb }, HitThumb, 0);
}

// One line of grey text in the content area, wrapped.
int DrawNote(Painter& p, int y, int left, int right, const std::wstring& text, COLORREF color) {
    int h = p.Height(text, right - left, s.body);
    p.Text(text, { left, y, right, y + h }, s.body, color, DT_LEFT | DT_TOP | DT_WORDBREAK);
    return y + h;
}

void DrawGames(Painter& p, const RECT& client, int top) {
    int left = S(kMargin), right = client.right - S(kMargin);
    std::vector<core::App> apps = host::Apps();

    // toolbar: search box, then the buttons on the right
    int barY = top + S(16);
    int bx = DrawButton(p, right, barY, L"Add game", kAdd(), false, HitButton, BtnAddGame);
    bx = DrawButton(p, bx - S(8), barY, s.scanning ? L"Looking..." : L"Look again", kRefresh(), false, HitButton, BtnRescan);
    RECT box = { left, top, std::min(left + S(320), bx - S(16)), top + S(32) };
    p.Box(box, S(4), s.t.input, s.t.dark ? RGB(0x3A, 0x3A, 0x3A) : RGB(0xD9, 0xD9, 0xD9));
    if (s.searchFocused) p.Box({ box.left + S(1), box.bottom - S(2), box.right - S(1), box.bottom }, S(1), s.t.accent, 0, false);
    if (s.iconFont)
        p.Text(kSearch(), { box.right - S(32), box.top, box.right - S(8), box.bottom }, s.iconSmall, s.t.text2,
               DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (s.search) {
        TEXTMETRICW tm;
        HGDIOBJ old = SelectObject(p.dc, s.body);
        GetTextMetricsW(p.dc, &tm);
        SelectObject(p.dc, old);
        int eh = tm.tmHeight + S(2);
        RECT er = { box.left + S(11), (box.top + box.bottom - eh) / 2, box.right - S(36), (box.top + box.bottom - eh) / 2 + eh };
        RECT current;
        GetWindowRect(s.search, &current);
        MapWindowPoints(nullptr, s.window, (POINT*)&current, 2);
        if (!EqualRect(&current, &er)) MoveWindow(s.search, er.left, er.top, er.right - er.left, er.bottom - er.top, TRUE);
        if (!IsWindowVisible(s.search)) ShowWindow(s.search, SW_SHOWNA);
    }

    // a line about what is there
    int on = 0, shown = 0;
    for (const games::Game& game : s.games) {
        if (!ListedExe(game, apps).empty()) on++;
        if (MatchesFilter(game)) shown++;
    }
    std::wstring summary;
    if (s.games.empty()) summary = s.scanning ? L"Looking for your games..." : L"";
    else {
        summary = std::to_wstring(s.games.size()) + (s.games.size() == 1 ? L" game" : L" games") + L" found, " + std::to_wstring(on) +
                  L" with the fix on. Switch on the ones that flicker.";
        if (!host::FixOn() && host::NvidiaFound()) summary += L"  The fix itself is switched off in Settings.";
    }
    int y = top + S(48);
    p.Text(summary, { left, y, right, y + S(20) }, s.small, s.t.text2);
    y += S(28);

    // the list
    s.listArea = { left, y, right, client.bottom - S(16) };
    int rowH = S(64), gap = S(4);
    int count = 0;
    HRGN clip = CreateRectRgn(s.listArea.left - S(2), s.listArea.top, s.listArea.right + S(16), s.listArea.bottom);
    SelectClipRgn(p.dc, clip);
    p.g.SetClip(Rect(s.listArea.left - S(2), s.listArea.top, s.listArea.right - s.listArea.left + S(18), s.listArea.bottom - s.listArea.top));
    int ry = s.listArea.top - s.scroll[TabGames];
    bool canFloor = host::FloorChoices();
    std::vector<size_t> order(s.games.size());   // by the names shown, which the user may have changed
    std::vector<std::wstring> sortNames(s.games.size());
    for (size_t i = 0; i < s.games.size(); i++) {
        order[i] = i;
        sortNames[i] = Lower(Shown(s.games[i]));
    }
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return sortNames[a] < sortNames[b]; });
    for (size_t i : order) {
        const games::Game& game = s.games[i];
        if (!MatchesFilter(game)) continue;
        count++;
        RECT card = { left, ry, right, ry + rowH };
        ry += rowH + gap;
        if (card.bottom < s.listArea.top || card.top > s.listArea.bottom) continue;
        DrawCard(p, card);
        AddHit(card, HitRow, (int)i);   // first, so the controls on it are found before it
        std::wstring listed = ListedExe(game, apps);
        bool enabled = !listed.empty();
        std::wstring exe = enabled ? listed : ChosenExe(game);
        int cy = (card.top + card.bottom) / 2;
        int edge = DrawToggle(p, card.right - S(16), cy, enabled, true, HitToggle, (int)i, 0);
        const core::App* app = enabled ? core::FindApp(apps, listed) : nullptr;
        if (app && canFloor) edge = DrawButton(p, edge - S(16), cy, host::FloorShort(app->floor), nullptr, true, HitPill, (int)i, 0, 28);
        int textRight = edge - S(16);
        // the game's icon, or its first letter on a tile
        RECT iconBox = { card.left + S(16), cy - S(16), card.left + S(48), cy + S(16) };
        HICON icon = i < s.icons.size() ? s.icons[i] : nullptr;
        if (icon) {
            p.g.Flush(FlushIntentionSync);
            DrawIconEx(p.dc, iconBox.left, iconBox.top, icon, S(32), S(32), 0, nullptr, DI_NORMAL);
        } else {
            p.Box(iconBox, S(6), Mix(s.t.accent, s.t.card, 0.55), 0, false);
            std::wstring shownName = Shown(game);
            std::wstring letter = shownName.empty() ? L"?" : std::wstring(1, (wchar_t)towupper(shownName[0]));
            p.Text(letter, iconBox, s.strong, s.t.text, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        int textLeft = card.left + S(60);
        std::wstring name = Shown(game);
        RECT nameRect = { textLeft, card.top + S(12), std::min(textRight, textLeft + p.Width(name, s.strong) + S(4)), card.top + S(32) };
        if ((int)i == s.renaming && s.rename) {   // the edit box sits here
            RECT current;
            GetWindowRect(s.rename, &current);
            MapWindowPoints(nullptr, s.window, (POINT*)&current, 2);
            RECT want = { textLeft - S(4), card.top + S(9), textRight, card.top + S(34) };
            if (!EqualRect(&current, &want)) MoveWindow(s.rename, want.left, want.top, want.right - want.left, want.bottom - want.top, TRUE);
            if (card.top < s.listArea.top || card.bottom > s.listArea.bottom) ShowWindow(s.rename, SW_HIDE);
            else if (!IsWindowVisible(s.rename)) ShowWindow(s.rename, SW_SHOW);
        } else {
            p.Text(name, { textLeft, card.top + S(12), textRight, card.top + S(32) }, s.strong, s.t.text);
            if (!host::GameName(game.folder).empty() && nameRect.right + S(8) < textRight)   // a hint that it was renamed
                p.Text(L"(" + game.name + L")", { nameRect.right + S(4), card.top + S(12), textRight, card.top + S(32) }, s.small, s.t.text3);
        }
        AddHit(nameRect, HitName, (int)i);
        // "Steam  ·  eldenring.exe ⌄" with the exe as a link when there is a choice
        std::wstring source = std::wstring(games::SourceName(game.source)) + L"  \x00B7  ";
        int sx = textLeft, sy = card.top + S(34);
        int sw = p.Width(source, s.small);
        p.Text(source, { sx, sy, std::min(sx + sw + S(1), textRight), sy + S(18) }, s.small, s.t.text2);
        int ew = p.Width(exe, s.small);
        RECT er = { sx + sw, sy, std::min(sx + sw + ew + S(2), textRight), sy + S(18) };
        bool choice = game.exes.size() > 1;
        bool hot = choice && Hovered(HitExeMenu, (int)i);
        p.Text(exe, er, s.small, hot ? s.t.accent : s.t.text2);
        if (choice && er.right + S(14) <= textRight) {
            p.Text(kChevron(), { er.right + S(2), sy, er.right + S(14), sy + S(18) }, s.iconSmall, hot ? s.t.accent : s.t.text3,
                   DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            er.right += S(14);
        }
        if (choice) AddHit(er, HitExeMenu, (int)i);
    }
    s.contentHeight = ry + s.scroll[TabGames] - s.listArea.top;
    if (!count) {
        std::wstring empty;
        if (!s.filter.empty() && !s.games.empty()) empty = L"No game matches \"" + s.filter + L"\".";
        else if (!s.scanning && s.scanned)
            empty = L"No games were found in Steam, Epic Games, GOG, the EA app, Ubisoft Connect or the Xbox app. If your games are "
                    L"somewhere else, choose \"Add game\" and pick its exe.";
        if (!empty.empty()) DrawNote(p, s.listArea.top + S(8), left, right, empty, s.t.text2);
    }
    p.g.ResetClip();
    SelectClipRgn(p.dc, nullptr);
    DeleteObject(clip);
}

void DrawPrograms(Painter& p, const RECT& client, int top) {
    int left = S(kMargin), right = client.right - S(kMargin);
    std::vector<core::App> apps = host::Apps();
    std::vector<core::App> others = OtherPrograms(apps);
    int bx = DrawButton(p, right, top + S(16), L"Edit the list as text", nullptr, false, HitButton, BtnEditList);
    bx = DrawButton(p, bx - S(8), top + S(16), L"Add program", kAdd(), false, HitButton, BtnAddProgram);
    std::wstring hotkey = host::HotkeyText();
    std::wstring hint = L"Programs on the fix list that are not among your games, such as browsers and chat programs. "
                        L"They are kept steady at the full rate while they have focus.";
    if (!hotkey.empty()) hint += L" You can also click into one and press " + hotkey + L".";
    int noteBottom = DrawNote(p, top + S(4), left, bx - S(24), hint, s.t.text2);
    int y = std::max(top + S(48), noteBottom + S(16));

    s.listArea = { left, y, right, client.bottom - S(16) };
    int rowH = S(64), gap = S(4);
    HRGN clip = CreateRectRgn(s.listArea.left - S(2), s.listArea.top, s.listArea.right + S(16), s.listArea.bottom);
    SelectClipRgn(p.dc, clip);
    p.g.SetClip(Rect(s.listArea.left - S(2), s.listArea.top, s.listArea.right - s.listArea.left + S(18), s.listArea.bottom - s.listArea.top));
    int ry = s.listArea.top - s.scroll[TabPrograms];
    bool canFloor = host::FloorChoices();
    for (size_t i = 0; i < others.size(); i++) {
        const core::App& app = others[i];
        RECT card = { left, ry, right, ry + rowH };
        ry += rowH + gap;
        if (card.bottom < s.listArea.top || card.top > s.listArea.bottom) continue;
        DrawCard(p, card);
        int cy = (card.top + card.bottom) / 2;
        int edge = DrawButton(p, card.right - S(16), cy, L"Remove", kDelete(), false, HitRemove, (int)i, 0, 28);
        if (canFloor) edge = DrawButton(p, edge - S(8), cy, host::FloorShort(app.floor), nullptr, true, HitPill, (int)i, 1, 28);
        p.Text(app.exe, { card.left + S(16), card.top + S(12), edge - S(16), card.top + S(32) }, s.strong, s.t.text);
        p.Text(canFloor ? L"While it has focus: " + host::FloorShort(app.floor) : L"On the fix list",
               { card.left + S(16), card.top + S(34), edge - S(16), card.top + S(52) }, s.small, s.t.text2);
    }
    s.contentHeight = ry + s.scroll[TabPrograms] - s.listArea.top;
    if (others.empty()) DrawNote(p, s.listArea.top + S(8), left, right, L"No other programs are on the list.", s.t.text2);
    p.g.ResetClip();
    SelectClipRgn(p.dc, nullptr);
    DeleteObject(clip);
}

// A settings card: title and description on the left; returns the card for the caller's controls.
RECT SettingCard(Painter& p, int& y, int left, int right, const std::wstring& title, const std::wstring& text, int controlsWidth) {
    int textW = right - left - S(32) - controlsWidth;
    int h = std::max(S(68), S(16) + S(20) + p.Height(text, textW, s.small) + S(16));
    RECT card = { left, y, right, y + h };
    DrawCard(p, card);
    p.Text(title, { left + S(16), y + S(14), left + S(16) + textW, y + S(34) }, s.body, s.t.text);
    p.Text(text, { left + S(16), y + S(36), left + S(16) + textW, y + h }, s.small, s.t.text2, DT_LEFT | DT_TOP | DT_WORDBREAK);
    y += h + S(4);
    return card;
}

// The screens that can flicker (G-SYNC on), each with a switch. Screens without G-SYNC, such
// as a TV, are left out: there is nothing to reduce on them.
void DrawMonitors(Painter& p, const RECT& client, int top) {
    int left = S(kMargin), right = client.right - S(kMargin);
    s.listArea = { left, top, right, client.bottom - S(16) };
    HRGN clip = CreateRectRgn(s.listArea.left - S(2), s.listArea.top, s.listArea.right + S(16), s.listArea.bottom);
    SelectClipRgn(p.dc, clip);
    p.g.SetClip(Rect(s.listArea.left - S(2), s.listArea.top, s.listArea.right - s.listArea.left + S(18), s.listArea.bottom - s.listArea.top));
    int y = top - s.scroll[TabMonitors];

    std::vector<host::Screen> screens = host::Screens();
    if (!host::NvidiaFound())
        y = DrawNote(p, y, left, right, L"No NVIDIA graphics driver was found, so there are no screens to reduce flicker on.", s.t.text2);
    else if (screens.empty())
        y = DrawNote(p, y, left, right,
                     L"No screen with G-SYNC on was found. Switch G-SYNC on in the NVIDIA Control Panel (for windowed and full "
                     L"screen mode) and the screen shows up here.",
                     s.t.text2);
    else
        y = DrawNote(p, y, left, right,
                     screens.size() == 1 ? L"Your G-SYNC screen. Flicker is reduced on it while a game that is switched on is in front."
                                         : L"Your G-SYNC screens. Flicker is reduced on the screen the game is on; switch off any you "
                                           L"don't want it on.",
                     s.t.text2);
    y += S(12);
    for (size_t i = 0; i < screens.size(); i++) {
        const host::Screen& screen = screens[i];
        std::wstring text = screen.details + (screen.on ? L"" : L". Switched off: games on this screen are left as they are.");
        if (screen.on && !screen.now.empty()) text += L". " + screen.now + L".";
        RECT card = SettingCard(p, y, left, right, screen.name, text, S(110));
        DrawToggle(p, card.right - S(16), (card.top + card.bottom) / 2, screen.on, true, HitToggle, (int)i, 2);
    }
    y += S(8);
    s.contentHeight = y + s.scroll[TabMonitors] - top;
    p.g.ResetClip();
    SelectClipRgn(p.dc, nullptr);
    DeleteObject(clip);
}

// Puts text on the clipboard.
void CopyText(const std::wstring& text) {
    if (!OpenClipboard(s.window)) return;
    EmptyClipboard();
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (memory) {
        memcpy(GlobalLock(memory), text.c_str(), bytes);
        GlobalUnlock(memory);
        if (!SetClipboardData(CF_UNICODETEXT, memory)) GlobalFree(memory);
    }
    CloseClipboard();
}

void DrawSettings(Painter& p, const RECT& client, int top) {
    int left = S(kMargin), right = client.right - S(kMargin);
    s.listArea = { left, top, right, client.bottom - S(16) };
    HRGN clip = CreateRectRgn(s.listArea.left - S(2), s.listArea.top, s.listArea.right + S(16), s.listArea.bottom);
    SelectClipRgn(p.dc, clip);
    p.g.SetClip(Rect(s.listArea.left - S(2), s.listArea.top, s.listArea.right - s.listArea.left + S(18), s.listArea.bottom - s.listArea.top));
    int y = top - s.scroll[TabSettings];

    bool nvidia = host::NvidiaFound();
    RECT card = SettingCard(p, y, left, right, L"Reduce flicker",
                            nvidia ? L"While a game or program that is switched on has focus, the refresh rate is kept from dropping low "
                                     L"enough to flicker. G-SYNC stays on and the screen does not go black."
                                   : L"No NVIDIA graphics driver was found, so there is nothing to reduce flicker with on this PC.",
                            S(110));
    DrawToggle(p, card.right - S(16), (card.top + card.bottom) / 2, nvidia && host::FixOn(), nvidia, HitToggle, SettingFix, 1);

    card = SettingCard(p, y, left, right, L"Notifications",
                       L"A short notification when the fix starts or stops for a game or program.", S(110));
    DrawToggle(p, card.right - S(16), (card.top + card.bottom) / 2, host::NotifyOn(), true, HitToggle, SettingNotify, 1);

    std::wstring overlayNote = host::OverlayNote();
    card = SettingCard(p, y, left, right, L"In-game overlay",
                       L"Shows the screen's live refresh rate in the top left corner while a game that is switched on is in "
                       L"front. Works in windowed and borderless full screen mode, not in exclusive full screen." +
                           (overlayNote.empty() ? L"" : L" " + overlayNote),
                       S(overlayNote.find(L"PowerShell") != std::wstring::npos ? 270 : 110));
    {
        int cy = (card.top + card.bottom) / 2;
        int edge = DrawToggle(p, card.right - S(16), cy, host::OverlayOn(), true, HitToggle, SettingOverlay, 1);
        if (overlayNote.find(L"PowerShell") != std::wstring::npos)
            DrawButton(p, edge - S(16), cy, L"Copy command", nullptr, false, HitButton, BtnCopyCommand);
    }

    card = SettingCard(p, y, left, right, L"Flicker test",
                       L"A full-screen test that draws at an uneven frame rate over a grey screen, the way games flicker. "
                       L"Press Space in it to switch the fix on and off and see the difference. Esc ends it.",
                       S(150));
    DrawButton(p, card.right - S(16), (card.top + card.bottom) / 2, L"Start the test", nullptr, false, HitButton, BtnFlickerTest);

    card = SettingCard(p, y, left, right, L"Start with Windows", L"Starts Flickerless in the system tray when you sign in.", S(110));
    DrawToggle(p, card.right - S(16), (card.top + card.bottom) / 2, AutostartEnabled(), true, HitToggle, SettingAutostart, 1);

    std::wstring hotkey = host::HotkeyText();
    card = SettingCard(p, y, left, right, L"Hotkey",
                       hotkey.empty() ? L"Switched off. To use one, write for example hotkey=Ctrl+Alt+F10 in settings.ini and restart Flickerless."
                                      : hotkey + L" adds the program or game in front to the fix list, or takes it off. To change it, edit "
                                                 L"\"hotkey\" in settings.ini and restart Flickerless.",
                       S(190));
    DrawButton(p, card.right - S(16), (card.top + card.bottom) / 2, L"Open settings folder", nullptr, false, HitButton, BtnOpenFolder);

    std::vector<std::wstring> added = host::AddedGames();
    card = SettingCard(p, y, left, right, L"Games you added",
                       L"Games no launcher knows about, such as WoW Forever: pick the game's exe and it is listed under Games.",
                       S(150));
    DrawButton(p, card.right - S(16), (card.top + card.bottom) / 2, L"Add game", kAdd(), false, HitButton, BtnAddGame);
    for (size_t i = 0; i < added.size(); i++) {
        RECT row = { left, y, right, y + S(48) };
        DrawCard(p, row);
        int cy = (row.top + row.bottom) / 2;
        int edge = DrawButton(p, row.right - S(16), cy, L"Remove", kDelete(), false, HitRemoveAdded, (int)i, 0, 28);
        p.Text(added[i], { row.left + S(16), row.top, edge - S(16), row.bottom }, s.body, s.t.text, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_PATH_ELLIPSIS);
        y += S(52);
    }

    host::UpdateInfo updates = host::Updates();
    std::wstring updateText = L"Version " + updates.current + L". While switched on, looks on GitHub once a day for a new "
                              L"version and tells you; nothing is installed until you choose Update." +
                              (updates.note.empty() ? L"" : L" " + updates.note);
    card = SettingCard(p, y, left, right, L"Updates", updateText, S(330));
    {
        int cy = (card.top + card.bottom) / 2;
        int edge = DrawToggle(p, card.right - S(16), cy, updates.automatic, true, HitToggle, SettingAutoUpdate, 1);
        if (!updates.available.empty())
            DrawButton(p, edge - S(16), cy, updates.busy ? L"Updating..." : L"Update to " + updates.available, nullptr, false, HitButton, BtnInstallUpdate);
        else
            DrawButton(p, edge - S(16), cy, updates.busy ? L"Looking..." : L"Check now", nullptr, false, HitButton, BtnCheckUpdate);
    }

    card = SettingCard(p, y, left, right, L"Log", L"What Flickerless did and why. Useful when something does not work.", S(120));
    DrawButton(p, card.right - S(16), (card.top + card.bottom) / 2, L"Open log", nullptr, false, HitButton, BtnOpenLog);

    y += S(12);
    y = DrawNote(p, y, left, right,
                 std::wstring(L"Flickerless ") + update::kVersion + L". Based on VRR De-Flickerer by SnakeTech, used under the Apache License 2.0.", s.t.text3);
    y += S(8);
    s.contentHeight = y + s.scroll[TabSettings] - top;
    p.g.ResetClip();
    SelectClipRgn(p.dc, nullptr);
    DeleteObject(clip);
}

void ClampScroll() {
    int visible = s.listArea.bottom - s.listArea.top;
    int most = std::max(0, s.contentHeight - visible);
    s.scroll[s.tab] = std::max(0, std::min(s.scroll[s.tab], most));
}

void Paint() {
    PAINTSTRUCT ps;
    HDC screen = BeginPaint(s.window, &ps);
    RECT client;
    GetClientRect(s.window, &client);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, std::max(1L, client.right), std::max(1L, client.bottom));
    HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
    HBRUSH bg = CreateSolidBrush(s.t.bg);
    FillRect(dc, &client, bg);
    DeleteObject(bg);
    for (int pass = 0; pass < 2; pass++) {   // a second pass when the scroll position had to be pulled back
        if (pass) {
            HBRUSH again = CreateSolidBrush(s.t.bg);
            FillRect(dc, &client, again);
            DeleteObject(again);
        }
        s.hits.clear();
        int before = s.scroll[s.tab];
        {
            Painter p(dc);
            int top = DrawHeader(p, client);
            if (s.tab == TabGames) DrawGames(p, client, top);
            else if (s.tab == TabPrograms) DrawPrograms(p, client, top);
            else if (s.tab == TabMonitors) DrawMonitors(p, client, top);
            else DrawSettings(p, client, top);
            ClampScroll();
            if (s.scroll[s.tab] == before) DrawScrollBar(p);
            p.g.Flush(FlushIntentionSync);
        }
        if (s.scroll[s.tab] == before) break;
    }
    if (s.tab != TabGames && s.search && IsWindowVisible(s.search)) ShowWindow(s.search, SW_HIDE);
    BitBlt(screen, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(dc);
    EndPaint(s.window, &ps);
}

// ---------------------------------------------------------------- actions

void Redraw() {
    if (s.window) InvalidateRect(s.window, nullptr, FALSE);   // (a null window would mean every window)
}

// A menu under a control; returns the chosen item's id, 0 if none.
UINT PopupAt(HMENU menu, const RECT& under) {
    POINT at = { under.left, under.bottom + S(2) };
    ClientToScreen(s.window, &at);
    UINT chosen = (UINT)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_NONOTIFY, at.x, at.y, 0, s.window, nullptr);
    DestroyMenu(menu);
    return chosen;
}

void FloorMenu(const core::App& app, const RECT& under) {
    std::vector<host::Choice> choices = host::Choices(app);
    if (choices.empty()) return;
    HMENU menu = CreatePopupMenu();
    for (size_t i = 0; i < choices.size(); i++) {
        MENUITEMINFOW item = {};
        item.cbSize = sizeof item;
        item.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_STRING;
        item.fType = MFT_STRING | MFT_RADIOCHECK;
        item.fState = choices[i].mode == app.floor.mode ? MFS_CHECKED : 0;
        item.wID = (UINT)i + 1;
        item.dwTypeData = const_cast<wchar_t*>(choices[i].text.c_str());
        InsertMenuItemW(menu, (UINT)i, TRUE, &item);
    }
    UINT chosen = PopupAt(menu, under);
    if (chosen && choices[chosen - 1].mode != core::FloorMode::Custom) host::SetFloor(app.exe, choices[chosen - 1].mode);
}

void ExeMenu(games::Game game, const RECT& under, const std::vector<core::App>& apps) {
    std::wstring listed = ListedExe(game, apps), current = listed.empty() ? ChosenExe(game) : listed;
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"The program whose window the game shows:");
    for (size_t i = 0; i < game.exes.size(); i++)
        AppendMenuW(menu, MF_STRING | (game.exes[i] == current ? MF_CHECKED : 0), (UINT)i + 1,
                    (game.exes[i] + (i == 0 ? L"  (likeliest)" : L"")).c_str());
    UINT chosen = PopupAt(menu, under);
    if (!chosen || game.exes[chosen - 1] == current) return;
    std::wstring exe = game.exes[chosen - 1];
    s.chosenExe[game.folder] = exe;
    if (!listed.empty()) host::SwapExe(listed, exe);
}

std::wstring PickExe(const wchar_t* title) {
    if (!s.comReady) return L"";
    IFileOpenDialog* dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileOpenDialog, (void**)&dialog))) return L"";
    std::wstring exe;
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST);
    COMDLG_FILTERSPEC filter[] = { { L"Programs (*.exe)", L"*.exe" } };
    dialog->SetFileTypes(1, filter);
    dialog->SetTitle(title);
    if (SUCCEEDED(dialog->Show(s.window))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                exe = path;
                CoTaskMemFree(path);
            }
            item->Release();
        }
    }
    dialog->Release();
    return exe;
}

void AddGame() {
    std::wstring exe = PickExe(L"Choose the game's exe");
    if (exe.empty()) return;
    if (!games::EndsWith(Lower(exe), L".exe")) return;
    std::vector<std::wstring> added = host::AddedGames();
    for (const std::wstring& known : added)
        if (Lower(known) == Lower(exe)) return;
    added.push_back(exe);
    host::SetAddedGames(added);
    Log(L"game added: %ls", exe.c_str());
    StartScan();
}

// A program for the fix list, picked by its exe.
void AddProgram() {
    std::wstring exe = PickExe(L"Choose the program's exe");
    if (exe.empty() || !games::EndsWith(Lower(exe), L".exe")) return;
    host::AddProgram(Lower(games::FileName(exe)));
}

// Takes a game the user added off the list of games (its fix switch goes with it).
void RemoveAdded(const std::wstring& exe) {
    std::vector<std::wstring> added = host::AddedGames();
    for (size_t i = 0; i < added.size(); i++)
        if (Lower(added[i]) == Lower(exe)) {
            added.erase(added.begin() + (std::ptrdiff_t)i);
            host::SetAddedGames(added);
            Log(L"game removed: %ls", exe.c_str());
            host::Disable(Lower(games::FileName(exe)));
            StartScan();
            return;
        }
}

// ---------------------------------------------------------------- renaming

WNDPROC renameProc = nullptr;

void EndRename(bool keep) {
    if (!s.rename) return;
    HWND edit = s.rename;
    int index = s.renaming;
    s.rename = nullptr;   // first: destroying the box sends it a lost-focus message
    s.renaming = -1;
    if (keep && index >= 0 && index < (int)s.games.size()) {
        int length = GetWindowTextLengthW(edit);
        std::wstring text(length + 1, L'\0');
        GetWindowTextW(edit, &text[0], length + 1);
        text.resize(length);
        text = core::Trim(text);
        const games::Game& game = s.games[index];
        // the found name, or nothing, gives the found name back
        host::SetGameName(game.folder, text == game.name ? L"" : text);
    }
    DestroyWindow(edit);
    Redraw();
}

LRESULT CALLBACK RenameProc(HWND edit, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_KEYDOWN && (wParam == VK_RETURN || wParam == VK_ESCAPE)) {
        EndRename(wParam == VK_RETURN);
        return 0;
    }
    if (message == WM_CHAR && (wParam == L'\r' || wParam == 27)) return 0;   // no beep
    if (message == WM_KILLFOCUS) {
        LRESULT result = CallWindowProcW(renameProc, edit, message, wParam, lParam);
        if (s.rename == edit) EndRename(true);
        return result;
    }
    return CallWindowProcW(renameProc, edit, message, wParam, lParam);
}

void StartRename(int index) {
    EndRename(true);
    if (index < 0 || index >= (int)s.games.size()) return;
    s.renaming = index;
    s.rename = CreateWindowExW(0, L"EDIT", Shown(s.games[index]).c_str(), WS_CHILD | WS_BORDER | ES_AUTOHSCROLL, 0, 0, 10, 10,
                               s.window, (HMENU)(INT_PTR)kRenameId, s.instance, nullptr);
    if (!s.rename) { s.renaming = -1; return; }
    SendMessageW(s.rename, WM_SETFONT, (WPARAM)s.strong, FALSE);
    SendMessageW(s.rename, EM_SETLIMITTEXT, 60, 0);
    renameProc = (WNDPROC)SetWindowLongPtrW(s.rename, GWLP_WNDPROC, (LONG_PTR)RenameProc);
    Redraw();
    UpdateWindow(s.window);   // places and shows the box
    SetFocus(s.rename);
    SendMessageW(s.rename, EM_SETSEL, 0, -1);
}

void RowMenu(int index, POINT at) {
    if (index < 0 || index >= (int)s.games.size()) return;
    const games::Game& game = s.games[index];
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, 1, L"Rename...");
    AppendMenuW(menu, MF_STRING | (host::GameName(game.folder).empty() ? MF_GRAYED : 0), 2, (L"Use the found name (" + game.name + L")").c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, 3, L"Open its folder");
    if (game.source == games::Source::Added) AppendMenuW(menu, MF_STRING, 4, L"Remove from the list");
    std::wstring addedExe = game.paths.empty() ? L"" : game.paths[0];
    ClientToScreen(s.window, &at);
    std::wstring folder = game.folder;
    UINT chosen = (UINT)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, at.x, at.y, 0, s.window, nullptr);
    DestroyMenu(menu);
    if (chosen == 1) StartRename(index);
    if (chosen == 2) { host::SetGameName(folder, L""); Redraw(); }
    if (chosen == 3) ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (chosen == 4) RemoveAdded(addedExe);
}

void OnClick(const Hit& hit) {
    std::vector<core::App> apps = host::Apps();
    switch (hit.kind) {
    case HitTab:
        EndRename(true);
        s.tab = hit.a;
        if (s.tab == TabGames && s.search) ShowWindow(s.search, SW_SHOWNA);
        break;
    case HitToggle:
        if (hit.b == 1) {
            if (hit.a == SettingFix) host::SetFixOn(!host::FixOn());
            if (hit.a == SettingAutostart) SetAutostart(!AutostartEnabled());
            if (hit.a == SettingNotify) host::SetNotify(!host::NotifyOn());
            if (hit.a == SettingAutoUpdate) host::SetAutoUpdate(!host::Updates().automatic);
            if (hit.a == SettingOverlay) host::SetOverlay(!host::OverlayOn());
        } else if (hit.b == 2) {
            std::vector<host::Screen> screens = host::Screens();
            if (hit.a < (int)screens.size()) host::SetScreenOn(screens[hit.a].id, !screens[hit.a].on);
        } else if (hit.a < (int)s.games.size()) {
            const games::Game& game = s.games[hit.a];
            std::wstring listed = ListedExe(game, apps);
            if (listed.empty()) host::Enable(ChosenExe(game));
            else
                for (const std::wstring& exe : game.exes)   // every exe of it, should the list hold two
                    if (core::FindApp(apps, exe)) host::Disable(exe);
        }
        break;
    case HitPill:
        if (hit.b == 0 && hit.a < (int)s.games.size()) {
            const core::App* app = core::FindApp(apps, ListedExe(s.games[hit.a], apps));
            if (app) FloorMenu(*app, hit.r);
        } else if (hit.b == 1) {
            std::vector<core::App> others = OtherPrograms(apps);
            if (hit.a < (int)others.size()) FloorMenu(others[hit.a], hit.r);
        }
        break;
    case HitExeMenu:
        if (hit.a < (int)s.games.size()) ExeMenu(s.games[hit.a], hit.r, apps);
        break;
    case HitRemove: {
        std::vector<core::App> others = OtherPrograms(apps);
        if (hit.a < (int)others.size()) host::Disable(others[hit.a].exe);
        break;
    }
    case HitRemoveAdded: {
        std::vector<std::wstring> added = host::AddedGames();
        if (hit.a < (int)added.size()) RemoveAdded(added[hit.a]);
        break;
    }
    case HitButton:
        switch (hit.a) {
        case BtnRescan: StartScan(); break;
        case BtnAddGame: AddGame(); break;
        case BtnAddProgram: AddProgram(); break;
        case BtnEditList: host::EditList(); break;
        case BtnOpenLog: host::OpenLog(); break;
        case BtnCopyCommand: CopyText(L"Add-LocalGroupMember -SID S-1-5-32-559 -Member $env:USERNAME"); break;
        case BtnOpenFolder: host::OpenConfigFolder(); break;
        case BtnFlickerTest: host::StartFlickerTest(); break;
        case BtnCheckUpdate: host::CheckUpdates(); break;
        case BtnInstallUpdate: host::InstallUpdate(); break;
        }
        break;
    default: break;
    }
    Redraw();
}

const Hit* HitAt(POINT pt) {
    for (auto it = s.hits.rbegin(); it != s.hits.rend(); ++it) {
        bool inList = it->kind == HitToggle || it->kind == HitPill || it->kind == HitExeMenu || it->kind == HitRemove ||
                      it->kind == HitRow || it->kind == HitName ||
                      it->kind == HitRemoveAdded || (it->kind == HitButton && s.tab == TabSettings);
        if (inList && (pt.y < s.listArea.top || pt.y > s.listArea.bottom)) continue;   // scrolled out of view
        if (PtInRect(&it->r, pt)) return &*it;
    }
    return nullptr;
}

void ScrollBy(int delta) {
    s.scroll[s.tab] += delta;
    ClampScroll();
    Redraw();
}

void ApplyDpi(UINT dpi) {
    s.dpi = dpi;
    LoadFonts();
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_PAINT:
        Paint();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        Redraw();
        return 0;
    case WM_GETMINMAXINFO: {
        auto* info = (MINMAXINFO*)lParam;
        info->ptMinTrackSize = { S(620), S(460) };
        return 0;
    }
    case WM_DPICHANGED: {
        ApplyDpi(HIWORD(wParam));
        const RECT* r = (const RECT*)lParam;
        SetWindowPos(window, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        Redraw();
        return 0;
    }
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
    case WM_DWMCOLORIZATIONCOLORCHANGED:
        LoadTheme();
        ApplyFrame();
        DarkMenus(s.t.dark);
        Redraw();
        return 0;
    case WM_MOUSEMOVE: {
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        if (s.dragging) {
            int visible = s.listArea.bottom - s.listArea.top, track = visible - S(8);
            int thumb = std::max(S(32), track * visible / std::max(1, s.contentHeight));
            int range = s.contentHeight - visible;
            if (track > thumb) s.scroll[s.tab] = s.dragScroll + (pt.y - s.dragY) * range / (track - thumb);
            ClampScroll();
            Redraw();
            return 0;
        }
        const Hit* hit = HitAt(pt);
        Hit now = hit ? *hit : Hit{ {}, HitNone, 0, 0 };
        if (!Same(now, s.hover.kind, s.hover.a, s.hover.b)) {
            s.hover = now;
            Redraw();
        }
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        if (!s.tracking) {
            TRACKMOUSEEVENT track = { sizeof track, TME_LEAVE, window, 0 };
            s.tracking = TrackMouseEvent(&track) != 0;
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        s.tracking = false;
        if (s.hover.kind != HitNone) {
            s.hover = { {}, HitNone, 0, 0 };
            Redraw();
        }
        return 0;
    case WM_LBUTTONDOWN: {
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        const Hit* hit = HitAt(pt);
        if (s.search && GetFocus() == s.search) SetFocus(window);   // a click outside the search box ends typing in it
        if (s.rename) EndRename(true);
        if (hit && hit->kind == HitThumb) {
            s.dragging = true;
            s.dragY = pt.y;
            s.dragScroll = s.scroll[s.tab];
            SetCapture(window);
            return 0;
        }
        if (hit) {
            Hit clicked = *hit;   // a copy: a menu it opens repaints, and that rebuilds the hit list
            OnClick(clicked);
        }
        return 0;
    }
    case WM_LBUTTONDBLCLK: {
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        const Hit* hit = HitAt(pt);
        if (hit && (hit->kind == HitName)) StartRename(hit->a);
        else if (hit && hit->kind != HitRow) { Hit clicked = *hit; OnClick(clicked); }   // a quick second click on a control
        return 0;
    }
    case WM_RBUTTONUP: {
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        const Hit* hit = HitAt(pt);
        if (hit && s.tab == TabGames && (hit->kind == HitRow || hit->kind == HitName)) RowMenu(hit->a, pt);
        return 0;
    }
    case WM_LBUTTONUP:
        if (s.dragging) {
            s.dragging = false;
            ReleaseCapture();
            Redraw();
        }
        return 0;
    case WM_MOUSEWHEEL:
        EndRename(true);
        ScrollBy(-GET_WHEEL_DELTA_WPARAM(wParam) * S(64) * 2 / WHEEL_DELTA);
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) DestroyWindow(window);
        if (wParam == VK_NEXT) ScrollBy(s.listArea.bottom - s.listArea.top - S(64));
        if (wParam == VK_PRIOR) ScrollBy(-(s.listArea.bottom - s.listArea.top - S(64)));
        if (wParam == 'F' && (GetKeyState(VK_CONTROL) & 0x8000) && s.search) {
            s.tab = TabGames;
            ShowWindow(s.search, SW_SHOWNA);
            SetFocus(s.search);
            Redraw();
        }
        return 0;
    case WM_COMMAND:
        if (LOWORD(wParam) == kSearchId && s.search) {
            if (HIWORD(wParam) == EN_CHANGE) {
                int length = GetWindowTextLengthW(s.search);
                std::wstring text(length + 1, L'\0');
                GetWindowTextW(s.search, &text[0], length + 1);
                text.resize(length);
                s.filter = core::Trim(text);
                s.scroll[TabGames] = 0;
                Redraw();
            }
            if (HIWORD(wParam) == EN_SETFOCUS || HIWORD(wParam) == EN_KILLFOCUS) {
                s.searchFocused = HIWORD(wParam) == EN_SETFOCUS;
                Redraw();
            }
        }
        return 0;
    case WM_CTLCOLOREDIT: {   // the search and rename boxes
        HDC dc = (HDC)wParam;
        SetTextColor(dc, s.t.text);
        SetBkColor(dc, s.t.input);
        return (LRESULT)s.inputBrush;
    }
    case WM_DESTROY:
        s.window = nullptr;
        s.search = nullptr;
        s.rename = nullptr;
        s.renaming = -1;
        s.hover = { {}, HitNone, 0, 0 };
        s.dragging = false;
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

// The hidden window that receives scan results.
LRESULT CALLBACK SinkProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_SCAN_DONE: {
        std::unique_ptr<ScanResult> found((ScanResult*)lParam);
        if ((unsigned)wParam == s.scanNumber) {   // an older scan, from before the window was last closed, is ignored
            for (HICON icon : s.icons)
                if (icon) DestroyIcon(icon);
            s.games = std::move(found->games);
            s.icons = std::move(found->icons);
            s.scanning = false;
            s.scanned = true;
        } else {
            for (HICON icon : found->icons)
                if (icon) DestroyIcon(icon);
        }
        Redraw();
        return 0;
    }
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

void EnsureSink(HINSTANCE instance) {
    if (s.sink) return;
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = SinkProc;
    wc.hInstance = instance;
    wc.lpszClassName = L"FlickerlessScanSink";
    RegisterClassExW(&wc);
    s.sink = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, nullptr);
}

// The search box's own keys: Escape clears it, then closes the window.
WNDPROC searchProc = nullptr;
LRESULT CALLBACK SearchProc(HWND edit, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_KEYDOWN && wParam == VK_ESCAPE) {
        if (GetWindowTextLengthW(edit)) SetWindowTextW(edit, L"");
        else DestroyWindow(s.window);
        return 0;
    }
    if (message == WM_CHAR && wParam == 27) return 0;   // no beep
    return CallWindowProcW(searchProc, edit, message, wParam, lParam);
}

}  // namespace

void Rescan(HINSTANCE instance) {
    EnsureSink(instance);
    StartScan();
}

void Open(HINSTANCE instance) {
    if (s.window) {
        if (IsIconic(s.window)) ShowWindow(s.window, SW_RESTORE);
        SetForegroundWindow(s.window);
        Log(L"window brought to the front");
        return;
    }
    s.instance = instance;
    EnsureSink(instance);
    static bool registered = false;
    if (!registered) {
        GdiplusStartupInput input;
        GdiplusStartup(&s.gdiplus, &input, nullptr);
        s.comReady = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof wc;
        wc.style = CS_DBLCLKS;   // a double-click on a game's name renames it
        wc.lpfnWndProc = WindowProc;
        wc.hInstance = instance;
        wc.lpszClassName = kClass;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = (HICON)LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE);
        wc.hIconSm = (HICON)LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                       GetSystemMetrics(SM_CYSMICON), 0);
        RegisterClassExW(&wc);
        registered = true;
    }
    LoadTheme();
    DarkMenus(s.t.dark);

    // sized for the monitor the cursor is on
    POINT cursor;
    GetCursorPos(&cursor);
    HMONITOR monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY);
    UINT dpiX = 96, dpiY = 96;
    typedef HRESULT(WINAPI * GetDpi)(HMONITOR, int, UINT*, UINT*);
    HMODULE shcore = LoadLibraryExW(L"shcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto getDpi = shcore ? (GetDpi)(void*)GetProcAddress(shcore, "GetDpiForMonitor") : nullptr;
    if (!getDpi || FAILED(getDpi(monitor, 0, &dpiX, &dpiY))) dpiX = 96;
    s.dpi = dpiX;
    MONITORINFO info = {};
    info.cbSize = sizeof info;
    GetMonitorInfoW(monitor, &info);
    int w = S(820), h = S(680);
    const RECT& work = info.rcWork;
    w = std::min(w, (int)(work.right - work.left) - S(32));
    h = std::min(h, (int)(work.bottom - work.top) - S(32));
    int x = work.left + (work.right - work.left - w) / 2, y = work.top + (work.bottom - work.top - h) / 2;

    s.window = CreateWindowExW(0, kClass, L"Flickerless", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, x, y, w, h, nullptr, nullptr, instance, nullptr);
    if (!s.window) return;
    UINT actual = GetDpiForWindow(s.window);
    if (actual && actual != s.dpi) s.dpi = actual;
    LoadFonts();
    ApplyFrame();
    s.search = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL, 0, 0, 10, 10, s.window, (HMENU)(INT_PTR)kSearchId, instance, nullptr);
    if (s.search) {
        SendMessageW(s.search, WM_SETFONT, (WPARAM)s.body, FALSE);
        SendMessageW(s.search, EM_SETCUEBANNER, TRUE, (LPARAM)L"Search games");
        searchProc = (WNDPROC)SetWindowLongPtrW(s.search, GWLP_WNDPROC, (LONG_PTR)SearchProc);
        if (!s.filter.empty()) SetWindowTextW(s.search, s.filter.c_str());
    }
    ShowWindow(s.window, SW_SHOW);
    SetForegroundWindow(s.window);
    StartScan();   // games may have been installed since the last look
    Log(L"window opened");
}

std::wstring NameFor(const std::wstring& exe) {
    for (const games::Game& game : s.games)
        for (const std::wstring& e : game.exes)
            if (e == exe) return Shown(game);
    return L"";
}

void Refresh() {
    if (s.window) Redraw();
}

bool IsOpen() { return s.window != nullptr; }

void Close() {
    if (s.window) DestroyWindow(s.window);
}

}  // namespace ui
