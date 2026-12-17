#include "backend.h"
#include "filemodel.h"
#include "fonts.h"
#include "i18n.h"
#include "mainwindow.h"
#include "panel.h"

#include "settings.h"
#include "theme.h"

#include <QApplication>
#include <QTextCodec>
#include <QDir>
#include <QFont>
#include <QIcon>
#include <QTimer>

#ifndef _WIN32
#include <langinfo.h>
#include <locale.h>
#endif

namespace {

// Force a UTF-8 locale before QApplication is constructed, so file names
// (and later archive entry names) are not mangled under a C/POSIX locale.
void ensureUtf8Locale() {
#ifndef _WIN32
    setlocale(LC_ALL, "");
    const char *codeset = nl_langinfo(CODESET);
    const QString cs = QString::fromLatin1(codeset ? codeset : "");
    if (cs.compare(QStringLiteral("UTF-8"), Qt::CaseInsensitive) != 0) {
        qputenv("LC_ALL", "C.UTF-8");
        qputenv("LANG", "C.UTF-8");
        setlocale(LC_ALL, "");
    }
#endif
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

MainWindow *gWindow = nullptr;

// Rebuild the whole main window so every tr() string is resolved in the
// newly selected language; paths, geometry and splitter are preserved.
void relaunchForLanguage() {
    MainWindow *old = gWindow;
    auto location = [](Panel *panel) {
        const auto archive = panel->model()->archivePath();
        return archive.isEmpty() ? panel->currentPath() : archive;
    };
    const QString leftPath = location(old->leftPanel());
    const QString rightPath = location(old->rightPanel());
    const QByteArray geometry = old->saveGeometry();
    const QByteArray splitter = old->splitterState();
    old->hide();
    old->deleteLater();
    Sez7::I18n::install();
    gWindow = new MainWindow;
    gWindow->restoreGeometry(geometry);
    gWindow->show();
    gWindow->setSplitterState(splitter);
    gWindow->leftPanel()->navigateTo(leftPath);
    gWindow->rightPanel()->navigateTo(rightPath);
    QObject::connect(gWindow, &MainWindow::languageChanged, qApp, &relaunchForLanguage);
}

} // namespace

int main(int argc, char *argv[]) {
    ensureUtf8Locale();

    // Match the system locale to the UI language so dates and plural forms
    // follow it. ru_RU.UTF-8 is optional (glibc name: ru_RU.utf8); otherwise
    // the UTF-8 C locale set above is kept.
#ifndef _WIN32
    if (Sez7::I18n::language() == QLatin1String("ru") && setlocale(LC_ALL, "ru_RU.UTF-8")) {
        qputenv("LC_ALL", "ru_RU.UTF-8");
        qputenv("LANG", "ru_RU.UTF-8");
    }
#endif

    // Apply UI scale before QApplication creation (QT_SCALE_FACTOR).
    Sez7::Settings &settings = Sez7::Settings::instance();
    const int scale = settings.uiScalePercent();
    if (scale > 0 && scale != 100)
        qputenv("QT_SCALE_FACTOR", QByteArray::number(double(scale) / 100.0, 'f', 2));
    qputenv("QT_ENABLE_HIGHDPI_SCALING", "1");

    // Respect explicit QPA overrides, including offscreen tests.
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM") &&
        !qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY") &&
        qgetenv("XDG_SESSION_TYPE") != "x11")
        qputenv("QT_QPA_PLATFORM", "wayland;xcb");
    // A minimal host can lack even the C.UTF-8 locale. Never let a local
    // 8-bit codec silently erase non-ASCII path components.
    QTextCodec::setCodecForLocale(QTextCodec::codecForName("UTF-8"));
    QApplication app(argc, argv);
    app.setDesktopFileName("7zip-gui");
    app.setApplicationName(QStringLiteral("7zip-gui"));
    app.setApplicationDisplayName(QStringLiteral("7-Zip File Manager"));
    app.setOrganizationDomain(QStringLiteral("7zip-gui.local"));
    app.setWindowIcon(QIcon::fromTheme(QStringLiteral("7zip-gui")));

    // Bundled fonts: the app must not depend on the system font set.
    const QString fontDir = findFontDir();
    [[maybe_unused]] const int loadedFonts = fontDir.isEmpty() ? 0 : Sez7::Fonts::loadFromDirectory(fontDir);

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

    // Localization: Russian by default; English is the tr() source language.
    Sez7::I18n::install();

    // OS context-menu verbs: 7zip-gui <verb> [paths...] (Caja extension).
    QString cliVerb;
    QStringList cliArgs;
    if (argc > 1) {
        // Do not operate on a different file if an invalid byte sequence
        // would be replaced with U+FFFD during conversion.
        for (int i=1;i<argc;++i)
            if (QString::fromUtf8(argv[i]).toUtf8()!=QByteArray(argv[i])) return 2;
        cliVerb = QString::fromUtf8(argv[1]);
        if(argc==2 && QFileInfo::exists(cliVerb) && !QStringList{"open","add","add-7z","add-zip","add-volume","split","combine","test","extract-folder","extract-to","extract-here"}.contains(cliVerb)) {
            cliArgs << QFileInfo(cliVerb).absoluteFilePath(); cliVerb="open";
        }
        for (int i = 2; i < argc; ++i)
            cliArgs << QString::fromUtf8(argv[i]);
    }

    gWindow = new MainWindow;
    if (cliVerb.isEmpty() || cliVerb == "open") gWindow->show();
    else app.setQuitOnLastWindowClosed(false);
    QObject::connect(gWindow, &MainWindow::languageChanged, qApp, &relaunchForLanguage);
    if (!cliVerb.isEmpty()) {
        QTimer::singleShot(50, [cliVerb, cliArgs]() { gWindow->cliRun(cliVerb, cliArgs); });
    }

#ifdef SEZ7_TEST_HOOKS
    // CI/test hooks: SEZ7_SHOT=<png>, SEZ7_DUMP=1, SEZ7_LIST=<archive>.
    const QString shotPath = qEnvironmentVariable("SEZ7_SHOT");
    const QString listPath = qEnvironmentVariable("SEZ7_LIST");
    const QString opPath = qEnvironmentVariable("SEZ7_OP");
    const QString navPath = qEnvironmentVariable("SEZ7_NAV");
    const bool autoTest = !shotPath.isEmpty() || qEnvironmentVariableIsSet("SEZ7_DUMP") ||
                          qEnvironmentVariableIsSet("SEZ7_TR") || !listPath.isEmpty() ||
                          !opPath.isEmpty() || !navPath.isEmpty();
    if (autoTest) {
        QTimer::singleShot(
            600, [&app, shotPath, listPath, opPath, navPath, loadedFonts]() {
            if (qEnvironmentVariableIsSet("SEZ7_DUMP")) {
                fprintf(stdout, "lang=%s\n", qPrintable(Sez7::I18n::language()));
                fprintf(stdout, "platform=%s\n", qPrintable(app.platformName()));
                fprintf(stdout, "fontDir=%s\nloadedFonts=%d\nappFont=%s\nbundledFamilies=%s\n",
                        qPrintable(findFontDir()), loadedFonts,
                        qPrintable(app.font().family()),
                        qPrintable(Sez7::Fonts::loadedFamilies().join(QLatin1Char(','))));
                fputs(qPrintable(gWindow->debugState()), stdout);
            }
            if (qEnvironmentVariableIsSet("SEZ7_TR")) {
                // Verify the embedded translator and plural rules end-to-end.
                auto probe = [](const char *ctx, const char *src, const char *dis, int n) {
                    fprintf(stdout, "tr %s|%s|%d => %s\n", ctx, src, n,
                            qPrintable(QCoreApplication::translate(ctx, src, dis, n)));
                };
                probe("MainWindow", "&File", nullptr, -1);
                probe("MainWindow", "&View", nullptr, -1);
                probe("MainWindow", "&View", "viewer", -1);
                probe("MainWindow", "&Edit", nullptr, -1);
                probe("MainWindow", "&Edit", "editor", -1);
                probe("MainWindow", "Lar&ge Icons", nullptr, -1);
                probe("MainWindow", "&Options...", nullptr, -1);
                probe("MainWindow", "Ready", nullptr, -1);
                probe("DirModel", "%n folders", nullptr, 1);
                probe("DirModel", "%n folders", nullptr, 2);
                probe("DirModel", "%n folders", nullptr, 5);
                probe("DirModel", "%n folders", nullptr, 11);
                probe("DirModel", "%n folders", nullptr, 21);
                probe("DirModel", "%n files", nullptr, 1);
                probe("DirModel", "%n files", nullptr, 3);
                probe("Panel", "%n items (%1)", nullptr, 2);
                probe("Panel", "%n items (%1)", nullptr, 5);
                probe("ProgressDlg", "Cancel", nullptr, -1);
                probe("QObject", "Cannot start %1", nullptr, -1);
            }
            if (!qEnvironmentVariable("SEZ7_RELAUNCH").isEmpty()) {
                // Verify the live language switch: rebuild the window in the
                // requested language, then let the remaining hooks run on it.
                Sez7::Settings::instance().setLanguage(qEnvironmentVariable("SEZ7_RELAUNCH"));
                relaunchForLanguage();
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
                Panel *lp = gWindow->leftPanel();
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
                gWindow->grab().save(shotPath);
            app.quit();
        });
    }
#endif
    return app.exec();
}
