// Flickerless: the main window, in the look of Windows 11. Three pages:
//   Games     every installed game the finder found (games.h), each with an on/off switch
//             (off until the user switches it on) and, while on, how far the refresh rate
//             may drop for it.
//   Programs  everything else on the fix list (browsers, chat programs, ...).
//   Settings  the fix itself, start with Windows, the hotkey, games you added, the log.
// The window only shows and changes the program list and settings; following the focus
// and the driver work stay in main.cpp, which provides the `host` functions below.
#pragma once
#include <windows.h>
#include <string>
#include <vector>

#include "core.h"

namespace host {

std::wstring Status();                     // one line: what was found, e.g. "NVIDIA graphics · 165 Hz display"
bool NvidiaFound();
bool FixOn();
void SetFixOn(bool on);
std::wstring HotkeyText();                 // "Ctrl+Alt+Shift+V", or "" when there is none
std::vector<core::App> Apps();             // the fix list, re-read if apps.txt was edited
void Enable(const std::wstring& exe);      // puts a game on the list, with the floor for games
void Disable(const std::wstring& exe);     // takes a program off the list
void AddProgram(const std::wstring& exe);  // puts a program on the list, steady (exe: file name)
void SwapExe(const std::wstring& from, const std::wstring& to);   // keeps its floor
bool FloorChoices();                       // an NVIDIA display to offer floors for
std::wstring FloorShort(const core::Floor& floor);                // "never below 82 Hz"

struct Choice {
    core::FloorMode mode;
    std::wstring text;
};
std::vector<Choice> Choices(const core::App& app);                // the floors worth offering for it
void SetFloor(const std::wstring& exe, core::FloorMode mode);

std::wstring GameName(const std::wstring& folder);                  // the user's name for it, "" if none
void SetGameName(const std::wstring& folder, const std::wstring& name);   // "" puts the found name back
// The screens with G-SYNC (or FreeSync), for the Monitors tab
struct Screen {
    uint64_t id = 0;
    std::wstring name;      // "LG ULTRAGEAR", or "Screen 1" when Windows does not say
    std::wstring details;   // "240 Hz, G-SYNC on, goes down to 48 Hz by itself"
    std::wstring now;       // what Flickerless does on it right now, "" if nothing
    bool on = true;         // flicker is reduced on it
};
std::vector<Screen> Screens();
void SetScreenOn(uint64_t id, bool on);
std::vector<std::wstring> AddedGames();                    // exes the user added, full paths
void SetAddedGames(const std::vector<std::wstring>& exes);
struct UpdateInfo {
    std::wstring current, available;   // available: a newer version's tag, "" if none known
    bool busy = false, automatic = true;
    std::wstring note;                 // what the last check or install said
};
UpdateInfo Updates();
void CheckUpdates();
void InstallUpdate();
void SetAutoUpdate(bool on);

bool OverlayOn(const std::wstring& exe);
void SetOverlay(const std::wstring& exe, bool on);
std::wstring OverlayCommand();            // the command that lets it be read, "" if none is needed
std::wstring OverlayNote();               // why the live rate cannot be read, "" if it can (or no overlay is on)
bool NotifyOn();
void SetNotify(bool on);
void OpenLog();
void StartFlickerTest();
void EditList();
void OpenConfigFolder();

}  // namespace host

namespace ui {

void Open(HINSTANCE instance);   // shows the window, or brings it to the front
void Refresh();                  // the list or settings changed elsewhere (hotkey, tray menu, file edit)
std::wstring NameFor(const std::wstring& exe);   // the game's name if a scan found it, else ""
void Rescan(HINSTANCE instance);                 // looks for games without opening the window
void Close();

}  // namespace ui
