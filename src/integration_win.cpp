#include "mainwindow.h"

#include "desktopqt.h"
#include "settings.h"
#include "win_integration.h"

#include <QCheckBox>
#include <QCoreApplication>
#include <QMessageBox>
#include <windows.h>
#include <shlobj.h>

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
    "Split archive into volumes…","Create ISO image…","Split file without compression…",
    "Combine parts (.001)…","Convert archive…","Extract here","Extract to subfolder",
    "Extract to…","Test","Open in Z-ZIP"};
const char *const kRuTitles[]={
    "Добавить к архиву…","Быстро сжать в 7z","Быстро сжать в ZIP",
    "Создать многотомный архив…","Создать ISO-образ…","Разделить файл без сжатия…",
    "Объединить части (.001)…","Конвертировать архив…","Распаковать здесь","Распаковать в подпапку",
    "Распаковать в…","Тестировать","Открыть в Z-ZIP"};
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

const char *const sz_commands[]={"add","add-7z","add-zip","add-volume","add-iso","split","combine","convert",
    "extract-here","extract-folder","extract-to","test","open",nullptr};

// --- Windows Explorer context menu (per-user COM shell extension) ---
namespace Sez7 {
namespace WinIntegration {
namespace {

const wchar_t *const kShellClsid = L"{6E2B7C54-3A1D-4F8B-9C21-7D5E2A9B4C10}";
const wchar_t *const kHandlerKeys[] = {
    L"Software\\Classes\\*\\shellex\\ContextMenuHandlers\\Z-ZIP",
    L"Software\\Classes\\Directory\\shellex\\ContextMenuHandlers\\Z-ZIP",
    L"Software\\Classes\\Directory\\Background\\shellex\\ContextMenuHandlers\\Z-ZIP",
    L"Software\\Classes\\Drive\\shellex\\ContextMenuHandlers\\Z-ZIP"};
const wchar_t *const kLegacyRoots[] = {
    L"Software\\Classes\\*\\shell\\Z-ZIP",
    L"Software\\Classes\\Directory\\shell\\Z-ZIP",
    L"Software\\Classes\\Directory\\Background\\shell\\Z-ZIP",
    L"Software\\Classes\\Drive\\shell\\Z-ZIP"};

bool regWrite(const std::wstring &path, const wchar_t *name, const QString &value) {
    HKEY key = nullptr;
    LONG rc = ::RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, 0,
                                KEY_WRITE | KEY_QUERY_VALUE, nullptr, &key, nullptr);
    if (rc != ERROR_SUCCESS) return false;
    const std::wstring text = value.toStdWString();
    rc = ::RegSetValueExW(key, name, 0, REG_SZ,
                          reinterpret_cast<const BYTE *>(text.c_str()),
                          DWORD((text.size() + 1) * sizeof(wchar_t)));
    ::RegCloseKey(key);
    return rc == ERROR_SUCCESS;
}

bool regDeleteTree(const std::wstring &path) {
    const LONG rc = ::RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str());
    return rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND || rc == ERROR_PATH_NOT_FOUND;
}

std::wstring clsidKey() {
    return std::wstring(L"Software\\Classes\\CLSID\\") + kShellClsid;
}

void removeRegistration() {
    for (const wchar_t *key : kHandlerKeys) regDeleteTree(key);
    regDeleteTree(clsidKey());
    for (const wchar_t *legacy : kLegacyRoots) regDeleteTree(legacy);
}

} // namespace

bool explorerContextMenuEnabled() {
    HKEY key = nullptr;
    const LONG rc = ::RegOpenKeyExW(HKEY_CURRENT_USER, kHandlerKeys[0], 0, KEY_READ, &key);
    if (rc != ERROR_SUCCESS) return false;
    ::RegCloseKey(key);
    return true;
}

bool setExplorerContextMenu(bool enable, const QString &exePath, bool russian) {
    Q_UNUSED(russian);
    removeRegistration();
    bool ok = true;
    if (enable) {
        const QString exe = QDir::toNativeSeparators(exePath);
        const QString dll = QDir(QFileInfo(exe).absolutePath()).filePath(QStringLiteral("z-zip-shell.dll"));
        const QString dllNative = QDir::toNativeSeparators(dll);
        if (exe.isEmpty() || dllNative.isEmpty() || !QFileInfo::exists(dllNative)) return false;
        const std::wstring clsid = clsidKey();
        ok = regWrite(clsid, nullptr, QStringLiteral("Z-ZIP Shell Extension"));
        ok = regWrite(clsid + L"\\InprocServer32", nullptr, dllNative) && ok;
        ok = regWrite(clsid + L"\\InprocServer32", L"ThreadingModel", QStringLiteral("Apartment")) && ok;
        for (const wchar_t *handler : kHandlerKeys)
            ok = regWrite(handler, nullptr, QString::fromWCharArray(kShellClsid)) && ok;
    }
    ::SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return ok;
}

} // namespace WinIntegration
} // namespace Sez7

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
                     QStringLiteral("/z-zip/menu.ini"),QSettings::IniFormat);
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
        if(!enabled(verb))continue;
        const bool addGroup=std::strcmp(verb,"add")==0||std::strcmp(verb,"add-7z")==0||
                            std::strcmp(verb,"add-zip")==0||std::strcmp(verb,"add-volume")==0||
                            std::strcmp(verb,"add-iso")==0;
        if(!addGroup){
            if(std::strcmp(verb,"split")==0){if(!regular)continue;}
            else if(std::strcmp(verb,"combine")==0){if(!regular||!first.endsWith(QStringLiteral(".001")))continue;}
            else if(std::strcmp(verb,"convert")==0){if(!archive||first.endsWith(QStringLiteral(".001")))continue;}
            else if(!archive)continue;
        }
        QByteArray label;
        const bool quick7z=std::strcmp(verb,"add-7z")==0, quickZip=std::strcmp(verb,"add-zip")==0;
        const bool extractFolder=std::strcmp(verb,"extract-folder")==0;
        if(dynamicNames&&(quick7z||quickZip||extractFolder)){
            QString name;
            if(extractFolder){
                name=folderStem(first);
            }else{
                char *suggested=sz_suggest(paths,n,parent.toUtf8().constData(),quick7z?"7z":"zip");
                name=QString::fromUtf8(suggested?suggested:"");
                sz_free(suggested);
            }
            const QString pattern=russian
                ?(extractFolder?QStringLiteral("Распаковать в «%1/»"):QStringLiteral("Сжать в «%1»"))
                :(extractFolder?QStringLiteral("Extract to “%1/”"):QStringLiteral("Compress to “%1”"));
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
    text->setText(tr("Adds a Z-ZIP submenu to the Explorer context menu for files, folders and drives. Changes apply only to the current user."));
    layout->addWidget(text);
    auto *menu=new QCheckBox(tr("Context menu in Explorer"),&dlg);
    menu->setObjectName(QStringLiteral("explorerContextMenu"));
    menu->setChecked(Sez7::WinIntegration::explorerContextMenuEnabled());
    layout->addWidget(menu);
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dlg);
    buttons->setObjectName(QStringLiteral("integrationButtons"));
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Apply"));
    buttons->button(QDialogButtonBox::Cancel)->setText(tr("Cancel"));
    layout->addWidget(buttons);
    auto *settings=buttons->addButton(tr("File associations"),QDialogButtonBox::ActionRole);
    settings->setAutoDefault(false);
    settings->setObjectName(QStringLiteral("openDefaultApps"));
    connect(settings,&QPushButton::clicked,&dlg,[]{
        QDesktopServices::openUrl(QUrl(QStringLiteral("ms-settings:defaultapps")));
    });
    connect(buttons,&QDialogButtonBox::rejected,&dlg,&QDialog::reject);
    connect(buttons,&QDialogButtonBox::accepted,&dlg,[&]{
        const bool ok=Sez7::WinIntegration::setExplorerContextMenu(
            menu->isChecked(),QCoreApplication::applicationFilePath(),
            Sez7::Settings::instance().language()==QLatin1String("ru"));
        if(!ok){
            QMessageBox::warning(&dlg,tr("Desktop integration"),
                                 tr("Could not update the Explorer context menu."));
            return;
        }
        dlg.accept();
    });
    dlg.exec();
}
