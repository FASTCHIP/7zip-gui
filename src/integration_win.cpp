#include "mainwindow.h"

#include "desktopqt.h"

#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QLabel>
#include <QPushButton>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>
#include <QVBoxLayout>
#include <cstdlib>
#include <cstring>

// Windows replacement for src/integration.cpp plus the parts of the
// packaging/context-menu/desktop.c ABI (GLib) that the GUI still calls.
// A portable build installs nothing: no registry writes, no associations and
// no file-manager extensions. Only the in-process context menu uses the
// helpers below.

namespace {

// Same labels as packaging/context-menu/desktop.c.in, matching sz_commands.
const char *const kEnTitles[]={
    "Add to archive…","Quick compress to 7z","Quick compress to ZIP",
    "Split archive into volumes…","Split file without compression…",
    "Combine parts (.001)…","Extract here","Extract to subfolder",
    "Extract to…","Test","Open in 7zip-gui"};
const char *const kRuTitles[]={
    "Добавить к архиву…","Быстро сжать в 7z","Быстро сжать в ZIP",
    "Создать многотомный архив…","Разделить файл без сжатия…",
    "Объединить части (.001)…","Распаковать здесь","Распаковать в подпапку",
    "Распаковать в…","Тестировать","Открыть в 7zip-gui"};
constexpr int kTitleCount=int(sizeof(kEnTitles)/sizeof(kEnTitles[0]));

// A name we are willing to hand to the filesystem. Rejects "." and "..", path
// separators and the characters Windows still forbids in a file name.
bool validName(const QString &name){
    if(name.isEmpty()||name==QStringLiteral(".")||name==QStringLiteral(".."))return false;
    for(const QChar c:name){
        if(c==QLatin1Char('/')||c==QLatin1Char('\\')||c==QLatin1Char(':')||c==QLatin1Char('*')||
           c==QLatin1Char('?')||c==QLatin1Char('"')||c==QLatin1Char('<')||c==QLatin1Char('>')||
           c==QLatin1Char('|')||c.unicode()<0x20)return false;
    }
    // Windows silently drops a trailing dot or space, so such names collide.
    const QChar last=name.at(name.size()-1);
    return last!=QLatin1Char('.')&&last!=QLatin1Char(' ');
}

// Basename without the last extension, unless the path itself is a directory.
QString folderStem(const QString &path){
    const QFileInfo info(path);
    QString name=info.fileName();
    const int dot=name.lastIndexOf(QLatin1Char('.'));
    if(dot>0&&!info.isDir())name.truncate(dot);
    if(!validName(name))return QStringLiteral("archive");
    return name;
}

// Collision key: Windows path comparison ignores the separator spelling and case.
QString pathKey(const QString &path){
    return QDir::cleanPath(path).toLower();
}

// Extensions that sz_actions treats as archives; mirrors the list CMake passes
// to desktop.c.in on Linux.
bool knownArchiveExt(const QString &suffix){
    static const QSet<QString> known=[]{
        const char *const list[]={".7z",".zip",".rar",".tar",".gz",".tgz",".bz2",".xz",".zst",
            ".lzma",".tbz2",".cpio",".ar",".deb",".rpm",".iso",".fat",".ntfs",".ext4",".vhd",
            ".dmg",".cab",".nsis",".chm",".apm",".wim",".arj",".lzh",".lha",".z",".taz",".txz",
            ".tzst",".zstd",".bzip2",".gzip",".msi",".msp",".vhdx",".avhdx",".vdi",".vmdk",
            ".qcow",".qcow2",".ext",".ext2",".ext3",".hfs",".hfsx",".apfs",".squashfs",".cramfs",
            ".udf",".xar",".pkg",".xip",".img",".mbr",".gpt",".scap",".uefif",".001",".esd",
            ".swm",".ova",".br",".lz4",".lz"};
        QSet<QString> set;
        for(const char *ext:list)set.insert(QString::fromLatin1(ext));
        return set;
    }();
    return known.contains(suffix);
}

// Menu label shortening borrowed from desktop.c: keep the head and the tail.
QString displayLabel(const QString &text){
    const int count=text.size();
    const bool elide=count>72;
    QString out;
    out.reserve(count+1);
    for(int i=0;i<count;++i){
        if(elide&&i==44)out+=QChar(0x2026);
        if(elide&&i>=44&&i<count-24)continue;
        const QChar c=text.at(i);
        if(c.category()==QChar::Other_Control||c.category()==QChar::Other_Format){
            out+=QLatin1Char(' ');
            continue;
        }
        out+=c;
    }
    if(!out.isEmpty()&&out.at(out.size()-1).isHighSurrogate())out.chop(1);
    return out;
}

char *duplicateUtf8(const QString &text){
    const QByteArray utf8=text.toUtf8();
    auto *buffer=static_cast<char *>(std::malloc(size_t(utf8.size())+1));
    if(!buffer)return nullptr;
    std::memcpy(buffer,utf8.constData(),size_t(utf8.size()));
    buffer[utf8.size()]='\0';
    return buffer;
}

} // namespace

const char *const sz_commands[]={"add","add-7z","add-zip","add-volume","split","combine",
    "extract-here","extract-folder","extract-to","test","open",nullptr};

const char *sz_title(int index,int russian){
    if(index<0||index>=kTitleCount)return "";
    return russian?kRuTitles[index]:kEnTitles[index];
}

void sz_free(char *s){
    std::free(s);
}

char *sz_folder(const char *path){
    return duplicateUtf8(folderStem(QString::fromUtf8(path?path:"")));
}

char *sz_suggest(const char *const *paths,unsigned n,const char *dest,const char *extension){
    const QString ext=QString::fromUtf8(extension?extension:"");
    QString stem;
    if(n>1){
        // Several inputs: name the archive after the destination folder.
        stem=QFileInfo(QString::fromUtf8(dest?dest:"")).fileName();
        if(stem.isEmpty())stem=folderStem(QString::fromUtf8(dest?dest:""));
    }else{
        stem=folderStem(QString::fromUtf8(paths&&paths[0]?paths[0]:""));
    }
    if(!validName(stem))stem=QStringLiteral("archive");
    QSet<QString> taken;
    for(unsigned j=0;paths&&j<n;++j)taken.insert(pathKey(QString::fromUtf8(paths[j]?paths[j]:"")));
    const QString base=dest?QString::fromUtf8(dest):QString();
    QString name=stem+QLatin1Char('.')+ext;
    for(unsigned i=2;;++i){
        const QString candidate=base.isEmpty()?name:QDir(base).filePath(name);
        if(!taken.contains(pathKey(candidate)))break;
        name=QStringLiteral("%1 (%2).%3").arg(stem).arg(i).arg(ext);
    }
    return duplicateUtf8(name);
}

unsigned sz_actions(const char *const *paths,unsigned n,const char *dest,int russian,
                    sz_item emit_item,void *ctx){
    if(!n||n>4096||!paths||!emit_item)return 0;
    for(unsigned i=0;i<n;++i){
        const QString path=QString::fromUtf8(paths[i]?paths[i]:"");
        if(path.isEmpty()||!QDir::isAbsolutePath(path))return 0;
        if(QFileInfo(path).isSymLink())return 0;
    }
    // menu.ini keeps the same layout as on Linux, so settings stay portable.
    QSettings config(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)+
                     QStringLiteral("/7zip-gui/menu.ini"),QSettings::IniFormat);
    const auto enabled=[&config](const char *key){
        const QString name=QStringLiteral("Menu/")+QString::fromLatin1(key);
        return !config.contains(name)||config.value(name).toBool();
    };
    if(!enabled("enabled"))return 0;
    const bool dynamicNames=enabled("dynamic");
    const QString first=QString::fromUtf8(paths[0]);
    const QFileInfo firstInfo(first);
    const QString parent=dest?QString::fromUtf8(dest):firstInfo.absolutePath();
    const bool regular=n==1&&firstInfo.isFile()&&!firstInfo.isSymLink();
    const QString fileName=firstInfo.fileName();
    const int dot=fileName.lastIndexOf(QLatin1Char('.'));
    const QString suffix=dot>0?fileName.mid(dot).toLower():QString();
    const bool archive=regular&&!suffix.isEmpty()&&!suffix.contains(QLatin1Char(' '))&&
                       knownArchiveExt(suffix);
    unsigned shown=0;
    for(int i=0;sz_commands[i];++i){
        const char *verb=sz_commands[i];
        if(!enabled(verb)||(i>=6&&!archive)||(i==4&&!regular)||
           (i==5&&(!regular||!first.endsWith(QStringLiteral(".001")))))continue;
        QByteArray label;
        if(dynamicNames&&(i==1||i==2||i==7)){
            QString name;
            if(i==7){
                name=folderStem(first);
            }else{
                char *suggested=sz_suggest(paths,n,parent.toUtf8().constData(),i==1?"7z":"zip");
                name=QString::fromUtf8(suggested?suggested:"");
                sz_free(suggested);
            }
            const QString pattern=russian
                ?(i==7?QStringLiteral("Распаковать в «%1/»"):QStringLiteral("Сжать в «%1»"))
                :(i==7?QStringLiteral("Extract to “%1/”"):QStringLiteral("Compress to “%1”"));
            label=pattern.arg(displayLabel(name)).toUtf8();
        }
        emit_item(verb,label.isEmpty()?sz_title(i,russian):label.constData(),ctx);
        ++shown;
    }
    return shown;
}

void MainWindow::desktopIntegration(){
    if(m_jobs||!m_pending.isEmpty())return;
    QDialog dlg(this);
    dlg.setObjectName(QStringLiteral("desktopIntegration"));
    dlg.setWindowTitle(tr("Desktop integration"));
    dlg.setMinimumWidth(560);
    auto *layout=new QVBoxLayout(&dlg);
    auto *text=new QLabel(&dlg);
    text->setObjectName(QStringLiteral("integrationText"));
    text->setTextFormat(Qt::PlainText);
    text->setWordWrap(true);
    text->setText(tr("This portable Windows build does not add context menu entries to "
                     "Explorer and does not register file associations. System and registry "
                     "settings are not changed."));
    layout->addWidget(text);
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Ok,&dlg);
    buttons->setObjectName(QStringLiteral("integrationButtons"));
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Close"));
    layout->addWidget(buttons);
    connect(buttons,&QDialogButtonBox::accepted,&dlg,&QDialog::accept);
    connect(buttons,&QDialogButtonBox::rejected,&dlg,&QDialog::reject);
    // The only action offered: open the per-user Windows page for defaults.
    auto *settings=buttons->addButton(tr("File associations"),QDialogButtonBox::ActionRole);
    settings->setAutoDefault(false);
    settings->setObjectName(QStringLiteral("openDefaultApps"));
    connect(settings,&QPushButton::clicked,&dlg,[]{
        QDesktopServices::openUrl(QUrl(QStringLiteral("ms-settings:defaultapps")));
    });
    dlg.exec();
}