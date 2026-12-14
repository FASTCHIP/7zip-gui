// Literal search and replacement helpers for the built-in text editor.
// Header only: the GUI and the regression test share the exact same rules.
#pragma once
#include <QString>
#include <QVector>

namespace EditorFind {

struct Result {
    enum Status { Ok, NotFound, Invalid, TooLarge };
    Status status = NotFound;
    int matches = 0;
    QString text;
};

// Bytes the string occupies when the editor saves it as UTF-8, including the
// CRLF expansion the file used originally. No temporary buffers are created.
inline qint64 encodedBytes(const QString &s, bool crlf) {
    qint64 n = 0;
    for (int i = 0; i < s.size(); ++i) {
        const ushort u = s.at(i).unicode();
        if (u < 0x80)
            n += 1;
        else if (u < 0x800)
            n += 2;
        else if (u >= 0xD800 && u <= 0xDBFF)
            n += 0; // a well formed pair is counted once, by its low surrogate
        else if (u >= 0xDC00 && u <= 0xDFFF)
            n += 4;
        else
            n += 3;
        if (crlf && u == '\n')
            n += 1;
    }
    return n;
}

// Every non-overlapping occurrence, left to right.
inline QVector<int> findAll(const QString &source, const QString &query,
                            Qt::CaseSensitivity cs) {
    QVector<int> hits;
    if (query.isEmpty())
        return hits;
    for (int pos = 0; pos + query.size() <= source.size();) {
        const int at = source.indexOf(query, pos, cs);
        if (at < 0)
            break;
        hits.append(at);
        pos = at + query.size();
    }
    return hits;
}

// Replaces all literal occurrences. The final size, including the BOM and the
// CRLF expansion, is compared with limit before any output is allocated.
// Replaced text is never scanned again, so a replacement containing the query
// cannot loop.
inline Result replaceAll(const QString &source, const QString &query,
                         const QString &replacement, Qt::CaseSensitivity cs,
                         int limit, int bomBytes, bool crlf) {
    Result r;
    r.text = source;
    if (query.isEmpty()) {
        r.status = Result::Invalid;
        return r;
    }
    const QVector<int> hits = findAll(source, query, cs);
    r.matches = hits.size();
    if (hits.isEmpty()) {
        r.status = Result::NotFound;
        return r;
    }
    const qint64 total = bomBytes + encodedBytes(source, crlf);
    const qint64 delta = encodedBytes(replacement, crlf) - encodedBytes(query, crlf);
    if (total + delta * hits.size() > qint64(limit)) {
        r.status = Result::TooLarge;
        r.text.clear();
        return r;
    }
    QString out;
    const int projected = source.size() + (replacement.size() - query.size()) * hits.size();
    out.reserve(projected > 0 ? projected : 0);
    int from = 0;
    for (int at : hits) {
        out += source.midRef(from, at - from);
        out += replacement;
        from = at + query.size();
    }
    out += source.midRef(from);
    r.status = Result::Ok;
    r.text = out;
    return r;
}

// Size of source with one occurrence of query replaced by replacement, or -1
// when the occurrence does not start at start.
inline qint64 bytesWithOneReplaced(const QString &source, int start, int length,
                                   const QString &replacement, int limit,
                                   int bomBytes, bool crlf) {
    const qint64 total = bomBytes + encodedBytes(source, crlf) -
                         encodedBytes(source.mid(start, length), crlf) +
                         encodedBytes(replacement, crlf);
    return total > qint64(limit) ? -1 : total;
}

} // namespace EditorFind