#include "settings.h"

#include <QSettings>

#include <algorithm>

namespace Sez7 {
namespace {
QSettings &cs() {
    static QSettings s(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral("7zip-gui"), QStringLiteral("7zip-gui"));
    return s;
}
} // namespace

Settings &Settings::instance() {
    static Settings s;
    return s;
}

Settings::Settings() = default;

ThemeMode Settings::themeMode() const {
    return static_cast<ThemeMode>(cs().value(QStringLiteral("appearance/theme"), 0).toInt());
}

void Settings::setThemeMode(ThemeMode mode) {
    cs().setValue(QStringLiteral("appearance/theme"), static_cast<int>(mode));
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
