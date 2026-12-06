// Flickerless for Linux: everything it remembers, in ~/.config/flickerless:
//   settings.ini  the switches, the games the user added, the names they gave games, and
//                 the screens whose VRR is switched off right now (to put back after a crash)
//   apps.txt      the fix list, in the same format as on Windows
#pragma once
#include <QString>

#include <map>
#include <string>
#include <vector>

#include "../../src/core.h"

struct Settings {
    QString folder;   // ~/.config/flickerless (or $FLICKERLESS_CONFIG for the tests)
    bool fixOn = true;
    bool notifyFix = true;
    bool welcomed = false;
    std::vector<std::wstring> gameExes;              // full paths of games the user added
    std::map<std::wstring, std::wstring> gameNames;  // game folder (lower case) -> the user's name for it
    std::map<QString, int> owedVrr;                  // screen -> its own VRR policy, while ours is in force

    std::vector<core::App> apps;

    void Load();
    void Save() const;
    void LoadApps();
    void SaveApps() const;
    bool AppsChangedOnDisk();   // apps.txt edited by hand since it was last read

    QString IniPath() const { return folder + "/settings.ini"; }
    QString AppsPath() const { return folder + "/apps.txt"; }
    QString LogPath() const { return folder + "/log.txt"; }

private:
    qint64 appsStamp_ = 0;
};

// Start at login: ~/.config/autostart/flickerless.desktop.
bool AutostartEnabled();
void SetAutostart(bool on);
