// Flickerless for Linux: the log (see log.h).
#include "log.h"

#include <QDateTime>
#include <QFile>
#include <QMutex>
#include <QString>

#include <cwchar>

namespace {
std::string g_path;
QMutex g_lock;
}

void SetLogPath(const std::string& path) { g_path = path; }
std::string LogPath() { return g_path; }

void Log(const wchar_t* format, ...) {
    wchar_t text[2048];
    va_list args;
    va_start(args, format);
    vswprintf(text, 2048, format, args);
    va_end(args);
    QString line = QDateTime::currentDateTime().toString("yyyy-MM-dd hh:mm:ss.zzz") + "  " + QString::fromWCharArray(text) + "\n";
    QMutexLocker lock(&g_lock);
    if (g_path.empty()) return;
    QFile file(QString::fromStdString(g_path));
    if (file.open(QIODevice::Append | QIODevice::Text)) file.write(line.toUtf8());
}
