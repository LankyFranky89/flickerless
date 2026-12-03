// Flickerless: the Windows side of the game finder (see games.h).
#include "games.h"
#include "util.h"
#include <windows.h>
#include <shlobj.h>
#include <cstdio>

namespace games {
namespace {

const int kMaxDepth = 5;          // Unreal Engine games keep their exe 4 levels down
const size_t kMaxEntries = 6000;  // per game, so a huge folder cannot stall the scan

bool IsDir(const std::wstring& path) {
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

bool ReadBytes(const std::wstring& path, std::string& bytes, size_t limit = 4 << 20) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    char chunk[8192];
    DWORD got = 0;
    bytes.clear();
    while (bytes.size() < limit && ReadFile(file, chunk, sizeof chunk, &got, nullptr) && got) bytes.append(chunk, got);
    CloseHandle(file);
    return true;
}

// The files in a folder matching a pattern such as "*.acf", full paths.
std::vector<std::wstring> FilesIn(const std::wstring& folder, const wchar_t* pattern) {
    std::vector<std::wstring> files;
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileExW((folder + L"\\" + pattern).c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, 0);
    if (find == INVALID_HANDLE_VALUE) return files;
    do {
        if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) files.push_back(folder + L"\\" + data.cFileName);
    } while (FindNextFileW(find, &data));
    FindClose(find);
    return files;
}

std::vector<std::wstring> FoldersIn(const std::wstring& folder) {
    std::vector<std::wstring> folders;
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileExW((folder + L"\\*").c_str(), FindExInfoBasic, &data, FindExSearchLimitToDirectories, nullptr, 0);
    if (find == INVALID_HANDLE_VALUE) return folders;
    do {
        std::wstring name = data.cFileName;
        if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || name == L"." || name == L"..") continue;
        if (data.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
        folders.push_back(folder + L"\\" + name);
    } while (FindNextFileW(find, &data));
    FindClose(find);
    return folders;
}

// Every exe below `root`, up to kMaxDepth folders deep, past installer and runtime folders.
void CollectExes(const std::wstring& root, const std::wstring& relative, int depth, std::vector<ExeFile>& out, size_t& entries) {
    WIN32_FIND_DATAW data;
    std::wstring folder = relative.empty() ? root : root + L"\\" + relative;
    HANDLE find = FindFirstFileExW((folder + L"\\*").c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr,
                                   FIND_FIRST_EX_LARGE_FETCH);
    if (find == INVALID_HANDLE_VALUE) return;
    std::vector<std::wstring> subfolders;
    do {
        if (++entries > kMaxEntries) break;
        std::wstring name = data.cFileName;
        if (name == L"." || name == L"..") continue;
        std::wstring path = relative.empty() ? name : relative + L"\\" + name;
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            // reparse points (junctions) can loop or lead far away
            if (!(data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && !SkipFolder(name)) subfolders.push_back(path);
        } else if (EndsWith(LowerAscii(name), L".exe")) {
            out.push_back({ path, ((uint64_t)data.nFileSizeHigh << 32) | data.nFileSizeLow, false });
        }
    } while (FindNextFileW(find, &data));
    FindClose(find);
    if (depth >= kMaxDepth) return;
    for (const std::wstring& sub : subfolders) CollectExes(root, sub, depth + 1, out, entries);
}

// The product name an exe carries in its version information ("World of Warcraft"), or "".
std::wstring ProductName(const std::wstring& exe) {
    DWORD ignored = 0, size = GetFileVersionInfoSizeW(exe.c_str(), &ignored);
    if (!size || size > (1 << 20)) return L"";
    std::vector<BYTE> data(size);
    if (!GetFileVersionInfoW(exe.c_str(), 0, size, data.data())) return L"";
    struct Translation { WORD language, codePage; } * translations = nullptr;
    UINT bytes = 0;
    std::vector<std::wstring> blocks;
    if (VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", (void**)&translations, &bytes))
        for (UINT i = 0; i < bytes / sizeof(Translation); i++) {
            wchar_t block[64];
            swprintf(block, 64, L"\\StringFileInfo\\%04x%04x\\ProductName", translations[i].language, translations[i].codePage);
            blocks.push_back(block);
        }
    blocks.push_back(L"\\StringFileInfo\\040904b0\\ProductName");
    blocks.push_back(L"\\StringFileInfo\\040904e4\\ProductName");
    for (const std::wstring& block : blocks) {
        wchar_t* value = nullptr;
        UINT length = 0;
        if (VerQueryValueW(data.data(), block.c_str(), (void**)&value, &length) && value && length > 1) return value;
    }
    return L"";
}

// Builds a game from its folder, with `declared` (paths relative to the folder, or full
// paths inside it) counted as the launcher's choice. False if no usable exe is there.
bool MakeGame(Source source, std::wstring name, const std::wstring& folderIn, const std::vector<std::wstring>& declared, Game* game) {
    std::wstring folder = NormalizePath(folderIn);
    if (folder.empty() || !IsDir(folder)) return false;
    std::vector<ExeFile> exes;
    size_t entries = 0;
    CollectExes(folder, L"", 0, exes, entries);
    std::wstring lowerFolder = LowerAscii(folder) + L"\\";
    for (const std::wstring& d : declared) {
        std::wstring rel = LowerAscii(NormalizePath(d));
        if (rel.compare(0, lowerFolder.size(), lowerFolder) == 0) rel = rel.substr(lowerFolder.size());
        for (ExeFile& exe : exes)
            if (LowerAscii(exe.relative) == rel) exe.declared = true;
    }
    std::wstring folderName = FileName(folder);
    std::vector<ExeFile> ranked = RankExes(exes, name.empty() ? folderName : name, folderName);
    if (ranked.empty()) return false;
    if (name.empty()) {   // a folder of the user's: the exe's own product name, else a tidied folder name
        std::wstring parent = folder.substr(0, folder.find_last_of(L'\\'));
        name = GameName(ProductName(folder + L"\\" + ranked[0].relative), folderName, FileName(parent));
    }
    game->name = name;
    game->source = source;
    game->folder = folder;
    game->exes.clear();
    game->paths.clear();
    for (const ExeFile& exe : ranked) {
        game->exes.push_back(Lower(FileName(exe.relative)));
        game->paths.push_back(folder + L"\\" + exe.relative);
    }
    return true;
}

std::wstring RegString(HKEY root, const std::wstring& path, const wchar_t* value) {
    wchar_t buffer[1024];
    DWORD size = sizeof buffer;
    // RRF_RT_REG_SZ also takes REG_EXPAND_SZ values, expanded. (Asking for REG_EXPAND_SZ
    // without RRF_NOEXPAND is refused with ERROR_INVALID_PARAMETER.)
    if (RegGetValueW(root, path.c_str(), value, RRF_RT_REG_SZ, nullptr, buffer, &size) != ERROR_SUCCESS) return L"";
    return buffer;
}

std::vector<std::wstring> RegSubkeys(HKEY root, const std::wstring& path) {
    std::vector<std::wstring> names;
    HKEY key;
    if (RegOpenKeyExW(root, path.c_str(), 0, KEY_READ | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS) return names;
    wchar_t name[256];
    for (DWORD i = 0;; i++) {
        DWORD length = 256;
        if (RegEnumKeyExW(key, i, name, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        names.push_back(name);
    }
    RegCloseKey(key);
    return names;
}

std::wstring ProgramData() {
    wchar_t path[MAX_PATH] = L"C:\\ProgramData";
    SHGetFolderPathW(nullptr, CSIDL_COMMON_APPDATA, nullptr, 0, path);
    return path;
}

// ---------------------------------------------------------------- the launchers

void ScanSteam(std::vector<Game>& found) {
    std::wstring steam = NormalizePath(RegString(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath"));
    if (steam.empty()) steam = NormalizePath(RegString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath"));
    if (steam.empty()) return;
    std::vector<std::wstring> libraries = { steam };
    std::wstring text;
    if (ReadTextFile(steam + L"\\steamapps\\libraryfolders.vdf", text))
        for (const std::wstring& path : VdfValues(text, L"path")) {
            std::wstring library = NormalizePath(path);
            bool known = false;
            for (const std::wstring& l : libraries) known = known || LowerAscii(l) == LowerAscii(library);
            if (!known) libraries.push_back(library);
        }
    int count = 0;
    for (const std::wstring& library : libraries) {
        for (const std::wstring& manifest : FilesIn(library + L"\\steamapps", L"appmanifest_*.acf")) {
            if (!ReadTextFile(manifest, text)) continue;
            std::wstring name = VdfValue(text, L"name"), dir = VdfValue(text, L"installdir");
            if (dir.empty() || SteamToolName(name, VdfValue(text, L"appid"))) continue;
            Game game;
            if (MakeGame(Source::Steam, name, library + L"\\steamapps\\common\\" + dir, {}, &game)) { found.push_back(game); count++; }
        }
    }
    Log(L"games: Steam, %d librar%ls, %d game(s)", (int)libraries.size(), libraries.size() == 1 ? L"y" : L"ies", count);
}

void ScanEpic(std::vector<Game>& found) {
    int count = 0;
    for (const std::wstring& item : FilesIn(ProgramData() + L"\\Epic\\EpicGamesLauncher\\Data\\Manifests", L"*.item")) {
        std::wstring text;
        if (!ReadTextFile(item, text)) continue;
        std::wstring name = JsonString(text, L"DisplayName"), folder = JsonString(text, L"InstallLocation");
        std::wstring exe = JsonString(text, L"LaunchExecutable");
        if (folder.empty() || exe.empty() || LowerAscii(name).compare(0, 13, L"unreal engine") == 0) continue;
        Game game;
        if (MakeGame(Source::Epic, name, folder, { exe }, &game)) { found.push_back(game); count++; }
    }
    Log(L"games: Epic Games, %d game(s)", count);
}

void ScanGog(std::vector<Game>& found) {
    const std::wstring root = L"SOFTWARE\\WOW6432Node\\GOG.com\\Games";
    int count = 0;
    for (const std::wstring& id : RegSubkeys(HKEY_LOCAL_MACHINE, root)) {
        std::wstring key = root + L"\\" + id;
        if (!RegString(HKEY_LOCAL_MACHINE, key, L"dependsOn").empty()) continue;   // DLC
        Game game;
        if (MakeGame(Source::Gog, RegString(HKEY_LOCAL_MACHINE, key, L"gameName"), RegString(HKEY_LOCAL_MACHINE, key, L"path"),
                     { RegString(HKEY_LOCAL_MACHINE, key, L"exe") }, &game)) { found.push_back(game); count++; }
    }
    Log(L"games: GOG, %d game(s)", count);
}

void ScanEa(std::vector<Game>& found) {
    int count = 0;
    for (const wchar_t* root : { L"SOFTWARE\\WOW6432Node\\Electronic Arts", L"SOFTWARE\\WOW6432Node\\EA Games" }) {
        for (const std::wstring& name : RegSubkeys(HKEY_LOCAL_MACHINE, root)) {
            std::wstring lower = LowerAscii(name);
            if (lower == L"ea desktop" || lower == L"ea core" || lower == L"origin" || lower == L"ea app") continue;
            std::wstring folder = RegString(HKEY_LOCAL_MACHINE, std::wstring(root) + L"\\" + name, L"Install Dir");
            Game game;
            if (MakeGame(Source::Ea, name, folder, {}, &game)) { found.push_back(game); count++; }
        }
    }
    Log(L"games: EA app, %d game(s)", count);
}

void ScanUbisoft(std::vector<Game>& found) {
    const std::wstring root = L"SOFTWARE\\WOW6432Node\\Ubisoft\\Launcher\\Installs";
    int count = 0;
    for (const std::wstring& id : RegSubkeys(HKEY_LOCAL_MACHINE, root)) {
        Game game;
        if (MakeGame(Source::Ubisoft, L"", RegString(HKEY_LOCAL_MACHINE, root + L"\\" + id, L"InstallDir"), {}, &game)) {
            found.push_back(game);
            count++;
        }
    }
    Log(L"games: Ubisoft Connect, %d game(s)", count);
}

// Xbox app games live in a folder on each drive (XboxGames by default; the drive's
// .GamingRoot file names it), one folder per game with its files under Content.
void ScanXbox(std::vector<Game>& found) {
    int count = 0;
    DWORD drives = GetLogicalDrives();
    for (int d = 2; d < 26; d++) {   // from C:
        if (!(drives & (1u << d))) continue;
        std::wstring drive = std::wstring(1, (wchar_t)(L'A' + d)) + L":";
        if (GetDriveTypeW((drive + L"\\").c_str()) != DRIVE_FIXED) continue;
        std::string bytes;
        std::wstring folder = ReadBytes(drive + L"\\.GamingRoot", bytes, 4096) ? GamingRootFolder(bytes) : L"";
        if (folder.empty()) folder = L"XboxGames";
        std::wstring root = drive + L"\\" + folder;
        if (!IsDir(root)) continue;
        for (const std::wstring& gameFolder : FoldersIn(root)) {
            std::wstring content = IsDir(gameFolder + L"\\Content") ? gameFolder + L"\\Content" : gameFolder;
            std::wstring xml, name;
            std::vector<std::wstring> declared;
            if (ReadTextFile(content + L"\\MicrosoftGame.config", xml)) {
                declared = XboxExecutables(xml);
                name = XboxDisplayName(xml);
            }
            if (name.empty()) name = FileName(gameFolder);
            Game game;
            if (MakeGame(Source::Xbox, name, content, declared, &game)) { found.push_back(game); count++; }
        }
    }
    Log(L"games: Xbox, %d game(s)", count);
}

// A folder the user picked. Usually a library: every folder in it is one game. It counts as
// one game itself only when it looks like one: its likeliest exe sits right in it (like
// WoW Forever's Wow.exe) and at most one folder inside it looks like a game. A stray exe in
// a library folder does not make the whole library one game.
void ScanFolder(const std::wstring& folderIn, std::vector<Game>& found) {
    std::wstring folder = NormalizePath(folderIn);
    std::vector<Game> inside;
    for (const std::wstring& gameFolder : FoldersIn(folder)) {
        if (SkipFolder(FileName(gameFolder))) continue;
        Game game;
        if (MakeGame(Source::Folder, L"", gameFolder, {}, &game)) inside.push_back(game);
    }
    Game whole;
    bool oneGame = !FilesIn(folder, L"*.exe").empty() && inside.size() <= 1 && MakeGame(Source::Folder, L"", folder, {}, &whole) &&
                   LowerAscii(whole.paths[0].substr(0, whole.paths[0].find_last_of(L'\\'))) == LowerAscii(folder);
    if (oneGame) {
        found.push_back(whole);
        Log(L"games: folder %ls is one game (%ls)", folder.c_str(), whole.exes[0].c_str());
        return;
    }
    for (Game& game : inside) found.push_back(game);
    Log(L"games: folder %ls, %d game(s)", folder.c_str(), (int)inside.size());
}

}  // namespace

std::vector<Game> Scan(const std::vector<std::wstring>& folders) {
    std::vector<Game> found;
    DWORD started = GetTickCount();
    // The launchers first: their names are better than folder names, and Tidy keeps the first.
    ScanSteam(found);
    ScanEpic(found);
    ScanGog(found);
    ScanEa(found);
    ScanUbisoft(found);
    ScanXbox(found);
    for (const std::wstring& folder : folders) ScanFolder(folder, found);
    Tidy(found);
    Log(L"games: %d game(s) found in %lu ms", (int)found.size(), GetTickCount() - started);
    return found;
}

}  // namespace games
