// Flickerless for Linux: the game finder (see linux_games.h).
#include "linux_games.h"
#include "log.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

#include <map>

namespace linux_games {
namespace {

using games::Game;
using games::Source;

const int kMaxDepth = 5;
const int kMaxEntries = 6000;

QString Q(const std::wstring& s) { return QString::fromStdWString(s); }
std::wstring W(const QString& s) { return s.toStdWString(); }

std::wstring ReadText(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return L"";
    return W(QString::fromUtf8(file.read(8 << 20)));
}

// A native Linux program: an executable ELF file.
bool IsElfProgram(const QFileInfo& info) {
    if (!info.isFile() || !info.isExecutable()) return false;
    QFile file(info.absoluteFilePath());
    if (!file.open(QIODevice::ReadOnly)) return false;
    return file.read(4) == QByteArray("\x7f" "ELF", 4);
}

// Every program below `root` (Windows .exe files for Proton games, ELF programs for native
// ones), up to kMaxDepth folders deep, past installer and runtime folders. Relative paths
// use '/'.
void Collect(const QString& root, const QString& relative, int depth, std::vector<games::ExeFile>& out, int& entries) {
    QDir dir(relative.isEmpty() ? root : root + "/" + relative);
    const QFileInfoList list = dir.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden, QDir::Name);
    std::vector<QString> folders;
    for (const QFileInfo& info : list) {
        if (++entries > kMaxEntries) return;
        QString path = relative.isEmpty() ? info.fileName() : relative + "/" + info.fileName();
        if (info.isSymLink()) continue;   // links can loop or lead far away
        if (info.isDir()) {
            if (!games::SkipFolder(W(info.fileName()))) folders.push_back(path);
        } else if (info.fileName().endsWith(".exe", Qt::CaseInsensitive) || IsElfProgram(info)) {
            out.push_back({ W(path), (uint64_t)info.size(), false });
        }
    }
    if (depth >= kMaxDepth) return;
    for (const QString& sub : folders) Collect(root, sub, depth + 1, out, entries);
}

bool MakeGame(Source source, std::wstring name, const QString& folderIn, const std::vector<std::wstring>& declared, Game* game) {
    QString folder = QDir::cleanPath(folderIn);
    if (folder.isEmpty() || !QFileInfo(folder).isDir()) return false;
    std::vector<games::ExeFile> exes;
    int entries = 0;
    Collect(folder, "", 0, exes, entries);
    for (const std::wstring& d : declared) {
        QString rel = QDir::cleanPath(Q(d));
        if (rel.startsWith(folder + "/")) rel = rel.mid(folder.size() + 1);
        for (auto& exe : exes)
            if (Q(exe.relative).compare(rel, Qt::CaseInsensitive) == 0) exe.declared = true;
    }
    std::wstring folderName = W(QFileInfo(folder).fileName());
    std::vector<games::ExeFile> ranked = games::RankExes(exes, name.empty() ? folderName : name, folderName, 6, false);
    if (ranked.empty()) return false;
    game->name = name.empty() ? folderName : name;
    game->source = source;
    game->folder = W(folder);
    game->exes.clear();
    game->paths.clear();
    for (const auto& exe : ranked) {
        game->exes.push_back(games::LowerAscii(games::FileName(exe.relative)));
        game->paths.push_back(W(folder + "/" + Q(exe.relative)));
    }
    return true;
}

// ---------------------------------------------------------------- Steam

std::vector<QString> SteamRoots(const QString& home) {
    std::vector<QString> roots;
    QSet<QString> seen;
    for (const QString& candidate : { home + "/.steam/steam", home + "/.local/share/Steam", home + "/.steam/root",
                                      home + "/.var/app/com.valvesoftware.Steam/.local/share/Steam",
                                      home + "/.var/app/com.valvesoftware.Steam/data/Steam" }) {
        QString real = QFileInfo(candidate).canonicalFilePath();   // ~/.steam/steam is usually a link
        if (real.isEmpty() || seen.contains(real) || !QFileInfo(real + "/steamapps").isDir()) continue;
        seen.insert(real);
        roots.push_back(real);
    }
    return roots;
}

void ScanSteam(const QString& home, std::vector<Game>& found) {
    std::vector<QString> libraries;
    QSet<QString> seen;
    auto addLibrary = [&](const QString& path) {
        QString real = QFileInfo(path).canonicalFilePath();
        if (!real.isEmpty() && !seen.contains(real)) {
            seen.insert(real);
            libraries.push_back(real);
        }
    };
    std::vector<QString> roots = SteamRoots(home);
    for (const QString& root : roots) {
        addLibrary(root);
        for (const std::wstring& path : games::VdfValues(ReadText(root + "/steamapps/libraryfolders.vdf"), L"path")) addLibrary(Q(path));
    }
    int count = 0;
    for (const QString& library : libraries) {
        QDir apps(library + "/steamapps");
        for (const QString& manifest : apps.entryList({ "appmanifest_*.acf" }, QDir::Files)) {
            std::wstring text = ReadText(apps.filePath(manifest));
            std::wstring name = games::VdfValue(text, L"name"), dir = games::VdfValue(text, L"installdir");
            if (dir.empty() || games::SteamToolName(name, games::VdfValue(text, L"appid"))) continue;
            Game game;
            if (MakeGame(Source::Steam, name, library + "/steamapps/common/" + Q(dir), {}, &game)) {
                found.push_back(game);
                count++;
            }
        }
    }
    Log(L"games: Steam, %d install(s), %d librar%ls, %d game(s)", (int)roots.size(), (int)libraries.size(),
        libraries.size() == 1 ? L"y" : L"ies", count);
}

// ---------------------------------------------------------------- Heroic (Epic Games and GOG)

QJsonDocument ReadJson(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return QJsonDocument();
    return QJsonDocument::fromJson(file.readAll());
}

void ScanHeroic(const QString& home, std::vector<Game>& found) {
    int epic = 0, gog = 0;
    for (const QString& config : { home + "/.config/heroic", home + "/.var/app/com.heroicgameslauncher.hgl/config/heroic" }) {
        // Epic, through Legendary: {"AppName": {"title", "install_path", "executable"}, ...}
        QJsonObject installed = ReadJson(config + "/legendaryConfig/legendary/installed.json").object();
        for (auto it = installed.begin(); it != installed.end(); ++it) {
            QJsonObject entry = it.value().toObject();
            QString folder = entry.value("install_path").toString(), exe = entry.value("executable").toString();
            if (folder.isEmpty()) continue;
            Game game;
            if (MakeGame(Source::Epic, W(entry.value("title").toString()), folder, { W(exe) }, &game)) {
                found.push_back(game);
                epic++;
            }
        }
        // GOG: {"installed": [{"appName", "install_path", ...}]}; the folder is named after the game
        const QJsonArray list = ReadJson(config + "/gog_store/installed.json").object().value("installed").toArray();
        for (const QJsonValue& value : list) {
            QString folder = value.toObject().value("install_path").toString();
            if (folder.isEmpty()) continue;
            Game game;
            if (MakeGame(Source::Gog, L"", folder, {}, &game)) {
                found.push_back(game);
                gog++;
            }
        }
    }
    Log(L"games: Heroic, %d Epic Games and %d GOG game(s)", epic, gog);
}

// ---------------------------------------------------------------- added by the user

void ScanAdded(const std::wstring& pathIn, std::vector<Game>& found) {
    QFileInfo info(Q(pathIn));
    if (!info.isFile()) {
        Log(L"games: added %ls is not there any more", pathIn.c_str());
        return;
    }
    Game game;
    game.source = Source::Added;
    game.folder = W(info.absolutePath());
    QString parent = QFileInfo(info.absolutePath()).dir().dirName();
    game.name = games::GameName(L"", W(info.dir().dirName()), W(parent));
    game.exes = { games::LowerAscii(W(info.fileName())) };
    game.paths = { W(info.absoluteFilePath()) };
    found.push_back(game);
    Log(L"games: added %ls (%ls)", game.name.c_str(), game.exes[0].c_str());
}

}  // namespace

std::vector<Game> Scan(const std::vector<std::wstring>& added, const std::wstring& homeIn) {
    QString home = homeIn.empty() ? QDir::homePath() : Q(homeIn);
    std::vector<Game> found;
    for (const std::wstring& path : added) ScanAdded(path, found);   // the user's own pick wins (Tidy keeps the first)
    ScanSteam(home, found);
    ScanHeroic(home, found);
    games::Tidy(found);
    Log(L"games: %d game(s) found", (int)found.size());
    return found;
}

std::wstring SteamIcon(const std::wstring& gameFolder) {
    // gameFolder is <library>/steamapps/common/<dir>; the manifest that names <dir> has the app id
    QFileInfo folder(Q(gameFolder));
    QDir steamapps = folder.dir();   // common
    steamapps.cdUp();
    for (const QString& manifest : steamapps.entryList({ "appmanifest_*.acf" }, QDir::Files)) {
        std::wstring text = ReadText(steamapps.filePath(manifest));
        if (Q(games::VdfValue(text, L"installdir")) != folder.fileName()) continue;
        QString id = Q(games::VdfValue(text, L"appid"));
        for (const QString& root : SteamRoots(QDir::homePath())) {
            for (const QString& name : { id + "_icon.jpg", id + "/icon.jpg", id + "_logo.png" }) {
                QString path = root + "/appcache/librarycache/" + name;
                if (QFileInfo(path).isFile()) return W(path);
            }
        }
    }
    return L"";
}

}  // namespace linux_games
