#ifdef _WIN32
// Must precede every other include: Qt, the standard library and windows.h all
// publish min/max, and this translation unit uses std::min explicitly.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif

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

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// Only declared from Windows 8 on; the flag is a no-op for older systems.
#ifndef FIND_FIRST_EX_LARGE_FETCH
#define FIND_FIRST_EX_LARGE_FETCH 0x00000002
#endif
#else
#include <dirent.h>
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {
using contentcompare::Result;

#ifdef _WIN32
// Win32 replacement for the POSIX walk below. std::filesystem cannot express
// "never follow a reparse point" and cannot compare two directory entries by
// object identity, so the traversal is written directly on CreateFileW,
// GetFileInformationByHandle and FindFirstFileExW.
//
// Identity of an object is the pair (volume serial number, 64-bit file index)
// plus its attributes, size and both timestamps, i.e. the analogue of
// st_dev/st_ino/st_mode/st_size/st_mtim/st_ctim.
struct WinId {
    DWORD volume=0;        // st_dev
    ULONGLONG index=0;     // st_ino
    DWORD attributes=0;    // st_mode (directory / reparse / hidden)
    ULONGLONG size=0;      // st_size
    FILETIME modified{};   // st_mtim
    FILETIME created{};    // st_ctim
};
bool sameTime(const FILETIME &a,const FILETIME &b){
    return a.dwLowDateTime==b.dwLowDateTime && a.dwHighDateTime==b.dwHighDateTime;
}
bool same(const WinId &a,const WinId &b){
    return a.volume==b.volume && a.index==b.index && a.attributes==b.attributes && a.size==b.size &&
        sameTime(a.modified,b.modified) && sameTime(a.created,b.created);
}
bool isDirectory(const WinId &id){return (id.attributes&FILE_ATTRIBUTE_DIRECTORY)!=0;}
bool isReparse(const WinId &id){return (id.attributes&FILE_ATTRIBUTE_REPARSE_POINT)!=0;}
bool isRegular(const WinId &id){return !isDirectory(id) && !isReparse(id);}
struct Handle {
    HANDLE h=INVALID_HANDLE_VALUE;
    Handle()=default;
    explicit Handle(HANDLE value):h(value){}
    Handle(const Handle&)=delete;
    Handle& operator=(const Handle&)=delete;
    Handle(Handle &&other) noexcept:h(other.h){other.h=INVALID_HANDLE_VALUE;}
    Handle& operator=(Handle &&other) noexcept {
        if(this!=&other){if(h!=INVALID_HANDLE_VALUE)::CloseHandle(h);h=other.h;other.h=INVALID_HANDLE_VALUE;}
        return *this;
    }
    ~Handle(){if(h!=INVALID_HANDLE_VALUE)::CloseHandle(h);}
    bool valid() const {return h!=INVALID_HANDLE_VALUE;}
    HANDLE release(){const HANDLE value=h;h=INVALID_HANDLE_VALUE;return value;}
};
// "\\?\" form: no MAX_PATH limit, and the object manager does not silently
// normalise anything, so ".." and "." are rejected here instead of the kernel.
QString toExtended(const QString &path){
    if(path.isEmpty() || path.size()>32000 || path.contains(QChar::Null))return {};
    QString text=path;
    text.replace('\\','/');
    while(text.size()>3 && text.endsWith('/'))text.chop(1);
    QString head;
    if(text.startsWith("//")){
        if(text.size()<5)return {};
        head=QStringLiteral("\\\\?\\UNC\\");
        text=text.mid(2);
    }else{
        if(text.size()<3 || !text.at(0).isLetter() || text.at(1)!=':' || text.at(2)!='/')return {};
        head=QStringLiteral("\\\\?\\")+text.left(2).toUpper()+QChar('\\');
        text=text.mid(3);
    }
    QString result=head;
    const auto parts=text.split('/',Qt::SkipEmptyParts);
    for(int i=0;i<parts.size();++i){
        const QString &part=parts.at(i);
        if(part=="."||part=="..")return {};
        result+=part;
        if(i+1<parts.size())result+='\\';
    }
    return result;
}
const DWORD dirAccess=FILE_LIST_DIRECTORY|FILE_READ_ATTRIBUTES;
// FILE_FLAG_OPEN_REPARSE_POINT opens a link itself, FILE_FLAG_BACKUP_SEMANTICS
// is required to obtain a handle to a directory.
const DWORD noFollow=FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT;
HANDLE openNative(const QString &native,DWORD access,DWORD flags){
    if(native.isEmpty())return INVALID_HANDLE_VALUE;
    return ::CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()),access,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,flags,nullptr);
}
bool statHandle(HANDLE handle,WinId &out){
    BY_HANDLE_FILE_INFORMATION info{};
    if(handle==INVALID_HANDLE_VALUE || !::GetFileInformationByHandle(handle,&info))return false;
    out.volume=info.dwVolumeSerialNumber;
    out.index=(static_cast<ULONGLONG>(info.nFileIndexHigh)<<32)|info.nFileIndexLow;
    out.attributes=info.dwFileAttributes;
    out.size=(static_cast<ULONGLONG>(info.nFileSizeHigh)<<32)|info.nFileSizeLow;
    out.modified=info.ftLastWriteTime;
    out.created=info.ftCreationTime;
    return true;
}
// fstatat analogue: open the leaf without following it, then read its identity.
bool statAt(const QString &absolutePath,WinId &out){
    if(absolutePath.contains(QChar::Null))return false;
    Handle file(openNative(toExtended(absolutePath),FILE_READ_ATTRIBUTES,noFollow));
    return file.valid() && statHandle(file.h,out);
}
// The analogue of O_RDONLY|O_NOFOLLOW: a reparse point, a directory or any
// other non-regular object never yields a handle to read content from.
HANDLE openRead(const QString &absolutePath){
    Handle file(openNative(toExtended(absolutePath),GENERIC_READ,noFollow|FILE_FLAG_SEQUENTIAL_SCAN));
    WinId id{};
    if(!file.valid() || !statHandle(file.h,id) || !isRegular(id))return INVALID_HANDLE_VALUE;
    return file.release();
}
// Resolve each component from the volume root. Every step is opened with
// FILE_FLAG_OPEN_REPARSE_POINT and must be a real directory, so no symbolic
// link, junction or other reparse point is ever traversed; the returned handle
// is the pinned final directory.
Handle openFolder(const QString &path){
    const QString native=toExtended(path);
    if(native.isEmpty())return Handle();
    QString head;
    int begin=0;
    if(native.startsWith(QStringLiteral("\\\\?\\UNC\\"))){
        // \\?\UNC\server\share\ is the root of a network share.
        begin=8;
        int separators=0;
        while(begin<native.size() && separators<2){
            if(native.at(begin)=='\\')++separators;
            ++begin;
        }
        if(separators<1)return Handle();
        head=native.left(begin);
    }else{
        if(native.size()<7)return Handle();
        head=native.left(7); // volume prefix: four chars then drive colon and separator
        begin=7;
    }
    Handle current(openNative(head,dirAccess,noFollow));
    WinId id{};
    if(!current.valid() || !statHandle(current.h,id) || isReparse(id) || !isDirectory(id))return Handle();
    while(begin<native.size()){
        const int separator=native.indexOf('\\',begin);
        const int stop=separator<0?native.size():separator;
        const QString part=native.mid(begin,stop-begin);
        if(part.isEmpty() || part=="." || part=="..")return Handle();
        Handle next(openNative(native.left(stop),dirAccess,noFollow));
        WinId now{};
        if(!next.valid() || !statHandle(next.h,now) || isReparse(now) || !isDirectory(now))return Handle();
        current=std::move(next);
        begin=stop+1;
    }
    return current;
}
struct ReadBuffer : std::streambuf {
    explicit ReadBuffer(HANDLE handle):handle(handle){}
    HANDLE handle;
    std::streamsize xsgetn(char *buf,std::streamsize n) override {
        std::streamsize pos=0;
        while(pos<n){
            DWORD want=static_cast<DWORD>(n-pos);
            if(want>1024*1024)want=1024*1024;
            DWORD got=0;
            if(!::ReadFile(handle,buf+pos,want,&got,nullptr))throw std::ios_base::failure("read");
            if(!got)break;
            pos+=got;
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
    QHash<QString,WinId> files;
    WinId root{};
    explicit Side(Panel *panel,bool tree):path(panel->model()->path()){
        if(tree)return;
        auto *model=panel->model();
        for(int i=0;i<model->rowCount();++i)files.insert(model->entryAt(i).name,{});
    }
    bool limit=false;
    // Collect by relative name. The Win32 API has no directory cursor that a
    // handle owns, so the pinned handle is re-verified around the listing and
    // every entry is opened again by name for its identity. On the return pass
    // every recorded object is re-checked, including the directories.
    bool scan(HANDLE dir,const QString &absolutePath,const QString &prefix,int depth,bool hidden,
              bool verify,const std::atomic_bool &cancel,int &count,int &chars){
        WinId before{};
        if(!statHandle(dir,before))return false;
        const QString native=toExtended(absolutePath);
        if(native.isEmpty())return false;
        const QString pattern=native.endsWith('\\')?native+QChar('*'):native+QStringLiteral("\\*");
        WIN32_FIND_DATAW found{};
        const HANDLE raw=::FindFirstFileExW(reinterpret_cast<LPCWSTR>(pattern.utf16()),FindExInfoBasic,
            &found,FindExSearchNameMatch,nullptr,FIND_FIRST_EX_LARGE_FETCH);
        if(raw==INVALID_HANDLE_VALUE)return ::GetLastError()==ERROR_FILE_NOT_FOUND;
        struct Finder {
            HANDLE handle;
            ~Finder(){::FindClose(handle);}
        } finder{raw};
        const auto take=[&](const QString &leaf)->bool {
            if(cancel || leaf=="." || leaf=="..")return !cancel;
            WinId st{};
            if(!statAt(QDir(absolutePath).filePath(leaf),st) ||
               isReparse(st) || (!isDirectory(st) && !isRegular(st)))return false;
            const auto relative=prefix+leaf;
            if(verify){
                const auto expected=files.constFind(relative);
                if(expected==files.cend() || !same(st,expected.value()))return false;
            }else files.insert(relative,st);
            if(!isDirectory(st))return true;
            const QString childPath=QDir(absolutePath).filePath(leaf);
            Handle child(openNative(toExtended(childPath),dirAccess,noFollow));
            WinId now{};
            if(!child.valid() || !statHandle(child.h,now) || !same(st,now) ||
               !scan(child.h,childPath,relative+'/',depth+1,hidden,verify,cancel,count,chars) ||
               !statHandle(child.h,now) || !same(st,now))return false;
            return true;
        };
        while(!cancel){
            const QString leaf=QString::fromWCharArray(found.cFileName);
            // Same rule as the POSIX dot-name test, plus the Windows attribute.
            const bool skip=(found.dwFileAttributes&FILE_ATTRIBUTE_HIDDEN) || leaf.startsWith('.');
            if(leaf!="." && leaf!=".." && (hidden || !skip)){
                if(++count>50000 || depth>128 ||
                   QDir(path).filePath(prefix+leaf).toUtf8().size()>=4096 ||
                   (chars+=(prefix+leaf).size())>8*1024*1024){limit=true;return false;}
                if(!take(leaf))return false;
            }
            if(!::FindNextFileW(raw,&found))break;
        }
        if(cancel)return false;
        const DWORD error=::GetLastError();
        if(error!=ERROR_NO_MORE_FILES)return false;
        WinId after{};
        return statHandle(dir,after) && same(before,after);
    }
    bool inspect(const Handle &dir,const QString &absolutePath,bool verify,const std::atomic_bool &cancel,
                 bool tree,bool hidden){
        WinId st{};
        if(!dir.valid() || !statHandle(dir.h,st) || (verify && !same(root,st)))return false;
        if(!verify)root=st;
        if(tree){
            if(!verify)files.clear();
            int count=0,chars=0;
            return scan(dir.h,absolutePath,{},1,hidden,verify,cancel,count,chars) &&
                   count==files.size() && statHandle(dir.h,st) && same(root,st);
        }
        for(auto it=files.begin();it!=files.end();++it){
            const auto &name=it.key();
            if(cancel || name=="." || name==".." || name.contains('/') || name.contains('\\') ||
               name.contains(QChar::Null))return false;
            WinId now{};
            if(!statAt(QDir(absolutePath).filePath(name),now) || isReparse(now) ||
               (!isDirectory(now) && !isRegular(now)) || (verify && !same(now,it.value())))return false;
            if(!verify)it.value()=now;
        }
        return true;
    }
};
bool unchanged(HANDLE handle,const WinId &expected){
    WinId now{};
    return handle!=INVALID_HANDLE_VALUE && statHandle(handle,now) && same(expected,now);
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
    static Handle openMember(HANDLE root,const Side &side,const QString &path){
        const auto cut=path.lastIndexOf('/');
        if(!unchanged(root,side.root))return Handle();
        if(cut<0)return Handle(openRead(QDir(side.path).filePath(path)));
        // A replaced parent must be rejected before the leaf is opened.
        Handle parent(openFolder(QDir(side.path).filePath(path.left(cut))));
        if(!parent.valid() || !unchanged(parent.h,side.files.value(path.left(cut))))return Handle();
        return Handle(openRead(QDir(side.path).filePath(path)));
    }
    void run(){
        Handle l(openFolder(left.path)),r(openFolder(right.path));
        if(tree)progress=-1;
        if(!left.inspect(l,left.path,false,cancel,tree,hidden) ||
           !right.inspect(r,right.path,false,cancel,tree,hidden))return;
        int index=0;
        const int count=qMax(1,left.files.size());
        for(auto it=left.files.cbegin();it!=left.files.cend();++it,++index){
            if(cancel)return;
            progress=int(1000.0*index/count);
            const auto &name=it.key();
            const auto peer=right.files.constFind(name);
            const auto &a=it.value();
            if(peer==right.files.cend() || isDirectory(a)!=isDirectory(*peer)){
                differences.insert(name);continue;
            }
            if(isDirectory(a))continue;
            const auto &b=*peer;
            if(a.size!=b.size){differences.insert(name);continue;}
            Handle f(openMember(l.h,left,name)),g(openMember(r.h,right,name));
            if(!unchanged(f.h,a) || !unchanged(g.h,b))return;
            ReadBuffer bufA(f.h),bufB(g.h);
            std::istream inA(&bufA),inB(&bufB);
            auto result=contentcompare::compare(inA,inB,a.size,b.size,[&](quint64 done,quint64 total){
                progress=int(1000.0*(index+(total?double(done)/total:0.0))/count);
                return !cancel.load();
            });
            if(result==Result::error || result==Result::cancelled || !unchanged(f.h,a) ||
               !unchanged(g.h,b))return;
            if(result==Result::different)differences.insert(name);
        }
        for(auto it=right.files.cbegin();it!=right.files.cend();++it){
            if(cancel)return;
            if(!left.files.contains(it.key()))differences.insert(it.key());
        }
        Handle finalL(openFolder(left.path)),finalR(openFolder(right.path));
        if(tree){progress=-1;ordered=differences.values();ordered.sort();}
        ok=left.inspect(finalL,left.path,true,cancel,tree,hidden) &&
           right.inspect(finalR,right.path,true,cancel,tree,hidden);
    }
};
// Re-check one row of the result table against the recorded identities.
bool stillCurrent(const Side &s,const QString &parent,const QString &leaf,const QString &path){
    Handle base(openFolder(s.path));
    if(!unchanged(base.h,s.root))return false;
    if(!s.files.contains(path)){
        // The nearest common ancestor must still have the same children.
        QString ancestor=parent;
        while(!ancestor.isEmpty() && !s.files.contains(ancestor)){
            const int pos=ancestor.lastIndexOf('/');
            ancestor=pos<0?QString():ancestor.left(pos);
        }
        if(ancestor.isEmpty())return true;
        const auto expected=s.files.value(ancestor);
        if(!isDirectory(expected))return true;
        Handle container(openFolder(QDir(s.path).filePath(ancestor)));
        return unchanged(container.h,expected);
    }
    const QString folder=parent.isEmpty()?s.path:QDir(s.path).filePath(parent);
    Handle dir(openFolder(folder));
    WinId st{};
    return unchanged(dir.h,parent.isEmpty()?s.root:s.files.value(parent)) &&
        statAt(QDir(folder).filePath(leaf),st) && same(st,s.files.value(path));
}
#else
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
bool isDirectory(const struct stat &st){return S_ISDIR(st.st_mode);}
// Re-check a row of the result table against the recorded identities.
bool stillCurrent(const Side &s,const QString &parent,const QString &leaf,const QString &path){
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
    const QString folder=parent.isEmpty()?s.path:QDir(s.path).filePath(parent);
    Fd dir(openFolder(folder));struct stat st{};
    return unchanged(dir.fd,parent.isEmpty()?s.root:s.files.value(parent))&&
        !::fstatat(dir.fd,QFile::encodeName(leaf).constData(),&st,AT_SYMLINK_NOFOLLOW)&&
        same(st,s.files.value(path));
}
#endif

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
        return labels.at(isDirectory(*a)!=isDirectory(*b)?2:3);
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
            auto current=[&](const Side &s){return stillCurrent(s,parent,leaf,path);};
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