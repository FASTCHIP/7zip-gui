#include "panel.h"

#include "backend.h"
#include "filemodel.h"

#include <QApplication>
#include <QDropEvent>
#include <QMimeData>
#include <QUrl>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QFocusEvent>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QJsonObject>
#include <QItemSelectionModel>
#include <QLineEdit>
#include <QListView>
#include <QPersistentModelIndex>
#include <QSet>
#include <QSignalBlocker>
#include <QRegularExpression>
#include <QStackedWidget>
#include <QStorageInfo>
#include <QStyle>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>

#include <functional>

#include <algorithm>

namespace {
// Do not let Qt's default model drop logic insert rows or delete the source.
QStringList localDrop(const QDropEvent *event,QWidget *view) {
    if(!(event->possibleActions()&Qt::CopyAction)||event->source()==view)return {};
    const auto *mime=event->mimeData();
    if(!mime || !mime->hasUrls())return {};
    QStringList paths;
    auto urls=mime->urls();
    if(urls.size()>4096)return {};
    for(const auto &url:urls){
        if(!url.isValid()||!url.isLocalFile()||!url.authority().isEmpty()||url.hasQuery()||url.hasFragment())return {};
        const QString path=url.toLocalFile();
        if(path.isEmpty()||!QDir::isAbsolutePath(path)||path.contains(QChar(0))||path=="/")return {};
        paths<<path;
    }
    return paths;
}
template<class View> class CopyView final : public View {
public:
    ::Panel *panel;
    explicit CopyView(::Panel *p):View(p),panel(p){}
protected:
    void startDrag(Qt::DropActions) override {emit panel->dragRequested(this);}
    void dragEnterEvent(QDragEnterEvent *event) override {allow(event);}
    void dragMoveEvent(QDragMoveEvent *event) override {allow(event);}
    void allow(QDropEvent *event){
        if(localDrop(event,this).isEmpty()){event->ignore();return;}
        event->setDropAction(Qt::CopyAction);event->accept();
    }
    void dropEvent(QDropEvent *event) override {
        const auto paths=localDrop(event,this);
        if(paths.isEmpty()){event->ignore();return;}
        bool accepted=false;
        emit panel->filesDropped(paths,accepted);
        if(!accepted){event->ignore();return;}
        event->setDropAction(Qt::CopyAction);event->accept();
    }
};
void enableCopies(QAbstractItemView *view){
    view->setDragDropMode(QAbstractItemView::DragDrop);
    view->setDragEnabled(true);view->setAcceptDrops(true);
    view->viewport()->setAcceptDrops(true);view->setDefaultDropAction(Qt::CopyAction);
    view->setDropIndicatorShown(false);
}
}

class PathCombo final : public QComboBox {
public:
    explicit PathCombo(QWidget *parent) : QComboBox(parent) {}
    std::function<void()> prepare;
    void showPopup() override {
        if (prepare) prepare();
        QComboBox::showPopup();
    }
};

Panel::Panel(QWidget *parent) : QWidget(parent) {
    setupUi();
}

void Panel::setupUi() {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);

    // --- navigation row ---
    auto *navRow = new QHBoxLayout();
    navRow->setSpacing(4);

    m_upBtn = new QToolButton(this);
    QIcon upIcon = QIcon::fromTheme(QStringLiteral("go-up"));
    if (upIcon.isNull())
        upIcon = style()->standardIcon(QStyle::SP_ArrowUp);
    m_upBtn->setIcon(upIcon);
    m_upBtn->setToolTip(tr("Up One Level (Backspace)"));
    m_upBtn->setAutoRaise(true);
    navRow->addWidget(m_upBtn);

    auto *pathCombo = new PathCombo(this);
    pathCombo->prepare = [this] { refreshPathChoices(); };
    m_pathEdit = pathCombo;
    m_pathEdit->setEditable(true);
    m_pathEdit->setInsertPolicy(QComboBox::NoInsert);
    m_pathEdit->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    navRow->addWidget(m_pathEdit, 1);
    m_browseBtn = new QToolButton(this);
    m_browseBtn->setObjectName(QStringLiteral("browseFolder"));
    QIcon openIcon = QIcon::fromTheme(QStringLiteral("document-open"));
    if (openIcon.isNull()) openIcon = QIcon::fromTheme(QStringLiteral("folder-open"));
    if (openIcon.isNull()) openIcon = style()->standardIcon(QStyle::SP_DirOpenIcon);
    m_browseBtn->setIcon(openIcon);
    m_browseBtn->setToolTip(tr("Choose folder…"));
    m_browseBtn->setAutoRaise(true);
    navRow->addWidget(m_browseBtn);
    connect(m_browseBtn, &QToolButton::clicked, this, [this] {
        const QString start = m_path.isEmpty() ? QDir::homePath() : m_path;
        const QString dir = QFileDialog::getExistingDirectory(
            this, tr("Choose folder…"), start,
            QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
        if (!dir.isEmpty()) navigateTo(dir);
    });

    layout->addLayout(navRow);

    // --- model ---
    m_model = new DirModel(this);

    // --- Details view (tree with columns) ---
    m_tree = new CopyView<QTreeView>(this);
    m_tree->setModel(m_model);
    m_tree->setRootIsDecorated(false);
    m_tree->setIndentation(0);
    m_tree->setAllColumnsShowFocus(true);
    m_tree->setSortingEnabled(true);
    m_tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_tree->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setSectionResizeMode(DirModel::ColName, QHeaderView::Interactive);
    m_tree->header()->resizeSection(DirModel::ColName, 300);
    m_tree->header()->setSortIndicator(DirModel::ColName, Qt::AscendingOrder);

    // --- List / Icons view ---
    m_list = new CopyView<QListView>(this);
    m_list->setModel(m_model);
    m_list->setViewMode(QListView::ListMode);
    m_list->setIconSize(QSize(16, 16));
    m_list->setResizeMode(QListView::Adjust);
    m_list->setUniformItemSizes(true);
    m_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_list->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_list->setWrapping(true);

    m_stack = new QStackedWidget(this);
    m_stack->addWidget(m_tree); // index 0 = Details
    m_stack->addWidget(m_list); // index 1 = List / Icons
    m_stack->setCurrentWidget(m_tree);
    layout->addWidget(m_stack, 1);

    m_watcher = new QFileSystemWatcher(this);
    m_refreshTimer = new QTimer(this);
    m_refreshTimer->setSingleShot(true);
    m_refreshTimer->setInterval(250);
    connect(m_refreshTimer, &QTimer::timeout, this, &Panel::applyPendingRefresh);

    for(auto *view : QList<QAbstractItemView*>{m_tree,m_list}) {
        enableCopies(view);
        view->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(view,&QWidget::customContextMenuRequested,this,[this,view](const QPoint &pos){
            const auto idx=view->indexAt(pos);
            if(!idx.isValid())return;
            if(!view->selectionModel()->isSelected(idx))
                view->selectionModel()->setCurrentIndex(idx,QItemSelectionModel::ClearAndSelect|QItemSelectionModel::Rows);
            emit activeChanged(this);
            emit compressionMenu(view->viewport()->mapToGlobal(pos));
        });
    }
    // --- connections ---
    connect(m_tree, &QTreeView::activated, this, &Panel::onActivated);
    connect(m_list, &QListView::activated, this, &Panel::onActivated);
    connect(m_tree->selectionModel(), &QItemSelectionModel::currentChanged, this,
            &Panel::onCurrentRowChanged);
    connect(m_list->selectionModel(), &QItemSelectionModel::currentChanged, this,
            &Panel::onCurrentRowChanged);
    connect(m_upBtn, &QToolButton::clicked, this, &Panel::onUpClicked);
    connect(m_pathEdit->lineEdit(), &QLineEdit::returnPressed, this, &Panel::onPathSubmitted);
    connect(m_pathEdit, QOverload<int>::of(&QComboBox::activated), this, [this](int index) {
        if (index < 0) return;
        const QString chosen = m_pathEdit->itemText(index);
        if (!chosen.isEmpty()) navigateTo(chosen);
    });
    connect(m_watcher, &QFileSystemWatcher::directoryChanged, this, &Panel::onDirChanged);
    connect(m_model, &DirModel::totalInfo, this, [this](const QString &text) {
        m_totalInfo = text;
        emit selectionChanged(m_totalInfo);
    });
    connect(m_model, &DirModel::loadError, this,
            [this](const QString &message) { emit statusMessage(message); });
    // Any real reload (explicit or our own) satisfies the pending change.
    connect(m_model, &QAbstractItemModel::modelReset, this, [this] { m_refreshPending = false; });
    refreshPathChoices();
}

QAbstractItemView *Panel::activeView() const {
    return (m_viewMode == Details) ? static_cast<QAbstractItemView *>(m_tree)
                                   : static_cast<QAbstractItemView *>(m_list);
}

void Panel::focusInEvent(QFocusEvent *event) {
    emit activeChanged(this);
    QWidget::focusInEvent(event);
}

void Panel::focusPathBar() {
    m_pathEdit->lineEdit()->setFocus();
    m_pathEdit->lineEdit()->selectAll();
}

QStringList Panel::pathChoices() const {
    QStringList out;
    if (!m_pathEdit) return out;
    for (int i = 0; i < m_pathEdit->count(); ++i) out << m_pathEdit->itemText(i);
    return out;
}

void Panel::refreshPathChoices() {
    if (!m_pathEdit || !m_pathEdit->lineEdit()) return;
    const QString current = m_pathEdit->lineEdit()->text();
    const int cursor = m_pathEdit->lineEdit()->cursorPosition();
    QSignalBlocker blocker(m_pathEdit);
    QStringList choices;
#ifdef Q_OS_WIN
    // Drive roots are the primary switch target on Windows; history follows.
    for (const QFileInfo &drive : QDir::drives()) {
        QString root = QDir::toNativeSeparators(drive.absoluteFilePath());
        while (root.size() > 3 && root.endsWith(QLatin1Char('\\'))) root.chop(1);
        if (!root.isEmpty() && !choices.contains(root, Qt::CaseInsensitive)) choices << root;
    }
#else
    choices << QStringLiteral("/");
    // On Linux the path selector is the drive/volume switcher: list real
    // mounted filesystems, then the home folder and common mount points.
    static const QSet<QString> virtualFs = {
        QStringLiteral("proc"), QStringLiteral("sysfs"), QStringLiteral("devtmpfs"),
        QStringLiteral("devpts"), QStringLiteral("tmpfs"), QStringLiteral("cgroup"),
        QStringLiteral("cgroup2"), QStringLiteral("ramfs"), QStringLiteral("securityfs"),
        QStringLiteral("debugfs"), QStringLiteral("tracefs"), QStringLiteral("pstore"),
        QStringLiteral("autofs"), QStringLiteral("mqueue"), QStringLiteral("hugetlbfs"),
        QStringLiteral("fusectl"), QStringLiteral("bpf"), QStringLiteral("configfs"),
        QStringLiteral("efivarfs"), QStringLiteral("selinuxfs"), QStringLiteral("overlay")
    };
    QStringList mounts;
    for (const QStorageInfo &vol : QStorageInfo::mountedVolumes()) {
        if (!vol.isValid() || !vol.isReady() || virtualFs.contains(vol.fileSystemType())) continue;
        const QString root = QDir::cleanPath(vol.rootPath());
        if (!root.startsWith(QLatin1Char('/')) || root.isEmpty()) continue;
        if (root == QLatin1String("/") || choices.contains(root) || mounts.contains(root)) continue;
        mounts << root;
    }
    std::sort(mounts.begin(), mounts.end());
    choices << mounts;
    const QString home = QDir::cleanPath(QDir::homePath());
    if (!home.isEmpty() && !choices.contains(home)) choices << home;
    for (const QString &dir : {QStringLiteral("/mnt"), QStringLiteral("/media")})
        if (QDir(dir).exists() && !choices.contains(dir)) choices << dir;
#endif
    for (int i = m_history.size() - 1; i >= 0; --i) {
        const QString path = QDir::toNativeSeparators(QDir::cleanPath(m_history.at(i)));
        if (!path.isEmpty() && !choices.contains(path, Qt::CaseInsensitive)) choices << path;
    }
    m_pathEdit->clear();
    m_pathEdit->addItems(choices);
    m_pathEdit->setEditable(true);
    m_pathEdit->setEditText(current);
    m_pathEdit->lineEdit()->setCursorPosition(qBound(0, cursor, current.size()));
}

int Panel::selectDifferences(const Panel &other) {
    QHash<QString,Entry> peers;
    for(int row=0;row<other.model()->rowCount();++row){
        const auto e=other.model()->entryAt(row);
        peers.insert(e.name,e);
    }
    QSet<QString> names;
    for(int row=0;row<m_model->rowCount();++row){
        const auto e=m_model->entryAt(row);
        const auto it=peers.constFind(e.name);
        if(it==peers.cend()||it->isDir!=e.isDir||(!e.isDir&&(it->size!=e.size||it->mtime!=e.mtime)))
            names.insert(e.name);
    }
    return selectNames(names);
}

int Panel::selectNames(const QSet<QString> &names) {
    QItemSelection ranges;
    int count=0,start=-1;
    for(int row=0;row<=m_model->rowCount();++row){
        if(row<m_model->rowCount()){
            if(names.contains(m_model->entryAt(row).name)){
                if(start<0)start=row;
                ++count;
                continue;
            }
        }
        if(start>=0){
            ranges.select(m_model->index(start,0),m_model->index(row-1,m_model->columnCount()-1));
            start=-1;
        }
    }
    activeView()->selectionModel()->select(ranges,QItemSelectionModel::ClearAndSelect);
    return count;
}

void Panel::focusView() {
    activeView()->setFocus();
}

bool Panel::revealLocal(const QString &directory,const QString &name){
    if(!m_model->archivePath().isEmpty()||m_model->recursive()||!QFileInfo(directory).isDir())return false;
    navigateTo(directory);
    if(m_model->path()!=directory||!m_model->archivePath().isEmpty())return false;
    auto *view=activeView();
    for(int row=0;row<m_model->rowCount();++row){
        if(m_model->entryAt(row).name!=name)continue;
        const auto index=m_model->index(row,0);
        view->selectionModel()->setCurrentIndex(index,QItemSelectionModel::ClearAndSelect|QItemSelectionModel::Rows);
        view->scrollTo(index,QAbstractItemView::PositionAtCenter);
        return true;
    }
    return false;
}

bool Panel::revealMember(const QString &path,bool folder){
    if(m_model->archivePath().isEmpty()||path.isEmpty())return false;
    const auto previous=m_model->prefix();
    const auto prefix=path.left(path.lastIndexOf('/')+1);
    m_model->setPrefix(prefix);
    auto *view=activeView();
    for(int row=0;row<m_model->rowCount();++row){
        const auto e=m_model->entryAt(row);
        if(e.internalPath!=path||e.isDir!=folder)continue;
        m_pathEdit->lineEdit()->setText(archiveLabel()+(prefix.isEmpty()?QString():"/"+prefix));
        const auto index=m_model->index(row,0);
        view->selectionModel()->setCurrentIndex(index,QItemSelectionModel::ClearAndSelect|QItemSelectionModel::Rows);
        view->scrollTo(index,QAbstractItemView::PositionAtCenter);
        return true;
    }
    m_model->setPrefix(previous);return false;
}

void Panel::pushHistory(const QString &path) {
    if (!m_history.isEmpty() && m_history.last() == path)
        return;
    m_history.append(path);
    if (m_history.size() > 50)
        m_history.removeFirst();
}

QString Panel::archiveLabel() const {
    QString name=m_model->archivePath();
    const auto chain=property("chain").toJsonArray();
    for(auto part:chain)name+="/"+part.toString();
    return name;
}
void Panel::showArchive(const QString &archive, const QJsonArray &items, const QString &revision,
                        const QJsonArray &chain,QString prefix) {
    setProperty("revision",revision);setProperty("chain",chain);
    pushHistory(archive);
    m_path = QFileInfo(archive).absolutePath();
    const auto old = m_watcher->directories();
    if (!old.isEmpty()) m_watcher->removePaths(old);
    m_model->setContents(archive, items);
    if(!prefix.isEmpty()) {
        QSet<QString> folders;
        for(const auto &item:items){
            auto obj=item.toObject();auto path=obj["path"].toString();
            if(obj["folder"].toBool())folders.insert(path+"/");
            for(int i=path.indexOf('/');i>=0;i=path.indexOf('/',i+1))folders.insert(path.left(i+1));
        }
        while(!prefix.isEmpty()&&!folders.contains(prefix)){
            prefix.chop(1);prefix.truncate(prefix.lastIndexOf('/')+1);
        }
        if(!prefix.isEmpty())m_model->setPrefix(prefix);
    }
    m_pathEdit->lineEdit()->setText(archiveLabel()+(prefix.isEmpty()?QString():"/"+prefix));
    refreshPathChoices();
}

void Panel::navigateTo(const QString &path) {
    setProperty("pending", QString());
    QString target = path.trimmed();
#ifdef Q_OS_WIN
    // "D:" is a drive-relative path in Win32; in this UI it always means the root.
    if (target.size() == 2 && target.at(0).isLetter() && target.at(1) == QLatin1Char(':'))
        target += QLatin1Char('/');
#endif
    // An archive file opens in archive mode.
    const QFileInfo fi(target);
    if (fi.isFile() && Sez7::SevenZZ::isArchivePath(path)) {
        const QString canonical = fi.absoluteFilePath();
        if (receivers(SIGNAL(archiveRequested(QString)))) {
            emit archiveRequested(canonical);
            return;
        }
        if (canonical == m_model->archivePath()) {
            m_model->refresh();
            return;
        }
        pushHistory(canonical);
        m_path = QFileInfo(canonical).absolutePath();
        m_pathEdit->lineEdit()->setText(canonical);
        m_model->setArchivePath(canonical);
        refreshPathChoices();
        return;
    }

    QDir dir(target);
    if (!dir.exists()) {
        emit statusMessage(tr("Path not found: %1").arg(target));
        return;
    }
    const QString canonical = dir.canonicalPath();
    if (canonical == m_path && m_model->archivePath().isEmpty()) {
        m_model->refresh();
        return;
    }
    pushHistory(canonical);
    m_path = canonical;

    m_pathEdit->lineEdit()->setText(canonical);

    const QStringList old = m_watcher->directories();
    if (!old.isEmpty())
        m_watcher->removePaths(old);
    m_watcher->addPath(canonical);

    m_model->setPath(canonical);
    refreshPathChoices();
}

void Panel::goUp() {
    // Inside an archive: go up to the archive's containing directory.
    const QString arch = m_model->archivePath();
    if (!arch.isEmpty()) {
        if (!m_model->prefix().isEmpty()) {
            QString prefix = m_model->prefix();
            prefix.chop(1);
            prefix.truncate(prefix.lastIndexOf('/') + 1);
            m_model->setPrefix(prefix);
            m_pathEdit->lineEdit()->setText(archiveLabel() + "/" + prefix);
            return;
        }
        auto chain=property("chain").toJsonArray();
        if(!chain.isEmpty()){
            auto last=chain.takeAt(chain.size()-1).toString();
            emit nestedRequested(chain,last.left(last.lastIndexOf('/')+1));
            return;
        }
        navigateTo(QFileInfo(arch).absolutePath());
        return;
    }
    const QString canonical = QDir(m_path).canonicalPath();
    if (canonical.isEmpty() || QDir(canonical).isRoot())
        return;
    const QString parent = QFileInfo(canonical).absoluteDir().absolutePath();
    if (parent.isEmpty() || QDir::cleanPath(parent) == QDir::cleanPath(canonical))
        return;
    navigateTo(parent);
}

void Panel::goBack() {
    if (!m_model->prefix().isEmpty() || (!m_model->archivePath().isEmpty()&&!property("chain").toJsonArray().isEmpty())) { goUp(); return; }
    if (m_history.size() < 2)
        return;
    m_history.removeLast();
    const QString prev = m_history.last();
    m_history.removeLast();
    navigateTo(prev);
}

void Panel::onUpClicked() {
    goUp();
}

void Panel::onPathSubmitted() {
    const QString text = m_pathEdit->currentText().trimmed();
    if (!text.isEmpty())
        navigateTo(text);
}

void Panel::onActivated(const QModelIndex &index) {
    if (!index.isValid())
        return;
    const Entry e = m_model->entryAt(index.row());
    if (e.isDir) {
        if (!e.archivePath.isEmpty()) {
            m_model->setPrefix(e.internalPath + "/");
            m_pathEdit->lineEdit()->setText(archiveLabel() + "/" + m_model->prefix());
            return;
        }
        navigateTo(e.fsPath);
        return;
    }
    if (!e.fsPath.isEmpty()) {
        if (Sez7::SevenZZ::isArchivePath(e.fsPath))
            navigateTo(e.fsPath); // enter the archive
        else
            emit openRequested(e.fsPath);
        return;
    }
    if(!e.archivePath.isEmpty() && e.archivePath==m_model->archivePath()) {
        const bool disk=e.name=="disk" && QStringList{"vhd","vhdx","vmdk","vdi","qcow2","qcow"}.contains(QFileInfo(e.archivePath).suffix().toLower());
        if(disk||Sez7::SevenZZ::isArchivePath(e.name)){
            auto chain=property("chain").toJsonArray();chain.append(e.internalPath);
            emit nestedRequested(chain,{});
        }else emit previewRequested(e.internalPath);
    }
}

void Panel::onDirChanged(const QString &) {
    // A single extraction fires one event per created file. Reloading the whole
    // listing each time blocks the window for hundreds of milliseconds on large
    // folders, so events only mark the listing stale and one reload follows.
    m_refreshPending = true;
    if (m_refreshPaused) {
        m_refreshTimer->stop();
        return;
    }
    m_refreshTimer->start();
}

void Panel::applyPendingRefresh() {
    if (!m_refreshPending)
        return;
    if (m_refreshPaused || !m_autoRefresh)
        return; // stay pending until the job ends or auto-refresh is back on
    m_refreshPending = false;
    m_model->refresh();
}

void Panel::onCurrentRowChanged(const QModelIndex &, const QModelIndex &) {
    const QString sel = selectionSummary();
    emit selectionChanged(sel.isEmpty() ? m_totalInfo : sel);
}

void Panel::setViewMode(ViewMode mode) {
    if (mode == m_viewMode)
        return;

    // Carry the selection over to the other view.
    QModelIndexList selected;
    QItemSelectionModel *oldSm = activeView()->selectionModel();
    if (oldSm) {
        const QModelIndexList indexes = oldSm->selectedIndexes();
        for (const QModelIndex &i : indexes) {
            if (i.column() == 0)
                selected.append(i);
        }
    }

    m_viewMode = mode;
    switch (mode) {
    case Details:
        m_tree->header()->setVisible(true);
        m_stack->setCurrentWidget(m_tree);
        break;
    case List:
        m_list->setViewMode(QListView::ListMode);
        m_list->setIconSize(QSize(16, 16));
        m_stack->setCurrentWidget(m_list);
        break;
    case SmallIcons:
        m_list->setViewMode(QListView::IconMode);
        m_list->setIconSize(QSize(24, 24));
        m_stack->setCurrentWidget(m_list);
        break;
    case LargeIcons:
        m_list->setViewMode(QListView::IconMode);
        m_list->setIconSize(QSize(48, 48));
        m_stack->setCurrentWidget(m_list);
        break;
    }

    enableCopies(activeView());
    QItemSelectionModel *newSm = activeView()->selectionModel();
    if (newSm) newSm->clearSelection();
    if (newSm && !selected.isEmpty()) {
        QItemSelection s;
        for (const QModelIndex &i : selected)
            s.select(i, i);
        newSm->select(s, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    }
}

void Panel::setSort(int column, Qt::SortOrder order) {
    m_model->sort(column, order);
    if (column >= 0)
        m_tree->header()->setSortIndicator(column, order);
}

void Panel::setUnsorted() {
    m_model->setUnsorted();
    m_tree->header()->setSortIndicator(-1, Qt::AscendingOrder);
}

void Panel::setAutoRefresh(bool on) {
    m_autoRefresh = on;
    if (on && m_refreshPending && !m_refreshPaused)
        m_refreshTimer->start();
}

void Panel::setRefreshPaused(bool on) {
    if (m_refreshPaused == on)
        return;
    m_refreshPaused = on;
    if (on) {
        m_refreshTimer->stop(); // pending stays set, one reload follows the job
        return;
    }
    if (m_refreshPending)
        m_refreshTimer->start();
}

QModelIndexList Panel::selectedRows() const {
    QModelIndexList out;
    QItemSelectionModel *sm = activeView()->selectionModel();
    if (!sm)
        return out;
    QSet<int> rows;
    const QModelIndexList indexes = sm->selectedIndexes();
    for (const QModelIndex &i : indexes)
        rows.insert(i.row());
    QList<int> sorted;
    for (int r : rows)
        sorted.append(r);
    std::sort(sorted.begin(), sorted.end());
    for (int r : sorted)
        out.append(m_model->index(r, 0));
    return out;
}

QStringList Panel::selectedPaths() const {
    QStringList out;
    for (const QModelIndex &i : selectedRows()) {
        const Entry e = m_model->entryAt(i.row());
        if (!e.fsPath.isEmpty() && e.archivePath.isEmpty())
            out.append(e.fsPath);
    }
    return out;
}

QString Panel::selectionSummary() const {
    const QModelIndexList rows = selectedRows();
    if (rows.isEmpty())
        return QString();
    if (rows.size() == 1) {
        const Entry e = m_model->entryAt(rows.first().row());
        return QStringLiteral("%1 (%2)")
            .arg(e.name, e.isDir ? tr("folder") : humanSize(e.size));
    }
    qint64 total = 0;
    for (const QModelIndex &i : rows) {
        const Entry e = m_model->entryAt(i.row());
        if (!e.isDir)
            total += e.size;
    }
    return tr("%n items (%1)", "", rows.size()).arg(humanSize(total));
}

void Panel::selectAllItems() {
    activeView()->selectAll();
}

void Panel::deselectAllItems() {
    activeView()->clearSelection();
}

void Panel::invertSelection() {
    QItemSelectionModel *sm = activeView()->selectionModel();
    if (!sm)
        return;
    QItemSelection inv;
    const int n = m_model->rowCount();
    for (int r = 0; r < n; ++r) {
        const QModelIndex i = m_model->index(r, 0);
        if (!sm->isSelected(i))
            inv.select(i, i);
    }
    sm->select(inv, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
}

void Panel::markMatching(bool select, bool type, const QString &mask) {
    auto *sm=activeView()->selectionModel();
    if (!sm) return;
    auto current=sm->currentIndex();
    if (!current.isValid() && !selectedRows().isEmpty()) current=selectedRows().first();
    if (type && !current.isValid()) return;
    const Entry sample=type ? m_model->entryAt(current.row()) : Entry{};
    const QString suffix=QFileInfo(sample.name).suffix();
    QVector<QRegularExpression> patterns;
    if (!type) for(auto part:mask.split(';',Qt::SkipEmptyParts)) {
        part=part.trimmed(); if(part.isEmpty()) continue;
        patterns.append(QRegularExpression(QRegularExpression::wildcardToRegularExpression(part),
                                            QRegularExpression::CaseInsensitiveOption));
    }
    QItemSelection matches;
    for(int r=0;r<m_model->rowCount();++r){
        const auto e=m_model->entryAt(r);
        bool match=type && e.isDir==sample.isDir && (e.isDir || QFileInfo(e.name).suffix().compare(suffix,Qt::CaseInsensitive)==0);
        for(const auto &pattern:patterns) if(pattern.match(e.name).hasMatch()){match=true;break;}
        if(match)matches.select(m_model->index(r,0),m_model->index(r,0));
    }
    sm->select(matches,(select?QItemSelectionModel::Select:QItemSelectionModel::Deselect)|QItemSelectionModel::Rows);
}

void Panel::renameSelected() {
    QAbstractItemView *view = activeView();
    QItemSelectionModel *sm = view->selectionModel();
    const QModelIndexList rows = selectedRows();
    if (sm && !rows.isEmpty())
        view->edit(rows.first());
}

void Panel::openSelected() {
    const QModelIndexList rows = selectedRows();
    if (rows.isEmpty())
        return;
    onActivated(rows.first());
}
