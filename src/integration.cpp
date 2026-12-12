#include "mainwindow.h"
#include "settings.h"
#include "desktopqt.h"
#include <QCheckBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QLabel>
#include <QLockFile>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QSaveFile>
#include <QSettings>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>

namespace {
using Sez7::Settings;
const QByteArray id="7zip-gui.desktop";
const QByteArray group="[Default Applications]";
struct Type { const char *suffix;const char *mime; };
const Type types[]={
    {"7z","application/x-7z-compressed"},{"zip","application/zip"},{"rar","application/vnd.rar"},
    {"tar","application/x-tar"},{"tar.gz","application/x-compressed-tar"},
    {"tar.xz","application/x-xz-compressed-tar"},{"tar.bz2","application/x-bzip-compressed-tar"},
    {"tar.zst","application/x-zstd-compressed-tar"},{"gz","application/gzip"},
    {"bz2","application/x-bzip"},{"xz","application/x-xz"},{"zst","application/zstd"},
    {"lz4","application/x-lz4"},{"lz","application/x-lzip"},{"lzma","application/x-lzma"},
    {"cab","application/vnd.ms-cab-compressed"},{"cpio","application/x-cpio"},
    {"iso","application/x-iso9660-image"},{"arj","application/x-arj"},{"lha","application/x-lha"},
    {"wim","application/x-ms-wim"},{"dmg","application/x-apple-diskimage"},{"xar","application/x-xar"},
    {"vdi","application/x-virtualbox-vdi"},{"vhd","application/x-vhd-disk"},{"qcow2","application/x-qemu-disk"}
};
// Make each query in a fresh process. GIO caches associations in long-running apps.
QByteArray handler(const QByteArray &type){
    QProcess proc;
    auto env=QProcessEnvironment::systemEnvironment();env.insert("LC_ALL","C");env.remove("LANGUAGE");
    env.remove("LD_LIBRARY_PATH");env.remove("QT_PLUGIN_PATH");
    proc.setProcessEnvironment(env);
    proc.start("/usr/bin/gio",QStringList{"mime",QString::fromLatin1(type)});
    if(!proc.waitForFinished(1500)||proc.exitStatus()!=QProcess::NormalExit||proc.exitCode()!=0)return {};
    const auto line=proc.readLine().trimmed();
    if(line.startsWith("No default"))return "-";
    if(!line.startsWith("Default application")||!line.contains(": "))return {};
    const auto name=line.mid(line.lastIndexOf(": ")+2);
    return name.endsWith(".desktop")?name:QByteArray{};
}
struct Snapshot {
    QByteArray bytes;
    bool present=false;
    bool read(const QString &path){
        QFileInfo info(path);if(info.isSymLink())return false;
        present=info.exists();bytes.clear();if(!present)return true;
        QFile f(path);
        if(!info.isFile()||info.size()>2097152||!f.open(QIODevice::ReadOnly))return false;
        bytes=f.read(2097153);
        return bytes.size()==info.size()&&!bytes.contains('\0')&&f.error()==QFileDevice::NoError;
    }
    bool matches(const QString &path) const {
        Snapshot disk;return disk.read(path)&&disk.present==present&&disk.bytes==bytes;
    }
    bool replace(const QString &path,const Snapshot &next) const {
        if(!next.present)return matches(path)&&(!present||QFile::remove(path));
        QSaveFile f(path);f.setDirectWriteFallback(false);
        if(!f.open(QIODevice::WriteOnly)||!f.setPermissions(QFile::ReadOwner|QFile::WriteOwner)||
           f.write(next.bytes)!=next.bytes.size()||!matches(path)||!f.commit())return false;
        return next.matches(path);
    }
};
// Put our handler first without dropping existing entries. Removing it restores
// the previous order, or removes only our override when the old default was inherited.
bool changeDefault(QByteArray &raw,const QByteArray &mime,bool select){
    auto lines=raw.split('\n');int first=-1,row=-1;bool inGroup=false;
    for(int i=0;i<lines.size();++i){
        auto text=lines.at(i).trimmed();
        if(text.startsWith('[')){
            inGroup=text==group;
            if(inGroup){if(first>=0)return false;first=i;}
        }else if(inGroup && text.contains('=') && text.left(text.indexOf('=')).trimmed()==mime){
            if(row>=0)return false;
            row=i;
        }
    }
    if(row==-1){
        if(!select)return false;
        const auto line=mime+"="+id+";";
        if(first<0){if(!raw.isEmpty()&&!raw.endsWith('\n'))raw+='\n';raw+=group+"\n"+line+"\n";return true;}
        lines.insert(first+1,line);
    }else{
        auto current=lines.at(row);auto head=current.left(current.indexOf('=')+1);auto tail=current.mid(head.size());
        if(select){if(tail.trimmed().split(';').first()==id)return false;lines[row]=head+id+";"+tail;}
        else{
            if(!tail.startsWith(id+";"))return false;
            tail.remove(0,id.size()+1);
            if(tail.trimmed().isEmpty())lines.removeAt(row);else lines[row]=head+tail;
        }
    }
    raw=lines.join('\n');return true;
}
QLabel *note(const QString &s,QWidget *parent){
    auto *w=new QLabel(s,parent);w->setTextFormat(Qt::PlainText);w->setWordWrap(true);return w;
}
}

void MainWindow::desktopIntegration(){
    if(m_jobs||!m_pending.isEmpty())return;
    const QString config=QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    if(config.isEmpty()||!QDir::isAbsolutePath(config))return;
    const QString dir=config+"/7zip-gui",menuName=dir+"/menu.ini",mimeName=config+"/mimeapps.list";
    const bool ru=Settings::instance().language()=="ru";
    const bool installed=QCoreApplication::applicationFilePath()=="/usr/libexec/7zip-gui/bin/7zip-gui" &&
        QFileInfo("/usr/share/applications/7zip-gui.desktop").isFile()&&QFileInfo("/usr/bin/7zip-gui").isExecutable();
    QDialog dlg(this);dlg.setWindowTitle(tr("Desktop integration"));dlg.setMinimumWidth(620);
    auto *layout=new QVBoxLayout(&dlg);auto *tabs=new QTabWidget(&dlg);layout->addWidget(tabs);
    auto *menuTab=new QWidget;tabs->addTab(menuTab,tr("Context menu"));auto *v=new QVBoxLayout(menuTab);
    QSettings prefs(menuName,QSettings::IniFormat);Snapshot originalMenu,originalMime;
    const bool readable=originalMenu.read(menuName),canEdit=installed&&originalMime.read(mimeName)&&QFileInfo("/usr/bin/gio").isExecutable();
    auto *enable=new QCheckBox(tr("Show 7-Zip commands"));enable->setObjectName("menuEnabled");v->addWidget(enable);
    auto *dynamic=new QCheckBox(tr("Show the target file or folder name"));dynamic->setObjectName("dynamicNames");v->addWidget(dynamic);
    auto *groupBox=new QGroupBox(tr("Commands"));auto *grid=new QGridLayout(groupBox);v->addWidget(groupBox);
    QMap<QString,QCheckBox*> options{{"enabled",enable},{"dynamic",dynamic}};
    for(int i=0;sz_commands[i];++i){
        auto *box=new QCheckBox(QString::fromUtf8(sz_title(i,ru)));
        auto key=QString::fromLatin1(sz_commands[i]);box->setObjectName("menu-"+key);
        grid->addWidget(box,i%6,i/6);options[key]=box;
    }
    connect(enable,&QCheckBox::toggled,groupBox,&QWidget::setEnabled);
    connect(enable,&QCheckBox::toggled,dynamic,&QWidget::setEnabled);
    for(auto it=options.cbegin();it!=options.cend();++it)it.value()->setChecked(prefs.value("Menu/"+it.key(),true).toBool());
    groupBox->setEnabled(enable->isChecked());dynamic->setEnabled(enable->isChecked());
    auto *reset=new QPushButton(tr("Enable all commands"));reset->setAutoDefault(false);v->addWidget(reset,0,Qt::AlignLeft);
    connect(reset,&QPushButton::clicked,&dlg,[&]{for(auto *box:options)box->setChecked(true);});
    v->addWidget(note(installed?tr("Reopen the menu in Caja, Nemo, Nautilus, Thunar or Dolphin. Only applicable commands will appear."):
                   tr("Menu options are shared with the RPM. The portable version does not install system extensions."),menuTab));
    v->addStretch();
    auto *assoc=new QWidget;tabs->addTab(assoc,tr("File associations"));auto *av=new QVBoxLayout(assoc);
    av->addWidget(note(canEdit?tr("Check a format to use 7-Zip by default for this user. Uncheck an override to restore the previous choice."):
        tr("Install the RPM with its desktop entry and GIO to change associations. No application defaults were changed."),assoc));
    auto *table=new QTableWidget(0,3,assoc);av->addWidget(table);table->setObjectName("mimeTable");
    table->setHorizontalHeaderLabels({tr("Format"),tr("Current default"),tr("MIME type")});
    table->verticalHeader()->hide();table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);table->horizontalHeader()->setStretchLastSection(true);
    table->setColumnWidth(0,105);table->setColumnWidth(1,205);table->setMinimumHeight(285);
    bool populated=false;
    connect(tabs,&QTabWidget::currentChanged,&dlg,[&](int index){
        if(index!=1||populated||!canEdit)return;
        populated=true;
        for(auto t:types){
            const auto prior=handler(t.mime);int row=table->rowCount();table->insertRow(row);
            auto *item=new QTableWidgetItem(QString::fromLatin1(t.suffix));table->setItem(row,0,item);
            item->setCheckState(prior==id?Qt::Checked:Qt::Unchecked);item->setData(Qt::UserRole,prior);
            auto temp=originalMime.bytes;
            if(prior.isEmpty() || !changeDefault(temp,t.mime,prior!=id))item->setFlags(item->flags()&~Qt::ItemIsUserCheckable&~Qt::ItemIsEnabled);
            table->setItem(row,1,new QTableWidgetItem(prior.isEmpty()||prior=="-"?QStringLiteral("—"):QString::fromUtf8(prior)));
            table->setItem(row,2,new QTableWidgetItem(QString::fromLatin1(t.mime)));
        }
    });
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dlg);
    buttons->setObjectName("integrationButtons");buttons->button(QDialogButtonBox::Cancel)->setText(tr("Cancel"));layout->addWidget(buttons);
    connect(buttons,&QDialogButtonBox::rejected,&dlg,&QDialog::reject);
    const auto warn=[&]{QMessageBox::warning(&dlg,tr("Desktop integration"),tr("Settings could not be verified. Reopen this dialog and check the current desktop defaults."));};
    connect(buttons,&QDialogButtonBox::accepted,&dlg,[&]{
        if(!readable||!QDir().mkpath(dir)){warn();return;}
        QLockFile lock(dir+"/integration.lock");
        if(!lock.tryLock(0)||!originalMenu.matches(menuName)){warn();return;}
        Snapshot next=originalMime,menu;next.present=menu.present=true;
        menu.bytes="[Menu]\n";
        for(auto it=options.cbegin();it!=options.cend();++it)menu.bytes+=it.key().toUtf8()+(it.value()->isChecked()?"=true\n":"=false\n");
        QMap<QByteArray,bool> changes;
        for(int i=0;i<table->rowCount();++i){
            auto *item=table->item(i,0);auto before=item->data(Qt::UserRole).toByteArray();
            bool checked=item->checkState()==Qt::Checked;
            if(checked==(before==id))continue;
            const QByteArray mime=types[i].mime;
            if(!canEdit||before.isEmpty()||handler(mime)!=before||!changeDefault(next.bytes,mime,checked)){warn();return;}
            changes[mime]=checked;
        }
        if(!changes.isEmpty()){
            if(!originalMime.replace(mimeName,next)){warn();return;}
            for(auto it=changes.cbegin();it!=changes.cend();++it){
                const auto effective=handler(it.key());
                if(effective.isEmpty()||((effective==id)!=it.value())){
                    next.replace(mimeName,originalMime);warn();return;
                }
            }
        }
        if(!originalMenu.replace(menuName,menu)){
            if(!changes.isEmpty())next.replace(mimeName,originalMime);
            warn();return;
        }
        dlg.accept();
    });
    dlg.exec();
}
