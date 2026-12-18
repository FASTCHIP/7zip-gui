// Standalone checks for the Classic / Modern / Professional UI profiles.
// Built on both Linux and Windows (BUILD_TESTING); needs only Settings, Theme
// and I18n, not the archive engine.
#include <QApplication>
#include <QPalette>
#include <QSettings>
#include <QCoreApplication>
#include <QTemporaryDir>
#include <cstdio>

#include "i18n.h"
#include "settings.h"
#include "theme.h"

using Sez7::Settings;
using Sez7::Theme;
using Sez7::UiProfile;
namespace I18n = Sez7::I18n;

#define CHECK(x) do { if (!(x)) { qCritical() << __LINE__ << #x; return 1; } ++checks; } while (0)

int main(int argc, char **argv) {
    QTemporaryDir tmp;
    if (!tmp.isValid())
        return 2;
    // Isolate the INI file before the Settings singleton opens it.
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, tmp.path());
    QApplication app(argc, argv);
    int checks = 0;

    Settings &s = Settings::instance();
    CHECK(s.uiProfile() == UiProfile::Classic); // Classic stays the default look
    CHECK(Settings::uiProfileKey(UiProfile::Classic) == QStringLiteral("classic"));
    CHECK(Settings::uiProfileKey(UiProfile::Modern) == QStringLiteral("modern"));
    CHECK(Settings::uiProfileKey(UiProfile::Professional) == QStringLiteral("professional"));
    CHECK(Settings::uiProfileFromKey(QStringLiteral("MODERN")) == UiProfile::Modern);
    CHECK(Settings::uiProfileFromKey(QStringLiteral("unknown")) == UiProfile::Classic);

    // Persisted under ui/profile and readable by an independent QSettings.
    s.setUiProfile(UiProfile::Modern);
    QSettings raw(QSettings::IniFormat, QSettings::UserScope,
                  QStringLiteral("z-zip"), QStringLiteral("z-zip"));
    CHECK(raw.value(QStringLiteral("ui/profile")).toString() == QStringLiteral("modern"));
    CHECK(s.uiProfile() == UiProfile::Modern);

    // Each profile yields a distinct effective palette and stylesheet, while
    // light/dark resolution stays coherent for every profile.
    Theme::apply(false);
    CHECK(Theme::activeProfile() == UiProfile::Modern);
    const QString modernLightCss = app.styleSheet();
    const QColor modernLightBg = app.palette().color(QPalette::Window);
    CHECK(modernLightBg.name() == QStringLiteral("#f4f6f9"));
    CHECK(modernLightCss.contains(QStringLiteral("border-radius: 8px")));
    CHECK(Theme::toolbarIconSize(UiProfile::Modern) == 24);

    Theme::apply(false, UiProfile::Classic);
    CHECK(Theme::activeProfile() == UiProfile::Classic);
    const QString classicLightCss = app.styleSheet();
    const QColor classicLightBg = app.palette().color(QPalette::Window);
    CHECK(classicLightBg.name() == QStringLiteral("#f0f0f0"));
    CHECK(classicLightCss != modernLightCss);
    CHECK(Theme::toolbarIconSize(UiProfile::Classic) == 20);

    Theme::apply(false, UiProfile::Professional);
    CHECK(Theme::activeProfile() == UiProfile::Professional);
    const QString proLightCss = app.styleSheet();
    const QColor proLightBg = app.palette().color(QPalette::Window);
    CHECK(proLightBg.name() == QStringLiteral("#e9edf3"));
    CHECK(proLightCss != classicLightCss && proLightCss != modernLightCss);
    CHECK(proLightCss.contains(QStringLiteral("qlineargradient")));
    CHECK(Theme::toolbarIconSize(UiProfile::Professional) == 18);

    Theme::apply(true, UiProfile::Classic);
    CHECK(app.palette().color(QPalette::Window).name() == QStringLiteral("#111820"));
    Theme::apply(true, UiProfile::Modern);
    CHECK(app.palette().color(QPalette::Window).name() == QStringLiteral("#131519"));
    Theme::apply(true, UiProfile::Professional);
    CHECK(app.palette().color(QPalette::Window).name() == QStringLiteral("#0f1319"));
    CHECK(app.palette().color(QPalette::Highlight) == QColor(QStringLiteral("#1e3c63")));

    // Startup path used by main(): the persisted profile is applied.
    s.setUiProfile(UiProfile::Professional);
    Theme::apply(false);
    CHECK(Theme::activeProfile() == UiProfile::Professional);

    // RU/EN labels and tooltips exist for the selector.
    s.setLanguage(QStringLiteral("ru"));
    qputenv("SEZ7_LANG", "ru");
    I18n::install();
    CHECK(QCoreApplication::translate("MainWindow", "Interface profile:")
          == QStringLiteral("Профиль интерфейса:"));
    CHECK(QCoreApplication::translate("MainWindow", "Modern") == QStringLiteral("Современный"));
    CHECK(QCoreApplication::translate("MainWindow", "Professional")
          == QStringLiteral("Профессиональный"));
    CHECK(QCoreApplication::translate("MainWindow",
              "Changes the interface immediately and is remembered.")
          == QStringLiteral("Изменяет интерфейс сразу и запоминается."));
    qputenv("SEZ7_LANG", "en");
    I18n::install();
    CHECK(QCoreApplication::translate("MainWindow", "Modern") == QStringLiteral("Modern"));
    CHECK(QCoreApplication::translate("MainWindow", "Interface profile:")
          == QStringLiteral("Interface profile:"));

    // Invalid stored values fall back to Classic rather than breaking startup.
    raw.setValue(QStringLiteral("ui/profile"), QStringLiteral("bogus"));
    raw.sync();
    CHECK(Settings::uiProfileFromKey(raw.value(QStringLiteral("ui/profile")).toString())
          == UiProfile::Classic);

    s.setUiProfile(UiProfile::Classic);
    raw.sync();
    CHECK(raw.value(QStringLiteral("ui/profile")).toString() == QStringLiteral("classic"));

    fprintf(stdout, "%d profile checks passed\n", checks);
    return 0;
}
