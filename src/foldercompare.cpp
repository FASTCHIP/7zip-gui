#include "mainwindow.h"
#include "panel.h"
#include "filemodel.h"
#include "contentcompare.h"
#include "settings.h"
#include <QDir>
#include <QHeaderView>
#include <QTableView>
#include <QDialogButtonBox>
#include <QDialog>
#include <dirent.h>
#include <memory>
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
    explicit Side(Panel *panel,bool tree):path(panel->model()->path()){
        if(tree)return;
        auto *model=panel->model();
        for(int i=0;i<model->rowCount();++i)files.insert(model->entryAt(i).name,{});
    }
    bool limit=false;
    // Collect by relative name from pinned directories. On the return pass
    // re-check every recorded object, including the directories themselves.
    bool scan(int fd,const QString &prefix,int depth,bool hidden,bool verify,
              const std::atomic_bool &cancel,int &count,int &chars){
        const int copy=::openat(fd,".",O_DIRECTORY|O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
        if(copy<0)return false;
        DIR *raw=::fdopendir(copy);
        if(!raw){::close(copy);return false;}
        auto closeDir=[](DIR *d){::closedir(d);};
        std::unique_ptr<DIR,decltype(closeDir)> dir(raw,closeDir);
        while(!cancel){
            errno=0;
            const auto *entry=::readdir(raw);
            if(!entry)return errno==0;
            const QByteArray name(entry->d_name);
            if(name=="."||name==".."||(!hidden&&name.startsWith('.')))continue;
            const auto leaf=QFile::decodeName(name);
            if(QFile::encodeName(leaf)!=name)return false;
            const auto relative=prefix+leaf;
            if(++count>50000||depth>128||QFile::encodeName(QDir(path).filePath(relative)).size()>=4096||
               (chars+=relative.size())>8*1024*1024){limit=true;return false;}
            struct stat st{};
            if(::fstatat(fd,name.constData(),&st,AT_SYMLINK_NOFOLLOW)||
               (!S_ISREG(st.st_mode)&&!S_ISDIR(st.st_mode)))return false;
            if(verify){
                const auto expected=files.constFind(relative);
                if(expected==files.cend()||!same(st,expected.value()))return false;
            }else files.insert(relative,st);
            if(S_ISDIR(st.st_mode)){
                Fd child(::openat(fd,name.constData(),O_DIRECTORY|O_RDONLY|O_CLOEXEC|O_NOFOLLOW));
                struct stat now{};
                if(child.fd<0||::fstat(child.fd,&now)||!same(st,now)||
                   !scan(child.fd,relative+'/',depth+1,hidden,verify,cancel,count,chars)||
                   ::fstat(child.fd,&now)||!same(st,now))return false;
            }
        }
        return false;
    }
    bool inspect(int fd,bool verify,const std::atomic_bool &cancel,bool tree,bool hidden){
        struct stat st{};
        if(fd<0 || ::fstat(fd,&st) || (verify&&!same(root,st)))return false;
        if(!verify)root=st;
        if(tree){
            if(!verify)files.clear();
            int count=0,chars=0;
            return scan(fd,{},1,hidden,verify,cancel,count,chars)&&count==files.size()&&
                   !::fstat(fd,&st)&&same(root,st);
        }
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
    const bool tree,hidden;
    QStringList ordered;
    Task(Panel *a,Panel *b,bool recurse):left(a,recurse),right(b,recurse),tree(recurse),
        hidden(Sez7::Settings::instance().showHiddenFiles()){}
    static int openMember(int root,const Side &side,const QString &path){
        const auto cut=path.lastIndexOf('/');
        const int flags=O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK;
        if(cut<0)return ::openat(root,QFile::encodeName(path).constData(),flags);
        // O_NOFOLLOW on the leaf alone would allow traversal of a replaced parent.
        Fd parent(openFolder(QDir(side.path).filePath(path.left(cut))));
        if(parent.fd<0||!unchanged(parent.fd,side.files.value(path.left(cut))))return -1;
        return ::openat(parent.fd,QFile::encodeName(path.mid(cut+1)).constData(),flags);
    }
    void run(){
        Fd l(openFolder(left.path)),r(openFolder(right.path));
        if(tree)progress=-1;
        if(!left.inspect(l.fd,false,cancel,tree,hidden)||!right.inspect(r.fd,false,cancel,tree,hidden))return;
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
            Fd f(openMember(l.fd,left,name)),g(openMember(r.fd,right,name));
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
        if(tree){progress=-1;ordered=differences.values();ordered.sort();}
        ok=left.inspect(finalL.fd,true,cancel,tree,hidden)&&right.inspect(finalR.fd,true,cancel,tree,hidden);
    }
};

// Keep a single implicitly shared snapshot, not one widget item per cell.
class Differences final : public QAbstractTableModel {
    const QStringList paths,labels,headers;
    const Side left,right;
public:
    Differences(const Task &task,QStringList labels,QStringList headers,QObject *parent)
        :QAbstractTableModel(parent),paths(task.ordered),labels(labels),headers(headers),
         left(task.left),right(task.right){}
    int rowCount(const QModelIndex &p={}) const override {return p.isValid()?0:paths.size();}
    int columnCount(const QModelIndex &p={}) const override {return p.isValid()?0:2;}
    QVariant headerData(int i,Qt::Orientation o,int role) const override {
        if(role==Qt::DisplayRole&&o==Qt::Horizontal)return headers.value(i);
        return {};
    }
    QVariant data(const QModelIndex &index,int role) const override {
        if(!index.isValid()||role!=Qt::DisplayRole)return {};
        const auto &path=paths.at(index.row());
        if(!index.column())return path;
        const auto a=left.files.constFind(path),b=right.files.constFind(path);
        if(a==left.files.cend())return labels.at(1);
        if(b==right.files.cend())return labels.at(0);
        return labels.at(S_ISDIR(a->st_mode)!=S_ISDIR(b->st_mode)?2:3);
    }
};
}

void MainWindow::compareFolderContents(bool recursive){
    auto ready=[this]{return m_right->isVisible() && m_left->model()->archivePath().isEmpty() &&
        m_right->model()->archivePath().isEmpty() && !m_left->model()->recursive() && !m_right->model()->recursive();};
    if(!ready() || findChild<QDialog*>("contentProgress") || findChild<QTableView*>("treeDifferences"))return;
    Task task(m_left,m_right,recursive);
    QDialog dialog(this);
    dialog.setObjectName("contentProgress");
    dialog.setWindowTitle(recursive?tr("Compare including subfolders"):tr("Compare folders by content"));
    auto *box=new QVBoxLayout(&dialog);
    box->addWidget(new QLabel(tr("Comparing files in both panels…"),&dialog));
    auto *bar=new QProgressBar(&dialog);bar->setRange(0,1000);bar->setValue(0);box->addWidget(bar);
    auto *stop=new QPushButton(tr("Cancel"),&dialog);box->addWidget(stop);
    connect(stop,&QPushButton::clicked,&dialog,&QDialog::reject);
    connect(&dialog,&QDialog::rejected,&dialog,[&]{task.cancel=true;});
    bool stale=false;
    for(auto *panel:{m_left,m_right})connect(panel->model(),&QAbstractItemModel::modelReset,&dialog,[&]{stale=true;task.cancel=true;});
    QTimer tick;connect(&tick,&QTimer::timeout,&dialog,[&]{
        const int value=task.progress.load();
        bar->setRange(0,value<0?0:1000);
        if(value>=0)bar->setValue(value);
    });tick.start(80);
    std::unique_ptr<QThread> thread(QThread::create([&]{task.run();}));
    connect(thread.get(),&QThread::finished,&dialog,&QDialog::accept,Qt::QueuedConnection);
    thread->start();
    if(dialog.exec()!=QDialog::Accepted)task.cancel=true;
    thread->wait();
    if(task.cancel&&!stale){statusBar()->showMessage(tr("Comparison cancelled."));return;}
    if(task.left.limit||task.right.limit){
        statusBar()->showMessage(tr("Comparison limit reached: depth, entry count or path length. No results applied."));return;
    }
    if(stale||!task.ok||!ready()||task.left.path!=m_left->model()->path()||task.right.path!=m_right->model()->path()){
        statusBar()->showMessage(tr("Comparison stopped: changed, unreadable or unsupported entry. Check for links and refresh both panels."));return;
    }
    if(recursive){
        if(task.ordered.isEmpty()){
            statusBar()->showMessage(task.hidden?tr("No differences found, including subfolders."):
                tr("No differences found in visible items, including subfolders."));
            return;
        }
        auto *report=new QDialog(this);
        report->setAttribute(Qt::WA_DeleteOnClose);
        report->setWindowModality(Qt::WindowModal);
        report->setWindowTitle(tr("Folder differences: %1").arg(task.ordered.size()));
        report->resize(760,440);
        auto *layout=new QVBoxLayout(report);
        auto *hint=new QLabel(tr("Double-click a row to locate the item in the panels."),report);
        hint->setWordWrap(true);layout->addWidget(hint);
        auto *table=new QTableView(report);
        table->setObjectName("treeDifferences");
        table->setModel(new Differences(task,{tr("Only on the left"),tr("Only on the right"),
            tr("Different type"),tr("Different content")},{tr("Relative path"),tr("Difference")},table));
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setSelectionMode(QAbstractItemView::SingleSelection);
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->setAlternatingRowColors(true);
        table->setTextElideMode(Qt::ElideMiddle);
        table->horizontalHeader()->setSectionResizeMode(0,QHeaderView::Stretch);
        table->horizontalHeader()->setSectionResizeMode(1,QHeaderView::ResizeToContents);
        table->verticalHeader()->hide();layout->addWidget(table);
        if(!task.hidden)layout->addWidget(new QLabel(tr("Visible items only. Hidden items were excluded."),report));
        auto *buttons=new QDialogButtonBox(QDialogButtonBox::Close,report);
        buttons->button(QDialogButtonBox::Close)->setText(tr("Close"));
        layout->addWidget(buttons);
        connect(buttons,&QDialogButtonBox::rejected,report,&QDialog::reject);
        connect(table,&QTableView::doubleClicked,report,
                [this,report,ready,l=task.left,r=task.right](const QModelIndex &index){
            if(!index.isValid())return;
            const auto path=index.sibling(index.row(),0).data().toString();
            const int cut=path.lastIndexOf('/');
            const auto parent=cut<0?QString():path.left(cut);
            const auto leaf=path.mid(cut+1);
            auto directory=[&](const Side &s){return parent.isEmpty()?s.path:QDir(s.path).filePath(parent);};
            auto current=[&](const Side &s){
                Fd base(openFolder(s.path));if(!unchanged(base.fd,s.root))return false;
                if(!s.files.contains(path)){
                    // The nearest common ancestor must still have the same children.
                    QString ancestor=parent;
                    while(!ancestor.isEmpty()&&!s.files.contains(ancestor)){
                        const int pos=ancestor.lastIndexOf('/');
                        ancestor=pos<0?QString():ancestor.left(pos);
                    }
                    if(ancestor.isEmpty())return true;
                    const auto expected=s.files.value(ancestor);
                    if(!S_ISDIR(expected.st_mode))return true;
                    Fd container(openFolder(QDir(s.path).filePath(ancestor)));
                    return unchanged(container.fd,expected);
                }
                Fd dir(openFolder(directory(s)));struct stat st{};
                return unchanged(dir.fd,parent.isEmpty()?s.root:s.files.value(parent))&&
                    !::fstatat(dir.fd,QFile::encodeName(leaf).constData(),&st,AT_SYMLINK_NOFOLLOW)&&
                    same(st,s.files.value(path));
            };
            const bool onLeft=l.files.contains(path),onRight=r.files.contains(path);
            const bool valid=ready()&&m_left->model()->path()==l.path&&m_right->model()->path()==r.path&&current(l)&&current(r);
            report->accept();
            if(!valid||(onLeft&&!m_left->revealLocal(directory(l),leaf))||
                      (onRight&&!m_right->revealLocal(directory(r),leaf))){
                statusBar()->showMessage(tr("Source changed during operation."));return;
            }
            (onLeft?m_left:m_right)->focusView();
        });
        table->setCurrentIndex(table->model()->index(0,0));report->show();return;
    }
    const int left=m_left->selectNames(task.differences);
    const int right=m_right->selectNames(task.differences);
    statusBar()->showMessage(tr("Content differences: left %1, right %2. Subfolders not scanned.").arg(left).arg(right));
}
