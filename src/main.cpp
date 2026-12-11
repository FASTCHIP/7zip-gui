#include "fonts.h"
#include "mainwindow.h"

#include "settings.h"
#include "theme.h"

#include <QApplication>
#include <QDir>
#include <QFont>
#include <QTimer>

#include <langinfo.h>
#include <locale.h>

namespace {

// Force a UTF-8 locale before QApplication is constructed, so file names
// (and later archive entry names) are not mangled under a C/POSIX locale.
void ensureUtf8Locale() {
    setlocale(LC_ALL, "");
    const char *codeset = nl_langinfo(CODESET);
    const QString cs = QString::fromLatin1(codeset ? codeset : "");
    if (!cs.compare(QStringLiteral("UTF-8"), Qt::CaseInsensitive)) {
        qputenv("LC_ALL", "C.UTF-8");
        qputenv("LANG", "C.UTF-8");
        setlocale(LC_ALL, "");
    }
}

// Locate the bundled-fonts directory (installed layout or dev tree).
QString findFontDir() {
    const QString appDir = QCoreApplication::applicationDirPath();
    const QStringList candidates = {
        appDir + QStringLiteral("/../share/7zip-gui/fonts"),
        appDir + QStringLiteral("/../fonts"),
        appDir + QStringLiteral("/fonts"),
        QStringLiteral("/usr/share/7zip-gui/fonts"),
        QStringLiteral("/usr/share/fonts/7zip-gui"),
    };
    for (const QString &dir : candidates) {
        if (QDir(dir).exists())
            return QDir(dir).canonicalPath();
    }
    return QString();
}

} // namespace

int main(int argc, char *argv[]) {
    ensureUtf8Locale();

    // Apply UI scale before QApplication creation (QT_SCALE_FACTOR).
    Sez7::Settings &settings = Sez7::Settings::instance();
    const int scale = settings.uiScalePercent();
    if (scale > 0 && scale != 100)
        qputenv("QT_SCALE_FACTOR", QByteArray::number(double(scale) / 100.0, 'f', 2));
    qputenv("QT_ENABLE_HIGHDPI_SCALING", "1");

    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("7zip-gui"));
    app.setApplicationDisplayName(QStringLiteral("7-Zip File Manager"));
    app.setOrganizationDomain(QStringLiteral("7zip-gui.local"));

    // Bundled fonts: the app must not depend on the system font set.
    const QString fontDir = findFontDir();
    const int loadedFonts = fontDir.isEmpty() ? 0 : Sez7::Fonts::loadFromDirectory(fontDir);

    // Application font: prefer a bundled family; apply the user font size.
    QFont font(app.font());
    const QString family = Sez7::Fonts::uiFamily();
    if (!family.isEmpty())
        font.setFamily(family);
    if (settings.fontSizePt() > 0)
        font.setPointSizeF(double(settings.fontSizePt()));
    app.setFont(font);

    // Theme (applied live); SEZ7_THEME=dark|light overrides for testing.
    bool dark = Sez7::Theme::resolveDark(settings.themeMode());
    const QByteArray themeOverride = qgetenv("SEZ7_THEME");
    if (themeOverride == "dark")
        dark = true;
    else if (themeOverride == "light")
        dark = false;
    Sez7::Theme::apply(dark);

    MainWindow window;
    window.show();

    // CI/test hooks: SEZ7_SHOT=<path.png> grabs the window; SEZ7_DUMP=1 prints state.
    const QString shotPath = qEnvironmentVariable("SEZ7_SHOT");
    const bool autoTest = !shotPath.isEmpty() || qEnvironmentVariableIsSet("SEZ7_DUMP");
    if (autoTest) {
        QTimer::singleShot(600, [&window, &app, shotPath, loadedFonts]() {
            if (qEnvironmentVariableIsSet("SEZ7_DUMP")) {
                fprintf(stdout, "fontDir=%s\nloadedFonts=%d\nappFont=%s\nbundledFamilies=%s\n",
                        qPrintable(findFontDir()), loadedFonts,
                        qPrintable(app.font().family()),
                        qPrintable(Sez7::Fonts::loadedFamilies().join(QLatin1Char(','))));
                fputs(qPrintable(window.debugState()), stdout);
            }
            if (!shotPath.isEmpty())
                window.grab().save(shotPath);
            app.quit();
        });
    }
    return app.exec();
}
