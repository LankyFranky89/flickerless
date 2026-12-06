// Flickerless for Linux: which program has focus, on KDE Plasma.
//
// On Wayland no program may watch other programs' windows, but the window manager (KWin)
// can run a small script that does. Flickerless loads one (through KWin's scripting D-Bus
// interface); it calls Flickerless's D-Bus method Focus(pid, screen) whenever the active
// window changes. The pid is turned into a program name here.
#pragma once
#include <QString>

namespace focus {

const char* const kService = "io.github.lankyfranky89.Flickerless";
const char* const kPath = "/Flickerless";
const char* const kInterface = "io.github.lankyfranky89.Flickerless";

// Loads the KWin script (replacing an older copy). False if KWin is not there to load it.
bool LoadKWinScript();
void UnloadKWinScript();

// The program a process runs, as the fix list names it: the file name in lower case.
// A Proton or Wine game runs as wine64-preloader or the like; then it is the Windows exe
// named in its command line ("eldenring.exe"). "" if the process is gone.
QString ProgramOf(int pid);

// Pure helper for ProgramOf, unit-tested: `exe` is /proc/<pid>/exe's target, `args` the
// command line's arguments.
QString ProgramFrom(const QString& exe, const QStringList& args);

}  // namespace focus
