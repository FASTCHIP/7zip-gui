#pragma once

#include <QAbstractTableModel>
#include <QFileInfo>
#include <QString>
#include <QList>

// Flat model of a single directory (like the 7-Zip FM panels).
// Optionally recursive ("Flat View").
class DirModel : public QAbstractTableModel {
    Q_OBJECT
public:
    enum Column { ColName = 0, ColExt, ColSize, ColModified, ColAttr, ColCount };

    explicit DirModel(QObject *parent = nullptr);

    QString path() const { return m_path; }
    void setPath(const QString &path);
    void refresh();

    void setRecursive(bool on);
    bool recursive() const { return m_recursive; }

    QFileInfo infoAt(int row) const;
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
    void sortBy(int column, Qt::SortOrder order);

    QString m_path;
    QList<QFileInfo> m_entries;
    bool m_recursive = false;
    int m_sortColumn = ColName;
    Qt::SortOrder m_sortOrder = Qt::AscendingOrder;
};

// Human-readable size ("1.5 MB").
QString humanSize(qint64 bytes);
