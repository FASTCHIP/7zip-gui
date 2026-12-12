#include "mainwindow.h"
#include "backend.h"
#include "filemodel.h"
#include "fileops.h"
#include "panel.h"
#include "progressdlg.h"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QSpinBox>
#include <QThread>
#include <QCloseEvent>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QStatusBar>
#include <QTimer>
#include <memory>
#include <sys/xattr.h>
#include <unistd.h>
#include <fcntl.h>
#include <cerrno>
#include <QPlainTextEdit>

namespace {
QString worker() { return QCoreApplication::applicationDirPath()+"/worker"; }
void notice(QWidget *parent, const QString &text, bool warning = true) {
    QMessageBox box(warning ? QMessageBox::Warning : QMessageBox::Information,
                    "7-Zip", text, QMessageBox::Ok, parent);
    box.setTextFormat(Qt::PlainText);
    box.exec();
}
QByteArray line(const QJsonObject &obj) {
    return QJsonDocument(obj).toJson(QJsonDocument::Compact) + '\n';
}
}

void MainWindow::closeEvent(QCloseEvent *event) {
    if (m_jobs) {
        event->ignore();
        for (auto *dlg : findChildren<ProgressDlg *>()) dlg->raise();
        statusBar()->showMessage(tr("Wait for the operation or cancel it first."));
        return;
    }
    QMainWindow::closeEvent(event);
}

void MainWindow::previewMember(Panel *panel,const QString &member) {
    const auto archive=panel->model()->archivePath();
    if(archive.isEmpty()||member.isEmpty())return;
    startJob({{"op","preview"},{"paths",QJsonArray{archive}},{"members",QJsonArray{member}},
              {"outer",panel->property("outer").toBool()}});
}

static QString previewText(const QByteArray &bytes) {
    const QString text=QString::fromUtf8(bytes);
    if(!bytes.contains('\0') && text.toUtf8()==bytes)return text;
    QString hex;
    const int shown=qMin(65536,bytes.size());
    for(int i=0;i<shown;i+=16)
        hex+=QString("%1  %2\n").arg(i,8,16,QChar('0')).arg(QString::fromLatin1(bytes.mid(i,16).toHex(' ')));
    if(bytes.size()>shown)hex+=QObject::tr("Only the first 64 KiB are shown.");
    return hex;
}

void MainWindow::startJob(QJsonObject req, Panel *target, bool cli) {
    const auto op = req["op"].toString();
    if (m_jobs && op!="list") { statusBar()->showMessage(tr("Working...")); return; }
    const auto paths = req["paths"].toArray();
    const QString file = paths.at(0).toString();
    const QString title = op=="preview" ? tr("Preview") : op=="split" ? tr("&Split file...") : op=="combine" ? tr("Com&bine files...") :
        op=="compare" ? tr("Di&ff") : op=="add" ? tr("Creating archive") : op=="extract" ? tr("Extracting") :
        op=="move" ? tr("Move To") : op=="copy" ? tr("Copy To") : op=="list" ? tr("Open") :
        op=="hash" ? tr("Checksum") : op=="benchmark" ? tr("Benchmark") : tr("Testing archive");
    if (target) target->setProperty("pending", file);
    auto *proc = new QProcess(this);
    auto *dlg = new ProgressDlg(title,this);
    dlg->setModal(false);
    dlg->setProgress(-1);
    dlg->setLabel(title+" — "+QFileInfo(file).fileName());
    ++m_jobs;
    auto *watch = new QTimer(proc);
    connect(watch,&QTimer::timeout,proc,[proc,dlg,watch]{
        if (dlg->isCancelled()) { watch->stop(); proc->terminate(); }
    });
    watch->start(100);
    QTimer::singleShot(240,dlg,[dlg,proc]{ if (proc->state()!=QProcess::NotRunning) dlg->show(); });
    auto result = std::make_shared<QJsonObject>();
    auto drain = [this,proc,dlg,result]{
        while (proc->canReadLine()) {
            const auto obj = QJsonDocument::fromJson(proc->readLine()).object();
            if (obj.contains("progress")) dlg->setProgress(obj["progress"].toInt());
            else if (obj.contains("conflict")) {
                QMessageBox box(QMessageBox::Question,tr("Name conflict"),
                    tr("File already exists: %1").arg(obj["conflict"].toString()),QMessageBox::Cancel,dlg);
                box.setTextFormat(Qt::PlainText);
                auto *replace = box.addButton(tr("Replace"),QMessageBox::DestructiveRole);
                auto *skip = box.addButton(tr("Skip"),QMessageBox::AcceptRole);
                auto *rename = box.addButton(tr("Auto-rename"),QMessageBox::ActionRole);
                box.setDefaultButton(skip);
                auto *all = new QCheckBox(tr("Apply to all"),&box);
                box.setCheckBox(all);
                box.exec();
                const auto clicked = box.clickedButton();
                const QString answer = clicked==replace ? "replace" : clicked==skip ? "skip" : clicked==rename ? "rename" : "cancel";
                proc->write(line({{"action",answer},{"all",all->isChecked()}}));
            } else *result = obj;
        }
    };
    connect(proc,&QProcess::readyReadStandardOutput,this,drain);
    const bool tried = !req.value("password").toString().isEmpty();
    QByteArray payload = line(req);
    req.remove("password");
    auto finish = [=](int code) {
        if (proc->property("finishedOnce").toBool()) return;
        proc->setProperty("finishedOnce",true);
        watch->stop();
        drain();
        dlg->hide();
        const bool cancelled = dlg->isCancelled();
        dlg->deleteLater(); proc->deleteLater();
        const QString error = result->value("error").toString();
        const bool ok = code==0 && result->value("done").toBool();
        if (!ok && error=="password" && !tried && !cancelled &&
            (op=="test" || op=="list" || op=="extract" || op=="preview")) {
            bool accepted = false;
            const auto password = QInputDialog::getText(this, "7-Zip",
                tr("Encrypted archive. Enter the password:"),QLineEdit::Password,{},&accepted);
            if (accepted && !password.isEmpty()) {
                QJsonObject retry = req;
                retry["password"] = password;
                --m_jobs;
                startJob(retry,target,cli);
                return;
            }
        } else if (!ok && error!="cancel" && !cancelled) {
            const QHash<QString,QString> messages = {
                {"sequence",tr("Missing or inconsistent parts.")},{"occupied",tr("Output already exists. Choose another folder.")},
                {"firstPart",tr("Select the first part (.001).")},
                {"limit",op=="preview"?tr("Preview limit: 1 MiB. Extract the file to open it."):tr("Extraction limit exceeded or insufficient free space.")},
                {"backend",tr("Cannot read the archive. Check its integrity, volumes and password.")},
                {"listing",tr("Cannot list archive")}, {"special",tr("Unsupported archive entry")},
                {"path",tr("Invalid destination")}, {"format",tr("Invalid format or options")},{"single",tr("Select one file or use a TAR format.")},
                {"cross",tr("Use Copy for different filesystems.")},
                {"replace",tr("Cannot replace a directory, link or source file.")},
                {"changed",tr("Source changed during operation.")},
                {"size",tr("Unpacked size mismatch.")}, {"encryption",tr("Encryption verification failed.")}
            };
            notice(this,messages.value(error,tr("Failed")+": "+error+" "+result->value("detail").toString()));
        } else if (ok) {
            if (target && target->property("pending").toString()==file) {
                target->setProperty("outer",req["outer"].toBool());
                target->showArchive(file,result->value("items").toArray());
            }
            if (op=="test") notice(this,tr("OK: %1").arg(QFileInfo(file).fileName()),false);
            if(op=="preview"){
                const auto bytes=QByteArray::fromBase64(result->take("preview").toString().toLatin1());
                QDialog dlg(this);dlg.resize(800,560);
                dlg.setWindowTitle(tr("Preview")+" — "+req["members"].toArray().at(0).toString());
                auto *layout=new QVBoxLayout(&dlg);
                auto *view=new QPlainTextEdit(&dlg);
                view->setObjectName("archivePreview");view->setReadOnly(true);
                view->setLineWrapMode(QPlainTextEdit::NoWrap);
                view->setPlainText(previewText(bytes));
                layout->addWidget(view);dlg.exec();
            } else if(op=="parser"){
                QDialog dlg(this);dlg.setWindowTitle(tr("Open Inside #"));dlg.resize(720,520);
                auto *layout=new QVBoxLayout(&dlg);auto *view=new QPlainTextEdit(&dlg);view->setReadOnly(true);
                view->setPlainText(result->value("text").toString());layout->addWidget(view);dlg.exec();
            } else if (result->contains("text")) notice(this,result->value("text").toString(),false);
            if(op=="compare"){
                auto offset=result->value("offset").toString();
                notice(this,offset=="-1"?tr("Files are identical."):tr("First differing byte (offset): %1").arg(offset),false);
            }
            if (op=="split" || op=="combine" || op=="add" || op=="extract" || op=="copy" || op=="move") {
                for (Panel *p : {m_left,m_right})
                    if (p->model()->archivePath().isEmpty()) p->model()->refresh();
                const int skipped = result->value("skipped").toInt();
                if (skipped) notice(this,tr("Skipped: %1").arg(skipped),false);
            }
        }
        --m_jobs;
        statusBar()->showMessage(ok ? tr("Ready") : tr("Operation not completed"));
        if (cli) qApp->exit(ok ? 0 : 1);
    };
    connect(proc,QOverload<int,QProcess::ExitStatus>::of(&QProcess::finished),this,
            [finish](int rc,QProcess::ExitStatus state){ finish(state==QProcess::NormalExit ? rc : -1); });
    connect(proc,&QProcess::errorOccurred,this,[finish](QProcess::ProcessError e){
        if (e==QProcess::FailedToStart) finish(-1);
    });
    proc->start(worker(), QStringList{});
    proc->write(payload);
    payload.fill(0);
}

void MainWindow::markFiles(bool select, bool type) {
    auto *p=activePanel();
    if(type){p->markMatching(select,true);return;}
    bool ok=false;
    auto mask=QInputDialog::getText(this,select?tr("Select..."):tr("Deselect..."),
        tr("File masks separated by ;"),QLineEdit::Normal,"*",&ok);
    if(ok)p->markMatching(select,false,mask);
}

void MainWindow::fileUtility(const QString &op) {
    auto *p=activePanel();auto paths=p->selectedPaths();
    if(!p->model()->archivePath().isEmpty()){notice(this,tr("Use Extract to get items out of the archive"));return;}
    if(op=="compare" && paths.size()==1){
        auto *other=p==m_left?m_right:m_left;
        if(other->isVisible() && other->selectedPaths().size()==1) paths+=other->selectedPaths();
        else {auto f=QFileDialog::getOpenFileName(this,tr("Compare with"),p->currentPath());if(f.isEmpty())return;paths<<f;}
    }
    if(paths.size()!=(op=="compare"?2:1)){notice(this,tr("Select a file"));return;}
    const auto path=paths.first();QFileInfo fi(path);
    if(fi.isSymLink() || (!fi.isFile() && op!="link")){notice(this,tr("Select a file"));return;}
    if(op=="parser"){startJob({{"op",op},{"paths",QJsonArray{path}}});return;}
    if(op=="compare"){startJob({{"op",op},{"paths",QJsonArray::fromStringList(paths)}});return;}
    if(op=="link"){
        bool ok=false;auto kind=QInputDialog::getItem(this,tr("&Link..."),tr("Link type:"),
            {tr("Symbolic link"),tr("Hard link")},0,false,&ok);if(!ok)return;
        auto dst=QFileDialog::getSaveFileName(this,tr("&Link..."),path+".link",{},nullptr,QFileDialog::DontConfirmOverwrite);
        if(dst.isEmpty())return;
        int rc=kind==tr("Hard link") ? ::link(path.toUtf8(),dst.toUtf8()) : ::symlink(path.toUtf8(),dst.toUtf8());
        if(rc)notice(this,tr("Cannot create link. Check the name and filesystem."));else p->model()->refresh();return;
    }
    if(op=="comment"||op=="attributes"){
        QFile file(path);int fd=::open(path.toUtf8(),O_RDONLY|O_NOFOLLOW|O_NONBLOCK);
        if(fd<0){notice(this,tr("Failed"));return;}
        if(!file.open(fd,QIODevice::ReadOnly,QFileDevice::AutoCloseHandle)){::close(fd);notice(this,tr("Failed"));return;}
        const char *key="user.comment";
        QByteArray data(65536,0);
        if(op=="comment"){
            auto n=fgetxattr(fd,key,data.data(),data.size());
            if(n<0 && errno!=ENODATA){notice(this,tr("Attributes unavailable"));return;}
            data.resize(n<0?0:n);if(QString::fromUtf8(data).toUtf8()!=data || data.contains('\0')){notice(this,tr("Attributes unavailable"));return;}
            bool ok=false;auto comment=QInputDialog::getMultiLineText(this,tr("Comme&nt..."),fi.fileName(),QString::fromUtf8(data),&ok).toUtf8();
            if(!ok||comment==data)return;
            if(comment.isEmpty()?fremovexattr(fd,key):fsetxattr(fd,key,comment.constData(),comment.size(),n<0?XATTR_CREATE:XATTR_REPLACE))notice(this,tr("Attributes unavailable"));
        }else{
            auto n=flistxattr(fd,data.data(),data.size());if(n<0){notice(this,tr("Attributes unavailable"));return;}
            data.resize(n);QStringList lines;
            for(const auto &k:data.split('\0')) if(k.startsWith("user.")){
                auto size=fgetxattr(fd,k.constData(),nullptr,0);if(size>=0)lines<<QString::fromUtf8(k)+QString(" — %1 B").arg(size);
            }
            notice(this,tr("Linux extended attributes (not NTFS streams)")+"\n"+lines.join('\n'),false);
        }return;
    }
    fileParts(op,path,false);
}

static QSpinBox *partSize(QFormLayout *layout,QWidget *box,bool optional,QComboBox **selector=nullptr) {
    auto *row=new QHBoxLayout;
    auto *size=new QSpinBox(box);
    size->setRange(optional?0:1,1048576);
    if(optional) size->setSpecialValueText(QObject::tr("No split"));
    size->setValue(optional?0:100);
    size->setObjectName("volumeMiB");
    auto *presets=new QComboBox(box);
    if(selector)*selector=presets;
    presets->addItem(QObject::tr("Custom"),-1);
    if(optional) presets->addItem(QObject::tr("No split"),0);
    for(int n:{1,10,50,100,200,500,700,1024,2048,4095,4096,4480,8192})
        presets->addItem(QString::number(n)+QObject::tr(" MiB"),n);
    presets->setCurrentIndex(presets->findData(size->value()));
    QObject::connect(presets,QOverload<int>::of(&QComboBox::activated),box,[=](int i){
        if(i>0)size->setValue(presets->itemData(i).toInt());
        else {size->setFocus(); size->selectAll();}
    });
    QObject::connect(size,QOverload<int>::of(&QSpinBox::valueChanged),box,[=](int n){
        presets->setCurrentIndex(qMax(0,presets->findData(n)));
    });
    row->addWidget(size);row->addWidget(presets);
    layout->addRow(selector?QObject::tr("Split into volumes (MiB):"):QObject::tr("Part size (MiB):"),row);
    return size;
}

void MainWindow::fileParts(const QString &op,const QString &path,bool cli) {
    const QFileInfo fi(path);
    auto cancel=[cli]{if(cli)qApp->exit(2);};
    if(!fi.isFile()||fi.isSymLink()){cancel();return;}
    if(op=="combine"&&!path.endsWith(".001")){
        notice(this,tr("Select the first part (.001)."));cancel();return;
    }
    qint64 bytes=0;
    if(op=="split"){
        QDialog dlg(this);dlg.setWindowTitle(tr("Split file without compression…"));
        auto *layout=new QFormLayout(&dlg);auto *size=partSize(layout,&dlg,false);
        auto *buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dlg);
        layout->addRow(buttons);
        connect(buttons,&QDialogButtonBox::accepted,&dlg,&QDialog::accept);
        connect(buttons,&QDialogButtonBox::rejected,&dlg,&QDialog::reject);
        if(!dlg.exec()){cancel();return;}
        bytes=qint64(size->value())<<20;
    }
    auto dest=QFileDialog::getExistingDirectory(this,tr("Output folder"),fi.absolutePath());
    if(dest.isEmpty()){cancel();return;}
    startJob({{"op",op},{"paths",QJsonArray{path}},{"bytes",bytes},{"dest",dest}},nullptr,cli);
}

void MainWindow::transfer(bool move) {
    auto *src = activePanel();
    auto *other = src==m_left ? m_right : m_left;
    const bool archive = !src->model()->archivePath().isEmpty();
    if (archive && move) { notice(this,tr("Use Extract to get items out of the archive")); return; }
    if (src->selectedRows().isEmpty()) { statusBar()->showMessage(tr("Select a file")); return; }
    const auto dest = QFileDialog::getExistingDirectory(this,move ? tr("Move To") : tr("Copy To"),
        other->isVisible() ? other->currentPath() : src->currentPath());
    if (dest.isEmpty()) return;
    if (archive) {
        QJsonArray members;
        for (const auto &row : src->selectedRows()) members.append(src->model()->entryAt(row.row()).internalPath);
        if (members.isEmpty()) return;
        startJob({{"op","extract"},{"paths",QJsonArray{src->model()->archivePath()}},{"outer",src->property("outer").toBool()},{"members",members},{"dest",dest}});
    } else startJob({{"op",move ? "move" : "copy"},{"paths",QJsonArray::fromStringList(src->selectedPaths())},{"dest",dest}});
}

void MainWindow::toolTest() {
    const auto current = activePanel()->model()->archivePath();
    const auto file = current.isEmpty() ? firstSelectedInfo().absoluteFilePath() : current;
    if (file.isEmpty() || !QFileInfo(file).isFile()) { statusBar()->showMessage(tr("Select a file")); return; }
    startJob({{"op","test"},{"outer",!current.isEmpty()&&activePanel()->property("outer").toBool()},{"paths",QJsonArray{file}}});
}

void MainWindow::toolExtractHere() {
    Panel *p = activePanel();
    const QString archive = p->model()->archivePath();
    const QString file = archive.isEmpty() ? firstSelectedInfo().absoluteFilePath() : archive;
    if (!QFileInfo(file).isFile()) { statusBar()->showMessage(tr("Select an archive to extract")); return; }
    QJsonArray members;
    if (!archive.isEmpty()) {
        for (const auto &row : p->selectedRows()) members.append(p->model()->entryAt(row.row()).internalPath);
        if (members.isEmpty() && !p->model()->prefix().isEmpty()) members.append(p->model()->prefix().chopped(1));
    }
    startJob({{"op","extract"},{"paths",QJsonArray{file}},{"members",members},{"outer",!archive.isEmpty()&&p->property("outer").toBool()},{"dest",p->currentPath()}});
}

void MainWindow::toolAdd() { addFiles(activePanel()->selectedPaths(),false); }

void MainWindow::addFiles(const QStringList &paths,bool cli,const QString &verb) {
    if (paths.isEmpty()) { statusBar()->showMessage(tr("Select files to add")); if(cli) qApp->exit(2); return; }
    const QFileInfo first(paths.first());
    QString stem=paths.size()>1?first.dir().dirName():(first.isDir()?first.fileName():first.completeBaseName());
    if(!validLeaf(stem))stem="archive";
    const QString dest=cli?first.absolutePath():activePanel()->currentPath();
    auto suggest=[&](const QString &ext){
        QString name=stem+"."+ext;
        for(int n=2;paths.contains(QDir(dest).filePath(name));++n)
            name=stem+QString(" (%1).").arg(n)+ext;
        return name;
    };
    if(verb=="add-7z"||verb=="add-zip"){
        QString name=suggest(verb.mid(4));
        if(validLeaf(name)){
            startJob({{"op","add"},{"paths",QJsonArray::fromStringList(paths)},
                      {"dest",dest},{"name",name},{"level",5}},nullptr,cli);
            return;
        }
    }
    bool multi=verb=="add-volume";
    QDialog box(this);box.setMinimumWidth(495);
    box.setWindowTitle(multi?tr("Split archive into volumes…"):tr("Add to archive"));
    auto *layout = new QFormLayout(&box);
    auto *name = new QLineEdit(suggest(verb=="add-zip"?"zip":"7z"),&box);
    name->selectAll();
    layout->addRow(tr("Archive name:"),name);
    auto *format = new QComboBox(&box);
    format->addItems({"7z","zip","tar","wim","gz","bz2","xz","zst","tar.gz","tar.bz2","tar.xz","tar.zst","lz4","br","lz","tar.lz4","tar.br","tar.lz"});
    if(multi)while(format->count()>2)format->removeItem(2);
    if(verb=="add-zip")format->setCurrentText("zip");
    layout->addRow(tr("Format:"),format);
    auto *level = new QComboBox(&box);
    level->addItems({tr("0 — Store"),tr("1 — Fastest"),"2",tr("3 — Fast"),"4",tr("5 — Normal"),"6",tr("7 — Maximum"),"8",tr("9 — Ultra")});
    level->setCurrentIndex(5);
    layout->addRow(tr("Compression level:"),level);
    auto *method = new QComboBox(&box);method->addItems({"LZMA2","LZMA","PPMd","BZip2"});
    layout->addRow(tr("Method:"),method);
    auto *dict = new QComboBox(&box);dict->addItems({"0","1","2","4","8","16","32","64","128","256"});
    layout->addRow(tr("Dictionary (MiB, 0 = auto):"),dict);
    auto *threads = new QSpinBox(&box);threads->setRange(1,64);threads->setValue(qBound(1,QThread::idealThreadCount(),8));
    layout->addRow(tr("Threads:"),threads);
    QComboBox *preset=nullptr;
    auto *volume=partSize(layout,&box,!multi,&preset);
    if(multi){volume->setFocus();volume->selectAll();}
    auto *pw = new QLineEdit(&box), *confirm = new QLineEdit(&box);
    for (auto *field : {pw,confirm}) { field->setEchoMode(QLineEdit::Password); field->setMaxLength(240); }
    layout->addRow(tr("AES-256 password (optional):"),pw);
    layout->addRow(tr("Confirm password:"),confirm);
    auto update = [&]{
        auto fmt=format->currentText(); bool seven=fmt=="7z", aes=seven||fmt=="zip";
        method->setEnabled(seven&&level->currentIndex());dict->setEnabled(method->isEnabled()&&method->currentText().startsWith("LZMA"));
        level->setEnabled(fmt!="tar"&&fmt!="wim");threads->setEnabled(level->isEnabled()&&!fmt.endsWith("zst"));
        volume->setEnabled(aes);preset->setEnabled(aes);pw->setEnabled(aes);confirm->setEnabled(aes);
        if(!aes){pw->clear();confirm->clear();volume->setValue(0);}
    };
    connect(format,&QComboBox::currentTextChanged,&box,[&,prev=format->currentText()](QString fmt)mutable{
        auto n=name->text();if(n.endsWith("."+prev,Qt::CaseInsensitive))n.chop(prev.size()+1);
        name->setText(n+"."+fmt);prev=fmt;update();});
    connect(method,&QComboBox::currentTextChanged,&box,update);
    connect(level,QOverload<int>::of(&QComboBox::currentIndexChanged),&box,update);update();
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&box);
    layout->addRow(buttons);
    connect(buttons,&QDialogButtonBox::rejected,&box,&QDialog::reject);
    connect(buttons,&QDialogButtonBox::accepted,&box,[&]{
        if (pw->text()!=confirm->text()) { notice(&box,tr("Passwords do not match")); return; }
        if (!validLeaf(name->text().trimmed())) { notice(&box,tr("Invalid name")); return; }
        box.accept();
    });
    if (!box.exec()) { if(cli) qApp->exit(2); return; }
    QString filename = name->text().trimmed();
    if(!filename.endsWith("."+format->currentText(),Qt::CaseInsensitive)) filename+="."+format->currentText();
    startJob({{"op","add"},{"paths",QJsonArray::fromStringList(paths)},
              {"dest",cli ? QFileInfo(paths.first()).absolutePath() : activePanel()->currentPath()},
              {"name",filename},{"level",level->currentIndex()},{"method",method->currentText()},
              {"dict",dict->isEnabled()?dict->currentText().toInt():0},{"threads",threads->value()},
              {"volume",volume->value()},{"password",pw->text()}},nullptr,cli);
    pw->clear(); confirm->clear();
}

void MainWindow::fileChecksum(const QString &type) {
    const auto fi = firstSelectedInfo();
    if (!fi.isFile()) { statusBar()->showMessage(tr("Select a file")); return; }
    startJob({{"op","hash"},{"paths",QJsonArray{fi.absoluteFilePath()}},{"name",type}});
}

void MainWindow::cliRun(const QString &verb,const QStringList &args) {
    if (verb=="open" && args.isEmpty()) return;
    bool adding=QStringList{"add","add-7z","add-zip","add-volume"}.contains(verb);
    if (args.isEmpty() || (!adding && args.size()!=1)) { qApp->exit(2); return; }
    QStringList paths;
    for (const auto &arg : args) {
        if (arg.isEmpty() || !QFileInfo::exists(arg)) { qApp->exit(2); return; }
        paths << QFileInfo(arg).absoluteFilePath();
    }
    const QFileInfo fi(paths.first());
    if (verb=="open") {
        if (fi.isDir()) m_left->navigateTo(paths.first());
        else startJob({{"op","list"},{"paths",QJsonArray{paths.first()}}},m_left);
        return;
    }
    if (adding) { addFiles(paths,true,verb); return; }
    if(verb=="split"||verb=="combine"){fileParts(verb,paths.first(),true);return;}
    if (!fi.isFile()) { qApp->exit(2); return; }
    QString dest = fi.absolutePath();
    if (verb=="extract-folder") {
        dest += "/" + fi.completeBaseName();
        if (!validLeaf(fi.completeBaseName()) || QFileInfo(dest).isSymLink() || !QDir().mkpath(dest)) {
            notice(this,tr("Invalid destination")); qApp->exit(2); return;
        }
    } else if (verb=="extract-to") {
        dest = QFileDialog::getExistingDirectory(this,tr("Extract to"),dest);
        if (dest.isEmpty()) { qApp->exit(2); return; }
    } else if (verb!="test" && verb!="extract-here") { qApp->exit(2); return; }
    startJob({{"op",verb=="test" ? "test" : "extract"},{"paths",QJsonArray{paths.first()}},{"dest",dest}},nullptr,true);
}
