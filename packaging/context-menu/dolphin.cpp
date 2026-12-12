// This library is loaded by the host, never by the private Qt application.
#include <KAbstractFileItemActionPlugin>
#include <KFileItemListProperties>
#include <KPluginFactory>
#include <QAction>
#include <QIcon>
#include <QLocale>
#include <QMenu>
#include <QProcess>
#include "desktop.h"
class SevenZipKio final : public KAbstractFileItemActionPlugin {
    Q_OBJECT
public:
    SevenZipKio(QObject *parent,const QVariantList &) : KAbstractFileItemActionPlugin(parent) {}
    QList<QAction*> actions(const KFileItemListProperties &info,QWidget *parent) override {
        if(!info.isLocal())return {};
        const auto urls=info.urlList();
        if(urls.isEmpty()||urls.size()>4096)return {};
        QVector<QByteArray> bytes;QVector<const char*> names;
        struct Actions { QMenu *menu; QStringList paths; } ctx{nullptr,{}};
        for(const auto &url:urls){
            if(!url.isLocalFile()||!url.authority().isEmpty()||url.hasQuery()||url.hasFragment())return {};
            const auto path=url.toLocalFile();if(path.contains(QChar(0)))return {};
            ctx.paths<<path;bytes<<path.toUtf8();
        }
        for(const auto &s:bytes)names<<s.constData();
        ctx.menu=new QMenu(QStringLiteral("7-Zip"),parent);ctx.menu->setIcon(QIcon::fromTheme("7zip-gui"));
        auto count=sz_actions(names.constData(),names.size(),nullptr,QLocale().language()==QLocale::Russian,
            [](const char *verb,const char *text,void *opaque){
                auto &ctx=*static_cast<Actions*>(opaque);
                auto *action=ctx.menu->addAction(QString::fromUtf8(text).replace('&',"&&"));
                const auto args=QStringList{QString::fromLatin1(verb)}+ctx.paths;
                QObject::connect(action,&QAction::triggered,action,[args]{QProcess::startDetached("/usr/bin/7zip-gui",args);});
            },&ctx);
        if(!count){delete ctx.menu;return {};}
        return {ctx.menu->menuAction()};
    }
};
K_PLUGIN_CLASS_WITH_JSON(SevenZipKio,"dolphin.json")
#include "dolphin.moc"
