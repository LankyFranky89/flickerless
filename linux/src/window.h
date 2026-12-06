// Flickerless for Linux: the main window. The same three pages as on Windows, drawn with
// Qt's own widgets, so it takes on the desktop's theme (KDE's Breeze, light or dark):
//   Games     the games found and added, each with an on/off switch (off until switched on)
//   Programs  everything else on the fix list
//   Settings  the fix itself, notifications, start at login, the log
#pragma once
#include <QWidget>

class App;
class QLabel;
class QLineEdit;
class QListWidget;
class QCheckBox;

class Window : public QWidget {
    Q_OBJECT
public:
    explicit Window(App* app);

private:
    void Rebuild();
    void BuildGames();
    void BuildPrograms();
    void GameMenu(int index, const QPoint& at);
    void Rename(int index);
    void AddGame();
    void AddProgram();
    void RemoveAdded(const std::wstring& path);

    App* app_;
    QLabel* status_;
    QLineEdit* search_;
    QLabel* summary_;
    QListWidget* games_;
    QListWidget* programs_;
    QCheckBox* fixOn_;
    QCheckBox* notify_;
    QCheckBox* autostart_;
    QLabel* kdeNote_;
};
