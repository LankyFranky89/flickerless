// Flickerless for Linux: the main window (see window.h).
#include "window.h"
#include "app.h"
#include "linux_games.h"
#include "log.h"

#include <QCheckBox>
#include <QDesktopServices>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QScrollBar>
#include <QTabWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

namespace {

QString Q(const std::wstring& s) { return QString::fromStdWString(s); }

// The exe of this game that is on the fix list, "" if none is.
std::wstring ListedExe(const games::Game& game, const std::vector<core::App>& apps) {
    for (const std::wstring& exe : game.exes)
        if (core::FindApp(apps, exe)) return exe;
    return L"";
}

const char* kSourceNames[] = { "Steam", "Epic Games (Heroic)", "GOG (Heroic)", "EA app", "Ubisoft Connect", "Xbox", "Added by you" };

QLabel* Wrapped(const QString& text) {
    auto* label = new QLabel(text);
    label->setWordWrap(true);
    return label;
}

QLabel* Dim(const QString& text) {
    QLabel* label = Wrapped(text);
    label->setForegroundRole(QPalette::PlaceholderText);
    return label;
}

}  // namespace

Window::Window(App* app) : app_(app) {
    setWindowTitle("Flickerless");
    setWindowIcon(QIcon(":/flickerless.png"));
    resize(820, 680);
    setAttribute(Qt::WA_QuitOnClose, false);   // closing the window leaves Flickerless running in the tray

    auto* layout = new QVBoxLayout(this);
    auto* title = new QLabel("Flickerless");
    QFont big = title->font();
    big.setPointSizeF(big.pointSizeF() * 1.9);
    big.setWeight(QFont::DemiBold);
    title->setFont(big);
    layout->addWidget(title);
    status_ = Dim("");
    layout->addWidget(status_);

    auto* tabs = new QTabWidget();
    layout->addWidget(tabs, 1);

    // ---- Games
    auto* gamesPage = new QWidget();
    auto* g = new QVBoxLayout(gamesPage);
    auto* bar = new QHBoxLayout();
    search_ = new QLineEdit();
    search_->setPlaceholderText("Search games");
    search_->setClearButtonEnabled(true);
    bar->addWidget(search_, 1);
    auto* rescan = new QPushButton(QIcon::fromTheme("view-refresh"), "Look again");
    auto* addGame = new QPushButton(QIcon::fromTheme("list-add"), "Add game");
    bar->addWidget(rescan);
    bar->addWidget(addGame);
    g->addLayout(bar);
    summary_ = Dim("");
    g->addWidget(summary_);
    games_ = new QListWidget();
    games_->setContextMenuPolicy(Qt::CustomContextMenu);
    games_->setSelectionMode(QAbstractItemView::NoSelection);
    games_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    g->addWidget(games_, 1);
    tabs->addTab(gamesPage, "Games");

    // ---- Programs
    auto* programsPage = new QWidget();
    auto* p = new QVBoxLayout(programsPage);
    auto* pbar = new QHBoxLayout();
    pbar->addWidget(Dim("Programs on the fix list that are not among your games. VRR is switched off on their screen "
                        "while they have focus."), 1);
    auto* addProgram = new QPushButton(QIcon::fromTheme("list-add"), "Add program");
    auto* editList = new QPushButton("Edit the list as text");
    pbar->addWidget(addProgram);
    pbar->addWidget(editList);
    p->addLayout(pbar);
    programs_ = new QListWidget();
    programs_->setSelectionMode(QAbstractItemView::NoSelection);
    p->addWidget(programs_, 1);
    tabs->addTab(programsPage, "Programs");

    // ---- Settings
    auto* settingsPage = new QWidget();
    auto* s = new QVBoxLayout(settingsPage);
    fixOn_ = new QCheckBox("Reduce flicker");
    s->addWidget(fixOn_);
    s->addWidget(Dim("While a game or program that is switched on has focus, VRR is switched off on its screen, so its "
                     "brightness cannot flicker. When it loses focus, the screen's own VRR setting comes back.\n"
                     "On Linux there is no refresh floor (\"never below half\" and the like): no Linux driver offers one "
                     "yet, so it is VRR off or on."));
    s->addSpacing(12);
    notify_ = new QCheckBox("Notifications when the fix starts or stops");
    s->addWidget(notify_);
    autostart_ = new QCheckBox("Start Flickerless when you log in");
    s->addWidget(autostart_);
    s->addSpacing(12);
    kdeNote_ = Dim("");
    s->addWidget(kdeNote_);
    auto* sbar = new QHBoxLayout();
    auto* openLog = new QPushButton("Open log");
    auto* openFolder = new QPushButton("Open settings folder");
    sbar->addWidget(openLog);
    sbar->addWidget(openFolder);
    sbar->addStretch(1);
    s->addLayout(sbar);
    s->addStretch(1);
    s->addWidget(Dim("Flickerless for Linux (KDE Plasma). Based on VRR De-Flickerer by SnakeTech, used under the Apache License 2.0."));
    tabs->addTab(settingsPage, "Settings");

    connect(search_, &QLineEdit::textChanged, this, [this] { BuildGames(); });
    connect(rescan, &QPushButton::clicked, this, [this] { app_->Rescan(); });
    connect(addGame, &QPushButton::clicked, this, [this] { AddGame(); });
    connect(addProgram, &QPushButton::clicked, this, [this] { AddProgram(); });
    connect(editList, &QPushButton::clicked, this, [this] { QDesktopServices::openUrl(QUrl::fromLocalFile(app_->Config().AppsPath())); });
    connect(openLog, &QPushButton::clicked, this, [this] { QDesktopServices::openUrl(QUrl::fromLocalFile(app_->Config().LogPath())); });
    connect(openFolder, &QPushButton::clicked, this, [this] { QDesktopServices::openUrl(QUrl::fromLocalFile(app_->Config().folder)); });
    connect(fixOn_, &QCheckBox::toggled, this, [this](bool on) { if (on != app_->Config().fixOn) app_->SetFixOn(on); });
    connect(notify_, &QCheckBox::toggled, this, [this](bool on) {
        app_->Config().notifyFix = on;
        app_->Config().Save();
    });
    connect(autostart_, &QCheckBox::toggled, this, [](bool on) { if (on != AutostartEnabled()) SetAutostart(on); });
    connect(games_, &QListWidget::customContextMenuRequested, this, [this](const QPoint& at) {
        QListWidgetItem* item = games_->itemAt(at);
        if (item) GameMenu(item->data(Qt::UserRole).toInt(), games_->viewport()->mapToGlobal(at));
    });
    connect(games_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) { Rename(item->data(Qt::UserRole).toInt()); });
    connect(app_, &App::Changed, this, &Window::Rebuild);
    Rebuild();
}

void Window::Rebuild() {
    status_->setText(app_->Status());
    fixOn_->setChecked(app_->Config().fixOn);
    notify_->setChecked(app_->Config().notifyFix);
    autostart_->setChecked(AutostartEnabled());
    kdeNote_->setText(app_->KdeReady() ? "Follows the focused window through a small KWin script, and switches VRR with kscreen-doctor."
                                       : "Needs KDE Plasma 6: " + app_->Status());
    BuildGames();
    BuildPrograms();
}

void Window::BuildGames() {
    int scroll = games_->verticalScrollBar()->value();
    games_->clear();
    const auto& found = app_->Games();
    const auto& apps = app_->Config().apps;
    QString filter = search_->text().trimmed();
    std::vector<int> order;
    for (int i = 0; i < (int)found.size(); i++) order.push_back(i);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        return Q(app_->NameOf(found[a])).compare(Q(app_->NameOf(found[b])), Qt::CaseInsensitive) < 0;
    });
    int on = 0;
    for (const auto& game : found)
        if (!ListedExe(game, apps).empty()) on++;
    for (int i : order) {
        const games::Game& game = found[i];
        QString name = Q(app_->NameOf(game));
        QString source = kSourceNames[(int)game.source];
        if (!filter.isEmpty() && !name.contains(filter, Qt::CaseInsensitive) && !Q(game.exes[0]).contains(filter, Qt::CaseInsensitive) &&
            !source.contains(filter, Qt::CaseInsensitive))
            continue;
        std::wstring listed = ListedExe(game, apps);
        auto* row = new QWidget();
        auto* h = new QHBoxLayout(row);
        h->setContentsMargins(10, 8, 10, 8);
        auto* icon = new QLabel();
        QString iconPath = game.source == games::Source::Steam ? Q(linux_games::SteamIcon(game.folder)) : QString();
        QPixmap pixmap = iconPath.isEmpty() ? QIcon::fromTheme("applications-games").pixmap(32, 32) : QPixmap(iconPath).scaled(32, 32, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        icon->setPixmap(pixmap);
        icon->setFixedSize(36, 36);
        h->addWidget(icon);
        auto* text = new QVBoxLayout();
        auto* title = new QLabel(name);
        QFont bold = title->font();
        bold.setWeight(QFont::DemiBold);
        title->setFont(bold);
        text->addWidget(title);
        QString exe = Q(listed.empty() ? game.exes[0] : listed);
        auto* detail = new QLabel(source + "  ·  " + exe + (game.exes.size() > 1 ? "  (right-click to pick another)" : ""));
        detail->setForegroundRole(QPalette::PlaceholderText);
        text->addWidget(detail);
        h->addLayout(text, 1);
        auto* toggle = new QCheckBox(listed.empty() ? "Off" : "VRR off while playing");
        toggle->setChecked(!listed.empty());
        h->addWidget(toggle);
        connect(toggle, &QCheckBox::toggled, this, [this, i](bool checked) {
            const games::Game& g = app_->Games()[i];
            if (checked) app_->Enable(g.exes[0]);
            else
                for (const std::wstring& e : g.exes) app_->Disable(e);
        });
        auto* item = new QListWidgetItem();
        item->setData(Qt::UserRole, i);
        item->setSizeHint(row->sizeHint());
        games_->addItem(item);
        games_->setItemWidget(item, row);
    }
    if (found.empty())
        summary_->setText(app_->Scanning() ? "Looking for your games..."
                                           : "No games found in Steam or Heroic. Use \"Add game\" to pick a game's program.");
    else
        summary_->setText(QString("%1 games found, %2 with the fix on. Switch on the ones that flicker; right-click a game for more, "
                                  "double-click to rename it.").arg(found.size()).arg(on));
    games_->verticalScrollBar()->setValue(scroll);
}

void Window::BuildPrograms() {
    programs_->clear();
    std::vector<std::wstring> gameExes;
    for (const auto& game : app_->Games()) gameExes.insert(gameExes.end(), game.exes.begin(), game.exes.end());
    for (const core::App& a : app_->Config().apps) {
        if (std::find(gameExes.begin(), gameExes.end(), a.exe) != gameExes.end()) continue;
        auto* row = new QWidget();
        auto* h = new QHBoxLayout(row);
        h->setContentsMargins(10, 6, 10, 6);
        h->addWidget(new QLabel(Q(a.exe)), 1);
        auto* remove = new QPushButton(QIcon::fromTheme("list-remove"), "Remove");
        h->addWidget(remove);
        std::wstring exe = a.exe;
        connect(remove, &QPushButton::clicked, this, [this, exe] { app_->Disable(exe); });
        auto* item = new QListWidgetItem();
        item->setSizeHint(row->sizeHint());
        programs_->addItem(item);
        programs_->setItemWidget(item, row);
    }
    if (!programs_->count()) programs_->addItem("No other programs are on the list.");
}

void Window::GameMenu(int index, const QPoint& at) {
    if (index < 0 || index >= (int)app_->Games().size()) return;
    games::Game game = app_->Games()[index];
    std::wstring listed = ListedExe(game, app_->Config().apps);
    QMenu menu;
    menu.addAction("Rename...", this, [this, index] { Rename(index); });
    QAction* found = menu.addAction(QString("Use the found name (%1)").arg(Q(game.name)), this,
                                    [this, game] { app_->SetGameName(game.folder, L""); });
    found->setEnabled(Q(app_->NameOf(game)) != Q(game.name));
    if (game.exes.size() > 1) {
        QMenu* pick = menu.addMenu("Program to follow");
        for (const std::wstring& exe : game.exes) {
            QAction* action = pick->addAction(Q(exe), this, [this, listed, exe] {
                if (!listed.empty()) {
                    app_->Disable(listed);
                    app_->Enable(exe);
                }
            });
            action->setCheckable(true);
            action->setChecked(exe == (listed.empty() ? game.exes[0] : listed));
            action->setEnabled(!listed.empty());   // picked while it is switched on
        }
    }
    menu.addAction("Open its folder", this, [game] { QDesktopServices::openUrl(QUrl::fromLocalFile(Q(game.folder))); });
    if (game.source == games::Source::Added)
        menu.addAction("Remove from the list", this, [this, game] { RemoveAdded(game.paths[0]); });
    menu.exec(at);
}

void Window::Rename(int index) {
    if (index < 0 || index >= (int)app_->Games().size()) return;
    games::Game game = app_->Games()[index];
    bool ok = false;
    QString name = QInputDialog::getText(this, "Rename game", "Name:", QLineEdit::Normal, Q(app_->NameOf(game)), &ok).trimmed();
    if (!ok) return;
    app_->SetGameName(game.folder, name == Q(game.name) ? L"" : name.toStdWString());
}

void Window::AddGame() {
    QString path = QFileDialog::getOpenFileName(this, "Choose the game's program", QDir::homePath(),
                                                "Programs (*);;Windows programs (*.exe)");
    if (path.isEmpty()) return;
    auto& exes = app_->Config().gameExes;
    for (const std::wstring& known : exes)
        if (Q(known) == path) return;
    exes.push_back(path.toStdWString());
    app_->Config().Save();
    Log(L"game added: %ls", path.toStdWString().c_str());
    app_->Rescan();
}

void Window::RemoveAdded(const std::wstring& path) {
    auto& exes = app_->Config().gameExes;
    exes.erase(std::remove(exes.begin(), exes.end(), path), exes.end());
    app_->Config().Save();
    app_->Disable(QFileInfo(Q(path)).fileName().toLower().toStdWString());
    Log(L"game removed: %ls", path.c_str());
    app_->Rescan();
}

void Window::AddProgram() {
    QString path = QFileDialog::getOpenFileName(this, "Choose the program", QDir::homePath(), "Programs (*)");
    if (!path.isEmpty()) app_->Enable(QFileInfo(path).fileName().toLower().toStdWString());
}
