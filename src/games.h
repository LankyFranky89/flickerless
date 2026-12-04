// Flickerless: finds the games installed through Steam, Epic Games, GOG, the EA app,
// Ubisoft Connect and the Xbox app, and the games the user added by their exe. Read-only: it reads the
// launchers' own files and registry entries and looks at file names, nothing else.
#pragma once
#include <string>
#include <vector>

#include "games_core.h"

namespace games {

// Takes a few seconds on a big library, so call it off the window thread.
// `added`: the exes the user added, full paths; each is one game.
std::vector<Game> Scan(const std::vector<std::wstring>& added);

}  // namespace games
