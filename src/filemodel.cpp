#include "filemodel.h"

#include "settings.h"

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFont>
#include <QQueue>
#include <QStyle>

#include <algorithm>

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

DirModel::DirModel(QObject *parent) : QAbstractTableModel(parent) {}

QFileInfo DirModel::infoAt(int row) const {
    if (row < 0 || row >= m_entries.size())
        return {};
    return m_entries.at(row);
}

void DirModel::setPath(const QString &path) {
    QString p = QDir(path).canonicalPath();
    if (p.isEmpty())
        p = path;
    if (p == m_path && !m_entries.isEmpty()) {
        refresh();
        return;
    }
    m_path = p;
    load();
    emit pathChanged(m_path);
}

void DirModel::refresh() {
    if (!m_path.isEmpty())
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
    beginResetModel();
    m_entries.clear();

    QDir dir(m_path);
    if (dir.exists()) {
        const QDir::SortFlags sortFlags =
            (m_sortColumn >= 0) ? (QDir::Name | QDir::DirsFirst) : QDir::Unsorted;
        QFileInfoList list =
            dir.entryInfoList(QDir::NoDotAndDotDot | QDir::AllEntries, sortFlags);

        if (!Sez7::Settings::instance().showHiddenFiles()) {
            QList<QFileInfo> kept;
            for (const QFileInfo &fi : list) {
                if (!fi.isHidden())
                    kept.append(fi);
            }
            list = kept;
        }

        if (m_recursive) {
            QQueue<QDir> queue;
            queue.enqueue(dir);
            while (!queue.isEmpty()) {
                QDir d = queue.dequeue();
                QFileInfoList sub =
                    d.entryInfoList(QDir::NoDotAndDotDot | QDir::AllEntries, sortFlags);
                if (!Sez7::Settings::instance().showHiddenFiles()) {
                    QList<QFileInfo> kept;
                    for (const QFileInfo &fi : sub) {
                        if (!fi.isHidden())
                            kept.append(fi);
                    }
                    sub = kept;
                }
                for (const QFileInfo &fi : sub) {
                    m_entries.append(fi);
                    if (fi.isDir() && fi.isReadable())
                        queue.enqueue(QDir(fi.absoluteFilePath()));
                }
            }
        } else {
            m_entries = list;
        }
    }

    endResetModel();

    if (m_sortColumn >= 0)
        sortBy(m_sortColumn, m_sortOrder);

    qint64 total = 0;
    int dirs = 0;
    int files = 0;
    for (const QFileInfo &fi : m_entries) {
        if (fi.isDir()) {
            ++dirs;
        } else {
            ++files;
            total += fi.size();
        }
    }
    emit totalInfo(QStringLiteral("%1 %2, %3 %4, %5")
                       .arg(dirs)
                       .arg(dirs == 1 ? tr("folder") : tr("folders"))
                       .arg(files)
                       .arg(files == 1 ? tr("file") : tr("files"))
                       .arg(humanSize(total)));
}

void DirModel::sortBy(int column, Qt::SortOrder order) {
    if (column < 0)
        return;
    m_sortColumn = column;
    m_sortOrder = order;

    const bool rec = m_recursive;
    std::stable_sort(m_entries.begin(), m_entries.end(),
                     [column, order, rec](const QFileInfo &a, const QFileInfo &b) {
                         if (a.isDir() != b.isDir())
                             return a.isDir(); // folders always first
                         auto key = [rec, column](const QFileInfo &fi) {
                             return (rec && column == ColName) ? fi.absoluteFilePath()
                                                               : fi.fileName();
                         };
                         int c = 0;
                         switch (column) {
                         case ColSize: {
                             const qint64 sa = a.isDir() ? 0 : a.size();
                             const qint64 sb = b.isDir() ? 0 : b.size();
                             c = (sa < sb) ? -1 : (sa > sb) ? 1 : 0;
                             break;
                         }
                         case ColModified: {
                             const QDateTime ta = a.lastModified();
                             const QDateTime tb = b.lastModified();
                             c = (ta < tb) ? -1 : (ta > tb) ? 1 : 0;
                             break;
                         }
                         case ColExt:
                             c = QString::localeAwareCompare(a.suffix(), b.suffix());
                             break;
                         case ColAttr:
                             c = QString::localeAwareCompare(
                                 a.isDir() ? QStringLiteral("Directory") : QStringLiteral("File"),
                                 b.isDir() ? QStringLiteral("Directory") : QStringLiteral("File"));
                             break;
                         case ColName:
                         default:
                             c = QString::localeAwareCompare(key(a), key(b));
                             break;
                         }
                         if (c == 0)
                             c = QString::localeAwareCompare(a.absoluteFilePath(),
                                                              b.absoluteFilePath());
                         if (order == Qt::DescendingOrder)
                             c = -c;
                         return c < 0;
                     });
    emit layoutChanged();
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
    const QFileInfo &fi = m_entries.at(index.row());

    switch (role) {
    case Qt::DisplayRole:
        switch (index.column()) {
        case ColName:
            return m_recursive ? fi.absoluteFilePath() : fi.fileName();
        case ColExt:
            return fi.suffix();
        case ColSize:
            return fi.isDir() ? QStringLiteral("<DIR>") : humanSize(fi.size());
        case ColModified:
            return fi.lastModified().toString(QStringLiteral("yyyy-MM-dd HH:mm"));
        case ColAttr:
            if (fi.isDir())
                return tr("Directory");
            return QStringLiteral("%1%2")
                .arg(fi.isReadable() ? QLatin1String("R") : QLatin1String("-"),
                     fi.isWritable() ? QLatin1String("W") : QLatin1String("-"));
        }
        return {};
    case Qt::DecorationRole:
        if (index.column() == ColName) {
            QStyle *style = qApp->style();
            return style->standardIcon(fi.isDir() ? QStyle::SP_DirIcon : QStyle::SP_FileIcon);
        }
        return {};
    case Qt::TextAlignmentRole:
        if (index.column() == ColSize || index.column() == ColModified)
            return int(Qt::AlignRight | Qt::AlignVCenter);
        return {};
    case Qt::FontRole:
        if (fi.isDir() && index.column() == ColName) {
            QFont f;
            f.setBold(true);
            return f;
        }
        return {};
    case Qt::UserRole + 1:
        return fi.absoluteFilePath();
    case Qt::ToolTipRole:
        return QStringLiteral("%1\n%2 bytes\nModified: %3")
            .arg(fi.fileName())
            .arg(fi.isDir() ? 0 : fi.size())
            .arg(fi.lastModified().toString(Qt::DefaultLocaleShortDate));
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
    Qt::ItemFlags f = Qt::ItemIsSelectable | Qt::ItemIsEnabled;
    if (index.column() == ColName)
        f |= Qt::ItemIsEditable;
    return f;
}

bool DirModel::setData(const QModelIndex &index, const QVariant &value, int role) {
    if (!index.isValid() || role != Qt::EditRole || index.column() != ColName)
        return false;
    const QString newName = value.toString().trimmed();
    const QFileInfo fi = m_entries.value(index.row());
    if (newName.isEmpty() || newName == fi.fileName())
        return false;
    const QString newPath = QDir(fi.absolutePath()).filePath(newName);
    if (QFile::exists(newPath)) {
        emit loadError(tr("File already exists: %1").arg(newName));
        return false;
    }
    if (!QFile::rename(fi.absoluteFilePath(), newPath)) {
        emit loadError(tr("Cannot rename: %1").arg(fi.fileName()));
        return false;
    }
    refresh();
    return true;
}
