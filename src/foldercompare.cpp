#include "mainwindow.h"
#include "panel.h"
#include "filemodel.h"
#include "contentcompare.h"
#include <QDialog>
#include <QFile>
#include <QHash>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QSet>
#include <QStatusBar>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>
#include <atomic>
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
using contentcompare::Result;
struct Fd {
    int fd=-1;
    explicit Fd(int value):fd(value){}
    Fd(const Fd&)=delete;
    Fd& operator=(const Fd&)=delete;
    ~Fd(){if(fd>=0) ::close(fd);}
};
// Resolve each component from a pinned directory, never through a symlink.
int openFolder(const QString &path){
    const auto flags=O_DIRECTORY|O_RDONLY|O_CLOEXEC|O_NOFOLLOW;
    if(!path.startsWith('/') || path.contains(QChar::Null))return -1;
    int fd=::open("/",flags);
    for(const auto &part:path.split('/',Qt::SkipEmptyParts)){
        if(fd<0)break;
        Fd previous(fd);
        if(part=="..")return -1;
        fd=::openat(previous.fd,QFile::encodeName(part).constData(),flags);
    }
    return fd;
}
bool same(const struct stat &a,const struct stat &b){
    return a.st_dev==b.st_dev && a.st_ino==b.st_ino && a.st_mode==b.st_mode && a.st_size==b.st_size &&
        a.st_mtim.tv_sec==b.st_mtim.tv_sec && a.st_mtim.tv_nsec==b.st_mtim.tv_nsec &&
        a.st_ctim.tv_sec==b.st_ctim.tv_sec && a.st_ctim.tv_nsec==b.st_ctim.tv_nsec;
}
struct ReadBuffer : std::streambuf {
    explicit ReadBuffer(int fd):fd(fd){}
    int fd;
    std::streamsize xsgetn(char *buf,std::streamsize n) override {
        std::streamsize pos=0;
        while(pos<n){
            const auto num=::read(fd,buf+pos,n-pos);
            if(num<0 && errno==EINTR)continue;
            if(num<0)throw std::ios_base::failure("read");
            if(!num)break;
            pos+=num;
        }
        return pos;
    }
    int_type underflow() override {
        char c;
        return xsgetn(&c,1)==1 ? traits_type::to_int_type(c) : traits_type::eof();
    }
};
struct Side {
    QString path;
    QHash<QString,struct stat> files;
    struct stat root{};
    explicit Side(Panel *panel):path(panel->model()->path()){
        auto *model=panel->model();
        for(int i=0;i<model->rowCount();++i)files.insert(model->entryAt(i).name,{});
    }
    bool inspect(int fd,bool verify,const std::atomic_bool &cancel){
        struct stat st{};
        if(fd<0 || ::fstat(fd,&st) || (verify&&!same(root,st)))return false;
        if(!verify)root=st;
        for(auto it=files.begin();it!=files.end();++it){
            const auto &name=it.key();
            if(cancel || name=="." || name==".." || name.contains('/') || name.contains(QChar::Null))return false;
            if(::fstatat(fd,QFile::encodeName(name).constData(),&st,AT_SYMLINK_NOFOLLOW) ||
               (!S_ISREG(st.st_mode)&&!S_ISDIR(st.st_mode)) || (verify&&!same(st,it.value())))return false;
            if(!verify)it.value()=st;
        }
        return true;
    }
};
bool unchanged(int fd,const struct stat &expected){
    struct stat st{};
    return fd>=0 && ::fstat(fd,&st)==0 && same(expected,st);
}
struct Task {
    Side left,right;
    QSet<QString> differences;
    std::atomic_bool cancel{false};
    std::atomic_int progress{0};
    bool ok=false;
    Task(Panel *a,Panel *b):left(a),right(b){}
    void run(){
        Fd l(openFolder(left.path)),r(openFolder(right.path));
        if(!left.inspect(l.fd,false,cancel)||!right.inspect(r.fd,false,cancel))return;
        int index=0;
        const int count=qMax(1,left.files.size());
        for(auto it=left.files.cbegin();it!=left.files.cend();++it,++index){
            if(cancel)return;
            progress=int(1000.0*index/count);
            const auto &name=it.key();
            const auto peer=right.files.constFind(name);
            const auto &a=it.value();
            if(peer==right.files.cend() || S_ISDIR(a.st_mode)!=S_ISDIR(peer->st_mode)){
                differences.insert(name);continue;
            }
            if(S_ISDIR(a.st_mode))continue;
            const auto &b=peer.value();
            if(a.st_size!=b.st_size){differences.insert(name);continue;}
            const auto key=QFile::encodeName(name);
            const int flags=O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK;
            Fd f(::openat(l.fd,key.constData(),flags)),g(::openat(r.fd,key.constData(),flags));
            if(!unchanged(f.fd,a)||!unchanged(g.fd,b))return;
            ReadBuffer bufA(f.fd),bufB(g.fd);
            std::istream inA(&bufA),inB(&bufB);
            auto result=contentcompare::compare(inA,inB,a.st_size,b.st_size,[&](quint64 done,quint64 total){
                progress=int(1000.0*(index+(total?double(done)/total:0.0))/count);
                return !cancel.load();
            });
            if(result==Result::error||result==Result::cancelled||!unchanged(f.fd,a)||!unchanged(g.fd,b))return;
            if(result==Result::different)differences.insert(name);
        }
        for(auto it=right.files.cbegin();it!=right.files.cend();++it){
            if(cancel)return;
            if(!left.files.contains(it.key()))differences.insert(it.key());
        }
        Fd finalL(openFolder(left.path)),finalR(openFolder(right.path));
        ok=left.inspect(finalL.fd,true,cancel)&&right.inspect(finalR.fd,true,cancel);
    }
};
}

void MainWindow::compareFolderContents(){
    auto ready=[this]{return m_right->isVisible() && m_left->model()->archivePath().isEmpty() &&
        m_right->model()->archivePath().isEmpty() && !m_left->model()->recursive() && !m_right->model()->recursive();};
    if(!ready() || findChild<QDialog*>("contentProgress"))return;
    Task task(m_left,m_right);
    QDialog dialog(this);
    dialog.setObjectName("contentProgress");
    dialog.setWindowTitle(tr("Compare folders by content"));
    auto *box=new QVBoxLayout(&dialog);
    box->addWidget(new QLabel(tr("Comparing files in both panels…"),&dialog));
    auto *bar=new QProgressBar(&dialog);bar->setRange(0,1000);bar->setValue(0);box->addWidget(bar);
    auto *stop=new QPushButton(tr("Cancel"),&dialog);box->addWidget(stop);
    connect(stop,&QPushButton::clicked,&dialog,&QDialog::reject);
    connect(&dialog,&QDialog::rejected,&dialog,[&]{task.cancel=true;});
    bool stale=false;
    for(auto *panel:{m_left,m_right})connect(panel->model(),&QAbstractItemModel::modelReset,&dialog,[&]{stale=true;task.cancel=true;});
    QTimer tick;connect(&tick,&QTimer::timeout,&dialog,[&]{bar->setValue(task.progress.load());});tick.start(80);
    std::unique_ptr<QThread> thread(QThread::create([&]{task.run();}));
    connect(thread.get(),&QThread::finished,&dialog,&QDialog::accept,Qt::QueuedConnection);
    thread->start();
    if(dialog.exec()!=QDialog::Accepted)task.cancel=true;
    thread->wait();
    if(task.cancel&&!stale){statusBar()->showMessage(tr("Comparison cancelled."));return;}
    if(stale||!task.ok||!ready()||task.left.path!=m_left->model()->path()||task.right.path!=m_right->model()->path()){
        statusBar()->showMessage(tr("Comparison stopped: changed, unreadable or unsupported entry. Check for links and refresh both panels."));return;
    }
    const int left=m_left->selectNames(task.differences);
    const int right=m_right->selectNames(task.differences);
    statusBar()->showMessage(tr("Content differences: left %1, right %2. Subfolders not scanned.").arg(left).arg(right));
}
