// GUI responsiveness measurements for long operations (test helper, BUILD_TESTING only).
//
// Drives the real MainWindow through its normal actions, then reports how long the
// GUI thread was blocked, how quickly Cancel takes effect, and the memory peaks.
// Prints exactly one MEASURE_JSON line on stdout; exit code 0 only when the
// operation really started, finished and reported Completed/Cancelled.
//
// usage: responsiveness <folder> <test|extract|list> <name> [cancelAfterMs] [limitMs]
#include <QAction>
#include <QApplication>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QSet>
#include <QStringList>
#include <QStatusBar>
#include <QTimer>
#include <QToolBar>
#include <cstdio>
#include <sys/resource.h>

#include "filemodel.h"
#include "i18n.h"
#include "mainwindow.h"
#include "panel.h"
#include "progressdlg.h"
#include "uitiming.h"

namespace {
qint64 statusKb(const char *key) {
    QFile file("/proc/self/status");
    if (!file.open(QIODevice::ReadOnly)) return -1;
    for (const QByteArray &line : file.readAll().split('\n')) {
        if (!line.startsWith(key)) continue;
        const auto parts = line.simplified().split(' ');
        if (parts.size() > 1) return parts.at(1).toLongLong();
    }
    return -1;
}
QString rowStatus(JobRow *row) {
    auto *label = row->findChild<QLabel *>("jobStats");
    return label ? label->text() : QString();
}
int countFiles(const QString &folder, qint64 *bytes) {
    int count = 0;
    qint64 total = 0;
    QDirIterator it(folder, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const QFileInfo info = it.fileInfo();
        if (info.isSymLink()) continue;
        const QString suffix = info.suffix().toLower();
        if (suffix == "7z" || suffix == "zip") continue;
        ++count;
        total += info.size();
    }
    if (bytes) *bytes = total;
    return count;
}
}  // namespace

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    qputenv("SEZ7_LANG", "ru");
    Sez7::I18n::install();
    const QStringList args = app.arguments();
    if (args.size() < 4) {
        fprintf(stderr, "usage: %s <folder> <test|extract|list> <name> [cancelAfterMs] [limitMs]\n",
                qPrintable(args.value(0)));
        return 2;
    }
    const QString folder = args.at(1);
    const QString scenario = args.at(2);
    const QString name = args.at(3);
    const int cancelAfter = args.size() > 4 ? args.at(4).toInt() : 0;
    const int limitMs = args.size() > 5 ? args.at(5).toInt() : 600000;
    if (scenario != "test" && scenario != "extract" && scenario != "list") {
        fprintf(stderr, "unknown scenario %s\n", qPrintable(scenario));
        return 2;
    }

    MainWindow window;
    window.show();
    QCoreApplication::processEvents();
    Panel *left = window.leftPanel();
    left->navigateTo(folder);
    left->focusView();
    // The panel refreshes its model asynchronously after navigateTo and a model
    // reset drops the selection, so select until the view really reports it.
    QElapsedTimer settle;
    settle.start();
    int rowsNow = 0, selected = 0;
    do {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        rowsNow = left->model()->rowCount();
        selected = left->selectNames(QSet<QString>{name});
        selected = left->selectedRows().size();
    } while (selected == 0 && settle.elapsed() < 3000);
    fprintf(stderr, "selection=%d/%d path=%s current=%s\n", selected, rowsNow,
            qPrintable(left->selectedPaths().value(0)), qPrintable(left->currentPath()));
    if (selected == 0) {
        fprintf(stderr, "cannot select %s in %s\n", qPrintable(name), qPrintable(folder));
        return 3;
    }

    // A 10 ms periodic timer: gaps between its timeouts are event-loop stalls.
    QElapsedTimer clock;
    clock.start();
    qint64 last = 0, maxGap = 0;
    int over50 = 0, over100 = 0, over250 = 0, ticks = 0;
    QStringList worst;  // timestamps of the longest stalls, to locate them in the run
    QTimer meter;
    meter.setTimerType(Qt::PreciseTimer);
    meter.setInterval(10);
    QObject::connect(&meter, &QTimer::timeout, [&] {
        const qint64 now = clock.nsecsElapsed() / 1000000;
        const qint64 gap = now - last;
        last = now;
        ++ticks;
        if (gap > maxGap) maxGap = gap;
        if (gap >= 50) ++over50;
        if (gap >= 100) ++over100;
        if (gap >= 250) {
            ++over250;
            worst << QStringLiteral("%1@%2").arg(gap).arg(now);
        }
    });

    bool started = false, cancelSent = false, stopped = false;
    qint64 cancelMs = -1, finishMs = -1;

    meter.start();
    last = clock.nsecsElapsed() / 1000000;
    const qint64 triggerAt = last;
    Sez7Profile::clear();

    if (scenario == "list") {
        left->navigateTo(QDir(folder).filePath(name));
    } else {
        QAction *action = scenario == "test" ? window.findChild<QAction *>("checkArchive") : nullptr;
        if (!action) {
            // The same caption may exist on more than one action; the toolbar one
            // is the Extract Here command, so scope the search to that toolbar.
            const QString wanted = QCoreApplication::translate("MainWindow", "Extract Here");
            if (auto *bar = window.findChild<QToolBar *>("mainToolBar"))
                for (auto *candidate : bar->actions())
                    if (candidate->text() == wanted) {
                        action = candidate;
                        break;
                    }
        }
        if (!action) {
            fprintf(stderr, "action for %s not found\n", qPrintable(scenario));
            return 2;
        }
        fprintf(stderr, "action=%s text=%s enabled=%d\n", qPrintable(action->objectName()),
                qPrintable(action->text()), action->isEnabled() ? 1 : 0);
        action->trigger();
        QCoreApplication::processEvents();
        fprintf(stderr, "after trigger status=%s\n", qPrintable(window.statusBar()->currentMessage()));
    }

    QEventLoop loop;
    QTimer poll;
    poll.setInterval(10);
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
        const qint64 now = clock.nsecsElapsed() / 1000000;
        if (auto *modal = QApplication::activeModalWidget()) {
            fprintf(stderr, "modal blocking: %s\n", qPrintable(modal->windowTitle()));
            modal->close();
        }
        const auto rows = window.findChildren<JobRow *>();
        bool busy = false;
        for (auto *row : rows) busy = busy || row->running() || row->queued();
        static qint64 lastTrace = 0;
        if (now - lastTrace >= 1000) {
            lastTrace = now;
            fprintf(stderr, "t=%lld rows=%d busy=%d started=%d\n", static_cast<long long>(now),
                    static_cast<int>(rows.size()), busy ? 1 : 0, started ? 1 : 0);
        }
        if (busy) started = true;
        if (busy && cancelAfter > 0 && !cancelSent && now - triggerAt >= cancelAfter) {
            for (auto *row : rows)
                if (row->running()) {
                    if (auto *button = row->findChild<QPushButton *>("cancelJob")) {
                        cancelMs = now;
                        button->click();
                        cancelSent = true;
                    }
                    break;
                }
        }
        if (started && !busy) {
            stopped = true;
            finishMs = now;
            loop.quit();
        } else if (!started && now - triggerAt > 5000) {
            loop.quit();  // no job appeared: report instead of waiting for the limit
        } else if (now - triggerAt > limitMs) {
            loop.quit();
        }
    });
    poll.start();
    QTimer::singleShot(limitMs + 5000, &loop, &QEventLoop::quit);
    loop.exec();

    const auto rows = window.findChildren<JobRow *>();
    QString status;
    for (auto *row : rows) {
        const QString text = rowStatus(row);
        if (!text.isEmpty()) status = text;
    }
    const auto completed = QCoreApplication::translate("ProgressDlg", "Completed");
    const auto cancelled = QCoreApplication::translate("ProgressDlg", "Cancelled");
    if (status.isEmpty()) status = window.statusBar()->currentMessage();
    const bool finishedOk = status.startsWith(completed) || status.startsWith(cancelled);

    rusage usage{};
    getrusage(RUSAGE_CHILDREN, &usage);

    QJsonObject out;
    out["scenario"] = scenario;
    out["name"] = name;
    out["wall_ms"] = finishMs > 0 ? finishMs - triggerAt : -1;
    out["max_stall_ms"] = maxGap;
    out["over50"] = over50;
    out["over100"] = over100;
    out["over250"] = over250;
    out["ticks"] = ticks;
    out["trigger_at_ms"] = triggerAt;
    out["stall_spans"] = QJsonArray::fromStringList(worst);
    out["cancel_after_ms"] = cancelAfter;
    out["cancel_latency_ms"] = (cancelMs > 0 && finishMs > 0) ? finishMs - cancelMs : -1;
    out["gui_peak_kb"] = statusKb("VmHWM:");
    out["child_peak_kb"] = static_cast<qint64>(usage.ru_maxrss);
    out["status"] = status;
    out["started"] = started;
    out["stopped"] = stopped;
    const QString profile = Sez7Profile::dump();
    if (!profile.isEmpty()) out["ui_profile"] = profile;
    if (scenario == "extract") {
        qint64 bytes = 0;
        out["files"] = countFiles(folder, &bytes);
        out["bytes"] = bytes;
    } else if (scenario == "list") {
        out["entries"] = left->model()->rowCount();
        out["archive"] = left->model()->archivePath();
    }
    meter.stop();
    fprintf(stdout, "MEASURE_JSON %s\n", QJsonDocument(out).toJson(QJsonDocument::Compact).constData());
    fflush(stdout);
    return (started && stopped && finishedOk && (cancelAfter == 0 || cancelSent)) ? 0 : 1;
}