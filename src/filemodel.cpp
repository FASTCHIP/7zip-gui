#include <QJsonObject>
#include <QSet>
#include <numeric>
#include <QLocale>
#include "fileops.h"
#include "filemodel.h"
#include "uitiming.h"

#include "backend.h"
#include "settings.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFont>
#include <QQueue>
#include <QStyle>

#include <algorithm>
#include <climits>

QString humanSize(qint64 bytes) {
    static const char *const units[] = {"B", "KB", "MB", "GB", "TB", "PB"};
    double v = double(bytes);
    int u = 0;
    while (v >= 1024.0 && u < 5) {
        v /= 1024.0;
        ++u;
    }
    return QStringLiteral("%1 %2").arg(v, 0, 'f', u == 0 ? 0 : 1).arg(QLatin1String(units[u]));
}

// QFileInfo::suffix() without constructing a QFileInfo for every archive row.
static QString nameSuffix(const QString &name) {
    const int dot = name.lastIndexOf(QLatin1Char('.'));
    if (dot <= 0 || dot + 1 == name.size())
        return QString();
    return name.mid(dot + 1);
}

DirModel::DirModel(QObject *parent) : QAbstractTableModel(parent) {}

Entry DirModel::entryAt(int row) const {
    if (row < 0 || row >= m_entries.size())
        return {};
    return m_entries.at(row);
}

QFileInfo DirModel::infoAt(int row) const {
    return QFileInfo(entryAt(row).fsPath);
}

void DirModel::setPath(const QString &path) {
    QString p = QDir(path).canonicalPath();
    if (p.isEmpty())
        p = path;
    m_archive.clear();
    m_prefix.clear();
    m_items = {};
    m_cached = false;
    if (p == m_path && !m_entries.isEmpty()) {
        refresh();
        return;
    }
    m_path = p;
    load();
    emit pathChanged(m_path);
}

void DirModel::setArchivePath(const QString &archive) {
    if (archive.isEmpty()) {
        m_archive.clear();
        load();
        emit pathChanged(m_path);
        return;
    }
    QString a = QDir(archive).canonicalPath();
    if (a.isEmpty())
        a = archive;
    if (a == m_archive && !m_entries.isEmpty()) {
        refresh();
        return;
    }
    m_prefix.clear();
    m_cached = false;
    m_archive = a;
    m_path = QFileInfo(a).absolutePath();
    load();
    emit pathChanged(m_archive);
}

void DirModel::refresh() {
    if (!m_path.isEmpty() || !m_archive.isEmpty())
        load();
}

void DirModel::setRecursive(bool on) {
    if (m_recursive == on)
        return;
    m_recursive = on;
    load();
}

void DirModel::setUnsorted() {
    m_sortColumn = -1;
    load();
}

void DirModel::load() {
#ifdef SEZ7_PROFILE_UI
    QElapsedTimer phaseTimer;
    phaseTimer.start();
    qint64 phaseMark = 0;
    const auto lap = [&](const char *phase) {
        const qint64 now = phaseTimer.elapsed();
        Sez7Profile::add(phase, now - phaseMark);
        phaseMark = now;
    };
#endif
    beginResetModel();
    m_entries.clear();
    if (!m_archive.isEmpty())
        loadArchive();
    else
        loadDirectory();
#ifdef SEZ7_PROFILE_UI
    lap("load.fill");
#endif
    endResetModel();
#ifdef SEZ7_PROFILE_UI
    lap("load.view_reset");
#endif

    if (m_sortColumn >= 0)
        sortBy(m_sortColumn, m_sortOrder);
#ifdef SEZ7_PROFILE_UI
    lap("load.sort");
#endif

    qint64 total = 0;
    int dirs = 0;
    int files = 0;
    for (const Entry &e : m_entries) {
        if (e.isDir)
            ++dirs;
        else {
            ++files;
            total += e.size;
        }
    }
    emit totalInfo(tr("%1, %2, %3")
                       .arg(tr("%n folders", "", dirs))
                       .arg(tr("%n files", "", files))
                       .arg(humanSize(total)));
#ifdef SEZ7_PROFILE_UI
    lap("load.info");
#endif
}

void DirModel::loadDirectory() {
    QDir dir(m_path);
    if (!dir.exists())
        return;
    // Unsorted on purpose: load() sorts the collected rows itself when a sort
    // column is set, so asking QDir to sort as well only doubles the compares.
    const bool showHidden = Sez7::Settings::instance().showHiddenFiles();

    QDir::Filters filters = QDir::NoDotAndDotDot | QDir::AllEntries;
    if (showHidden) filters |= QDir::Hidden;
    auto toEntry = [](const QFileInfo &fi, const QString &displayPath, bool hidden) {
        Entry e;
        e.name = fi.fileName();
        e.path = displayPath;
        e.fsPath = fi.absoluteFilePath();
        e.isDir = fi.isDir();
        e.size = fi.isDir() ? 0 : fi.size();
        e.mtime = fi.lastModified();
        e.ext = fi.suffix();
        e.readable = fi.isReadable();
        e.writable = fi.isWritable();
        e.hidden = hidden;
        return e;
    };

    if (m_recursive) {
        QQueue<QString> queue;
        queue.enqueue(m_path);
        while (!queue.isEmpty()) {
            const QString base = queue.dequeue();
            QDir d(base);
            QFileInfoList sub =
                d.entryInfoList(filters, QDir::Unsorted);
            for (const QFileInfo &fi : sub) {
                const bool hidden = fi.isHidden();
                if (!showHidden && hidden)
                    continue;
                m_entries.append(toEntry(fi, fi.absoluteFilePath(), hidden));
                if (!fi.isSymLink() && fi.isDir() && fi.isReadable())
                    queue.enqueue(fi.absoluteFilePath());
            }
        }
    } else {
        QFileInfoList list =
            dir.entryInfoList(filters, QDir::Unsorted);
        m_entries.reserve(m_entries.size() + list.size());
        for (const QFileInfo &fi : list) {
            const bool hidden = fi.isHidden();
            if (!showHidden && hidden)
                continue;
            m_entries.append(toEntry(fi, fi.fileName(), hidden));
        }
    }
}

void DirModel::setContents(const QString &archive, const QJsonArray &items) {
    m_archive = archive;
    m_path = QFileInfo(archive).absolutePath();
    m_prefix.clear();
    m_items = items;
    m_cached = true;
    load();
    emit pathChanged(archive);
}

void DirModel::setPrefix(const QString &prefix) {
    if (!m_cached) return;
    m_prefix = prefix;
    load();
}

void DirModel::loadArchive() {
    if (m_cached) {
        // 45k-member listings are converted here on every reload, so the loop
        // avoids per-row temporary objects: QLatin1String keys, a numeric read
        // instead of QVariant, and a suffix parsed from the name itself.
        static const QLatin1String keyPath("path"), keyFolder("folder"),
            keySize("size"), keyModified("modified");
        QSet<QString> seen;
        m_entries.reserve(m_items.size());
        for (const QJsonValue &value : m_items) {
            const QJsonObject obj = value.toObject();
            const QString full = obj.value(keyPath).toString();
            if (!full.startsWith(m_prefix)) continue;
            const QString tail = full.mid(m_prefix.size());
            const int slash = tail.indexOf(QLatin1Char('/'));
            const QString name = (slash < 0) ? tail : tail.left(slash);
            if (name.isEmpty() || seen.contains(name)) continue;
            seen.insert(name);
            Entry e;
            e.name = name;
            e.archivePath = m_archive;
            e.internalPath = e.path = m_prefix + name;
            e.isDir = slash >= 0 || obj.value(keyFolder).toBool();
            e.size = e.isDir ? 0 : static_cast<qint64>(obj.value(keySize).toDouble());
            e.ext = nameSuffix(name);
            if (slash < 0) e.mtime = QDateTime::fromString(obj.value(keyModified).toString(), QStringLiteral("yyyy-MM-dd HH:mm:ss"));
            e.writable = false;
            m_entries.append(e);
        }
        return;
    }
    QString err;
    const auto listed = Sez7::SevenZZ::list(m_archive, &err);
    if (listed.isEmpty() && !err.isEmpty()) {
        emit loadError(err);
        return;
    }
    for (const auto &a : listed) {
        Entry e;
        e.name = a.name;
        e.path = a.path;
        e.archivePath = m_archive;
        e.internalPath = a.path;
        e.isDir = a.isDir;
        e.size = a.isDir ? 0 : a.size;
        e.mtime = a.mtime;
        e.ext = a.ext;
        e.readable = a.readable;
        e.writable = a.writable;
        m_entries.append(e);
    }
}

void DirModel::sortBy(int column, Qt::SortOrder order) {
    if (column < 0)
        return;
    m_sortColumn = column;
    m_sortOrder = order;

    const bool rec = m_recursive;
#ifdef SEZ7_PROFILE_UI
    QElapsedTimer sortTimer;
    sortTimer.start();
    qint64 sortMark = 0;
    const auto sortLap = [&](const char *phase) {
        const qint64 now = sortTimer.elapsed();
        Sez7Profile::add(phase, now - sortMark);
        sortMark = now;
    };
#endif
    emit layoutAboutToBeChanged();
    const QModelIndexList before = persistentIndexList();
#ifdef SEZ7_PROFILE_UI
    sortLap("sort.persistent");
#endif
    QVector<int> rows(m_entries.size());
    std::iota(rows.begin(), rows.end(), 0);
    std::stable_sort(rows.begin(), rows.end(),
                     [this, column, order, rec](int left, int right) {
                         const Entry &a = m_entries.at(left);
                         const Entry &b = m_entries.at(right);
                         if (a.isDir != b.isDir)
                             return a.isDir; // folders always first
                         auto key = [rec, column](const Entry &e) {
                             return (rec && column == ColName) ? e.path : e.name;
                         };
                         int c = 0;
                         switch (column) {
                         case ColSize: {
                             const qint64 sa = a.isDir ? 0 : a.size;
                             const qint64 sb = b.isDir ? 0 : b.size;
                             c = (sa < sb) ? -1 : (sa > sb) ? 1 : 0;
                             break;
                         }
                         case ColModified: {
                             const QDateTime ta = a.mtime;
                             const QDateTime tb = b.mtime;
                             c = (ta < tb) ? -1 : (ta > tb) ? 1 : 0;
                             break;
                         }
                         case ColExt:
                             c = QString::localeAwareCompare(a.ext, b.ext);
                             break;
                         case ColAttr:
                             c = QString::localeAwareCompare(
                                 a.isDir ? QStringLiteral("Directory") : QStringLiteral("File"),
                                 b.isDir ? QStringLiteral("Directory") : QStringLiteral("File"));
                             break;
                         case ColName:
                         default:
                             c = QString::localeAwareCompare(key(a), key(b));
                             break;
                         }
                         if (c == 0)
                             c = QString::localeAwareCompare(a.path, b.path);
                         return order == Qt::DescendingOrder ? c > 0 : c < 0;
                     });
    QVector<int> positions(rows.size());
    QList<Entry> sorted;
    sorted.reserve(rows.size());
    for (int row : rows) {
        positions[row] = sorted.size();
        sorted.append(m_entries.at(row));
    }
    m_entries.swap(sorted);
#ifdef SEZ7_PROFILE_UI
    sortLap("sort.compare");
#endif
    QModelIndexList after;
    for (const auto &old : before) after.append(index(positions.at(old.row()), old.column()));
    changePersistentIndexList(before, after);
    emit layoutChanged();
#ifdef SEZ7_PROFILE_UI
    sortLap("sort.apply");
#endif
}

void DirModel::sort(int column, Qt::SortOrder order) {
    sortBy(column, order);
}

int DirModel::rowCount(const QModelIndex &parent) const {
    if (parent.isValid())
        return 0;
    return m_entries.size();
}

int DirModel::columnCount(const QModelIndex &parent) const {
    if (parent.isValid())
        return 0;
    return ColCount;
}

QVariant DirModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() >= m_entries.size())
        return {};
    const Entry &e = m_entries.at(index.row());

    switch (role) {
    case Qt::DisplayRole:
        switch (index.column()) {
        case ColName:
            return m_recursive ? e.path : e.name;
        case ColExt:
            return e.ext;
        case ColSize:
            return e.isDir ? QStringLiteral("<DIR>") : humanSize(e.size);
        case ColModified:
            return e.mtime.toString(QStringLiteral("yyyy-MM-dd HH:mm"));
        case ColAttr:
            if (e.isDir)
                return tr("Directory");
            return QStringLiteral("%1%2")
                .arg(e.readable ? QLatin1String("R") : QLatin1String("-"),
                     e.writable ? QLatin1String("W") : QLatin1String("-"));
        }
        return {};
    case Qt::DecorationRole:
        if (index.column() == ColName) {
            QStyle *style = qApp->style();
            return style->standardIcon(e.isDir ? QStyle::SP_DirIcon : QStyle::SP_FileIcon);
        }
        return {};
    case Qt::TextAlignmentRole:
        if (index.column() == ColSize || index.column() == ColModified)
            return int(Qt::AlignRight | Qt::AlignVCenter);
        return {};
    case Qt::FontRole:
        if (e.isDir && index.column() == ColName) {
            QFont f;
            f.setBold(true);
            return f;
        }
        return {};
    case Qt::UserRole + 1:
        return e.fsPath.isEmpty() ? e.internalPath : e.fsPath;
    case Qt::ToolTipRole: {
        const int bytes = e.isDir ? 0 : int(qMin<qint64>(e.size, INT_MAX));
        return tr("%1\n%n bytes\nModified: %2", nullptr, bytes)
            .arg(e.name.toHtmlEscaped())
            .arg(QLocale().toString(e.mtime, QLocale::ShortFormat));
    }
    }
    return {};
}

QVariant DirModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (role != Qt::DisplayRole)
        return {};
    if (orientation == Qt::Horizontal) {
        switch (section) {
        case ColName:
            return tr("Name");
        case ColExt:
            return tr("Extension");
        case ColSize:
            return tr("Size");
        case ColModified:
            return tr("Modified");
        case ColAttr:
            return tr("Attributes");
        }
        return {};
    }
    return section + 1;
}

Qt::ItemFlags DirModel::flags(const QModelIndex &index) const {
    if (!index.isValid())
        return Qt::NoItemFlags;
    Qt::ItemFlags f = Qt::ItemIsSelectable | Qt::ItemIsEnabled | Qt::ItemIsDragEnabled;
    if (m_archive.isEmpty() && index.column() == ColName)
        f |= Qt::ItemIsEditable;
    return f;
}

bool DirModel::setData(const QModelIndex &index, const QVariant &value, int role) {
    if (!index.isValid() || role != Qt::EditRole || index.column() != ColName)
        return false;
    const Entry e = m_entries.value(index.row());
    if (e.fsPath.isEmpty())
        return false; // renaming inside archives: not supported yet
    const QString newName = value.toString().trimmed();
    if (!validLeaf(newName) || newName == e.name)
        return false;
    const QString newPath =
        QFileInfo(e.fsPath).absolutePath() + QLatin1Char('/') + newName;
    if (QFile::exists(newPath) || QFileInfo(newPath).isSymLink()) {
        emit loadError(tr("File already exists: %1").arg(newName));
        return false;
    }
    if (!QFile::rename(e.fsPath, newPath)) {
        emit loadError(tr("Cannot rename: %1").arg(e.name));
        return false;
    }
    refresh();
    return true;
}
