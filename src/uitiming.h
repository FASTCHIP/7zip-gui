// Phase timings for GUI model updates (diagnostics for long operations).
//
// Compiled in only when SEZ7_PROFILE_UI is ON (test builds, default OFF):
// the release package never carries the counters or the stderr lines.
#pragma once

#include <QString>

#ifdef SEZ7_PROFILE_UI

#include <QElapsedTimer>
#include <QVector>
#include <cstdio>

namespace Sez7Profile {

struct Span {
    QString phase;
    qint64 ms;
};

inline QVector<Span> &spans() {
    static QVector<Span> collected;
    return collected;
}

inline void add(const char *phase, qint64 ms) {
    spans().append({QString::fromLatin1(phase), ms});
    fprintf(stderr, "PROFILE_UI %s=%lld\n", phase, static_cast<long long>(ms));
}

inline void clear() { spans().clear(); }

// "phase=ms;phase=ms" plus a summed total, for one machine-readable field.
inline QString dump() {
    QStringList parts;
    qint64 total = 0;
    for (const Span &span : spans()) {
        parts << QStringLiteral("%1=%2").arg(span.phase).arg(span.ms);
        total += span.ms;
    }
    parts << QStringLiteral("count=%1").arg(spans().size());
    parts << QStringLiteral("total=%1").arg(total);
    return parts.join(QLatin1Char(';'));
}

}  // namespace Sez7Profile

#else

namespace Sez7Profile {
inline void add(const char *, qint64) {}
inline void clear() {}
inline QString dump() { return QString(); }
}  // namespace Sez7Profile

#endif