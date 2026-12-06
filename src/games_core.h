// Flickerless: portable logic for finding installed games and their exe files, with no
// Windows dependency, so it can be unit-tested anywhere (see tests/games_test.cpp).
// The Windows side that reads the launchers' files and the registry is games.cpp.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace games {

inline std::wstring LowerAscii(std::wstring s) {
    for (auto& c : s)
        if (c >= L'A' && c <= L'Z') c = (wchar_t)(c - L'A' + L'a');
    return s;
}

inline bool EndsWith(const std::wstring& s, const std::wstring& tail) {
    return s.size() >= tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
}

inline bool Contains(const std::wstring& s, const wchar_t* part) { return s.find(part) != std::wstring::npos; }

// Forward slashes to backslashes, no trailing backslash (except "C:\").
inline std::wstring NormalizePath(std::wstring path) {
    std::replace(path.begin(), path.end(), L'/', L'\\');
    while (path.size() > 3 && path.back() == L'\\') path.pop_back();
    return path;
}

// "C:\Games\Foo\foo.exe" -> "foo.exe"
inline std::wstring FileName(const std::wstring& path) {
    size_t p = path.find_last_of(L"\\/");
    return p == std::wstring::npos ? path : path.substr(p + 1);
}

// Letters and digits only, lower-case: "Elden Ring™" and "eldenring.exe" become comparable.
inline std::wstring Squash(const std::wstring& text) {
    std::wstring out;
    for (wchar_t c : LowerAscii(text))
        if ((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9')) out += c;
    return out;
}

// ---------------------------------------------------------------- Steam (Valve's KeyValues text)

// The quoted strings of a .vdf / .acf file in order, with their escapes undone. Braces are
// returned as "{" and "}" tokens so callers can tell keys from blocks.
inline std::vector<std::wstring> VdfTokens(const std::wstring& text) {
    std::vector<std::wstring> tokens;
    size_t i = 0;
    while (i < text.size()) {
        wchar_t c = text[i];
        if (c == L'{' || c == L'}') { tokens.push_back(std::wstring(1, c)); i++; continue; }
        if (c == L'/' && i + 1 < text.size() && text[i + 1] == L'/') {   // comment to the end of the line
            while (i < text.size() && text[i] != L'\n') i++;
            continue;
        }
        if (c != L'"') { i++; continue; }
        std::wstring token;
        i++;
        while (i < text.size() && text[i] != L'"') {
            if (text[i] == L'\\' && i + 1 < text.size()) {
                wchar_t next = text[i + 1];
                token += next == L'n' ? L'\n' : next == L't' ? L'\t' : next;
                i += 2;
            } else {
                token += text[i++];
            }
        }
        i++;   // closing quote
        tokens.push_back(token);
    }
    return tokens;
}

// Every value of `key` (compared without case) anywhere in the file, in order.
inline std::vector<std::wstring> VdfValues(const std::wstring& text, const std::wstring& key) {
    std::vector<std::wstring> tokens = VdfTokens(text), values;
    std::wstring wanted = LowerAscii(key);
    for (size_t i = 0; i + 1 < tokens.size(); i++) {
        if (tokens[i] == L"{" || tokens[i] == L"}") continue;
        if (tokens[i + 1] == L"{" || tokens[i + 1] == L"}") continue;   // a block's name, not a key with a value
        if (LowerAscii(tokens[i]) == wanted) values.push_back(tokens[i + 1]);
        i++;   // skip the value
    }
    return values;
}

inline std::wstring VdfValue(const std::wstring& text, const std::wstring& key) {
    std::vector<std::wstring> values = VdfValues(text, key);
    return values.empty() ? L"" : values[0];
}

// Steam's own tools and runtimes, which are installed like games but are not ones.
inline bool SteamToolName(const std::wstring& name, const std::wstring& appId) {
    std::wstring n = LowerAscii(name);
    return appId == L"228980" || Contains(n, L"steamworks common redistributables") || Contains(n, L"steam linux runtime") ||
           Contains(n, L"proton ") || n == L"proton experimental" || Contains(n, L"proton easyanticheat runtime") ||
           Contains(n, L"proton battleye runtime") || Contains(n, L"dedicated server") || Contains(n, L"soundtrack");
}

// ---------------------------------------------------------------- Epic (JSON manifests)

// The string value of `"key": "..."` in a JSON text, escapes undone. "" if missing or not a
// string. Good enough for the flat manifests Epic writes; not a general JSON parser.
inline std::wstring JsonString(const std::wstring& text, const std::wstring& key) {
    std::wstring quoted = L"\"" + key + L"\"";
    size_t at = 0;
    while ((at = text.find(quoted, at)) != std::wstring::npos) {
        size_t i = at + quoted.size();
        while (i < text.size() && (text[i] == L' ' || text[i] == L'\t' || text[i] == L'\r' || text[i] == L'\n')) i++;
        if (i >= text.size() || text[i] != L':') { at = i; continue; }
        i++;
        while (i < text.size() && (text[i] == L' ' || text[i] == L'\t' || text[i] == L'\r' || text[i] == L'\n')) i++;
        if (i >= text.size() || text[i] != L'"') return L"";
        std::wstring value;
        for (i++; i < text.size() && text[i] != L'"'; i++) {
            if (text[i] != L'\\' || i + 1 >= text.size()) { value += text[i]; continue; }
            wchar_t e = text[++i];
            if (e == L'n') value += L'\n';
            else if (e == L't') value += L'\t';
            else if (e == L'u' && i + 4 < text.size()) {
                unsigned code = 0;
                bool ok = true;
                for (int k = 1; k <= 4; k++) {
                    wchar_t h = text[i + k];
                    code *= 16;
                    if (h >= L'0' && h <= L'9') code += h - L'0';
                    else if (h >= L'a' && h <= L'f') code += h - L'a' + 10;
                    else if (h >= L'A' && h <= L'F') code += h - L'A' + 10;
                    else ok = false;
                }
                if (ok) { value += (wchar_t)code; i += 4; }
            } else value += e;   // \" \\ \/
        }
        return value;
    }
    return L"";
}

// ---------------------------------------------------------------- Xbox / Game Pass

// The executables a MicrosoftGame.config names (<Executable Name="Game\Bin\game.exe" .../>),
// relative to the game's Content folder.
inline std::vector<std::wstring> XboxExecutables(const std::wstring& xml) {
    std::vector<std::wstring> found;
    size_t at = 0;
    while ((at = xml.find(L"<Executable", at)) != std::wstring::npos) {
        size_t end = xml.find(L'>', at);
        if (end == std::wstring::npos) break;
        std::wstring tag = xml.substr(at, end - at);
        at = end;
        size_t name = tag.find(L" Name=\"");
        if (name == std::wstring::npos) continue;
        name += 7;
        size_t close = tag.find(L'"', name);
        if (close == std::wstring::npos) continue;
        std::wstring exe = NormalizePath(tag.substr(name, close - name));
        if (!exe.empty() && std::find(found.begin(), found.end(), exe) == found.end()) found.push_back(exe);
    }
    return found;
}

// The display name in a MicrosoftGame.config; "" if missing or a resource reference.
inline std::wstring XboxDisplayName(const std::wstring& xml) {
    size_t at = xml.find(L"DefaultDisplayName=\"");
    if (at == std::wstring::npos) return L"";
    at += 20;
    size_t close = xml.find(L'"', at);
    if (close == std::wstring::npos) return L"";
    std::wstring name = xml.substr(at, close - at);
    if (name.compare(0, 12, L"ms-resource:") == 0) return L"";
    return name;
}

// The folder a drive's ".GamingRoot" file points to: 8 header bytes ("RGBX" and a count),
// then a UTF-16 path relative to the drive, ending in a 0. "" if the file does not look so.
inline std::wstring GamingRootFolder(const std::string& bytes) {
    if (bytes.size() < 10 || bytes.compare(0, 4, "RGBX") != 0) return L"";
    std::wstring path;
    for (size_t i = 8; i + 1 < bytes.size(); i += 2) {
        wchar_t c = (wchar_t)((unsigned char)bytes[i] | ((unsigned char)bytes[i + 1] << 8));
        if (!c) break;
        path += c;
    }
    return NormalizePath(path);
}

// ---------------------------------------------------------------- naming games the user added

// The name to show for a game the user added: the exe's product name where it
// has a sensible one, else the folder's name. A folder named like "_retail_" or "_forever_"
// (World of Warcraft's way) is named after the folder it is in: "World of Warcraft (forever)".
inline std::wstring GameName(const std::wstring& productName, const std::wstring& folderName, const std::wstring& parentName) {
    std::wstring product = productName;
    while (!product.empty() && (product.back() == L' ' || product.back() == L'\0')) product.pop_back();
    std::wstring p = LowerAscii(product);
    bool generic = product.size() < 2 || product.size() > 60 || Contains(p, L"launcher") || Contains(p, L"setup") ||
                   Contains(p, L"installer") || Contains(p, L"unity") || Contains(p, L"unreal") || Contains(p, L"bootstrap") ||
                   Contains(p, L"microsoft") || Contains(p, L"windows") || p == L"game" || p == L"application";
    if (!generic) return product;
    std::wstring name = folderName;
    if (name.size() > 2 && name.front() == L'_' && name.back() == L'_') {
        std::wstring inner = name.substr(1, name.size() - 2);
        return parentName.empty() ? inner : parentName + L" (" + inner + L")";
    }
    return name;
}

// ---------------------------------------------------------------- picking a game's exe

// Folders inside a game that hold installers, runtimes and anti-cheat, never the game.
inline bool SkipFolder(const std::wstring& name) {
    std::wstring n = LowerAscii(name);
    static const wchar_t* kSkip[] = { L"_commonredist", L"commonredist", L"redist", L"redistributable", L"directx", L"vcredist",
                                      L"__installer", L"installer", L"prereq", L"easyanticheat", L"battleye", L"thirdparty",
                                      L"crashreport", L"dotnet", L"physx", L"support", L"_redist", L"$recycle.bin", L"__overlay" };
    for (const wchar_t* part : kSkip)
        if (Contains(n, part)) return true;
    return false;
}

// Exe files that are never the game: installers, crash reporters, runtimes, helpers.
// `windowsOnly`: only ".exe" files count. On Linux (false) native programs have no
// extension; the caller passes only executable files, and libraries and scripts are skipped.
inline bool SkipExe(const std::wstring& fileName, bool windowsOnly = true) {
    std::wstring n = LowerAscii(fileName);
    if (windowsOnly && !EndsWith(n, L".exe")) return true;
    if (!windowsOnly && (Contains(n, L".so") || EndsWith(n, L".sh") || EndsWith(n, L".py") || EndsWith(n, L".dll") ||
                         EndsWith(n, L".x86") || n == L"steam_appid.txt"))
        return true;
    static const wchar_t* kSkip[] = { L"unins", L"setup", L"install", L"redist", L"vc_redist", L"dxsetup", L"dxwebsetup",
                                      L"crashreport", L"crashhandler", L"crashpad", L"crash_report", L"crashsender",
                                      L"crashdump", L"reporter", L"uploader", L"updater", L"patcher", L"helper", L"easyanticheat",
                                      L"eac_", L"battleye", L"beservice", L"cefprocess", L"cefsubprocess", L"cefsharp",
                                      L"ue4prereq", L"ueprereq", L"prereq", L"dotnet", L"physx", L"oalinst", L"touchup",
                                      L"cleanup", L"activation", L"register", L"notification", L"overlay", L"webhelper",
                                      L"quicksfv", L"dxdiag", L"7za.exe", L"7z.exe" };
    for (const wchar_t* part : kSkip)
        if (Contains(n, part)) return true;
    return false;
}

// An exe found in a game's folder.
struct ExeFile {
    std::wstring relative;   // path inside the game's folder, e.g. "Game\Binaries\Win64\Game-Win64-Shipping.exe"
    uint64_t bytes = 0;
    bool declared = false;   // the launcher names it as the one to start
};

// How likely `exe` is the program whose window the game shows. Higher is likelier.
inline double ExeScore(const ExeFile& exe, const std::wstring& gameName, const std::wstring& folderName) {
    std::wstring file = LowerAscii(FileName(exe.relative));
    std::wstring stem = Squash(EndsWith(file, L".exe") ? file.substr(0, file.size() - 4) : file);
    double score = 0;
    // Unreal Engine games: the exe in the game's root only starts this one, which owns the window.
    if (EndsWith(file, L"-shipping.exe")) score += 100;
    if (exe.declared) score += 50;
    for (const std::wstring& name : { Squash(gameName), Squash(folderName) }) {
        if (name.empty() || stem.empty()) continue;
        if (stem == name) { score += 60; break; }
        if (stem.size() >= 3 && name.size() >= 3 && (Contains(name, stem.c_str()) || Contains(stem, name.c_str()))) { score += 40; break; }
        if (stem.size() >= 4 && name.size() >= 4 && stem.compare(0, 4, name, 0, 4) == 0) { score += 15; break; }
    }
    int depth = (int)std::count(exe.relative.begin(), exe.relative.end(), L'\\') +
                (int)std::count(exe.relative.begin(), exe.relative.end(), L'/');
    score -= depth * 8;
    score += std::log2((double)exe.bytes / (1024.0 * 1024.0) + 1) * 4;   // the game is usually the biggest
    static const wchar_t* kLess[] = { L"launcher", L"config", L"settings", L"server", L"dedicated", L"editor", L"tool",
                                      L"benchmark", L"console", L"debug", L"test", L"sdk", L"modmanager" };
    for (const wchar_t* part : kLess)
        if (Contains(file, part)) score -= 35;
    return score;
}

// The likeliest exes first, at most `limit`. Skipped ones are left out.
inline std::vector<ExeFile> RankExes(std::vector<ExeFile> exes, const std::wstring& gameName, const std::wstring& folderName,
                                     size_t limit = 6, bool windowsOnly = true) {
    exes.erase(std::remove_if(exes.begin(), exes.end(), [&](const ExeFile& e) { return SkipExe(FileName(e.relative), windowsOnly); }),
               exes.end());
    // the same file name twice (x86 and x64 builds, say): the better-scored copy stands for both
    std::vector<std::pair<double, ExeFile>> scored;
    for (const ExeFile& exe : exes) scored.emplace_back(ExeScore(exe, gameName, folderName), exe);
    std::stable_sort(scored.begin(), scored.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<ExeFile> ranked;
    for (const auto& entry : scored) {
        std::wstring name = LowerAscii(FileName(entry.second.relative));
        bool seen = false;
        for (const ExeFile& kept : ranked) seen = seen || LowerAscii(FileName(kept.relative)) == name;
        if (!seen) ranked.push_back(entry.second);
        if (ranked.size() >= limit) break;
    }
    return ranked;
}

// ---------------------------------------------------------------- the result

enum class Source { Steam, Epic, Gog, Ea, Ubisoft, Xbox, Added };

inline const wchar_t* SourceName(Source source) {
    switch (source) {
    case Source::Steam: return L"Steam";
    case Source::Epic: return L"Epic Games";
    case Source::Gog: return L"GOG";
    case Source::Ea: return L"EA app";
    case Source::Ubisoft: return L"Ubisoft Connect";
    case Source::Xbox: return L"Xbox";
    case Source::Added: return L"Added by you";
    }
    return L"";
}

struct Game {
    std::wstring name;
    Source source = Source::Added;
    std::wstring folder;                // where it is installed
    std::vector<std::wstring> exes;     // file names, lower-case, likeliest first (never empty)
    std::vector<std::wstring> paths;    // the same exes' full paths, for their icons
};

// Sorted by name, without games that appear twice (the same folder through two launchers,
// or a game the user added that a launcher also has): the first one found is kept.
inline void Tidy(std::vector<Game>& found) {
    std::vector<Game> kept;
    for (Game& game : found) {
        if (game.exes.empty()) continue;
        bool twice = false;
        for (const Game& other : kept)
            twice = twice || LowerAscii(other.folder) == LowerAscii(game.folder);
        if (!twice) kept.push_back(std::move(game));
    }
    std::stable_sort(kept.begin(), kept.end(), [](const Game& a, const Game& b) { return LowerAscii(a.name) < LowerAscii(b.name); });
    found = std::move(kept);
}

}  // namespace games
