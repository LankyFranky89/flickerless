// Flickerless for Linux: unit tests for the Linux parts, run without a desktop:
// recognising programs (native and Proton), finding games in a made-up home folder, and
// reading screens through a stand-in kscreen-doctor.
#include "../src/focus.h"
#include "../src/linux_games.h"
#include "../src/vrr.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <cstdio>

static int failures = 0;
#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                 \
        }                                                               \
    } while (0)

static void Write(const QString& path, const QByteArray& data, bool program = false) {
    QDir().mkpath(path.left(path.lastIndexOf('/')));
    QFile file(path);
    file.open(QIODevice::WriteOnly);
    file.write(data);
    file.close();
    if (program) file.setPermissions(file.permissions() | QFileDevice::ExeOwner | QFileDevice::ExeUser);
}

// A stand-in for a native Linux game: an ELF header and some size.
static QByteArray Elf(int size) { return QByteArray("\x7f" "ELF", 4) + QByteArray(size, '\0'); }

static const games::Game* Find(const std::vector<games::Game>& found, const QString& name) {
    for (const auto& game : found)
        if (QString::fromStdWString(game.name) == name) return &game;
    return nullptr;
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);

    // ---- which program has focus
    CHECK(focus::ProgramFrom("/home/u/.local/share/Steam/steamapps/common/Celeste/Celeste", {}) == "celeste");
    CHECK(focus::ProgramFrom("/home/u/.steam/steam/steamapps/common/Proton 9.0/files/bin/wine64-preloader",
                             { "wine64-preloader", "Z:\\home\\u\\games\\ELDEN RING\\Game\\eldenring.exe" }) == "eldenring.exe");
    CHECK(focus::ProgramFrom("/usr/bin/wine64", { "wine64", "C:/Games/WoW/Wow.exe", "-console" }) == "wow.exe");
    CHECK(focus::ProgramFrom("/usr/lib/firefox/firefox", { "firefox", "--new-window" }) == "firefox");
    CHECK(focus::ProgramFrom("/usr/bin/wine64-preloader", { "wine64-preloader" }) == "wine64-preloader");   // nothing better known

    // ---- finding games in a made-up home folder
    QTemporaryDir home;
    QString h = home.path();
    // Steam, with a second library listed in libraryfolders.vdf
    QString steam = h + "/.local/share/Steam";
    Write(steam + "/steamapps/libraryfolders.vdf",
          QString("\"libraryfolders\"\n{\n\t\"0\"\n\t{\n\t\t\"path\"\t\t\"%1\"\n\t}\n\t\"1\"\n\t{\n\t\t\"path\"\t\t\"%2/Games/SteamLibrary\"\n\t}\n}\n")
              .arg(steam, h).toUtf8());
    Write(steam + "/steamapps/appmanifest_504230.acf", "\"AppState\"\n{\n\t\"appid\"\t\t\"504230\"\n\t\"name\"\t\t\"Celeste\"\n\t\"installdir\"\t\t\"Celeste\"\n}\n");
    Write(steam + "/steamapps/common/Celeste/Celeste", Elf(40000), true);
    Write(steam + "/steamapps/common/Celeste/lib64/libSDL2.so", Elf(9000), true);
    Write(steam + "/steamapps/common/Celeste/Celeste.sh", "#!/bin/sh\n", true);
    Write(steam + "/appcache/librarycache/504230_icon.jpg", "jpg");
    Write(steam + "/steamapps/appmanifest_1493710.acf", "\"AppState\"\n{\n\t\"appid\"\t\t\"1493710\"\n\t\"name\"\t\t\"Proton Experimental\"\n\t\"installdir\"\t\t\"Proton - Experimental\"\n}\n");
    Write(steam + "/steamapps/common/Proton - Experimental/proton", Elf(100), true);
    QString lib2 = h + "/Games/SteamLibrary";
    Write(lib2 + "/steamapps/appmanifest_1245620.acf", "\"AppState\"\n{\n\t\"appid\"\t\t\"1245620\"\n\t\"name\"\t\t\"ELDEN RING\"\n\t\"installdir\"\t\t\"ELDEN RING\"\n}\n");
    Write(lib2 + "/steamapps/common/ELDEN RING/Game/eldenring.exe", QByteArray(90000, 'x'));
    Write(lib2 + "/steamapps/common/ELDEN RING/Game/EasyAntiCheat/EasyAntiCheat_EOS_Setup.exe", QByteArray(100, 'x'));
    // ~/.steam/steam is a link to the same Steam: found once, not twice
    QDir().mkpath(h + "/.steam");
    QFile::link(steam, h + "/.steam/steam");
    // Heroic: an Epic game through Legendary, and a GOG game
    Write(h + "/.config/heroic/legendaryConfig/legendary/installed.json",
          QString("{\"Fortune\": {\"title\": \"Alan Wake 2\", \"install_path\": \"%1/Games/Heroic/AlanWake2\", \"executable\": \"AlanWake2.exe\"}}").arg(h).toUtf8());
    Write(h + "/Games/Heroic/AlanWake2/AlanWake2.exe", QByteArray(50000, 'x'));
    Write(h + "/Games/Heroic/AlanWake2/tools/benchmark.exe", QByteArray(90000, 'x'));
    Write(h + "/.config/heroic/gog_store/installed.json",
          QString("{\"installed\": [{\"appName\": \"1207658924\", \"install_path\": \"%1/Games/Heroic/The Witcher 3\"}]}").arg(h).toUtf8());
    Write(h + "/Games/Heroic/The Witcher 3/bin/x64/witcher3.exe", QByteArray(60000, 'x'));
    // added by the user: a native program, and one that has been deleted since
    Write(h + "/Games/MyGame/mygame", Elf(30000), true);

    std::vector<games::Game> found = linux_games::Scan(
        { (h + "/Games/MyGame/mygame").toStdWString(), (h + "/Gone/gone").toStdWString() }, h.toStdWString());
    CHECK(found.size() == 5);
    const games::Game* celeste = Find(found, "Celeste");
    CHECK(celeste && celeste->exes[0] == L"celeste" && celeste->source == games::Source::Steam);
    CHECK(celeste && celeste->exes.size() == 1);   // not the library, not the script
    const games::Game* elden = Find(found, "ELDEN RING");
    CHECK(elden && elden->exes[0] == L"eldenring.exe");   // a Proton game: its Windows exe
    CHECK(!Find(found, "Proton Experimental"));
    const games::Game* alan = Find(found, "Alan Wake 2");
    CHECK(alan && alan->exes[0] == L"alanwake2.exe" && alan->source == games::Source::Epic);
    const games::Game* witcher = Find(found, "The Witcher 3");
    CHECK(witcher && witcher->exes[0] == L"witcher3.exe" && witcher->source == games::Source::Gog);
    const games::Game* mine = Find(found, "MyGame");
    CHECK(mine && mine->exes[0] == L"mygame" && mine->source == games::Source::Added);
    CHECK(celeste && QString::fromStdWString(linux_games::SteamIcon(celeste->folder)).endsWith("504230_icon.jpg") == false);   // SteamIcon looks in the real $HOME

    // ---- screens, through a stand-in kscreen-doctor
    QTemporaryDir bin;
    Write(bin.path() + "/kscreen-doctor",
          "#!/bin/sh\n"
          "if [ \"$1\" = -j ]; then cat <<'J'\n"
          "{\"outputs\":[{\"name\":\"DP-1\",\"enabled\":true,\"capabilities\":3,\"vrrPolicy\":2,\"currentModeId\":\"5\","
          "\"modes\":[{\"id\":\"5\",\"refreshRate\":239.96}]},"
          "{\"name\":\"HDMI-A-1\",\"enabled\":true,\"capabilities\":1,\"vrrPolicy\":0,\"currentModeId\":\"1\","
          "\"modes\":[{\"id\":\"1\",\"refreshRate\":60.0}]}]}\n"
          "J\nelse echo \"$@\" >> \"$(dirname \"$0\")/calls\"; fi\n",
          true);
    qputenv("PATH", (bin.path() + ":" + qgetenv("PATH")).toUtf8());
    CHECK(vrr::Available());
    std::vector<vrr::Screen> screens = vrr::Screens();
    CHECK(screens.size() == 2);
    CHECK(screens.size() == 2 && screens[0].name == "DP-1" && screens[0].capable && screens[0].policy == vrr::Automatic && screens[0].hz == 240);
    CHECK(screens.size() == 2 && !screens[1].capable && screens[1].hz == 60);
    CHECK(vrr::SetPolicy("DP-1", vrr::Never));
    QFile calls(bin.path() + "/calls");
    CHECK(calls.open(QIODevice::ReadOnly) && calls.readAll().trimmed() == "output.DP-1.vrrpolicy.never");

    if (failures) {
        std::printf("%d Linux check(s) failed\n", failures);
        return 1;
    }
    std::printf("Linux tests passed\n");
    return 0;
}
