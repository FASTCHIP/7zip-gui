#include "progressdlg.h"
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QTimer>
#include <QVBoxLayout>
#ifdef _WIN32
#include <windows.h>
#else
#include <signal.h>
#include <sys/prctl.h>
#include <unistd.h>
#endif

#ifdef _WIN32
void JobProcess::setupChildProcess(){
    // Qt calls this only on Unix before exec(). Windows children are created by
    // CreateProcess, so there is no process group to configure here.
}
bool JobProcess::suspendGroup(bool paused){
    if(state()!=QProcess::Running)return false;
    const qint64 id=processId();
    // QProcess::processId() returns the PID of the started process on Windows.
    if(id<=0||id>qint64(0xFFFFFFFFu))return false;
    const HMODULE ntdll=GetModuleHandleW(L"ntdll.dll");
    if(!ntdll)return false;
    // Undocumented but stable ntdll exports: freeze/resume every thread of the
    // worker. There is no equivalent of a Unix process group on Windows.
    using NtProcessState=LONG (NTAPI *)(HANDLE);
    const auto change=reinterpret_cast<NtProcessState>(
        GetProcAddress(ntdll,paused?"NtSuspendProcess":"NtResumeProcess"));
    if(!change)return false;
    const HANDLE process=OpenProcess(PROCESS_SUSPEND_RESUME|PROCESS_QUERY_LIMITED_INFORMATION,
                                     FALSE,DWORD(id));
    if(!process)return false;
    const LONG status=change(process);
    CloseHandle(process);
    return status==0; // STATUS_SUCCESS
}
#else
void JobProcess::setupChildProcess(){
    // Only async-safe system calls before exec. Refuse a shared group.
    if (::setpgid(0,0) || ::prctl(PR_SET_PDEATHSIG,SIGKILL)) ::_exit(125);
}
bool JobProcess::suspendGroup(bool paused){
    const auto pid=pid_t(processId());
    return state()==QProcess::Running && pid>1 && ::getpgid(pid)==pid &&
           ::kill(-pid,paused?SIGSTOP:SIGCONT)==0;
}
#endif
static QString duration(qint64 sec){
    return QString("%1:%2:%3").arg(sec/3600,2,10,QChar('0')).arg(sec/60%60,2,10,QChar('0')).arg(sec%60,2,10,QChar('0'));
}
JobRow::JobRow(const QString &title,QWidget *parent):QWidget(parent){
    auto *box=new QVBoxLayout(this);box->setContentsMargins(8,8,8,8);
    auto *header=new QHBoxLayout;
    auto *label=new QLabel(this);label->setTextFormat(Qt::PlainText);
    label->setText(label->fontMetrics().elidedText(title,Qt::ElideMiddle,350));
    auto font=label->font();font.setBold(true);label->setFont(font);
    header->addWidget(label,1);
    pauseButton=new QPushButton(tr("Pause"),this);pauseButton->setObjectName("pauseJob");
    cancelButton=new QPushButton(tr("Cancel"),this);cancelButton->setObjectName("cancelQueued");
    for(auto *btn:{pauseButton,cancelButton}){btn->setAutoDefault(false);header->addWidget(btn);}
    pauseButton->hide();box->addLayout(header);
    bar=new QProgressBar(this);bar->setRange(0,100);bar->setValue(0);box->addWidget(bar);
    stats=new QLabel(tr("Queued"),this);stats->setObjectName("jobStats");box->addWidget(stats);
    connect(pauseButton,&QPushButton::clicked,this,&JobRow::togglePause);
    connect(cancelButton,&QPushButton::clicked,this,&JobRow::cancel);
}
void JobRow::begin(JobProcess *p){
    process=p;cancelButton->setObjectName("cancelJob");
    pauseButton->show();bar->setRange(0,0);clock.start();refresh();
    auto *timer=new QTimer(this);connect(timer,&QTimer::timeout,this,&JobRow::refresh);
    connect(p,QOverload<int,QProcess::ExitStatus>::of(&QProcess::finished),timer,&QTimer::stop);
    timer->start(320);
}
void JobRow::report(const QJsonObject &obj){
    if(finished||cancelled)return;
    int pct=qBound(0,obj["progress"].toInt(),100);
    if(pct<bar->value())phaseStart=clock.elapsed()-pausedTime;
    bar->setRange(0,100);bar->setValue(pct);
    done=obj["processed"].toVariant().toLongLong();total=obj["total"].toVariant().toLongLong();
    estimated=obj["estimated"].toBool();refresh();
}
void JobRow::refresh(){
    if(!running()||cancelled||waiting)return;
    auto elapsed=(paused?pauseStart:clock.elapsed())-pausedTime;
    QStringList fields{paused?tr("Paused"):tr("Running"),duration(elapsed/1000)};
    auto ms=elapsed-phaseStart;
    if(total>0&&done>0&&done<=total&&ms>=200){
        double rate=double(done)*1000.0/ms;
        fields<<QString(estimated?"≈ ":"")+tr("%1 MiB/s").arg(QLocale().toString(rate/1048576.0,'f',2));
        const double left=(total-done)/rate;
        if(left>=0&&left<360000)fields<<tr("Remaining: %1").arg(duration(qint64(left+0.5)));
    }else if(ms>=200&&bar->value()>0&&bar->value()<100){
        fields<<tr("Remaining: %1").arg(duration(qint64(ms*(100.0/bar->value()-1)/1000)));
    }
    stats->setText(fields.join("  ·  "));
}
void JobRow::togglePause(){
    if(!running()||cancelled||waiting||!process->suspendGroup(!paused))return;
    if(!paused)pauseStart=clock.elapsed();else pausedTime+=clock.elapsed()-pauseStart;
    paused=!paused;
    pauseButton->setText(paused?tr("Resume"):tr("Pause"));refresh();
}
void JobRow::setPendingInput(bool value){
    if(value&&paused)togglePause();
    waiting=value;pauseButton->setEnabled(!value&&!cancelled);cancelButton->setEnabled(!value&&!cancelled);
    if(waiting)stats->setText(tr("Waiting for confirmation"));else refresh();
}
void JobRow::cancel(){
    if(finished||cancelled||waiting)return;
    if(queued()){cancelled=true;end(false);emit removeQueued();return;}
    if(paused)togglePause();
    cancelled=true;pauseButton->setEnabled(false);cancelButton->setEnabled(false);
    stats->setText(tr("Cancelling..."));
    // A console worker never sees WM_CLOSE, so a bare terminate() on Windows
    // leaves the child running and the row stuck on "Cancelling...".
    const QPointer<JobProcess> guard(process);
    auto escalate=[guard]{
        if(!guard.isNull()&&guard->state()!=QProcess::NotRunning)guard->kill();
    };
#ifdef _WIN32
    if(process->state()==QProcess::Starting)
        connect(process,&QProcess::started,process,escalate);
    else
        escalate();
#else
    if(process->state()==QProcess::Running)process->terminate();
    else connect(process,&QProcess::started,process,&QProcess::terminate);
#endif
    // Even a handled SIGTERM may be delayed by I/O: Cancel must always end.
    QTimer::singleShot(2000,this,escalate);
}
void JobRow::end(bool ok){
    if(finished)return;
    finished=true;
    pauseButton->hide();cancelButton->hide();cancelButton->setObjectName("jobFinished");
    bar->setRange(0,100);if(ok)bar->setValue(100);else bar->hide();
    QString label=ok?tr("Completed"):cancelled?tr("Cancelled"):tr("Not completed");
    if(clock.isValid())label+="  ·  "+duration((clock.elapsed()-pausedTime)/1000);
    stats->setText(label);
}
ProgressDlg::ProgressDlg(QWidget *parent,bool single):QDialog(parent),single(single){
    setObjectName("operationManager");setWindowTitle(tr("Operations"));
    resize(620,single?200:330);setMinimumWidth(535);setModal(false);
    auto *box=new QVBoxLayout(this);summary=new QLabel(this);box->addWidget(summary);
    auto *area=new QScrollArea(this);area->setWidgetResizable(true);area->setFrameShape(QFrame::NoFrame);
    auto *contents=new QWidget;list=new QVBoxLayout(contents);list->setContentsMargins(0,0,0,0);list->setAlignment(Qt::AlignTop);
    area->setWidget(contents);box->addWidget(area);
    auto *footer=new QHBoxLayout;box->addLayout(footer);
    if(!single){
        auto *clear=new QPushButton(tr("Clear finished"),this);footer->addWidget(clear);
        connect(clear,&QPushButton::clicked,this,[this]{prune(0);});footer->addStretch();
        auto *hide=new QPushButton(tr("Background"),this);footer->addWidget(hide);
        connect(hide,&QPushButton::clicked,this,&ProgressDlg::reject);
    }
    connect(new QShortcut(QKeySequence(Qt::Key_Pause),this),&QShortcut::activated,this,[this]{
        for(auto *row:rows)if(row->running()){row->togglePause();break;}
    });
    recount();
}
void ProgressDlg::display(bool pin){
    pinned|=pin;showNormal();raise();activateWindow();
}
void ProgressDlg::reject(){
    if(single){for(auto *row:rows)row->cancel();return;}
    pinned=false;hide();
}
void ProgressDlg::prune(int keep){
    for(auto *row:QList<JobRow*>(rows))if(!row->running()&&!row->queued()&&keep--<=0){
        rows.removeOne(row);list->removeWidget(row);row->hide();row->deleteLater();
    }
}
JobRow *ProgressDlg::append(const QString &title){
    auto *row=new JobRow(title,this);rows.prepend(row);list->insertWidget(0,row);
    return row;
}
void ProgressDlg::recount(){
    int active=0,queued=0;
    for(auto *row:rows){if(row->running())++active;else if(row->queued())++queued;}
    setProperty("activeCount",active);setProperty("queuedCount",queued);
    summary->setText(tr("Active: %1    Queued: %2").arg(active).arg(queued));
    prune(12);
    if(!pinned&&!active&&!queued)hide();
}
