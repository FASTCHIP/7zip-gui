#include <QElapsedTimer>
#include <QPointer>
#include <QStatusBar>
#include "i18n.h"
#include <QDialog>
#include <QCheckBox>
#include <QTabWidget>
#include <QPlainTextEdit>
#include <QComboBox>
#include <QInputDialog>
#include <QSpinBox>
#include <QMenu>
#include <QToolBar>
#include <QLineEdit>
#include <QDialogButtonBox>
#include <QSettings>
#include <QPalette>
#include <QPushButton>
#include <QMimeData>
#include <QDropEvent>
#include <QTreeView>
#include <QListView>
#include <QListWidget>
#include <QTableWidget>
#include <QProgressBar>
#include <QKeyEvent>
#include <QMessageBox>
#include <QFileDialog>
#include <QLabel>
#include <QTimer>
#include "mainwindow.h"
#include <QAction>
#include <QToolButton>
#include <cstdio>
#include "backend.h"
#include "filemodel.h"
#include "fileops.h"
#include "panel.h"
#include "settings.h"
#include "theme.h"
#include <QApplication>
#include <QTemporaryDir>
#include <QTextCursor>
#include "editorfind.h"
#include <QCryptographicHash>
#include <QDebug>

using Sez7::SevenZZ;
#define CHECK(x) do { if (!(x)) { qCritical() << __LINE__ << #x << err; return 1; } ++checks; } while (0)

int main(int argc, char **argv) {
    QTemporaryDir tmp;
    if (!tmp.isValid()) return 2;
    qputenv("XDG_CONFIG_HOME", tmp.path().toUtf8());
    QApplication app(argc, argv);
    qputenv("SEZ7_LANG","ru");Sez7::I18n::install();
    QString err;
    int checks = 0;
    QDir dir(tmp.path());
    CHECK(dir.mkdir("in") && dir.mkdir("out"));
    const QString file = dir.filePath("in/Тест * 1.txt");
    const QString archive = dir.filePath("test.7z");
    auto create = [](const QString &name, const QByteArray &data) {
        QFile f(name);
        return f.open(QIODevice::WriteOnly | QIODevice::NewOnly) && f.write(data) == data.size();
    };
    auto read = [](const QString &name) {
        QFile f(name);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    };
    CHECK(create(file, "hello") && create(dir.filePath("in/Тест x 1.txt"), "other"));
    CHECK(!validLeaf("..") && !validLeaf("a/b") && validLeaf("a b"));
    CHECK(!create(file, "bad") && read(file) == "hello");
    CHECK(SevenZZ::createArchive(archive, {file}, {}, {}, &err));
    const auto original = read(archive);
    CHECK(!SevenZZ::createArchive(archive, {file}, {}, {}, &err) && read(archive) == original);
    CHECK(SevenZZ::testArchive(archive, {}, &err));
    const auto entries = SevenZZ::list(archive, &err);
    CHECK(entries.size() == 1 && entries.first().name == QFileInfo(file).fileName());
    CHECK(SevenZZ::checksum(file, "CRC-32", &err) == "3610A686");
    CHECK(SevenZZ::checksum(file, "SHA-256", &err) == QCryptographicHash::hash("hello", QCryptographicHash::Sha256).toHex().toUpper());
    const auto out = dir.filePath("out");
    const auto result = dir.filePath("out/Тест * 1.txt");
    CHECK(SevenZZ::extract(archive, out, {}, &err) && read(result) == "hello");
    CHECK(QFile::remove(result) && create(result, "keep"));
    CHECK(!SevenZZ::extract(archive, out, {}, &err) && read(result) == "keep");
    CHECK(QFile::remove(result) && QFile::link(file, result));
    CHECK(!SevenZZ::extract(archive, out, {}, &err) && QFileInfo(result).isSymLink());
    CHECK(!SevenZZ::extract(archive, "", {}, &err));
    CHECK(!SevenZZ::testArchive(archive, [](int){return false;}, &err));
    CHECK(create(dir.filePath("bad.zip"), "not an archive"));
    err.clear();
    CHECK(SevenZZ::list(dir.filePath("bad.zip"), &err).isEmpty() && !err.isEmpty());
    CHECK(!SevenZZ::extract(dir.filePath("bad.zip"), out, {}, &err));
    CHECK(QDir(out).entryList({".z-zip-*"}, QDir::Hidden | QDir::Dirs).isEmpty());
    const QString link = dir.filePath("in/loop");
    CHECK(QFile::link(dir.filePath("in"), link));
    DirModel model;
    model.setPath(dir.filePath("in"));
    model.setRecursive(true);
    CHECK(model.rowCount() == 3);
    model.refresh(); model.refresh();
    CHECK(model.rowCount() == 3);
    QPersistentModelIndex index(model.index(1,0));
    const QString selected = model.entryAt(index.row()).fsPath;
    model.sort(DirModel::ColName, Qt::DescendingOrder);
    CHECK(index.isValid() && model.entryAt(index.row()).fsPath == selected);
    CHECK(!model.setData(index, "../moved", Qt::EditRole));
    CHECK(removeSelectedPath(link) && !QFileInfo(link).isSymLink() && read(file) == "hello");
    CHECK(create(dir.filePath("in/.hidden"), "hidden"));
    Sez7::Settings::instance().setShowHiddenFiles(true);
    model.refresh();
    CHECK(model.rowCount() == 3);
    Panel panel;
    panel.navigateTo(dir.filePath("in"));
    panel.markMatching(true,false,"*.TXT;*.zip");
    CHECK(panel.selectedRows().size()==2);
    panel.markMatching(false,false,"*x*");
    CHECK(panel.selectedRows().size()==0);
    panel.markMatching(true,false,"* 1.txt");
    CHECK(panel.selectedRows().size()==2);
    panel.deselectAllItems();
    panel.navigateTo(archive);
    panel.model()->refresh();
    panel.selectAllItems();
    CHECK(panel.selectedRows().size() == 1 && panel.selectedPaths().isEmpty());
    CHECK(!(panel.model()->flags(panel.model()->index(0,0)) & Qt::ItemIsEditable));
    qputenv("SEZ7_PATH", tmp.path().toUtf8());
    MainWindow window;
    window.show();
    app.processEvents();
    auto *right = window.rightPanel();
    right->navigateTo(archive);
    QElapsedTimer wait;
    wait.start();
    while (right->model()->archivePath().isEmpty() && wait.elapsed()<5000)
        app.processEvents(QEventLoop::AllEvents, 25);
    CHECK(right->model()->archivePath()==archive && right->model()->rowCount()==1);
    auto *opt=window.findChild<QAction*>("optionsAction");CHECK(opt);
    bool savedLimits=false;
    QTimer::singleShot(100,[&]{
        auto *d=qobject_cast<QDialog*>(app.activeModalWidget());if(!d)return;
        auto *size=d->findChild<QSpinBox*>("allowGiB");auto *count=d->findChild<QSpinBox*>("allowEntries");
        auto *reserve=d->findChild<QSpinBox*>("reserveMiB");
        if(!size||!count||!reserve){d->reject();return;}
        savedLimits=size->value()==16 && count->value()==50000 && reserve->value()==64;
        size->setValue(17);count->setValue(60000);reserve->setValue(128);
        if(qEnvironmentVariableIsSet("ABOUT_SHOT_DIR"))d->grab().save(qEnvironmentVariable("ABOUT_SHOT_DIR")+"/limits-ru.png");
        d->accept();
    });
    opt->trigger();CHECK(savedLimits);
    auto &limitsSettings=Sez7::Settings::instance();
    CHECK(limitsSettings.limits()["allowGiB"].toInt()==17 && limitsSettings.limits()["allowEntries"].toInt()==60000 && limitsSettings.limits()["reserveMiB"].toInt()==128);
    limitsSettings.setLimits(500,-1,0);
    CHECK(limitsSettings.limits()["allowGiB"].toInt()==16 && limitsSettings.limits()["allowEntries"].toInt()==50000 && limitsSettings.limits()["reserveMiB"].toInt()==64);
    limitsSettings.setLimits(16,50000,64);

    // --- UI profiles: menu selector, options dialog, persistence, restart ---
    {
        auto &profileSettings=Sez7::Settings::instance();
        const auto previousTheme=profileSettings.themeMode();
        profileSettings.setThemeMode(Sez7::ThemeMode::Light);
        Sez7::Theme::apply(false,Sez7::UiProfile::Classic);
        CHECK(profileSettings.uiProfile()==Sez7::UiProfile::Classic);
        auto *classicAction=window.findChild<QAction*>("uiProfileClassic");
        auto *modernAction=window.findChild<QAction*>("uiProfileModern");
        auto *proAction=window.findChild<QAction*>("uiProfileProfessional");
        CHECK(classicAction&&modernAction&&proAction);
        CHECK(classicAction->isChecked());
        CHECK(classicAction->toolTip().contains("PTSR"));
        CHECK(modernAction->text()==QStringLiteral("Современный"));
        CHECK(proAction->text()==QStringLiteral("Профессиональный"));
        const QString classicCss=app.styleSheet();
        const QString classicBg=app.palette().color(QPalette::Window).name();
        auto *mainBar=window.findChild<QToolBar*>("mainToolBar");CHECK(mainBar);
        CHECK(mainBar->iconSize().width()==20);
        modernAction->trigger();
        CHECK(profileSettings.uiProfile()==Sez7::UiProfile::Modern);
        CHECK(Sez7::Theme::activeProfile()==Sez7::UiProfile::Modern);
        CHECK(modernAction->isChecked()&&!classicAction->isChecked());
        CHECK(app.styleSheet()!=classicCss && app.palette().color(QPalette::Window).name()!=classicBg);
        CHECK(app.styleSheet().contains("border-radius: 8px"));
        CHECK(mainBar->iconSize().width()==24);
        {
            QSettings persisted(QSettings::IniFormat,QSettings::UserScope,"z-zip","z-zip");
            persisted.sync();
            CHECK(persisted.value("ui/profile").toString()=="modern");
        }
        // Startup applies the persisted profile without a dialog.
        Sez7::Theme::apply(false);
        CHECK(Sez7::Theme::activeProfile()==Sez7::UiProfile::Modern);
        {
            MainWindow restarted;
            CHECK(restarted.findChild<QAction*>("uiProfileModern")->isChecked());
            CHECK(restarted.findChild<QToolBar*>("mainToolBar")->iconSize().width()==24);
        }
        proAction->trigger();
        CHECK(profileSettings.uiProfile()==Sez7::UiProfile::Professional);
        CHECK(Sez7::Theme::activeProfile()==Sez7::UiProfile::Professional);
        CHECK(proAction->isChecked()&&!modernAction->isChecked());
        CHECK(mainBar->iconSize().width()==18);
        CHECK(app.styleSheet().contains("qlineargradient"));
        { QElapsedTimer settle; settle.start(); while(settle.elapsed()<1200) app.processEvents(QEventLoop::AllEvents,20); }
        bool profileDialog=false;
        QTimer::singleShot(100,[&]{
            auto *d=qobject_cast<QDialog*>(app.activeModalWidget());if(!d)return;
            auto *combo=d->findChild<QComboBox*>("uiProfileCombo");
            if(!combo){d->reject();return;}
            const int classic=combo->findData(int(Sez7::UiProfile::Classic));
            const int modern=combo->findData(int(Sez7::UiProfile::Modern));
            profileDialog=combo->count()==3 && classic>=0 && modern>=0 &&
                combo->currentData().toInt()==int(Sez7::UiProfile::Professional) &&
                combo->itemText(classic)==QStringLiteral("Классический") &&
                combo->itemText(modern)==QStringLiteral("Современный") &&
                !combo->itemData(classic,Qt::ToolTipRole).toString().isEmpty() &&
                !combo->toolTip().isEmpty();
            combo->setCurrentIndex(classic);
            d->accept();
        });
        opt->trigger();
        CHECK(profileDialog);
        CHECK(profileSettings.uiProfile()==Sez7::UiProfile::Classic);
        CHECK(Sez7::Theme::activeProfile()==Sez7::UiProfile::Classic);
        CHECK(classicAction->isChecked()&&!proAction->isChecked());
        CHECK(mainBar->iconSize().width()==20);
        CHECK(app.styleSheet()==classicCss);
        {
            QSettings persisted(QSettings::IniFormat,QSettings::UserScope,"z-zip","z-zip");
            persisted.sync();
            CHECK(persisted.value("ui/profile").toString()=="classic");
        }
        // English labels are the tr() sources.
        qputenv("SEZ7_LANG","en");Sez7::I18n::install();
        {
            MainWindow english;
            auto *enModern=english.findChild<QAction*>("uiProfileModern");
            auto *enClassic=english.findChild<QAction*>("uiProfileClassic");
            CHECK(enModern&&enClassic&&enModern->text()==QStringLiteral("Modern")&&
                  enClassic->text()==QStringLiteral("Classic"));
        }
        qputenv("SEZ7_LANG","ru");Sez7::I18n::install();
        profileSettings.setThemeMode(previousTheme);
        Sez7::Theme::apply(Sez7::Theme::resolveDark(previousTheme),Sez7::UiProfile::Classic);
    }
    wait.restart();while(wait.elapsed()<250)app.processEvents(QEventLoop::AllEvents,20);
    auto *integration=window.findChild<QAction*>("desktopIntegration");CHECK(integration);
    bool preferences=false;
    QTimer::singleShot(90,[&]{
        auto *d=qobject_cast<QDialog*>(app.activeModalWidget());if(!d)return;
        auto *quick=d->findChild<QCheckBox*>("menu-add-zip");auto *named=d->findChild<QCheckBox*>("dynamicNames");
        auto *buttons=d->findChild<QDialogButtonBox*>("integrationButtons");
        if(!quick||!named||!buttons){d->reject();return;}
        preferences=quick->isChecked()&&named->isChecked();quick->setChecked(false);
        if(qEnvironmentVariableIsSet("ABOUT_SHOT_DIR"))d->grab().save(qEnvironmentVariable("ABOUT_SHOT_DIR")+"/integration.png");
        buttons->button(QDialogButtonBox::Ok)->click();
    });
    integration->trigger();CHECK(preferences);
    QSettings menuPrefs(tmp.filePath("z-zip/menu.ini"),QSettings::IniFormat);
    CHECK(!menuPrefs.value("Menu/add-zip",true).toBool());
    QTimer::singleShot(70,[&]{
        auto *d=qobject_cast<QDialog*>(app.activeModalWidget());if(!d)return;
        auto *quick=d->findChild<QCheckBox*>("menu-add-zip");preferences=quick&&!quick->isChecked();
        if(quick)quick->setChecked(true);d->reject();
    });
    integration->trigger();menuPrefs.sync();CHECK(preferences&&!menuPrefs.value("Menu/add-zip",true).toBool());
    auto *operations=window.findChild<QAction*>("operationsAction");
    CHECK(operations);operations->trigger();app.processEvents();
    auto *manager=window.findChild<QDialog*>("operationManager");
    CHECK(manager && manager->isVisible());manager->hide();
    auto *recent=window.findChild<QMenu*>("recentArchives");
    CHECK(recent);recent->aboutToShow();
    CHECK(recent->actions().first()->data()==archive);
    auto *large=window.findChild<QAction*>("barLarge");
    auto *bar=window.findChild<QToolBar*>("mainToolBar");
    CHECK(large&&bar);large->setChecked(true);CHECK(bar->iconSize().width()==32);
    {
        MainWindow second;
        CHECK(second.findChild<QToolBar*>("mainToolBar")->iconSize().width()==32);
    }
    large->setChecked(false);
    auto *forget=window.findChild<QAction*>("clearArchives");
    CHECK(forget);forget->trigger();recent->aboutToShow();CHECK(recent->actions().first()->data()!=archive);
    window.activateWindow();app.processEvents();right->focusView();app.processEvents();
    auto *testAction=window.findChild<QAction*>("checkArchive");CHECK(testAction);
    testAction->trigger();testAction->trigger();testAction->trigger();
    CHECK(manager->property("queuedCount").toInt()==2);
    auto *cancelQueued=manager->findChild<QPushButton*>("cancelQueued");CHECK(cancelQueued);cancelQueued->click();
    CHECK(manager->property("queuedCount").toInt()==1);
    wait.restart();
    while((manager->property("queuedCount").toInt()||manager->property("activeCount").toInt())&&wait.elapsed()<5000)
        app.processEvents(QEventLoop::AllEvents,25);
    CHECK(manager->property("queuedCount").toInt()==0 && manager->property("activeCount").toInt()==0);
    manager->hide();window.activateWindow();app.processEvents();
    auto *properties=window.findChild<QAction*>("archivePropertiesAction");
    CHECK(properties);right->focusView();app.processEvents();bool propOK=false;
    QTimer::singleShot(75,[&]{
        auto *d=qobject_cast<QDialog*>(app.activeModalWidget());if(!d)return;
        auto *method=d->findChild<QLabel*>("archiveMethods");propOK=method&&!method->text().isEmpty()&&method->text()!="—";
        if(qEnvironmentVariableIsSet("ABOUT_SHOT_DIR"))d->grab().save(qEnvironmentVariable("ABOUT_SHOT_DIR")+"/properties.png");
        d->reject();
    });
    properties->trigger();CHECK(propOK);
    {
        auto *find=window.findChild<QAction*>("findInArchive");
        CHECK(find && window.findChild<QAction*>("recoverZip"));
        right->focusView();app.processEvents();find->trigger();app.processEvents();
        auto *search=window.findChild<QDialog*>("archiveSearch");CHECK(search && search->isVisible());
        auto *q=search->findChild<QLineEdit*>("searchQuery");
        auto *run=search->findChild<QPushButton*>("searchRun");
        auto *content=search->findChild<QCheckBox*>("searchContent");
        auto *list=search->findChild<QListWidget*>("searchResults");
        CHECK(q && run && list && content);
        const QString path=QFileInfo(file).fileName();
        for(int i=0;i<2;++i){
            content->setChecked(i==1);q->setText(i?"HELLO":"Тест *");
            QKeyEvent enter(QEvent::KeyPress,Qt::Key_Return,Qt::NoModifier);
            QApplication::sendEvent(q,&enter);
            CHECK(search->isVisible() && !run->isEnabled() && list->count()==0);
            wait.restart();while(!run->isEnabled() && wait.elapsed()<3500)app.processEvents(QEventLoop::AllEvents,20);
            CHECK(run->isEnabled() && list->count()==1 && list->item(0)->data(Qt::UserRole).toString()==path);
        }
        // Wildcards are names-only and mutually exclusive with the contents scan.
        auto *wild=search->findChild<QCheckBox*>("searchWildcard");
        CHECK(wild && !wild->isChecked());
        content->setChecked(false);
        CHECK(content->isEnabled() && wild->isEnabled());
        content->setChecked(true);
        CHECK(content->isEnabled() && !wild->isEnabled());
        content->click();
        CHECK(!content->isChecked() && wild->isEnabled());
        q->setText("*.txt");
        for (int mode=0;mode<2;++mode) {
            if(mode) wild->click();
            CHECK(wild->isEnabled() && wild->isChecked()==bool(mode));
            CHECK(!content->isChecked() && content->isEnabled()==!mode);
            QKeyEvent enter(QEvent::KeyPress,Qt::Key_Return,Qt::NoModifier);
            QApplication::sendEvent(q,&enter);
            CHECK(search->isVisible() && !run->isEnabled() && list->count()==0);
            wait.restart();while(!run->isEnabled() && wait.elapsed()<3500)app.processEvents(QEventLoop::AllEvents,20);
            CHECK(run->isEnabled() && list->count()==mode);
        }
        CHECK(list->item(0)->data(Qt::UserRole).toString()==path);
        if(qEnvironmentVariableIsSet("ABOUT_SHOT_DIR"))search->grab().save(qEnvironmentVariable("ABOUT_SHOT_DIR")+"/search-rc9.png");
        list->setFocus();list->setCurrentRow(0);
        QKeyEvent activate(QEvent::KeyPress,Qt::Key_Return,Qt::NoModifier);
        QApplication::sendEvent(list,&activate);app.processEvents();
        CHECK(right->selectedRows().size()==1 && right->model()->entryAt(right->selectedRows().first().row()).internalPath==path);
        CHECK(!app.activeModalWidget() && read(archive)==original);
    }
    right->focusView();right->selectAllItems();app.processEvents();
    for(int method=0;method<2;++method){
        bool viewed=false;
        QTimer poll;
        QObject::connect(&poll,&QTimer::timeout,&window,[&]{
            auto *d=qobject_cast<QDialog*>(app.activeModalWidget());
            if(!d)return;
            auto *text=d->findChild<QPlainTextEdit*>("archivePreview");
            viewed=text && text->isReadOnly() && text->toPlainText()=="hello";
            if(viewed && qEnvironmentVariableIsSet("ABOUT_SHOT_DIR"))
                d->grab().save(qEnvironmentVariable("ABOUT_SHOT_DIR")+"/preview.png");
            d->reject();
        });
        poll.start(25);
        if(method==0)right->openSelected();
        else {
            auto *action=window.findChild<QAction*>("fileViewAction");
            CHECK(action);action->trigger();
        }
        wait.restart();
        while(!viewed && wait.elapsed()<3000)app.processEvents(QEventLoop::AllEvents,25);
        CHECK(viewed && read(archive)==original && read(file)=="hello");
    }
    auto *editAction=window.findChild<QAction*>("fileEditAction");
    CHECK(editAction);
    bool saved=false;
    QTimer editorPoll;
    QObject::connect(&editorPoll,&QTimer::timeout,&window,[&]{
        auto *d=qobject_cast<QDialog*>(app.activeModalWidget());
        if(!d)return;
        auto *text=d->findChild<QPlainTextEdit*>("archiveEditor");
        auto *save=d->findChild<QPushButton*>("saveMember");
        if(!saved && text && save && !text->isReadOnly() && text->toPlainText()=="hello"){
            text->setPlainText(QString::fromUtf8("Новая строка"));
            if(qEnvironmentVariableIsSet("ABOUT_SHOT_DIR"))
                d->grab().save(qEnvironmentVariable("ABOUT_SHOT_DIR")+"/editor.png");
            saved=true;editorPoll.stop();save->click();
        }else if(!text && !d->findChild<QPlainTextEdit*>()) d->reject();
    });
    editorPoll.start(40);editAction->trigger();wait.restart();
    while((!saved||app.activeModalWidget()||read(archive)==original) && wait.elapsed()<6500)
        app.processEvents(QEventLoop::AllEvents,25);
    editorPoll.stop();
    CHECK(saved && !app.activeModalWidget() && read(archive)!=original && read(file)=="hello");
    CHECK(dir.mkdir("edited"));
    CHECK(SevenZZ::extract(archive,dir.filePath("edited"),{},&err));
    CHECK(read(dir.filePath("edited/Тест * 1.txt"))==QString::fromUtf8("Новая строка").toUtf8());
    auto waitUntil=[&](const std::function<bool()> &ok){
        wait.restart();
        while(!ok()&&wait.elapsed()<4500)app.processEvents(QEventLoop::AllEvents,25);
        return ok();
    };
    {
        CHECK(dir.mkdir("pages"));
        const auto zip=dir.filePath("pages.zip");
        bool created=true;
        for(int i=0;i<1001;++i){
            const auto path=QString("pages/запись-%1.txt").arg(i,4,10,QChar('0'));
            if(!create(dir.filePath(path),"test")){created=false;break;}
        }
        CHECK(created&&SevenZZ::createArchive(zip,{dir.filePath("pages")},"zip",{},&err));
        right->navigateTo(zip);
        CHECK(waitUntil([&]{return right->model()->archivePath()==zip;}));
        right->focusView();app.processEvents();window.findChild<QAction*>("findInArchive")->trigger();app.processEvents();
        auto *d=app.activeModalWidget();CHECK(d&&d->objectName()=="archiveSearch");
        auto *q=d->findChild<QLineEdit*>("searchQuery");
        auto *run=d->findChild<QPushButton*>("searchRun");
        auto *more=d->findChild<QPushButton*>("searchMore");
        auto *list=d->findChild<QListWidget*>("searchResults");
        CHECK(q&&run&&list&&more&&!more->isVisible());
        q->setText("запись-");run->click();CHECK(waitUntil([&]{return run->isEnabled();}));
        CHECK(list->count()==1000&&more->isVisible());
        q->setText("запись-1");CHECK(!more->isVisible()&&list->count()==0);
        q->setText("запись-");run->click();CHECK(waitUntil([&]{return run->isEnabled();}));
        CHECK(more->isVisible()&&more->isEnabled());
        if(qEnvironmentVariableIsSet("ABOUT_SHOT_DIR")){
            CHECK(d->grab().save(qEnvironmentVariable("ABOUT_SHOT_DIR")+"/pages.png"));
        }
        auto *cancelSearch=d->findChild<QPushButton*>("searchClose");CHECK(cancelSearch);
        more->click();CHECK(!more->isEnabled()&&!run->isEnabled());
        const bool canCancel=cancelSearch->text()==QStringLiteral("Отмена");
        if(canCancel)cancelSearch->click();
        CHECK(waitUntil([&]{return run->isEnabled();}));CHECK(canCancel);
        CHECK(d->isVisible()&&list->count()==0&&!more->isVisible()&&!manager->property("activeCount").toInt());
        run->click();CHECK(waitUntil([&]{return run->isEnabled();}));
        CHECK(more->isVisible()&&list->count()==1000);more->click();
        CHECK(waitUntil([&]{return run->isEnabled();}));
        CHECK(list->count()==1001&&!more->isVisible()&&list->currentRow()==1000);
        const auto last=list->currentItem()->data(Qt::UserRole).toString();
        CHECK(last.endsWith("запись-1000.txt"));
        QKeyEvent enter(QEvent::KeyPress,Qt::Key_Return,Qt::NoModifier);
        list->setFocus();QApplication::sendEvent(list,&enter);app.processEvents();
        CHECK(!app.activeModalWidget()&&right->selectedRows().size()==1&&
              right->model()->entryAt(right->selectedRows().first().row()).internalPath==last);
        right->navigateTo(archive);CHECK(waitUntil([&]{return right->model()->archivePath()==archive;}));
    }
    // --- built-in editor find / replace ---
    {
        const QString original=QString::fromUtf8("альфа\nбета\nальфа");
        const QString bomFile=dir.filePath("in/find-bom.txt");
        CHECK(create(bomFile,QByteArray("\xEF\xBB\xBF")+"альфа\r\nбета\r\nальфа"));
        const QString findArchive=dir.filePath("find.7z");
        CHECK(SevenZZ::createArchive(findArchive,{bomFile},QString(),{},&err));
        right->navigateTo(findArchive);
        CHECK(waitUntil([&]{return right->model()->archivePath()==findArchive;}));
        right->focusView();right->selectAllItems();app.processEvents();
        editAction->trigger();
        CHECK(waitUntil([&]{auto *d=app.activeModalWidget();return d&&d->findChild<QLineEdit*>("editorFindQuery");}));
        QPointer<QWidget> dialog=app.activeModalWidget();
        auto *view=dialog->findChild<QPlainTextEdit*>("archiveEditor");
        auto *bar=dialog->findChild<QWidget*>("editorFindBar");
        auto *replaceRow=dialog->findChild<QWidget*>("editorReplaceRow");
        auto *query=dialog->findChild<QLineEdit*>("editorFindQuery");
        auto *replaceEdit=dialog->findChild<QLineEdit*>("editorReplaceText");
        auto *nextButton=dialog->findChild<QPushButton*>("editorFindNext");
        auto *prevButton=dialog->findChild<QPushButton*>("editorFindPrev");
        auto *replaceOne=dialog->findChild<QPushButton*>("editorReplaceOne");
        auto *replaceAll=dialog->findChild<QPushButton*>("editorReplaceAll");
        CHECK(view&&bar&&replaceRow&&query&&replaceEdit&&nextButton&&prevButton&&replaceOne&&replaceAll);
        CHECK(view->toPlainText()==original);
        CHECK(!bar->isVisible());
        // Ctrl+F opens the query alone, Ctrl+H adds the replacement row.
        QKeyEvent findKey(QEvent::KeyPress,Qt::Key_F,Qt::ControlModifier);
        QApplication::sendEvent(view,&findKey);app.processEvents();
        CHECK(bar->isVisible() && !replaceRow->isVisible());
        QKeyEvent replaceKey(QEvent::KeyPress,Qt::Key_H,Qt::ControlModifier);
        QApplication::sendEvent(view,&replaceKey);app.processEvents();
        CHECK(bar->isVisible() && replaceRow->isVisible());
        QKeyEvent enter(QEvent::KeyPress,Qt::Key_Return,Qt::NoModifier);
        // An empty query reports the problem, does not save and does not close.
        query->setText(QString());
        QApplication::sendEvent(query,&enter);app.processEvents();
        CHECK(!dialog.isNull() && app.activeModalWidget()==dialog.data());
        CHECK(!dialog.isNull() && view->toPlainText()==original);
        CHECK(!dialog.isNull() && dialog->findChild<QPushButton*>("saveMember")->isEnabled());
        // Enter searches instead of saving.
        query->setText(QString::fromUtf8("альфа"));
        QApplication::sendEvent(query,&enter);app.processEvents();
        CHECK(!dialog.isNull() && app.activeModalWidget()==dialog.data() && view->textCursor().hasSelection() &&
              view->textCursor().selectedText()==QString::fromUtf8("альфа") &&
              view->textCursor().selectionStart()==0);
        nextButton->click();app.processEvents();
        CHECK(view->textCursor().selectionStart()==11);
        prevButton->click();app.processEvents();
        CHECK(view->textCursor().selectionStart()==0);
        // Replace all asks first: a refusal leaves the text untouched.
        replaceEdit->setText(QString::fromUtf8("дельта"));
        QTimer boxPoll;
        int answer=0;
        QObject::connect(&boxPoll,&QTimer::timeout,dialog,[&]{
            auto *box=qobject_cast<QMessageBox*>(app.activeModalWidget());
            if(!box)return;
            // The confirmation offers Yes / No only: a missing button must leave
            // the poll running instead of waiting forever in the modal loop.
            auto *button=box->button(answer?QMessageBox::Yes:QMessageBox::No);
            if(!button)button=box->button(QMessageBox::Cancel);
            if(!button)return;
            boxPoll.stop();
            button->click();
        });
        boxPoll.start(25);
        replaceAll->click();app.processEvents();
        CHECK(view->toPlainText()==original);
        // Confirmed replacement, one undo step restores the whole document.
        answer=1;boxPoll.start(25);
        replaceAll->click();app.processEvents();
        CHECK(view->toPlainText()==QString::fromUtf8("дельта\nбета\nдельта"));
        view->undo();app.processEvents();
        CHECK(view->toPlainText()==original);
        view->redo();app.processEvents();
        CHECK(view->toPlainText()==QString::fromUtf8("дельта\nбета\nдельта"));
        view->undo();app.processEvents();
        CHECK(view->toPlainText()==original);
        // Only the selected match is replaced, the next one becomes selected.
        query->setText(QString::fromUtf8("альфа"));
        replaceEdit->setText(QString::fromUtf8("гамма"));
        QApplication::sendEvent(query,&enter);app.processEvents();
        replaceOne->click();app.processEvents();
        CHECK(view->toPlainText()==QString::fromUtf8("гамма\nбета\nальфа") &&
              view->textCursor().selectionStart()==11);
        // The archive keeps the BOM and the CRLF endings of the original.
        dialog->findChild<QPushButton*>("saveMember")->click();
        CHECK(waitUntil([&]{return !app.activeModalWidget();}));
        CHECK(dir.mkdir("findout"));
        CHECK(SevenZZ::extract(findArchive,dir.filePath("findout"),{},&err));
        {
            QFile saved(dir.filePath("findout/find-bom.txt"));
            CHECK(saved.open(QIODevice::ReadOnly));
            CHECK(saved.readAll()==QByteArray("\xEF\xBB\xBF")+"гамма\r\nбета\r\nальфа");
        }
    }
    // Replacement rules shared with the editor, without the dialog.
    {
        const auto empty=EditorFind::replaceAll(QString::fromUtf8("абв"),QString(),
            QString::fromUtf8("х"),Qt::CaseSensitive,1<<20,0,false);
        CHECK(empty.status==EditorFind::Result::Invalid && empty.text==QString::fromUtf8("абв"));
        const QString big(600000,QLatin1Char('a'));
        const auto grown=EditorFind::replaceAll(big,"a","aa",Qt::CaseSensitive,1<<20,0,false);
        CHECK(grown.status==EditorFind::Result::TooLarge && grown.text.isEmpty());
        const auto grownBom=EditorFind::replaceAll(big,"a","aa",Qt::CaseSensitive,1<<20,3,true);
        CHECK(grownBom.status==EditorFind::Result::TooLarge);
        const auto same=EditorFind::replaceAll(big,"a","a",Qt::CaseSensitive,1<<20,0,false);
        CHECK(same.status==EditorFind::Result::Ok && same.matches==600000 && same.text==big);
        const auto insert=EditorFind::replaceAll(big,"a","aa",Qt::CaseSensitive,2000000,0,false);
        CHECK(insert.status==EditorFind::Result::Ok && insert.text.size()==1200000);
        const auto cyr=EditorFind::replaceAll(QString::fromUtf8("альфа альфа"),QString::fromUtf8("альфа"),
            QString::fromUtf8("бета"),Qt::CaseSensitive,1<<20,3,true);
        CHECK(cyr.status==EditorFind::Result::Ok && cyr.matches==2 && cyr.text==QString::fromUtf8("бета бета"));
        const auto none=EditorFind::replaceAll(QString::fromUtf8("альфа"),QString::fromUtf8("омега"),
            QString::fromUtf8("бета"),Qt::CaseSensitive,1<<20,0,false);
        CHECK(none.status==EditorFind::Result::NotFound && none.text==QString::fromUtf8("альфа"));
        const auto folded=EditorFind::findAll(QString::fromUtf8("Альфа альфа АЛЬФА"),QString::fromUtf8("альфа"),Qt::CaseInsensitive);
        CHECK(folded.size()==3);
    }
    const auto outer=dir.filePath("nested.zip");
    CHECK(SevenZZ::createArchive(outer, {archive}, {}, {}, &err));
    right->navigateTo(outer);
    CHECK(waitUntil([&]{return right->model()->archivePath()==outer;}));
    right->selectAllItems();right->openSelected();
    CHECK(waitUntil([&]{return right->property("chain").toJsonArray().size()==1;}));
    CHECK(right->model()->entryAt(0).name==QFileInfo(file).fileName());
    {
        auto *other=window.leftPanel();other->navigateTo(outer);
        CHECK(waitUntil([&]{return other->model()->archivePath()==outer;}));
        right->focusView();right->selectAllItems();app.processEvents();
        const auto old=read(outer);const auto oldRev=right->property("revision");
        editAction->trigger();
        CHECK(waitUntil([&]{auto *d=app.activeModalWidget();return d&&d->findChild<QPlainTextEdit*>("archiveEditor");}));
        auto *editor=app.activeModalWidget();auto *view=editor->findChild<QPlainTextEdit*>("archiveEditor");
        CHECK(view->toPlainText()=="Новая строка");view->setPlainText("Inner RC9");
        editor->findChild<QPushButton*>("saveMember")->click();
        CHECK(waitUntil([&]{return !app.activeModalWidget() && right->property("revision")!=oldRev && other->model()->archivePath()==outer && other->property("revision")==right->property("revision");}));
        CHECK(read(outer)!=old && right->property("chain").toJsonArray().size()==1 && other->property("chain").toJsonArray().isEmpty());
        CHECK(other->model()->entryAt(0).name=="test.7z" && right->model()->entryAt(0).name==QFileInfo(file).fileName());
        CHECK(dir.mkdir("rewrapped") && dir.mkdir("child"));
        CHECK(SevenZZ::extract(outer,dir.filePath("rewrapped"),{},&err));
        CHECK(SevenZZ::extract(dir.filePath("rewrapped/test.7z"),dir.filePath("child"),{},&err));
        CHECK(read(dir.filePath("child/Тест * 1.txt"))=="Inner RC9");
    }
    // A chain whose layers carry different passwords: the update dialog asks once
    // per level, a wrong inner key changes nothing, and each layer is rewrapped
    // with its own key.
    {
        auto engine=[](const QStringList &args,const QByteArray &password){
            QProcess proc;
            proc.start(QCoreApplication::applicationDirPath()+"/7zz",args);
            if(!proc.waitForStarted(3000))return false;
            proc.write(password+"\n");proc.closeWriteChannel();
            return proc.waitForFinished(30000)&&proc.exitCode()==0;
        };
        auto *chainPanel=window.leftPanel();
        wait.restart();while((manager->property("queuedCount").toInt()||manager->property("activeCount").toInt())&&wait.elapsed()<5000)app.processEvents(QEventLoop::AllEvents,20);
        CHECK(dir.mkdir("layers"));
        const auto deep=dir.filePath("layers/deep.txt");CHECK(create(deep,"inner body"));
        const auto innerZip=dir.filePath("layers/inner.zip");
        CHECK(engine({"a","-tzip","-p","-mem=AES256","-bso0","-spd","--",innerZip,deep},"inner-rc9-key"));
        const auto outerZip=dir.filePath("layers/outer.zip");
        CHECK(engine({"a","-tzip","-p","-mem=AES256","-bso0","-spd","--",outerZip,innerZip},"outer-rc9-key"));
        // The outer key is needed only to unpack the member that layer holds, the
        // inner key only to read the archive inside it: a chain asks per level.
        bool readLevels=false;
        QTimer outerPrompt;outerPrompt.setInterval(40);
        QObject::connect(&outerPrompt,&QTimer::timeout,[&]{
            auto *dialog=qobject_cast<QDialog*>(app.activeModalWidget());
            if(!dialog)return;
            auto *first=dialog->findChild<QLineEdit*>("levelPassword0");
            auto *last=dialog->findChild<QLineEdit*>("levelPassword1");
            if(!first||!last)return;
            readLevels=first->echoMode()==QLineEdit::Password&&last->echoMode()==QLineEdit::Password;
            first->setText("outer-rc9-key");last->setText("inner-rc9-key");
            auto *box=dialog->findChild<QDialogButtonBox*>();
            if(box)box->button(QDialogButtonBox::Ok)->click();
        });
        outerPrompt.start();
        chainPanel->navigateTo(outerZip);chainPanel->focusView();
        CHECK(waitUntil([&]{return chainPanel->model()->archivePath()==outerZip&&chainPanel->model()->rowCount()==1;}));
        chainPanel->selectAllItems();chainPanel->openSelected();
        CHECK(waitUntil([&]{return chainPanel->property("chain").toJsonArray().size()==1;}));
        outerPrompt.stop();
        CHECK(readLevels);
        CHECK(chainPanel->property("encrypted").toBool()&&chainPanel->model()->entryAt(0).name=="deep.txt");
        // Reading the innermost member is the same story: the preview asks per
        // level and only the inner key opens the data behind the plain listing.
        bool previewed=false;
        QTimer preview;preview.setInterval(30);
        QObject::connect(&preview,&QTimer::timeout,[&]{
            auto *dialog=qobject_cast<QDialog*>(app.activeModalWidget());
            if(!dialog)return;
            auto *first=dialog->findChild<QLineEdit*>("levelPassword0");
            if(first){
                auto *last=dialog->findChild<QLineEdit*>("levelPassword1");
                if(!last)return;
                first->setText("outer-rc9-key");last->setText("inner-rc9-key");
                auto *box=dialog->findChild<QDialogButtonBox*>();
                if(box)box->button(QDialogButtonBox::Ok)->click();
                return;
            }
            auto *text=dialog->findChild<QPlainTextEdit*>("archivePreview");
            if(text){previewed=text->toPlainText()=="inner body";dialog->reject();}
        });
        preview.start();
        chainPanel->focusView();chainPanel->selectAllItems();chainPanel->openSelected();
        wait.restart();while(!previewed&&wait.elapsed()<8000)app.processEvents(QEventLoop::AllEvents,25);
        preview.stop();
        CHECK(previewed);
        QAction *createFile=nullptr;
        for(QAction *action:window.findChildren<QAction*>())
            if(action->shortcut()==QKeySequence(Qt::SHIFT+Qt::Key_F4))createFile=action;
        CHECK(createFile);
        // One driver answers the file-name prompt, the per-level dialog and a notice.
        QString innerKey="wrong-inner-rc9";
        bool perLevel=false,mirrored=false,emptyRefused=false,noticed=false;
        QTimer drive;drive.setInterval(40);
        QObject::connect(&drive,&QTimer::timeout,[&]{
            QWidget *modal=app.activeModalWidget();if(!modal)return;
            if(auto *input=qobject_cast<QInputDialog*>(modal)){
                auto *field=input->findChild<QLineEdit*>();
                if(!field||field->echoMode()==QLineEdit::Password)return;
                field->setText("added.txt");input->accept();return;
            }
            if(auto *dialog=qobject_cast<QDialog*>(modal)){
                auto *first=dialog->findChild<QLineEdit*>("levelPassword0");
                auto *last=dialog->findChild<QLineEdit*>("levelPassword1");
                if(first&&last){
                    auto *box=dialog->findChild<QDialogButtonBox*>();
                    auto *ok=box?box->button(QDialogButtonBox::Ok):nullptr;
                    auto *same=dialog->findChild<QCheckBox*>("sameLevelPassword");
                    if(!ok||!same){dialog->reject();return;}
                    perLevel=first->echoMode()==QLineEdit::Password&&last->echoMode()==QLineEdit::Password;
                    emptyRefused=!ok->isEnabled();
                    first->setText("outer-rc9-key");
                    same->setChecked(true);
                    mirrored=last->text()=="outer-rc9-key"&&!last->isEnabled();
                    same->setChecked(false);
                    last->setText(innerKey);
                    // Screenshot evidence for the private X11 run, never for a package.
                    if(qEnvironmentVariableIsSet("ABOUT_SHOT_DIR")){
                        const auto shot=qEnvironmentVariable("ABOUT_SHOT_DIR")+"/nested-passwords.png";
                        if(!QFileInfo::exists(shot))dialog->grab().save(shot);
                    }
                    ok->click();return;
                }
                if(auto *message=qobject_cast<QMessageBox*>(dialog)){noticed=true;message->accept();return;}
            }
        });
        wait.restart();while((manager->property("queuedCount").toInt()||manager->property("activeCount").toInt())&&wait.elapsed()<5000)app.processEvents(QEventLoop::AllEvents,20);
        const auto before=read(outerZip);const auto layerRev=chainPanel->property("revision").toString();
        window.activateWindow();chainPanel->focusView();app.processEvents();
        drive.start();createFile->trigger();
        CHECK(waitUntil([&]{return noticed||chainPanel->property("revision").toString()!=layerRev;}));
        drive.stop();
        CHECK(perLevel&&mirrored&&emptyRefused);
        CHECK(noticed&&read(outerZip)==before&&chainPanel->property("revision").toString()==layerRev);
        CHECK(chainPanel->model()->rowCount()==1);
        // The same dialog with the inner key of this very layer.
        innerKey="inner-rc9-key";noticed=false;
        window.activateWindow();chainPanel->focusView();app.processEvents();
        drive.start();createFile->trigger();
        CHECK(waitUntil([&]{return noticed||chainPanel->property("revision").toString()!=layerRev;}));
        drive.stop();
        CHECK(!noticed&&read(outerZip)!=before);
        CHECK(chainPanel->model()->rowCount()==2&&chainPanel->property("encrypted").toBool());
        bool listed=false;
        for(int row=0;row<chainPanel->model()->rowCount();++row)listed=listed||chainPanel->model()->entryAt(row).name=="added.txt";
        CHECK(listed);
        // Each layer opens with its own key only, and nothing is left behind.
        CHECK(dir.mkdir("layers/outer-out")&&dir.mkdir("layers/inner-out"));
        CHECK(engine({"x","-y","-bso0","-o"+dir.filePath("layers/outer-out"),"--",outerZip},"outer-rc9-key"));
        CHECK(!engine({"t","-bso0","--",outerZip},"inner-rc9-key"));
        const auto extractedInner=dir.filePath("layers/outer-out/inner.zip");
        CHECK(QFileInfo::exists(extractedInner)&&!engine({"t","-bso0","--",extractedInner},"outer-rc9-key"));
        CHECK(engine({"x","-y","-bso0","-o"+dir.filePath("layers/inner-out"),"--",extractedInner},"inner-rc9-key"));
        CHECK(read(dir.filePath("layers/inner-out/deep.txt"))=="inner body");
        CHECK(QFileInfo(dir.filePath("layers/inner-out/added.txt")).size()==0);
        CHECK(QDir(dir.filePath("layers")).entryList(QStringList{".7zip-layer-*"},QDir::Dirs|QDir::Hidden).isEmpty());
        // Leave the keyboard focus where the following scenarios expect it.
        chainPanel->goUp();window.activateWindow();right->focusView();app.processEvents();
    }
    right->goUp();
    CHECK(waitUntil([&]{return right->property("chain").toJsonArray().isEmpty();}));
    CHECK(right->model()->entryAt(0).name=="test.7z");
    auto drop=[&](QAbstractItemView *view,const QUrl &url){
        QMimeData mime;mime.setUrls({url});
        QDragEnterEvent enter(QPoint(4,4),Qt::CopyAction,&mime,Qt::LeftButton,Qt::NoModifier);
        QApplication::sendEvent(view->viewport(),&enter);
        if(!enter.isAccepted())return false;
        QDropEvent event(QPointF(4,4),Qt::CopyAction,&mime,Qt::LeftButton,Qt::NoModifier);
        QApplication::sendEvent(view->viewport(),&event);
        return event.isAccepted()&&event.dropAction()==Qt::CopyAction;
    };
    right->setViewMode(Panel::Details);
    auto *tree=right->findChild<QTreeView*>();
    CHECK(tree && !drop(tree,QUrl("https://example.invalid/remote")));
    CHECK(!drop(tree,QUrl("file://remote/path")));
    CHECK(drop(tree,QUrl::fromLocalFile(file)));
    CHECK(waitUntil([&]{return right->model()->rowCount()==2;}));
    CHECK(read(file)=="hello");
    CHECK(dir.mkdir("drag"));
    right->navigateTo(dir.filePath("drag"));right->setViewMode(Panel::LargeIcons);
    app.processEvents();
    QListView *list=nullptr;
    for(auto *child:right->findChildren<QListView*>())if(child->model()==right->model())list=child;
    CHECK(list && drop(list,QUrl::fromLocalFile(file)));
    CHECK(waitUntil([&]{return read(dir.filePath("drag/Тест * 1.txt"))=="hello";}));
    right->setViewMode(Panel::Details);
    right->showArchive(archive, QJsonArray{QJsonObject{{"path","dir/sub/sample.txt"},{"size",5}}});
    right->selectAllItems(); right->openSelected();
    CHECK(right->model()->prefix()=="dir/");
    right->selectAllItems(); right->openSelected();
    CHECK(right->model()->prefix()=="dir/sub/" && right->model()->entryAt(0).name=="sample.txt");
    right->goUp(); right->goUp();
    right->focusView();
    app.processEvents();
    QAction *up = nullptr, *toggle = nullptr;
    for (QAction *action : window.findChildren<QAction *>()) {
        if (action->shortcut() == QKeySequence(Qt::Key_Backspace)) up = action;
        if (action->shortcut() == QKeySequence(Qt::Key_F9)) toggle = action;
    }
    CHECK(up && toggle);
    up->trigger();
    CHECK(right->model()->archivePath().isEmpty());
    toggle->trigger();
    CHECK(right->isHidden());
    QImage raster(64,32,QImage::Format_RGB32);raster.fill(Qt::red);
    const auto rasterPath=dir.filePath("sample.png");CHECK(raster.save(rasterPath));
    const auto rasterArchive=dir.filePath("images.zip");CHECK(SevenZZ::createArchive(rasterArchive,{rasterPath},{},{},&err));
    auto *imgPanel=window.leftPanel();imgPanel->navigateTo(rasterArchive);
    CHECK(waitUntil([&]{return imgPanel->model()->archivePath()==rasterArchive;}));
    imgPanel->selectAllItems();bool imageOK=false;
    QTimer imagePoll;
    QObject::connect(&imagePoll,&QTimer::timeout,&window,[&]{
        auto *d=qobject_cast<QDialog*>(app.activeModalWidget());if(!d)return;
        auto *label=d->findChild<QLabel*>("imagePreview");if(!label)return;
        imageOK=label->pixmap(Qt::ReturnByValue).toImage().pixelColor(20,10)==QColor(Qt::red);
        if(qEnvironmentVariableIsSet("ABOUT_SHOT_DIR"))d->grab().save(qEnvironmentVariable("ABOUT_SHOT_DIR")+"/image.png");
        d->accept();
    });
    imagePoll.start(40);imgPanel->openSelected();CHECK(waitUntil([&]{return imageOK;}));imagePoll.stop();
    {
        auto *repart=window.findChild<QAction*>("splitSetCopy");CHECK(repart);
        const auto src=dir.filePath("vol.txt"),pad=dir.filePath("padding.dat"),base=dir.filePath("dataset.7z");
        CHECK(create(src,"Before")&&create(pad,QByteArray(1200000,'Z')));
        const auto seven=QCoreApplication::applicationDirPath()+"/7zz";
        CHECK(QProcess::execute(seven,{"a","-mx0","-v1m","-bso0","--",base,src,pad})==0);
        const QString first=base+".001",second=base+".002";
        const auto oldFirst=read(first),oldSecond=read(second);CHECK(oldFirst.size()==1048576&&!oldSecond.isEmpty());
        auto *active=window.leftPanel();active->navigateTo(first);
        CHECK(waitUntil([&]{return active->model()->archivePath()==first;}));
        right->navigateTo(first);CHECK(waitUntil([&]{return right->model()->archivePath()==first;}));
        active->focusView();active->deselectAllItems();active->markMatching(true,false,"vol.txt");app.processEvents();
        CHECK(active->selectedRows().size()==1);
        editAction->trigger();
        CHECK(waitUntil([&]{auto *d=app.activeModalWidget();return d&&d->findChild<QPlainTextEdit*>("archiveEditor");}));
        auto *dlg=app.activeModalWidget();auto *view=dlg->findChild<QPlainTextEdit*>("archiveEditor");
        CHECK(view->toPlainText()=="Before");view->setPlainText("After");
        auto *save=dlg->findChild<QPushButton*>("saveMember");CHECK(save);
        bool prompt=false;
        auto choose=[&](QString folder,bool accept,int mib){
            prompt=false;
            QTimer::singleShot(90,&window,[&,folder,accept,mib]{
                auto *d=qobject_cast<QDialog*>(app.activeModalWidget());if(!d)return;
                auto *name=d->findChild<QLineEdit*>("setFolder");auto *unit=d->findChild<QSpinBox*>("setVolumeMiB");
                if(!name||!unit){if(d!=dlg)d->reject();return;}
                prompt=unit->value()==0;name->setText(folder);unit->setValue(mib);
                if(qEnvironmentVariableIsSet("ABOUT_SHOT_DIR"))d->grab().save(qEnvironmentVariable("ABOUT_SHOT_DIR")+"/volumes11.png");
                if(accept)d->findChild<QPushButton*>("saveSet")->click();else d->reject();
            });
        };
        choose("cancel-set",false,0);save->click();CHECK(prompt&&save->isEnabled()&&!view->isReadOnly()&&view->toPlainText()=="After");
        CHECK(!QFileInfo::exists(dir.filePath("cancel-set"))&&read(first)==oldFirst&&read(second)==oldSecond);
        choose("changed-set",true,0);save->click();CHECK(prompt);
        const auto changed=dir.filePath("changed-set/dataset.7z.001");
        CHECK(waitUntil([&]{return !app.activeModalWidget()&&active->model()->archivePath()==changed;}));
        CHECK(right->model()->archivePath()==first&&read(first)==oldFirst&&read(second)==oldSecond);
        CHECK(active->property("revision").toString().startsWith("set1:")&&QFileInfo::exists(changed));
        CHECK(dir.mkdir("verify-set")&&QProcess::execute(seven,{"x","-bso0","-y","-o"+dir.filePath("verify-set"),"--",changed})==0);
        CHECK(read(dir.filePath("verify-set/vol.txt"))=="After" && read(dir.filePath("verify-set/padding.dat"))==read(pad));
        active->focusView();app.processEvents();choose("larger",true,2);repart->trigger();CHECK(prompt);
        const auto resized=dir.filePath("changed-set/larger/dataset.7z.001");
        CHECK(waitUntil([&]{return active->model()->archivePath()==resized;}));
        CHECK(read(resized)==read(changed)+read(dir.filePath("changed-set/dataset.7z.002")));
        CHECK(right->model()->archivePath()==first&&active->property("summary").toJsonObject()["volumes"].toInt()==1);
        CHECK(dir.entryList({".7zip-*"},QDir::AllEntries|QDir::Hidden).isEmpty());
    }
    auto *bench=window.findChild<QAction*>("benchmarkAction");
    auto *hashAction=window.findChild<QAction*>("checksumSHA-512");
    CHECK(bench && hashAction && window.findChild<QAction*>("archiveUpdateMode"));
    {
        CHECK(dir.mkdir("mirror"));const auto folder=dir.filePath("mirror");
        CHECK(create(folder+"/note.txt","before") && create(folder+"/obsolete","old"));
        const auto target=dir.filePath("sync.zip");CHECK(SevenZZ::createArchive(target,{folder},{},{},&err));
        CHECK(QFile::remove(folder+"/obsolete")&&QFile::remove(folder+"/note.txt")&&create(folder+"/note.txt","after"));
        const auto originalSync=read(target);auto *sync=window.findChild<QAction*>("archiveUpdateMode");
        imgPanel->navigateTo(target);CHECK(waitUntil([&]{return imgPanel->model()->archivePath()==target;}));
        for(int pass=0;pass<2;++pass){
            imgPanel->focusView();app.processEvents();bool confirmed=false,correct=false;int stage=0;
            QTimer prompts;
            QObject::connect(&prompts,&QTimer::timeout,&window,[&]{
                auto *d=qobject_cast<QDialog*>(app.activeModalWidget());if(!d)return;
                if(auto *mode=d->findChild<QComboBox*>("updateMode")){
                    mode->setCurrentIndex(mode->findData("sync"));stage=1;
                    if(qEnvironmentVariableIsSet("ABOUT_SHOT_DIR"))d->grab().save(qEnvironmentVariable("ABOUT_SHOT_DIR")+"/update10.png");
                    d->accept();return;
                }
                if(auto *pick=qobject_cast<QFileDialog*>(d)){
                    if(stage==1){pick->setDirectory(folder);stage=2;return;}
                    QMetaObject::invokeMethod(pick,"accept");return;
                }
                if(auto *ask=qobject_cast<QMessageBox*>(d)){
                    correct=ask->defaultButton()==ask->button(QMessageBox::No)&&ask->text().contains("mirror/obsolete");
                    confirmed=true;
                    if(qEnvironmentVariableIsSet("ABOUT_SHOT_DIR"))d->grab().save(qEnvironmentVariable("ABOUT_SHOT_DIR")+"/confirm10.png");
                    if(!correct)ask->reject();else ask->button(pass?QMessageBox::Yes:QMessageBox::No)->click();
                }
            });
            prompts.start(120);sync->trigger();
            const bool ended=waitUntil([&]{return confirmed&&!manager->property("activeCount").toInt();});prompts.stop();
            CHECK(ended&&correct&&(pass?(read(target)!=originalSync):(read(target)==originalSync)));
        }
        CHECK(dir.mkdir("resync")&&SevenZZ::extract(target,dir.filePath("resync"),{},&err));
        CHECK(read(dir.filePath("resync/mirror/note.txt"))=="after"&&!QFileInfo::exists(dir.filePath("resync/mirror/obsolete")));
        manager->hide();window.activateWindow();app.processEvents();
    }
    {
        auto *compare=window.findChild<QAction*>("compareFolders");CHECK(compare);
        auto *left=window.leftPanel();
        CHECK(dir.mkdir("left12")&&dir.mkdir("right12"));
        for(const auto side:{QString("left12"),QString("right12")}){
            CHECK(dir.mkdir(side+"/same")&&create(dir.filePath(side+"/"+side),"only"));
            CHECK(create(dir.filePath(side+"/different"),side.toUtf8()));
        }
        CHECK(dir.mkdir("left12/type")&&create(dir.filePath("right12/type"),"file"));
        left->navigateTo(dir.filePath("left12"));right->navigateTo(dir.filePath("right12"));app.processEvents();
        left->selectAllItems();right->deselectAllItems();
        right->hide();compare->trigger();CHECK(left->selectedRows().size()==4&&right->selectedRows().isEmpty());
        right->show();app.processEvents();CHECK(right->isVisible());compare->trigger();
        CHECK(left->selectedRows().size()==3&&right->selectedRows().size()==3);
        for(auto *panel:{left,right})for(const auto &row:panel->selectedRows())CHECK(panel->model()->entryAt(row.row()).name!="same");
        right->navigateTo(dir.filePath("left12"));compare->trigger();
        CHECK(left->selectedRows().isEmpty()&&right->selectedRows().isEmpty());
        auto *bytes=window.findChild<QAction*>("compareContents");CHECK(bytes);
        CHECK(dir.mkdir("left14")&&dir.mkdir("right14"));
        for(const auto side:{QString("left14"),QString("right14")}){
            auto fileIn=[&](QString name){return dir.filePath(side+"/"+name);};
            CHECK(create(fileIn("same.bin"),QByteArray(32769,'a')));
            CHECK(create(fileIn("delta.bin"),QByteArray(32768,'x')+(side=="left14"?"a":"b")));
            for(const auto &name:{QString("delta.bin"),QString("same.bin")}){
                QFile f(fileIn(name));CHECK(f.open(QIODevice::ReadWrite));
                CHECK(f.setFileTime(QDateTime::fromSecsSinceEpoch(name=="same.bin"&&side=="right14"?1700000100:1700000000),QFileDevice::FileModificationTime));
            }
        }
        left->navigateTo(dir.filePath("left14"));right->navigateTo(dir.filePath("right14"));
        app.processEvents();compare->trigger();
        for(auto *panel:{left,right}){
            CHECK(panel->selectedRows().size()==1);
            CHECK(panel->model()->entryAt(panel->selectedRows().first().row()).name=="same.bin");
        }
        bool cancelled=false;
        QTimer::singleShot(0,&window,[&]{
            auto *dialog=window.findChild<QDialog*>("contentProgress");
            if(dialog){cancelled=true;dialog->reject();}
        });
        bytes->trigger();
        CHECK(cancelled);
        for(auto *panel:{left,right}){
            CHECK(panel->selectedRows().size()==1);
            CHECK(panel->model()->entryAt(panel->selectedRows().first().row()).name=="same.bin");
        }
        bytes->trigger();
        for(auto *panel:{left,right}){
            CHECK(panel->selectedRows().size()==1);
            CHECK(panel->model()->entryAt(panel->selectedRows().first().row()).name=="delta.bin");
        }
        left->navigateTo(dir.filePath("left12"));right->navigateTo(dir.filePath("right12"));
        app.processEvents();bytes->trigger();
        CHECK(left->selectedRows().size()==3&&right->selectedRows().size()==3);
        CHECK(QFile::link(dir.filePath("left14/same.bin"),dir.filePath("right14/link")));
        left->navigateTo(dir.filePath("left14"));right->navigateTo(dir.filePath("right14"));
        app.processEvents();left->selectAllItems();right->deselectAllItems();
        window.statusBar()->clearMessage();bytes->trigger();
        CHECK(!window.statusBar()->currentMessage().isEmpty());
        CHECK(left->selectedRows().size()==2&&right->selectedRows().isEmpty());
    }
    {
        auto *left=window.leftPanel();
        const QString l=dir.filePath("treeL"),r=dir.filePath("treeR");
        const QString leaf=QStringLiteral("А/Б/план.txt");
        for(const auto &root:{l,r}){
            CHECK(dir.mkpath(root+"/А/Б"));
            CHECK(create(root+"/А/Б/same","yes"));
            CHECK(create(root+"/"+leaf,root==l?"abc":"abd"));
            QFile f(root+"/"+leaf);CHECK(f.open(QIODevice::ReadWrite));
            CHECK(f.setFileTime(QDateTime::fromSecsSinceEpoch(1700000000),QFileDevice::FileModificationTime));
        }
        CHECK(dir.mkpath(l+"/А/empty")&&create(r+"/А/right.txt","new"));
        CHECK(dir.mkpath(l+"/А/kind")&&create(r+"/А/kind","file"));
        left->navigateTo(l);right->navigateTo(r);app.processEvents();
        window.findChild<QAction*>("compareContents")->trigger();
        CHECK(left->selectedRows().isEmpty()&&right->selectedRows().isEmpty());
        auto *tree=window.findChild<QAction*>("compareTree");CHECK(tree);
        auto results=[&](){return window.findChild<QTableView*>("treeDifferences");};
        left->selectAllItems();
        QTimer::singleShot(0,&window,[&]{
            if(auto *d=window.findChild<QDialog*>("contentProgress"))d->reject();
        });
        tree->trigger();CHECK(!results()&&left->selectedRows().size()==1);
        tree->trigger();app.processEvents();auto *t=results();CHECK(t&&t->model()->rowCount()==4);
        if(qEnvironmentVariableIsSet("ABOUT_SHOT_DIR")){
            CHECK(t->window()->grab().save(qEnvironmentVariable("ABOUT_SHOT_DIR")+"/tree.png"));
        }
        QHash<QString,int> rows;
        for(int i=0;i<t->model()->rowCount();++i)rows.insert(t->model()->index(i,0).data().toString(),i);
        CHECK(rows.contains(leaf)&&rows.contains("А/empty")&&rows.contains("А/right.txt")&&rows.contains("А/kind"));
        CHECK(t->model()->index(rows[leaf],1).data().toString()==QStringLiteral("Разное содержимое"));
        CHECK(t->model()->index(rows["А/empty"],1).data().toString()==QStringLiteral("Только слева"));
        CHECK(t->model()->index(rows["А/right.txt"],1).data().toString()==QStringLiteral("Только справа"));
        CHECK(t->model()->index(rows["А/kind"],1).data().toString()==QStringLiteral("Разный тип"));
        t->doubleClicked(t->model()->index(rows["А/right.txt"],0));app.processEvents();
        QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
        CHECK(!results()&&right->model()->path()==r+"/А"&&left->model()->path()==l);
        CHECK(right->selectedPaths()==QStringList{r+"/А/right.txt"});
        right->navigateTo(r);app.processEvents();tree->trigger();t=results();CHECK(t);
        { QFile changed(l+"/"+leaf);CHECK(changed.open(QIODevice::Append)&&changed.write("!")==1); }
        t->doubleClicked(t->model()->index(rows[leaf],0));app.processEvents();
        QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
        CHECK(!results()&&left->model()->path()==l&&right->model()->path()==r);
        CHECK(QFile::link(r,l+"/А/Б/link"));
        left->selectAllItems();right->deselectAllItems();window.statusBar()->clearMessage();
        tree->trigger();CHECK(!results()&&!window.statusBar()->currentMessage().isEmpty());
        CHECK(left->selectedRows().size()==1&&right->selectedRows().isEmpty());
        CHECK(QFile::remove(l+"/А/Б/link"));
        QTimer::singleShot(0,&window,[&]{right->navigateTo(l);});
        tree->trigger();CHECK(!results()&&right->model()->path()==l);
        right->navigateTo(r);app.processEvents();
        const QString deny=l+"/А/empty";
        const auto previous=QFile::permissions(deny);
        CHECK(QFile::setPermissions(deny,{}));
        window.statusBar()->clearMessage();tree->trigger();
        CHECK(QFile::setPermissions(deny,previous));
        CHECK(!results()&&!window.statusBar()->currentMessage().isEmpty());
        const QString deep=l+"/А"+QString("/x").repeated(128);
        CHECK(dir.mkpath(deep));window.statusBar()->clearMessage();tree->trigger();
        CHECK(!results()&&window.statusBar()->currentMessage().contains(QStringLiteral("предел")));
        left->navigateTo(dir.filePath("left14"));right->navigateTo(dir.filePath("right14"));app.processEvents();
    }
    bool tuningChecked=false;
    QTimer::singleShot(85,[&]{
        auto *d=qobject_cast<QDialog*>(app.activeModalWidget());if(!d)return;
        auto *solid=d->findChild<QComboBox*>("solidMiB");auto *sfx=d->findChild<QComboBox*>("sfxTarget");
        auto *memory=d->findChild<QLabel*>("compressionMemory");auto *hide=d->findChild<QCheckBox*>("hideNames");
        auto *pw=d->findChild<QLineEdit*>("archivePassword");auto *dict=d->findChild<QComboBox*>("dictionaryMiB");
        auto *size=d->findChild<QSpinBox*>("volumeMiB");auto *name=d->findChild<QLineEdit*>("archiveName");
        auto *fast=d->findChild<QComboBox*>("fastBytes");
        auto *cycles=d->findChild<QComboBox*>("searchCycles");
        auto *finder=d->findChild<QComboBox*>("matchFinder");
        if(!fast||!cycles||!finder||!fast->isEnabled()||!cycles->isEnabled()||!finder->isEnabled()||
           fast->findData(273)<0||cycles->findData(1000)<0||finder->findData("hc4")!=finder->count()-1||
           !solid||!sfx||!memory||!hide||!pw||!dict||!size||!name){d->reject();return;}
        dict->setCurrentText("1");auto low=memory->text();dict->setCurrentText("16");
        pw->setText("notstored-123");solid->setCurrentIndex(solid->findData(16));sfx->setCurrentIndex(sfx->findData("linux"));
                tuningChecked=!low.isEmpty()&&low!=memory->text()&&hide->isChecked()&&hide->isEnabled()&&
                    !size->isEnabled()&&name->text().endsWith(".run")&&solid->currentData()==16;
                sfx->setCurrentIndex(sfx->findData("linux-gui"));tuningChecked&=name->text().endsWith(".run");
                sfx->setCurrentIndex(sfx->findData("windows"));tuningChecked&=name->text().endsWith(".exe");
                sfx->setCurrentIndex(0);tuningChecked&=name->text().endsWith(".7z");
        if(qEnvironmentVariableIsSet("ABOUT_SHOT_DIR"))d->grab().save(qEnvironmentVariable("ABOUT_SHOT_DIR")+"/compression10.png");
        d->reject();
    });
    auto *tunePanel=window.leftPanel();tunePanel->navigateTo(dir.filePath("in"));tunePanel->selectAllItems();tunePanel->focusView();app.processEvents();
    bar->actions().first()->trigger();CHECK(tuningChecked);
    bool profileOK=false;
    QTimer::singleShot(100,[&]{
        auto *dlg=qobject_cast<QDialog*>(app.activeModalWidget());if(!dlg)return;
        auto *profiles=dlg->findChild<QComboBox*>("compressionProfiles");
        auto *fmt=dlg->findChild<QComboBox*>("archiveFormat");
        auto *level=dlg->findChild<QComboBox*>("compressionLevel");
        auto *volume=dlg->findChild<QSpinBox*>("volumeMiB");
        auto *save=dlg->findChild<QPushButton*>("saveProfile");
        if(!profiles||!fmt||!level||!volume||!save){dlg->reject();return;}
        profiles->setCurrentIndex(3);fmt->setCurrentText("zip");volume->setValue(77);
        for(auto *field:dlg->findChildren<QLineEdit*>())if(field->echoMode()==QLineEdit::Password)field->setText("notstored-123");
        QTimer::singleShot(60,[]{
            auto *d=qobject_cast<QInputDialog*>(qApp->activeModalWidget());
            if(d){d->setTextValue("Архивы для почты");d->accept();}
        });
        save->click();
        const int idx=profiles->findText("Архивы для почты");
        profiles->setCurrentIndex(1);profiles->setCurrentIndex(idx);
        profileOK=idx>=4 && volume->value()==77 && fmt->currentText()=="zip" && level->currentIndex()==9;
        if(qEnvironmentVariableIsSet("ABOUT_SHOT_DIR"))dlg->grab().save(qEnvironmentVariable("ABOUT_SHOT_DIR")+"/profiles.png");
        dlg->reject();
    });
    auto *left=window.leftPanel();left->navigateTo(dir.filePath("in"));left->selectAllItems();left->focusView();app.processEvents();
    CHECK(window.findChild<QToolButton*>("browseFolder")!=nullptr);
    CHECK(left->pathChoices().contains(QDir::cleanPath(QDir::homePath())));
    bar->actions().first()->trigger();CHECK(profileOK);
    bool isoOK=false;
    QTimer::singleShot(100,[&]{
        auto *dlg=qobject_cast<QDialog*>(app.activeModalWidget());if(!dlg)return;
        auto *fmt=dlg->findChild<QComboBox*>("archiveFormat");auto *name=dlg->findChild<QLineEdit*>("archiveName");
        auto *level=dlg->findChild<QComboBox*>("compressionLevel");auto *pw=dlg->findChild<QLineEdit*>("archivePassword");
        auto *vol=dlg->findChild<QSpinBox*>("volumeMiB");auto *memory=dlg->findChild<QLabel*>("compressionMemory");
        auto *isoFs=dlg->findChild<QComboBox*>("isoFilesystem");auto *isoBoot=dlg->findChild<QLineEdit*>("isoBootImage");
        auto *isoPlatform=dlg->findChild<QComboBox*>("isoBootPlatform");
        isoOK=fmt&&name&&level&&pw&&vol&&memory&&isoFs&&isoBoot&&isoPlatform&&fmt->findText("iso")>=0&&fmt->currentText()=="iso"&&
              name->text().endsWith(".iso")&&!level->isEnabled()&&!pw->isEnabled()&&!vol->isEnabled()&&
              memory->text().contains("ISO 9660")&&isoFs->count()==3&&isoFs->isEnabled()&&isoBoot->isEnabled()&&isoPlatform->isEnabled();
        if(isoOK){
            isoFs->setCurrentIndex(2);
            isoOK=memory->text().contains("UDF")&&!isoBoot->isEnabled()&&!isoPlatform->isEnabled()&&isoFs->isEnabled();
            isoFs->setCurrentIndex(1);
            isoOK=isoOK&&memory->text().contains("ISO 9660")&&isoBoot->isEnabled();
            isoFs->setCurrentIndex(0);
        }
        dlg->reject();
    });
    auto *isoPanel=window.leftPanel();isoPanel->navigateTo(dir.filePath("in"));isoPanel->selectAllItems();
    isoPanel->focusView();app.processEvents();
    if(auto *isoAction=window.findChild<QAction*>("isoAction"))isoAction->trigger();
    CHECK(isoOK);
    const QString convertSource=dir.filePath("in/convert-src.zip");
    { QFile f(convertSource); CHECK(f.open(QIODevice::WriteOnly)); const QByteArray emptyZip("PK",4); CHECK(f.write(emptyZip)==4); }
    bool convertOK=false;
    QTimer::singleShot(100,[&]{
        auto *dlg=qobject_cast<QDialog*>(app.activeModalWidget());if(!dlg)return;
        auto *fmt=dlg->findChild<QComboBox*>("archiveFormat");auto *name=dlg->findChild<QLineEdit*>("archiveName");
        auto *level=dlg->findChild<QComboBox*>("compressionLevel");auto *vol=dlg->findChild<QSpinBox*>("volumeMiB");
        auto *sfx=dlg->findChild<QComboBox*>("sfxTarget");
        auto *pw=dlg->findChild<QLineEdit*>("archivePassword");
        auto *sourcePw=dlg->findChild<QLineEdit*>("sourcePassword");
        auto *show=dlg->findChild<QCheckBox*>("showPassword");
        convertOK=fmt&&name&&level&&vol&&sfx&&pw&&sourcePw&&show&&fmt->findText("iso")<0&&fmt->currentText()=="7z"&&
                  name->text().endsWith(".7z")&&level->isEnabled()&&!vol->isEnabled()&&!sfx->isEnabled()&&
                  sourcePw->echoMode()==QLineEdit::Password&&sourcePw->isEnabled()&&
                  pw->echoMode()==QLineEdit::Password&&show->isEnabled();
        sourcePw->setText("source-secret-123");pw->setText("target-secret-456");
        show->setChecked(true);
        convertOK = convertOK && sourcePw->echoMode()==QLineEdit::Normal &&
                    pw->echoMode()==QLineEdit::Normal &&
                    sourcePw->text()=="source-secret-123" && pw->text()=="target-secret-456";
        show->setChecked(false);
        convertOK = convertOK && sourcePw->echoMode()==QLineEdit::Password &&
                    sourcePw->text()=="source-secret-123";
        dlg->reject();
    });
    auto *convertPanel=window.leftPanel();convertPanel->navigateTo(dir.filePath("in"));
    convertPanel->deselectAllItems();convertPanel->markMatching(true,false,"convert-src.zip");
    convertPanel->focusView();app.processEvents();
    CHECK(convertPanel->selectedPaths().size()==1);
    if(auto *convertAction=window.findChild<QAction*>("convertAction"))convertAction->trigger();
    CHECK(convertOK);
    CHECK(QFile::remove(convertSource));
    QSettings ini(QSettings::IniFormat,QSettings::UserScope,"z-zip","z-zip");ini.sync();
    CHECK(!read(ini.fileName()).contains("notstored-123")&&!read(ini.fileName()).contains(archive.toUtf8()));
    auto &config=Sez7::Settings::instance();
    config.setCompression(false,{{"format","7z"},{"solidMiB",64},{"fastBytes",128},{"searchCycles",96},
                                 {"matchFinder","bt4"},{"hideNames",false},{"sfx","linux"},{"mode","sync"}});
    CHECK(config.compression(false)["fastBytes"].toInt()==128);
    CHECK(config.compression(false)["searchCycles"].toInt()==96);
    CHECK(config.compression(false)["matchFinder"].toString()=="bt4");
    CHECK(config.compression(false)["solidMiB"].toInt()==64 && !config.compression(false).contains("hideNames")&&
          !config.compression(false).contains("mode")&&!config.compression(false).contains("sfx"));
    config.setCompression(false,{{"format","zip"},{"level",3},{"threads",2},{"volume",11},{"password","never-persist"},{"name","secret-file"}});
    config.setCompression(true,{{"format","7z"},{"volume",123}});config.setSplitSize(321);
    CHECK(config.compression(false)["volume"].toInt()==11 && config.compression(true)["volume"].toInt()==123);
    CHECK(config.splitSize()==321 && !config.compression(false).contains("password")&&!config.compression(false).contains("name"));
    bool restored=false;
    QTimer::singleShot(75,[&]{
        auto *d=qobject_cast<QDialog*>(app.activeModalWidget());if(!d)return;
        auto *v=d->findChild<QSpinBox*>("volumeMiB");auto *fmt=d->findChild<QComboBox*>("archiveFormat");
        auto *level=d->findChild<QComboBox*>("compressionLevel");
        restored=v&&fmt&&level&&v->value()==11&&level->currentIndex()==3&&fmt->currentText()=="zip";
        d->reject();
    });
    bar->actions().first()->trigger();CHECK(restored);
    config.setRememberArchives(true);config.trackArchive(archive);ini.sync();
    CHECK(ini.value("history/paths").toStringList().first()==archive);
    config.setRememberArchives(false);ini.sync();CHECK(!ini.contains("history/paths"));
    config.clearArchives();CHECK(config.recentArchives().isEmpty());
    CHECK(!read(ini.fileName()).contains("never-persist")&&!read(ini.fileName()).contains("secret-file"));
    {
        const auto secured=tmp.filePath("secured.zip");
        auto engine=[&](QStringList args,const QByteArray &password){
            QProcess proc;
            proc.start(QCoreApplication::applicationDirPath()+"/7zz",args);
            if(!proc.waitForStarted(2000))return false;
            proc.write(password+"\n");proc.closeWriteChannel();
            return proc.waitForFinished(6000)&&proc.exitCode()==0;
        };
        CHECK(engine({"a","-p","-mem=AES256","-spd","--",secured,file},"previous-rc9"));
        auto *rekey=window.findChild<QAction*>("changeArchivePassword");CHECK(rekey);
        window.activateWindow();app.processEvents();left->navigateTo(secured);left->focusView();
        wait.restart();while(left->model()->archivePath()!=secured&&wait.elapsed()<5000)app.processEvents(QEventLoop::AllEvents,20);
        CHECK(left->property("encrypted").toBool());
        auto original=read(secured);
        bool verifiedPassword=false;
        auto enterNew=[&]{
            auto *d=qobject_cast<QDialog*>(app.activeModalWidget());if(!d)return;
            auto *old=d->findChild<QLineEdit*>("currentArchivePassword");auto *fresh=d->findChild<QLineEdit*>("newArchivePassword");
            auto *confirm=d->findChild<QLineEdit*>("confirmArchivePassword");auto *buttons=d->findChild<QDialogButtonBox*>();
            if(!old||!fresh||!confirm||!buttons){d->reject();return;}
            auto *ok=buttons->button(QDialogButtonBox::Ok);
            old->setText("previous-rc9");fresh->setText("new-rc9");confirm->setText("mismatch");
            verifiedPassword=!ok->isEnabled()&&old->echoMode()==QLineEdit::Password&&fresh->echoMode()==QLineEdit::Password&&confirm->echoMode()==QLineEdit::Password;
            confirm->setText("new-rc9");verifiedPassword&=ok->isEnabled();
            if(qEnvironmentVariableIsSet("ABOUT_SHOT_DIR"))d->grab().save(qEnvironmentVariable("ABOUT_SHOT_DIR")+"/change-password.png");
            if(verifiedPassword)ok->click();else d->reject();
        };
        QTimer::singleShot(100,[&]{auto *d=qobject_cast<QDialog*>(app.activeModalWidget());if(d)d->reject();});
        rekey->trigger();CHECK(read(secured)==original);
        QTimer::singleShot(100,enterNew);rekey->trigger();CHECK(verifiedPassword);
        wait.restart();while(manager->property("activeCount").toInt()&&wait.elapsed()<8000)app.processEvents(QEventLoop::AllEvents,20);
        CHECK(read(secured)!=original&&engine({"t","--",secured},"new-rc9")&&!engine({"t","--",secured},"previous-rc9"));
        ini.sync();CHECK(!read(ini.fileName()).contains("previous-rc9")&&!read(ini.fileName()).contains("new-rc9"));
    }
    {
        left->navigateTo(dir.filePath("in"));left->focusView();app.processEvents();
        left->deselectAllItems();left->markMatching(true,false,"* 1.txt");CHECK(left->selectedRows().size()==2);
        bool hashed=false;QTimer poll;
        QObject::connect(&poll,&QTimer::timeout,&window,[&]{
            auto *d=app.activeModalWidget();if(!d)return;
            auto *table=d->findChild<QTableWidget*>("checksumTable");if(!table)return;
            hashed=table->rowCount()==2 && table->item(0,2)->text().size()==128;
            if(qEnvironmentVariableIsSet("ABOUT_SHOT_DIR"))d->grab().save(qEnvironmentVariable("ABOUT_SHOT_DIR")+"/hashes10.png");
            d->close();
        });
        poll.start(40);hashAction->trigger();CHECK(waitUntil([&]{return hashed;}));poll.stop();
        bool measured=false,configured=false;QTimer finishPoll;
        QObject::connect(&finishPoll,&QTimer::timeout,&window,[&]{
            auto *d=qobject_cast<QDialog*>(app.activeModalWidget());if(!d)return;
            auto *size=d->findChild<QComboBox*>("benchDictionary");
            if(size && !configured){
                size->setCurrentIndex(0);d->findChild<QSpinBox*>("benchThreads")->setValue(1);
                configured=true;d->accept();return;
            }
            auto *table=d->findChild<QTableWidget*>("benchmarkTable");if(!table)return;
            measured=table->rowCount()==1&&table->item(0,1)->text().toInt()>0&&d->findChildren<QProgressBar*>().size()>=2;
            if(qEnvironmentVariableIsSet("ABOUT_SHOT_DIR"))d->grab().save(qEnvironmentVariable("ABOUT_SHOT_DIR")+"/benchmark10.png");
            d->accept();
        });
        finishPoll.start(60);bench->trigger();wait.restart();
        while(!measured && wait.elapsed()<35000)app.processEvents(QEventLoop::AllEvents,40);
        finishPoll.stop();CHECK(configured&&measured);
    }
    {
        // A burst of filesystem events must not reload the model once per event:
        // the panel coalesces them into a single refresh.
        CHECK(dir.mkdir("burst"));
        const QString burst = dir.filePath("burst");
        Panel watchPanel;
        watchPanel.navigateTo(burst);
        int resets = 0;
        QObject::connect(watchPanel.model(), &QAbstractItemModel::modelReset, [&] { ++resets; });
        auto touch = [&](const QString &name) {
            QFile f(burst + "/" + name);
            if (!f.open(QIODevice::WriteOnly) || f.write("x") != 1) return false;
            f.close();
            return true;
        };
        auto spin = [&](int ms) {
            wait.restart();
            while (wait.elapsed() < ms) app.processEvents(QEventLoop::AllEvents, 10);
        };
        resets = 0;
        for (int i = 0; i < 5; ++i) { CHECK(touch(QString("a%1.txt").arg(i))); spin(40); }
        spin(1500);
        CHECK(resets == 1);
        CHECK(watchPanel.model()->rowCount() == 5);
        watchPanel.setAutoRefresh(false);
        resets = 0;
        CHECK(touch("off.txt"));
        spin(1500);
        CHECK(resets == 0);
        CHECK(watchPanel.model()->rowCount() == 5);
        watchPanel.setAutoRefresh(true);
        // Back on: the change seen while off arrives once, not silently dropped.
        CHECK(waitUntil([&] { return watchPanel.model()->rowCount() == 6; }));
        // While a job owns the panels nothing reloads; one reload follows it.
        resets = 0;
        watchPanel.setRefreshPaused(true);
        for (int i = 0; i < 5; ++i) { CHECK(touch(QString("b%1.txt").arg(i))); spin(40); }
        spin(1500);
        CHECK(resets == 0);
        CHECK(watchPanel.model()->rowCount() == 6);
        watchPanel.setRefreshPaused(false);
        CHECK(waitUntil([&] { return resets == 1; }));
        CHECK(watchPanel.model()->rowCount() == 11);
        spin(800);
        CHECK(resets == 1);
    }
    for (const auto &lang : {QByteArray("ru"), QByteArray("en")}) {
        qputenv("SEZ7_LANG", lang);
        Sez7::I18n::install();
        MainWindow localized;
        auto *action = localized.findChild<QAction *>("aboutAction");
        CHECK(action);
        bool verified = false;
        QTimer::singleShot(100, [&] {
            auto *dlg = qobject_cast<QDialog *>(app.activeModalWidget());
            if (!dlg) return;
            auto *info = dlg->findChild<QLabel *>("aboutInfo");
            verified = info && info->openExternalLinks() &&
                info->text().contains("href=\"https://github.com/FASTCHIP/z-zip\"") &&
                info->text().contains("<b>FASTCHIP</b>") && info->text().contains(SEZ7_VERSION) &&
                info->text().contains(lang == "ru" ? "Автор Z-ZIP:" : "Z-ZIP author:") &&
                info->text().contains("7-Zip 26.06") && info->text().contains("Qt 5.15.18") &&
                info->text().contains("Zstandard 1.6.0") && info->text().contains("Brotli 1.2.0") &&
                info->text().contains("LZ4 1.10.0") && info->text().contains("Lzip 1.25") &&
                info->text().contains("DejaVu") && info->text().contains("Noto") &&
                info->text().contains("NSIS 3.10") &&
                info->text().contains(lang == "ru" ? "ИИ-агенты и модели:" : "AI agents and models:") &&
                info->text().contains("Hermes Agent") && info->text().contains("GPT Astra 6.3") &&
                info->text().contains("DeepSeek V4.1 Flash") &&
                info->text().contains("DeepSeek Flash") && info->text().contains("Qwen 4");
            if (qEnvironmentVariableIsSet("ABOUT_SHOT_DIR"))
                dlg->grab().save(qEnvironmentVariable("ABOUT_SHOT_DIR") + "/about-" + lang + ".png");
            dlg->accept();
        });
        action->trigger();
        CHECK(verified);
    }
    fprintf(stdout, "%d checks passed\n", checks);
}
