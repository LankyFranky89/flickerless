// Flickerless for Linux: VRR through kscreen-doctor (see vrr.h).
#include "vrr.h"
#include "log.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>

namespace vrr {

bool Available() { return !QStandardPaths::findExecutable("kscreen-doctor").isEmpty(); }

const char* PolicyWord(int policy) {
    switch (policy) {
    case Never: return "never";
    case Always: return "always";
    default: return "automatic";
    }
}

std::vector<Screen> Screens() {
    std::vector<Screen> screens;
    QProcess process;
    process.start("kscreen-doctor", { "-j" });
    if (!process.waitForFinished(5000) || process.exitCode() != 0) {
        Log(L"vrr: kscreen-doctor -j failed: %ls", QString::fromUtf8(process.readAllStandardError()).trimmed().toStdWString().c_str());
        return screens;
    }
    const QJsonArray outputs = QJsonDocument::fromJson(process.readAllStandardOutput()).object().value("outputs").toArray();
    for (const QJsonValue& value : outputs) {
        QJsonObject o = value.toObject();
        Screen screen;
        screen.name = o.value("name").toString();
        screen.enabled = o.value("enabled").toBool();
        // newer KScreen: "capabilities" has a VRR flag; older: "vrrPolicy" is there only when it can
        int capabilities = o.value("capabilities").toInt(-1);
        screen.capable = capabilities >= 0 ? (capabilities & 2) != 0 : o.contains("vrrPolicy");
        screen.policy = o.value("vrrPolicy").toInt(Automatic);
        QString current = o.value("currentModeId").toString();
        for (const QJsonValue& mode : o.value("modes").toArray())
            if (mode.toObject().value("id").toString() == current) screen.hz = (int)(mode.toObject().value("refreshRate").toDouble() + 0.5);
        if (!screen.name.isEmpty()) screens.push_back(screen);
    }
    return screens;
}

bool SetPolicy(const QString& screen, int policy) {
    QString setting = QString("output.%1.vrrpolicy.%2").arg(screen, PolicyWord(policy));
    QProcess process;
    process.start("kscreen-doctor", { setting });
    bool ok = process.waitForFinished(5000) && process.exitCode() == 0;
    Log(L"vrr: %ls: %ls", setting.toStdWString().c_str(), ok ? L"done" : L"failed");
    return ok;
}

}  // namespace vrr
