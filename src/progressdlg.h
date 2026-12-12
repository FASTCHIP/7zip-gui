#pragma once

#include <QDialog>

class QLabel;
class QProgressBar;
class QPushButton;

// Modal progress dialog for 7zz operations, with a Cancel button.
class ProgressDlg : public QDialog {
    Q_OBJECT
public:
    explicit ProgressDlg(const QString &title, QWidget *parent = nullptr);

    void setProgress(int percent); // 0..100, or -1 for indeterminate
    void setLabel(const QString &text);
    bool isCancelled() const { return m_cancelled; }

    void reject() override { onCancel(); }

private slots:
    void onCancel();

private:
    QProgressBar *m_bar = nullptr;
    QLabel *m_label = nullptr;
    QPushButton *m_cancel = nullptr;
    bool m_cancelled = false;
};
