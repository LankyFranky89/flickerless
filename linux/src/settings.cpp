// Flickerless for Linux: settings (see settings.h).
#include "settings.h"
#include "log.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>

namespace {

std::wstring LowerW(const std::wstring& s) { return QString::fromStdWString(s).toLower().toStdWString(); }

const char* kAppsHeader =
    "# Programs Flickerless looks after, one per line: the program's file name, as it runs.\n"
    "# On Linux, a program on this list has VRR switched off on its screen while it has focus.\n"
    "# Native games by their program name (\"Celeste\"), Proton games by their Windows exe (\"eldenring.exe\").\n";

}  // namespace

void Settings::Load() {
    QByteArray override = qgetenv("FLICKERLESS_CONFIG");
    folder = override.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/flickerless"
                                : QString::fromLocal8Bit(override);
    QDir().mkpath(folder);
    QSettings ini(IniPath(), QSettings::IniFormat);
    fixOn = ini.value("settings/fixOn", true).toBool();
    notifyFix = ini.value("settings/notifyFix", true).toBool();
    welcomed = ini.value("settings/welcomed", false).toBool();
    gameExes.clear();
    for (const QString& path : ini.value("settings/gameExes").toString().split('|', Qt::SkipEmptyParts))
        gameExes.push_back(path.toStdWString());
    gameNames.clear();
    ini.beginGroup("names");
    for (const QString& key : ini.childKeys()) {
        // QSettings keeps '/' and '\' out of keys, so folders are stored percent-encoded
        QString folderKey = QString::fromUtf8(QByteArray::fromPercentEncoding(key.toUtf8()));
        QString name = ini.value(key).toString().trimmed();
        if (!name.isEmpty()) gameNames[LowerW(folderKey.toStdWString())] = name.toStdWString();
    }
    ini.endGroup();
    owedVrr.clear();
    ini.beginGroup("owed");
    for (const QString& key : ini.childKeys()) owedVrr[key] = ini.value(key).toInt();
    ini.endGroup();
    LoadApps();
}

void Settings::Save() const {
    QSettings ini(IniPath(), QSettings::IniFormat);
    ini.setValue("settings/fixOn", fixOn);
    ini.setValue("settings/notifyFix", notifyFix);
    ini.setValue("settings/welcomed", welcomed);
    QStringList exes;
    for (const std::wstring& path : gameExes) exes << QString::fromStdWString(path);
    ini.setValue("settings/gameExes", exes.join('|'));
    ini.remove("names");
    ini.beginGroup("names");
    for (const auto& entry : gameNames)
        ini.setValue(QString::fromUtf8(QString::fromStdWString(entry.first).toUtf8().toPercentEncoding()), QString::fromStdWString(entry.second));
    ini.endGroup();
    ini.remove("owed");
    ini.beginGroup("owed");
    for (const auto& entry : owedVrr) ini.setValue(entry.first, entry.second);
    ini.endGroup();
    ini.sync();
}

void Settings::LoadApps() {
    QFile file(AppsPath());
    if (!file.exists()) {   // nothing listed at first: on KDE, desktop programs get no VRR anyway
        apps.clear();
        SaveApps();
        return;
    }
    if (file.open(QIODevice::ReadOnly)) {
        std::wstring text = QString::fromUtf8(file.readAll()).toStdWString();
        apps = core::ParseAppList(text, [](const std::wstring& s) { return LowerW(s); });
    }
    appsStamp_ = QFileInfo(AppsPath()).lastModified().toMSecsSinceEpoch();
}

void Settings::SaveApps() const {
    QFile file(AppsPath());
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        Log(L"could not write %ls", AppsPath().toStdWString().c_str());
        return;
    }
    QByteArray text = kAppsHeader;
    for (const core::App& app : apps) text += QString::fromStdWString(app.exe).toUtf8() + "\n";
    file.write(text);
    file.close();
    const_cast<Settings*>(this)->appsStamp_ = QFileInfo(AppsPath()).lastModified().toMSecsSinceEpoch();
}

bool Settings::AppsChangedOnDisk() {
    // missing for a moment is how many editors save: the list in use stays, it is not emptied
    if (!QFileInfo::exists(AppsPath())) return false;
    qint64 stamp = QFileInfo(AppsPath()).lastModified().toMSecsSinceEpoch();
    if (stamp == appsStamp_) return false;
    LoadApps();
    return true;
}

static QString AutostartPath() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/autostart/flickerless.desktop";
}

bool AutostartEnabled() { return QFileInfo(AutostartPath()).isFile(); }

void SetAutostart(bool on) {
    if (!on) {
        QFile::remove(AutostartPath());
        Log(L"start at login: off");
        return;
    }
    QDir().mkpath(QFileInfo(AutostartPath()).absolutePath());
    QFile file(AutostartPath());
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return;
    // an AppImage runs from a temporary mount: the AppImage file itself is what to start
    QByteArray appImage = qgetenv("APPIMAGE");
    QString exec = appImage.isEmpty() ? QCoreApplication::applicationFilePath() : QString::fromLocal8Bit(appImage);
    file.write(QString("[Desktop Entry]\nType=Application\nName=Flickerless\nComment=Stops VRR flicker in the games you choose\n"
                       "Exec=\"%1\" --tray\nIcon=flickerless\nX-GNOME-Autostart-enabled=true\n")
                   .arg(exec)
                   .toUtf8());
    Log(L"start at login: on");
}
