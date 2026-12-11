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
    QString p = QStandardPaths::findExecutable(QStringLiteral("7zz"));
    if (p.isEmpty())
        p = QStringLiteral("/usr/bin/7zz");
    return p;
}

bool SevenZZ::isAvailable() {
    return QFile::exists(exePath());
}

bool SevenZZ::isArchivePath(const QString &path) {
    static const char *const exts[] = {".7z", ".zip", ".rar", ".tar", ".gz", ".tgz",
                                       ".bz2", ".xz", ".zst", ".lzma", ".tbz2",
                                       ".cpio", ".ar", ".deb", ".rpm", ".iso",
                                       ".fat", ".ntfs", ".ext4", ".vhd", ".dmg",
                                       ".cab", ".nsis", ".chm", ".apm", ".wim"};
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
    proc.start(exe, args);
    if (!proc.waitForStarted(5000))
        return -1;
    if (!proc.waitForFinished(timeoutMs)) {
        proc.kill();
        proc.waitForFinished(2000);
        return -2;
    }
    if (out)
        *out = proc.readAllStandardOutput();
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
    proc.start(exePath(), args);
    if (!proc.waitForStarted(5000)) {
        if (error)
            *error = QObject::tr("Cannot start %1").arg(exePath());
        return false;
    }

    QEventLoop loop;
    QByteArray buf;
    bool cancelled = false;

    QObject::connect(&proc, &QProcess::readyReadStandardOutput, [&]() {
        buf += proc.readAllStandardOutput();
        int nl;
        while ((nl = buf.indexOf('\n')) >= 0) {
            const QByteArray line = buf.left(nl);
            buf.remove(0, nl + 1);
            const int pct = parsePercent(QString::fromUtf8(line));
            if (pct >= 0 && progress && !progress(pct))
                cancelled = true;
        }
        if (cancelled)
            proc.kill();
    });
    QObject::connect(&proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                     &loop, [&loop] { loop.quit(); });
    loop.exec();

    const int code = proc.exitCode();
    if (cancelled)
        return false;
    if (code != 0) {
        if (error)
            *error = QObject::tr("7zz exited with code %1").arg(code);
        return false;
    }
    return true;
}

QVector<ArchiveEntry> SevenZZ::list(const QString &archive, QString *error) {
    QVector<ArchiveEntry> entries;
    QByteArray out;
    // Do NOT fail on a non-zero exit code: 7zz often lists fine with warnings
    // (e.g. "Headers Error" on quirky/old zips) and still prints entries to
    // stdout, so parse whatever came back.
    runSync({QStringLiteral("l"), QStringLiteral("-slt"), QStringLiteral("-sccUTF-8"), archive},
            &out, 60000);

    if (qEnvironmentVariableIsSet("SEZ7_DBG")) {
        QFile dbgFile(QStringLiteral("/tmp/7zz_raw.txt"));
        if (dbgFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            dbgFile.write(out);
            dbgFile.close();
        }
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
            const QString rawPath = cur.path;
            const QString path = fixName(cur.path);
            if (qEnvironmentVariableIsSet("SEZ7_DBG"))
                fprintf(stdout, "DBG flush raw=[%s] fixed=[%s]\n", qPrintable(rawPath),
                        qPrintable(path));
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
            if (qEnvironmentVariableIsSet("SEZ7_DBG"))
                fprintf(stdout, "DBG pathval=[%s]\n", qPrintable(val));
        } else if (key == QLatin1String("Size")) {
            cur.size = val.toLongLong();
            hasEntryData = true;
        } else if (key == QLatin1String("Modified")) {
            cur.mtime = QDateTime::fromString(val, QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        } else if (key == QLatin1String("Attributes")) {
            cur.readable = !val.contains(QLatin1Char('-'));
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

bool SevenZZ::extract(const QString &archive, const QString &destDir,
                      ProgressFn progress, QString *error) {
    return runProgress({QStringLiteral("x"), QStringLiteral("-y"),
                        QStringLiteral("-o") + destDir, QStringLiteral("-bse1"), archive},
                       progress, error);
}

bool SevenZZ::createArchive(const QString &archive, const QStringList &inputs,
                            const QString &format, ProgressFn progress, QString *error) {
    QStringList args;
    args << QStringLiteral("a") << QStringLiteral("-y") << QStringLiteral("-bse1");
    if (!format.isEmpty())
        args << QStringLiteral("-t") + format;
    args << archive;
    args += inputs;
    return runProgress(args, progress, error);
}

bool SevenZZ::testArchive(const QString &archive, ProgressFn progress, QString *error) {
    return runProgress({QStringLiteral("t"), QStringLiteral("-y"),
                        QStringLiteral("-bse1"), archive},
                       progress, error);
}

QString SevenZZ::checksum(const QString &path, const QString &type, QString *error) {
    if (type.compare(QStringLiteral("CRC-32"), Qt::CaseInsensitive) == 0) {
        QByteArray out;
        runSync({QStringLiteral("h"), QStringLiteral("-sccUTF-8"), path}, &out);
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
    if (type.contains(QStringLiteral("MD5"), Qt::CaseInsensitive))
        tool = QStringLiteral("md5sum");
    else if (type.contains(QStringLiteral("SHA-1"), Qt::CaseInsensitive) ||
             type.contains(QStringLiteral("SHA1"), Qt::CaseInsensitive))
        tool = QStringLiteral("sha1sum");
    else if (type.contains(QStringLiteral("SHA-256"), Qt::CaseInsensitive) ||
             type.contains(QStringLiteral("SHA256"), Qt::CaseInsensitive))
        tool = QStringLiteral("sha256sum");
    else {
        if (error)
            *error = QObject::tr("Unsupported checksum type: %1").arg(type);
        return QString();
    }

    QByteArray out;
    const int code = runCmd(tool, {path}, &out, 60000);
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
