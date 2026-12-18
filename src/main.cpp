#include "backend.h"
#include "filemodel.h"
#include "fonts.h"
#include "i18n.h"
#include "mainwindow.h"
#include "panel.h"

#include "settings.h"
#include "theme.h"
#ifdef _WIN32
#include "win_integration.h"
#endif

#include <QApplication>
#include <QElapsedTimer>
#include <QTextCodec>
#include <QDir>
#include <QFont>
#include <QIcon>
#include <QTimer>

#ifdef SEZ7_TEST_HOOKS
#include "progressdlg.h"

#include <QAction>
#include <QComboBox>
#include <QDialog>
#include <QElapsedTimer>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QStatusBar>
#include <QTableView>
#include <QThread>
#include <functional>
#endif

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
        appDir + QStringLiteral("/../share/z-zip/fonts"),
        appDir + QStringLiteral("/../fonts"),
        appDir + QStringLiteral("/fonts"),
        QStringLiteral("/usr/share/z-zip/fonts"),
        QStringLiteral("/usr/share/fonts/z-zip"),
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

#ifdef SEZ7_TEST_HOOKS
// GUI jobs run worker.exe asynchronously, so a hook that lists a panel right
// after navigating sees an empty view. These helpers pump the event loop until
// the shared operation queue drains, and drive real toolbar actions.

int envInt(const char *name, int fallback) {
    bool valid = false;
    const int value = qEnvironmentVariable(name).toInt(&valid);
    return valid ? value : fallback;
}

QPair<int, int> jobCounts(MainWindow *window) {
    int active = 0, queued = 0;
    for (auto *manager : window->findChildren<ProgressDlg *>()) {
        active += manager->property("activeCount").toInt();
        queued += manager->property("queuedCount").toInt();
    }
    return {active, queued};
}

void reportJobs(const char *tag, MainWindow *window) {
    const auto counts = jobCounts(window);
    QString workers;
    for (auto *proc : window->findChildren<JobProcess *>())
        workers += QStringLiteral("%1/%2 ").arg(proc->processId()).arg(int(proc->state()));
    fprintf(stdout, "%s active=%d queued=%d workers=[%s]\n", tag, counts.first, counts.second,
            qPrintable(workers.simplified()));
}

bool pumpUntil(const std::function<bool()> &done, int timeoutMs) {
    QElapsedTimer clock;
    clock.start();
    for (;;) {
        if (done())
            return true;
        if (clock.elapsed() >= timeoutMs)
            return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(10);
    }
}

// The password prompt is a real modal dialog with its own event loop, so it
// must be answered from a timer that fires inside that loop. The value is read
// from the environment and never printed.
class PromptAnswerer : public QObject {
public:
    explicit PromptAnswerer(const QByteArray &key) : m_key(key) {
        m_timer.setInterval(120);
        connect(&m_timer, &QTimer::timeout, this, &PromptAnswerer::poll);
        m_timer.start();
    }
    int answered = 0;

private:
    void poll() {
        if (m_key.isEmpty())
            return;
        QWidget *modal = QApplication::activeModalWidget();
        if (auto *prompt = qobject_cast<QInputDialog *>(modal)) {
            prompt->setTextValue(QString::fromUtf8(m_key));
            prompt->accept();
            ++answered;
            fprintf(stdout, "prompt.answered=single n=%d\n", answered);
            return;
        }
        auto *dialog = qobject_cast<QDialog *>(modal);
        if (!dialog)
            return;
        // A nested chain asks one key per level (levelPassword0..N). A single
        // SEZ7_PASSWORD fills every level; unit separators split several keys.
        const QStringList keys = QString::fromUtf8(m_key).split(QChar(0x1f));
        bool filled = false;
        for (auto *edit : dialog->findChildren<QLineEdit *>()) {
            const QString name = edit->objectName();
            if (!name.startsWith(QLatin1String("levelPassword")))
                continue;
            bool valid = false;
            const int level = name.mid(13).toInt(&valid);
            edit->setText(keys.size() > 1 ? keys.value(valid ? level : 0) : keys.first());
            filled = true;
        }
        if (!filled)
            return;
        dialog->accept();
        ++answered;
        fprintf(stdout, "prompt.answered=levels n=%d\n", answered);
    }
    QByteArray m_key;
    QTimer m_timer;
};

// Every queued row must reach a final state: a dropped m_pending entry would
// otherwise look like a successful drain.
void reportRows(MainWindow *window) {
    const QString queuedText = QCoreApplication::translate("JobRow", "Queued");
    const QString cancelledText = QCoreApplication::translate("JobRow", "Cancelled");
    int queued = 0, finished = 0, cancelled = 0;
    for (auto *row : window->findChildren<JobRow *>()) {
        auto *label = row->findChild<QLabel *>(QStringLiteral("jobStats"));
        const QString text = label ? label->text() : QString();
        if (text == queuedText) {
            ++queued;
        } else if (!text.isEmpty()) {
            ++finished;
            if (text.startsWith(cancelledText))
                ++cancelled;
        }
    }
    fprintf(stdout, "job.rows queued=%d finished=%d cancelled=%d\n", queued, finished,
            cancelled);
}

QAction *toolAction(MainWindow *window, const char *name) {
    return window->findChild<QAction *>(QString::fromLatin1(name));
}

void printPanel(const char *tag, Panel *panel) {
    DirModel *model = panel->model();
    fprintf(stdout, "%s archive=%s path=%s prefix=%s entries=%d encrypted=%d pending=%s chain=%s\n",
            tag, qPrintable(model->archivePath()), qPrintable(panel->currentPath()),
            qPrintable(model->prefix()), model->entryCount(),
            panel->property("encrypted").toBool() ? 1 : 0,
            qPrintable(panel->property("pending").toString()),
            qPrintable(QString::fromUtf8(QJsonDocument(panel->property("chain").toJsonArray())
                                             .toJson(QJsonDocument::Compact))));
    for (int i = 0; i < model->entryCount(); ++i) {
        const Entry e = model->entryAt(i);
        // Code points prove the name survived the worker round trip as UTF-16,
        // not as mojibake re-decoded from the console code page.
        QString cps;
        for (const QChar &ch : e.name)
            cps += QString::number(ch.unicode(), 16) + QLatin1Char(' ');
        fprintf(stdout, "  %s %s size=%lld cps=[%s]\n", e.isDir ? "[D]" : "[F]",
                qPrintable(e.path), static_cast<long long>(e.size), qPrintable(cps.trimmed()));
    }
}

// Drive one real operation through the toolbar and wait for the queue.
bool runJobAction(MainWindow *window, const QString &action, int timeoutMs, int cancelAfterMs,
                  const QString &shotWhile) {
    QAction *test = toolAction(window, "checkArchive");
    QAction *extract = toolAction(window, "extractHere");
    if (!test || !extract) {
        fprintf(stdout, "job.error=missing_action test=%d extract=%d\n", test ? 1 : 0,
                extract ? 1 : 0);
        return false;
    }
    auto busy = [window] {
        const auto counts = jobCounts(window);
        return counts.first > 0 || counts.second > 0;
    };
    if (action == "test" || action == "extract") {
        (action == "test" ? test : extract)->trigger();
        const bool drained = pumpUntil([&busy] { return !busy(); }, timeoutMs);
        fprintf(stdout, "job.action=%s drained=%d\n", qPrintable(action), drained ? 1 : 0);
        reportJobs("job.after", window);
        return drained;
    }
    if (action == "queue") {
        // One long extraction, then two Test actions that must wait in m_pending.
        extract->trigger();
        const bool started = pumpUntil([window] { return jobCounts(window).first > 0; }, 10000);
        fprintf(stdout, "job.queue.primary=%d\n", started ? 1 : 0);
        test->trigger();
        test->trigger();
        const bool pending = pumpUntil([window] { return jobCounts(window).second >= 2; }, 5000);
        reportJobs("job.queue.rows", window);
        if (!shotWhile.isEmpty())
            for (auto *manager : window->findChildren<ProgressDlg *>())
                if (manager->isVisible()) manager->grab().save(shotWhile);
        fprintf(stdout, "job.queue.pending=%d\n", pending ? 1 : 0);
        const bool drained = pumpUntil([&busy] { return !busy(); }, timeoutMs);
        fprintf(stdout, "job.queue.drained=%d\n", drained ? 1 : 0);
        reportJobs("job.after", window);
        reportRows(window);
        return drained && pending;
    }
    if (action == "cancel") {
        extract->trigger();
        const bool started = pumpUntil([window] { return jobCounts(window).first > 0; }, 10000);
        fprintf(stdout, "job.cancel.started=%d\n", started ? 1 : 0);
        pumpUntil([] { return false; }, qMax(50, cancelAfterMs));
        JobRow *row = nullptr;
        for (auto *candidate : window->findChildren<JobRow *>())
            if (candidate->running()) { row = candidate; break; }
        if (!row) {
            fprintf(stdout, "job.cancel.row=0\n");
            return false;
        }
        row->cancel();
        fprintf(stdout, "job.cancel.requested=1\n");
        const bool drained = pumpUntil([&busy] { return !busy(); }, timeoutMs);
        fprintf(stdout, "job.cancel.drained=%d\n", drained ? 1 : 0);
        reportJobs("job.after", window);
        reportRows(window);
        return drained;
    }
    fprintf(stdout, "job.error=unknown_action\n");
    return false;
}
#endif

} // namespace

int main(int argc, char *argv[]) {
    QElapsedTimer startupClock;
    startupClock.start();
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
    const qint64 timingApp = startupClock.elapsed();
    app.setDesktopFileName("z-zip");
    app.setApplicationName(QStringLiteral("z-zip"));
    app.setApplicationDisplayName(QStringLiteral("Z-ZIP"));
    app.setOrganizationDomain(QStringLiteral("z-zip.local"));
    QIcon appIcon = QIcon::fromTheme(QStringLiteral("z-zip"));
    if (appIcon.isNull()) {
        const QString dir = QCoreApplication::applicationDirPath();
        for (const QString &rel : {QStringLiteral("/../share/icons/z-zip.ico"),
                                    QStringLiteral("/../share/icons/hicolor/48x48/apps/z-zip.png"),
                                    QStringLiteral("/../share/z-zip/z-zip.png")}) {
            if (QFileInfo::exists(dir + rel)) {
                appIcon = QIcon(dir + rel);
                break;
            }
        }
    }
    app.setWindowIcon(appIcon);

    // Bundled fonts: the app must not depend on the system font set.
    const QString fontDir = findFontDir();
    [[maybe_unused]] const int loadedFonts = fontDir.isEmpty() ? 0 : Sez7::Fonts::loadFromDirectory(fontDir);
    const qint64 timingFonts = startupClock.elapsed();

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

    // OS context-menu verbs: z-zip <verb> [paths...] (Caja extension).
    QString cliVerb;
    QStringList cliArgs;
#ifdef _WIN32
    // Native Windows arguments are UTF-16. Raw argv is in the ANSI code page,
    // so decoding it as UTF-8 rejects every Cyrillic path and exits with 2.
    const QStringList arguments = QCoreApplication::arguments();
#else
    QStringList arguments;
    arguments.reserve(argc);
    // Do not operate on a different file if an invalid byte sequence
    // would be replaced with U+FFFD during conversion.
    for (int i=0;i<argc;++i) {
        const QString arg = QString::fromUtf8(argv[i]);
        if (arg.toUtf8() != QByteArray(argv[i])) return 2;
        arguments << arg;
    }
#endif
    if (arguments.size() > 1) {
        cliVerb = arguments.at(1);
        if(arguments.size()==2 && QFileInfo::exists(cliVerb) && !QStringList{"open","add","add-7z","add-zip","add-volume","add-iso","convert","split","combine","test","extract-folder","extract-to","extract-here"}.contains(cliVerb)) {
            cliArgs << QFileInfo(cliVerb).absoluteFilePath(); cliVerb="open";
        }
        for (int i = 2; i < arguments.size(); ++i)
            cliArgs << arguments.at(i);
    }

    gWindow = new MainWindow;
    const qint64 timingWindow = startupClock.elapsed();
    if (cliVerb.isEmpty() || cliVerb == "open") gWindow->show();
    else app.setQuitOnLastWindowClosed(false);
    const qint64 timingShow = startupClock.elapsed();
    QObject::connect(gWindow, &MainWindow::languageChanged, qApp, &relaunchForLanguage);
    if (!cliVerb.isEmpty()) {
        QTimer::singleShot(0, [cliVerb, cliArgs]() { gWindow->cliRun(cliVerb, cliArgs); });
    }

#ifdef SEZ7_TEST_HOOKS
    // CI/test hooks: SEZ7_SHOT=<png>, SEZ7_DUMP=1, SEZ7_LIST=<archive>,
    // SEZ7_NAV=<dir|archive>, SEZ7_WAIT_JOB (wait for the async worker job),
    // SEZ7_JOB=test|extract|queue|cancel, SEZ7_PASSWORD (answered into the
    // prompt, never printed), SEZ7_JOB_MS / SEZ7_CANCEL_AFTER_MS deadlines.
    const QString shotPath = qEnvironmentVariable("SEZ7_SHOT");
    const QString listPath = qEnvironmentVariable("SEZ7_LIST");
    const QString opPath = qEnvironmentVariable("SEZ7_OP");
    const QString navPath = qEnvironmentVariable("SEZ7_NAV");
    const QString rightNav = qEnvironmentVariable("SEZ7_NAV_RIGHT");
    const QString compareMode = qEnvironmentVariable("SEZ7_COMPARE");
    const QString jobAction = qEnvironmentVariable("SEZ7_JOB");
    const QString integrationAction = qEnvironmentVariable("SEZ7_INTEGRATION");
    const bool showChoices = qEnvironmentVariableIsSet("SEZ7_CHOICES");
    const QString upAction = qEnvironmentVariable("SEZ7_UP");
    const QString pickDrive = qEnvironmentVariable("SEZ7_PICK_DRIVE");
    const bool cliWait = qEnvironmentVariableIsSet("SEZ7_CLI_WAIT");
    const int hookDelay = envInt("SEZ7_HOOK_DELAY_MS", 600);
    const bool waitJob = qEnvironmentVariable("SEZ7_WAIT_JOB") != QLatin1String("0");
    const int waitMs = envInt("SEZ7_JOB_MS", 20000);
    const bool autoTest = !shotPath.isEmpty() || qEnvironmentVariableIsSet("SEZ7_DUMP") ||
                          qEnvironmentVariableIsSet("SEZ7_TR") || !listPath.isEmpty() ||
                          !opPath.isEmpty() || !navPath.isEmpty() || !rightNav.isEmpty() ||
                          !compareMode.isEmpty() || !jobAction.isEmpty() ||
                          !integrationAction.isEmpty() || showChoices || !upAction.isEmpty() ||
                          !pickDrive.isEmpty() || cliWait;
    if (autoTest) {
        QTimer::singleShot(
            hookDelay, [&app, &startupClock, shotPath, listPath, opPath, navPath, rightNav,
                        compareMode, jobAction, integrationAction, showChoices, upAction,
                        pickDrive, cliWait, waitJob, waitMs, loadedFonts, timingApp,
                        timingFonts, timingWindow, timingShow]() {
            if (qEnvironmentVariableIsSet("SEZ7_TIMING"))
                fprintf(stdout, "timing app_ms=%lld fonts_ms=%lld window_ms=%lld show_ms=%lld\n",
                        static_cast<long long>(timingApp), static_cast<long long>(timingFonts),
                        static_cast<long long>(timingWindow), static_cast<long long>(timingShow));
            if (cliWait) {
                Panel *leftWait = gWindow->leftPanel();
                const bool settled = pumpUntil(
                    [leftWait] {
                        return leftWait->property("pending").toString().isEmpty() &&
                               jobCounts(gWindow).first == 0 && jobCounts(gWindow).second == 0;
                    }, waitMs);
                fprintf(stdout, "cli.wait settled=%d archive=%s entries=%d total_ms=%lld\n",
                        settled ? 1 : 0, qPrintable(leftWait->model()->archivePath()),
                        leftWait->model()->entryCount(),
                        static_cast<long long>(startupClock.elapsed()));
            }
            if (qEnvironmentVariableIsSet("SEZ7_DUMP")) {
                fprintf(stdout, "lang=%s\n", qPrintable(Sez7::I18n::language()));
                fprintf(stdout, "uiProfile=%s\n",
                        qPrintable(Sez7::Settings::uiProfileKey(Sez7::Theme::activeProfile())));
                fprintf(stdout, "uiProfileSetting=%s\n",
                        qPrintable(Sez7::Settings::uiProfileKey(
                            Sez7::Settings::instance().uiProfile())));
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
            Panel *left = gWindow->leftPanel();
            PromptAnswerer prompts(qgetenv("SEZ7_PASSWORD"));
            const QString nestedMember = qEnvironmentVariable("SEZ7_NESTED");
            if (!navPath.isEmpty()) {
                left->navigateTo(navPath);
                // An archive is opened by an asynchronous worker job, so the
                // dump must wait for it; a directory navigates synchronously.
                if (waitJob && QFileInfo(navPath).isFile() &&
                    Sez7::SevenZZ::isArchivePath(navPath)) {
                    QElapsedTimer clock;
                    clock.start();
                    bool sawJob = false;
                    const bool settled = pumpUntil(
                        [left, &sawJob] {
                            const auto counts = jobCounts(gWindow);
                            if (counts.first || counts.second) sawJob = true;
                            return left->property("pending").toString().isEmpty() &&
                                   counts.first == 0 && counts.second == 0;
                        },
                        waitMs);
                    const bool listed =
                        left->model()->archivePath() == QFileInfo(navPath).absoluteFilePath();
                    fprintf(stdout,
                            "nav.wait settled=%d listed=%d saw_job=%d entries=%d elapsed=%lld "
                            "prompts=%d\n",
                            settled ? 1 : 0, listed ? 1 : 0, sawJob ? 1 : 0,
                            left->model()->entryCount(),
                            static_cast<long long>(clock.elapsed()), prompts.answered);
                }
                DirModel *model = left->model();
                fprintf(stdout, "nav=%s archive=%s entries=%d path=%s\n", qPrintable(navPath),
                        qPrintable(model->archivePath()), model->entryCount(),
                        qPrintable(left->currentPath()));
                for (int i = 0; i < model->entryCount(); ++i) {
                    const Entry e = model->entryAt(i);
                    fprintf(stdout, "  %s %s\n", e.isDir ? "[D]" : "[F]", qPrintable(e.path));
                }
            }
            if (!nestedMember.isEmpty()) {
                // Enter on an archive entry opens the next chain layer through
                // another real worker job (with its own password prompt).
                const bool revealed = left->revealMember(nestedMember, false);
                fprintf(stdout, "nested.reveal=%d\n", revealed ? 1 : 0);
                left->openSelected();
                const bool settled = pumpUntil(
                    [left] {
                        return left->property("pending").toString().isEmpty() &&
                               jobCounts(gWindow).first == 0 && jobCounts(gWindow).second == 0;
                    },
                    waitMs);
                fprintf(stdout, "nested.settled=%d entries=%d prompts=%d\n", settled ? 1 : 0,
                        left->model()->entryCount(), prompts.answered);
                printPanel("panel.nested", left);
            }
            if (!rightNav.isEmpty()) {
                Panel *right = gWindow->rightPanel();
                right->navigateTo(rightNav);
                if (waitJob) {
                    pumpUntil([right] {
                        return right->property("pending").toString().isEmpty() &&
                               jobCounts(gWindow).first == 0 && jobCounts(gWindow).second == 0;
                    }, waitMs);
                }
                printPanel("panel.right", right);
            }
            if (!compareMode.isEmpty()) {
                // Compare folders is a real GUI action: metadata is synchronous
                // and content comparison runs in a modal dialog with a worker-
                // free background thread. Drive it like a user and report the
                // resulting status message / differences table.
                const bool tree = compareMode == QLatin1String("tree");
                const char *actionName = tree ? "compareTree" :
                    compareMode == QLatin1String("meta") ? "compareFolders" : "compareContents";
                QTimer giveUp;
                giveUp.setSingleShot(true);
                bool timedOut = false;
                QObject::connect(&giveUp, &QTimer::timeout, [&timedOut] {
                    timedOut = true;
                    if (auto *d = gWindow->findChild<QDialog *>("contentProgress"))
                        d->reject();
                });
                giveUp.start(waitMs);
                auto *act = gWindow->findChild<QAction *>(QString::fromLatin1(actionName));
                const bool found = act != nullptr;
                if (act)
                    act->trigger();
                giveUp.stop();
                const QString message = gWindow->statusBar()
                    ? gWindow->statusBar()->currentMessage() : QString();
                fprintf(stdout, "compare.mode=%s action=%d timedout=%d status=%s\n",
                        qPrintable(compareMode), found ? 1 : 0, timedOut ? 1 : 0,
                        qPrintable(message));
                if (auto *table = gWindow->findChild<QTableView *>("treeDifferences")) {
                    fprintf(stdout, "compare.rows=%d\n",
                            table->model() ? table->model()->rowCount() : -1);
                    if (QWidget *report = table->window())
                        report->close();
                }
            }
            if (!jobAction.isEmpty()) {
                printPanel("panel.before", left);
                const bool done = runJobAction(gWindow, jobAction, waitMs,
                                               envInt("SEZ7_CANCEL_AFTER_MS", 700),
                                               qEnvironmentVariable("SEZ7_SHOT_RUNNING"));
                fprintf(stdout, "job.result=%s prompts=%d\n", done ? "ok" : "failed",
                        prompts.answered);
                printPanel("panel.after", left);
            }
            if (!upAction.isEmpty()) {
                left->goUp();
                fprintf(stdout, "up.path=%s entries=%d\n", qPrintable(left->currentPath()),
                        left->model()->entryCount());
            }
            if (!pickDrive.isEmpty()) {
                auto *combo = left->findChild<QComboBox *>();
                const int index = combo ? combo->findText(pickDrive) : -1;
                if (index >= 0)
                    QMetaObject::invokeMethod(combo, "activated", Qt::DirectConnection,
                                              Q_ARG(int, index));
                fprintf(stdout, "pick=%s index=%d path=%s entries=%d\n",
                        qPrintable(pickDrive), index, qPrintable(left->currentPath()),
                        left->model()->entryCount());
            }
            if (showChoices) {
                Panel *leftPanel = gWindow->leftPanel();
                Panel *rightPanel = gWindow->rightPanel();
                fprintf(stdout, "choices.left=%s\n", qPrintable(leftPanel->pathChoices().join(QLatin1Char('|'))));
                fprintf(stdout, "choices.right=%s\n", qPrintable(rightPanel->pathChoices().join(QLatin1Char('|'))));
            }
#ifdef _WIN32
            if (!integrationAction.isEmpty()) {
                bool ok = false;
                if (integrationAction == QLatin1String("enable"))
                    ok = Sez7::WinIntegration::setExplorerContextMenu(
                        true, QCoreApplication::applicationFilePath(),
                        Sez7::Settings::instance().language() == QLatin1String("ru"));
                else if (integrationAction == QLatin1String("disable"))
                    ok = Sez7::WinIntegration::setExplorerContextMenu(false, QString(), false);
                else if (integrationAction == QLatin1String("status"))
                    ok = true;
                fprintf(stdout, "integration.action=%s ok=%d enabled=%d\n",
                        qPrintable(integrationAction), ok ? 1 : 0,
                        Sez7::WinIntegration::explorerContextMenuEnabled() ? 1 : 0);
                app.quit();
                return;
            }
#endif
            if (!shotPath.isEmpty())
                gWindow->grab().save(shotPath);
            app.quit();
        });
    }
#endif
    return app.exec();
}
