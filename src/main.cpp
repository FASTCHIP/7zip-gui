#include "backend.h"
#include "filemodel.h"
#include "fonts.h"
#include "mainwindow.h"
#include "panel.h"

#include "settings.h"
#include "theme.h"

#include <QApplication>
#include <QDir>
#include <QFont>
#include <QIcon>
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
    app.setWindowIcon(QIcon::fromTheme(QStringLiteral("7zip-gui")));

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

    // CI/test hooks: SEZ7_SHOT=<png>, SEZ7_DUMP=1, SEZ7_LIST=<archive>.
    const QString shotPath = qEnvironmentVariable("SEZ7_SHOT");
    const QString listPath = qEnvironmentVariable("SEZ7_LIST");
    const QString opPath = qEnvironmentVariable("SEZ7_OP");
    const QString navPath = qEnvironmentVariable("SEZ7_NAV");
    const bool autoTest = !shotPath.isEmpty() || qEnvironmentVariableIsSet("SEZ7_DUMP") ||
                          !listPath.isEmpty() || !opPath.isEmpty() || !navPath.isEmpty();
    if (autoTest) {
        QTimer::singleShot(
            600, [&window, &app, shotPath, listPath, opPath, navPath, loadedFonts]() {
            if (qEnvironmentVariableIsSet("SEZ7_DUMP")) {
                fprintf(stdout, "fontDir=%s\nloadedFonts=%d\nappFont=%s\nbundledFamilies=%s\n",
                        qPrintable(findFontDir()), loadedFonts,
                        qPrintable(app.font().family()),
                        qPrintable(Sez7::Fonts::loadedFamilies().join(QLatin1Char(','))));
                fputs(qPrintable(window.debugState()), stdout);
            }
            if (!listPath.isEmpty()) {
                QString err;
                const auto entries = Sez7::SevenZZ::list(listPath, &err);
                fprintf(stdout, "list=%s entries=%d err=%s\n", qPrintable(listPath),
                        static_cast<int>(entries.size()), qPrintable(err));
                for (const auto &e : entries) {
                    QString cps;
                    for (const QChar &ch : e.path)
                        cps += QString::number(ch.unicode(), 16) + QLatin1Char(' ');
                    fprintf(stdout, "  %s name=%s path=%s cps=[%s] size=%lld\n",
                            e.isDir ? "[D]" : "[F]", qPrintable(e.name), qPrintable(e.path),
                            qPrintable(cps), static_cast<long long>(e.size));
                }
            }
            if (!opPath.isEmpty() && !listPath.isEmpty()) {
                if (opPath == QLatin1String("test")) {
                    QString err;
                    const bool ok = Sez7::SevenZZ::testArchive(listPath, {}, &err);
                    fprintf(stdout, "op=test ok=%d err=%s\n", ok ? 1 : 0, qPrintable(err));
                } else if (opPath == QLatin1String("checksum")) {
                    QString err;
                    const QString v = Sez7::SevenZZ::checksum(listPath, "CRC-32", &err);
                    fprintf(stdout, "op=checksum crc32=%s err=%s\n", qPrintable(v),
                            qPrintable(err));
                } else if (opPath == QLatin1String("benchmark")) {
                    QString err;
                    const QString v = Sez7::SevenZZ::benchmark(&err);
                    fprintf(stdout, "op=benchmark chars=%d err=%s\n", v.size(), qPrintable(err));
                } else if (opPath == QLatin1String("extract")) {
                    const QString dest = qEnvironmentVariable("SEZ7_OUTDIR");
                    QString err;
                    const bool ok = Sez7::SevenZZ::extract(listPath, dest, {}, &err);
                    fprintf(stdout, "op=extract ok=%d err=%s\n", ok ? 1 : 0, qPrintable(err));
                }
            }
            if (!navPath.isEmpty()) {
                Panel *lp = window.leftPanel();
                lp->navigateTo(navPath);
                DirModel *m = lp->model();
                fprintf(stdout, "nav=%s archive=%s entries=%d\n", qPrintable(navPath),
                        qPrintable(m->archivePath()), m->entryCount());
                for (int i = 0; i < m->entryCount(); ++i) {
                    const Entry e = m->entryAt(i);
                    fprintf(stdout, "  %s %s\n", e.isDir ? "[D]" : "[F]", qPrintable(e.path));
                }
            }
            if (!shotPath.isEmpty())
                window.grab().save(shotPath);
            app.quit();
        });
    }
    return app.exec();
}
