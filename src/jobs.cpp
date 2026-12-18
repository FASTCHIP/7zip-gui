#include "mainwindow.h"
#include "archivesearch.h"
#include <QPointer>
#include "backend.h"
#include "filemodel.h"
#include "fileops.h"
#include "desktopqt.h"
#include "panel.h"
#include "progressdlg.h"
#include "editorfind.h"
#include "settings.h"
#include <QApplication>
#include <QCheckBox>
#include <QHBoxLayout>
#include <QComboBox>
#include <QSpinBox>
#include <QThread>
#include <QCloseEvent>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QRegularExpression>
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
#include <functional>
#include <utility>
#ifndef _WIN32
#include <sys/xattr.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
#else
#include "win_fs.h"
#endif
#include <cerrno>
#include <QPlainTextEdit>
#include <QKeyEvent>
#include <QLabel>
#include <QScrollArea>
#include <QImage>
#include <QShortcut>
#include <QDrag>
#include <QDirIterator>
#include <QMimeData>
#include <QUrl>
#include <QUuid>
#include <QTextDocument>

namespace {
QString worker() {
#ifdef _WIN32
    return QCoreApplication::applicationDirPath()+"/worker.exe";
#else
    return QCoreApplication::applicationDirPath()+"/worker";
#endif
}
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
    if (m_jobs||!m_pending.isEmpty()) {
        event->ignore();
        m_manager->display(true);
        statusBar()->showMessage(tr("Wait for the operation or cancel it first."));
        return;
    }
    QMainWindow::closeEvent(event);
}

void MainWindow::previewMember(Panel *panel,const QString &member) {
    const auto archive=panel->model()->archivePath();
    if(archive.isEmpty()||member.isEmpty())return;
    const bool image=QStringList{"png","jpg","jpeg","gif","bmp"}.contains(QFileInfo(member).suffix().toLower());
    startJob({{"op","preview"},{"raster",image},{"paths",QJsonArray{archive}},{"members",QJsonArray{member}},
              {"chain",panel->property("chain").toJsonArray()},{"revision",panel->property("revision").toString()},
              {"outer",panel->property("outer").toBool()}});
}

static void copyDrag(QWidget *source,const QStringList &paths) {
    if(paths.isEmpty())return;
    QList<QUrl> urls;
    for(const auto &path:paths)urls<<QUrl::fromLocalFile(path);
    auto *mime=new QMimeData;mime->setUrls(urls);
    auto *drag=new QDrag(source);drag->setMimeData(mime);
    drag->exec(Qt::CopyAction,Qt::CopyAction);
}
void MainWindow::dragSelection(Panel *panel,QWidget *source){
    if(m_jobs)return;
    auto file=panel->model()->archivePath();
    if(file.isEmpty()){copyDrag(source,panel->selectedPaths());return;}
    const auto budget=qMin(128LL<<20,(256LL<<20)-m_exported);
    if(panel->property("encrypted").toBool() || budget<=0 || m_exports.size()>=32){
        statusBar()->showMessage(tr("Use F5 to extract these files."));return;
    }
    QJsonArray members;
    for(auto row:panel->selectedRows())members.append(panel->model()->entryAt(row.row()).internalPath);
    if(members.isEmpty())return;
    auto tmp=std::make_shared<QTemporaryDir>();
    if(!tmp->isValid())return;
    m_exports.append(tmp);
    startJob({{"op","extract"},{"paths",QJsonArray{file}},{"members",members},{"dest",tmp->path()},
              {"drag",panel==m_left?1:2},{"revision",panel->property("revision").toString()},
              {"chain",panel->property("chain").toJsonArray()},{"outer",panel->property("outer").toBool()},
              {"limit",budget},{"count",50000}});
}
void MainWindow::exportDrag(QJsonObject req) {
    auto *panel=req["drag"].toInt()==1?m_left:m_right;
    const auto tmp=m_exports.last();
    if(!(QApplication::mouseButtons()&Qt::LeftButton) || !panel->isVisible() ||
        panel->property("revision").toString()!=req["revision"].toString() ||
        panel->model()->archivePath()!=req["paths"].toArray().first().toString()) {
        m_exports.removeLast();statusBar()->showMessage(tr("Hold the mouse button until the file is ready, or use F5."));return;
    }
    QStringList paths;
    const auto members=req["members"].toArray();
    for(auto member:members){
        auto name=member.toString();
        for(auto part:name.split('/'))if(!validLeaf(part)){m_exports.removeLast();return;}
        auto path=tmp->filePath(name);
        if(!QFileInfo(path).exists()){m_exports.removeLast();return;}
        paths<<path;
    }
    QDirIterator files(tmp->path(),QDir::Files|QDir::Hidden,QDirIterator::Subdirectories);
    while(files.hasNext()){files.next();m_exported+=files.fileInfo().size();}
    // URI consumers may copy asynchronously after QDrag::exec. Keep the private
    // export alive until window close; never offer move or a shell command.
    copyDrag(panel,paths);
}

bool MainWindow::canModifyArchive(Panel *p) const {
    if(!p||p->property("revision").toString().isEmpty()||p->property("outer").toBool())return false;
    const auto summary=p->property("summary").toJsonObject();
    if(p->property("revision").toString().startsWith("set1:"))
        return summary.contains("volumeBytes")&&p->property("chain").toJsonArray().isEmpty();
    if(summary["volumes"].toInt(1)>1)return false;
    const auto file=p->model()->archivePath().toLower();
    const auto chain=p->property("chain").toJsonArray();
    if(chain.isEmpty() && (file.endsWith(".tar")||file.endsWith(".tar.gz")||file.endsWith(".tar.xz")))
        return !p->property("encrypted").toBool();
    auto editable=[](const QString &name){return name.endsWith(".zip",Qt::CaseInsensitive)||name.endsWith(".7z",Qt::CaseInsensitive);};
    // Encrypted chains are allowed: every layer asks for its own password and is
    // rewrapped with that very key, so layers may use different secrets.
    if(!editable(file)||chain.size()>3)return false;
    for(const auto &part:chain)if(!editable(part.toString()))return false;
    return true;
}

void MainWindow::findInArchive(){
    auto *panel=activePanel();
    const auto file=panel->model()->archivePath();
    const auto rev=panel->property("revision").toString();
    if(file.isEmpty()||rev.isEmpty()){notice(this,tr("Open an archive first."));return;}
    if(m_jobs){m_manager->display(true);return;}
    const auto chain=panel->property("chain").toJsonArray();
    const bool outer=panel->property("outer").toBool();
    const auto ticket=QUuid::createUuid().toString();
    auto *search=new ArchiveSearch(this);
    search->setAttribute(Qt::WA_DeleteOnClose);
    search->setProperty("ticket",ticket);
    auto current=[=]{return panel->model()->archivePath()==file && panel->property("revision").toString()==rev &&
        panel->property("chain").toJsonArray()==chain && panel->property("outer").toBool()==outer;};
    connect(search,&ArchiveSearch::requested,search,[=](QJsonObject fields){
        if(m_jobs||!current()){search->searchFailed();return;}
        fields["op"]="search";fields["ticket"]=ticket;fields["paths"]=QJsonArray{file};
        fields["revision"]=rev;fields["chain"]=chain;fields["outer"]=outer;
        startJob(fields);
    });
    connect(this,&MainWindow::archiveSearchFinished,search,[=](const QString &id,const QJsonObject &result,bool ok){
        if(id!=ticket)return;
        if(ok&&current())search->setResults(result);else search->searchFailed();
    });
    connect(search,&ArchiveSearch::chosen,search,[=](const QString &path,bool folder){
        if(!current()||!panel->revealMember(path,folder))statusBar()->showMessage(tr("Source changed during operation."));
        else QTimer::singleShot(0,panel,&Panel::focusView);
    });
    search->show();
}

void MainWindow::recoverZipCopy(){
    if(m_jobs){m_manager->display(true);return;}
    auto *panel=activePanel();
    auto file=panel->model()->archivePath();
    if(file.isEmpty()&&panel->selectedPaths().size()==1)file=panel->selectedPaths().first();
    if(!file.endsWith(".zip",Qt::CaseInsensitive) || !QFileInfo(file).isFile())
        file=QFileDialog::getOpenFileName(this,tr("Select damaged ZIP"),panel->currentPath(),"ZIP (*.zip *.ZIP)");
    if(file.isEmpty())return;
    const QFileInfo original(file);
    const auto suggested=original.absoluteDir().filePath(original.completeBaseName()+"-recovered.zip");
    auto target=QFileDialog::getSaveFileName(this,tr("Recover ZIP to a copy…"),suggested,"ZIP (*.zip *.ZIP)",nullptr,QFileDialog::DontConfirmOverwrite);
    if(target.isEmpty())return;
    if(!target.endsWith(".zip",Qt::CaseInsensitive))target+=".zip";
    const QFileInfo out(target);
    if(out.exists()||out.isSymLink()){notice(this,tr("Output already exists. Choose a new name."));return;}
    startJob({{"op","recover"},{"paths",QJsonArray{file}},{"name",out.fileName()},{"dest",out.absolutePath()}});
}

// One secret per nested level: level 0 is the outer archive, the last level is
// the archive the user edits. Every key travels only inside this request; it is
// never stored, logged or put on a command line, and a plain level stays empty.
bool MainWindow::requestLevelSecrets(QJsonObject &req){
    const auto chain=req.value("chain").toArray();
    if(chain.isEmpty())return requestArchiveSecret(req);
    const auto outer=QFileInfo(req["paths"].toArray().first().toString()).fileName();
    auto *parent=QApplication::activeModalWidget();
    QDialog d(parent?parent:this);d.setMinimumWidth(470);
    d.setWindowTitle(tr("Passwords for nested archives"));
    auto *form=new QFormLayout(&d);
    auto *name=new QLabel(&d);name->setTextFormat(Qt::PlainText);
    name->setWordWrap(true);name->setText(outer);form->addRow(name);
    auto valid=[](const QString &p){return p.toUtf8().size()<=1024&&
            !p.contains('\r')&&!p.contains('\n')&&!p.contains(QChar(0));};
    QVector<QLineEdit*> fields;
    const int levels=chain.size()+1;
    for(int level=0;level<levels;++level){
        auto *e=new QLineEdit(&d);
        e->setObjectName(QString("levelPassword%1").arg(level));
        e->setEchoMode(QLineEdit::Password);e->setMaxLength(1024);
        e->setInputMethodHints(Qt::ImhHiddenText|Qt::ImhSensitiveData|Qt::ImhNoPredictiveText);
        const auto member=level==0?outer:QFileInfo(chain.at(level-1).toString()).fileName();
        const QString label=level==0?tr("Outer archive — %1").arg(member):
            level==levels-1?tr("Editable archive — %1").arg(member):
            tr("Nested archive %1 — %2").arg(level+1).arg(member);
        form->addRow(label,e);fields.append(e);
    }
    auto *same=new QCheckBox(tr("Same password for every level"),&d);
    same->setObjectName("sameLevelPassword");form->addRow(same);
    auto *hint=new QLabel(tr("Leave a level empty if it is not encrypted. Each password is used only for its own level."),&d);
    hint->setWordWrap(true);hint->setMinimumHeight(3*hint->fontMetrics().lineSpacing());form->addRow(hint);
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&d);
    buttons->button(QDialogButtonBox::Cancel)->setText(tr("Cancel"));form->addRow(buttons);
    auto *ok=buttons->button(QDialogButtonBox::Ok);
    auto mirror=[=]{
        const bool one=same->isChecked();
        for(int i=1;i<fields.size();++i){
            fields[i]->setEnabled(!one);
            if(one)fields[i]->setText(fields[0]->text());
        }
    };
    auto validate=[=]{
        bool any=false,good=true;
        for(auto *e:fields){any=any||!e->text().isEmpty();good=good&&valid(e->text());}
        ok->setEnabled(any&&good);
    };
    connect(same,&QCheckBox::toggled,&d,[=]{mirror();validate();});
    for(auto *e:fields)connect(e,&QLineEdit::textChanged,&d,[=]{mirror();validate();});
    connect(buttons,&QDialogButtonBox::accepted,&d,&QDialog::accept);
    connect(buttons,&QDialogButtonBox::rejected,&d,&QDialog::reject);
    validate();
    if(d.exec()!=QDialog::Accepted||!ok->isEnabled())return false;
    QJsonArray keys;
    for(int i=0;i<fields.size();++i)keys.append(same->isChecked()?fields[0]->text():fields[i]->text());
    // Positional keys replace the legacy pair: the worker refuses a form flag
    // next to them instead of guessing which level a key belongs to.
    req.remove("password");req.remove("newPassword");req.remove("protected");
    req["passwords"]=keys;
    return true;
}

bool MainWindow::requestArchiveSecret(QJsonObject &req){
    const bool change=req["action"]=="rekey";
    auto *parent=QApplication::activeModalWidget();
    QDialog d(parent?parent:this);d.setMinimumWidth(435);
    d.setWindowTitle(change?tr("Change archive password…"):tr("Confirm encrypted update"));
    auto *form=new QFormLayout(&d);
    auto *name=new QLabel(&d);name->setTextFormat(Qt::PlainText);
    name->setWordWrap(true);name->setText(QFileInfo(req["paths"].toArray().first().toString()).fileName());
    form->addRow(name);
    auto field=[&](const QString &id,const QString &label){
        auto *e=new QLineEdit(&d);e->setObjectName(id);e->setEchoMode(QLineEdit::Password);
        e->setMaxLength(1024);e->setInputMethodHints(Qt::ImhHiddenText|Qt::ImhSensitiveData|Qt::ImhNoPredictiveText);
        form->addRow(label,e);return e;
    };
    auto *old=field("currentArchivePassword",tr("Current password:"));
    auto *fresh=change?field("newArchivePassword",tr("New password:")):nullptr;
    auto *repeat=change?field("confirmArchivePassword",tr("Confirm new password:")):nullptr;
    if(change||req.contains("setPanel")){
        auto *hint=new QLabel(tr("Repacking uses temporary unencrypted files. Use a trusted local disk and keep a backup."),&d);
        hint->setWordWrap(true);hint->setMinimumHeight(3*hint->fontMetrics().lineSpacing());form->addRow(hint);
    }
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&d);
    buttons->button(QDialogButtonBox::Cancel)->setText(tr("Cancel"));form->addRow(buttons);
    auto *ok=buttons->button(QDialogButtonBox::Ok);ok->setEnabled(false);
    auto validate=[=]{
        auto valid=[](const QString &p){return !p.isEmpty()&&p.toUtf8().size()<=1024&&
                !p.contains('\r')&&!p.contains('\n')&&!p.contains(QChar(0));};
        ok->setEnabled(valid(old->text())&&(!change||(valid(fresh->text())&&fresh->text()!=old->text()&&fresh->text()==repeat->text())));
    };
    for(auto *e:{old,fresh,repeat})if(e)connect(e,&QLineEdit::textChanged,&d,validate);
    connect(buttons,&QDialogButtonBox::accepted,&d,&QDialog::accept);
    connect(buttons,&QDialogButtonBox::rejected,&d,&QDialog::reject);
    if(d.exec()!=QDialog::Accepted||!ok->isEnabled())return false;
    req["password"]=old->text();
    if(change)req["newPassword"]=fresh->text();
    return true;
}

void MainWindow::archiveAction(Panel *p,const QString &action,QStringList sources) {
    const auto file=p->model()->archivePath();
    const auto rev=p->property("revision").toString();
    const auto prefix=p->model()->prefix();
    if(m_jobs){statusBar()->showMessage(tr("Working..."));return;}
    const bool encrypted=p->property("encrypted").toBool();
    const bool volumeSet=rev.startsWith("set1:")&&p->property("summary").toJsonObject().contains("volumeBytes");
    if(action=="revolume"&&!volumeSet){notice(this,tr("Open the first volume of a .7z.001 or .zip.001 archive."));return;}
    if(volumeSet && action=="external"){notice(this,tr("Use F4 to edit a file in a split archive."));return;}
    if(!canModifyArchive(p)){
        notice(this,tr("This archive cannot be changed safely. Extract it to a new folder instead."));return;
    }
    if(action=="external"&&encrypted){notice(this,tr("Use F4 for encrypted files."));return;}
    if(action=="rekey"&&!encrypted){notice(this,tr("Open an encrypted 7z or ZIP archive first."));return;}
    const auto chain=p->property("chain").toJsonArray();
    QJsonObject req{{"op","update"},{"action",action},{"paths",QJsonArray{file}},
                    {"prefix",prefix},{"revision",rev},{"protected",encrypted},{"chain",chain}};
    if(volumeSet){
        req["setPanel"]=p==m_left?1:2;
        req["sourceVolumes"]=p->property("summary").toJsonObject()["volumes"];
        req["sourceUnit"]=p->property("summary").toJsonObject()["volumeBytes"];
    }
    if(action=="rekey"||action=="revolume"){startJob(req);return;}
    QJsonArray members;
    if(action=="rename" || action=="edit" || action=="external" || action=="delete") {
        for(const auto &row:p->selectedRows()){
            auto e=p->model()->entryAt(row.row());
            if(e.archivePath!=file||e.internalPath.isEmpty()||((action=="edit"||action=="external")&&e.isDir))return;
            members.append(e.internalPath);
        }
        if(members.isEmpty() || (action!="delete" && members.size()!=1)) {
            statusBar()->showMessage(tr("Select a file"));return;
        }
        req["members"]=members;
    }
    if(action=="external") {
        req["op"]="preview";req["external"]=true;
    }else if(action=="edit")req["op"]="preview";
    else if(action=="delete") {
        auto message=tr("Remove the selected items from %1?").arg(QFileInfo(file).fileName());
        for(int i=0;i<qMin(6,members.size());++i)message+="\n"+members.at(i).toString();
        if(members.size()>6)message+="\n…";
        QMessageBox confirm(QMessageBox::Question,tr("Confirm File Delete"),message,
                            QMessageBox::Yes|QMessageBox::No,this);
        confirm.setTextFormat(Qt::PlainText);confirm.setDefaultButton(QMessageBox::No);
        if(confirm.exec()!=QMessageBox::Yes)return;
    } else if(action=="add") {
        if(sources.isEmpty())sources=QFileDialog::getOpenFileNames(this,tr("Add files to archive"),p->currentPath());
        if(sources.isEmpty())return;
        req["sources"]=QJsonArray::fromStringList(sources);
    } else {
        const bool rename=action=="rename",directory=action=="mkdir";
        const auto initial=rename?members.first().toString().section('/',-1):directory?tr("New Folder"):tr("New File");
        bool ok=false;
        auto name=QInputDialog::getText(this,rename?tr("Rename"):directory?tr("Create Folder"):tr("Create File"),
                                        directory?tr("Folder name:"):tr("File name:"),QLineEdit::Normal,initial,&ok).trimmed();
        if(!ok||(rename&&name==initial))return;
        if(!validLeaf(name)){notice(this,tr("Invalid name"));return;}
        req["name"]=name;
    }
    if(p->model()->archivePath()==file&&p->property("revision").toString()==rev&&p->property("chain").toJsonArray()==chain)startJob(req);
}

namespace {
class MemberEditor final : public QDialog {
public:
    using QDialog::QDialog;
    QPlainTextEdit *view=nullptr;
    QWidget *findBar=nullptr;
    bool saving=false,external=false;
    // Ctrl+F shows only the query, Ctrl+H adds the replacement row.
    void activateFind(bool withReplace) {
        if(!findBar||saving)return;
        findBar->setVisible(true);
        if(auto *row=findBar->findChild<QWidget*>(QStringLiteral("editorReplaceRow")))row->setVisible(withReplace);
        auto *field=findBar->findChild<QLineEdit*>(QStringLiteral("editorFindQuery"));
        if(!field)return;
        if(view&&view->textCursor().hasSelection()){
            const QString selected=view->textCursor().selectedText();
            if(!selected.isEmpty()&&!selected.contains(QChar(0x2029))&&selected.size()<200)field->setText(selected);
        }
        field->setFocus();field->selectAll();
    }
    void reject() override {
        if(saving)return;
        if((external || (view&&view->document()->isModified())) && QMessageBox::question(this,"7-Zip",QObject::tr("Discard unsaved changes?"),
             QMessageBox::Discard|QMessageBox::Cancel,QMessageBox::Cancel)!=QMessageBox::Discard)return;
        QDialog::reject();
    }
};
}
void MainWindow::editExternal(QJsonObject req,const QByteArray &bytes){
    const auto member=req["members"].toArray().at(0).toString();
    const auto ext=QFileInfo(member).suffix().toLower();
    const QStringList plain{"txt","csv","tsv","md","ini","log","json","xml","yaml","yml"};
    const QStringList office{"odt","ods","odp","docx","xlsx","pptx"};
    QStringList editors;
    if(plain.contains(ext) && !bytes.contains('\0'))editors=QStringList{"pluma","xed","mousepad","gedit","kwrite","kate"};
    if(office.contains(ext) && bytes.startsWith("PK\003\004"))editors=QStringList{"libreoffice","soffice"};
    QString program;
    for(auto app:editors){
        auto path="/usr/bin/"+app;
        QFileInfo info(path);
        if(info.isFile()&&info.isExecutable()&&info.ownerId()==0){program=path;break;}
    }
    if(program.isEmpty()){notice(this,tr("Unsupported document or no suitable editor installed. Use F5 to extract it."));return;}
    QMessageBox question(QMessageBox::Question,tr("External editor"),
        tr("Open a temporary copy of %1 with %2? Only open documents you trust.").arg(member,program),
        QMessageBox::Yes|QMessageBox::No,this);
    question.setTextFormat(Qt::PlainText);question.setDefaultButton(QMessageBox::No);
    if(question.exec()!=QMessageBox::Yes)return;
    auto temp=std::make_shared<QTemporaryDir>(QDir::tempPath()+"/7zip-edit-XXXXXX");
    if(!temp->isValid()){notice(this,tr("Failed"));return;}
    auto path=temp->filePath("document."+ext);
    QFile copy(path);
    if(!copy.open(QIODevice::NewOnly|QIODevice::WriteOnly)||!copy.setPermissions(QFile::ReadOwner|QFile::WriteOwner)||
       copy.write(bytes)!=bytes.size()||!copy.flush()){notice(this,tr("Failed"));return;}
    copy.close();
    QProcess launcher;
    auto env=QProcessEnvironment::systemEnvironment();
    for(const auto *key:{"LD_LIBRARY_PATH","QT_PLUGIN_PATH","QT_QPA_PLATFORM_PLUGIN_PATH","QT_QPA_PLATFORM","QML2_IMPORT_PATH","APPDIR","APPIMAGE"})env.remove(key);
    launcher.setProcessEnvironment(env);launcher.setWorkingDirectory(temp->path());
    launcher.setProgram(program);launcher.setArguments({path});
    if(!launcher.startDetached()){notice(this,tr("Could not start the editor."));return;}
    auto *dlg=new MemberEditor(this);dlg->setAttribute(Qt::WA_DeleteOnClose);dlg->external=true;
    dlg->setWindowModality(Qt::WindowModal);dlg->setWindowTitle(tr("External editor"));dlg->setMinimumWidth(495);
    auto *layout=new QVBoxLayout(dlg);
    auto *label=new QLabel(tr("Save and close the document in the editor. Then click Save to archive. Closing this dialog deletes the temporary copy."),dlg);
    label->setWordWrap(true);layout->addWidget(label);
    auto *location=new QLabel(path,dlg);location->setTextFormat(Qt::PlainText);location->setTextInteractionFlags(Qt::TextSelectableByMouse);location->setWordWrap(true);layout->addWidget(location);
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Save|QDialogButtonBox::Cancel,dlg);layout->addWidget(buttons);
    auto *save=buttons->button(QDialogButtonBox::Save);save->setText(tr("Save to archive"));
    buttons->button(QDialogButtonBox::Cancel)->setText(tr("Cancel"));
    connect(new QShortcut(QKeySequence::Save,dlg),&QShortcut::activated,save,&QPushButton::click);
    connect(buttons,&QDialogButtonBox::rejected,dlg,&MemberEditor::reject);
    connect(buttons,&QDialogButtonBox::accepted,dlg,[this,req,dlg,buttons,bytes,path,temp]() mutable {
        if(m_jobs||dlg->saving||!temp->isValid())return;
        QByteArray body;
#ifdef _WIN32
        // No POSIX open/fstat: one Win32 handle opened without following
        // reparse points, a single link required, and the identity re-checked
        // after the read. The temporary directory belongs to the current user,
        // so there is no owner check like st_uid == geteuid().
        switch(Sez7::winfs::readPrivateFile(path,4<<20,&body)){
        case Sez7::winfs::ReadStatus::Ok: break;
        case Sez7::winfs::ReadStatus::TooLarge:
            notice(dlg,tr("External editing limit: 4 MiB."));return;
        case Sez7::winfs::ReadStatus::Changed:
            notice(dlg,tr("Source changed during operation."));return;
        case Sez7::winfs::ReadStatus::Unreadable:
        default:
            notice(dlg,tr("Cannot read the temporary copy."));return;
        }
#else
        QFile file;
        const int fd=::open(path.toUtf8(),O_RDONLY|O_NONBLOCK|O_NOFOLLOW|O_CLOEXEC);
        if(fd<0||!file.open(fd,QIODevice::ReadOnly,QFileDevice::AutoCloseHandle)){
            if(fd>=0)::close(fd);
            notice(dlg,tr("Cannot read the temporary copy."));return;
        }
        struct stat st{},after{};
        if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_nlink!=1||st.st_uid!=geteuid()){
            notice(dlg,tr("Cannot read the temporary copy."));return;
        }
        if(st.st_size>(4<<20)){notice(dlg,tr("External editing limit: 4 MiB."));return;}
        body=file.read((4<<20)+1);
        if(body.size()!=st.st_size||file.error()!=QFile::NoError||lstat(path.toUtf8(),&after)||
           after.st_ino!=st.st_ino||after.st_dev!=st.st_dev||after.st_ctim.tv_sec!=st.st_ctim.tv_sec||
           after.st_ctim.tv_nsec!=st.st_ctim.tv_nsec){notice(dlg,tr("Source changed during operation."));return;}
#endif
        if(body==bytes){notice(dlg,tr("No changes saved by the editor yet."),false);return;}
        req["op"]="update";req["action"]="edit";req["body"]=QString::fromLatin1(body.toBase64());
        dlg->saving=true;buttons->setEnabled(false);startJob(req);
    });
    connect(this,&MainWindow::editFinished,dlg,[=](bool ok){
        if(ok)dlg->accept();else{dlg->saving=false;buttons->setEnabled(true);}
    });
    dlg->show();
}

namespace {
// Enter in the find / replace fields must search, not activate the dialog's
// default button (Save) and close the editor.
class EditorEnterFilter final : public QObject {
public:
    EditorEnterFilter(std::function<void()> action,QObject *parent)
        :QObject(parent),run(std::move(action)){}
    bool eventFilter(QObject *,QEvent *event) override {
        if(event->type()==QEvent::KeyPress){
            const auto *key=static_cast<QKeyEvent*>(event);
            if(key->key()==Qt::Key_Return||key->key()==Qt::Key_Enter){run();return true;}
        }
        return false;
    }
private:
    std::function<void()> run;
};
}

void MainWindow::editText(QJsonObject req,QByteArray bytes) {
    const QByteArray bom=QByteArray::fromHex("efbbbf");
    const bool marked=bytes.startsWith(bom);
    if(marked)bytes.remove(0,bom.size());
    const bool crlf=bytes.contains("\r\n");
    auto raw=bytes;
    if(crlf)raw.replace("\r\n","\n");
    auto text=QString::fromUtf8(raw);
    if(bytes.contains('\0')||text.toUtf8()!=raw||raw.contains('\r')||(crlf&&raw.count('\n')!=bytes.count("\r\n"))
       ||text.contains(QChar(0x2028))||text.contains(QChar(0x2029))||text.contains(QChar(0xa0))) {
        notice(this,tr("Only UTF-8 text with consistent line endings can be edited."));return;
    }
    req["op"]="update";
    auto *dlg=new MemberEditor(this);dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setWindowModality(Qt::WindowModal);
    dlg->resize(780,490);
    dlg->setWindowTitle(tr("Edit in archive")+" — "+req["members"].toArray().at(0).toString());
    auto *layout=new QVBoxLayout(dlg);
    auto *view=dlg->view=new QPlainTextEdit(dlg);
    view->setObjectName("archiveEditor");view->setLineWrapMode(QPlainTextEdit::NoWrap);
    view->setPlainText(text);layout->addWidget(view);
    // Literal find / replace bar. Ctrl+S stays with the save button, Enter in
    // these fields searches instead of saving.
    auto *findBar=new QWidget(dlg);findBar->setObjectName("editorFindBar");
    auto *findLayout=new QVBoxLayout(findBar);findLayout->setContentsMargins(0,0,0,0);
    auto *findRow=new QWidget(findBar);
    auto *findRowLayout=new QHBoxLayout(findRow);findRowLayout->setContentsMargins(0,0,0,0);
    auto *query=new QLineEdit(findRow);query->setObjectName("editorFindQuery");query->setPlaceholderText(tr("Find"));
    auto *caseBox=new QCheckBox(tr("Case sensitive"),findRow);caseBox->setObjectName("editorFindCase");
    auto *prevMatch=new QPushButton(tr("Previous"),findRow);prevMatch->setObjectName("editorFindPrev");
    auto *nextMatch=new QPushButton(tr("Next"),findRow);nextMatch->setObjectName("editorFindNext");
    auto *findStatus=new QLabel(findRow);findStatus->setObjectName("editorFindStatus");findStatus->setTextFormat(Qt::PlainText);
    findRowLayout->addWidget(query,1);findRowLayout->addWidget(caseBox);
    findRowLayout->addWidget(prevMatch);findRowLayout->addWidget(nextMatch);findRowLayout->addWidget(findStatus);
    auto *replaceRow=new QWidget(findBar);replaceRow->setObjectName("editorReplaceRow");
    auto *replaceLayout=new QHBoxLayout(replaceRow);replaceLayout->setContentsMargins(0,0,0,0);
    auto *replaceEdit=new QLineEdit(replaceRow);replaceEdit->setObjectName("editorReplaceText");replaceEdit->setPlaceholderText(tr("Replace with"));
    auto *replaceOne=new QPushButton(tr("Replace"),replaceRow);replaceOne->setObjectName("editorReplaceOne");
    auto *replaceEvery=new QPushButton(tr("Replace All"),replaceRow);replaceEvery->setObjectName("editorReplaceAll");
    replaceLayout->addWidget(replaceEdit,1);replaceLayout->addWidget(replaceOne);replaceLayout->addWidget(replaceEvery);
    findLayout->addWidget(findRow);findLayout->addWidget(replaceRow);
    layout->addWidget(findBar);findBar->setVisible(false);replaceRow->setVisible(false);
    dlg->findBar=findBar;
    const int editLimit=1<<20;const int bomBytes=marked?3:0;
    auto sensitivity=[caseBox]() {return caseBox->isChecked()?Qt::CaseSensitive:Qt::CaseInsensitive;};
    auto showMatch=[=](const QVector<int> &hits,int at){
        findStatus->setText(at<0||hits.isEmpty()?tr("No matches")
            :tr("%1 of %2").arg(hits.indexOf(at)+1).arg(hits.size()));
    };
    auto selectAt=[=](int at,int length){
        QTextCursor found(view->document());
        found.setPosition(at);found.setPosition(at+length,QTextCursor::KeepAnchor);
        view->setTextCursor(found);view->ensureCursorVisible();
    };
    auto search=[=](bool backward){
        if(dlg->saving)return;
        const QString needle=query->text();
        if(needle.isEmpty()){findStatus->setText(tr("Enter the text to find."));return;}
        const auto hits=EditorFind::findAll(view->toPlainText(),needle,sensitivity());
        if(hits.isEmpty()){findStatus->setText(tr("No matches"));return;}
        const auto cursor=view->textCursor();
        int at=-1;
        if(backward){
            const int from=cursor.hasSelection()?cursor.selectionStart():cursor.position();
            for(int i=hits.size()-1;i>=0;--i)if(hits.at(i)<from){at=hits.at(i);break;}
            if(at<0)at=hits.last();
        }else{
            const int from=cursor.hasSelection()?cursor.selectionEnd():cursor.position();
            for(int hit:hits)if(hit>=from){at=hit;break;}
            if(at<0)at=hits.first();
        }
        selectAt(at,needle.size());showMatch(hits,at);
    };
    auto replaceSelected=[=]{
        if(dlg->saving)return;
        const QString needle=query->text();
        if(needle.isEmpty()){findStatus->setText(tr("Enter the text to find."));return;}
        const QString body=view->toPlainText();
        const auto cursor=view->textCursor();
        const int start=cursor.selectionStart(),length=cursor.selectionEnd()-start;
        if(!cursor.hasSelection()||length!=needle.size()||
           QString::compare(body.mid(start,length),needle,sensitivity())!=0){search(false);return;}
        const QString replacement=replaceEdit->text();
        if(EditorFind::bytesWithOneReplaced(body,start,length,replacement,editLimit,bomBytes,crlf)<0){
            notice(dlg,tr("Text must fit within 1 MiB."));return;
        }
        QTextCursor edit(view->document());
        edit.setPosition(start);edit.setPosition(start+length,QTextCursor::KeepAnchor);
        edit.insertText(replacement);
        const auto hits=EditorFind::findAll(view->toPlainText(),needle,sensitivity());
        int at=-1;
        for(int hit:hits)if(hit>=start+replacement.size()){at=hit;break;}
        if(at<0&&!hits.isEmpty())at=hits.first();
        if(at>=0)selectAt(at,needle.size());
        showMatch(hits,at);
    };
    auto replaceEverywhere=[=]{
        if(dlg->saving)return;
        const QString needle=query->text();
        if(needle.isEmpty()){findStatus->setText(tr("Enter the text to find."));return;}
        const auto plan=EditorFind::replaceAll(view->toPlainText(),needle,replaceEdit->text(),
                                              sensitivity(),editLimit,bomBytes,crlf);
        if(plan.status==EditorFind::Result::TooLarge){notice(dlg,tr("Text must fit within 1 MiB."));return;}
        if(plan.status!=EditorFind::Result::Ok){
            findStatus->setText(plan.status==EditorFind::Result::NotFound?tr("No matches"):tr("Enter the text to find."));
            return;
        }
        if(QMessageBox::question(dlg,tr("Edit in archive"),tr("Replace all matches (%1)?").arg(plan.matches),
             QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes){
            findStatus->setText(tr("Replace cancelled"));return;
        }
        QTextCursor edit(view->document());
        edit.beginEditBlock();edit.select(QTextCursor::Document);edit.insertText(plan.text);edit.endEditBlock();
        view->setTextCursor(edit);
        findStatus->setText(tr("Replacements: %1").arg(plan.matches));
        query->setFocus();
    };
    connect(nextMatch,&QPushButton::clicked,dlg,[=]{search(false);});
    connect(prevMatch,&QPushButton::clicked,dlg,[=]{search(true);});
    connect(replaceOne,&QPushButton::clicked,dlg,[=]{replaceSelected();});
    connect(replaceEvery,&QPushButton::clicked,dlg,[=]{replaceEverywhere();});
    query->installEventFilter(new EditorEnterFilter([=]{search(false);},query));
    replaceEdit->installEventFilter(new EditorEnterFilter([=]{replaceSelected();},replaceEdit));
    connect(new QShortcut(QKeySequence::Find,dlg),&QShortcut::activated,dlg,[=]{dlg->activateFind(false);});
    connect(new QShortcut(QKeySequence(Qt::CTRL+Qt::Key_H),dlg),&QShortcut::activated,dlg,[=]{dlg->activateFind(true);});
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Save|QDialogButtonBox::Cancel,dlg);
    auto *save=buttons->button(QDialogButtonBox::Save);
    save->setText(req.contains("setPanel")?tr("Save as new set…"):tr("Save to archive"));save->setObjectName("saveMember");
    buttons->button(QDialogButtonBox::Cancel)->setText(tr("Cancel"));
    layout->addWidget(buttons);
    connect(buttons,&QDialogButtonBox::rejected,dlg,&MemberEditor::reject);
    for(auto *button:{save,buttons->button(QDialogButtonBox::Cancel),nextMatch,prevMatch,replaceOne,replaceEvery})
        button->setAutoDefault(false);
    connect(new QShortcut(QKeySequence::Save,dlg),&QShortcut::activated,save,&QPushButton::click);
    connect(buttons,&QDialogButtonBox::accepted,dlg,[=]() mutable {
        if(m_jobs||dlg->saving)return;
        if(view->toPlainText()==text){dlg->accept();return;}
        auto next=view->toPlainText().toUtf8();
        if(crlf)next.replace("\n","\r\n");
        if(marked)next.prepend(bom);
        if(next.size()>(1<<20)||next.contains('\0')){notice(dlg,tr("Text must fit within 1 MiB."));return;}
        dlg->saving=true;view->setReadOnly(true);buttons->setEnabled(false);findBar->setEnabled(false);
        req["body"]=QString::fromLatin1(next.toBase64());
        startJob(req);
    });
    connect(this,&MainWindow::editFinished,dlg,[=](bool saved){
        if(saved)dlg->accept();
        else{dlg->saving=false;view->setReadOnly(false);buttons->setEnabled(true);findBar->setEnabled(true);view->setFocus();}
    });
    dlg->show();view->setFocus();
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

namespace {
// The GUI owns a private container, the worker creates its staging directory
// inside. Never scan for abandoned workspaces or clean up another job.
class UpdateWorkspace {
    QTemporaryDir directory;
#ifdef _WIN32
    Sez7::winfs::Info identity;
#else
    struct stat identity{};
#endif
    bool active=false;
public:
    explicit UpdateWorkspace(const QString &archive):
        directory(QFileInfo(archive).absolutePath()+"/.7zip-session-XXXXXX") {
        if(!directory.isValid())return;
        directory.setAutoRemove(false);
#ifdef _WIN32
        // NTFS has no st_mode/st_uid: pin the directory by identity and reject
        // reparse points. The temporary directory inherits the per-user ACL of
        // the archive's folder, so there is no 0077 bit to test.
        identity=Sez7::winfs::stat(directory.path());
        active=identity.ok&&identity.isDir&&!identity.isReparse;
#else
        active=!::lstat(directory.path().toUtf8(),&identity)&&S_ISDIR(identity.st_mode)&&
               identity.st_uid==geteuid()&&!(identity.st_mode&0077);
#endif
    }
    QString path() const {return active?directory.path():QString();}
    void finish(){
        if(!active)return;
        active=false;
#ifdef _WIN32
        const auto now=Sez7::winfs::stat(directory.path());
        if(now.ok&&now.isDir&&!now.isReparse&&Sez7::winfs::sameObject(now,identity))directory.remove();
#else
        struct stat now{};
        if(!::lstat(directory.path().toUtf8(),&now) && now.st_dev==identity.st_dev &&
           now.st_ino==identity.st_ino && now.st_uid==identity.st_uid && S_ISDIR(now.st_mode))directory.remove();
#endif
    }
    ~UpdateWorkspace(){finish();}
};
}
void MainWindow::jobEnded(){
    --m_jobs;
    if(!m_jobs&&!m_pending.isEmpty())QTimer::singleShot(0,this,[this]{
        if(m_jobs||m_pending.isEmpty())return;
        auto next=m_pending.takeFirst();startJob(next.req,nullptr,false,next.row);
    });
    // Watcher-driven reloads stay paused while the queue works; the last job
    // hands them back, and a stale listing reloads once.
    if(!m_jobs&&m_pending.isEmpty()){
        m_left->setRefreshPaused(false);
        m_right->setRefreshPaused(false);
    }
}
bool MainWindow::chooseVolumeCopy(QJsonObject &req){
    const auto path=req.value("paths").toArray().at(0).toString();
    const QFileInfo original(path);
    auto *parent=QApplication::activeModalWidget();
    QDialog d(parent?parent:this);d.setObjectName("volumeCopyDialog");d.setWindowTitle(tr("Save as new set…"));
    d.setMinimumWidth(650);auto *form=new QFormLayout(&d);
    auto *hint=new QLabel(tr("A new folder will be created beside the original volumes. The original set will not be changed."),&d);
    hint->setWordWrap(true);form->addRow(hint);
    auto *source=new QLabel(original.fileName(),&d);source->setTextFormat(Qt::PlainText);source->setWordWrap(true);
    form->addRow(tr("First volume:"),source);
    const auto bytes=req.value("sourceUnit").toVariant().toLongLong();
    auto *details=new QLabel(tr("%1 volume(s) · first volume: %2 bytes").arg(req.value("sourceVolumes").toInt()).arg(QLocale().toString(bytes)),&d);
    details->setWordWrap(true);form->addRow(tr("Current set:"),details);
    auto *dir=new QLabel(original.absolutePath(),&d);dir->setTextFormat(Qt::PlainText);dir->setWordWrap(true);
    form->addRow(tr("Location:"),dir);
    auto *folder=new QLineEdit(&d);folder->setObjectName("setFolder");
    auto prefix=original.completeBaseName().left(54);
    if(prefix.startsWith('.'))prefix.prepend("archive-");
    prefix+="-copy";
    for(int i=1;i<=1000;++i){
        const auto candidate=i==1?prefix:prefix+"-"+QString::number(i);
        const QFileInfo dest(original.absoluteDir(),candidate);
        if(!dest.exists()&&!dest.isSymLink()){folder->setText(candidate);break;}
    }
    folder->selectAll();form->addRow(tr("New folder:"),folder);
    auto *unit=new QSpinBox(&d);unit->setObjectName("setVolumeMiB");unit->setRange(0,1048576);
    unit->setSpecialValueText(tr("Keep first volume size"));unit->setValue(0);
    form->addRow(tr("Volume size (MiB):"),unit);
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Save|QDialogButtonBox::Cancel,&d);
    auto *save=buttons->button(QDialogButtonBox::Save);save->setObjectName("saveSet");save->setText(tr("Save copy"));
    buttons->button(QDialogButtonBox::Cancel)->setText(tr("Cancel"));form->addRow(buttons);
    connect(buttons,&QDialogButtonBox::rejected,&d,&QDialog::reject);
    connect(buttons,&QDialogButtonBox::accepted,&d,[&]{
        const auto name=folder->text().trimmed();
        if(!validLeaf(name)||name.startsWith('.')||name.toUtf8().size()>255||name.contains('\\')||
           QRegularExpression(R"(\.(7z|zip)\.[0-9]{3,}$)",QRegularExpression::CaseInsensitiveOption).match(name).hasMatch()){
            notice(&d,tr("Invalid name"));return;
        }
        const QFileInfo out(original.absoluteDir(),name);
        if(out.exists()||out.isSymLink()){notice(&d,tr("Output already exists. Choose a new name."));return;}
        d.accept();
    });
    folder->setFocus();if(d.exec()!=QDialog::Accepted)return false;
    req["setFolder"]=folder->text().trimmed();req["volumeMiB"]=unit->value();return true;
}

void MainWindow::startJob(QJsonObject req, Panel *target, bool cli,JobRow *queued) {
    const auto op = req["op"].toString();
    if(op=="list"||op=="extract"||op=="test"||op=="preview"||op=="search"){
        const auto limits=Sez7::Settings::instance().limits();
        for(auto it=limits.begin();it!=limits.end();++it)req[it.key()]=it.value();
    }
    const auto paths = req["paths"].toArray();
    const QString file = paths.at(0).toString();
    const QString title = op=="search" ? tr("Search in archive") : op=="recover" ? tr("Recover ZIP to a copy…") :
        op=="update" ? tr("Updating archive") : op=="preview" ? tr("Preview") : op=="split" ? tr("&Split file...") : op=="combine" ? tr("Com&bine files...") :
        op=="compare" ? tr("Di&ff") : op=="add" ? tr("Creating archive") : op=="iso" ? tr("Creating ISO image") : op=="convert" ? tr("Converting archive") : op=="extract" ? tr("Extracting") :
        op=="move" ? tr("Move To") : op=="copy" ? tr("Copy To") : op=="list" ? tr("Open") :
        op=="hash" ? tr("Checksum") : op=="benchmark" ? tr("Benchmark") : tr("Testing archive");
    const auto token=QUuid::createUuid().toString();
    if (target) target->setProperty("pending", token);
    const auto label=QString(title).remove('&')+" — "+QFileInfo(file).fileName();
    if(m_jobs && op!="list"){
        if(!cli&&!target&&!queued&&!req.contains("password")&&!req.contains("drag")&&
           (op=="test"||op=="hash"||op=="benchmark") && m_pending.size()<16){
            auto *row=m_manager->append(label);
            m_pending.append(Pending{req,row});
            connect(row,&JobRow::removeQueued,this,[this,row]{
                for(int i=0;i<m_pending.size();++i)if(m_pending[i].row==row){m_pending.removeAt(i);break;}
                m_manager->recount();
            });
            m_manager->recount();m_manager->display(true);
        }else statusBar()->showMessage(tr("Wait for the operation or cancel it first."));
        return;
    }
    std::shared_ptr<UpdateWorkspace> workspace;
    if(op=="update"){
        if(req.contains("setPanel")&&!chooseVolumeCopy(req)){
            if(req["action"]=="edit")emit editFinished(false);
            return;
        }
        if(req.value("protected").toBool()&&!req.contains("password")&&!req.contains("passwords")&&
           !(req.value("chain").toArray().isEmpty()?requestArchiveSecret(req):requestLevelSecrets(req))){
            if(req["action"]=="edit")emit editFinished(false);
            return;
        }
        workspace=std::make_shared<UpdateWorkspace>(file);
        if(workspace->path().isEmpty()){
            if(req["action"]=="edit")emit editFinished(false);
            notice(this,tr("Cannot create a private working directory next to the archive."));return;
        }
        req["workspace"]=workspace->path();
    }
    auto *proc = new JobProcess(this);
    const bool single=cli || (op=="update"&&QApplication::activeModalWidget());
    auto *manager=single?new ProgressDlg(cli?this:QApplication::activeModalWidget(),true):m_manager;
    auto *dlg=queued?queued:manager->append(label);
    ++m_jobs;
    // Long jobs write into the shown folder; reloading the listing per event
    // would block the window instead of just showing progress.
    m_left->setRefreshPaused(true);
    m_right->setRefreshPaused(true);
    dlg->begin(proc);manager->recount();
    QTimer::singleShot(300,proc,[manager,proc]{
        if(proc->state()==QProcess::Running&&!manager->isVisible())manager->display();
    });
    auto result = std::make_shared<QJsonObject>();
    auto drain = [this,proc,dlg,result]{
        while (proc->canReadLine()) {
            const auto obj = QJsonDocument::fromJson(proc->readLine()).object();
            if (obj.contains("progress")) dlg->report(obj);
            else if (obj.value("ready").toBool()) {
                dlg->setPendingInput(true);
                bool commit=!dlg->isCancelled();
                if(commit && obj.contains("replaced")){
                    QString details=tr("Add: %1   Replace: %2   Remove: %3   Skip: %4")
                        .arg(obj["added"].toInt()).arg(obj["replaced"].toInt()).arg(obj["removed"].toInt()).arg(obj["skipped"].toInt());
                    if(obj["removed"].toInt()){
                        details+="\n\n"+tr("Removed from the archive only:");
                        for(const auto &item:obj["sample"].toArray())details+="\n"+item.toString().left(160);
                        if(obj["removed"].toInt()>obj["sample"].toArray().size())details+="\n…";
                    }
                    QMessageBox ask(QMessageBox::Question,tr("Confirm archive update"),details+"\n\n"+tr("Apply the verified changes?"),
                                    QMessageBox::Yes|QMessageBox::No,this);
                    ask.setTextFormat(Qt::PlainText);ask.setDefaultButton(QMessageBox::No);
                    ask.button(QMessageBox::Yes)->setText(tr("Apply"));
                    ask.button(QMessageBox::No)->setText(tr("Cancel"));
                    commit=ask.exec()==QMessageBox::Yes;
                }
                proc->write(line({{"commit",commit&&!dlg->isCancelled()}}));
            }
            else if (obj.contains("conflict")) {
                dlg->setPendingInput(true);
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
                dlg->setPendingInput(false);
                proc->write(line({{"action",answer},{"all",all->isChecked()}}));
            } else *result = obj;
        }
    };
    connect(proc,&QProcess::readyReadStandardOutput,this,drain);
    QPointer<ArchiveSearch> search;
    if(op=="search"){
        for(auto *dialog:findChildren<ArchiveSearch*>())if(dialog->property("ticket").toString()==req.value("ticket").toString())search=dialog;
        if(search){
            connect(search.data(),&ArchiveSearch::stopRequested,dlg,&JobRow::cancel);
            connect(search.data(),&QDialog::rejected,dlg,&JobRow::cancel);
        }
    }
    bool tried = !req.value("password").toString().isEmpty();
    for(const auto &key:req.value("passwords").toArray())tried=tried||!key.toString().isEmpty();
    QByteArray payload = line(req);
    req.remove("password");req.remove("newPassword");req.remove("passwords");req.remove("sourcePassword");
    auto finish = [=](int code) {
        if (proc->property("finishedOnce").toBool()) return;
        proc->setProperty("finishedOnce",true);
        drain();
        if(workspace)workspace->finish();
        const bool cancelled = dlg->isCancelled();
        proc->deleteLater();
        const QString error = result->value("error").toString();
        const bool ok = code==0 && result->value("done").toBool();
        dlg->end(ok);manager->recount();
        if(single)manager->deleteLater();
        if(req.contains("drag")){
            jobEnded();
            if(!ok || cancelled){m_exports.removeLast();statusBar()->showMessage(tr("Use F5 to extract these files."));}
            else exportDrag(req);
            return;
        }
        if(op=="search"&&(!search||!search->isVisible())){jobEnded();return;}
        if (!ok && error=="password" && !tried && !cancelled &&
            (op=="test" || op=="list" || op=="extract" || op=="preview" || op=="search" ||
             (op=="update" && !req.value("chain").toArray().isEmpty() && req["action"]!="rekey"))) {
            // A chain asks once per level, a single archive keeps the one field.
            QJsonObject retry = req;
            bool ready = false;
            const bool chainCase = !retry.value("chain").toArray().isEmpty();
            if (chainCase) ready = requestLevelSecrets(retry);
            else {
                bool accepted = false;
                const auto password = QInputDialog::getText(search?static_cast<QWidget*>(search.data()):this, "7-Zip",
                    tr("Encrypted archive. Enter the password:"),QLineEdit::Password,{},&accepted);
                if (accepted && !password.isEmpty()) {
                    retry["password"] = password;
                    // A nested chain may be encrypted above the innermost level, so
                    // the panel flag alone cannot vouch for it.
                    if(op=="update")retry["protected"]=true;
                    ready = true;
                }
            }
            if (ready) {
                jobEnded();
                startJob(retry,target,cli);
                return;
            }
        } else if (!ok && error!="cancel" && !cancelled) {
            const QHash<QString,QString> messages = {
                {"unchanged",tr("No newer or missing files. The archive was not changed.")},
                {"query",tr("Enter a search query.")},{"truncated",tr("A ZIP record is incomplete. No copy was created.")},
                {"password",tr("Incorrect password or damaged archive.")},
                {"readonly",tr("This archive cannot be changed safely. Extract it to a new folder instead.")},
                {"verify",tr("Verification failed. The original archive was not replaced.")},
                {"sequence",tr("Missing or inconsistent parts.")},{"occupied",tr("Output already exists. Choose another folder.")},
                {"firstPart",tr("Select the first part (.001).")},
                {"image",tr("Invalid or oversized image. Extract the file to open it.")},
                {"limit",req["external"].toBool()?tr("External editing limit: 4 MiB."):req["raster"].toBool()?tr("Image preview limit: 8 MiB."):op=="preview"?tr("Preview limit: 1 MiB. Extract the file to open it."):tr("Extraction limit exceeded or insufficient free space.")},
                {"backend",tr("Cannot read the archive. Check its integrity, volumes and password.")},
                {"listing",tr("Cannot list archive")}, {"special",tr("Unsupported archive entry")},
                {"path",tr("Invalid destination")}, {"format",op=="recover"?tr("ZIP directory intact or recovery unsupported. No copy was created."):tr("Invalid format or options")},{"single",tr("Select one file or use a TAR format.")},
                {"cross",tr("Use Copy for different filesystems.")},
                {"replace",tr("Cannot replace a directory, link or source file.")},
                {"changed",tr("Source changed during operation.")},
                {"size",tr("Unpacked size mismatch.")}, {"encryption",tr("Encryption verification failed.")},
                {"volume",tr("Split output is not supported for conversion.")},
                {"empty",tr("The archive is empty.")}
            };
            auto *parent=QApplication::activeModalWidget();
            notice(parent?parent:this,error.isEmpty()?tr("The operation stopped unexpectedly. Check the destination before retrying."):
                   messages.value(error,tr("Failed")+": "+error+" "+result->value("detail").toString()));
        } else if (ok) {
            const auto items=result->value("items").toArray();
            const auto rev=result->value("revision").toString();
            // Positional keys carry no protection flag, so the panel state comes
            // from the listing of the layer the worker actually returned.
            bool layerEncrypted=req.value("protected").toBool();
            for(const auto &item:items)layerEncrypted=layerEncrypted||item.toObject()["encrypted"].toBool();
            if (target && target->property("pending").toString()==token) {
                target->setProperty("pending",QString());
                target->setProperty("outer",req["outer"].toBool());
                bool encrypted=layerEncrypted||tried;
                target->setProperty("encrypted",encrypted);
                if(req["chain"].toArray().isEmpty())Sez7::Settings::instance().trackArchive(file);
                target->setProperty("summary",result->value("summary").toObject());
                target->showArchive(file,items,rev,req["chain"].toArray(),req["prefix"].toString());
            }
            if(op=="update"&&req.contains("setPanel")){
                auto *p=req.value("setPanel").toInt()==1?m_left:m_right;
                const auto copy=result->value("output").toString();
                if(!copy.isEmpty()&&p->model()->archivePath()==file&&p->property("pending").toString().isEmpty()&&
                   p->property("revision").toString()==req.value("revision").toString()&&
                   p->property("chain").toJsonArray().isEmpty()&&!p->property("outer").toBool()){
                    p->setProperty("summary",result->value("summary").toObject());
                    p->setProperty("encrypted",layerEncrypted);
                    p->showArchive(copy,items,rev,{},p->model()->prefix());
                    Sez7::Settings::instance().trackArchive(copy);
                }
                for(auto *panel:{m_left,m_right})if(panel->model()->archivePath().isEmpty())panel->model()->refresh();
            }else if(op=="update"){
                for(auto *p:{m_left,m_right}) {
                    if(p->model()->archivePath()==file){
                        p->setProperty("pending",QString());
                        if(p->property("chain").toJsonArray()!=req["chain"].toArray()||p->property("outer").toBool()){
                            // Never replace another panel's listing with a different layer.
                            const auto chain=p->property("chain").toJsonArray();
                            const auto prefix=p->model()->prefix();
                            const bool outer=p->property("outer").toBool();
                            p->navigateTo(QFileInfo(file).absolutePath());
                            startJob({{"op","list"},{"paths",QJsonArray{file}},{"chain",chain},{"outer",outer},{"prefix",prefix},{"revision",rev}},p);
                            continue;
                        }
                        p->setProperty("summary",result->value("summary").toObject());
                        p->setProperty("encrypted",layerEncrypted);
                        p->showArchive(file,items,rev,req["chain"].toArray(),p->model()->prefix());
                    }else if(p->model()->archivePath().isEmpty())p->model()->refresh();
                }
            }
            if (op=="test" && cli) notice(this,tr("OK: %1").arg(QFileInfo(file).fileName()),false);
            if(op=="preview"){
                const auto bytes=QByteArray::fromBase64(result->take("preview").toString().toLatin1());
                if(req["action"]=="external") {jobEnded();editExternal(req,bytes);return;}
                if(req["action"]=="edit") {jobEnded();editText(req,bytes);return;}
                QDialog dlg(this);dlg.resize(800,560);
                dlg.setWindowTitle(tr("Preview")+" — "+req["members"].toArray().at(0).toString());
                auto *layout=new QVBoxLayout(&dlg);
                if(req["raster"].toBool()){
                    const int w=result->value("width").toInt(),h=result->value("height").toInt();
                    const auto pixels=QByteArray::fromBase64(result->take("rgba").toString().toLatin1());
                    if(w>0 && w<=1280 && h>0 && h<=960 && pixels.size()==w*h*4){
                        QImage image(reinterpret_cast<const uchar*>(pixels.constData()),w,h,QImage::Format_RGBA8888);
                        auto *label=new QLabel;label->setObjectName("imagePreview");label->setPixmap(QPixmap::fromImage(image.copy()));
                        auto *area=new QScrollArea(&dlg);area->setAlignment(Qt::AlignCenter);area->setWidget(label);layout->addWidget(area);
                        auto *dims=new QLabel(QString("%1 × %2 px").arg(result->value("originalWidth").toInt()).arg(result->value("originalHeight").toInt()),&dlg);
                        dims->setAlignment(Qt::AlignCenter);layout->addWidget(dims);dlg.exec();
                    }else notice(this,tr("Invalid or oversized image. Extract the file to open it."));
                }else{
                auto *view=new QPlainTextEdit(&dlg);
                view->setObjectName("archivePreview");view->setReadOnly(true);
                view->setLineWrapMode(QPlainTextEdit::NoWrap);
                view->setPlainText(previewText(bytes));
                layout->addWidget(view);dlg.exec();
                }
            } else if(op=="parser"){
                QDialog dlg(this);dlg.setWindowTitle(tr("Open Inside #"));dlg.resize(720,520);
                auto *layout=new QVBoxLayout(&dlg);auto *view=new QPlainTextEdit(&dlg);view->setReadOnly(true);
                view->setPlainText(result->value("text").toString());layout->addWidget(view);dlg.exec();
            } else if(op=="hash")checksumReport(*result);
            else if(op=="benchmark")benchmarkReport(*result);
            else if (result->contains("text")) notice(this,result->value("text").toString(),false);
            if(op=="compare"){
                auto offset=result->value("offset").toString();
                notice(this,offset=="-1"?tr("Files are identical."):tr("First differing byte (offset): %1").arg(offset),false);
            }
            if(op=="recover")notice(this,tr("Recovered entries: %1\nNew ZIP: %2").arg(result->value("recovered").toInt()).arg(result->value("output").toString()),false);
            if (op=="recover" || op=="split" || op=="combine" || op=="add" || op=="iso" || op=="convert" || op=="extract" || op=="copy" || op=="move") {
                for (Panel *p : {m_left,m_right})
                    if (p->model()->archivePath().isEmpty()) p->model()->refresh();
                const int skipped = result->value("skipped").toInt();
                if (skipped) notice(this,tr("Skipped: %1").arg(skipped),false);
            }
        }
        jobEnded();
        if(op=="search")emit archiveSearchFinished(req.value("ticket").toString(),*result,ok&&!cancelled);
        if(op=="update" && req["action"]=="edit")emit editFinished(ok);
        statusBar()->showMessage(ok && req["action"]=="rekey" ? tr("Archive password changed.") : ok ? (op=="test"?tr("OK: %1").arg(QFileInfo(file).fileName()):tr("Ready")) : tr("Operation not completed"));
        if(ok && op=="update" && req.contains("setPanel"))
            statusBar()->showMessage(tr("New volume set: %1").arg(result->value("output").toString()));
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
#ifdef _WIN32
        // CreateHardLinkW / CreateSymbolicLinkW instead of link()/symlink().
        int rc=Sez7::winfs::createLink(path,dst,kind==tr("Hard link"));
#else
        int rc=kind==tr("Hard link") ? ::link(path.toUtf8(),dst.toUtf8()) : ::symlink(path.toUtf8(),dst.toUtf8());
#endif
        if(rc)notice(this,tr("Cannot create link. Check the name and filesystem."));else p->model()->refresh();return;
    }
    if(op=="comment"||op=="attributes"){
#ifdef _WIN32
        // NTFS has no POSIX xattr namespace: there is nothing to read or write
        // here, and 7-Zip comments live inside archives, not in file streams.
        notice(this,tr("Linux extended attributes are not available on Windows."),false);
        return;
#else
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
#endif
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
    presets->setMinimumContentsLength(12);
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
        size->setValue(Sez7::Settings::instance().splitSize());
        auto *buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dlg);
        layout->addRow(buttons);
        connect(buttons,&QDialogButtonBox::accepted,&dlg,&QDialog::accept);
        connect(buttons,&QDialogButtonBox::rejected,&dlg,&QDialog::reject);
        if(!dlg.exec()){cancel();return;}
        bytes=qint64(size->value())<<20;
    }
    auto dest=QFileDialog::getExistingDirectory(this,tr("Output folder"),fi.absolutePath());
    if(dest.isEmpty()){cancel();return;}
    if(bytes)Sez7::Settings::instance().setSplitSize(int(bytes>>20));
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
        startJob({{"op","extract"},{"paths",QJsonArray{src->model()->archivePath()}},{"outer",src->property("outer").toBool()},{"chain",src->property("chain").toJsonArray()},{"revision",src->property("revision").toString()},{"members",members},{"dest",dest}});
    } else startJob({{"op",move ? "move" : "copy"},{"paths",QJsonArray::fromStringList(src->selectedPaths())},{"dest",dest}});
}

void MainWindow::toolTest() {
    const auto current = activePanel()->model()->archivePath();
    const auto file = current.isEmpty() ? firstSelectedInfo().absoluteFilePath() : current;
    if (file.isEmpty() || !QFileInfo(file).isFile()) { statusBar()->showMessage(tr("Select a file")); return; }
    QJsonObject req{{"op","test"},{"paths",QJsonArray{file}}};
    if(!current.isEmpty())for(auto key:{"chain","revision","outer"})req[key]=QJsonValue::fromVariant(activePanel()->property(key));
    startJob(req);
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
    QJsonObject req{{"op","extract"},{"paths",QJsonArray{file}},{"members",members},{"dest",p->currentPath()}};
    if(!archive.isEmpty())for(auto key:{"chain","revision","outer"})req[key]=QJsonValue::fromVariant(p->property(key));
    startJob(req);
}

void MainWindow::toolAdd() {
    auto *p=activePanel();
    if(p->model()->archivePath().isEmpty())addFiles(p->selectedPaths(),false);
    else archiveAction(p,"add");
}

void MainWindow::archiveUpdateMode(){
    if(m_jobs){m_manager->display(true);return;}
    auto *panel=activePanel();const auto file=panel->model()->archivePath();
    const auto rev=panel->property("revision").toString();const auto prefix=panel->model()->prefix();
    if(!canModifyArchive(panel)||!panel->property("chain").toJsonArray().isEmpty()||panel->property("encrypted").toBool()||
       !QStringList{"7z","zip"}.contains(QFileInfo(file).suffix().toLower())){
        notice(this,tr("Open an unencrypted single-volume ZIP or 7z archive first."));return;
    }
    QDialog d(this);d.setWindowTitle(tr("Update archive from disk…"));d.setMinimumWidth(495);
    auto *form=new QFormLayout(&d);
    auto *location=new QLabel(panel->archiveLabel()+"/"+prefix,&d);location->setTextFormat(Qt::PlainText);location->setWordWrap(true);
    form->addRow(location);
    auto *mode=new QComboBox(&d);mode->setObjectName("updateMode");
    mode->addItem(tr("Add new files and update older copies"),"newer");
    mode->addItem(tr("Add and replace matching files"),"replace");
    mode->addItem(tr("Synchronize one folder"),"sync");
    form->addRow(tr("Mode:"),mode);
    auto *folder=new QCheckBox(tr("Select a folder instead of files"),&d);form->addRow(folder);
    auto *hint=new QLabel(&d);hint->setWordWrap(true);hint->setMinimumHeight(4*hint->fontMetrics().lineSpacing());form->addRow(hint);
    auto change=[=]{
        const auto method=mode->currentData().toString();
        const bool sync=method=="sync";
        if(sync)folder->setChecked(true);
        folder->setEnabled(!sync);
        hint->setText(sync?tr("Only the matching folder in the archive will mirror the disk folder. Entries absent on disk will be removed after confirmation."):
            method=="newer"?tr("Files with an equal or older modification time are skipped. No entries are deleted."):
            tr("Matching files are replaced regardless of modification time. Other entries are kept."));
    };
    connect(mode,QOverload<int>::of(&QComboBox::currentIndexChanged),&d,change);change();
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&d);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Select…"));buttons->button(QDialogButtonBox::Cancel)->setText(tr("Cancel"));
    form->addRow(buttons);connect(buttons,&QDialogButtonBox::accepted,&d,&QDialog::accept);
    connect(buttons,&QDialogButtonBox::rejected,&d,&QDialog::reject);
    if(d.exec()!=QDialog::Accepted)return;
    QStringList sources;
    if(folder->isChecked()){
        const auto dir=QFileDialog::getExistingDirectory(this,tr("Select folder"),panel->currentPath(),QFileDialog::ShowDirsOnly|QFileDialog::DontResolveSymlinks);
        if(dir.isEmpty())return;
        sources.append(dir);
    }else sources=QFileDialog::getOpenFileNames(this,tr("Add files to archive"),panel->currentPath());
    if(sources.isEmpty()||panel->model()->archivePath()!=file||panel->property("revision").toString()!=rev||
       panel->model()->prefix()!=prefix||!panel->property("chain").toJsonArray().isEmpty())return;
    startJob({{"op","update"},{"action","add"},{"mode",mode->currentData().toString()},
              {"paths",QJsonArray{file}},{"sources",QJsonArray::fromStringList(sources)},{"prefix",prefix},{"revision",rev}});
}

// Approximate codec workspace for the selected settings, not measured RSS.
// Derived from the pinned SDK dictionary, match-finder, chunk and buffer rules.
static QPair<qint64,qint64> memoryEstimate(QString fmt,QString method,int level,int dictionary,int threads){
    constexpr qint64 MiB=1LL<<20;
    if(fmt.startsWith("tar."))fmt=fmt.mid(4);
    if(fmt=="tar")return {1,1};
    if(fmt!="7z"&&fmt!="zip"&&fmt!="xz"&&fmt!="bz2"&&fmt!="gz")return {-1,-1};
    if(!level&&(fmt=="7z"||fmt=="zip"))return {1,1};
    if(fmt=="zip"||fmt=="gz")return {fmt=="zip"&&threads>1?68LL*threads:4LL,2};
    if(fmt=="bz2"||(fmt=="7z"&&method=="BZip2"))return {10LL*threads,7};
    if(fmt=="7z"&&method=="PPMd"){auto mem=((1LL<<(level+19))+MiB-1)/MiB+2;return {mem,mem};}
    if(fmt=="xz"){method="LZMA2";dictionary=0;}
    const qint64 dict=dictionary?dictionary*MiB:1LL<<(level<=4?level*2+16:qMin(28,level+20));
    const bool paired=level>=5&&threads>=2;
    const auto hash=qMax<qint64>(level<5?262144:65536,dict>=(32*MiB)?dict/4:dict/2);
    const qint64 coder=hash*4+dict*(level<5?4:8)+(paired?8:2)*MiB;
    const auto chunks=method=="LZMA"?1:qMax(1,threads/(paired?2:1));
    const qint64 block=qBound<qint64>(MiB,dict*4,256*MiB);
    qint64 working=chunks==1?coder+(dict+65536+(paired?MiB:0))*3/2:
                     (coder+block)*chunks+(chunks+chunks/8+1)*block;
    if(fmt=="7z"&&level==9)working+=29*MiB;
    return {(working+MiB-1)/MiB,(dict+MiB-1)/MiB+2};
}

void MainWindow::addFiles(const QStringList &paths,bool cli,const QString &verb) {
    if(m_jobs){statusBar()->showMessage(tr("Wait for the operation or cancel it first."));return;}
    if (paths.isEmpty()) { statusBar()->showMessage(tr("Select files to add")); if(cli) qApp->exit(2); return; }
    const QFileInfo first(paths.first());
    if(verb=="convert"){
        if(paths.size()!=1||!first.isFile()||first.isSymLink()){
            statusBar()->showMessage(tr("Select one archive file"));if(cli)qApp->exit(2);return;
        }
    }
    const QString dest=cli?first.absolutePath():activePanel()->currentPath();
    const QString convertTarget=verb=="convert"?(first.suffix().toLower()=="7z"?"zip":"7z"):QString();
    const DesktopPaths local(paths);
    auto suggest=[&](const QString &ext){return local.suggest(dest,ext);};
    if(verb=="add-7z"||verb=="add-zip"){
        QString name=suggest(verb.mid(4));
        if(validLeaf(name)){
            startJob({{"op","add"},{"paths",QJsonArray::fromStringList(paths)},
                      {"dest",dest},{"name",name},{"level",5}},nullptr,cli);
            return;
        }
    }
    bool multi=verb=="add-volume";
    QDialog box(this);box.setMinimumWidth(750);
    box.setWindowTitle(verb=="convert"?tr("Convert archive…"):multi?tr("Split archive into volumes…"):tr("Add to archive"));
    auto *layout = new QFormLayout(&box);
    auto &settings=Sez7::Settings::instance();
    auto *profiles=new QComboBox(&box);profiles->setObjectName("compressionProfiles");
    auto *saveProfile=new QPushButton(tr("Save as…"),&box);saveProfile->setObjectName("saveProfile");
    auto *removeProfile=new QPushButton(tr("Remove"),&box);removeProfile->setObjectName("removeProfile");
    saveProfile->setAutoDefault(false);removeProfile->setAutoDefault(false);
    auto *row=new QHBoxLayout;
    profiles->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    profiles->setMinimumContentsLength(18);
    for(auto *button:{saveProfile,removeProfile})button->setMinimumWidth(button->sizeHint().width());
    row->addWidget(new QLabel(tr("Profile:"),&box));
    row->addWidget(profiles,1);row->addWidget(saveProfile);row->addWidget(removeProfile);
    layout->addRow(row);
    auto *name = new QLineEdit(suggest(verb=="add-zip"?"zip":verb=="add-iso"?"iso":verb=="convert"?convertTarget:"7z"),&box);
    name->selectAll();name->setObjectName("archiveName");
    layout->addRow(tr("Archive name:"),name);
    auto *format = new QComboBox(&box);
    format->addItems({"7z","zip","tar","wim","gz","bz2","xz","zst","tar.gz","tar.bz2","tar.xz","tar.zst","lz4","br","lz","tar.lz4","tar.br","tar.lz","iso"});
    if(verb=="convert"){const int isoIndex=format->findText("iso");if(isoIndex>=0)format->removeItem(isoIndex);}
    if(multi)while(format->count()>2)format->removeItem(2);
    if(verb=="add-zip")format->setCurrentText("zip");
    if(verb=="add-iso")format->setCurrentText("iso");
    if(verb=="convert")format->setCurrentText(convertTarget);
    layout->addRow(tr("Format:"),format);
    auto *isoMode=new QComboBox(&box);isoMode->setObjectName("isoFilesystem");
    isoMode->addItem(tr("ISO 9660 + Joliet + Rock Ridge + UDF"));
    isoMode->addItem(tr("ISO 9660 + Joliet + Rock Ridge"));
    isoMode->addItem(tr("UDF only (1.02)"));
    isoMode->setToolTip(tr("UDF 1.02 with Rock Ridge carries files larger than 4 GiB; hybrid images are read through UDF by Windows and 7-Zip."));
    layout->addRow(tr("ISO file system:"),isoMode);
    auto *isoBoot=new QLineEdit(&box);isoBoot->setObjectName("isoBootImage");
    isoBoot->setPlaceholderText(tr("No boot image"));
    isoBoot->setToolTip(tr("Optional El Torito no-emulation boot image (for example isolinux.bin or an EFI boot image)."));
    auto *isoBootRow=new QHBoxLayout;
    isoBootRow->addWidget(isoBoot,1);
    auto *isoBootBrowse=new QPushButton(tr("Browse…"),&box);isoBootBrowse->setObjectName("isoBootBrowse");isoBootBrowse->setAutoDefault(false);
    isoBootRow->addWidget(isoBootBrowse);
    layout->addRow(tr("Boot image:"),isoBootRow);
    auto *isoPlatform=new QComboBox(&box);isoPlatform->setObjectName("isoBootPlatform");
    isoPlatform->addItem(tr("BIOS (x86)"),QStringLiteral("bios"));
    isoPlatform->addItem(tr("EFI (x64)"),QStringLiteral("efi"));
    layout->addRow(tr("Boot platform:"),isoPlatform);
    connect(isoBootBrowse,&QPushButton::clicked,&box,[&]{
        const QString file=QFileDialog::getOpenFileName(&box,tr("Boot image"),isoBoot->text());
        if(!file.isEmpty())isoBoot->setText(file);
    });
    QLineEdit *sourcePw=nullptr;
    if(verb=="convert"){
        auto *convertNote=new QLabel(tr("Unpacks the source archive into a private folder and packs its contents into the selected format. Encrypted and multi-volume sources are supported; the source stays unchanged."),&box);
        convertNote->setWordWrap(true);layout->addRow(convertNote);
        sourcePw=new QLineEdit(&box);
        sourcePw->setEchoMode(QLineEdit::Password);sourcePw->setMaxLength(240);
        sourcePw->setObjectName("sourcePassword");
        layout->addRow(tr("Source password (if encrypted):"),sourcePw);
    }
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
    dict->setObjectName("dictionaryMiB");threads->setObjectName("compressionThreads");
    auto *solid=new QComboBox(&box);solid->setObjectName("solidMiB");
    solid->addItem(tr("Automatic"),-1);solid->addItem(tr("Non-solid"),0);
    for(int size:{1,16,64,256,1024,4096})solid->addItem(QString::number(size)+tr(" MiB"),size);
    auto *sfx=new QComboBox(&box);sfx->setObjectName("sfxTarget");
        sfx->setToolTip(tr("Self-extracting module. Extraction only, files are never launched. Not available for split volumes or BZip2."));
            sfx->addItem(tr("Standard archive"),QString());
            sfx->addItem(tr("Linux x86_64, console (.run)"),"linux");
            sfx->addItem(tr("Linux x86_64, graphical (.run)"),"linux-gui");
            sfx->addItem(tr("Windows (.exe, x86)"),"windows");
    layout->addRow(tr("Solid block:"),solid);
    if(!multi)layout->addRow(tr("Self-extracting (SFX):"),sfx);else sfx->hide();
    auto *fast=new QComboBox(&box);fast->setObjectName("fastBytes");
    fast->addItem(tr("Automatic"),0);
    for(int n:{5,8,12,16,24,32,48,64,96,128,192,256,273})fast->addItem(QString::number(n),n);
    fast->setToolTip(tr("Longer matches can improve compression but take more time."));
    layout->addRow(tr("Word size (fast bytes):"),fast);
    auto *cycles=new QComboBox(&box);cycles->setObjectName("searchCycles");
    cycles->addItem(tr("Automatic"),0);
    for(int n:{4,8,16,32,48,64,96,128,256,512,1000})cycles->addItem(QString::number(n),n);
    cycles->setToolTip(tr("LZMA/LZMA2 match finder cycles. More cycles can find better matches and take more time."));
    layout->addRow(tr("Search cycles (mc):"),cycles);
    auto *finder=new QComboBox(&box);finder->setObjectName("matchFinder");
    finder->addItem(tr("Automatic"),QString());
    finder->addItem("BT4","bt4");finder->addItem("BT2","bt2");finder->addItem("BT3","bt3");finder->addItem("HC4","hc4");
    finder->setToolTip(tr("LZMA/LZMA2 match finder. Binary trees compress better and are slower; HC4 is faster."));
    layout->addRow(tr("Match finder (mf):"),finder);
    auto *memory=new QLabel(&box);memory->setObjectName("compressionMemory");
    memory->setWordWrap(true);
    memory->setToolTip(tr("Estimated codec memory, not a limit. Actual use depends on the input."));
    layout->addRow(tr("Estimated memory:"),memory);
    QComboBox *preset=nullptr;
    auto *volume=partSize(layout,&box,!multi,&preset);
    if(multi){volume->setFocus();volume->selectAll();}
    auto *pw = new QLineEdit(&box), *confirm = new QLineEdit(&box);
    for (auto *field : {pw,confirm}) { field->setEchoMode(QLineEdit::Password); field->setMaxLength(240); }
    layout->addRow(tr("AES-256 password (optional):"),pw);
    layout->addRow(tr("Confirm password:"),confirm);
    pw->setObjectName("archivePassword");confirm->setObjectName("passwordConfirmation");
    auto *hide=new QCheckBox(tr("Encrypt file names (7z)"),&box);hide->setChecked(true);hide->setObjectName("hideNames");
    auto *show=new QCheckBox(tr("Show password"),&box);show->setObjectName("showPassword");
    auto *privacy=new QHBoxLayout;privacy->addWidget(hide);privacy->addStretch(1);privacy->addWidget(show);layout->addRow(privacy);
    connect(show,&QCheckBox::toggled,&box,[=](bool visible){
        for(auto *field:{pw,confirm,sourcePw})if(field)field->setEchoMode(visible?QLineEdit::Normal:QLineEdit::Password);
    });
    auto extension=[&](){
        const auto kind=sfx->currentData().toString();
        if(kind=="linux"||kind=="linux-gui")return QString("run");
        if(kind=="windows"||kind=="windows-gui")return QString("exe");
        return format->currentText();
    };
    QString lastSuffix=format->currentText();
    auto update = [&]{
        auto fmt=format->currentText(); bool seven=fmt=="7z", aes=seven||fmt=="zip"; bool iso=fmt=="iso"; bool conv=verb=="convert";
        bool compress=seven&&level->currentIndex();
        const bool canSfx=!multi && !conv && seven && (!compress||method->currentText()!="BZip2") && volume->value()==0;
        if(!canSfx && sfx->currentIndex()!=0){QSignalBlocker g(sfx);sfx->setCurrentIndex(0);}
        sfx->setEnabled(canSfx);solid->setEnabled(compress);
        const auto next=extension();
        if(lastSuffix!=next){
            auto n=name->text();if(n.endsWith("."+lastSuffix,Qt::CaseInsensitive))n.chop(lastSuffix.size()+1);
            lastSuffix=next;name->setText(n+"."+next);
        }
        method->setEnabled(seven&&level->currentIndex());dict->setEnabled(method->isEnabled()&&method->currentText().startsWith("LZMA"));
        fast->setEnabled(dict->isEnabled());cycles->setEnabled(fast->isEnabled());finder->setEnabled(fast->isEnabled());
        level->setEnabled(fmt!="tar"&&fmt!="wim"&&!iso);threads->setEnabled(level->isEnabled()&&!fmt.endsWith("zst"));
        const bool isoIso=iso&&isoMode->currentIndex()!=2;
        isoMode->setEnabled(iso);isoBoot->setEnabled(isoIso);isoBootBrowse->setEnabled(isoIso);isoPlatform->setEnabled(isoIso);
        const bool volumes=aes && !sfx->currentIndex();
        const bool volumeEditable=volumes && !conv;
        if(!volumeEditable && volume->value()!=0){QSignalBlocker block(volume);volume->setValue(0);}
        volume->setEnabled(volumeEditable);preset->setEnabled(volumeEditable);pw->setEnabled(aes);confirm->setEnabled(aes);
        show->setEnabled(aes||conv);hide->setEnabled(seven&&!pw->text().isEmpty());
        if(!seven||pw->text().isEmpty())hide->setChecked(true);
        if(!aes){show->setChecked(false);pw->clear();confirm->clear();volume->setValue(0);}
        if(!seven && !pw->text().isEmpty() && fmt=="zip")hide->setToolTip(tr("ZIP encrypts data, not file names."));
        else hide->setToolTip(QString());
        auto estimate=memoryEstimate(fmt,method->currentText(),level->currentIndex(),dict->isEnabled()?dict->currentText().toInt():0,threads->value());
        memory->setText(iso?(isoMode->currentIndex()==2?tr("UDF 1.02: without compression"):tr("ISO 9660 + Joliet + UDF: without compression")):estimate.first<0?tr("Not available for this codec"):tr("Pack: ~%1 MiB   ·   Unpack: ~%2 MiB").arg(estimate.first).arg(estimate.second));
    };
    connect(format,&QComboBox::currentTextChanged,&box,update);
    connect(volume,QOverload<int>::of(&QSpinBox::valueChanged),&box,update);
    connect(threads,QOverload<int>::of(&QSpinBox::valueChanged),&box,update);
    connect(dict,&QComboBox::currentTextChanged,&box,update);
    connect(pw,&QLineEdit::textChanged,&box,update);
    connect(sfx,QOverload<int>::of(&QComboBox::currentIndexChanged),&box,update);
    connect(method,&QComboBox::currentTextChanged,&box,update);
    connect(level,QOverload<int>::of(&QComboBox::currentIndexChanged),&box,update);
    connect(isoMode,QOverload<int>::of(&QComboBox::currentIndexChanged),&box,update);update();
    format->setObjectName("archiveFormat");level->setObjectName("compressionLevel");
    auto current=[&]{return QJsonObject{{"format",format->currentText()},{"level",level->currentIndex()},
        {"method",method->currentText()},{"dict",dict->currentText().toInt()},{"threads",threads->value()},
        {"fastBytes",fast->isEnabled()?fast->currentData().toInt():0},
        {"searchCycles",cycles->isEnabled()?cycles->currentData().toInt():0},
        {"matchFinder",finder->isEnabled()?finder->currentData().toString():QString()},
        {"solidMiB",solid->isEnabled()?solid->currentData().toInt():-1},{"volume",volume->value()}};};
    const auto defaults=current();
    auto last=settings.compression(multi);
    if(last.isEmpty())last=defaults;
    auto apply=[&](const QJsonObject &options){
        auto fmt=options["format"].toString();
        if(format->findText(fmt)<0)return;
        sfx->setCurrentIndex(0);hide->setChecked(true);show->setChecked(false);
        format->setCurrentText(fmt);
        fast->setCurrentIndex(qMax(0,fast->findData(options["fastBytes"].toInt())));
        cycles->setCurrentIndex(qMax(0,cycles->findData(options["searchCycles"].toInt())));
        const int finderIndex=finder->findData(options["matchFinder"].toString());
        finder->setCurrentIndex(finderIndex>=0?finderIndex:0);
        solid->setCurrentIndex(qMax(0,solid->findData(options["solidMiB"].toInt(-1))));
        level->setCurrentIndex(qBound(0,options["level"].toInt(5),9));
        method->setCurrentText(options["method"].toString());
        dict->setCurrentText(QString::number(options["dict"].toInt()));
        threads->setValue(options["threads"].toInt(2));
        volume->setValue(options["volume"].toInt());
        update();
    };
    auto reload=[&](QString selected){
        const QSignalBlocker block(profiles);
        profiles->clear();profiles->addItems({tr("Last used"),tr("Fast"),tr("Standard"),tr("Maximum")});
        const auto all=settings.profiles();
        for(auto it=all.begin();it!=all.end();++it)
            if(format->findText(it.value().toObject()["format"].toString())>=0)profiles->addItem(it.key(),it.key());
        profiles->setCurrentIndex(qMax(0,profiles->findData(selected)));
        removeProfile->setEnabled(profiles->currentIndex()>=4);
    };
    reload({});apply(last);
    if(verb=="add-iso")format->setCurrentText("iso");
    if(verb=="convert")format->setCurrentText(convertTarget);
    connect(profiles,QOverload<int>::of(&QComboBox::currentIndexChanged),&box,[&](int i){
        removeProfile->setEnabled(i>=4);
        if(i==0)apply(last);
        else if(i>=4)apply(settings.profiles()[profiles->currentData().toString()].toObject());
        else if(i>0){
            auto values=defaults;
            if(level->isEnabled())values["format"]=format->currentText();
            values["level"]=i==1?1:i==2?5:9;
            values["volume"]=volume->value();
            apply(values);
        }
    });
    connect(saveProfile,&QPushButton::clicked,&box,[&]{
        bool ok=false;
        auto id=QInputDialog::getText(&box,tr("Save profile"),tr("Profile name:"),QLineEdit::Normal,{},&ok).trimmed();
        if(!ok)return;
        auto all=settings.profiles();
        if(id.isEmpty()||id.size()>60||all.size()>=64||all.contains(id)||profiles->findText(id)>=0){
            notice(&box,tr("Choose a unique profile name (1–60 characters, up to 64 profiles)."));return;
        }
        all[id]=current();settings.setProfiles(all);reload(id);
    });
    connect(removeProfile,&QPushButton::clicked,&box,[&]{
        auto id=profiles->currentData().toString();if(id.isEmpty())return;
        if(QMessageBox::question(&box,tr("Remove"),tr("Remove this profile?"),QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
        auto all=settings.profiles();all.remove(id);settings.setProfiles(all);reload({});apply(last);
    });
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&box);
    buttons->button(QDialogButtonBox::Cancel)->setText(tr("Cancel"));
    layout->addRow(buttons);
    connect(buttons,&QDialogButtonBox::rejected,&box,&QDialog::reject);
    connect(buttons,&QDialogButtonBox::accepted,&box,[&]{
        if (pw->text()!=confirm->text()) { notice(&box,tr("Passwords do not match")); return; }
        if (!validLeaf(name->text().trimmed())) { notice(&box,tr("Invalid name")); return; }
        if(hide->isEnabled()&&!hide->isChecked()&&QMessageBox::question(&box,tr("Encryption"),
              tr("File names will be visible without a password. Continue?"),QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
        box.accept();
    });
    if (!box.exec()) { if(cli) qApp->exit(2); return; }
    settings.setCompression(multi,current());
    QString filename = name->text().trimmed();
    if(!filename.endsWith("."+extension(),Qt::CaseInsensitive))filename+="."+extension();
    QJsonObject req=current();req["op"]=format->currentText()=="iso"?"iso":verb=="convert"?"convert":"add";req["paths"]=QJsonArray::fromStringList(paths);
    req["dest"]=dest;req["name"]=filename;req["password"]=pw->text();
    if(verb=="convert" && sourcePw && !sourcePw->text().isEmpty())req["sourcePassword"]=sourcePw->text();
    if(!dict->isEnabled())req["dict"]=0;
    if(!method->isEnabled())req.remove("method");
    if(hide->isEnabled())req["hideNames"]=hide->isChecked();
    if(sfx->currentIndex())req["sfx"]=sfx->currentData().toString();
    if(req["op"]=="iso"){
        req.remove("sfx");req.remove("hideNames");req.remove("method");
        const int mode=isoMode->currentIndex();
        req["iso9660"]=mode!=2;req["udf"]=mode!=1;
        const QString boot=isoBoot->text().trimmed();
        if(!boot.isEmpty()){req["boot"]=boot;if(isoPlatform->currentIndex()==1)req["bootPlatform"]="efi";}
    }
    if(req["op"]=="convert"){req.remove("sfx");req["volume"]=0;}
    startJob(req,nullptr,cli);
    pw->clear(); confirm->clear(); if(sourcePw)sourcePw->clear();
}

void MainWindow::cliRun(const QString &verb,const QStringList &args) {
    if (verb=="open" && args.isEmpty()) return;
    bool adding=QStringList{"add","add-7z","add-zip","add-volume","add-iso","convert"}.contains(verb);
    if (args.isEmpty() || (!adding && args.size()!=1)) { qApp->exit(2); return; }
    QStringList paths;
    for (const auto &arg : args) {
        if (arg.isEmpty() || !QFileInfo::exists(arg) || (verb!="open" && QFileInfo(arg).isSymLink())) { qApp->exit(2); return; }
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
        dest += "/" + desktopFolder(paths.first());
        if (QFileInfo(dest).isSymLink() || !QDir().mkpath(dest)) {
            notice(this,tr("Invalid destination")); qApp->exit(2); return;
        }
    } else if (verb=="extract-to") {
        dest = QFileDialog::getExistingDirectory(this,tr("Extract to"),dest);
        if (dest.isEmpty()) { qApp->exit(2); return; }
    } else if (verb!="test" && verb!="extract-here") { qApp->exit(2); return; }
    startJob({{"op",verb=="test" ? "test" : "extract"},{"paths",QJsonArray{paths.first()}},{"dest",dest}},nullptr,true);
}
