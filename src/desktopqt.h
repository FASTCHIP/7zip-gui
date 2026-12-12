#pragma once
#include "desktop.h"
#include <QStringList>
#include <QVector>
struct DesktopPaths {
    QVector<QByteArray> bytes;
    QVector<const char*> names;
    explicit DesktopPaths(const QStringList &paths){
        for(const auto &p:paths)bytes<<p.toUtf8();
        for(const auto &b:bytes)names<<b.constData();
    }
    QString suggest(const QString &dest,const QString &extension) const {
        char *result=sz_suggest(names.constData(),names.size(),dest.toUtf8(),extension.toUtf8());
        const auto text=QString::fromUtf8(result);sz_free(result);return text;
    }
};
inline QString desktopFolder(const QString &path){
    char *result=sz_folder(path.toUtf8());const auto text=QString::fromUtf8(result);sz_free(result);return text;
}
