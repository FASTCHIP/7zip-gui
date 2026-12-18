#include "settings.h"

#include <QSettings>
#include <QJsonDocument>
#include <QFileInfo>

#include <algorithm>

namespace Sez7 {
namespace {
QSettings &cs() {
    static QSettings s(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral("z-zip"), QStringLiteral("z-zip"));
    return s;
}
} // namespace

Settings &Settings::instance() {
    static Settings s;
    return s;
}

Settings::Settings() {
    if(rememberArchives())m_recent=cs().value("history/paths").toStringList().mid(0,20);
}

static QJsonObject tuning(const QJsonObject &value) {
    // Never serialize the job, input names, destination or credentials.
    QJsonObject result;
    for(auto key:{"level","threads","dict","volume","solidMiB","fastBytes","searchCycles"})
        if(value[key].isDouble())result[key]=value[key].toInt();
    for(auto key:{"format","method","matchFinder"})
        if(value[key].isString())result[key]=value[key].toString().left(16);
    return result;
}
QJsonObject Settings::profiles() const {
    return QJsonDocument::fromJson(cs().value("compression/profiles").toByteArray()).object();
}
void Settings::setProfiles(const QJsonObject &profiles) {
    QJsonObject safe;
    for(auto it=profiles.begin();it!=profiles.end();++it)
        if(it.key().size()<=60 && it.value().isObject())safe[it.key()]=tuning(it.value().toObject());
    cs().setValue("compression/profiles",QJsonDocument(safe).toJson(QJsonDocument::Compact));
}
QJsonObject Settings::compression(bool multi) const {
    return tuning(QJsonDocument::fromJson(cs().value(multi?"compression/multi":"compression/last").toByteArray()).object());
}
void Settings::setCompression(bool multi,const QJsonObject &options) {
    cs().setValue(multi?"compression/multi":"compression/last",QJsonDocument(tuning(options)).toJson(QJsonDocument::Compact));
}
QJsonObject Settings::limits() const {
    const auto read=[](const QString &key,int fallback,int low,int high){
        const int v=cs().value("limits/"+key,fallback).toInt();
        return v>=low && v<=high?v:fallback;
    };
    return {{"allowGiB",read("sizeGiB",16,1,256)},
            {"allowEntries",read("items",50000,1000,200000)},
            {"reserveMiB",read("reserveMiB",64,64,4096)}};
}
void Settings::setLimits(int gib,int entries,int reserveMiB){
    cs().setValue("limits/sizeGiB",gib);
    cs().setValue("limits/items",entries);
    cs().setValue("limits/reserveMiB",reserveMiB);
}
int Settings::splitSize() const {return qBound(1,cs().value("compression/splitMiB",100).toInt(),1048576);}
void Settings::setSplitSize(int mib){cs().setValue("compression/splitMiB",mib);}
bool Settings::toolbar(const QString &key,bool fallback) const {return cs().value("toolbar/"+key,fallback).toBool();}
void Settings::setToolbar(const QString &key,bool value){cs().setValue("toolbar/"+key,value);}
QStringList Settings::recentArchives() const {return m_recent;}
bool Settings::rememberArchives() const {return cs().value("history/persist",false).toBool();}
void Settings::setRememberArchives(bool on){
    cs().setValue("history/persist",on);
    if(on)cs().setValue("history/paths",m_recent);else cs().remove("history/paths");
}
void Settings::trackArchive(const QString &path){
    if(path.isEmpty()||!QFileInfo(path).isAbsolute())return;
    m_recent.removeAll(path);m_recent.prepend(path);
    while(m_recent.size()>20)m_recent.removeLast();
    if(rememberArchives())cs().setValue("history/paths",m_recent);
}
void Settings::clearArchives(){m_recent.clear();cs().remove("history/paths");}

ThemeMode Settings::themeMode() const {
    return static_cast<ThemeMode>(cs().value(QStringLiteral("appearance/theme"), 0).toInt());
}

void Settings::setThemeMode(ThemeMode mode) {
    cs().setValue(QStringLiteral("appearance/theme"), static_cast<int>(mode));
}

QString Settings::uiProfileKey(UiProfile profile) {
    switch (profile) {
    case UiProfile::Modern:
        return QStringLiteral("modern");
    case UiProfile::Professional:
        return QStringLiteral("professional");
    case UiProfile::Classic:
    default:
        return QStringLiteral("classic");
    }
}

UiProfile Settings::uiProfileFromKey(const QString &key) {
    const QString normalized = key.trimmed().toLower();
    if (normalized == QLatin1String("modern"))
        return UiProfile::Modern;
    if (normalized == QLatin1String("professional"))
        return UiProfile::Professional;
    return UiProfile::Classic;
}

UiProfile Settings::uiProfile() const {
    return uiProfileFromKey(cs().value(QStringLiteral("ui/profile"), QStringLiteral("classic")).toString());
}

void Settings::setUiProfile(UiProfile profile) {
    cs().setValue(QStringLiteral("ui/profile"), uiProfileKey(profile));
    cs().sync();
}

int Settings::uiScalePercent() const {
    return qBound(50, cs().value(QStringLiteral("appearance/scalePercent"), 100).toInt(), 300);
}

void Settings::setUiScalePercent(int percent) {
    cs().setValue(QStringLiteral("appearance/scalePercent"), qBound(50, percent, 300));
}

int Settings::fontSizePt() const {
    return qBound(0, cs().value(QStringLiteral("appearance/fontSizePt"), 0).toInt(), 48);
}

void Settings::setFontSizePt(int points) {
    cs().setValue(QStringLiteral("appearance/fontSizePt"), qBound(0, points, 48));
}

QString Settings::bookmark(int slot) const {
    return cs().value(QStringLiteral("bookmarks/%1").arg(slot)).toString();
}

void Settings::setBookmark(int slot, const QString &path) {
    if (path.isEmpty())
        cs().remove(QStringLiteral("bookmarks/%1").arg(slot));
    else
        cs().setValue(QStringLiteral("bookmarks/%1").arg(slot), path);
}

bool Settings::showHiddenFiles() const {
    return cs().value(QStringLiteral("files/showHidden"), true).toBool();
}

void Settings::setShowHiddenFiles(bool on) {
    cs().setValue(QStringLiteral("files/showHidden"), on);
}

QString Settings::language() const {
    const QString lang =
        cs().value(QStringLiteral("general/language"), QStringLiteral("ru")).toString();
    return lang == QLatin1String("en") ? QStringLiteral("en") : QStringLiteral("ru");
}

void Settings::setLanguage(const QString &lang) {
    cs().setValue(QStringLiteral("general/language"),
                  lang == QLatin1String("en") ? QStringLiteral("en")
                                              : QStringLiteral("ru"));
}

} // namespace Sez7
