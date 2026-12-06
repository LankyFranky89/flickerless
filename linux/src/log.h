// Flickerless for Linux: the log (~/.config/flickerless/log.txt), the same as on Windows:
// one line per decision, with the time.
#pragma once
#include <cstdarg>
#include <string>

void SetLogPath(const std::string& path);
std::string LogPath();
void Log(const wchar_t* format, ...);
