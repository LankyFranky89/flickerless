// Flickerless for Linux: the app (see app.h).
#include "app.h"
#include "focus.h"
#include "linux_games.h"
#include "log.h"
#include "vrr.h"
#include "window.h"

#include <QApplication>
#include <QDBusConnection>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QIcon>
#include <QMenu>
#include <QSystemTrayIcon>
#include <QThread>

namespace {

QElapsedTimer g_clock;

uint64_t NowMs() { return (uint64_t)g_clock.elapsed(); }
QString Q(const std::wstring& s) { return QString::fromStdWString(s); }

}  // namespace

App::App() {
    g_clock.start();
    tick_.setInterval(250);
    connect(&tick_, &QTimer::timeout, this, &App::Update);
}

App::~App() = default;

bool App::Start(bool showWindow) {
    settings_.Load();
    SetLogPath(settings_.LogPath().toStdString());
    QString desktop = QString::fromLocal8Bit(qgetenv("XDG_CURRENT_DESKTOP")), session = QString::fromLocal8Bit(qgetenv("XDG_SESSION_TYPE"));
    Log(L"started: Flickerless for Linux, desktop %ls, session %ls", (desktop.isEmpty() ? QString("?") : desktop).toStdWString().c_str(),
        (session.isEmpty() ? QString("?") : session).toStdWString().c_str());

    QDBusConnection bus = QDBusConnection::sessionBus();
    bus.registerObject(focus::kPath, this, QDBusConnection::ExportScriptableSlots);

    kscreen_ = vrr::Available();
    if (!kscreen_) Log(L"vrr: kscreen-doctor not found; VRR cannot be switched (KDE Plasma's kscreen package)");
    RestoreOwed("left over from a run that did not end cleanly");
    kwin_ = focus::LoadKWinScript();

    tray_ = new QSystemTrayIcon(QIcon(":/flickerless.png"), this);
    tray_->setToolTip("Flickerless");
    auto* menu = new QMenu();
    menu->addAction("Open Flickerless", this, &App::Show);
    QAction* fix = menu->addAction("Reduce flicker for listed programs");
    fix->setCheckable(true);
    connect(menu, &QMenu::aboutToShow, this, [this, fix] { fix->setChecked(settings_.fixOn); });
    connect(fix, &QAction::triggered, this, [this](bool on) { SetFixOn(on); });
    menu->addSeparator();
    menu->addAction("Quit", this, &App::Quit);
    tray_->setContextMenu(menu);
    connect(tray_, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger) Show();
    });
    tray_->show();

    connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
        tick_.stop();
        if (hold_.Engaged() || !settings_.owedVrr.empty()) Release();
        focus::UnloadKWinScript();
        Log(L"stopped");
    });

    Rescan();
    if (showWindow || !settings_.welcomed) {
        settings_.welcomed = true;
        settings_.Save();
        Show();
    }
    return KdeReady();
}

QString App::Status() const {
    if (!kscreen_) return "kscreen-doctor not found: install KDE Plasma's kscreen package to switch VRR";
    if (!kwin_) return "KWin's scripting is not there, so the focused window cannot be followed (KDE Plasma 6 needed)";
    QStringList parts;
    for (const vrr::Screen& screen : vrr::Screens()) {
        if (!screen.enabled) continue;
        QString text = screen.name + (screen.hz ? QString(" %1 Hz").arg(screen.hz) : QString());
        text += screen.capable ? QString(", VRR %1").arg(vrr::PolicyWord(screen.policy)) : QString(", no VRR");
        parts << text;
    }
    QString status = parts.isEmpty() ? "No screen found" : parts.join("  ·  ");
    if (!settings_.fixOn) status += "  ·  the fix is switched off";
    return status;
}

// ---------------------------------------------------------------- following the focus

void App::Focus(int pid, const QString& screen) {
    focusedPid_ = pid;
    focusedScreen_ = screen;
    focusedProgram_ = focus::ProgramOf(pid);
    Update();
}

void App::Update() {
    if (settings_.AppsChangedOnDisk()) {
        Log(L"app list reloaded, %d programs", (int)settings_.apps.size());
        emit Changed();
    }
    bool listed = settings_.fixOn && kscreen_ && !focusedProgram_.isEmpty() &&
                  core::FindApp(settings_.apps, focusedProgram_.toStdWString()) != nullptr;
    QString status = focusedProgram_.isEmpty() ? QString("nothing") : focusedProgram_;
    static QString lastLogged;
    QString line = QString("focus: %1%2").arg(status, listed ? ": VRR off while it has focus" : "");
    if (line != lastLogged) {
        lastLogged = line;
        Log(L"%ls", line.toStdWString().c_str());
    }
    switch (hold_.Update(listed, NowMs())) {
    case core::FocusHold::Engage: Engage(); break;
    case core::FocusHold::Release: Release(); break;
    default: break;
    }
    if (hold_.Pending()) tick_.start();
    else tick_.stop();
}

void App::Engage() {
    // the game's screen; if KWin did not say, every screen that can do VRR
    std::vector<vrr::Screen> screens = vrr::Screens();
    bool any = false;
    for (const vrr::Screen& screen : screens) {
        if (!screen.enabled || !screen.capable) continue;
        if (!focusedScreen_.isEmpty() && screen.name != focusedScreen_) continue;
        if (screen.policy == vrr::Never) continue;   // already off: nothing to do, nothing to put back
        if (!settings_.owedVrr.count(screen.name)) settings_.owedVrr[screen.name] = screen.policy;
        settings_.Save();   // before the change: a crash right after it is undone at the next start
        if (vrr::SetPolicy(screen.name, vrr::Never)) any = true;
    }
    if (any && settings_.notifyFix) Notify(QString("VRR off for %1 while it has focus.").arg(NameForExe(focusedProgram_)));
    fixFor_ = focusedProgram_;
}

void App::Release() {
    bool any = !settings_.owedVrr.empty();
    RestoreOwed("the program lost focus");
    if (any && settings_.notifyFix && !fixFor_.isEmpty()) Notify(QString("VRR back on: %1 no longer has focus.").arg(NameForExe(fixFor_)));
    fixFor_.clear();
}

void App::RestoreOwed(const char* why) {
    if (settings_.owedVrr.empty()) return;
    Log(L"vrr: putting each screen's own VRR back (%ls)", QString::fromUtf8(why).toStdWString().c_str());
    std::map<QString, int> owed = settings_.owedVrr;
    for (const auto& entry : owed)
        if (vrr::SetPolicy(entry.first, entry.second)) settings_.owedVrr.erase(entry.first);
    settings_.Save();
}

// ---------------------------------------------------------------- the list and settings

void App::Enable(const std::wstring& exe) {
    if (exe.empty() || core::FindApp(settings_.apps, exe)) return;
    settings_.apps.push_back({ exe, core::Floor() });
    settings_.SaveApps();
    Log(L"added %ls (in the window)", exe.c_str());
    emit Changed();
    Update();
}

void App::Disable(const std::wstring& exe) {
    auto& apps = settings_.apps;
    size_t before = apps.size();
    apps.erase(std::remove_if(apps.begin(), apps.end(), [&](const core::App& a) { return a.exe == exe; }), apps.end());
    if (apps.size() == before) return;
    settings_.SaveApps();
    Log(L"removed %ls (in the window)", exe.c_str());
    emit Changed();
    Update();
}

void App::SetFixOn(bool on) {
    settings_.fixOn = on;
    settings_.Save();
    Log(L"fix %ls", on ? L"on" : L"off");
    emit Changed();
    Update();
}

void App::SetGameName(const std::wstring& folder, const std::wstring& name) {
    std::wstring key = QString::fromStdWString(folder).toLower().toStdWString();
    if (name.empty()) settings_.gameNames.erase(key);
    else settings_.gameNames[key] = name;
    settings_.Save();
    Log(L"game %ls named %ls", folder.c_str(), name.empty() ? L"(as found)" : name.c_str());
    emit Changed();
}

std::wstring App::NameOf(const games::Game& game) const {
    auto it = settings_.gameNames.find(QString::fromStdWString(game.folder).toLower().toStdWString());
    return it == settings_.gameNames.end() ? game.name : it->second;
}

QString App::NameForExe(const QString& exe) const {
    for (const games::Game& game : games_)
        for (const std::wstring& e : game.exes)
            if (Q(e) == exe) return Q(NameOf(game));
    return exe;
}

void App::Rescan() {
    if (scanning_) return;
    scanning_ = true;
    unsigned number = ++scanNumber_;
    std::vector<std::wstring> added = settings_.gameExes;
    QThread* thread = QThread::create([this, added, number] {
        std::vector<games::Game> found = linux_games::Scan(added);
        QMetaObject::invokeMethod(this, [this, found, number] { ScanDone(found, number); }, Qt::QueuedConnection);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
    emit Changed();
}

void App::ScanDone(std::vector<games::Game> found, unsigned number) {
    if (number != scanNumber_) return;
    games_ = std::move(found);
    scanning_ = false;
    emit Changed();
}

void App::Notify(const QString& text) {
    Log(L"notify: %ls", text.toStdWString().c_str());
    if (tray_ && QSystemTrayIcon::supportsMessages()) tray_->showMessage("Flickerless", text, QIcon(":/flickerless.png"), 4000);
}

void App::Show() {
    if (!window_) window_ = new Window(this);
    window_->show();
    window_->raise();
    window_->activateWindow();
    Log(L"window opened");
}

void App::Quit() { qApp->quit(); }
