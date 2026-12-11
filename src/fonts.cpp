#include "fonts.h"

#include <QDir>
#include <QFontDatabase>

namespace Sez7 {
namespace Fonts {
namespace {
QStringList &families() {
    static QStringList f;
    return f;
}
} // namespace

int loadFromDirectory(const QString &dir) {
    QDir d(dir);
    if (!d.exists())
        return 0;
    const QStringList filters = {QStringLiteral("*.ttf"), QStringLiteral("*.otf"),
                                 QStringLiteral("*.ttc"), QStringLiteral("*.otc")};
    const QStringList files = d.entryList(filters, QDir::Files);
    int loaded = 0;
    for (const QString &name : files) {
        const int id = QFontDatabase::addApplicationFont(d.filePath(name));
        if (id < 0)
            continue;
        ++loaded;
        const QStringList fams = QFontDatabase::applicationFontFamilies(id);
        for (const QString &f : fams) {
            if (!families().contains(f))
                families().append(f);
        }
    }
    return loaded;
}

QString uiFamily() {
    static const char *const preferred[] = {"DejaVu Sans", "Noto Sans", "Droid Sans"};
    for (const char *p : preferred) {
        const QString name = QString::fromLatin1(p);
        if (families().contains(name))
            return name;
    }
    return families().value(0);
}

QStringList loadedFamilies() {
    return families();
}

} // namespace Fonts
} // namespace Sez7
