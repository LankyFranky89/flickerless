// Flickerless for Linux: finds installed games: Steam (native and Proton games, the normal
// and the Flatpak install), Heroic (Epic Games and GOG) and the games the user added. Read
// only: it reads the launchers' own files and looks at file names, nothing else.
#pragma once
#include <string>
#include <vector>

#include "../../src/games_core.h"

namespace linux_games {

// `home`: the home folder ("" = $HOME). `added`: full paths of programs the user added.
std::vector<games::Game> Scan(const std::vector<std::wstring>& added, const std::wstring& home = L"");

// Where Steam keeps a game's small icon, "" if it is not there.
std::wstring SteamIcon(const std::wstring& gameFolder);

}  // namespace linux_games
