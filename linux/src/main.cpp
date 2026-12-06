// Flickerless for Linux: start-up. One copy runs at a time: a second start asks the running
// one (over D-Bus) to show its window, and exits.
//
//   flickerless          opens the window (and stays in the tray)
//   flickerless --tray   starts in the tray only (used for start at login)
//   flickerless --quit   asks a running copy to quit
#include "app.h"
#include "focus.h"

#include <QApplication>
#include <QDBusConnection>
#include <QDBusInterface>

#include <csignal>

namespace {
volatile std::sig_atomic_t g_stop = 0;
void OnSignal(int) { g_stop = 1; }
}

int main(int argc, char** argv) {
    QApplication application(argc, argv);
    application.setApplicationName("Flickerless");
    application.setDesktopFileName("flickerless");
    application.setQuitOnLastWindowClosed(false);
    QStringList args = application.arguments();

    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        fprintf(stderr, "Flickerless: no D-Bus session; it needs a desktop session (KDE Plasma).\n");
        return 1;
    }
    if (!bus.registerService(focus::kService)) {   // already running
        QDBusInterface running(focus::kService, focus::kPath, focus::kInterface);
        running.call(args.contains("--quit") ? "Quit" : "Show");
        return 0;
    }
    if (args.contains("--quit")) return 0;

    // Ctrl+C, kill, logout: quit cleanly, so each screen's VRR is put back
    std::signal(SIGINT, OnSignal);
    std::signal(SIGTERM, OnSignal);
    std::signal(SIGHUP, OnSignal);
    QTimer watch;
    QObject::connect(&watch, &QTimer::timeout, [] { if (g_stop) qApp->quit(); });
    watch.start(200);

    App app;
    app.Start(!args.contains("--tray"));
    return application.exec();
}
