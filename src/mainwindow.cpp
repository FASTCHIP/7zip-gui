#include <QLocale>
#include "fileops.h"
#include "mainwindow.h"

#include "backend.h"
#include "filemodel.h"
#include "panel.h"
#include "progressdlg.h"
#include "settings.h"
#include "theme.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFont>
#include <QGroupBox>
#include <QIcon>
#include <QInputDialog>
#include <QKeySequence>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyle>
#include <QToolBar>
#include <QVBoxLayout>

#include <functional>

using Sez7::Settings;
using Sez7::SevenZZ;
using Sez7::Theme;
using Sez7::ThemeMode;

namespace {
QIcon themedIcon(const QString &name, QStyle::StandardPixmap fallback) {
    QIcon icon = QIcon::fromTheme(name);
    if (icon.isNull())
        icon = qApp->style()->standardIcon(fallback);
    return icon;
}
} // namespace

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent) {
    setWindowTitle(QStringLiteral("7-Zip File Manager"));
    resize(1024, 640);

    buildCentral();
    createMenus();
    createToolBar();
    createStatusBar();

    QString startPath = qEnvironmentVariable("SEZ7_PATH");
    if (startPath.isEmpty() || !QDir(startPath).exists())
        startPath = QDir::homePath();
    m_left->navigateTo(startPath);
    m_right->navigateTo(startPath);
    m_active = m_left;
    m_left->focusView();
}

Panel *MainWindow::activePanel() const {
    return m_active ? m_active : m_left;
}

QString MainWindow::debugState() const {
    QString s;
    for (Panel *p : {m_left, m_right}) {
        s += QStringLiteral("panel path=%1 entries=%2 viewMode=%3\n")
                 .arg(p->currentPath())
                 .arg(p->model()->entryCount())
                 .arg(static_cast<int>(p->viewMode()));
        const int n = qMin(6, p->model()->entryCount());
        for (int r = 0; r < n; ++r) {
            const QFileInfo fi = p->model()->infoAt(r);
            s += QStringLiteral("  %1%2\n").arg(fi.isDir() ? QLatin1String("[D] ")
                                                            : QLatin1String("[F] "),
                                                 fi.fileName());
        }
    }
    return s;
}

void MainWindow::buildCentral() {
    m_splitter = new QSplitter(Qt::Horizontal, this);
    m_splitter->setChildrenCollapsible(false);
    m_left = new Panel(m_splitter);
    m_right = new Panel(m_splitter);
    m_splitter->addWidget(m_left);
    m_splitter->addWidget(m_right);
    m_splitter->setSizes(QList<int>() << 512 << 512);
    setCentralWidget(m_splitter);

    connect(qApp, &QApplication::focusChanged, this, [this](QWidget *, QWidget *now) {
        if (!now) return;
        for (Panel *p : {m_left, m_right})
            if (p->isVisible() && (p == now || p->isAncestorOf(now))) m_active = p;
    });
    for (Panel *panel : {m_left, m_right}) {
        connect(panel, &Panel::activeChanged, this, [this](Panel *p) { m_active = p; });
        connect(panel, &Panel::openRequested, this, &MainWindow::onOpenRequested);
        connect(panel, &Panel::statusMessage, this, &MainWindow::onStatusMessage);
        connect(panel, &Panel::selectionChanged, this, &MainWindow::onSelectionSummary);
    }
}

void MainWindow::createStatusBar() {
    statusBar()->showMessage(tr("Ready"));
}

void MainWindow::onOpenRequested(const QString &path) {
    openWithSystem(path);
}

void MainWindow::onStatusMessage(const QString &text) {
    statusBar()->showMessage(text);
}

void MainWindow::onSelectionSummary(const QString &text) {
    if (!text.isEmpty())
        statusBar()->showMessage(text);
}

void MainWindow::openWithSystem(const QString &path) {
    const QString opener = QStandardPaths::findExecutable("xdg-open", {"/usr/bin"});
    if (opener.isEmpty()) {
        statusBar()->showMessage(tr("No xdg-open available"));
        return;
    }
    QProcess::startDetached(opener, QStringList() << path);
    statusBar()->showMessage(tr("Opening %1").arg(QFileInfo(path).fileName()));
}

void MainWindow::openSelectedWithSystem() {
    Panel *p = activePanel();
    if (!p->model()->archivePath().isEmpty()) {
        statusBar()->showMessage(tr("Use Extract to get items out of the archive"));
        return;
    }
    const QModelIndexList rows = p->selectedRows();
    if (rows.isEmpty())
        return;
    const QFileInfo fi = p->model()->infoAt(rows.first().row());
    if (fi.isDir()) {
        p->navigateTo(fi.absoluteFilePath());
        return;
    }
    openWithSystem(fi.absoluteFilePath());
}

// ---------------------------------------------------------------------------
// Menus
// ---------------------------------------------------------------------------

void MainWindow::createMenus() {
    QMenuBar *mb = menuBar();

    auto addAction = [](QMenu *menu, const QString &text, const QKeySequence &shortcut,
                        const std::function<void()> &slot) -> QAction * {
        QAction *a = menu->addAction(text);
        if (!shortcut.isEmpty())
            a->setShortcut(shortcut);
        QObject::connect(a, &QAction::triggered, slot);
        return a;
    };

    // --- File ---
    QMenu *file = mb->addMenu(tr("&File"));
    file->addAction(tr("&System"))->setEnabled(false);
    addAction(file, tr("&Open"), QKeySequence(Qt::Key_Return), [this] { activePanel()->openSelected(); });
    addAction(file, tr("Open &Inside"), QKeySequence(Qt::CTRL + Qt::Key_PageDown),
              [this] { fileOpenInside(); });
    file->addAction(tr("Open Inside *"))->setEnabled(false);
    file->addAction(tr("Open Inside #"))->setEnabled(false);
    addAction(file, tr("Open O&utside"), QKeySequence(Qt::SHIFT + Qt::Key_Return),
              [this] { fileOpenOutside(); });
    file->addSeparator();
    // Disambiguated tr() sources: the File-menu items translate differently
    // from the menu-bar titles (ru: «Просмотр»/«Редактировать» vs «Вид»/«Правка»).
    addAction(file, tr("&View", "viewer"), QKeySequence(Qt::Key_F3),
              [this] { openSelectedWithSystem(); });
    addAction(file, tr("&Edit", "editor"), QKeySequence(Qt::Key_F4),
              [this] { openSelectedWithSystem(); });
    addAction(file, tr("Rena&me"), QKeySequence(Qt::Key_F2), [this] { fileRename(); });
    file->addAction(tr("&Copy To..."))->setEnabled(false);
    file->addAction(tr("&Move To..."))->setEnabled(false);
    addAction(file, tr("&Delete"), QKeySequence(Qt::Key_Delete), [this] { fileDelete(); });
    file->addSeparator();
    file->addAction(tr("&Split file..."))->setEnabled(false);
    file->addAction(tr("Com&bine files..."))->setEnabled(false);
    addAction(file, tr("P&roperties"), QKeySequence(Qt::ALT + Qt::Key_Return),
              [this] { fileProperties(); });
    file->addAction(tr("Comme&nt..."))->setEnabled(false);
    QMenu *checksum = file->addMenu(tr("Calculate checksum"));
    for (const QString &name : {QStringLiteral("CRC-32"), QStringLiteral("MD5"),
                                QStringLiteral("SHA-1"), QStringLiteral("SHA-256")}) {
        addAction(checksum, name, QKeySequence(), [this, name] { fileChecksum(name); });
    }
    file->addAction(tr("Di&ff"))->setEnabled(false);
    file->addSeparator();
    addAction(file, tr("Create Folder"), QKeySequence(Qt::Key_F7), [this] { fileCreateFolder(); });
    addAction(file, tr("Create File"), QKeySequence(Qt::SHIFT + Qt::Key_F4),
              [this] { fileCreateFile(); });
    file->addAction(tr("&Link..."))->setEnabled(false);
    file->addAction(tr("&Alternate Streams"))->setEnabled(false);
    file->addSeparator();
    addAction(file, tr("E&xit"), QKeySequence(Qt::ALT + Qt::Key_F4), [this] { close(); });

    // --- Edit ---
    QMenu *edit = mb->addMenu(tr("&Edit"));
    addAction(edit, tr("Select &All"), QKeySequence(), [this] { editSelectAll(); });
    addAction(edit, tr("Deselect All"), QKeySequence(), [this] { editDeselectAll(); });
    addAction(edit, tr("&Invert Selection"), QKeySequence(), [this] { editInvert(); });
    edit->addAction(tr("Select..."))->setEnabled(false);
    edit->addAction(tr("Deselect..."))->setEnabled(false);
    edit->addAction(tr("Select by Type"))->setEnabled(false);
    edit->addAction(tr("Deselect by Type"))->setEnabled(false);

    // --- View ---
    QMenu *view = mb->addMenu(tr("&View"));
    m_viewModeGroup = new QActionGroup(this);
    auto addViewMode = [&](const QString &text, const QKeySequence &shortcut, int mode) {
        QAction *a = view->addAction(text);
        a->setCheckable(true);
        if (!shortcut.isEmpty())
            a->setShortcut(shortcut);
        m_viewModeGroup->addAction(a);
        connect(a, &QAction::triggered, this, [this, mode] { viewSetMode(mode); });
        return a;
    };
    addViewMode(tr("Lar&ge Icons"), QKeySequence(Qt::CTRL + Qt::Key_1), Panel::LargeIcons);
    addViewMode(tr("S&mall Icons"), QKeySequence(Qt::CTRL + Qt::Key_2), Panel::SmallIcons);
    addViewMode(tr("&List"), QKeySequence(Qt::CTRL + Qt::Key_3), Panel::List);
    addViewMode(tr("&Details"), QKeySequence(Qt::CTRL + Qt::Key_4), Panel::Details)
        ->setChecked(true);
    view->addSeparator();

    auto addSort = [&](const QString &text, const QKeySequence &shortcut, int column,
                       bool unsorted) {
        QAction *a = view->addAction(text);
        if (!shortcut.isEmpty())
            a->setShortcut(shortcut);
        connect(a, &QAction::triggered, this, [this, column, unsorted] {
            if (unsorted)
                activePanel()->setUnsorted();
            else
                activePanel()->setSort(column, Qt::AscendingOrder);
        });
        return a;
    };
    addSort(tr("&Name"), QKeySequence(Qt::CTRL + Qt::Key_F3), DirModel::ColName, false);
    addSort(tr("&Type"), QKeySequence(Qt::CTRL + Qt::Key_F4), DirModel::ColExt, false);
    addSort(tr("&Date"), QKeySequence(Qt::CTRL + Qt::Key_F5), DirModel::ColModified, false);
    addSort(tr("&Size"), QKeySequence(Qt::CTRL + Qt::Key_F6), DirModel::ColSize, false);
    addSort(tr("U&nsorted"), QKeySequence(Qt::CTRL + Qt::Key_F7), -1, true);
    view->addSeparator();

    QAction *flatView = view->addAction(tr("Flat View"));
    flatView->setCheckable(true);
    connect(flatView, &QAction::toggled, this, [this](bool on) {
        for (Panel *p : {m_left, m_right})
            p->model()->setRecursive(on);
    });

    QAction *twoPanels = view->addAction(tr("&2 Panels"));
    twoPanels->setCheckable(true);
    twoPanels->setChecked(true);
    twoPanels->setShortcut(QKeySequence(Qt::Key_F9));
    connect(twoPanels, &QAction::toggled, this, [this](bool on) {
        m_right->setVisible(on);
        if (!on) { m_active = m_left; m_left->focusView(); }
        if (on)
            m_splitter->setSizes(QList<int>() << 512 << 512);
    });

    QMenu *toolbars = view->addMenu(tr("Toolbars"));
    auto addToolbarToggle = [&](const QString &text, bool active) {
        QAction *a = toolbars->addAction(text);
        a->setCheckable(true);
        a->setChecked(active);
        if (text == tr("Standard Toolbar"))
            connect(a, &QAction::toggled, this, [this](bool on) {
                if (m_toolBar)
                    m_toolBar->setVisible(on);
            });
        return a;
    };
    addToolbarToggle(tr("Archive Toolbar"), false);
    addToolbarToggle(tr("Standard Toolbar"), true);
    addToolbarToggle(tr("Large Buttons"), false);
    addToolbarToggle(tr("Show Buttons Text"), false);
    view->addSeparator();

    addAction(view, tr("Open Root Folder"), QKeySequence(Qt::Key_Backslash),
              [this] { viewOpenRoot(); });
    addAction(view, tr("Up One Level"), QKeySequence(Qt::Key_Backspace),
              [this] { viewUpOneLevel(); });

    m_historyMenu = view->addMenu(tr("Folders History..."));
    connect(m_historyMenu, &QMenu::aboutToShow, this, [this] {
        m_historyMenu->clear();
        const QStringList history = activePanel()->history();
        if (history.isEmpty()) {
            QAction *a = m_historyMenu->addAction(tr("(empty)"));
            a->setEnabled(false);
            return;
        }
        for (const QString &path : history) {
            QAction *a = m_historyMenu->addAction(path);
            connect(a, &QAction::triggered, this,
                    [this, path] { activePanel()->navigateTo(path); });
        }
    });

    addAction(view, tr("&Refresh"), QKeySequence(Qt::CTRL + Qt::Key_R), [this] { viewRefresh(); });

    QAction *autoRefresh = view->addAction(tr("Auto Refresh"));
    autoRefresh->setCheckable(true);
    autoRefresh->setChecked(true);
    connect(autoRefresh, &QAction::toggled, this, [this](bool on) {
        m_autoRefresh = on;
        for (Panel *p : {m_left, m_right})
            p->setAutoRefresh(on);
    });

    // --- Favorites ---
    QMenu *favorites = mb->addMenu(tr("&Favorites"));
    for (int slot = 0; slot <= 9; ++slot) {
        addAction(favorites, QString::number(slot), QKeySequence(Qt::ALT + (Qt::Key_0 + slot)),
                  [this, slot] { gotoBookmark(slot); });
    }
    favorites->addSeparator();
    addAction(favorites, tr("&Add folder to Favorites as"), QKeySequence(),
              [this] { favAddBookmark(); });

    // --- Tools ---
    QMenu *tools = mb->addMenu(tr("&Tools"));
    addAction(tools, tr("&Options..."), QKeySequence(), [this] { toolsOptions(); });
    addAction(tools, tr("&Benchmark"), QKeySequence(), [this] { toolsBenchmark(); });

    // --- Help ---
    QMenu *help = mb->addMenu(tr("&Help"));
    addAction(help, tr("&Contents"), QKeySequence(Qt::Key_F1), [this] { helpContents(); });
    addAction(help, tr("&About 7-Zip..."), QKeySequence(), [this] { helpAbout(); })->setObjectName("aboutAction");

    // --- panel switching / address bar shortcuts (not shown in menus) ---
    auto *switchPanels = new QAction(this);
    switchPanels->setShortcut(QKeySequence(Qt::Key_Tab));
    connect(switchPanels, &QAction::triggered, this, [this] {
        if (!m_right->isVisible()) return;
        Panel *next = (m_active == m_left) ? m_right : m_left;
        m_active = next;
        next->focusView();
    });
    QMainWindow::addAction(switchPanels);

    auto *focusLeftPath = new QAction(this);
    focusLeftPath->setShortcut(QKeySequence(Qt::ALT + Qt::Key_F1));
    connect(focusLeftPath, &QAction::triggered, this, [this] {
        m_active = m_left;
        m_left->focusPathBar();
    });
    QMainWindow::addAction(focusLeftPath);

    auto *focusRightPath = new QAction(this);
    focusRightPath->setShortcut(QKeySequence(Qt::ALT + Qt::Key_F2));
    connect(focusRightPath, &QAction::triggered, this, [this] {
        if (!m_right->isVisible()) return;
        m_active = m_right;
        m_right->focusPathBar();
    });
    QMainWindow::addAction(focusRightPath);
}

// ---------------------------------------------------------------------------
// Toolbar
// ---------------------------------------------------------------------------

void MainWindow::createToolBar() {
    m_toolBar = addToolBar(tr("Main"));
    m_toolBar->setObjectName(QStringLiteral("mainToolBar"));
    m_toolBar->setMovable(false);

    auto addTool = [&](const QString &iconName, QStyle::StandardPixmap fallback,
                       const QString &text, const std::function<void()> &slot) {
        QAction *a = m_toolBar->addAction(themedIcon(iconName, fallback), text);
        connect(a, &QAction::triggered, slot);
        return a;
    };

    addTool(QStringLiteral("list-add"), QStyle::SP_FileIcon, tr("Add"),
            [this] { toolAdd(); });
    addTool(QStringLiteral("document-save"), QStyle::SP_DirOpenIcon, tr("Extract Here"),
            [this] { toolExtractHere(); });
    addTool(QStringLiteral("edit-delete"), QStyle::SP_TrashIcon, tr("Delete"),
            [this] { fileDelete(); });
    addTool(QStringLiteral("media-playback-start"), QStyle::SP_MediaPlay, tr("Test"),
            [this] { toolTest(); });
}

// ---------------------------------------------------------------------------
// File menu slots
// ---------------------------------------------------------------------------

void MainWindow::fileOpenInside() {
    Panel *src = activePanel();
    const QModelIndexList rows = src->selectedRows();
    if (rows.isEmpty())
        return;
    const QFileInfo fi = src->model()->infoAt(rows.first().row());
    if (fi.isDir() || (fi.isFile() && SevenZZ::isArchivePath(fi.filePath())))
        src->navigateTo(fi.absoluteFilePath());
}

void MainWindow::fileOpenOutside() {
    Panel *src = activePanel();
    Panel *dst = (src == m_left) ? m_right : m_left;
    const QModelIndexList rows = src->selectedRows();
    if (rows.isEmpty())
        return;
    const QFileInfo fi = src->model()->infoAt(rows.first().row());
    if (fi.isDir() || (fi.isFile() && SevenZZ::isArchivePath(fi.filePath())))
        dst->navigateTo(fi.absoluteFilePath());
}

void MainWindow::fileRename() {
    activePanel()->renameSelected();
}

void MainWindow::fileDelete() {
    Panel *p = activePanel();
    if (!p->model()->archivePath().isEmpty()) {
        statusBar()->showMessage(tr("Use Extract to get items out of the archive"));
        return;
    }
    const QStringList paths = p->selectedPaths();
    if (paths.isEmpty())
        return;
    const QString message =
        paths.size() == 1
            ? tr("Are you sure you want to delete '%1'?").arg(QFileInfo(paths.first()).fileName())
            : tr("Are you sure you want to delete %n items?", "", paths.size());
    QMessageBox confirm(QMessageBox::Question, tr("Confirm File Delete"), message,
                        QMessageBox::Yes | QMessageBox::No, this);
    confirm.setTextFormat(Qt::PlainText);
    confirm.setDefaultButton(QMessageBox::No);
    if (confirm.exec() != QMessageBox::Yes)
        return;

    int removed = 0;
    for (const QString &path : paths) {
        if (removeSelectedPath(path))
            ++removed;
    }
    if (removed != paths.size())
        QMessageBox::warning(this, tr("Delete"), tr("Deleted %1").arg(removed));
    p->model()->refresh();
    statusBar()->showMessage(tr("Deleted %1").arg(removed));
}

void MainWindow::fileProperties() {
    Panel *p = activePanel();
    if (!p->model()->archivePath().isEmpty()) {
        statusBar()->showMessage(tr("Use Extract to get items out of the archive"));
        return;
    }
    const QModelIndexList rows = p->selectedRows();
    if (rows.isEmpty())
        return;
    const QFileInfo fi = p->model()->infoAt(rows.first().row());

    QDialog dialog(this);
    dialog.setWindowTitle(tr("%1 Properties").arg(fi.fileName()));
    dialog.setMinimumWidth(420);
    auto *layout = new QFormLayout(&dialog);
    auto *nameLabel = new QLabel(fi.fileName(), &dialog);
    nameLabel->setTextFormat(Qt::PlainText);
    layout->addRow(tr("Name:"), nameLabel);
    layout->addRow(tr("Full path:"), new QLabel(fi.absoluteFilePath(), &dialog));
    layout->addRow(tr("Size:"),
                   new QLabel(fi.isDir() ? tr("<directory>") : humanSize(fi.size()), &dialog));
    layout->addRow(tr("Created:"),
                   new QLabel(QLocale().toString(fi.birthTime(), QLocale::ShortFormat), &dialog));
    layout->addRow(tr("Modified:"),
                   new QLabel(QLocale().toString(fi.lastModified(), QLocale::ShortFormat), &dialog));
    layout->addRow(tr("Attributes:"),
                   new QLabel(fi.isDir() ? tr("Directory") : QString(), &dialog));
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    layout->addRow(buttons);
    dialog.exec();
}

void MainWindow::fileCreateFolder() {
    Panel *p = activePanel();
    if (!p->model()->archivePath().isEmpty()) {
        statusBar()->showMessage(tr("Use Extract to get items out of the archive"));
        return;
    }
    bool ok = false;
    QString name = QInputDialog::getText(this, tr("Create Folder"), tr("Folder name:"),
                                         QLineEdit::Normal, tr("New Folder"), &ok);
    name = name.trimmed();
    if (!ok || name.isEmpty())
        return;
    if (!validLeaf(name)) {
        QMessageBox::warning(this, tr("7-Zip"), tr("Invalid name"));
        return;
    }
    const QString path = QDir(p->currentPath()).filePath(name);
    if (QDir().mkdir(path)) {
        p->model()->refresh();
        statusBar()->showMessage(tr("Folder created"));
    } else {
        QMessageBox::warning(this, tr("Error Creating Folder"),
                             tr("Cannot create folder '%1'").arg(name));
    }
}

void MainWindow::fileCreateFile() {
    Panel *p = activePanel();
    if (!p->model()->archivePath().isEmpty()) {
        statusBar()->showMessage(tr("Use Extract to get items out of the archive"));
        return;
    }
    bool ok = false;
    QString name = QInputDialog::getText(this, tr("Create File"), tr("File name:"),
                                         QLineEdit::Normal, tr("New File"), &ok);
    name = name.trimmed();
    if (!ok || name.isEmpty())
        return;
    if (!validLeaf(name)) {
        QMessageBox::warning(this, tr("7-Zip"), tr("Invalid name"));
        return;
    }
    const QString path = QDir(p->currentPath()).filePath(name);
    QFile file(path);
    if (file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        file.close();
        p->model()->refresh();
        statusBar()->showMessage(tr("File created"));
    } else {
        QMessageBox::warning(this, tr("Error Creating File"),
                             tr("Cannot create file '%1'").arg(name));
    }
}

// ---------------------------------------------------------------------------
// Edit menu slots
// ---------------------------------------------------------------------------

void MainWindow::editSelectAll() { activePanel()->selectAllItems(); }
void MainWindow::editDeselectAll() { activePanel()->deselectAllItems(); }
void MainWindow::editInvert() { activePanel()->invertSelection(); }

// ---------------------------------------------------------------------------
// View menu slots
// ---------------------------------------------------------------------------

void MainWindow::viewSetMode(int mode) {
    activePanel()->setViewMode(static_cast<Panel::ViewMode>(mode));
}

void MainWindow::viewSort(int column) {
    activePanel()->setSort(column, Qt::AscendingOrder);
}

void MainWindow::viewUnsorted() {
    activePanel()->setUnsorted();
}

void MainWindow::viewOpenRoot() {
    activePanel()->navigateTo(QStringLiteral("/"));
}

void MainWindow::viewUpOneLevel() {
    activePanel()->goUp();
}

void MainWindow::viewRefresh() {
    for (Panel *p : {m_left, m_right})
        p->model()->refresh();
    statusBar()->showMessage(tr("Refreshed"));
}

// ---------------------------------------------------------------------------
// Favorites
// ---------------------------------------------------------------------------

void MainWindow::favAddBookmark() {
    bool ok = false;
    const int slot = QInputDialog::getInt(this, tr("Add to Favorites"),
                                          tr("Bookmark slot (0-9):"), 0, 0, 9, 1, &ok);
    if (ok) {
        Settings::instance().setBookmark(slot, activePanel()->currentPath());
        statusBar()->showMessage(tr("Bookmark %1 saved").arg(slot));
    }
}

void MainWindow::gotoBookmark(int slot) {
    const QString path = Settings::instance().bookmark(slot);
    if (!path.isEmpty())
        activePanel()->navigateTo(path);
    else
        statusBar()->showMessage(tr("Bookmark %1 is empty").arg(slot));
}

// ---------------------------------------------------------------------------
// Tools / Help
// ---------------------------------------------------------------------------

void MainWindow::toolsOptions() {
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Options"));
    dialog.setMinimumWidth(440);
    auto *outer = new QVBoxLayout(&dialog);

    auto *general = new QGroupBox(tr("General"), &dialog);
    auto *gform = new QFormLayout(general);

    auto *langCombo = new QComboBox(general);
    langCombo->addItem(QStringLiteral("Русский"), QStringLiteral("ru"));
    langCombo->addItem(QStringLiteral("English"), QStringLiteral("en"));
    langCombo->setCurrentIndex(
        Settings::instance().language() == QLatin1String("en") ? 1 : 0);
    gform->addRow(tr("Language:"), langCombo);

    outer->addWidget(general);

    auto *appearance = new QGroupBox(tr("Appearance"), &dialog);
    auto *form = new QFormLayout(appearance);

    auto *themeCombo = new QComboBox(appearance);
    themeCombo->addItems({tr("Follow system"), tr("Light"), tr("Dark")});
    themeCombo->setCurrentIndex(static_cast<int>(Settings::instance().themeMode()));
    form->addRow(tr("Color theme:"), themeCombo);

    auto *scaleCombo = new QComboBox(appearance);
    const QList<int> scales = {80, 90, 100, 110, 125, 150, 175, 200};
    for (int s : scales)
        scaleCombo->addItem(QStringLiteral("%1%").arg(s), s);
    const int currentScaleIndex = scales.indexOf(Settings::instance().uiScalePercent());
    scaleCombo->setCurrentIndex(currentScaleIndex >= 0 ? currentScaleIndex : 2);
    form->addRow(tr("UI scale:"), scaleCombo);

    auto *fontSpin = new QSpinBox(appearance);
    fontSpin->setRange(0, 32);
    fontSpin->setValue(Settings::instance().fontSizePt());
    fontSpin->setSpecialValueText(tr("System default"));
    form->addRow(tr("Font size (pt):"), fontSpin);

    auto *hiddenCheck = new QCheckBox(tr("Show hidden files"), appearance);
    hiddenCheck->setChecked(Settings::instance().showHiddenFiles());
    form->addRow(QString(), hiddenCheck);

    outer->addWidget(appearance);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    outer->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    if (dialog.exec() != QDialog::Accepted)
        return;

    Settings &settings = Settings::instance();
    const int oldScale = settings.uiScalePercent();
    settings.setThemeMode(static_cast<ThemeMode>(themeCombo->currentIndex()));
    settings.setUiScalePercent(scaleCombo->currentData().toInt());
    settings.setFontSizePt(fontSpin->value());
    settings.setShowHiddenFiles(hiddenCheck->isChecked());

    // Apply live.
    Theme::apply(Theme::resolveDark(settings.themeMode()));
    if (settings.fontSizePt() > 0) {
        QFont font(qApp->font());
        font.setPointSizeF(double(settings.fontSizePt()));
        qApp->setFont(font);
    }
    for (Panel *p : {m_left, m_right})
        p->model()->refresh();

    const QString newLang = langCombo->currentData().toString();
    if (newLang != settings.language()) {
        settings.setLanguage(newLang);
        emit languageChanged(); // main() rebuilds the window in the new language
        return;
    }

    if (settings.uiScalePercent() != oldScale)
        QMessageBox::information(this, tr("Options"), tr("UI scale applies after restart."));
    statusBar()->showMessage(tr("Options saved"));
}

void MainWindow::toolsBenchmark() {
    ProgressDlg dlg(tr("Benchmark"), this);
    dlg.setProgress(-1);
    dlg.setLabel(tr("Running benchmark..."));
    dlg.show();
    QApplication::processEvents();
    QString err;
    const QString result = SevenZZ::benchmark(&err);
    dlg.hide();
    if (result.isEmpty()) {
        QMessageBox::warning(this, tr("Benchmark"), err.isEmpty() ? tr("Failed") : err);
        return;
    }
    QDialog out(this);
    out.setWindowTitle(tr("Benchmark"));
    out.resize(600, 380);
    auto *lay = new QVBoxLayout(&out);
    auto *edit = new QPlainTextEdit(&out);
    edit->setReadOnly(true);
    edit->setPlainText(result);
    lay->addWidget(edit);
    out.exec();
}

void MainWindow::helpContents() {
    const QString chm = QCoreApplication::applicationDirPath() + QStringLiteral("/../share/7zip-gui/chm/start.htm");
    QString opener = QStandardPaths::findExecutable("xdg-open", {"/usr/bin"});
    if (opener.isEmpty())
        opener = QStandardPaths::findExecutable("firefox", {"/usr/bin"});
    if (!opener.isEmpty() && QFile::exists(chm)) {
        QProcess::startDetached(opener, QStringList() << chm);
        return;
    }
    statusBar()->showMessage(tr("Help: open start.htm from the 7-zip.chm"));
}

void MainWindow::helpAbout() {
    QDialog about(this);
    about.setWindowTitle(tr("About 7-Zip File Manager"));
    auto *layout = new QVBoxLayout(&about);
    layout->setContentsMargins(22, 18, 22, 16);
    layout->setSpacing(12);
    auto *info = new QLabel(&about);
    info->setObjectName("aboutInfo");
    info->setTextFormat(Qt::RichText);
    info->setTextInteractionFlags(Qt::TextBrowserInteraction);
    info->setOpenExternalLinks(true);
    const QString url = QStringLiteral("https://github.com/FASTCHIP/7zip-gui");
    info->setText(QStringLiteral("<h3>7-Zip File Manager</h3>%1<br>%2 <b>FASTCHIP</b>"
                                 "<p>GitHub: <a href=\"%3\">%3</a></p>"
                                 "<p>%4<br>RED OS 8 · Qt 5.15 · 7zz</p>")
                  .arg(tr("Version %1").arg(QStringLiteral(SEZ7_VERSION)),
                       tr("7zip-gui author:"), url, tr("Original 7-Zip: Igor Pavlov")));
    layout->addWidget(info);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok, &about);
    connect(buttons, &QDialogButtonBox::accepted, &about, &QDialog::accept);
    layout->addWidget(buttons);
    about.exec();
}

// ---------------------------------------------------------------------------
// 7zz backend operations
// ---------------------------------------------------------------------------

QFileInfo MainWindow::firstSelectedInfo() {
    Panel *p = activePanel();
    const QModelIndexList rows = p->selectedRows();
    if (rows.isEmpty())
        return QFileInfo();
    return p->model()->infoAt(rows.first().row());
}

void MainWindow::toolTest() {
    const QFileInfo fi = firstSelectedInfo();
    if (!fi.isFile() || !SevenZZ::isArchivePath(fi.absoluteFilePath())) {
        statusBar()->showMessage(tr("Select an archive to test"));
        return;
    }
    ProgressDlg dlg(tr("Testing archive"), this);
    dlg.setProgress(-1);
    dlg.setLabel(tr("Testing %1").arg(fi.fileName()));
    dlg.show();
    QString err;
    const bool ok = SevenZZ::testArchive(
        fi.absoluteFilePath(),
        [&](int pct) {
            dlg.setProgress(pct);
            return !dlg.isCancelled();
        },
        &err);
    dlg.hide();
    if (ok)
        QMessageBox::information(this, tr("Test"), tr("OK: %1").arg(fi.fileName()));
    else if (!err.isEmpty() && !dlg.isCancelled())
        QMessageBox::warning(this, tr("Test"), err);
    else
        statusBar()->showMessage(tr("Test cancelled"));
}

void MainWindow::toolExtractHere() {
    Panel *p = activePanel();
    const QFileInfo fi = firstSelectedInfo();
    if (!fi.isFile() || !SevenZZ::isArchivePath(fi.absoluteFilePath())) {
        statusBar()->showMessage(tr("Select an archive to extract"));
        return;
    }
    ProgressDlg dlg(tr("Extracting"), this);
    dlg.setProgress(-1);
    dlg.setLabel(tr("Extracting %1").arg(fi.fileName()));
    dlg.show();
    QString err;
    const bool ok = SevenZZ::extract(
        fi.absoluteFilePath(), p->currentPath(),
        [&](int pct) {
            dlg.setProgress(pct);
            return !dlg.isCancelled();
        },
        &err);
    dlg.hide();
    p->model()->refresh();
    if (ok)
        statusBar()->showMessage(tr("Extracted %1").arg(fi.fileName()));
    else if (!err.isEmpty() && !dlg.isCancelled())
        QMessageBox::warning(this, tr("Extract"), err);
    else
        statusBar()->showMessage(tr("Extract cancelled"));
}

void MainWindow::toolAdd() {
    Panel *p = activePanel();
    if (!p->model()->archivePath().isEmpty()) {
        statusBar()->showMessage(tr("Use Extract to get items out of the archive"));
        return;
    }
    const QStringList paths = p->selectedPaths();
    if (paths.isEmpty()) {
        statusBar()->showMessage(tr("Select files to add"));
        return;
    }
    bool ok = false;
    QString name = QInputDialog::getText(this, tr("Add to archive"), tr("Archive name:"),
                                         QLineEdit::Normal, tr("archive.7z"), &ok);
    name = name.trimmed();
    if (!ok || name.isEmpty())
        return;
    if (!validLeaf(name)) {
        QMessageBox::warning(this, tr("7-Zip"), tr("Invalid name"));
        return;
    }
    QString archive = name;
    if (!archive.contains(QLatin1Char('.')))
        archive += QStringLiteral(".7z");
    const QString dest = QDir(p->currentPath()).filePath(archive);
    ProgressDlg dlg(tr("Creating archive"), this);
    dlg.setProgress(-1);
    dlg.setLabel(tr("Adding %1 item(s)").arg(paths.size()));
    dlg.show();
    QString err;
    const bool success = SevenZZ::createArchive(
        dest, paths, QString(),
        [&](int pct) {
            dlg.setProgress(pct);
            return !dlg.isCancelled();
        },
        &err);
    dlg.hide();
    p->model()->refresh();
    if (success)
        statusBar()->showMessage(tr("Created %1").arg(archive));
    else if (!err.isEmpty() && !dlg.isCancelled())
        QMessageBox::warning(this, tr("Add to archive"), err);
    else
        statusBar()->showMessage(tr("Add cancelled"));
}

void MainWindow::fileChecksum(const QString &type) {
    const QFileInfo fi = firstSelectedInfo();
    if (!fi.exists()) {
        statusBar()->showMessage(tr("Select a file"));
        return;
    }
    QString err;
    const QString value = SevenZZ::checksum(fi.absoluteFilePath(), type, &err);
    if (value.isEmpty()) {
        QMessageBox::warning(this, tr("Checksum"), err.isEmpty() ? tr("Failed") : err);
        return;
    }
    QMessageBox::information(this, tr("%1 checksum").arg(type),
                             tr("%1:\n%2").arg(fi.fileName(), value));
}

// OS context-menu verbs (Caja extension). Every verb runs
// synchronously with a progress dialog and then quits the app, like the
// Windows 7zG behaviour; only "open" keeps the window as a file manager.
void MainWindow::cliRun(const QString &verb, const QStringList &args) {
    if (args.isEmpty() || (verb != "add" && args.size() != 1)) {
        qApp->exit(2);
        return;
    }
    if (verb == QLatin1String("open")) {
        const QString target = args.value(0);
        if (!target.isEmpty())
            m_left->navigateTo(target);
        return;
    }

    auto progress = [this](const QString &title, const QString &label) {
        ProgressDlg *dlg = new ProgressDlg(title, this);
        dlg->setProgress(-1);
        dlg->setLabel(label);
        dlg->show();
        return dlg;
    };

    if (verb == QLatin1String("test")) {
        const QFileInfo fi(args.value(0));
        if (!fi.isFile() || !SevenZZ::isArchivePath(fi.absoluteFilePath())) {
            QMessageBox::warning(this, tr("Test"),
                                 tr("Not an archive: %1").arg(args.value(0)));
            qApp->exit(2);
            return;
        }
        ProgressDlg *dlg = progress(tr("Testing archive"),
                                    tr("Testing %1").arg(fi.fileName()));
        QString err;
        const bool ok = SevenZZ::testArchive(
            fi.absoluteFilePath(),
            [&](int pct) {
                dlg->setProgress(pct);
                return !dlg->isCancelled();
            },
            &err);
        dlg->hide();
        if (ok)
            QMessageBox::information(this, tr("Test"), tr("OK: %1").arg(fi.fileName()));
        else if (!err.isEmpty() && !dlg->isCancelled())
            QMessageBox::warning(this, tr("Test"), err);
        qApp->exit(ok ? 0 : 1);
        return;
    }

    if (verb == QLatin1String("extract-here") || verb == QLatin1String("extract-folder") ||
        verb == QLatin1String("extract-to")) {
        const QFileInfo fi(args.value(0));
        if (!fi.isFile() || !SevenZZ::isArchivePath(fi.absoluteFilePath())) {
            QMessageBox::warning(this, tr("Extract"),
                                 tr("Not an archive: %1").arg(args.value(0)));
            qApp->exit(2);
            return;
        }
        QString dest = fi.absolutePath();
        if (verb == QLatin1String("extract-folder")) {
            dest += QLatin1Char('/') + fi.completeBaseName();
            if (!validLeaf(fi.completeBaseName()) || QFileInfo(dest).isSymLink() ||
                !QDir().mkpath(dest)) {
                QMessageBox::warning(this, tr("Extract"), tr("Invalid destination"));
                qApp->exit(2);
                return;
            }
        } else if (verb == QLatin1String("extract-to")) {
            dest = QFileDialog::getExistingDirectory(this, tr("Extract to"),
                                                     fi.absolutePath());
            if (dest.isEmpty()) {
                qApp->exit(2);
                return;
            }
        }
        ProgressDlg *dlg = progress(tr("Extracting"),
                                    tr("Extracting %1").arg(fi.fileName()));
        QString err;
        const bool ok = SevenZZ::extract(
            fi.absoluteFilePath(), dest,
            [&](int pct) {
                dlg->setProgress(pct);
                return !dlg->isCancelled();
            },
            &err);
        dlg->hide();
        if (!ok && !err.isEmpty() && !dlg->isCancelled())
            QMessageBox::warning(this, tr("Extract"), err);
        qApp->exit(ok ? 0 : 1);
        return;
    }

    if (verb == QLatin1String("add")) {
        QStringList paths;
        for (const QString &a : args) {
            if (!a.isEmpty())
                paths << a;
        }
        if (paths.isEmpty()) {
            qApp->exit(2);
            return;
        }
        const QString dir = QFileInfo(paths.first()).absolutePath();
        bool ok = false;
        QString name = QInputDialog::getText(this, tr("Add to archive"),
                                             tr("Archive name:"), QLineEdit::Normal,
                                             tr("archive.7z"), &ok);
        name = name.trimmed();
        if (!ok || name.isEmpty()) {
            qApp->exit(2);
            return;
        }
        if (!validLeaf(name)) {
            QMessageBox::warning(this, tr("7-Zip"), tr("Invalid name"));
            qApp->exit(2);
            return;
        }
        if (!name.contains(QLatin1Char('.')))
            name += QStringLiteral(".7z");
        const QString dest = QDir(dir).filePath(name);
        ProgressDlg *dlg = progress(tr("Creating archive"),
                                    tr("Adding %1 item(s)").arg(paths.size()));
        QString err;
        const bool success = SevenZZ::createArchive(
            dest, paths, QString(),
            [&](int pct) {
                dlg->setProgress(pct);
                return !dlg->isCancelled();
            },
            &err);
        dlg->hide();
        if (!success && !err.isEmpty() && !dlg->isCancelled())
            QMessageBox::warning(this, tr("Add to archive"), err);
        qApp->exit(success ? 0 : 1);
        return;
    }

    qApp->exit(2);
}
