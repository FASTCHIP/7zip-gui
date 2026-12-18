#include "desktopqt.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QMap>
#include <QDebug>
#define REQUIRE(x) do { if(!(x)){qCritical()<<__LINE__<<#x;return 1;} } while(0)
using Map=QMap<QString,QString>;
Map actions(QStringList paths,const QString &dest={}){
    DesktopPaths input(paths);Map result;
    sz_actions(input.names.constData(),input.names.size(),dest.isEmpty()?nullptr:dest.toUtf8().constData(),1,
        [](const char *verb,const char *label,void *data){static_cast<Map*>(data)->insert(verb,QString::fromUtf8(label));},&result);
    return result;
}
int main(int argc,char **argv){
    QTemporaryDir tmp; REQUIRE(tmp.isValid());qputenv("XDG_CONFIG_HOME",tmp.path().toUtf8());
    QCoreApplication app(argc,argv);QDir base(tmp.path());REQUIRE(base.mkdir("z-zip")&&base.mkdir("Мои файлы"));
    const auto folder=base.filePath("Мои файлы");
    const auto file=folder+"/пример.v2.txt",zip=folder+"/пример.zip",part=folder+"/abc.7z.001",hidden=folder+"/.profile";
    for(auto path:{file,zip,part,hidden}){QFile f(path);REQUIRE(f.open(QIODevice::NewOnly|QIODevice::WriteOnly));}
    auto f=actions({file});REQUIRE(f.size()==6 && !f.contains("test")&&f.contains("add-iso")&&f["add-zip"].contains("пример.v2.zip"));
    auto z=actions({zip});REQUIRE(z.size()==12 && z.contains("convert")&&z.contains("add-iso")&&z["add-zip"].contains("пример (2).zip") && z["extract-folder"].contains("пример/"));
    REQUIRE(actions({part}).contains("combine")&&!actions({file}).contains("combine"));
    REQUIRE(actions({folder})["add-7z"].contains("Мои файлы.7z"));
    REQUIRE(actions({hidden})["add-zip"].contains(".profile.zip"));
    auto multi=actions({zip,file});REQUIRE(multi.size()==5&&multi.contains("add-iso")&&multi["add-zip"].contains("Мои файлы.zip"));
    REQUIRE(actions({file,"relative"}).isEmpty());REQUIRE(actions({}).isEmpty());
    auto prefs=[&](QByteArray text){QFile conf(base.filePath("z-zip/menu.ini"));return conf.open(QIODevice::WriteOnly)&&conf.write(text)==text.size();};
    REQUIRE(prefs("[Menu]\nadd-zip=false\ndynamic=false\n"));
    auto reduced=actions({zip}); REQUIRE(!reduced.contains("add-zip") && reduced["add-7z"]=="Быстро сжать в 7z");
    REQUIRE(prefs("[Menu]\nenabled=false\n"));REQUIRE(actions({file}).isEmpty());
    qInfo()<<"Menu selection, Russian naming, self-collision, multi-selection and live reload OK";
}
