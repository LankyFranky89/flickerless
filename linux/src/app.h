// Flickerless for Linux: the app itself. Follows the focus (focus.h), and while a program
// on the fix list has it, switches VRR off on that program's screen (vrr.h); puts each
// screen's own VRR policy back when the program loses focus, when the app quits, and, after
// a crash, at the next start. Its D-Bus object receives the KWin script's reports.
#pragma once
#include <QObject>
#include <QString>
#include <QTimer>

#include <map>
#include <vector>

#include "../../src/core.h"
#include "../../src/games_core.h"
#include "settings.h"

class QSystemTrayIcon;
class Window;

class App : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "io.github.lankyfranky89.Flickerless")

public:
    App();
    ~App() override;
    bool Start(bool showWindow);   // false if KDE's pieces are missing and nothing can be done

    Settings& Config() { return settings_; }
    const std::vector<games::Game>& Games() const { return games_; }
    bool Scanning() const { return scanning_; }
    QString Status() const;          // one line: desktop, screens, what is going on
    bool KdeReady() const { return kwin_ && kscreen_; }

    // the fix list and settings, for the window
    void Enable(const std::wstring& exe);
    void Disable(const std::wstring& exe);
    void SetFixOn(bool on);
    void SetGameName(const std::wstring& folder, const std::wstring& name);
    std::wstring NameOf(const games::Game& game) const;   // the user's name, or the one found
    void Rescan();
    void Notify(const QString& text);

public slots:
    // Called by the KWin script on every focus change (and by the tests).
    Q_SCRIPTABLE void Focus(int pid, const QString& screen);
    // A second start of Flickerless asks the running one to show its window.
    Q_SCRIPTABLE void Show();
    Q_SCRIPTABLE void Quit();

signals:
    void Changed();   // the list, settings or game scan changed: the window redraws

private:
    void Update();
    void Engage();
    void Release();
    void RestoreOwed(const char* why);
    QString NameForExe(const QString& exe) const;
    void ScanDone(std::vector<games::Game> found, unsigned number);

    Settings settings_;
    std::vector<games::Game> games_;
    bool scanning_ = false;
    unsigned scanNumber_ = 0;
    bool kwin_ = false, kscreen_ = false;

    int focusedPid_ = 0;
    QString focusedProgram_, focusedScreen_;
    QString fixFor_;                 // the program the fix is held for, for the notification
    core::FocusHold hold_{ 0, 1500 };
    QTimer tick_;                    // runs while the hold waits out its delay

    QSystemTrayIcon* tray_ = nullptr;
    Window* window_ = nullptr;
};
