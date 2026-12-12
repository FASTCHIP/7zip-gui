#include <QElapsedTimer>
#include "i18n.h"
#include <QDialog>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QMimeData>
#include <QDropEvent>
#include <QTreeView>
#include <QListView>
#include <QLabel>
#include <QTimer>
#include "mainwindow.h"
#include <QAction>
#include <cstdio>
#include "backend.h"
#include "filemodel.h"
#include "fileops.h"
#include "panel.h"
#include "settings.h"
#include <QApplication>
#include <QTemporaryDir>
#include <QCryptographicHash>
#include <QDebug>

using Sez7::SevenZZ;
#define CHECK(x) do { if (!(x)) { qCritical() << __LINE__ << #x << err; return 1; } ++checks; } while (0)

int main(int argc, char **argv) {
    QTemporaryDir tmp;
    if (!tmp.isValid()) return 2;
    qputenv("XDG_CONFIG_HOME", tmp.path().toUtf8());
    QApplication app(argc, argv);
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
    CHECK(QDir(out).entryList({".7zip-gui-*"}, QDir::Hidden | QDir::Dirs).isEmpty());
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
    const auto outer=dir.filePath("nested.zip");
    CHECK(SevenZZ::createArchive(outer, {archive}, {}, {}, &err));
    right->navigateTo(outer);
    CHECK(waitUntil([&]{return right->model()->archivePath()==outer;}));
    right->selectAllItems();right->openSelected();
    CHECK(waitUntil([&]{return right->property("chain").toJsonArray().size()==1;}));
    CHECK(right->model()->entryAt(0).name==QFileInfo(file).fileName());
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
                info->text().contains("href=\"https://github.com/FASTCHIP/7zip-gui\"") &&
                info->text().contains("<b>FASTCHIP</b>") && info->text().contains(SEZ7_VERSION) &&
                info->text().contains(lang == "ru" ? "Автор 7zip-gui:" : "7zip-gui author:");
            if (qEnvironmentVariableIsSet("ABOUT_SHOT_DIR"))
                dlg->grab().save(qEnvironmentVariable("ABOUT_SHOT_DIR") + "/about-" + lang + ".png");
            dlg->accept();
        });
        action->trigger();
        CHECK(verified);
    }
    fprintf(stdout, "%d checks passed\n", checks);
}
