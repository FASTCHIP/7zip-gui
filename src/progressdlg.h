#pragma once
#include <QDialog>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QProcess>
#include <QPointer>
#include <QMap>
class QLabel;
class QProgressBar;
class QPushButton;
class QVBoxLayout;

// Each subprocess has its own Linux process group: pause must also stop its 7zz.
class JobProcess final : public QProcess {
public:
    using QProcess::QProcess;
    bool suspendGroup(bool paused);
protected:
    void setupChildProcess() override;
};

class JobRow final : public QWidget {
    Q_OBJECT
public:
    explicit JobRow(const QString &label, QWidget *parent);
    void begin(JobProcess *process);
    void report(const QJsonObject &obj);
    void end(bool ok);
    void setPendingInput(bool waiting);
    bool isCancelled() const { return cancelled; }
    bool running() const { return !finished && !process.isNull(); }
    bool queued() const { return !finished && process.isNull(); }
    void cancel();
    void togglePause();
signals:
    void removeQueued();
private:
    void refresh();
    QPointer<JobProcess> process;
    QProgressBar *bar;
    QPushButton *pauseButton, *cancelButton;
    QLabel *stats;
    QElapsedTimer clock;
    qint64 pauseStart=0,pausedTime=0,phaseStart=0,done=0,total=0;
    bool paused=false,cancelled=false,finished=false,estimated=false,waiting=false;
};
class ProgressDlg final : public QDialog {
    Q_OBJECT
public:
    explicit ProgressDlg(QWidget *parent,bool single=false);
    JobRow *append(const QString &title);
    void recount();
    void display(bool pin=false);
    void reject() override;
private:
    void prune(int keep);
    QList<JobRow*> rows;
    QVBoxLayout *list;
    QLabel *summary;
    bool pinned=false,single=false;
};
