// Flickerless: unit tests for the game finder's portable logic (src/games_core.h).
//   g++ -std=c++17 -Wall -Wextra -o games_test tests/games_test.cpp && ./games_test
#include "../src/games_core.h"
#include <cstdio>
#include <string>

using namespace games;

static int failures = 0;
#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static std::wstring TopExe(std::vector<ExeFile> exes, const std::wstring& name, const std::wstring& folder) {
    std::vector<ExeFile> ranked = RankExes(exes, name, folder);
    return ranked.empty() ? L"" : FileName(ranked[0].relative);
}

int main() {
    // ---- Steam
    const std::wstring libraries =
        L"\"libraryfolders\"\n{\n\t\"0\"\n\t{\n\t\t\"path\"\t\t\"C:\\\\Program Files (x86)\\\\Steam\"\n\t\t\"label\"\t\t\"\"\n"
        L"\t\t\"apps\"\n\t\t{\n\t\t\t\"228980\"\t\t\"123\"\n\t\t}\n\t}\n\t\"1\"\n\t{\n\t\t\"path\"\t\t\"D:\\\\SteamLibrary\"\n\t}\n}\n";
    std::vector<std::wstring> paths = VdfValues(libraries, L"path");
    CHECK(paths.size() == 2);
    CHECK(paths.size() == 2 && paths[0] == L"C:\\Program Files (x86)\\Steam");
    CHECK(paths.size() == 2 && paths[1] == L"D:\\SteamLibrary");
    CHECK(VdfValue(libraries, L"label") == L"");
    CHECK(VdfValues(libraries, L"apps").empty());   // a block, not a value

    const std::wstring acf =
        L"\"AppState\"\n{\n\t\"appid\"\t\t\"1245620\"\n\t\"Universe\"\t\t\"1\"\n\t\"name\"\t\t\"ELDEN RING\"\n"
        L"\t\"installdir\"\t\t\"ELDEN RING\"\n\t\"UserConfig\"\n\t{\n\t\t\"language\"\t\t\"english\"\n\t}\n}\n";
    CHECK(VdfValue(acf, L"name") == L"ELDEN RING");
    CHECK(VdfValue(acf, L"InstallDir") == L"ELDEN RING");   // keys without case
    CHECK(VdfValue(acf, L"appid") == L"1245620");
    CHECK(VdfValue(L"// comment \"name\" \"x\"\n\"name\" \"real\"", L"name") == L"real");
    CHECK(VdfValue(L"\"name\" \"Say \\\"hi\\\"\"", L"name") == L"Say \"hi\"");

    CHECK(SteamToolName(L"Steamworks Common Redistributables", L"228980"));
    CHECK(SteamToolName(L"Proton Experimental", L"1493710"));
    CHECK(SteamToolName(L"Proton 9.0", L"1"));
    CHECK(SteamToolName(L"Steam Linux Runtime 3.0 (sniper)", L"1"));
    CHECK(!SteamToolName(L"Cyberpunk 2077", L"1091500"));
    CHECK(!SteamToolName(L"Protontown", L"1"));

    // ---- Epic
    const std::wstring item =
        L"{\n\t\"FormatVersion\": 0,\n\t\"DisplayName\": \"Alan Wake 2\",\n"
        L"\t\"InstallLocation\": \"D:\\\\Epic Games\\\\AlanWake2\",\n\t\"LaunchExecutable\": \"AlanWake2.exe\",\n"
        L"\t\"Escaped\": \"a\\/b \\u00e9\"\n}";
    CHECK(JsonString(item, L"DisplayName") == L"Alan Wake 2");
    CHECK(JsonString(item, L"InstallLocation") == L"D:\\Epic Games\\AlanWake2");
    CHECK(JsonString(item, L"LaunchExecutable") == L"AlanWake2.exe");
    CHECK(JsonString(item, L"Escaped") == L"a/b \u00e9");
    CHECK(JsonString(item, L"FormatVersion") == L"");   // a number, not a string
    CHECK(JsonString(item, L"Missing") == L"");

    // ---- Xbox
    const std::wstring config =
        L"<?xml version=\"1.0\"?><Game configVersion=\"1\"><ExecutableList>"
        L"<Executable Name=\"Binaries/WinGDK/Forza.exe\" TargetDeviceFamily=\"PC\" Id=\"Game\" />"
        L"<Executable Name=\"gamelaunchhelper.exe\" Id=\"Helper\" /></ExecutableList>"
        L"<ShellVisuals DefaultDisplayName=\"Forza Horizon 5\" PublisherDisplayName=\"Xbox\" /></Game>";
    std::vector<std::wstring> declared = XboxExecutables(config);
    CHECK(declared.size() == 2 && declared[0] == L"Binaries\\WinGDK\\Forza.exe");
    CHECK(XboxDisplayName(config) == L"Forza Horizon 5");
    CHECK(XboxDisplayName(L"<ShellVisuals DefaultDisplayName=\"ms-resource:Name\" />") == L"");

    std::string root("RGBX\x01\x00\x00\x00", 8);
    for (char c : std::string("XboxGames")) { root += c; root += '\0'; }
    root += std::string("\0\0", 2);
    CHECK(GamingRootFolder(root) == L"XboxGames");
    CHECK(GamingRootFolder("nonsense") == L"");

    // ---- paths
    CHECK(NormalizePath(L"C:/Games/Foo/") == L"C:\\Games\\Foo");
    CHECK(NormalizePath(L"C:\\") == L"C:\\");
    CHECK(Squash(L"ELDEN RING\u2122") == L"eldenring");

    // ---- skipping
    CHECK(SkipExe(L"unins000.exe"));
    CHECK(SkipExe(L"UnityCrashHandler64.exe"));
    CHECK(SkipExe(L"vc_redist.x64.exe"));
    CHECK(SkipExe(L"EasyAntiCheat_EOS_Setup.exe"));
    CHECK(SkipExe(L"CrashReportClient.exe"));
    CHECK(SkipExe(L"readme.txt"));
    CHECK(!SkipExe(L"CrashBandicoot.exe"));   // a game named Crash is still a game
    CHECK(!SkipExe(L"eldenring.exe"));
    CHECK(!SkipExe(L"Wow.exe"));
    CHECK(SkipFolder(L"_CommonRedist"));
    CHECK(SkipFolder(L"EasyAntiCheat"));
    CHECK(!SkipFolder(L"Binaries"));
    CHECK(!SkipFolder(L"Game"));

    // ---- picking the game's exe
    // Unreal Engine: the root exe is only a starter; the shipping exe owns the window
    CHECK(TopExe({ { L"Stray.exe", 300000, true },
                   { L"Hk_project\\Binaries\\Win64\\Stray-Win64-Shipping.exe", 90 << 20, false },
                   { L"Engine\\Binaries\\Win64\\CrashReportClient.exe", 20 << 20, false } },
                 L"Stray", L"Stray") == L"Stray-Win64-Shipping.exe");
    // Unity: named after the game, next to its crash handler
    CHECK(TopExe({ { L"UnityCrashHandler64.exe", 1 << 20, false }, { L"Hollow Knight.exe", 600000, false } }, L"Hollow Knight",
                 L"Hollow Knight") == L"Hollow Knight.exe");
    // a launcher and a config tool beside the game
    CHECK(TopExe({ { L"Launcher.exe", 5 << 20, false }, { L"GameConfig.exe", 2 << 20, false }, { L"bin\\x64\\witcher3.exe", 60 << 20, false } },
                 L"The Witcher 3: Wild Hunt", L"The Witcher 3") == L"witcher3.exe");
    // the launcher's declared exe wins over a bigger stranger
    CHECK(TopExe({ { L"AlanWake2.exe", 30 << 20, true }, { L"bigtool.exe", 200 << 20, false } }, L"Alan Wake 2", L"AlanWake2") ==
          L"AlanWake2.exe");
    // nothing usable
    CHECK(TopExe({ { L"unins000.exe", 1 << 20, false }, { L"_CommonRedist\\vcredist_x64.exe", 1 << 20, false } }, L"X", L"X") == L"");
    // the same file name twice counts once
    CHECK(RankExes({ { L"x64\\game.exe", 10 << 20, false }, { L"x86\\game.exe", 9 << 20, false }, { L"other.exe", 1 << 20, false } },
                   L"Game", L"Game").size() == 2);

    // ---- names of games the user added
    CHECK(GameName(L"World of Warcraft", L"_forever_", L"World of Warcraft") == L"World of Warcraft");
    CHECK(GameName(L"", L"_forever_", L"World of Warcraft") == L"World of Warcraft (forever)");
    CHECK(GameName(L"", L"_classic_", L"") == L"classic");
    CHECK(GameName(L"Unity Player", L"Hollow Knight", L"Games") == L"Hollow Knight");   // the engine's name is not the game's
    CHECK(GameName(L"Game Launcher", L"Some Game", L"Games") == L"Some Game");
    CHECK(GameName(L"", L"bbport-windows", L"Games") == L"bbport-windows");
    CHECK(GameName(L"Celeste ", L"Celeste", L"Games") == L"Celeste");

    // ---- Linux: native programs have no extension, paths use '/'
    CHECK(!SkipExe(L"Celeste", false));
    CHECK(SkipExe(L"Celeste", true));                 // Windows rules: not an exe
    CHECK(SkipExe(L"libfmod.so.13", false));
    CHECK(SkipExe(L"start.sh", false));
    CHECK(!SkipExe(L"eldenring.exe", false));        // Proton games keep their .exe
    CHECK(RankExes({ { L"lib/x86_64/Celeste", 40 << 20, false }, { L"Celeste", 30 << 20, false },
                     { L"lib/libSDL2.so", 2 << 20, false } }, L"Celeste", L"Celeste", 6, false)[0].relative == L"Celeste");

    // ---- tidying
    std::vector<Game> found = {
        { L"Zeta", Source::Steam, L"C:\\G\\Zeta", { L"zeta.exe" }, {} },
        { L"alpha", Source::Added, L"D:\\Mine\\Alpha", { L"alpha.exe" }, {} },
        { L"Zeta copy", Source::Added, L"c:\\g\\zeta", { L"zeta.exe" }, {} },   // same folder, found again
        { L"Empty", Source::Added, L"D:\\Mine\\Empty", {}, {} },
        { L"Other", Source::Gog, L"E:\\Other", { L"game.exe" }, {} },
        { L"Another", Source::Gog, L"E:\\Another", { L"game.exe" }, {} },          // same exe name, still its own game
    };
    Tidy(found);
    CHECK(found.size() == 4);
    CHECK(found.size() == 4 && found[0].name == L"alpha" && found[1].name == L"Another" && found[3].name == L"Zeta");
    CHECK(found.size() == 4 && found[3].source == Source::Steam);

    if (failures) {
        std::printf("%d games check(s) failed\n", failures);
        return 1;
    }
    std::printf("games tests passed\n");
    return 0;
}
