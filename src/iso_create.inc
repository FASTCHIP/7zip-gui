// Minimal ISO 9660 (level 2/3) + Joliet image writer for the worker.
// No boot catalog or Rock Ridge: the image is intended for attaching as a
// virtual optical drive and reading documents in Windows and Linux guests.
// Joliet carries Unicode names (Cyrillic, long names); the primary tree keeps
// short 8.3-style identifiers for older readers.
namespace iso9660 {

struct Node {
    Str path;
    Str name;
    bool dir = false;
    qint64 size = 0;
    QDateTime mtime;
    quint32 mode = 0;
    quint32 uid = 0, gid = 0;
    Node *parent = nullptr;
    QVector<Node *> kids;
    Str isoIdent;    // primary identifier (dirs; files include ;1)
    Str jolietIdent; // sanitized display identifier (dirs; files include ;1)
    quint32 dirNum = 0;
    quint32 primaryLba = 0;
    quint32 jolietLba = 0;
    quint32 primaryDirSize = 0;
    quint32 jolietDirSize = 0;
    quint32 fileLba = 0;
    ~Node() { qDeleteAll(kids); }
};

void flagStat(Node *node) {
#ifdef _WIN32
    node->mode = node->dir ? (S_IFDIR | 0755) : (S_IFREG | 0644);
    node->uid = 0;
    node->gid = 0;
#else
    SezStat st{};
    if (!::sez_lstat(node->path.toUtf8().constData(), &st)) {
        node->mode = st.st_mode;
        node->uid = quint32(st.st_uid);
        node->gid = quint32(st.st_gid);
    } else {
        node->mode = node->dir ? (S_IFDIR | 0755) : (S_IFREG | 0644);
    }
#endif
}

struct Sink {
    QFile file;
    qint64 written = 0;
    void zeros(qint64 count) {
        static const QByteArray z(262144, '\0');
        while (count > 0) {
            const int n = int(qMin<qint64>(count, z.size()));
            check(file.write(z.constData(), n) == n);
            count -= n;
            written += n;
        }
    }
    void bytes(const QByteArray &b) {
        check(file.write(b) == b.size());
        written += b.size();
    }
    void padToSector() {
        const qint64 rem = written % 2048;
        if (rem) zeros(2048 - rem);
    }
};

void le16(QByteArray &b, int pos, quint32 v) {
    b[pos] = char(v & 0xff);
    b[pos + 1] = char((v >> 8) & 0xff);
}
void be16(QByteArray &b, int pos, quint32 v) {
    b[pos] = char((v >> 8) & 0xff);
    b[pos + 1] = char(v & 0xff);
}
void le32(QByteArray &b, int pos, quint32 v) {
    b[pos] = char(v & 0xff);
    b[pos + 1] = char((v >> 8) & 0xff);
    b[pos + 2] = char((v >> 16) & 0xff);
    b[pos + 3] = char((v >> 24) & 0xff);
}
void be32(QByteArray &b, int pos, quint32 v) {
    b[pos] = char((v >> 24) & 0xff);
    b[pos + 1] = char((v >> 16) & 0xff);
    b[pos + 2] = char((v >> 8) & 0xff);
    b[pos + 3] = char(v & 0xff);
}

QByteArray asciiSpaces(int n) { return QByteArray(n, ' '); }

QByteArray jolietBytes(const Str &s) {
    QByteArray out;
    out.reserve(s.size() * 2);
    for (QChar c : s) {
        out.append(char((c.unicode() >> 8) & 0xff));
        out.append(char(c.unicode() & 0xff));
    }
    return out;
}

void shortDate(QByteArray &out, const QDateTime &dt, int pos) {
    QDateTime t = dt.isValid() ? dt.toLocalTime() : QDateTime::currentDateTime();
    const int offset = qBound(-48, t.offsetFromUtc() / 900, 52);
    out[pos] = char(qBound(0, t.date().year() - 1900, 255));
    out[pos + 1] = char(t.date().month());
    out[pos + 2] = char(t.date().day());
    out[pos + 3] = char(t.time().hour());
    out[pos + 4] = char(t.time().minute());
    out[pos + 5] = char(t.time().second());
    out[pos + 6] = char(qint8(offset));
}

QByteArray longDate(const QDateTime &dt) {
    QDateTime t = dt.isValid() ? dt.toLocalTime() : QDateTime::currentDateTime();
    const QString s = QStringLiteral("%1%2%3%4%5%6")
                          .arg(t.date().year(), 4, 10, QLatin1Char('0'))
                          .arg(t.date().month(), 2, 10, QLatin1Char('0'))
                          .arg(t.date().day(), 2, 10, QLatin1Char('0'))
                          .arg(t.time().hour(), 2, 10, QLatin1Char('0'))
                          .arg(t.time().minute(), 2, 10, QLatin1Char('0'))
                          .arg(t.time().second(), 2, 10, QLatin1Char('0'));
    QByteArray out = s.toLatin1();
    out.append("00");
    out.append(char(qint8(qBound(-48, t.offsetFromUtc() / 900, 52))));
    return out;
}

Str trimJoliet(Str s, int limit) {
    while (s.size() > limit) s.chop(1);
    if (!s.isEmpty() && s.at(s.size() - 1).isHighSurrogate()) s.chop(1);
    return s;
}

Str sanitizeJoliet(Str raw, bool dir) {
    Str s;
    s.reserve(raw.size());
    for (QChar c : raw) {
        const ushort u = c.unicode();
        if (u < 0x20 || u == 0x7f || u > 0xfffe) {
            s += QLatin1Char('_');
            continue;
        }
        const QChar ch(u);
        if (ch == QLatin1Char('/') || ch == QLatin1Char('\\') || ch == QLatin1Char(':') ||
            ch == QLatin1Char('*') || ch == QLatin1Char('?') || ch == QLatin1Char('"') ||
            ch == QLatin1Char('<') || ch == QLatin1Char('>') || ch == QLatin1Char('|') ||
            ch == QLatin1Char(';'))
            s += QLatin1Char('_');
        else
            s += ch;
    }
    while (!s.isEmpty() && (s.endsWith(QLatin1Char('.')) || s.endsWith(QLatin1Char(' ')))) s.chop(1);
    if (s.isEmpty()) s = dir ? QStringLiteral("DIR") : QStringLiteral("FILE");
    static const QRegularExpression reserved(
        QStringLiteral("^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(\\..*)?$"),
        QRegularExpression::CaseInsensitiveOption);
    if (reserved.match(s).hasMatch()) s.prepend(QLatin1Char('_'));
    const int limit = dir ? 64 : 60;
    s = trimJoliet(s, limit);
    if (s.isEmpty()) s = dir ? QStringLiteral("DIR") : QStringLiteral("FILE");
    return s;
}

void splitExt(const Str &name, bool dir, Str &stem, Str &ext) {
    if (dir) {
        stem = name;
        ext.clear();
        return;
    }
    const int dot = name.lastIndexOf(QLatin1Char('.'));
    if (dot > 0 && dot < name.size() - 1) {
        stem = name.left(dot);
        ext = name.mid(dot + 1);
    } else {
        stem = name;
        ext.clear();
    }
}

Str uniqueJoliet(const Str &raw, bool dir, QSet<Str> &used) {
    Str stem, ext;
    splitExt(sanitizeJoliet(raw, dir), dir, stem, ext);
    Str candidate = stem + (ext.isEmpty() ? Str() : QLatin1Char('.') + ext);
    int n = 1;
    while (used.contains(candidate.toCaseFolded())) {
        ++n;
        const Str suffix = QStringLiteral("_%1").arg(n);
        const int maxStem = (dir ? 64 : 60) - suffix.size() - (ext.isEmpty() ? 0 : ext.size() + 1);
        Str base = stem;
        if (base.size() > maxStem) base = trimJoliet(base, qMax(1, maxStem));
        candidate = base + suffix + (ext.isEmpty() ? Str() : QLatin1Char('.') + ext);
    }
    used.insert(candidate.toCaseFolded());
    return candidate;
}

Str primaryPart(Str raw, int maxLen) {
    Str out;
    for (QChar c : raw.toUpper()) {
        const ushort u = c.unicode();
        if ((u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || u == '_') out += c;
        else out += QLatin1Char('_');
    }
    if (out.isEmpty()) out = QStringLiteral("X");
    if (out.size() > maxLen) out = out.left(maxLen);
    return out;
}

Str uniquePrimary(const Str &raw, bool dir, QSet<Str> &used) {
    Str name = sanitizeJoliet(raw, dir);
    Str stem, ext;
    splitExt(name, dir, stem, ext);
    Str pstem = primaryPart(stem, 8);
    Str pext = dir ? Str() : primaryPart(ext, 3);
    if (!dir && raw.indexOf(QLatin1Char('.')) < 0) pext.clear();
    if (pext == QStringLiteral("X") && ext.isEmpty()) pext.clear();
    Str ident = pstem + (pext.isEmpty() ? Str() : QLatin1Char('.') + pext);
    int n = 1;
    while (used.contains(ident)) {
        ++n;
        const Str suffix = QString::number(n);
        Str base = pstem;
        if (base.size() + suffix.size() > 8) base = base.left(qMax(1, 8 - suffix.size()));
        ident = base + suffix + (pext.isEmpty() ? Str() : QLatin1Char('.') + pext);
    }
    used.insert(ident);
    return ident;
}

quint32 recordLen(int nameLen) { return quint32((33 + nameLen + 1) & ~1); }

void scanDirectory(Node *node, int depth, int &skipped, int &count, qint64 &totalSize) {
    check(depth <= 64, "limit");
    QDir dir(node->path);
    const QFileInfoList entries =
        dir.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden, QDir::Name | QDir::IgnoreCase);
    for (const QFileInfo &fi : entries) {
        check(++count <= 50000, "limit");
        const Str p = fi.absoluteFilePath();
        if (fi.isSymLink() || linkAt(p)) {
            ++skipped;
            continue;
        }
        if (fi.isDir()) {
            auto *child = new Node;
            child->path = p;
            child->name = fi.fileName();
            child->dir = true;
            child->mtime = fi.lastModified();
            child->parent = node;
            flagStat(child);
            node->kids.append(child);
            scanDirectory(child, depth + 1, skipped, count, totalSize);
        } else if (fi.isFile()) {
            check(fi.size() >= 0 && fi.size() <= 0xFFFFFFFFLL - 2048, "limit");
            auto *child = new Node;
            child->path = p;
            child->name = fi.fileName();
            child->dir = false;
            child->size = fi.size();
            child->mtime = fi.lastModified();
            child->parent = node;
            flagStat(child);
            node->kids.append(child);
            check(totalSize <= INT64_MAX - child->size, "limit");
            totalSize += child->size;
        } else {
            ++skipped;
        }
    }
}

void assignNames(Node *dir) {
    QVector<Node *> ordered = dir->kids;
    std::sort(ordered.begin(), ordered.end(), [](const Node *a, const Node *b) {
        const int c = a->name.compare(b->name, Qt::CaseInsensitive);
        return c ? c < 0 : a->name < b->name;
    });
    dir->kids = ordered;
    QSet<Str> jolietUsed, isoUsed;
    for (Node *kid : dir->kids) {
        kid->jolietIdent = uniqueJoliet(kid->name, kid->dir, jolietUsed);
        Str iso = uniquePrimary(kid->name, kid->dir, isoUsed);
        if (kid->dir)
            kid->isoIdent = iso;
        else
            kid->isoIdent = iso + QStringLiteral(";1");
        if (!kid->dir) kid->jolietIdent += QStringLiteral(";1");
    }
    for (Node *kid : dir->kids)
        if (kid->dir) assignNames(kid);
}

quint32 recordBase(int nameLen) { return quint32((33 + nameLen + 1) & ~1); }

QByteArray both32(quint32 v) {
    QByteArray b(8, '\0');
    le32(b, 0, v);
    be32(b, 4, v);
    return b;
}

QByteArray suspEntry(const char sig0, const char sig1, const QByteArray &body) {
    check(body.size() <= 251, "limit");
    QByteArray out;
    out.append(sig0);
    out.append(sig1);
    out.append(char(4 + body.size()));
    out.append(char(1));
    out.append(body);
    return out;
}

QByteArray rrPx(const Node *n) {
    QByteArray body;
    const quint32 mode = n->mode ? n->mode : (n->dir ? (S_IFDIR | 0755) : (S_IFREG | 0644));
    body += both32(mode);
    body += both32(n->dir ? 2 : 1);
    body += both32(n->uid);
    body += both32(n->gid);
    return suspEntry('P', 'X', body);
}

QByteArray rrTf(const Node *n) {
    QByteArray body;
    body.append(char(0x02)); // modify timestamp
    QByteArray date(7, '\0');
    shortDate(date, n->mtime, 0);
    body += date;
    return suspEntry('T', 'F', body);
}

// Root-dot CE entry points at one continuation sector holding the RRIP ER.
quint32 gRrCeLba = 0;
QByteArray gRrErData;

// SUSP/Rock Ridge system-use area for one directory record.
// kind: 0 = child (PX+TF+NM), 1 = "." (PX+TF; SP+CE on the root dot), 2 = ".." (PX+TF).
QByteArray rockRidge(const Node *node, int kind, bool rootDot, int primaryNameLen) {
    const int maxRr = 255 - int(recordBase(primaryNameLen));
    check(maxRr > 0, "limit");
    QByteArray rr;
    if (rootDot) {
        // SP: SUSP indicator with check bytes 0xBE 0xEF.
        rr.append('S');
        rr.append('P');
        rr.append(char(7));
        rr.append(char(1));
        rr.append(char(0xBE));
        rr.append(char(0xEF));
        rr.append(char(0)); // length of skipped bytes
    }
    rr += rrPx(node);
    rr += rrTf(node);
    if (rootDot && !gRrErData.isEmpty()) {
        QByteArray ce;
        ce += both32(gRrCeLba);
        ce += both32(0);
        ce += both32(quint32(gRrErData.size()));
        rr += suspEntry('C', 'E', ce);
    }
    if (kind == 0) {
        QString name = node->name;
        auto nmBody = [](const QString &text) {
            QByteArray body;
            body.append(char(0)); // no continuation flags
            body.append(text.toUtf8());
            return body;
        };
        QByteArray body = nmBody(name);
        while (rr.size() + 4 + body.size() > maxRr && name.size() > 1) {
            name.chop(1);
            body = nmBody(name);
        }
        if (rr.size() + 4 + body.size() <= maxRr) rr += suspEntry('N', 'M', body);
    }
    check(rr.size() <= maxRr, "limit");
    return rr;
}

quint32 recordTotal(int nameLen, int rrSize) {
    quint32 n = recordBase(nameLen) + quint32(rrSize);
    if (n & 1) ++n;
    check(n <= 255, "limit");
    return n;
}

quint32 dirSize(Node *dir, bool joliet) {
    quint64 n = 0;
    const Node *parent = dir->parent ? dir->parent : dir;
    n += recordTotal(1, joliet ? 0 : rockRidge(dir, 1, dir->parent == nullptr, 1).size());
    n += recordTotal(1, joliet ? 0 : rockRidge(parent, 2, false, 1).size());
    for (Node *kid : dir->kids) {
        const int nameLen = joliet ? jolietBytes(kid->jolietIdent).size() : kid->isoIdent.toLatin1().size();
        n += recordTotal(nameLen, joliet ? 0 : rockRidge(kid, 0, false, nameLen).size());
    }
    check(n <= 0xFFFFFFFFULL, "limit");
    return quint32(n);
}

QByteArray buildDirData(Node *dir, bool joliet) {
    QByteArray out;
    auto addRecord = [&](const QByteArray &name, quint32 extent, quint32 size, quint8 flags,
                         const QDateTime &mtime, const QByteArray &rr) {
        const quint32 base = recordBase(name.size());
        quint32 len = base + quint32(rr.size());
        if (len & 1) ++len;
        check(len <= 255, "limit");
        const int start = out.size();
        out.resize(start + int(len));
        char *p = out.data() + start;
        memset(p, 0, len);
        p[0] = char(len);
        le32(out, start + 2, extent);
        be32(out, start + 6, extent);
        le32(out, start + 10, size);
        be32(out, start + 14, size);
        shortDate(out, mtime, start + 18);
        p[25] = char(flags);
        le16(out, start + 28, 1);
        be16(out, start + 30, 1);
        p[32] = char(name.size());
        memcpy(p + 33, name.constData(), size_t(name.size()));
        if (!rr.isEmpty()) memcpy(p + base, rr.constData(), size_t(rr.size()));
    };
    const quint32 ownExtent = joliet ? dir->jolietLba : dir->primaryLba;
    const quint32 ownSize = joliet ? dir->jolietDirSize : dir->primaryDirSize;
    addRecord(QByteArray(1, '\0'), ownExtent, ownSize, 2, dir->mtime,
              joliet ? QByteArray() : rockRidge(dir, 1, dir->parent == nullptr, 1));
    Node *parent = dir->parent ? dir->parent : dir;
    const quint32 parentExtent = joliet ? parent->jolietLba : parent->primaryLba;
    const quint32 parentSize = joliet ? parent->jolietDirSize : parent->primaryDirSize;
    addRecord(QByteArray(1, '\x01'), parentExtent, parentSize, 2, parent->mtime,
              joliet ? QByteArray() : rockRidge(parent, 2, false, 1));
    for (Node *kid : dir->kids) {
        const QByteArray name = joliet ? jolietBytes(kid->jolietIdent) : kid->isoIdent.toLatin1();
        const QByteArray rr = joliet ? QByteArray() : rockRidge(kid, 0, false, name.size());
        if (kid->dir) {
            addRecord(name, joliet ? kid->jolietLba : kid->primaryLba,
                      joliet ? kid->jolietDirSize : kid->primaryDirSize, 2, kid->mtime, rr);
        } else {
            addRecord(name, kid->fileLba, quint32(kid->size), 0, kid->mtime, rr);
        }
    }
    return out;
}

QByteArray pathTable(const QVector<Node *> &dirs, bool joliet, bool bigEndian, Node *root) {
    QByteArray out;
    for (Node *dir : dirs) {
        QByteArray name;
        if (dir == root) {
            name = QByteArray(1, '\0');
        } else {
            name = joliet ? jolietBytes(dir->jolietIdent) : dir->isoIdent.toLatin1();
        }
        const quint32 extent = joliet ? dir->jolietLba : dir->primaryLba;
        const quint32 parentNum = dir == root ? 1 : (dir->parent ? dir->parent->dirNum : 1);
        out.append(char(name.size()));
        out.append(char(0));
        QByteArray tmp(4, '\0');
        if (bigEndian) be32(tmp, 0, extent); else le32(tmp, 0, extent);
        out.append(tmp);
        tmp = QByteArray(2, '\0');
        if (bigEndian) be16(tmp, 0, parentNum); else le16(tmp, 0, parentNum);
        out.append(tmp);
        out.append(name);
        if (name.size() & 1) out.append('\0');
    }
    return out;
}

QByteArray rootRecord(Node *root, bool joliet) {
    const quint32 extent = joliet ? root->jolietLba : root->primaryLba;
    const quint32 size = joliet ? root->jolietDirSize : root->primaryDirSize;
    QByteArray out(34, '\0');
    out[0] = 34;
    le32(out, 2, extent);
    be32(out, 6, extent);
    le32(out, 10, size);
    be32(out, 14, size);
    shortDate(out, root->mtime, 18);
    out[25] = 2;
    le16(out, 28, 1);
    be16(out, 30, 1);
    out[32] = 1;
    out[33] = 0;
    return out;
}

QByteArray descriptor(bool joliet, quint32 totalSectors, quint32 pathTableSize, quint32 pathL,
                      quint32 pathM, Node *root, const QDateTime &created) {
    QByteArray d(2048, '\0');
    d[0] = joliet ? 2 : 1;
    memcpy(d.data() + 1, "CD001", 5);
    d[6] = 1;
    if (joliet) {
        d.replace(8, 32, QByteArray(32, ' '));
        QByteArray vid = jolietBytes(QStringLiteral("Z-ZIP"));
        vid.append(QByteArray(32 - vid.size(), ' '));
        d.replace(40, 32, vid.left(32));
        d[88] = char(0x25); d[89] = char(0x2f); d[90] = char(0x40); // %/@
        d[91] = char(0x25); d[92] = char(0x2f); d[93] = char(0x43); // %/C
        d[94] = char(0x25); d[95] = char(0x2f); d[96] = char(0x45); // %/E
    } else {
        d.replace(8, 32, QByteArray(32, ' '));
        QByteArray vid("Z-ZIP");
        vid.append(QByteArray(32 - vid.size(), ' '));
        d.replace(40, 32, vid.left(32));
    }
    le32(d, 80, totalSectors);
    be32(d, 84, totalSectors);
    le16(d, 120, 1); be16(d, 122, 1);
    le16(d, 124, 1); be16(d, 126, 1);
    le16(d, 128, 2048); be16(d, 130, 2048);
    le32(d, 132, pathTableSize);
    be32(d, 136, pathTableSize);
    le32(d, 140, pathL);
    le32(d, 144, 0);
    be32(d, 148, pathM);
    be32(d, 152, 0);
    d.replace(156, 34, rootRecord(root, joliet));
    d.replace(190, 128, QByteArray(128, ' '));
    d.replace(318, 128, QByteArray(128, ' '));
    d.replace(446, 128, QByteArray(128, ' '));
    QByteArray app = joliet ? jolietBytes(QStringLiteral("Z-ZIP")) : QByteArray("Z-ZIP");
    app.append(QByteArray(128 - app.size(), ' '));
    d.replace(574, 128, app.left(128));
    d.replace(702, 37, QByteArray(37, ' '));
    d.replace(739, 37, QByteArray(37, ' '));
    d.replace(776, 37, QByteArray(37, ' '));
    const QByteArray ld = longDate(created);
    d.replace(813, 17, ld.left(17));
    d.replace(830, 17, ld.left(17));
    d.replace(847, 17, QByteArray(17, '0'));
    d.replace(864, 17, QByteArray(17, '0'));
    d[881] = 1;
    return d;
}

} // namespace iso9660

int createIso(const List &paths, const Str &stage, const Str &name) {
    using namespace iso9660;
    leaf(name);
    check(name.toLower().endsWith(QStringLiteral(".iso")), "format");
    auto *root = new Node;
    root->dir = true;
    root->name = QString();
    root->path = QString();
    root->mtime = QFileInfo(paths.first()).lastModified();
    root->mode = S_IFDIR | 0755;
    {
        const QByteArray id("RRIP_1991A");
        const QByteArray des("THE ROCK RIDGE INTERCHANGE PROTOCOL PROVIDES SUPPORT FOR POSIX FILE SYSTEM SEMANTICS");
        const QByteArray src("PLEASE CONTACT DISC PUBLISHER FOR SPECIFICATION SOURCE.  SEE PUBLISHER IDENTIFIER IN PRIMARY VOLUME DESCRIPTOR FOR CONTACT INFORMATION.");
        QByteArray body;
        body.append(char(id.size()));
        body.append(char(des.size()));
        body.append(char(src.size()));
        body.append(char(1));
        body += id;
        body += des;
        body += src;
        gRrErData = suspEntry('E', 'R', body);
        gRrCeLba = 0;
    }
    int skipped = 0;
    int count = 0;
    qint64 totalFileBytes = 0;
    try {
        for (const Str &p : paths) {
            QFileInfo fi(p);
            if (fi.isSymLink() || linkAt(p)) { ++skipped; continue; }
            if (fi.isDir()) {
                auto *n = new Node;
                n->path = fi.absoluteFilePath();
                n->name = fi.fileName();
                n->dir = true;
                n->mtime = fi.lastModified();
                n->parent = root;
                flagStat(n);
                root->kids.append(n);
            } else if (fi.isFile()) {
                check(fi.size() >= 0 && fi.size() <= 0xFFFFFFFFLL - 2048 && totalFileBytes <= INT64_MAX - fi.size(), "limit");
                auto *n = new Node;
                n->path = fi.absoluteFilePath();
                n->name = fi.fileName();
                n->dir = false;
                n->size = fi.size();
                n->mtime = fi.lastModified();
                n->parent = root;
                flagStat(n);
                root->kids.append(n);
                totalFileBytes += fi.size();
            } else {
                ++skipped;
            }
        }
        check(!root->kids.isEmpty(), "path");
        // Expand top-level directories, then assign unique primary and Joliet names.
        for (Node *kid : root->kids) {
            if (kid->dir) scanDirectory(kid, 1, skipped, count, totalFileBytes);
        }
        assignNames(root);

        QVector<Node *> dirs;
        dirs.append(root);
        root->dirNum = 1;
        for (int i = 0; i < dirs.size(); ++i) {
            for (Node *kid : dirs.at(i)->kids) {
                if (!kid->dir) continue;
                kid->dirNum = quint32(dirs.size() + 1);
                dirs.append(kid);
                check(dirs.size() <= 50000, "limit");
            }
        }
        for (Node *d : dirs) {
            d->primaryDirSize = dirSize(d, false);
            d->jolietDirSize = dirSize(d, true);
        }
        const quint32 primaryPathSize = quint32(pathTable(dirs, false, false, root).size());
        const quint32 jolietPathSize = quint32(pathTable(dirs, true, false, root).size());
        auto sectorsFor = [](quint64 bytes) { return quint32((bytes + 2047) / 2048); };
        quint32 next = 19; // PVD, SVD, terminator
        const quint32 primaryPathL = next; next += sectorsFor(primaryPathSize);
        const quint32 primaryPathM = next; next += sectorsFor(primaryPathSize);
        const quint32 jolietPathL = next; next += sectorsFor(jolietPathSize);
        const quint32 jolietPathM = next; next += sectorsFor(jolietPathSize);
        for (Node *d : dirs) {
            d->primaryLba = next;
            next += sectorsFor(d->primaryDirSize);
        }
        for (Node *d : dirs) {
            d->jolietLba = next;
            next += sectorsFor(d->jolietDirSize);
        }
        gRrCeLba = next;
        next += 1;
        QVector<Node *> files;
        for (Node *d : dirs) {
            for (Node *kid : d->kids) {
                if (kid->dir) continue;
                kid->fileLba = next;
                next += sectorsFor(quint64(kid->size));
                files.append(kid);
                check(next <= 0xFFFFFFFFu, "limit");
            }
        }
        if (next <= 0xFFFFFFFFu) {
            // Keep one spare sector safety margin and require room for staging.
            const quint64 imageBytes = quint64(next) * 2048ULL;
            const QStorageInfo storage(stage);
            const qint64 available = storage.bytesAvailable();
            check(available > qint64(imageBytes) + (64LL << 20), "limit");
        } else {
            check(false, "limit");
        }
        const quint32 totalSectors = next;
        const QDateTime created = QDateTime::currentDateTime();
        const QByteArray pvd = descriptor(false, totalSectors, primaryPathSize, primaryPathL, primaryPathM, root, created);
        const QByteArray svd = descriptor(true, totalSectors, jolietPathSize, jolietPathL, jolietPathM, root, created);
        QByteArray term(2048, '\0');
        term[0] = char(255);
        memcpy(term.data() + 1, "CD001", 5);
        term[6] = 1;

        const Str outPath = stage + QLatin1Char('/') + name;
        Sink sink;
        sink.file.setFileName(outPath);
        check(sink.file.open(QIODevice::NewOnly | QIODevice::WriteOnly), "io");
        sink.zeros(16 * 2048);
        sink.bytes(pvd);
        sink.bytes(svd);
        sink.bytes(term);
        auto writePadded = [&](const QByteArray &b) {
            sink.bytes(b);
            sink.padToSector();
        };
        writePadded(pathTable(dirs, false, false, root));
        writePadded(pathTable(dirs, false, true, root));
        writePadded(pathTable(dirs, true, false, root));
        writePadded(pathTable(dirs, true, true, root));
        for (Node *d : dirs) writePadded(buildDirData(d, false));
        for (Node *d : dirs) writePadded(buildDirData(d, true));
        writePadded(gRrErData);
        qint64 doneBytes = 0;
        int lastPct = -1;
        for (Node *f : files) {
            QFile in(f->path);
            check(in.open(QIODevice::ReadOnly), "changed");
            check(in.size() == f->size, "changed");
            while (!in.atEnd()) {
                const QByteArray chunk = in.read(262144);
                check(!chunk.isEmpty(), "changed");
                sink.bytes(chunk);
                doneBytes += chunk.size();
                const int pct = totalFileBytes > 0 ? int(100.0 * double(doneBytes) / double(totalFileBytes)) : 100;
                if (pct != lastPct) {
                    lastPct = pct;
                    send(Obj{{"progress", pct}, {"processed", double(doneBytes)},
                             {"total", double(totalFileBytes)}});
                }
            }
            sink.padToSector();
            check(in.size() == f->size, "changed");
            in.close();
        }
        sink.padToSector();
        check(sink.file.flush(), "io");
        sink.file.close();
        check(sink.written == qint64(totalSectors) * 2048, "verify");
        verifyInputs();
    } catch (...) {
        delete root;
        throw;
    }
    delete root;
    return skipped;
}
