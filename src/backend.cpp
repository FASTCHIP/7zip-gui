#include <QTimer>
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QDirIterator>
#include <QFileInfo>
#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#else
#include "win_fs.h"
#endif
#include <cerrno>
#include "backend.h"

#include <QEventLoop>
#include <QFile>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegExp>
#include <QStandardPaths>
#include <QTextCodec>

#include <cstdio>

#include <algorithm>

namespace Sez7 {

namespace {

// Scores how "plausible" a decoded name is. Used to choose between candidate
// decodings when repairing 7zz's CP866 misread of flagless zip/tar entries.
int scoreName(const QString &s) {
    int score = 0;
    for (const QChar &ch : s) {
        const ushort u = ch.unicode();
        if (u == 0xFFFD)
            score -= 5;                      // replacement char
        else if (u < 0x20)
            score -= 3;                      // control chars
        else if (u >= 0x80 && u <= 0x9F)
            score -= 3;                      // C1 controls
        else if (u >= 0x2500 && u <= 0x257F)
            score -= 2;                      // box drawing (cp437/cp866 artifacts)
        else if (u >= 0xA0 && u <= 0xFF)
            score -= 1;                      // Latin-1 supplement (often a misread)
        else if (u < 0x80)
            score += 2;                      // ASCII
        else if (u >= 0x400 && u <= 0x4FF)
            score += 2;                      // Cyrillic
        else if (u >= 0x300 && u <= 0x3FF)
            score += 1;                      // Greek
        else if (u >= 0x4E00 && u <= 0x9FFF)
            score += 2;                      // CJK
        else if (u >= 0x3040 && u <= 0x30FF)
            score += 2;                      // Kana
        else if (u >= 0xAC00 && u <= 0xD7AF)
            score += 2;                      // Hangul
        else if (u >= 0x600 && u <= 0x6FF)
            score += 1;                      // Arabic
        else if (u >= 0x590 && u <= 0x5FF)
            score += 1;                      // Hebrew
    }
    return score;
}

int parsePercent(const QString &s) {
    const int p = s.indexOf(QLatin1Char('%'));
    if (p < 0)
        return -1;
    int start = p - 1;
    while (start >= 0 && s.at(start).isDigit())
        --start;
    ++start;
    if (start >= p)
        return -1;
    bool ok = false;
    const int v = s.mid(start, p - start).toInt(&ok);
    if (!ok || v < 0 || v > 100)
        return -1;
    return v;
}

} // namespace

QString SevenZZ::exePath() {
#ifdef _WIN32
    return QCoreApplication::applicationDirPath()+"/7zz.exe";
#else
    return QCoreApplication::applicationDirPath()+"/7zz";
#endif
}

bool SevenZZ::isAvailable() {
    return QFile::exists(exePath());
}

bool SevenZZ::isArchivePath(const QString &path) {
    static const char *const exts[] = {".7z", ".zip", ".run", ".exe", ".rar", ".tar", ".gz", ".tgz",
                                       ".bz2", ".xz", ".zst", ".lzma", ".tbz2",
                                       ".cpio", ".ar", ".deb", ".rpm", ".iso",
                                       ".fat", ".ntfs", ".ext4", ".vhd", ".dmg",
                                       ".cab", ".nsis", ".chm", ".apm", ".wim", ".arj", ".lzh", ".lha", ".z", ".taz", ".txz", ".tzst", ".zstd", ".bzip2", ".gzip", ".msi", ".msp", ".vhdx", ".avhdx", ".vdi", ".vmdk", ".qcow", ".qcow2", ".ext", ".ext2", ".ext3", ".hfs", ".hfsx", ".apfs", ".squashfs", ".cramfs", ".udf", ".xar", ".pkg", ".xip", ".img", ".mbr", ".gpt", ".scap", ".uefif", ".001", ".esd", ".swm", ".ova", ".br", ".lz4", ".lz"};
    const QString lower = path.toLower();
    for (const char *e : exts) {
        if (lower.endsWith(QLatin1String(e)))
            return true;
    }
    return false;
}

QString SevenZZ::fixName(const QString &raw) {
    if (raw.isEmpty())
        return raw;

    QString best = raw;
    int bestScore = scoreName(raw);

    // 7zz decodes flagless zip/tar names as CP866. If the true encoding was
    // CP1251/CP437/etc., the result is valid UTF-8 but wrong characters. Undo
    // the CP866 step to recover the original bytes, then retry other codecs.
    QTextCodec *cp866 = QTextCodec::codecForName("IBM866");
    if (cp866) {
        const QByteArray bytes = cp866->fromUnicode(raw);
        // Only attempt repair if `raw` is pure CP866 text (lossless round-trip).
        // If raw contains characters outside CP866 (Arabic, CJK, ...), 7zz did
        // not misdecode it via CP866, so the original is already correct.
        if (cp866->toUnicode(bytes) == raw) {
            static const char *const encs[] = {"UTF-8",       "windows-1251", "windows-1250",
                                               "windows-1252", "IBM866",      "IBM850",
                                               "ISO-8859-1",   "IBM437",      "GB18030",
                                               "SHIFT-JIS",    "EUC-KR",      "BIG5"};
            for (const char *e : encs) {
                QTextCodec *c = QTextCodec::codecForName(e);
                if (!c)
                    continue;
                const QString candidate = c->toUnicode(bytes);
                const int sc = scoreName(candidate);
                if (sc > bestScore) {
                    bestScore = sc;
                    best = candidate;
                }
            }
        }
    }

    // macOS stores names as NFD; normalize to NFC for consistent display.
    return best.normalized(QString::NormalizationForm_C);
}

int SevenZZ::runCmd(const QString &exe, const QStringList &args, QByteArray *out,
                    int timeoutMs) {
    QProcess proc;
    // 7zz derives the code page for flagless zip/tar names from the locale
    // (ru_* -> CP866). Force a UTF-8 ru locale for deterministic decoding;
    // harmless for other tools (md5sum etc.).
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("LC_ALL"), QStringLiteral("ru_RU.UTF-8"));
    proc.setProcessEnvironment(env);
    proc.setStandardInputFile(QProcess::nullDevice());
    proc.setStandardErrorFile(QProcess::nullDevice());
    proc.start(exe, args);
    if (!proc.waitForStarted(5000))
        return -1;
    QByteArray data;
    bool tooLarge = false;
    auto drain = [&] {
        const QByteArray chunk = proc.readAllStandardOutput();
        if (chunk.size() > 16 * 1024 * 1024 - data.size()) {
            tooLarge = true;
            proc.kill();
        } else if (out) {
            data += chunk;
        }
    };
    QObject::connect(&proc, &QProcess::readyReadStandardOutput, &proc, drain);
    if (!proc.waitForFinished(timeoutMs)) {
        proc.kill();
        proc.waitForFinished(2000);
        return -2;
    }
    drain();
    if (tooLarge || proc.exitStatus() != QProcess::NormalExit) return -3;
    if (out) *out = data;
    return proc.exitCode();
}

int SevenZZ::runSync(const QStringList &args, QByteArray *out, int timeoutMs) {
    return runCmd(exePath(), args, out, timeoutMs);
}

bool SevenZZ::runProgress(const QStringList &args, const ProgressFn &progress,
                          QString *error) {
    QProcess proc;
    // 7zz derives the code page for flagless zip/tar names from the locale
    // (ru_* -> CP866; en_*/C -> CP437 or unusable). Force a UTF-8 ru locale so
    // the misdecoding is deterministic and fixName() can repair it.
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("LC_ALL"), QStringLiteral("ru_RU.UTF-8"));
    proc.setProcessEnvironment(env);
    proc.setStandardInputFile(QProcess::nullDevice());
    proc.setStandardErrorFile(QProcess::nullDevice());
    proc.start(exePath(), args);
    if (!proc.waitForStarted(5000)) {
        if (error)
            *error = QObject::tr("Cannot start %1").arg(exePath());
        return false;
    }

    QEventLoop loop;
    bool cancelled = false;
    int pct = -1;
    QTimer tick;
    auto poll = [&] {
        if (!cancelled && progress && !progress(pct)) {
            cancelled = true;
            proc.kill();
        }
    };
    QObject::connect(&tick, &QTimer::timeout, &loop, poll);
    QObject::connect(&proc, &QProcess::readyReadStandardOutput, &loop, [&] {
        const QByteArray chunk = proc.readAllStandardOutput();
        const int end = chunk.lastIndexOf('%');
        if (end >= 0) {
            const int start = qMax(0, end - 3);
            const int value = parsePercent(QString::fromLatin1(chunk.mid(start, end-start+1)));
            if (value >= 0) pct = value;
        }
    });
    QObject::connect(&proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                     &loop, &QEventLoop::quit);
    tick.start(100);
    poll();
    if (proc.state() != QProcess::NotRunning) loop.exec();
    tick.stop();
    if (proc.state() != QProcess::NotRunning) {
        proc.kill();
        proc.waitForFinished();
        return false;
    }
    const int code = proc.exitCode();
    if (cancelled) return false;
    if (proc.exitStatus() != QProcess::NormalExit || code != 0) {
        if (error)
            *error = QObject::tr("7zz exited with code %1").arg(code);
        return false;
    }
    return true;
}

QVector<ArchiveEntry> SevenZZ::list(const QString &archive, QString *error) {
    QVector<ArchiveEntry> entries;
    QByteArray out;
    const int rc = runSync({"l", "-slt", "-sccUTF-8", "-spd", "--", archive}, &out, 60000);
    if (rc != 0) {
        if (error) *error = QObject::tr("Cannot list archive");
        return entries;
    }

    const QString text = QString::fromUtf8(out);
    const QStringList lines = text.split(QLatin1Char('\n'));

    ArchiveEntry cur;
    bool havePath = false;
    // Real entries carry Size or Folder; the leading archive-header block does
    // not (it has Type/Physical Size), so this skips it.
    bool hasEntryData = false;
    auto flush = [&]() {
        if (havePath && hasEntryData) {
            const QString path = fixName(cur.path);
            cur.path = path;
            const int slash = path.lastIndexOf(QLatin1Char('/'));
            cur.name = (slash >= 0) ? path.mid(slash + 1) : path;
            if (!cur.name.isEmpty())
                cur.ext = cur.name.section(QLatin1Char('.'), -1);
            entries.append(cur);
        }
        cur = ArchiveEntry();
        havePath = false;
        hasEntryData = false;
    };

    for (const QString &rawLine : lines) {
        const QString line = rawLine.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1String("---------"))) {
            flush();
            continue;
        }
        const int eq = line.indexOf(QLatin1Char('='));
        if (eq < 0)
            continue;
        const QString key = line.left(eq).trimmed();
        const QString val = line.mid(eq + 1).trimmed();

        if (key == QLatin1String("Path")) {
            if (havePath)
                flush();
            cur.path = val;
            havePath = true;
        } else if (key == QLatin1String("Size")) {
            cur.size = val.toLongLong();
            hasEntryData = true;
        } else if (key == QLatin1String("Modified")) {
            cur.mtime = QDateTime::fromString(val.left(19), QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        } else if (key == QLatin1String("Attributes")) {
            cur.isDir = cur.isDir || val.startsWith('D') || val.contains(" d");
            cur.readable = true;
            cur.writable = !val.contains(QLatin1Char('r'));
        } else if (key == QLatin1String("Folder")) {
            cur.isDir = val.contains(QLatin1Char('+'));
            hasEntryData = true;
        }
    }
    flush();

    if (entries.isEmpty() && out.isEmpty() && error)
        *error = QObject::tr("Cannot list archive");
    return entries;
}

// RED OS: publish completed output without following or replacing existing names.
static bool publishNew(const QString &source, const QString &dest, QString *error) {
#ifndef _WIN32
    if (::renameat2(AT_FDCWD, QFile::encodeName(source).constData(), AT_FDCWD,
                    QFile::encodeName(dest).constData(), RENAME_NOREPLACE) == 0)
        return true;
    if (error) *error = errno == EEXIST ? QObject::tr("File already exists: %1").arg(dest.toHtmlEscaped())
                                        : QObject::tr("Invalid destination");
    return false;
#else
    // No renameat2: rename through the source handle with ReplaceIfExists=FALSE
    // (0 = moved, 1 = name taken, -1 = other failure), so an existing name is
    // never replaced and the operation stays one rename, not delete-and-rename.
    const int rc = Sez7::winfs::moveNew(source, dest);
    if (rc == 0)
        return true;
    if (error) *error = rc == 1 ? QObject::tr("File already exists: %1").arg(dest.toHtmlEscaped())
                                : QObject::tr("Invalid destination");
    return false;
#endif
}

bool SevenZZ::extract(const QString &archive, const QString &destDir,
                      ProgressFn progress, QString *error) {
    const QFileInfo target(destDir);
    if (destDir.isEmpty() || !target.isDir() || target.isSymLink()) {
        if (error) *error = QObject::tr("Invalid destination");
        return false;
    }
    const QDir dest(target.canonicalFilePath());
    QTemporaryDir stage(dest.filePath(".7zip-gui-XXXXXX"));
    if (!stage.isValid()) {
        if (error) *error = stage.errorString();
        return false;
    }
    if (!runProgress({"x", "-aou", "-spd", "-bsp1", "-o" + stage.path(), "--", archive},
                     progress, error)) return false;

    // No merging into existing directories. Check all entries before the first move.
    const QDir root(stage.path());
    const QDir::Filters filters = QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot;
    QDirIterator it(stage.path(), filters, QDirIterator::Subdirectories);
    while (it.hasNext()) {
#ifdef _WIN32
        // No lstat/S_ISDIR/S_ISREG: each staged entry is opened without
        // following reparse points, and only real directories and plain files
        // with a single link pass. NTFS has no SUID/SGID bits.
        const Sez7::winfs::Info info = Sez7::winfs::stat(it.next());
        const bool unsupported = !Sez7::winfs::publishable(info);
#else
        const QByteArray path = QFile::encodeName(it.next());
        struct stat st{};
        const bool unsupported = ::lstat(path.constData(), &st) || (!S_ISDIR(st.st_mode) &&
            !(S_ISREG(st.st_mode) && st.st_nlink == 1)) || (st.st_mode & (S_ISUID | S_ISGID));
#endif
        if (unsupported) {
            if (error) *error = QObject::tr("Unsupported archive entry");
            return false;
        }
    }
    const QStringList names = root.entryList(filters);
    for (const QString &name : names) {
        const QFileInfo existing(dest.filePath(name));
        if (existing.exists() || existing.isSymLink()) {
            if (error) *error = QObject::tr("File already exists: %1").arg(name.toHtmlEscaped());
            return false;
        }
    }
    for (const QString &name : names)
        if (!publishNew(root.filePath(name), dest.filePath(name), error)) return false;
    return true;
}

bool SevenZZ::createArchive(const QString &archive, const QStringList &inputs,
                            const QString &format, ProgressFn progress, QString *error) {
    const QFileInfo target(archive);
    if (inputs.isEmpty() || target.isSymLink() || target.exists()) {
        if (error) *error = QObject::tr("File already exists: %1").arg(archive.toHtmlEscaped());
        return false;
    }
    QTemporaryDir stage(target.absoluteDir().filePath(".7zip-gui-XXXXXX"));
    if (!stage.isValid()) {
        if (error) *error = stage.errorString();
        return false;
    }
    const QString output = stage.filePath(target.fileName());
    QStringList args = {"a", "-spd", "-bsp1", "-snl", "-sae"};
    if (!format.isEmpty()) args << "-t" + format;
    args << "--" << output << inputs;
    return runProgress(args, progress, error) && publishNew(output, archive, error);
}

bool SevenZZ::testArchive(const QString &archive, ProgressFn progress, QString *error) {
    return runProgress({QStringLiteral("t"), QStringLiteral("-y"),
                        "-bsp1", "-spd", "--", archive},
                       progress, error);
}

QString SevenZZ::checksum(const QString &path, const QString &type, QString *error) {
    if (type.compare(QStringLiteral("CRC-32"), Qt::CaseInsensitive) == 0) {
        QByteArray out;
        if (runSync({"h", "-sccUTF-8", "-spd", "--", path}, &out) != 0) {
            if (error) *error = QObject::tr("CRC-32 not found in 7zz output");
            return {};
        }
        const QString text = QString::fromUtf8(out);
        // 7zz h prints a line like: "CRC32  for data:              9B42FE75"
        QRegExp re(QStringLiteral("CRC32\\s+for data:\\s+([0-9A-Fa-f]+)"));
        if (re.indexIn(text) >= 0)
            return re.cap(1).toUpper();
        if (error)
            *error = QObject::tr("CRC-32 not found in 7zz output");
        return QString();
    }

    QString tool;
    QString algorithm; // 7zz -scrc<ALGO> selector, used on Windows
    if (type.contains(QStringLiteral("MD5"), Qt::CaseInsensitive)) {
        tool = QStringLiteral("md5sum");
        algorithm = QStringLiteral("MD5");
    } else if (type.contains(QStringLiteral("SHA-1"), Qt::CaseInsensitive) ||
             type.contains(QStringLiteral("SHA1"), Qt::CaseInsensitive)) {
        tool = QStringLiteral("sha1sum");
        algorithm = QStringLiteral("SHA1");
    } else if (type.contains(QStringLiteral("SHA-256"), Qt::CaseInsensitive) ||
             type.contains(QStringLiteral("SHA256"), Qt::CaseInsensitive)) {
        tool = QStringLiteral("sha256sum");
        algorithm = QStringLiteral("SHA256");
    } else {
        if (error)
            *error = QObject::tr("Unsupported checksum type: %1").arg(type);
        return QString();
    }

#ifdef _WIN32
    // Windows ships no md5sum/sha1sum/sha256sum: the bundled 7zz computes it.
    QByteArray out;
    const int code = runSync({"h", "-scrc" + algorithm, "-spd", "--", path}, &out, 60000);
    if (code != 0) {
        if (error)
            *error = QObject::tr("%1 failed (code %2)").arg(algorithm).arg(code);
        return QString();
    }
    // 7zz h prints a summary line: "SHA256 for data:      <hash>"
    const QRegExp re(QStringLiteral("for data:\\s+([0-9A-Fa-f]+)"));
    if (re.indexIn(QString::fromUtf8(out)) >= 0)
        return re.cap(1).toUpper();
    if (error)
        *error = QObject::tr("Empty %1 output").arg(algorithm);
    return QString();
#else
    QByteArray out;
    const int code = runCmd("/usr/bin/" + tool, {"--zero", "--", path}, &out, 60000);
    if (code != 0) {
        if (error)
            *error = QObject::tr("%1 failed (code %2)").arg(tool).arg(code);
        return QString();
    }
    // Output format: "<hash>  <path>"
    const QString line = QString::fromUtf8(out).trimmed();
    const QString hash = line.section(QLatin1Char(' '), 0, 0);
    if (hash.isEmpty()) {
        if (error)
            *error = QObject::tr("Empty %1 output").arg(tool);
        return QString();
    }
    return hash.toUpper();
#endif
}

QString SevenZZ::benchmark(QString *error) {
    QByteArray out;
    const int code = runSync({QStringLiteral("b")}, &out, 120000);
    if (code != 0) {
        if (error)
            *error = QObject::tr("Benchmark failed (7zz code %1)").arg(code);
        return QString();
    }
    return QString::fromUtf8(out);
}

} // namespace Sez7
