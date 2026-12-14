#pragma once
#include <QDialog>
#include <QJsonObject>
#include <QString>

class QCheckBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QShowEvent;

// Standalone search over the open container. The dialog never runs work
// itself: it emits requested({query,content,caseSensitive,wildcard,cursor?}) and
// renders the parent's {matches:[{path,folder,size}],skipped,truncated,next?} reply.
// Member paths are shown as plain text and kept verbatim in the item data;
// nothing from a member is interpreted as markup.
class ArchiveSearch final : public QDialog {
    Q_OBJECT
public:
    explicit ArchiveSearch(QWidget *parent = nullptr);
    // Renders one finished reply. Calling it ends the busy state.
    void setResults(const QJsonObject &result);
    void searchFailed();
signals:
    void requested(QJsonObject fields);
    void stopRequested();
    void chosen(QString path, bool folder);
protected:
    void showEvent(QShowEvent *event) override;
private:
    void submit(bool append=false);
    QString nextCursor;
    bool appending = false;
    QPushButton *more;
    void setBusy(bool value);
    void clearResults();
    void updateStatus();
    void activate(QListWidgetItem *item);
    // Single source of truth for the option enable state: names-only matchers
    // are enabled exactly while the dialog is idle and the other matcher is off.
    void syncOptions();
    QLineEdit *query;
    QCheckBox *content;
    QCheckBox *wildcard;
    QCheckBox *caseSensitive;
    QPushButton *run;
    QPushButton *closeButton;
    QListWidget *results;
    QLabel *status;
    bool busy = false;
    bool searched = false;
    int skipped = 0;
    bool truncated = false;
};