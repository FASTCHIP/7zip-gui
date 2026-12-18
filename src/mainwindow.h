#include <QJsonObject>
#include <QTemporaryDir>
#include <memory>
#include <QProcess>
#pragma once

#include <QMainWindow>
#include <QSplitter>

#include "settings.h"

class QActionGroup;
class QFileInfo;
class QMenu;
class Panel;
class ProgressDlg;
class JobRow;
class QSplitter;
class QToolBar;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);

    QString debugState() const;
    Panel *leftPanel() const { return m_left; }
    Panel *rightPanel() const { return m_right; }
    QByteArray splitterState() const { return m_splitter->saveState(); }
    void setSplitterState(const QByteArray &state) { m_splitter->restoreState(state); }

    // OS context-menu verbs (Caja extension):
    // open / test / extract-here / extract-folder / extract-to / add
    void cliRun(const QString &verb, const QStringList &args);

signals:
    void editFinished(bool saved);
    void archiveSearchFinished(QString ticket,QJsonObject result,bool success);
    void languageChanged();

private slots:
    void onOpenRequested(const QString &path);
    void onStatusMessage(const QString &text);
    void onSelectionSummary(const QString &text);

private:
    void buildCentral();
    void createMenus();
    void createToolBar();
    void applyToolbar();
    void applyUiProfile(Sez7::UiProfile profile);
    void createStatusBar();

    Panel *activePanel() const;
    void openWithSystem(const QString &path);
    void openSelectedWithSystem();
    void previewMember(Panel *panel,const QString &member);
    bool canModifyArchive(Panel *panel) const;
    void findInArchive();
    void recoverZipCopy();
    bool requestArchiveSecret(QJsonObject &request);
    bool requestLevelSecrets(QJsonObject &request);
    void archiveAction(Panel *panel,const QString &action,QStringList sources={});
    void editText(QJsonObject request,QByteArray bytes);
    void editExternal(QJsonObject request,const QByteArray &bytes);
    void dragSelection(Panel *panel,QWidget *source);
    void exportDrag(QJsonObject request);
    QList<std::shared_ptr<QTemporaryDir>> m_exports;
    qint64 m_exported=0;

    // File
    void fileOpenInside(bool outer=false);
    void fileOpenOutside();
    void fileRename();
    void fileDelete();
    void fileProperties();
    void fileCreateFolder();
    void fileCreateFile();
    void fileUtility(const QString &op);
    void compareFolderContents(bool recursive=false);
    void markFiles(bool select, bool type);
    // 7zz backend operations
    QFileInfo firstSelectedInfo();
    void startJob(QJsonObject request, Panel *target = nullptr, bool cli = false, JobRow *queued = nullptr);
    void jobEnded();
    ProgressDlg *m_manager = nullptr;
    struct Pending { QJsonObject req; JobRow *row; };
    QList<Pending> m_pending;
    void transfer(bool move);
    void addFiles(const QStringList &paths, bool cli, const QString &verb="add");
    void fileParts(const QString &op, const QString &path, bool cli);
    void closeEvent(QCloseEvent *event) override;
    int m_jobs = 0;
    void toolAdd();
    void toolExtractHere();
    void toolTest();
    void fileChecksum(const QString &type);
    // Edit
    void editSelectAll();
    void editDeselectAll();
    void editInvert();
    // View
    void viewSetMode(int mode);
    void viewSort(int column);
    void viewUnsorted();
    void viewOpenRoot();
    void viewUpOneLevel();
    void viewRefresh();
    // Favorites
    void favAddBookmark();
    void gotoBookmark(int slot);
    // Tools / Help
    void toolsOptions();
    void desktopIntegration();
    void toolsBenchmark();
    void benchmarkReport(const QJsonObject &result);
    void checksumReport(const QJsonObject &result);
    void archiveUpdateMode();
    bool chooseVolumeCopy(QJsonObject &req);
    void helpContents();
    void helpAbout();

    QSplitter *m_splitter = nullptr;
    QToolBar *m_toolBar = nullptr;
    QToolBar *m_archiveBar = nullptr;
    QMenu *m_buttonMenu = nullptr;
    Panel *m_left = nullptr;
    Panel *m_right = nullptr;
    Panel *m_active = nullptr;
    QMenu *m_historyMenu = nullptr;
    QActionGroup *m_viewModeGroup = nullptr;
    bool m_autoRefresh = true;
};
