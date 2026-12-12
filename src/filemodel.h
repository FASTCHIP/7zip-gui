#include <QJsonArray>
#pragma once

#include <QAbstractTableModel>
#include <QDateTime>
#include <QFileInfo>
#include <QList>
#include <QString>

// One panel row: either a filesystem entry or an entry listed from inside an
// archive (7zz). Archives have no QFileInfo, so panels use this uniform row.
struct Entry {
    QString name;         // display name (file/folder name, no path)
    QString path;         // display/sort path (recursive view: full rel path)
    QString fsPath;       // filesystem absolute path ("" for archive-internal)
    QString archivePath;  // archive file containing this entry ("" for fs rows)
    QString internalPath; // path inside the archive ("" for fs rows)
    bool isDir = false;
    qint64 size = 0;
    QDateTime mtime;
    QString ext;
    bool readable = true;
    bool writable = true;
    bool hidden = false;
};

// Flat model of a single directory OR a single archive (7-Zip FM panels).
// Optionally recursive ("Flat View") for directories.
class DirModel : public QAbstractTableModel {
    Q_OBJECT
public:
    enum Column { ColName = 0, ColExt, ColSize, ColModified, ColAttr, ColCount };

    explicit DirModel(QObject *parent = nullptr);

    QString path() const { return m_path; }          // base directory
    QString archivePath() const { return m_archive; } // "" => directory mode

    void setContents(const QString &archive, const QJsonArray &items);
    QString prefix() const { return m_prefix; }
    void setPrefix(const QString &prefix);
    void setPath(const QString &path);           // directory mode
    void setArchivePath(const QString &archive); // archive mode ("" -> dir mode)
    void refresh();

    void setRecursive(bool on);
    bool recursive() const { return m_recursive; }

    Entry entryAt(int row) const;
    QFileInfo infoAt(int row) const; // compat: filesystem row as QFileInfo
    int entryCount() const { return m_entries.size(); }

    // QAbstractTableModel
    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    int columnCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation,
                       int role = Qt::DisplayRole) const override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    bool setData(const QModelIndex &index, const QVariant &value,
                 int role = Qt::EditRole) override;
    void sort(int column, Qt::SortOrder order = Qt::AscendingOrder) override;

    void setUnsorted();

signals:
    void pathChanged(const QString &path);
    void loadError(const QString &message);
    void totalInfo(const QString &text);

private:
    void load();
    void loadDirectory();
    void loadArchive();
    void sortBy(int column, Qt::SortOrder order);

    QString m_path;                 // base directory
    QJsonArray m_items;
    QString m_prefix;
    bool m_cached = false;
    QString m_archive;              // archive being viewed ("" = directory)
    QList<Entry> m_entries;
    bool m_recursive = false;
    int m_sortColumn = ColName;
    Qt::SortOrder m_sortOrder = Qt::AscendingOrder;
};

// Human-readable size ("1.5 MB").
QString humanSize(qint64 bytes);
