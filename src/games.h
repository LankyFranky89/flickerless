// Flickerless: finds the games installed through Steam, Epic Games, GOG, the EA app,
// Ubisoft Connect and the Xbox app, and in folders the user picked. Read-only: it reads the
// launchers' own files and registry entries and looks at file names, nothing else.
#pragma once
#include <string>
#include <vector>

#include "games_core.h"

namespace games {

// Takes a few seconds on a big library, so call it off the window thread.
// `folders`: the user's own game folders; every folder inside one counts as a game.
std::vector<Game> Scan(const std::vector<std::wstring>& folders);

}  // namespace games
