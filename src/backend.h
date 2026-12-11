#pragma once

#include <QDateTime>
#include <QString>
#include <QVector>

#include <functional>

namespace Sez7 {

struct ArchiveEntry {
    QString name; // display name (file/folder name, no path)
    QString path; // full path inside the archive
    bool isDir = false;
    qint64 size = 0;
    QDateTime mtime;
    QString ext; // suffix as stored
    bool readable = true;
    bool writable = true;
};

// 7zz backend: every operation shells out to the system 7zz (the "7zip" package).
class SevenZZ {
public:
    static QString exePath();
    static bool isAvailable();

    // Lists archive entries. Names are repaired from 7zz's CP866 misdecoding of
    // flagless zip/tar entries (UTF-8 -> CP1251/CP866/CP437/Latin-1 chain) and
    // normalized to NFC (macOS produces NFD).
    static QVector<ArchiveEntry> list(const QString &archive, QString *error = nullptr);

    using ProgressFn = std::function<bool(int percent)>; // returns false to cancel

    static bool extract(const QString &archive, const QString &destDir,
                        ProgressFn progress = {}, QString *error = nullptr);
    static bool createArchive(const QString &archive, const QStringList &inputs,
                              const QString &format, ProgressFn progress = {},
                              QString *error = nullptr);
    static bool testArchive(const QString &archive, ProgressFn progress = {},
                            QString *error = nullptr);
    static QString checksum(const QString &path, const QString &type,
                            QString *error = nullptr);
    static QString benchmark(QString *error = nullptr);

    static bool isArchivePath(const QString &path);

    // Exposed for testing: repair a raw name from 7zz and normalize to NFC.
    static QString fixName(const QString &raw);

private:
    static int runCmd(const QString &exe, const QStringList &args, QByteArray *out,
                      int timeoutMs = 60000);
    static int runSync(const QStringList &args, QByteArray *out, int timeoutMs = 60000);
    static bool runProgress(const QStringList &args, const ProgressFn &progress,
                            QString *error);
};

} // namespace Sez7
