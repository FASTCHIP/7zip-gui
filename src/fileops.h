#pragma once
#include <QDir>
#include <QFileInfo>
#include <QFile>

inline bool validLeaf(const QString &name) {
    return !name.isEmpty() && name != "." && name != ".." &&
           !name.contains('/') && !name.contains(QChar::Null);
}

inline bool removeSelectedPath(const QString &path) {
    const QFileInfo fi(path);
    if (!fi.isAbsolute() || !validLeaf(fi.fileName()) || fi.isRoot())
        return false;
    if (fi.isSymLink() || !fi.isDir())
        return QFile::remove(path);
    return QDir(path).removeRecursively();
}
