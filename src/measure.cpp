#include "mainwindow.h"
#include "panel.h"
#include "filemodel.h"
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QStatusBar>
#include <QTableWidget>
#include <QTabWidget>
#include <QThread>
#include <QVBoxLayout>

namespace {
void formatTable(QTableWidget *table,const QStringList &titles){
    table->setColumnCount(titles.size());table->setHorizontalHeaderLabels(titles);
    table->setAlternatingRowColors(true);table->verticalHeader()->hide();
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->setWordWrap(false);
}
void cell(QTableWidget *t,int row,int col,const QString &value){
    auto *item=new QTableWidgetItem(value);t->setItem(row,col,item);
    if(col>0)item->setTextAlignment(Qt::AlignRight|Qt::AlignVCenter);
}
void copyAndClose(QDialog *d,QVBoxLayout *layout,const QString &report){
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Close,d);
    buttons->button(QDialogButtonBox::Close)->setText(QObject::tr("Close"));
    auto *copy=buttons->addButton(QObject::tr("Copy report"),QDialogButtonBox::ActionRole);
    QObject::connect(copy,&QPushButton::clicked,d,[report]{QApplication::clipboard()->setText(report);});
    QObject::connect(buttons,&QDialogButtonBox::rejected,d,&QDialog::reject);layout->addWidget(buttons);
}
}

void MainWindow::fileChecksum(const QString &type){
    const auto paths=activePanel()->selectedPaths();
    if(paths.isEmpty()||paths.size()!=activePanel()->selectedRows().size()){
        statusBar()->showMessage(tr("Select one or more local files."));return;
    }
    for(const auto &p:paths){QFileInfo info(p);if(!info.isFile()||info.isSymLink()){
        statusBar()->showMessage(tr("Select one or more local files."));return;}}
    startJob({{"op","hash"},{"paths",QJsonArray::fromStringList(paths)},{"name",type}});
}
void MainWindow::checksumReport(const QJsonObject &result){
    const auto values=result["digests"].toArray();const auto algo=result["algorithm"].toString();
    QDialog d(this);d.setWindowTitle(tr("Checksum")+" — "+algo);d.resize(850,380);
    auto *box=new QVBoxLayout(&d);
    auto *caption=new QLabel(tr("%1 · Files: %2").arg(algo).arg(values.size()),&d);
    caption->setTextFormat(Qt::PlainText);box->addWidget(caption);
    auto *table=new QTableWidget(&d);table->setObjectName("checksumTable");
    formatTable(table,{tr("File"),tr("Bytes"),algo});table->setRowCount(values.size());
    table->horizontalHeader()->setSectionResizeMode(0,QHeaderView::Interactive);table->setColumnWidth(0,200);
    table->horizontalHeader()->setSectionResizeMode(2,QHeaderView::Stretch);table->setTextElideMode(Qt::ElideMiddle);
    QString report;
    for(int i=0;i<values.size();++i){
        const auto row=values.at(i).toObject();const auto path=row["path"].toString();const auto digest=row["digest"].toString();
        cell(table,i,0,QFileInfo(path).fileName());cell(table,i,1,QString::number(row["size"].toVariant().toLongLong()));cell(table,i,2,digest);
        table->item(i,0)->setToolTip(path.toHtmlEscaped());
        auto escaped=path;escaped.replace("\\","\\\\").replace("\r","\\r").replace("\n","\\n");
        report+=(escaped==path?QString():QString("\\"))+digest+"  "+escaped+"\n";
    }
    auto *full=new QPlainTextEdit(&d);full->setReadOnly(true);full->setMaximumHeight(88);
    connect(table,&QTableWidget::currentCellChanged,&d,[=](int row,int,int,int){
        if(row<0)return;
        const auto entry=values.at(row).toObject();
        full->setPlainText(entry["path"].toString()+"\n"+entry["digest"].toString());
    });
    box->addWidget(table);box->addWidget(full);if(!values.isEmpty())table->setCurrentCell(0,0);
    copyAndClose(&d,box,report);d.exec();
}
void MainWindow::toolsBenchmark(){
    QDialog d(this);d.setWindowTitle(tr("Benchmark"));d.setMinimumWidth(405);
    auto *form=new QFormLayout(&d);auto *threads=new QSpinBox(&d);threads->setObjectName("benchThreads");
    threads->setRange(1,qBound(1,QThread::idealThreadCount(),32));threads->setValue(qMin(4,threads->maximum()));
    auto *dict=new QComboBox(&d);dict->setObjectName("benchDictionary");
    for(int log=18;log<=25;++log)dict->addItem(log<20?QString::number(1<<(log-10))+tr(" KiB"):QString::number(1<<(log-20))+tr(" MiB"),log);
    dict->setCurrentIndex(2);form->addRow(tr("Threads:"),threads);form->addRow(tr("Maximum dictionary:"),dict);
    auto *hint=new QLabel(&d);hint->setWordWrap(true);form->addRow(hint);
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&d);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Start"));buttons->button(QDialogButtonBox::Cancel)->setText(tr("Cancel"));
    auto changed=[=]{
        const int n=threads->value();const bool ok=(1LL<<dict->currentData().toInt())*10*((n+1)/2)+qint64(n)*(16<<20)<=(2LL<<30);
        buttons->button(QDialogButtonBox::Ok)->setEnabled(ok);
        hint->setText(ok?tr("One LZMA pass. Pause or stop it in Operations (Ctrl+J)."):
                         tr("Reduce dictionary size or thread count. Benchmark budget: 2 GiB."));
    };
    connect(dict,QOverload<int>::of(&QComboBox::currentIndexChanged),&d,changed);
    connect(threads,QOverload<int>::of(&QSpinBox::valueChanged),&d,changed);changed();
    form->addRow(buttons);connect(buttons,&QDialogButtonBox::accepted,&d,&QDialog::accept);
    connect(buttons,&QDialogButtonBox::rejected,&d,&QDialog::reject);
    if(d.exec()==QDialog::Accepted)startJob({{"op","benchmark"},{"paths",QJsonArray{"/"}},
        {"threads",threads->value()},{"dictLog",dict->currentData().toInt()}});
}
void MainWindow::benchmarkReport(const QJsonObject &r){
    QDialog d(this);d.setWindowTitle(tr("Benchmark")+" — LZMA");d.resize(950,470);
    auto *box=new QVBoxLayout(&d);
    const auto title=tr("%1 MIPS  ·  CPU %2%  ·  Threads: %3  ·  Memory: %4 MiB")
        .arg(r["mips"].toInt()).arg(r["usage"].toInt()).arg(r["threads"].toInt()).arg(r["memoryMiB"].toInt());
    auto *summary=new QLabel(title,&d);auto font=summary->font();font.setBold(true);summary->setFont(font);box->addWidget(summary);
    auto *tabs=new QTabWidget(&d);box->addWidget(tabs);
    auto *results=new QWidget(tabs);auto *inside=new QVBoxLayout(results);
    tabs->addTab(results,tr("Results"));
    const auto rows=r["rows"].toArray();auto *table=new QTableWidget(results);table->setObjectName("benchmarkTable");
    formatTable(table,{tr("Dict. KiB"),tr("Pack KiB/s"),tr("CPU %"),tr("Pack MIPS"),tr("Unpack KiB/s"),tr("CPU %"),tr("Unpack MIPS")});
    auto *header=table->horizontalHeader();
    header->setSectionResizeMode(QHeaderView::Stretch);
    for(int col:{2,5})header->setSectionResizeMode(col,QHeaderView::ResizeToContents);
    header->setMinimumHeight(header->fontMetrics().lineSpacing()*2+12);
    header->setDefaultAlignment(Qt::AlignCenter);
    table->setRowCount(rows.size());int peak=1;
    for(int i=0;i<rows.size();++i){
        const auto row=rows.at(i).toObject();cell(table,i,0,QString::number(1<<(row["log"].toInt()-10)));
        int col=1;
        for(auto key:{"compress","decompress"}){
            auto values=row[key].toArray();
            for(int j:{0,1,3})cell(table,i,col++,QString::number(values.at(j).toInt()));
            peak=qMax(peak,values.at(3).toInt());
        }
    }
    inside->addWidget(table,1);
    auto *pack=new QProgressBar(results),*unpack=new QProgressBar(results);
    auto *packing=new QLabel(results),*unpacking=new QLabel(results);
    for(auto *bar:{pack,unpack}){
        bar->setRange(0,peak);bar->setTextVisible(false);bar->setFixedHeight(12);
        inside->addWidget(bar==pack?packing:unpacking);inside->addWidget(bar);
    }
    auto showRow=[=](int i){
        if(i<0||i>=rows.size())return;
        const auto row=rows.at(i).toObject();
        packing->setText(tr("Compressing: %1 MIPS").arg(row["compress"].toArray().at(3).toInt()));
        unpacking->setText(tr("Decompressing: %1 MIPS").arg(row["decompress"].toArray().at(3).toInt()));
        pack->setValue(row["compress"].toArray().at(3).toInt());unpack->setValue(row["decompress"].toArray().at(3).toInt());
    };
    connect(table,&QTableWidget::currentCellChanged,&d,[showRow](int i,int,int,int){showRow(i);});
    if(!rows.isEmpty())table->setCurrentCell(rows.size()-1,0);
    auto *raw=new QPlainTextEdit(tabs);raw->setReadOnly(true);raw->setLineWrapMode(QPlainTextEdit::NoWrap);
    raw->setPlainText(r["text"].toString());tabs->addTab(raw,tr("Engine output"));
    copyAndClose(&d,box,r["text"].toString());d.exec();
}
