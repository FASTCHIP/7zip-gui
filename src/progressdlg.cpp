#include "progressdlg.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QVBoxLayout>

ProgressDlg::ProgressDlg(const QString &title, QWidget *parent) : QDialog(parent) {
    setWindowTitle(title);
    setModal(true);
    setMinimumWidth(380);

    auto *layout = new QVBoxLayout(this);
    m_label = new QLabel(tr("Working..."), this);
    m_label->setTextFormat(Qt::PlainText);
    layout->addWidget(m_label);

    m_bar = new QProgressBar(this);
    m_bar->setRange(0, 100);
    m_bar->setValue(0);
    layout->addWidget(m_bar);

    auto *buttons = new QHBoxLayout();
    buttons->addStretch();
    m_cancel = new QPushButton(tr("Cancel"), this);
    buttons->addWidget(m_cancel);
    layout->addLayout(buttons);

    connect(m_cancel, &QPushButton::clicked, this, &ProgressDlg::onCancel);
}

void ProgressDlg::setProgress(int percent) {
    if (percent < 0) {
        m_bar->setRange(0, 0); // indeterminate
    } else {
        m_bar->setRange(0, 100);
        m_bar->setValue(percent);
    }
}

void ProgressDlg::setLabel(const QString &text) {
    m_label->setText(text);
}

void ProgressDlg::onCancel() {
    m_cancelled = true;
    m_cancel->setEnabled(false);
    m_label->setText(tr("Cancelling..."));
}
