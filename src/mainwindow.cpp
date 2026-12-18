#include <QJsonArray>
#include <QLocale>
#include "fileops.h"
#include "desktopqt.h"
#include "i18n.h"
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
#include <QPushButton>
#include <QDirIterator>
#include <QProcess>
#include <QScrollArea>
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
using Sez7::UiProfile;

namespace {
QIcon themedIcon(const QString &name, QStyle::StandardPixmap fallback) {
    QIcon icon = QIcon::fromTheme(name);
    if (icon.isNull())
        icon = qApp->style()->standardIcon(fallback);
    return icon;
}
QString profileLabel(UiProfile profile) {
    switch (profile) {
    case UiProfile::Modern:
        return QCoreApplication::translate("MainWindow", "Modern");
    case UiProfile::Professional:
        return QCoreApplication::translate("MainWindow", "Professional");
    case UiProfile::Classic:
    default:
        return QCoreApplication::translate("MainWindow", "Classic");
    }
}
QString profileDescription(UiProfile profile) {
    switch (profile) {
    case UiProfile::Modern:
        return QCoreApplication::translate(
            "MainWindow",
            "Modern look with soft surfaces, rounded controls and roomier spacing.");
    case UiProfile::Professional:
        return QCoreApplication::translate(
            "MainWindow",
            "Professional look with dense data grids and a restrained blue accent.");
    case UiProfile::Classic:
    default:
        return QCoreApplication::translate(
            "MainWindow", "Classic look with the PTSR palette and compact spacing.");
    }
}
QString profileActionName(UiProfile profile) {
    switch (profile) {
    case UiProfile::Modern:
        return QStringLiteral("uiProfileModern");
    case UiProfile::Professional:
        return QStringLiteral("uiProfileProfessional");
    case UiProfile::Classic:
    default:
        return QStringLiteral("uiProfileClassic");
    }
}
} // namespace

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent) {
    setWindowTitle(QStringLiteral("Z-ZIP"));
    resize(1024, 640);

    m_manager=new ProgressDlg(this);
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
        connect(panel,&Panel::dragRequested,this,[this,panel](QWidget *source){dragSelection(panel,source);});
        connect(panel,&Panel::filesDropped,this,[this,panel](const QStringList &paths,bool &accepted){
            if(m_jobs || paths.isEmpty())return;
            for(const auto &path:paths){
                QFileInfo info(path);
                if(!info.exists()||info.isSymLink()||(!info.isFile()&&!info.isDir()))return;
            }
            if(!panel->model()->archivePath().isEmpty())archiveAction(panel,"add",paths);
            else startJob({{"op","copy"},{"paths",QJsonArray::fromStringList(paths)},{"dest",panel->currentPath()}});
            accepted=m_jobs!=0;
        });
        connect(panel,&Panel::nestedRequested,this,[this,panel](const QJsonArray &chain,const QString &prefix){
            const auto file=panel->model()->archivePath();
            if(file.isEmpty())return;
            startJob({{"op","list"},{"paths",QJsonArray{file}},{"chain",chain},{"prefix",prefix},
                      {"outer",panel->property("outer").toBool()},{"revision",panel->property("revision").toString()}},panel);
        });
        connect(panel,&Panel::previewRequested,this,[this,panel](const QString &member){
            previewMember(panel,member);
        });
        connect(panel,&Panel::compressionMenu,this,[this,panel](const QPoint &pos){
            const auto archive=panel->model()->archivePath();
            if(!archive.isEmpty()){
                auto rows=panel->selectedRows();
                if(rows.isEmpty())return;
                const auto entry=panel->model()->entryAt(rows.first().row());
                auto rev=panel->property("revision");
                auto chain=panel->property("chain").toJsonArray();
                const bool writable=canModifyArchive(panel);
                const bool volumeSet=panel->property("summary").toJsonObject().contains("volumeBytes");
                QMenu menu(this);
                auto item=[&](QString label,QString verb){menu.addAction(label)->setData(verb);};
                if(rows.size()==1){
                    item(tr("&Open")+"\tEnter","open");
                    if(!entry.isDir){
                        item(tr("&View","viewer")+"\tF3","preview");
                        if(writable){
                            item(tr("&Edit","editor")+"\tF4","edit");
                            if(!volumeSet&&!panel->property("encrypted").toBool())item(tr("Edit externally…")+"\tCtrl+Shift+E","external");
                        }
                    }
                }
                item(tr("&Copy To...")+"\tF5","copy");
                if(writable){
                    menu.addSeparator();
                    if(volumeSet)item(tr("Save with a different volume size…"),"revolume");
                    item(tr("Add files to archive"),"add");
                    if(chain.isEmpty()&&!panel->property("encrypted").toBool()&&
                        QStringList{"zip","7z"}.contains(QFileInfo(archive).suffix().toLower()))
                        item(tr("Update archive from disk…"),"refreshFromDisk");
                    item(tr("Create Folder")+"\tF7","mkdir");
                    item(tr("Create File")+"\tShift+F4","create");
                    if(rows.size()==1)item(tr("Rena&me")+"\tF2","rename");
                    item(tr("&Delete")+"\tDel","delete");
                    if(panel->property("encrypted").toBool())item(tr("Change archive password…"),"rekey");
                }
                const auto *selected=menu.exec(pos);
                if(!selected||panel->model()->archivePath()!=archive||rev!=panel->property("revision")||
                   panel->property("chain").toJsonArray()!=chain||rows!=panel->selectedRows()||
                   panel->model()->entryAt(rows.first().row()).internalPath!=entry.internalPath)return;
                const auto verb=selected->data().toString();
                m_active=panel;
                if(verb=="refreshFromDisk")archiveUpdateMode();
                else if(verb=="open")panel->openSelected();
                else if(verb=="preview")previewMember(panel,entry.internalPath);
                else if(verb=="copy")transfer(false);
                else archiveAction(panel,verb);
                return;
            }
            auto paths=panel->selectedPaths();
            if(paths.isEmpty())return;
            QMenu menu(this);
            const auto dest=panel->currentPath();
            DesktopPaths local(paths);
            auto size=sz_actions(local.names.constData(),local.names.size(),dest.toUtf8().constData(),
                Settings::instance().language()=="ru",[](const char *verb,const char *label,void *context){
                    static_cast<QMenu*>(context)->addAction(QString::fromUtf8(label).replace('&',"&&"))->setData(QString::fromLatin1(verb));
                },&menu);
            if(!size)return;
            menu.addSeparator();
            menu.addAction(tr("Create ISO image…"))->setData(QStringLiteral("add-iso"));
            auto *choice=menu.exec(pos);
            if(!choice||paths!=panel->selectedPaths()||panel->currentPath()!=dest)return;
            m_active=panel;
            QString verb=choice->data().toString();
            if(verb.startsWith("add")||verb=="convert")addFiles(paths,false,verb);
            else if(verb=="split"||verb=="combine")fileParts(verb,paths.first(),false);
            else if(verb=="open")panel->navigateTo(paths.first());
            else if(verb=="test")toolTest();
            else {
                QString output=QFileInfo(paths.first()).absolutePath();
                if(verb=="extract-folder"){
                    output+="/"+desktopFolder(paths.first());
                    if(QFileInfo(output).isSymLink()||!QDir().mkpath(output)){
                        statusBar()->showMessage(tr("Invalid destination"));return;
                    }
                }else if(verb=="extract-to"){
                    output=QFileDialog::getExistingDirectory(this,tr("Extract to"),output);
                    if(output.isEmpty())return;
                }else if(verb!="extract-here")return;
                startJob({{"op","extract"},{"paths",QJsonArray{paths.first()}},{"dest",output}});
            }
        });
        connect(panel, &Panel::archiveRequested, this, [this,panel](const QString &file) {
            startJob({{"op", "list"}, {"paths", QJsonArray{file}}}, panel);
        });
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
    QProcess child;
    auto env=QProcessEnvironment::systemEnvironment();
    for(const auto &key:{"LD_LIBRARY_PATH","QT_PLUGIN_PATH","QT_QPA_PLATFORM_PLUGIN_PATH"})env.remove(key);
    child.setProcessEnvironment(env);child.setProgram(opener);child.setArguments({path});
    if(!child.startDetached()){statusBar()->showMessage(tr("Failed"));return;}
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
    auto *system=file->addMenu(tr("&System"));
    addAction(system,tr("Open in default application"),{},[this]{openSelectedWithSystem();});
    addAction(system,tr("Open containing folder"),{},[this]{
        auto *p=activePanel();if(!p->model()->archivePath().isEmpty()) openWithSystem(QFileInfo(p->model()->archivePath()).absolutePath());
        else openWithSystem(p->currentPath());
    });
    addAction(file, tr("&Open"), QKeySequence(Qt::Key_Return), [this] { activePanel()->openSelected(); });
    addAction(file, tr("Open &Inside"), QKeySequence(Qt::CTRL + Qt::Key_PageDown),
              [this] { fileOpenInside(); });
    addAction(file,tr("Open Inside *"),{},[this]{fileOpenInside(true);});
    addAction(file,tr("Open Inside #"),{},[this]{fileUtility("parser");});
    addAction(file, tr("Open O&utside"), QKeySequence(Qt::SHIFT + Qt::Key_Return),
              [this] { fileOpenOutside(); });
    file->addSeparator();
    // Disambiguated tr() sources: the File-menu items translate differently
    // from the menu-bar titles (ru: «Просмотр»/«Редактировать» vs «Вид»/«Правка»).
    addAction(file, tr("&View", "viewer"), QKeySequence(Qt::Key_F3),
              [this] {
                  auto *panel=activePanel();
                  if(panel->model()->archivePath().isEmpty()){openSelectedWithSystem();return;}
                  const auto rows=panel->selectedRows();
                  if(rows.size()!=1){statusBar()->showMessage(tr("Select a file"));return;}
                  const auto entry=panel->model()->entryAt(rows.first().row());
                  if(!entry.isDir)previewMember(panel,entry.internalPath);
              })->setObjectName("fileViewAction");
    addAction(file, tr("&Edit", "editor"), QKeySequence(Qt::Key_F4),
              [this] {
                  auto *panel=activePanel();
                  if(panel->model()->archivePath().isEmpty())openSelectedWithSystem();
                  else archiveAction(panel,"edit");
              })->setObjectName("fileEditAction");
    addAction(file,tr("Edit externally…"),QKeySequence(Qt::CTRL+Qt::SHIFT+Qt::Key_E),[this]{
        if(!activePanel()->model()->archivePath().isEmpty())archiveAction(activePanel(),"external");
        else statusBar()->showMessage(tr("Select a file inside an archive."));
    });
    addAction(file, tr("Rena&me"), QKeySequence(Qt::Key_F2), [this] { fileRename(); });
    addAction(file, tr("&Copy To..."), QKeySequence(Qt::Key_F5), [this]{ transfer(false); });
    addAction(file, tr("&Move To..."), QKeySequence(Qt::Key_F6), [this]{ transfer(true); });
    addAction(file, tr("&Delete"), QKeySequence(Qt::Key_Delete), [this] { fileDelete(); });
    file->addSeparator();
    addAction(file,tr("&Split file..."),{},[this]{ fileUtility("split"); })->setObjectName("splitAction");
    addAction(file,tr("Com&bine files..."),{},[this]{ fileUtility("combine"); })->setObjectName("combineAction");
    addAction(file, tr("P&roperties"), QKeySequence(Qt::ALT + Qt::Key_Return),
              [this] { fileProperties(); })->setObjectName("archivePropertiesAction");
    addAction(file,tr("Comme&nt..."),{},[this]{ fileUtility("comment"); })->setObjectName("commentAction");
    QMenu *checksum = file->addMenu(tr("Calculate checksum"));
    for(const auto &name:QStringList{"CRC-32","CRC-64","MD5","SHA-1","SHA-256","SHA-384","SHA-512","SHA3-256","BLAKE2sp","XXH64"}){
        addAction(checksum,name,{},[this,name]{fileChecksum(name);})->setObjectName("checksum"+name);
    }
    addAction(file,tr("Di&ff"),{},[this]{ fileUtility("compare"); })->setObjectName("compareAction");
    file->addSeparator();
    addAction(file, tr("Create Folder"), QKeySequence(Qt::Key_F7), [this] { fileCreateFolder(); });
    addAction(file, tr("Create File"), QKeySequence(Qt::SHIFT + Qt::Key_F4),
              [this] { fileCreateFile(); });
    addAction(file, tr("Create ISO image…"), {}, [this] {
        auto *panel = activePanel();
        if (!panel->model()->archivePath().isEmpty()) { QMessageBox::information(this, tr("Create ISO image…"), tr("Use Extract to get items out of the archive")); return; }
        if (panel->selectedPaths().isEmpty()) { statusBar()->showMessage(tr("Select a file")); return; }
        addFiles(panel->selectedPaths(), false, "add-iso");
    })->setObjectName("isoAction");
    addAction(file, tr("Convert archive…"), {}, [this] {
        auto *panel = activePanel();
        if (!panel->model()->archivePath().isEmpty()) { QMessageBox::information(this, tr("Convert archive…"), tr("Use Extract to get items out of the archive")); return; }
        const auto selected = panel->selectedPaths();
        if (selected.size() != 1 || !QFileInfo(selected.first()).isFile()) { statusBar()->showMessage(tr("Select one archive file")); return; }
        addFiles(selected, false, "convert");
    })->setObjectName("convertAction");
    addAction(file,tr("&Link..."),{},[this]{ fileUtility("link"); })->setObjectName("linkAction");
    addAction(file,tr("Extended attributes"),{},[this]{ fileUtility("attributes"); })->setObjectName("attributesAction");
    file->addSeparator();
    addAction(file, tr("E&xit"), QKeySequence(Qt::ALT + Qt::Key_F4), [this] { close(); });

    // --- Edit ---
    QMenu *edit = mb->addMenu(tr("&Edit"));
    auto *compareFolders=addAction(edit,tr("Compare folders by metadata"),{},[this]{
        if(!m_right->isVisible()||!m_left->model()->archivePath().isEmpty()||!m_right->model()->archivePath().isEmpty()||
           m_left->model()->recursive()||m_right->model()->recursive())return;
        const int left=m_left->selectDifferences(*m_right);
        const int right=m_right->selectDifferences(*m_left);
        statusBar()->showMessage(tr("Differences: left %1, right %2. File contents were not compared.").arg(left).arg(right));
    });
    compareFolders->setObjectName("compareFolders");
    auto *compareContents=addAction(edit,tr("Compare folders by content"),{},[this]{compareFolderContents();});
    compareContents->setObjectName("compareContents");
    auto *tree=addAction(edit,tr("Compare including subfolders"),{},[this]{compareFolderContents(true);});
    tree->setObjectName("compareTree");
    connect(edit,&QMenu::aboutToShow,this,[this,compareFolders,compareContents,tree]{
        compareFolders->setEnabled(m_right->isVisible()&&m_left->model()->archivePath().isEmpty()&&
            m_right->model()->archivePath().isEmpty()&&!m_left->model()->recursive()&&!m_right->model()->recursive());
        compareContents->setEnabled(compareFolders->isEnabled());
        tree->setEnabled(compareFolders->isEnabled());
    });
    addAction(edit, tr("Select &All"), QKeySequence(), [this] { editSelectAll(); });
    addAction(edit, tr("Deselect All"), QKeySequence(), [this] { editDeselectAll(); });
    addAction(edit, tr("&Invert Selection"), QKeySequence(), [this] { editInvert(); });
    addAction(edit,tr("Select..."),{},[this]{ markFiles(true,false); });
    addAction(edit,tr("Deselect..."),{},[this]{ markFiles(false,false); });
    addAction(edit,tr("Select by Type"),{},[this]{ markFiles(true,true); });
    addAction(edit,tr("Deselect by Type"),{},[this]{ markFiles(false,true); });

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
    auto toggleBar=[this,toolbars](QString key,QString title,bool fallback){
        auto *action=toolbars->addAction(title);action->setObjectName(key);action->setCheckable(true);
        action->setChecked(Settings::instance().toolbar(key,fallback));
        connect(action,&QAction::toggled,this,[this,key](bool on){
            Settings::instance().setToolbar(key,on);applyToolbar();
        });
    };
    toggleBar("barStandard",tr("Standard Toolbar"),true);
    toggleBar("barArchive",tr("Archive Toolbar"),false);
    toggleBar("barLarge",tr("Large Buttons"),false);
    toggleBar("barText",tr("Show Buttons Text"),true);
    m_buttonMenu=toolbars->addMenu(tr("Visible buttons"));
    view->addSeparator();

    QMenu *profileMenu = view->addMenu(tr("Interface profile"));
    profileMenu->setObjectName(QStringLiteral("uiProfileMenu"));
    auto *profileGroup = new QActionGroup(this);
    for (const UiProfile profile :
         {UiProfile::Classic, UiProfile::Modern, UiProfile::Professional}) {
        QAction *action = profileMenu->addAction(profileLabel(profile));
        action->setObjectName(profileActionName(profile));
        action->setData(static_cast<int>(profile));
        action->setCheckable(true);
        action->setChecked(Settings::instance().uiProfile() == profile);
        action->setToolTip(profileDescription(profile));
        profileGroup->addAction(action);
        connect(action, &QAction::triggered, this,
                [this, profile] { applyUiProfile(profile); });
    }
    profileMenu->addSeparator();
    QAction *profileNote =
        profileMenu->addAction(tr("Changes the interface immediately and is remembered."));
    profileNote->setEnabled(false);
    view->addSeparator();

    addAction(view, tr("Open Root Folder"), QKeySequence(Qt::Key_Backslash),
              [this] { viewOpenRoot(); });
    addAction(view, tr("Up One Level"), QKeySequence(Qt::Key_Backspace),
              [this] { viewUpOneLevel(); });

    auto *recent=file->insertMenu(system->menuAction(),new QMenu(tr("Recent archives"),file))->menu();
    recent->setObjectName("recentArchives");
    auto *persist=new QAction(tr("Remember between sessions"),this);
    persist->setCheckable(true);persist->setChecked(Settings::instance().rememberArchives());
    connect(persist,&QAction::toggled,this,[](bool on){Settings::instance().setRememberArchives(on);});
    auto *forget=new QAction(tr("Clear archive history"),this);forget->setObjectName("clearArchives");
    connect(forget,&QAction::triggered,this,[]{Settings::instance().clearArchives();});
    connect(recent,&QMenu::aboutToShow,this,[this,recent,persist,forget]{
        recent->clear();auto archives=Settings::instance().recentArchives();
        for(const auto &path:archives){
            auto *action=recent->addAction(QString(path).replace('&',"&&"));action->setData(path);
            connect(action,&QAction::triggered,this,[this,path]{
                if(QFileInfo(path).isFile())startJob({{"op","list"},{"paths",QJsonArray{path}}},activePanel());
                else statusBar()->showMessage(tr("Path not found: %1").arg(path));
            });
        }
        if(archives.isEmpty())recent->addAction(tr("(empty)"))->setEnabled(false);
        recent->addSeparator();recent->addAction(persist);recent->addAction(forget);
    });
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
    addAction(tools,tr("Search in archive…"),QKeySequence::Find,[this]{findInArchive();})->setObjectName("findInArchive");
    addAction(tools,tr("Recover ZIP to a copy…"),QKeySequence(),[this]{recoverZipCopy();})->setObjectName("recoverZip");
    addAction(tools,tr("Save with a different volume size…"),{},[this]{archiveAction(activePanel(),"revolume");})->setObjectName("splitSetCopy");
    addAction(tools,tr("Update archive from disk…"),{},[this]{archiveUpdateMode();})->setObjectName("archiveUpdateMode");
    addAction(tools,tr("Change archive password…"),QKeySequence(),[this]{
        archiveAction(activePanel(),"rekey");
    })->setObjectName("changeArchivePassword");
    addAction(tools,tr("Operations"),QKeySequence(Qt::CTRL+Qt::Key_J),[this]{m_manager->display(true);})->setObjectName("operationsAction");
    tools->addSeparator();
    addAction(tools,tr("Desktop integration…"),QKeySequence(Qt::CTRL+Qt::ALT+Qt::Key_I),
              [this]{desktopIntegration();})->setObjectName("desktopIntegration");
    addAction(tools, tr("&Options..."), QKeySequence(), [this] { toolsOptions(); })->setObjectName("optionsAction");
    addAction(tools,tr("&Benchmark"),{},[this]{toolsBenchmark();})->setObjectName("benchmarkAction");

    // --- Help ---
    QMenu *help = mb->addMenu(tr("&Help"));
    addAction(help, tr("&Contents"), QKeySequence(Qt::Key_F1), [this] { helpContents(); });
    addAction(help, tr("&About Z-ZIP..."), QKeySequence(), [this] { helpAbout(); })->setObjectName("aboutAction");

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
            [this] { toolExtractHere(); })->setObjectName("extractHere");
    addTool("edit-copy", QStyle::SP_FileIcon, tr("&Copy To..."), [this]{ transfer(false); });
    addTool("go-next", QStyle::SP_ArrowRight, tr("&Move To..."), [this]{ transfer(true); });
    addTool(QStringLiteral("edit-delete"), QStyle::SP_TrashIcon, tr("Delete"),
            [this] { fileDelete(); });
    addTool(QStringLiteral("media-playback-start"), QStyle::SP_MediaPlay, tr("Test"),
            [this] { toolTest(); })->setObjectName("checkArchive");
    addTool("view-task",QStyle::SP_ComputerIcon,tr("Operations"),[this]{m_manager->display(true);});
    m_archiveBar=addToolBar(tr("Archive Toolbar"));m_archiveBar->setObjectName("archiveToolBar");
    m_archiveBar->setMovable(false);
    auto addArchive=[&](auto icon,QString text,QString verb){
        auto *action=m_archiveBar->addAction(style()->standardIcon(icon),text);
        connect(action,&QAction::triggered,this,[this,verb]{
            auto *p=activePanel();
            if(verb=="properties"){fileProperties();return;}
            if(!p->model()->archivePath().isEmpty()){statusBar()->showMessage(tr("Select local files first."));return;}
            addFiles(p->selectedPaths(),false,verb);
        });
    };
    addArchive(QStyle::SP_DriveHDIcon,tr("Quick compress to 7z"),"add-7z");
    addArchive(QStyle::SP_DriveDVDIcon,tr("Quick compress to ZIP"),"add-zip");
    addArchive(QStyle::SP_FileDialogListView,tr("Split archive into volumes…"),"add-volume");
    addArchive(QStyle::SP_FileDialogDetailedView,tr("P&roperties"),"properties");
    for(auto *bar:{m_toolBar,m_archiveBar}){
        int index=0;
        for(auto *action:bar->actions()){
            auto key=bar->objectName()+QString::number(index++);
            auto *opt=m_buttonMenu->addAction(action->text());opt->setCheckable(true);
            opt->setChecked(Settings::instance().toolbar(key,true));action->setVisible(opt->isChecked());
            connect(opt,&QAction::toggled,this,[action,key](bool on){
                Settings::instance().setToolbar(key,on);action->setVisible(on);
            });
        }
        connect(bar,&QToolBar::visibilityChanged,this,[this,bar](bool visible){
            if(!isVisible()||isMinimized()||visible==bar->isHidden())return;
            if(auto *a=findChild<QAction*>(bar==m_toolBar?"barStandard":"barArchive"))a->setChecked(visible);
        });
    }
    applyToolbar();
}
void MainWindow::applyToolbar(){
    auto &s=Settings::instance();
    const int profileSize=Theme::toolbarIconSize(s.uiProfile());
    int size=s.toolbar("barLarge",false)?32:profileSize;
    for(auto *bar:{m_toolBar,m_archiveBar})if(bar){
        bar->setVisible(s.toolbar(bar==m_toolBar?"barStandard":"barArchive",bar==m_toolBar));
        bar->setIconSize(QSize(size,size));
        bar->setToolButtonStyle(s.toolbar("barText",true)?Qt::ToolButtonTextUnderIcon:Qt::ToolButtonIconOnly);
    }
}
void MainWindow::applyUiProfile(UiProfile profile){
    Settings &settings=Settings::instance();
    const bool changed=settings.uiProfile()!=profile;
    settings.setUiProfile(profile);
    Theme::apply(Theme::resolveDark(settings.themeMode()),profile);
    applyToolbar();
    for(const UiProfile candidate:{UiProfile::Classic,UiProfile::Modern,UiProfile::Professional})
        if(auto *action=findChild<QAction*>(profileActionName(candidate)))
            action->setChecked(candidate==profile);
    if(changed)
        statusBar()->showMessage(tr("Interface profile: %1").arg(profileLabel(profile)));
}

// ---------------------------------------------------------------------------
// File menu slots
// ---------------------------------------------------------------------------

void MainWindow::fileOpenInside(bool outer) {
    if (!activePanel()->model()->archivePath().isEmpty()) {
        auto *panel=activePanel();auto rows=panel->selectedRows();
        if(rows.size()!=1)return;
        auto e=panel->model()->entryAt(rows.first().row());
        if(e.isDir){panel->openSelected();return;}
        auto chain=panel->property("chain").toJsonArray();chain.append(e.internalPath);
        emit panel->nestedRequested(chain,{});return;
    }
    Panel *src = activePanel();
    const QModelIndexList rows = src->selectedRows();
    if (rows.isEmpty())
        return;
    const QFileInfo fi = src->model()->infoAt(rows.first().row());
    if (fi.isDir()) src->navigateTo(fi.absoluteFilePath());
    else if (fi.isFile()) startJob({{"op","list"},{"outer",outer},{"paths",QJsonArray{fi.absoluteFilePath()}}},src);
}

void MainWindow::fileOpenOutside() {
    const auto paths=activePanel()->selectedPaths();
    if(paths.size()!=1)return;
    if(QFileInfo(paths.first()).isDir()||SevenZZ::isArchivePath(paths.first()))
        QProcess::startDetached(QCoreApplication::applicationFilePath(),QStringList{"open",paths.first()});
    else openWithSystem(paths.first());
}

void MainWindow::fileRename() {
    if(activePanel()->model()->archivePath().isEmpty())activePanel()->renameSelected();
    else archiveAction(activePanel(),"rename");
}

void MainWindow::fileDelete() {
    Panel *p = activePanel();
    if (!p->model()->archivePath().isEmpty()) {
        archiveAction(p,"delete");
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
        const auto info=p->property("summary").toJsonObject();
        QDialog dlg(this);dlg.setWindowTitle(tr("Archive properties"));dlg.setMinimumWidth(565);
        auto *layout=new QFormLayout(&dlg);
        auto add=[&](const QString &title,QString value){
            auto *label=new QLabel(value.isEmpty()?QStringLiteral("—"):value,&dlg);
            label->setTextFormat(Qt::PlainText);label->setWordWrap(true);label->setMaximumWidth(490);
            label->setTextInteractionFlags(Qt::TextSelectableByMouse);layout->addRow(title,label);return label;
        };
        add(tr("Full path:"),p->archiveLabel());
        add(tr("Format:"),info["format"].toString());
        QStringList methods;
        for(auto v:info["methods"].toArray())methods<<v.toString();
        add(tr("Method:"),methods.join(", "))->setObjectName("archiveMethods");
        if(!info.isEmpty()){
            auto size=info["size"].toVariant().toLongLong(),packed=info["packed"].toVariant().toLongLong();
            add(tr("Files / folders:"),QString("%1 / %2").arg(info["files"].toInt()).arg(info["folders"].toInt()));
            add(tr("Packed size:"),humanSize(packed));if(size>=0)add(tr("Unpacked size:"),humanSize(size));
            if(size>0)add(tr("Packed / original:"),QLocale().toString(100.0*packed/size,'f',1)+" %");
            add(tr("Encrypted files:"),QString::number(info["encrypted"].toInt()));
            add(tr("Volumes:"),QString::number(info["volumes"].toInt()));
        }
        auto *buttons=new QDialogButtonBox(QDialogButtonBox::Ok,&dlg);layout->addRow(buttons);
        connect(buttons,&QDialogButtonBox::accepted,&dlg,&QDialog::accept);dlg.exec();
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
    auto *location=new QLabel(fi.absoluteFilePath(),&dialog);location->setTextFormat(Qt::PlainText);
    layout->addRow(tr("Full path:"),location);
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
        archiveAction(p,"mkdir");
        return;
    }
    bool ok = false;
    QString name = QInputDialog::getText(this, tr("Create Folder"), tr("Folder name:"),
                                         QLineEdit::Normal, tr("New Folder"), &ok);
    name = name.trimmed();
    if (!ok || name.isEmpty())
        return;
    if (!validLeaf(name)) {
        QMessageBox::warning(this, tr("Z-ZIP"), tr("Invalid name"));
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
        archiveAction(p,"create");
        return;
    }
    bool ok = false;
    QString name = QInputDialog::getText(this, tr("Create File"), tr("File name:"),
                                         QLineEdit::Normal, tr("New File"), &ok);
    name = name.trimmed();
    if (!ok || name.isEmpty())
        return;
    if (!validLeaf(name)) {
        QMessageBox::warning(this, tr("Z-ZIP"), tr("Invalid name"));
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
    for (Panel *p : {m_left, m_right}) {
        if(p->model()->archivePath().isEmpty())p->model()->refresh();
        else startJob({{"op","list"},{"paths",QJsonArray{p->model()->archivePath()}},
                       {"chain",p->property("chain").toJsonArray()},{"outer",p->property("outer").toBool()},
                       {"prefix",p->model()->prefix()}},p);
    }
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
    if (m_jobs||!m_pending.isEmpty()) {m_manager->display(true);return;}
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

    auto *integration=new QPushButton(tr("Desktop integration…"),general);
    connect(integration,&QPushButton::clicked,&dialog,[this]{desktopIntegration();});
    gform->addRow(integration);
    outer->addWidget(general);

    auto *appearance = new QGroupBox(tr("Appearance"), &dialog);
    auto *form = new QFormLayout(appearance);

    auto *profileCombo = new QComboBox(appearance);
    profileCombo->setObjectName(QStringLiteral("uiProfileCombo"));
    for (const UiProfile profile :
         {UiProfile::Classic, UiProfile::Modern, UiProfile::Professional}) {
        profileCombo->addItem(profileLabel(profile), static_cast<int>(profile));
        profileCombo->setItemData(profileCombo->count() - 1, profileDescription(profile),
                                  Qt::ToolTipRole);
    }
    profileCombo->setCurrentIndex(
        qMax(0, profileCombo->findData(static_cast<int>(Settings::instance().uiProfile()))));
    profileCombo->setToolTip(tr("Changes the interface immediately and is remembered."));
    form->addRow(tr("Interface profile:"), profileCombo);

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
    auto *guard=new QGroupBox(tr("Extraction and testing limits"),&dialog);
    auto *guardLayout=new QFormLayout(guard);
    const auto limits=Settings::instance().limits();
    auto spin=[&](QString key,QString label,int low,int high,int step){
        auto *box=new QSpinBox(guard);box->setObjectName(key);box->setRange(low,high);
        box->setSingleStep(step);box->setValue(limits[key].toInt());guardLayout->addRow(label,box);return box;
    };
    auto *limitGiB=spin("allowGiB",tr("Unpacked data (GiB):"),1,256,1);
    auto *limitCount=spin("allowEntries",tr("Files and folders:"),1000,200000,1000);
    auto *reserve=spin("reserveMiB",tr("Free space reserve (MiB):"),64,4096,64);
    auto *defaults=new QPushButton(tr("Restore safe defaults"),guard);defaults->setAutoDefault(false);
    connect(defaults,&QPushButton::clicked,&dialog,[=]{limitGiB->setValue(16);limitCount->setValue(50000);reserve->setValue(64);});
    auto *hint=new QLabel(tr("Raise limits only for trusted archives. Editing, preview and drag-and-drop have separate limits."),guard);
    hint->setWordWrap(true);hint->setMinimumHeight(4*hint->fontMetrics().lineSpacing());
    guardLayout->addRow(hint);guardLayout->addRow(defaults);
    outer->addWidget(guard);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    outer->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    if (dialog.exec() != QDialog::Accepted)
        return;

    Settings &settings = Settings::instance();
    const int oldScale = settings.uiScalePercent();
    settings.setThemeMode(static_cast<ThemeMode>(themeCombo->currentIndex()));
    settings.setUiProfile(static_cast<UiProfile>(profileCombo->currentData().toInt()));
    settings.setUiScalePercent(scaleCombo->currentData().toInt());
    settings.setFontSizePt(fontSpin->value());
    settings.setShowHiddenFiles(hiddenCheck->isChecked());
    settings.setLimits(limitGiB->value(),limitCount->value(),reserve->value());

    // Apply live.
    Theme::apply(Theme::resolveDark(settings.themeMode()), settings.uiProfile());
    applyToolbar();
    for(const UiProfile candidate:{UiProfile::Classic,UiProfile::Modern,UiProfile::Professional})
        if(auto *action=findChild<QAction*>(profileActionName(candidate)))
            action->setChecked(candidate==settings.uiProfile());
    if (settings.fontSizePt() > 0) {
        QFont font(qApp->font());
        font.setPointSizeF(double(settings.fontSizePt()));
        qApp->setFont(font);
    }
    for (Panel *p : {m_left, m_right}) {
        if(p->model()->archivePath().isEmpty())p->model()->refresh();
        else startJob({{"op","list"},{"paths",QJsonArray{p->model()->archivePath()}},
                       {"chain",p->property("chain").toJsonArray()},{"outer",p->property("outer").toBool()},
                       {"prefix",p->model()->prefix()}},p);
    }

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

void MainWindow::helpContents() {
    const auto base=QCoreApplication::applicationDirPath()+"/../share/z-zip/help-";
    QFile f(base+Sez7::I18n::language()+".txt");
    if(!f.open(QIODevice::ReadOnly)){statusBar()->showMessage(tr("Failed"));return;}
    QDialog dlg(this);dlg.setWindowTitle(tr("Z-ZIP"));dlg.resize(720,520);
    auto *layout=new QVBoxLayout(&dlg);auto *text=new QPlainTextEdit(&dlg);
    text->setReadOnly(true);text->setPlainText(QString::fromUtf8(f.readAll()));layout->addWidget(text);dlg.exec();
}

void MainWindow::helpAbout() {
    QDialog about(this);
    about.setWindowTitle(tr("About Z-ZIP"));
    about.resize(760, 540);
    auto *layout = new QVBoxLayout(&about);
    layout->setContentsMargins(22, 18, 22, 16);
    layout->setSpacing(12);
    auto *info = new QLabel(&about);
    info->setObjectName("aboutInfo");
    info->setTextFormat(Qt::RichText);
    info->setTextInteractionFlags(Qt::TextBrowserInteraction);
    info->setOpenExternalLinks(true);
    info->setWordWrap(true);
    info->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    const QString url = QStringLiteral("https://github.com/FASTCHIP/z-zip");
    QString html = QStringLiteral("<h3>Z-ZIP</h3>");
    html += tr("Version %1").arg(QStringLiteral(SEZ7_VERSION)) + QStringLiteral("<br>") +
            tr("Z-ZIP author:") + QStringLiteral(" <b>FASTCHIP</b>");
    html += QStringLiteral("<p>") +
            tr("Z-ZIP is an independent project. The name is a visual reference to 7-Zip with a similar spelling; it is not an official 7-Zip release.").toHtmlEscaped() +
            QStringLiteral("</p>");
    html += QStringLiteral("<p>GitHub: <a href=\"%1\">%1</a></p>").arg(url);
    html += QStringLiteral("<p><b>%1</b></p><ul>").arg(tr("Authors and products:"));
    const QStringList credits = {
        tr("7-Zip 26.06 — Igor Pavlov (engine, SFX, classic File Manager reference)"),
        tr("7-Zip unRAR restriction — Alexander Roshal"),
        tr("Qt 5.15.18 — The Qt Company and Qt contributors"),
        tr("Zstandard 1.6.0 — Meta, Yann Collet and contributors"),
        tr("Brotli 1.2.0 — Google"),
        tr("LZ4 1.10.0 — Yann Collet"),
        tr("Lzip 1.25 — Antonio Diaz Diaz"),
        tr("AppImage type2-runtime — AppImage project (AppImage only)"),
        tr("DejaVu Fonts — DejaVu project; Google Noto (Noto Sans CJK, Noto Color Emoji) — Google"),
        tr("Microsoft Visual C++ 2015–2022 Runtime / UCRT — Microsoft (Windows)"),
        tr("NSIS 3.10 — NSIS project (Windows installer)"),
        tr("File-manager integrations: Caja (MATE), Nemo (Linux Mint), Nautilus (GNOME), Thunar (Xfce), Dolphin/KIO (KDE)")};
    for (const QString &item : credits)
        html += QStringLiteral("<li>") + item.toHtmlEscaped() + QStringLiteral("</li>");
    html += QStringLiteral("</ul>");
    html += QStringLiteral("<p><b>%1</b></p><ul>").arg(tr("AI agents and models:"));
    const QStringList agents = {
        tr("Hermes Agent — Nous Research (development, build, tests and publication under FASTCHIP supervision)"),
        tr("GPT Astra 6.3 — OpenAI Codex (gpt-6.3-astra / gpt-6.3-astra-900k): substantial development, review and verification"),
        tr("DeepSeek V4.1 Flash — Alibaba Token Plan API (main sessions of 1.0–1.2 and subagents)"),
        tr("DeepSeek Flash — DeepSeek API (Z-ZIP 1.2.0–1.5.0 Windows integration, Explorer menu, ISO, conversion, UI profiles, fixes and publication)"),
        tr("Qwen 4 35B-A3B abliterated UD-Q4_K_XL — local BIGDOM/custom run (initial prototype and part of 1.1.0)"),
        tr("Hermes Agent subagents — parallel research and checks")};
    for (const QString &item : agents)
        html += QStringLiteral("<li>") + item.toHtmlEscaped() + QStringLiteral("</li>");
    html += QStringLiteral("</ul>");
    html += QStringLiteral("<p>") +
            tr("FASTCHIP is responsible for the project and its decisions. Full licenses and notices are available in Licenses and THIRD_PARTY_NOTICES.md.").toHtmlEscaped() +
            QStringLiteral("</p>");
    info->setText(html);
    auto *scroll = new QScrollArea(&about);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(info);
    layout->addWidget(scroll, 1);
    auto *licenses = new QPushButton(tr("Licenses"), &about);
    layout->addWidget(licenses);
    connect(licenses,&QPushButton::clicked,&about,[&]{
        QDialog dlg(&about); dlg.setWindowTitle(tr("Licenses")); dlg.resize(740,520);
        auto *v = new QVBoxLayout(&dlg); auto *text = new QPlainTextEdit(&dlg);
        text->setReadOnly(true); v->addWidget(text);
        const auto dir = QCoreApplication::applicationDirPath()+"/../share/z-zip/licenses/";
        QDirIterator it(dir,QDir::Files,QDirIterator::Subdirectories);
        while(it.hasNext()){QFile f(it.next());if(f.open(QIODevice::ReadOnly))
            text->appendPlainText(f.fileName().mid(dir.size())+"\n"+QString::fromUtf8(f.readAll()));}
        text->moveCursor(QTextCursor::Start); dlg.exec();
    });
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
