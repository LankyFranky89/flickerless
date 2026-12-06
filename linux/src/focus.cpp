// Flickerless for Linux: focus on KDE Plasma (see focus.h).
#include "focus.h"
#include "log.h"

#include <QDBusInterface>
#include <QDBusReply>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

namespace focus {
namespace {

const char* kPluginName = "flickerless-focus";

// Runs inside KWin (Plasma 6). Reports the active window: its process and its screen.
const char* kScript = R"JS(
function report(window) {
    var pid = window ? window.pid : 0;
    var screen = window && window.output ? window.output.name : "";
    callDBus("io.github.lankyfranky89.Flickerless", "/Flickerless", "io.github.lankyfranky89.Flickerless", "Focus", pid, screen);
}
workspace.windowActivated.connect(report);
report(workspace.activeWindow);
)JS";

QString ScriptPath() {
    QString folder = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/flickerless";
    QDir().mkpath(folder);
    return folder + "/kwin-focus.js";
}

}  // namespace

bool LoadKWinScript() {
    QFile file(ScriptPath());
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    file.write(kScript);
    file.close();
    QDBusInterface scripting("org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting");
    if (!scripting.isValid()) {
        Log(L"focus: KWin's scripting interface is not there (not KDE Plasma?)");
        return false;
    }
    scripting.call("unloadScript", kPluginName);   // an older copy, from a run that ended badly
    QDBusReply<int> id = scripting.call("loadScript", ScriptPath(), kPluginName);
    if (!id.isValid() || id.value() < 0) {
        Log(L"focus: KWin did not load the script: %ls", id.error().message().toStdWString().c_str());
        return false;
    }
    // Plasma 6 names the script's object /Scripting/Script<id>; Plasma 5 used /<id>
    for (const QString& path : { QString("/Scripting/Script%1").arg(id.value()), QString("/%1").arg(id.value()) }) {
        QDBusInterface script("org.kde.KWin", path, "org.kde.kwin.Script");
        if (script.isValid() && script.call("run").type() != QDBusMessage::ErrorMessage) {
            Log(L"focus: KWin script running (%ls)", path.toStdWString().c_str());
            return true;
        }
    }
    QDBusMessage started = scripting.call("start");   // older KWin: start every loaded script
    bool ok = started.type() != QDBusMessage::ErrorMessage;
    Log(L"focus: KWin script %ls", ok ? L"started" : L"could not be started");
    return ok;
}

void UnloadKWinScript() {
    QDBusInterface scripting("org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting");
    if (scripting.isValid()) scripting.call("unloadScript", kPluginName);
}

QString ProgramFrom(const QString& exe, const QStringList& args) {
    QString name = QFileInfo(exe).fileName().toLower();
    bool wine = name.startsWith("wine") || name.contains("preloader") || name == "proton";
    if (wine) {
        for (const QString& arg : args) {
            if (!arg.endsWith(".exe", Qt::CaseInsensitive)) continue;
            QString windows = arg;
            windows.replace('\\', '/');
            return windows.mid(windows.lastIndexOf('/') + 1).toLower();
        }
    }
    return name;
}

QString ProgramOf(int pid) {
    if (pid <= 0) return "";
    QString exe = QFileInfo(QString("/proc/%1/exe").arg(pid)).symLinkTarget();
    QFile cmdline(QString("/proc/%1/cmdline").arg(pid));
    QStringList args;
    if (cmdline.open(QIODevice::ReadOnly))
        for (const QByteArray& part : cmdline.readAll().split('\0'))
            if (!part.isEmpty()) args << QString::fromUtf8(part);
    if (exe.isEmpty() && !args.isEmpty()) exe = args.first();   // another user's process: no link to read
    return exe.isEmpty() ? "" : ProgramFrom(exe, args);
}

}  // namespace focus
