#include "mainwindow.h"

#include <QAction>
#include <QActionGroup>
#include <QKeySequence>
#include <QMenu>
#include <QMenuBar>
#include <QStatusBar>
#include <QToolBar>
#include <QWidget>

namespace {
// Adds a menu item with an optional shortcut. Shortcuts follow the official
// 7-zip.chm fm/menu.htm (authoritative for 7-Zip 19.00 File Manager).
QAction *addItem(QMenu *menu, const QString &text,
                 const QKeySequence &shortcut = QKeySequence()) {
    QAction *action = menu->addAction(text);
    if (!shortcut.isEmpty())
        action->setShortcut(shortcut);
    return action;
}
} // namespace

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent) {
    setWindowTitle(QStringLiteral("7-Zip File Manager"));
    resize(980, 600);

    // Central widget: placeholder for the two file panels (Phase 3).
    auto *central = new QWidget(this);
    central->setObjectName(QStringLiteral("central"));
    setCentralWidget(central);

    createMenus();
    createToolBar();
    createStatusBar();
}

void MainWindow::createMenus() {
    QMenuBar *mb = menuBar();

    // ---- File ----
    QMenu *file = mb->addMenu(tr("&File"));
    addItem(file, tr("&System"));
    addItem(file, tr("&Open"), QKeySequence(QStringLiteral("Enter")));
    addItem(file, tr("Open &Inside"), QKeySequence(QStringLiteral("Ctrl+PgDn")));
    addItem(file, tr("Open Inside *"));
    addItem(file, tr("Open Inside #"));
    addItem(file, tr("Open O&utside"), QKeySequence(QStringLiteral("Shift+Enter")));
    file->addSeparator();
    addItem(file, tr("&View"), QKeySequence(QStringLiteral("F3")));
    addItem(file, tr("&Edit"), QKeySequence(QStringLiteral("F4")));
    addItem(file, tr("Rena&me"), QKeySequence(QStringLiteral("F2")));
    addItem(file, tr("&Copy To..."), QKeySequence(QStringLiteral("F5")));
    addItem(file, tr("&Move To..."), QKeySequence(QStringLiteral("F6")));
    addItem(file, tr("&Delete"), QKeySequence(QStringLiteral("Del")));
    file->addSeparator();
    addItem(file, tr("&Split file..."));
    addItem(file, tr("Com&bine files..."));
    addItem(file, tr("P&roperties"), QKeySequence(QStringLiteral("Alt+Enter")));
    addItem(file, tr("Comme&nt..."), QKeySequence(QStringLiteral("Ctrl+Z")));
    QMenu *crc = file->addMenu(tr("Calculate checksum"));
    addItem(crc, tr("CRC-32"));
    addItem(crc, tr("CRC-64"));
    addItem(crc, tr("SHA-1"));
    addItem(crc, tr("SHA-256"));
    addItem(file, tr("Di&ff"));
    file->addSeparator();
    addItem(file, tr("Create Folder"), QKeySequence(QStringLiteral("F7")));
    addItem(file, tr("Create File"), QKeySequence(QStringLiteral("Shift+F4")));
    addItem(file, tr("&Link..."));
    addItem(file, tr("&Alternate streams"));
    file->addSeparator();
    addItem(file, tr("E&xit"), QKeySequence(QStringLiteral("Alt+F4")));

    // ---- Edit ----
    QMenu *edit = mb->addMenu(tr("&Edit"));
    addItem(edit, tr("Select &All"));
    addItem(edit, tr("Deselect All"));
    addItem(edit, tr("&Invert Selection"));
    addItem(edit, tr("Select..."));
    addItem(edit, tr("Deselect..."));
    addItem(edit, tr("Select by Type"));
    addItem(edit, tr("Deselect by Type"));

    // ---- View ----
    QMenu *view = mb->addMenu(tr("&View"));
    auto *viewGroup = new QActionGroup(this);
    QAction *largeIcons = addItem(view, tr("Lar&ge Icons"), QKeySequence(QStringLiteral("Ctrl+1")));
    QAction *smallIcons = addItem(view, tr("S&mall Icons"), QKeySequence(QStringLiteral("Ctrl+2")));
    QAction *listView   = addItem(view, tr("&List"),        QKeySequence(QStringLiteral("Ctrl+3")));
    QAction *detailsView = addItem(view, tr("&Details"),    QKeySequence(QStringLiteral("Ctrl+4")));
    for (QAction *a : {largeIcons, smallIcons, listView, detailsView}) {
        a->setCheckable(true);
        viewGroup->addAction(a);
    }
    detailsView->setChecked(true);
    view->addSeparator();
    addItem(view, tr("&Name"), QKeySequence(QStringLiteral("Ctrl+F3")));
    addItem(view, tr("&Type"), QKeySequence(QStringLiteral("Ctrl+F4")));
    addItem(view, tr("&Date"), QKeySequence(QStringLiteral("Ctrl+F5")));
    addItem(view, tr("&Size"), QKeySequence(QStringLiteral("Ctrl+F6")));
    addItem(view, tr("U&nsorted"), QKeySequence(QStringLiteral("Ctrl+F7")));
    view->addSeparator();
    QAction *flatView = addItem(view, tr("Flat View"));
    flatView->setCheckable(true);
    addItem(view, tr("&2 Panels"), QKeySequence(QStringLiteral("F9")));
    QMenu *toolbars = view->addMenu(tr("Toolbars"));
    addItem(toolbars, tr("Archive Toolbar"));
    addItem(toolbars, tr("Standard Toolbar"));
    addItem(toolbars, tr("Large Buttons"));
    addItem(toolbars, tr("Show Buttons Text"));
    view->addSeparator();
    addItem(view, tr("Open Root Folder"), QKeySequence(Qt::Key_Backslash));
    addItem(view, tr("Up One Level"), QKeySequence(QStringLiteral("Backspace")));
    addItem(view, tr("Folders History..."), QKeySequence(QStringLiteral("Alt+F12")));
    addItem(view, tr("&Refresh"), QKeySequence(QStringLiteral("Ctrl+R")));
    QAction *autoRefresh = addItem(view, tr("Auto Refresh"));
    autoRefresh->setCheckable(true);
    autoRefresh->setChecked(true);

    // ---- Favorites ----
    QMenu *favorites = mb->addMenu(tr("&Favorites"));
    addItem(favorites, tr("&Add folder to Favorites as"));

    // ---- Tools ----
    QMenu *tools = mb->addMenu(tr("&Tools"));
    addItem(tools, tr("&Options..."));
    addItem(tools, tr("&Benchmark"));

    // ---- Help ----
    QMenu *help = mb->addMenu(tr("&Help"));
    addItem(help, tr("&Contents..."), QKeySequence(QStringLiteral("F1")));
    addItem(help, tr("&About 7-Zip..."));
}

void MainWindow::createToolBar() {
    auto *tb = addToolBar(tr("Main"));
    tb->setObjectName(QStringLiteral("mainToolBar"));
    tb->setMovable(false);
    // Icons and exact button set arrive in Phase 2 from the extracted
    // RT_BITMAP resources (48x36 / 24x24) via a Qt resource (.qrc).
    tb->addAction(tr("Add"));
    tb->addAction(tr("Extract Here"));
    tb->addAction(tr("Delete"));
    tb->addAction(tr("Test"));
}

void MainWindow::createStatusBar() {
    statusBar()->showMessage(tr("Ready"));
}