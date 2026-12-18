#include <QJsonArray>
#pragma once

#include <QAbstractItemView>
#include <QWidget>
#include <QSet>

class QComboBox;
class QFileSystemWatcher;
class QListView;
class QStackedWidget;
class QTimer;
class QToolButton;
class QTreeView;
class DirModel;

// One 7-Zip FM panel: address bar + file view (tree / list / icons).
class Panel : public QWidget {
    Q_OBJECT
public:
    enum ViewMode { LargeIcons = 0, SmallIcons, List, Details };

    explicit Panel(QWidget *parent = nullptr);

    DirModel *model() const { return m_model; }

    QString currentPath() const { return m_path; }
    void showArchive(const QString &archive, const QJsonArray &items, const QString &revision={},
                     const QJsonArray &chain={},QString prefix={});
    QString archiveLabel() const;
    void navigateTo(const QString &path);
    void goUp();
    void goBack();
    QStringList history() const { return m_history; }
    QStringList pathChoices() const;

    void setViewMode(ViewMode mode);
    ViewMode viewMode() const { return m_viewMode; }

    void setSort(int column, Qt::SortOrder order);
    void setUnsorted();
    void setAutoRefresh(bool on);
    // While a long job writes into the shown folder, watcher events must not
    // reload the listing on every file: keep them pending and apply one reload
    // after the job ends.
    void setRefreshPaused(bool on);

    QModelIndexList selectedRows() const;
    QStringList selectedPaths() const;
    QString selectionSummary() const;

    void selectAllItems();
    void deselectAllItems();
    int selectDifferences(const Panel &other);
    int selectNames(const QSet<QString> &names);
    void invertSelection();
    void markMatching(bool select, bool type, const QString &mask = {});

    void renameSelected();
    void openSelected();

    void focusPathBar();
    void focusView();
    bool revealLocal(const QString &directory,const QString &name);
    bool revealMember(const QString &path,bool folder);

signals:
    void previewRequested(const QString &member);
    void filesDropped(const QStringList &paths,bool &accepted);
    void dragRequested(QWidget *source);
    void nestedRequested(const QJsonArray &chain,const QString &prefix);
    void compressionMenu(const QPoint &globalPos);
    void archiveRequested(const QString &path);
    void activeChanged(Panel *panel);
    void statusMessage(const QString &text);
    void openRequested(const QString &path);
    void selectionChanged(const QString &summary);

protected:
    void focusInEvent(QFocusEvent *event) override;

private slots:
    void onActivated(const QModelIndex &index);
    void onPathSubmitted();
    void onUpClicked();
    void onDirChanged(const QString &watchedPath);
    void onCurrentRowChanged(const QModelIndex &current, const QModelIndex &previous);
    void applyPendingRefresh();

private:
    void setupUi();
    QAbstractItemView *activeView() const;
    void pushHistory(const QString &path);
    void refreshPathChoices();

    DirModel *m_model = nullptr;
    QTreeView *m_tree = nullptr;
    QListView *m_list = nullptr;
    QStackedWidget *m_stack = nullptr;
    QComboBox *m_pathEdit = nullptr;
    QToolButton *m_upBtn = nullptr;
    QToolButton *m_browseBtn = nullptr;
    QFileSystemWatcher *m_watcher = nullptr;
    QTimer *m_refreshTimer = nullptr;

    QString m_path;
    QString m_totalInfo;
    ViewMode m_viewMode = Details;
    QStringList m_history;
    bool m_autoRefresh = true;
    bool m_refreshPaused = false;
    bool m_refreshPending = false;
};
