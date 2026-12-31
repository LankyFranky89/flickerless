// Modified for Flickerless (LankyFranky89, 2026): own folder name, games the user added, names given to games,
// experimental switch; with VRR De-Flickerer 1.2.0's one-piece settings write and autostart refresh.
#include "config.h"
#include "core.h"
#include "util.h"
#include <algorithm>
#include <iterator>
#include <windows.h>
#include <shlobj.h>

static const wchar_t* kSection = L"settings";
// Not Alt+F-key or Alt+letter: NVIDIA's and AMD's overlays use those. Not Shift+Tab or F12
// either (Steam), and nothing with the Windows key (Game Bar).
static const wchar_t* kDefaultHotkey = L"Ctrl+Alt+Shift+V";
static const wchar_t* kDefaultApps[] = {
    L"chrome.exe", L"msedge.exe", L"firefox.exe", L"brave.exe", L"discord.exe", L"code.exe",
    L"spotify.exe", L"slack.exe", L"ms-teams.exe", L"steamwebhelper.exe", L"claude.exe", L"obsidian.exe",
};

void Config::InitPaths() {
    wchar_t appData[MAX_PATH] = L".";
    SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appData);
    std::wstring dir = std::wstring(appData) + L"\\Flickerless";
    CreateDirectoryW(dir.c_str(), nullptr);
    dirPath = dir;
    appsPath = dir + L"\\apps.txt";
    iniPath = dir + L"\\settings.ini";
    logPath = dir + L"\\log.txt";
}

// Lists of paths or exe names in one setting, separated by '|', which no path can contain.
static std::vector<std::wstring> SplitList(const std::wstring& all) {
    std::vector<std::wstring> items;
    for (size_t pos = 0; pos <= all.size();) {
        size_t end = all.find(L'|', pos);
        if (end == std::wstring::npos) end = all.size();
        std::wstring item = core::Trim(all.substr(pos, end - pos));
        if (!item.empty()) items.push_back(item);
        pos = end + 1;
    }
    return items;
}
static std::wstring JoinList(const std::vector<std::wstring>& items) {
    std::wstring all;
    for (const std::wstring& item : items) all += (all.empty() ? L"" : L"|") + item;
    return all;
}

void Config::LoadSettings() {
    std::wstring file;
    ReadTextFile(iniPath, file);
    const std::vector<core::IniEntry> ini = core::ParseIni(file);
    auto text = [&ini](const wchar_t* key) {
        const std::wstring* value = core::IniValue(ini, kSection, key);
        return value ? *value : std::wstring();
    };
    auto number = [&text](const wchar_t* key, int fallback) {
        std::wstring value = text(key);
        return value.empty() ? fallback : _wtoi(value.c_str());
    };
    nvidiaFloor = number(L"nvidiaFloor", 1) != 0;
    nvidiaFloorDisplays = core::ParseIds(text(L"nvidiaFloorHeld"));
    screensOff = core::ParseIds(text(L"screensOff"));
    nvidiaOwnIntervals = core::ParsePairs(text(L"nvidiaOwnInterval"));
    amdFix = number(L"amd", 0) != 0;
    amdOffDisplays = core::ParseIds(text(L"amdOff"));
    lfcFix = number(L"lfcFix", 0) != 0;
    lfcBefore = text(L"lfcBefore");
    lfcDriver = text(L"lfcDriver");
    lfcNoticed = text(L"lfcNoticed");
    welcomed = number(L"welcomed", 0) != 0;
    experimental = number(L"experimental", 0) != 0;
    notifyFix = number(L"notifyFix", 1) != 0;
    overlayForAll_ = number(L"overlay", 0) != 0;
    autoUpdate = number(L"autoUpdate", 1) != 0;
    updateAnnounced = text(L"updateAnnounced");
    gameNames.clear();
    for (const core::IniEntry& entry : ini)   // [names]: one "folder=name" line per renamed game
        if (entry.section == L"names" && !entry.key.empty() && !entry.value.empty()) gameNames[Lower(entry.key)] = entry.value;
    gameExes = SplitList(text(L"gameExes"));
    overlayExes = SplitList(Lower(text(L"overlayExes")));
    std::wstring keys = text(L"hotkey");
    hotkeyInFile = !keys.empty();
    if (!hotkeyInFile) keys = kDefaultHotkey;
    if (!core::ParseHotkey(keys, &hotkey)) {
        Log(L"settings: \"%ls\" is not a usable hotkey, using %ls", keys.c_str(), kDefaultHotkey);
        core::ParseHotkey(kDefaultHotkey, &hotkey);
    }
}

// The whole file at once, and only when something in it changed: the owed displays are
// saved at every engage and release. Written beside it first and then moved over it, so a
// crash can never leave half a file. (From VRR De-Flickerer 1.2.0; here with Flickerless's
// own keys and the [names] section of the names given to games.)
void Config::SaveSettings() const {
    std::vector<std::pair<std::wstring, std::wstring>> entries = {
        { L"nvidiaFloor", nvidiaFloor ? L"1" : L"0" },
        { L"nvidiaFloorHeld", core::FormatIds(nvidiaFloorDisplays) },
        { L"screensOff", core::FormatIds(screensOff) },
        { L"nvidiaOwnInterval", core::FormatPairs(nvidiaOwnIntervals) },
        { L"amd", amdFix ? L"1" : L"0" },
        { L"amdOff", core::FormatIds(amdOffDisplays) },
        { L"lfcFix", lfcFix ? L"1" : L"0" },
        { L"lfcBefore", lfcBefore },
        { L"lfcDriver", lfcDriver },
        { L"lfcNoticed", lfcNoticed },
        { L"welcomed", welcomed ? L"1" : L"0" },
        { L"notifyFix", notifyFix ? L"1" : L"0" },
        { L"overlayExes", JoinList(overlayExes) },
        { L"autoUpdate", autoUpdate ? L"1" : L"0" },
        { L"updateAnnounced", updateAnnounced },
        { L"gameExes", JoinList(gameExes) },
        { L"hotkey", core::FormatHotkey(hotkey) },
    };
    if (experimental) entries.push_back({ L"experimental", L"1" });
    std::wstring text = core::FormatIni(kSection, entries);
    if (!gameNames.empty()) {
        std::vector<std::pair<std::wstring, std::wstring>> names(gameNames.begin(), gameNames.end());
        text += core::FormatIni(L"names", names);
    }
    if (text == savedSettings_) return;
    std::wstring temp = iniPath + L".new";
    bool saved = WriteTextFile(temp, text) &&
                 MoveFileExW(temp.c_str(), iniPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!saved) {   // e.g. a folder that does not allow the move: write the file in place
        DeleteFileW(temp.c_str());
        saved = WriteTextFile(iniPath, text);
    }
    if (saved) savedSettings_ = text;
    else Log(L"settings: could not write %ls (error %lu)", iniPath.c_str(), GetLastError());
}

void Config::LoadApps() {
    std::wstring text;
    unsigned long long stamp = FileWriteTime(appsPath);
    if (ReadTextFile(appsPath, text)) {
        appsStamp_ = stamp;
        apps = core::ParseAppList(text, Lower);
    } else if (!stamp) {   // no list yet: the default one
        apps.clear();
        for (const wchar_t* exe : kDefaultApps) apps.push_back({ exe, {} });   // desktop programs: steady
        SaveApps();
    }   // else it is there but cannot be read just now: ReloadAppsIfChanged tries again
}

void Config::MoveOldOverlaySetting() {
    if (!overlayForAll_) return;
    overlayForAll_ = false;
    for (const core::App& app : apps) {   // not for the browsers and such of the default list
        bool preset = std::any_of(std::begin(kDefaultApps), std::end(kDefaultApps), [&](const wchar_t* exe) { return app.exe == exe; });
        if (!preset && std::find(overlayExes.begin(), overlayExes.end(), app.exe) == overlayExes.end()) overlayExes.push_back(app.exe);
    }
    SaveSettings();
    Log(L"settings: the overlay is now switched per game; on for %d", (int)overlayExes.size());
}

void Config::SaveApps() {
    WriteTextFile(appsPath, core::FormatAppList(apps, displayMinHz, displayMaxHz));
    appsStamp_ = FileWriteTime(appsPath);
}

bool Config::ReloadAppsIfChanged() {
    // Missing for a moment is how some editors save (delete, then rename): the list in use
    // stays, and is not replaced by the default one.
    unsigned long long stamp = FileWriteTime(appsPath);
    if (!stamp || stamp == appsStamp_) return false;
    LoadApps();
    return appsStamp_ == stamp;
}

static const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t* kRunValue = L"Flickerless";

bool AutostartEnabled() {
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_READ, &key) != ERROR_SUCCESS) return false;
    bool enabled = RegQueryValueExW(key, kRunValue, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
    RegCloseKey(key);
    return enabled;
}

static std::wstring AutostartCommand() { return L"\"" + ExePath() + L"\""; }

void RefreshAutostart() {
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_READ, &key) != ERROR_SUCCESS) return;
    wchar_t value[1024] = L"";
    DWORD size = sizeof(value) - sizeof(wchar_t), type = 0;
    LONG status = RegQueryValueExW(key, kRunValue, nullptr, &type, (BYTE*)value, &size);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS || Lower(value) == Lower(AutostartCommand())) return;
    Log(L"start with Windows pointed at %ls; now at this exe", value);
    SetAutostart(true);
}

void SetAutostart(bool enabled) {
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_WRITE, &key) != ERROR_SUCCESS) return;
    if (enabled) {
        std::wstring command = AutostartCommand();
        RegSetValueExW(key, kRunValue, 0, REG_SZ, (const BYTE*)command.c_str(), (DWORD)((command.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(key, kRunValue);
    }
    RegCloseKey(key);
}

void Config::SaveGameName(const std::wstring& folder, const std::wstring& name) {
    std::wstring key = Lower(folder), value = core::Trim(name);
    if (key.empty()) return;
    if (value.empty()) gameNames.erase(key);
    else gameNames[key] = value;
    SaveSettings();
}
