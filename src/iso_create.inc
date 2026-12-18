// ISO 9660 (level 2/3) + Joliet + Rock Ridge (SUSP/RRIP 1.12) and UDF 1.02
// image writer for the worker.
//
// Three layouts are supported:
//   hybrid (default): ISO 9660 PVD/SVD/terminator at 16.., the UDF volume
//     recognition sequence right after them, UDF 1.02 descriptors in the
//     partition starting at block 257 and one shared set of file extents.
//     ISO 9660 metadata lives inside the partition after the UDF metadata.
//   iso: ISO 9660 + Joliet + Rock Ridge only (the legacy layout).
//   udf: UDF 1.02 only (volume recognition sequence at blocks 16..18).
// Files larger than 4 GiB - 2048 bytes are split into ISO 9660 level 3
// multi-extent sections and UDF short_ad chains (up to 234 extents, about
// 234 GiB per file). Rock Ridge SL records carry symbolic links in the ISO
// 9660 trees, inline for short targets and through a CE continuation block
// for long ones; UDF carries regular files and directories only, because
// 7-Zip's UDF reader rejects symlink file entries. An optional El Torito
// no-emulation boot image is recorded in hybrid/ISO images with `boot`
// (+ `bootPlatform`).
#ifdef _WIN32
#include <winioctl.h>
#endif

struct IsoWriteOptions {
    bool iso9660 = true;
    bool udf = true;
    Str bootPath;
    bool bootEfi = false;
};

namespace iso9660 {

const quint32 kBlock = 2048;
const quint64 kIsoMaxExtent = 0xFFFFF800ULL; // 4 GiB - 2048 bytes, one ISO record
const quint64 kUdfAdMax = 0x3FFFF800ULL;     // 30-bit short_ad length, block aligned
const int kMaxUdfAds = 234;                  // (2048 - 176) / 8 in one File Entry
const quint64 kMaxFileUdf = kUdfAdMax * quint64(kMaxUdfAds);
const quint64 kMaxFileIsoOnly = kIsoMaxExtent * 1024ULL;
const quint64 kMaxBootBytes = 65535ULL * 512; // El Torito sector count is 16-bit
const quint32 kUdfPartStart = 257;

struct Node {
    Str path;
    Str name;
    bool dir = false;
    bool symlink = false;
    QByteArray slBody;   // SUSP SL components (flags+len+name), symlinks only
    bool slCe = false;   // SL does not fit the directory record: stored via CE
    quint32 slLba = 0;   // continuation area block for a long SL
    QByteArray slCeData; // SUSP entries stored in the continuation area
    qint64 size = 0;
    QDateTime mtime;
    quint32 mode = 0;
    quint32 uid = 0, gid = 0;
    Node *parent = nullptr;
    QVector<Node *> kids;
    Str isoIdent;    // primary identifier (dirs; files include ;1)
    Str jolietIdent; // sanitized display identifier (dirs; files include ;1)
    quint32 dirNum = 0;
    quint64 primaryLba = 0;
    quint64 jolietLba = 0;
    quint32 primaryDirSize = 0;
    quint32 jolietDirSize = 0;
    quint64 fileLba = 0;   // regular file data extent (shared by ISO and UDF)
    quint32 udfFeLba = 0;  // absolute block of the UDF File Entry
    quint32 udfDataLba = 0; // directory FID data extent (absolute block)
    quint32 udfDataLen = 0; // directory FID data length
    ~Node() { qDeleteAll(kids); }
};

void flagStat(Node *node) {
#ifdef _WIN32
    node->mode = node->symlink ? (S_IFLNK | 0777) : node->dir ? (S_IFDIR | 0755) : (S_IFREG | 0644);
    node->uid = 0;
    node->gid = 0;
#else
    SezStat st{};
    if (!::sez_lstat(node->path.toUtf8().constData(), &st)) {
        node->mode = st.st_mode;
        node->uid = quint32(st.st_uid);
        node->gid = quint32(st.st_gid);
    } else {
        node->mode = node->symlink ? (S_IFLNK | 0777) : node->dir ? (S_IFDIR | 0755) : (S_IFREG | 0644);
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
void le64(QByteArray &b, int pos, quint64 v) {
    for (int i = 0; i < 8; ++i) b[pos + i] = char((v >> (8 * i)) & 0xff);
}
quint32 getLe32(const QByteArray &b, int pos) {
    return quint32(quint8(b[pos])) | (quint32(quint8(b[pos + 1])) << 8) |
           (quint32(quint8(b[pos + 2])) << 16) | (quint32(quint8(b[pos + 3])) << 24);
}

// ---------------------------------------------------------------------------
// Symbolic links (Rock Ridge SL)
// ---------------------------------------------------------------------------

bool readSymlinkTarget(const Str &path, QByteArray &out) {
#ifdef _WIN32
    const HANDLE h = ::CreateFileW(reinterpret_cast<const wchar_t *>(path.utf16()), FILE_READ_ATTRIBUTES,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                   OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                                   nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    QByteArray buf(32 * 1024, '\0');
    DWORD got = 0;
    const BOOL ok =
        ::DeviceIoControl(h, FSCTL_GET_REPARSE_POINT, nullptr, 0, buf.data(), DWORD(buf.size()), &got, nullptr);
    ::CloseHandle(h);
    if (!ok || got < 20) return false;
    const quint32 tag = getLe32(buf, 0);
    if (tag != 0xA000000Cu) return false; // IO_REPARSE_TAG_SYMLINK only (not junctions)
    const int subOff = int(quint16(quint8(buf[8])) | (quint16(quint8(buf[9])) << 8));
    const int subLen = int(quint16(quint8(buf[10])) | (quint16(quint8(buf[11])) << 8));
    const quint32 flags = getLe32(buf, 16);
    if (subLen <= 0 || (subLen & 1) || 20 + subOff + subLen > got) return false;
    QString target = QString::fromUtf16(reinterpret_cast<const ushort *>(buf.constData() + 20 + subOff), subLen / 2);
    if (!(flags & 1) && target.startsWith(QStringLiteral("\\??\\"))) target.remove(0, 4);
    if (target.isEmpty()) return false;
    out = target.toUtf8();
    return true;
#else
    const QByteArray p = path.toUtf8();
    QByteArray buf(4097, '\0');
    const ssize_t n = ::readlink(p.constData(), buf.data(), buf.size() - 1);
    if (n <= 0) return false;
    out = buf.left(int(n));
    return true;
#endif
}

// Encodes the SL component bytes: each component is flags, length, name.
// Returns false when the target cannot fit into the SUSP area of one record.
bool symlinkBody(const QByteArray &target, QByteArray &body) {
    body.clear();
    const QList<QByteArray> parts = target.split('/');
    for (int i = 0; i < parts.size(); ++i) {
        const QByteArray &part = parts.at(i);
        if (i == 0 && part.isEmpty()) {
            body.append(char(8)); // root
            body.append(char(0));
            continue;
        }
        if (part.isEmpty()) continue; // trailing or doubled slash
        if (part == ".") {
            body.append(char(2));
            body.append(char(0));
            continue;
        }
        if (part == "..") {
            body.append(char(4));
            body.append(char(0));
            continue;
        }
        if (part.size() > 240) return false; // must fit one SL entry with its header
        body.append(char(0));
        body.append(char(part.size()));
        body.append(part);
    }
    if (body.isEmpty()) return false;
    return body.size() <= 1800; // one continuation block holds the packed SL entries
}

// Inline SL needs PX (36) + TF (12) + SL (5 + body) + NM (5 + name bytes).
bool slFitsInline(int bodySize, int primaryNameLen, int utf8NameLen) {
    const int maxRr = 254 - int((33 + primaryNameLen + 1) & ~1);
    return 48 + 5 + bodySize + 4 + 1 + utf8NameLen <= maxRr;
}

// Packs SL components into one or more sl(5) SUSP entries that fit a
// continuation area; components are never split, and the SL flags CONTINUE
// bit is set on every entry but the last.
QByteArray slCeBytes(const QByteArray &body) {
    QVector<QByteArray> comps;
    int i = 0;
    while (i < body.size()) {
        if (i + 2 > body.size()) return QByteArray();
        const int len = quint8(body.at(i + 1));
        if (i + 2 + len > body.size()) return QByteArray();
        comps.append(body.mid(i, 2 + len));
        i += 2 + len;
    }
    QByteArray out;
    int idx = 0;
    while (idx < comps.size()) {
        QByteArray entry(1, '\0'); // SL flags byte, filled below
        while (idx < comps.size() && entry.size() + comps.at(idx).size() <= 246) {
            entry.append(comps.at(idx));
            ++idx;
        }
        if (entry.size() == 1) return QByteArray(); // one component is too large
        entry[0] = char(idx < comps.size() ? 1 : 0);
        out.append('S');
        out.append('L');
        out.append(char(4 + entry.size()));
        out.append(char(1));
        out.append(entry);
    }
    if (out.isEmpty() || out.size() > 2040) return QByteArray();
    return out;
}

// ---------------------------------------------------------------------------
// UDF helpers
// ---------------------------------------------------------------------------

quint16 crc16Ccitt(const char *data, int len) {
    quint16 crc = 0;
    for (int i = 0; i < len; ++i) {
        crc ^= quint16(quint8(data[i])) << 8;
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc & 0x8000) ? quint16((crc << 1) ^ 0x1021) : quint16(crc << 1);
    }
    return crc;
}

// Writes an ECMA-167 descriptor tag at `off`; the CRC covers crcLen bytes
// starting right after the tag.
void udfTagAt(QByteArray &b, int off, quint16 ident, quint32 location, int crcLen) {
    le16(b, off, ident);
    le16(b, off + 2, 2); // descriptor version 2 (UDF 1.02)
    b[off + 4] = 0;
    b[off + 5] = 0;
    le16(b, off + 6, 0); // tag serial number
    le16(b, off + 8, crc16Ccitt(b.constData() + off + 16, crcLen));
    le16(b, off + 10, quint32(crcLen));
    le32(b, off + 12, location);
    quint32 sum = 0;
    for (int i = 0; i < 16; ++i)
        if (i != 4) sum += quint8(b[off + i]);
    b[off + 4] = char(sum & 0xff);
}

QByteArray udfBlock() { return QByteArray(int(kBlock), '\0'); }

QByteArray ostaBytes(const Str &s) {
    bool latin = true;
    for (QChar c : s)
        if (c.unicode() > 0xFF) {
            latin = false;
            break;
        }
    QByteArray out;
    if (latin) {
        out.append(char(0x08));
        for (QChar c : s) out.append(char(c.unicode()));
    } else {
        out.append(char(0x10));
        for (QChar c : s) {
            out.append(char((c.unicode() >> 8) & 0xff));
            out.append(char(c.unicode() & 0xff));
        }
    }
    return out;
}

// UDF File Identifiers use one compression ID for the whole image: 8-bit
// when every name is Latin-1, otherwise 16-bit for all names. Mixing 8-bit and
// 16-bit identifiers along one path trips readers that remember only the last
// identifier's encoding (pycdlib's walk does that), so the choice is global.
bool gUdfNameUtf16 = false;

bool udfNameBytes(const Str &name, QByteArray &out) {
    if (gUdfNameUtf16) {
        if (name.size() > 126) return false;
        out = QByteArray(1, char(0x10));
        for (QChar c : name) {
            out.append(char((c.unicode() >> 8) & 0xff));
            out.append(char(c.unicode() & 0xff));
        }
        return true;
    }
    if (name.size() > 253) return false;
    out = QByteArray(1, char(0x08));
    for (QChar c : name) {
        if (c.unicode() > 0xFF) return false;
        out.append(char(c.unicode()));
    }
    return true;
}

// Fixed-length UDF d-strings keep the byte count in their last byte; 7-Zip
// and the cdrkit/pycdlib lineage both read and write the field that way.
QByteArray udfDstring(const Str &s, int fixedLen) {
    const QByteArray full = ostaBytes(s);
    check(full.size() <= fixedLen - 1, "limit");
    QByteArray out(fixedLen, '\0');
    out.replace(0, full.size(), full);
    out[fixedLen - 1] = char(full.size());
    return out;
}

QByteArray udfCharSpec() {
    QByteArray c(64, '\0');
    const QByteArray info("OSTA Compressed Unicode");
    memcpy(c.data() + 1, info.constData(), size_t(info.size()));
    return c;
}

QByteArray udfRegId(const QByteArray &id, const QByteArray &suffix = QByteArray(), quint8 flags = 0) {
    QByteArray r(32, '\0');
    r[0] = char(flags);
    memcpy(r.data() + 1, id.constData(), size_t(qMin(id.size(), 23)));
    memcpy(r.data() + 24, suffix.constData(), size_t(qMin(suffix.size(), 8)));
    return r;
}

QByteArray udfDomainId() {
    QByteArray rev;
    rev.append(char(0x02)); // UDF 1.02, minor then major (UDF 2.1.5.3)
    rev.append(char(0x01));
    rev.append(char(0x03)); // domain flags as written by cdrkit and pycdlib
    return udfRegId(QByteArray("*OSTA UDF Compliant"), rev);
}

QByteArray udfTime(const QDateTime &dt) {
    const QDateTime t = dt.isValid() ? dt.toLocalTime() : QDateTime::currentDateTime();
    QByteArray b(12, '\0');
    const int tz = qBound(-1440, t.offsetFromUtc() / 60, 1440);
    le16(b, 0, quint16((1 << 12) | (tz & 0x0fff))); // type 1 = local time
    le16(b, 2, quint32(t.date().year()));
    b[4] = char(t.date().month());
    b[5] = char(t.date().day());
    b[6] = char(t.time().hour());
    b[7] = char(t.time().minute());
    b[8] = char(t.time().second());
    return b;
}

struct UdfInfo {
    quint32 totalBlocks = 0;
    quint32 partitionLength = 0;
    quint32 rootFe = 0; // absolute block
    quint32 fsdLba = kUdfPartStart;
    int numFiles = 0;
    int numDirs = 0;
    QDateTime created;
};

QByteArray udfMakePvd(const UdfInfo &u) {
    QByteArray b = udfBlock();
    le32(b, 16, 0); // VDS number
    le32(b, 20, 0); // primary volume descriptor number
    b.replace(24, 32, udfDstring(QStringLiteral("Z-ZIP"), 32));
    le16(b, 56, 1);
    le16(b, 58, 1);
    le16(b, 60, 2); // interchange level
    le16(b, 62, 2); // maximum interchange level
    le32(b, 64, 1);
    le32(b, 68, 1);
    b.replace(72, 128, udfDstring(QStringLiteral("Z-ZIP"), 128));
    b.replace(200, 64, udfCharSpec());
    b.replace(264, 64, udfCharSpec());
    // volume abstract and copyright notices: zero extents (328, 336)
    b.replace(344, 32, udfRegId(QByteArray("*Z-ZIP")));
    b.replace(376, 12, udfTime(u.created));
    b.replace(388, 32, udfRegId(QByteArray("*Z-ZIP")));
    // implementation use (420..483), predecessor (484), flags (488), reserved
    udfTagAt(b, 0, 1, 32, 496);
    return b;
}

QByteArray udfMakeIuvd(const UdfInfo &u) {
    QByteArray b = udfBlock();
    le32(b, 16, 1);
    b.replace(20, 32, udfRegId(QByteArray("*UDF LV Info")));
    b.replace(52, 64, udfCharSpec());                          // 52..115
    b.replace(116, 128, udfDstring(QStringLiteral("Z-ZIP"), 128)); // 116..243
    // LVInfo1..LVInfo3 (244..351) stay empty
    b.replace(352, 32, udfRegId(QByteArray("*Z-ZIP")));
    udfTagAt(b, 0, 4, 33, 496);
    return b;
}

QByteArray udfMakePd(const UdfInfo &u) {
    QByteArray b = udfBlock();
    le32(b, 16, 2);
    le16(b, 20, 1); // allocated partition
    le16(b, 22, 0); // partition number
    b.replace(24, 32, udfRegId(QByteArray("+NSR02"), QByteArray(), 2)); // flags 2 as cdrkit writes
    // partition contents use: partition header descriptor (56..183) all zero
    le32(b, 184, 1); // read-only access
    le32(b, 188, kUdfPartStart);
    le32(b, 192, u.partitionLength);
    b.replace(196, 32, udfRegId(QByteArray("*Z-ZIP")));
    udfTagAt(b, 0, 5, 34, 496);
    return b;
}

QByteArray udfMakeLvd(const UdfInfo &u) {
    QByteArray b = udfBlock();
    le32(b, 16, 3);
    b.replace(20, 64, udfCharSpec());
    b.replace(84, 128, udfDstring(QStringLiteral("Z-ZIP"), 128));
    le32(b, 212, kBlock);
    b.replace(216, 32, udfDomainId());
    // logical volume contents use: long_ad for the File Set Descriptor sequence
    le32(b, 248, 4096);
    le32(b, 252, 0); // FSD is the first block of the partition
    le16(b, 256, 0);
    le32(b, 264, 6); // map table length
    le32(b, 268, 1); // one partition map
    b.replace(272, 32, udfRegId(QByteArray("*Z-ZIP")));
    // implementation use 304..431 stays zero
    le32(b, 432, 4096); // integrity sequence extent (LVID + terminator)
    le32(b, 436, 64);
    b[440] = char(1); // type 1 partition map
    b[441] = char(6);
    le16(b, 442, 1); // volume sequence number
    le16(b, 444, 0); // partition number
    udfTagAt(b, 0, 6, 35, 496);
    return b;
}

QByteArray udfMakeUsd(const UdfInfo &u) {
    QByteArray b = udfBlock();
    le32(b, 16, 4);
    le32(b, 20, 0); // no unallocated space descriptors
    udfTagAt(b, 0, 7, 36, 496);
    return b;
}

QByteArray udfMakeTerm(quint32 location) {
    QByteArray b = udfBlock();
    udfTagAt(b, 0, 8, location, 496);
    return b;
}

QByteArray udfMakeAnchor(quint32 location) {
    QByteArray b = udfBlock();
    le32(b, 16, 32768); // main VDS: 16 blocks at 32
    le32(b, 20, 32);
    le32(b, 24, 32768); // reserve VDS: 16 blocks at 48
    le32(b, 28, 48);
    udfTagAt(b, 0, 2, location, 496);
    return b;
}

QByteArray udfMakeFsd(const UdfInfo &u) {
    QByteArray b = udfBlock();
    b.replace(16, 12, udfTime(u.created));
    le16(b, 28, 3); // interchange level required for DVD read-only
    le16(b, 30, 3);
    le32(b, 32, 1);
    le32(b, 36, 1);
    le32(b, 40, 0); // file set number
    le32(b, 44, 0); // file set descriptor number
    b.replace(48, 64, udfCharSpec());
    b.replace(112, 128, udfDstring(QStringLiteral("Z-ZIP"), 128));
    b.replace(240, 64, udfCharSpec());
    b.replace(304, 32, udfDstring(QStringLiteral("Z-ZIP"), 32));
    // copyright / abstract identifiers (336, 368) empty
    le32(b, 400, 2048); // root directory ICB long_ad
    le32(b, 404, u.rootFe - kUdfPartStart);
    le16(b, 408, 0);
    b.replace(416, 32, udfDomainId());
    udfTagAt(b, 0, 256, 0, 496);
    return b;
}

QByteArray udfMakeFsdTerm() {
    QByteArray b = udfBlock();
    udfTagAt(b, 0, 8, 1, 496);
    return b;
}

QByteArray udfMakeLvid(const UdfInfo &u) {
    QByteArray b = udfBlock();
    b.replace(16, 12, udfTime(u.created));
    le32(b, 28, 1); // integrity type: close
    // next integrity extent (32..39) zero
    le64(b, 40, quint64(u.totalBlocks)); // unique ID
    le32(b, 72, 1);                      // one partition
    le32(b, 76, 46);                     // length of implementation use
    le32(b, 80, 0);                      // free space table
    le32(b, 84, u.partitionLength);      // size table
    b.replace(88, 32, udfRegId(QByteArray("*Z-ZIP")));
    le32(b, 120, quint32(u.numFiles));
    le32(b, 124, quint32(u.numDirs));
    le16(b, 128, 0x0102); // minimum UDF read revision
    le16(b, 130, 0x0102);
    le16(b, 132, 0x0102); // maximum UDF write revision
    udfTagAt(b, 0, 9, 64, 496);
    return b;
}

QByteArray udfMakeFileEntry(const Node *n, const UdfInfo &u) {
    QByteArray b = udfBlock();
    const quint32 feRel = n->udfFeLba - kUdfPartStart;
    const quint32 parentRel = (n->parent ? n->parent->udfFeLba : n->udfFeLba) - kUdfPartStart;
    le32(b, 16, 0); // prior recorded direct entries
    le16(b, 20, 4); // ICB strategy type
    le16(b, 22, 0);
    le16(b, 24, 1); // maximum number of entries
    b[26] = 0;
    b[27] = char(n->dir ? 4 : 5); // directory / regular file
    le32(b, 28, parentRel);
    le16(b, 32, 0);
    le16(b, 34, 0); // allocation descriptors: short_ad
    le32(b, 36, 0xFFFFFFFFu); // uid unset
    le32(b, 40, 0xFFFFFFFFu); // gid unset
    le32(b, 44, n->dir ? 0x14A5u : 0x1084u);
    quint16 links = 1;
    if (n->dir) {
        links = 2;
        for (const Node *kid : n->kids)
            if (kid->dir) ++links;
    }
    le16(b, 48, links);
    b[50] = 0;
    b[51] = 0;
    le32(b, 52, 0);
    const quint64 infoLen = n->dir ? quint64(n->udfDataLen) : quint64(qMax<qint64>(n->size, 0));
    le64(b, 56, infoLen);
    le64(b, 64, (infoLen + kBlock - 1) / kBlock);
    const QByteArray ts = udfTime(n->mtime);
    b.replace(72, 12, ts);
    b.replace(84, 12, ts);
    b.replace(96, 12, ts);
    le32(b, 108, 1); // checkpoint
    // extended attribute ICB (112..127) zero
    b.replace(128, 32, udfRegId(QByteArray("*Z-ZIP")));
    le64(b, 160, quint64(n->udfFeLba)); // unique ID
    le32(b, 168, 0);                    // extended attributes length
    QVector<QPair<quint32, quint32>> ads; // length, partition-relative block
    if (n->dir) {
        check(quint64(n->udfDataLen) <= kUdfAdMax, "limit");
        ads.append(qMakePair(n->udfDataLen, n->udfDataLba - kUdfPartStart));
    } else {
        quint64 left = infoLen;
        quint64 rel = n->fileLba - kUdfPartStart;
        while (left > 0) {
            const quint32 len = quint32(qMin<quint64>(left, kUdfAdMax));
            ads.append(qMakePair(len, quint32(rel)));
            rel += (quint64(len) + kBlock - 1) / kBlock;
            left -= len;
        }
    }
    check(ads.size() <= kMaxUdfAds, "limit");
    le32(b, 172, quint32(ads.size() * 8));
    for (int i = 0; i < ads.size(); ++i) {
        le32(b, 176 + i * 8, ads.at(i).first);
        le32(b, 180 + i * 8, ads.at(i).second);
    }
    udfTagAt(b, 0, 261, feRel, int(160 + 8 * ads.size()));
    return b;
}

quint32 udfFidLen(int fiLen) {
    if (fiLen == 0) return 40; // 38-byte parent header padded to 4 bytes
    return quint32((38 + fiLen + 3) & ~3);
}

quint32 udfDirBlobSize(const Node *dir) {
    quint64 n = udfFidLen(0); // parent entry
    for (const Node *kid : dir->kids) {
        if (kid->symlink) continue;
        QByteArray fi;
        check(udfNameBytes(kid->name, fi), "limit");
        n += udfFidLen(fi.size());
    }
    check(n <= kUdfAdMax, "limit");
    return quint32(n);
}

QByteArray udfBuildDirBlob(const Node *dir) {
    struct Child {
        QByteArray fi;
        const Node *node;
    };
    QVector<Child> kids;
    for (const Node *kid : dir->kids) {
        if (kid->symlink) continue;
        QByteArray fi;
        check(udfNameBytes(kid->name, fi), "limit");
        kids.append(Child{fi, kid});
    }
    std::sort(kids.begin(), kids.end(), [](const Child &a, const Child &b) { return a.fi < b.fi; });
    QByteArray out;
    out.reserve(int(udfDirBlobSize(dir)));
    const quint32 baseRel = dir->udfDataLba - kUdfPartStart;
    auto appendFid = [&](const QByteArray &fi, quint8 chars, const Node *target) {
        const int start = out.size();
        const int len = int(udfFidLen(fi.size()));
        out.resize(start + len);
        char *p = out.data() + start;
        memset(p, 0, size_t(len));
        p[16] = 1; // file version number
        p[18] = char(chars);
        p[19] = char(fi.size());
        le32(out, start + 20, 2048);
        le32(out, start + 24, target->udfFeLba - kUdfPartStart);
        le16(out, start + 28, 0);
        le16(out, start + 36, 0);
        if (!fi.isEmpty()) memcpy(p + 38, fi.constData(), size_t(fi.size()));
        const quint32 tagLoc = baseRel + quint32(start / int(kBlock));
        udfTagAt(out, start, 257, tagLoc, len - 16);
    };
    const Node *parent = dir->parent ? dir->parent : dir;
    appendFid(QByteArray(), 0x0A, parent); // directory + parent
    for (const Child &c : kids) appendFid(c.fi, c.node->dir ? 0x02 : 0x00, c.node);
    return out;
}

// ---------------------------------------------------------------------------
// ISO 9660 names and directory records
// ---------------------------------------------------------------------------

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
            ch == QLatin1Char('*') || ch == QLatin1Char('?') || ch == QLatin1Char('\"') ||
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

// ---------------------------------------------------------------------------
// Filesystem scan
// ---------------------------------------------------------------------------

struct ScanState {
    int skipped = 0;
    int count = 0;
    int depth = 0;
    qint64 totalBytes = 0;
    bool iso = true; // Rock Ridge available (symlinks storable)
    bool udf = true; // UDF tree present (names must fit UDF identifiers)
    bool udfNeeds16 = false;
    quint64 maxFile = 0;
};

// Drops entries whose names do not fit the UDF File Identifier chosen for the
// whole image; a dropped directory takes its subtree with it.
void pruneUdfNames(Node *dir, ScanState &st) {
    for (int i = 0; i < dir->kids.size();) {
        Node *kid = dir->kids.at(i);
        if (kid->dir) pruneUdfNames(kid, st);
        QByteArray enc;
        if (!kid->symlink && !udfNameBytes(kid->name, enc)) {
            dir->kids.removeAt(i);
            delete kid;
            ++st.skipped;
            continue;
        }
        ++i;
    }
}

void addSymlink(Node *parent, const Str &p, const Str &name, const QDateTime &mtime, ScanState &st) {
    // UDF has no symlink support in 7-Zip's reader (it rejects file type 12),
    // so symlinks only exist in the Rock Ridge trees.
    if (!st.iso) {
        ++st.skipped;
        return;
    }
    QByteArray target;
    if (!readSymlinkTarget(p, target) || target.isEmpty()) {
        ++st.skipped;
        return;
    }
    QByteArray body;
    if (!symlinkBody(target, body)) {
        ++st.skipped;
        return;
    }
    auto *child = new Node;
    child->path = p;
    child->name = name;
    child->symlink = true;
    child->slBody = body;
    child->mtime = mtime;
    child->parent = parent;
    flagStat(child);
    parent->kids.append(child);
}

void addNode(Node *parent, const QFileInfo &fi, const Str &p, ScanState &st) {
    check(++st.count <= 50000, "limit");
    const Str fname = fi.fileName();
    if (fi.isSymLink() || linkAt(p)) {
        addSymlink(parent, p, fname, fi.lastModified(), st);
        return;
    }
    if (st.udf)
        for (QChar c : fname)
            if (c.unicode() > 0xFF) st.udfNeeds16 = true;
    if (fi.isDir()) {
        check(st.depth < 64, "limit");
        auto *child = new Node;
        child->path = p;
        child->name = fname;
        child->dir = true;
        child->mtime = fi.lastModified();
        child->parent = parent;
        flagStat(child);
        parent->kids.append(child);
        QDir dir(p);
        const QFileInfoList entries =
            dir.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDir::Name | QDir::IgnoreCase);
        ++st.depth;
        for (const QFileInfo &e : entries) addNode(child, e, e.absoluteFilePath(), st);
        --st.depth;
    } else if (fi.isFile()) {
        const qint64 sz = fi.size();
        check(sz >= 0 && quint64(sz) <= st.maxFile, "limit");
        check(st.totalBytes <= INT64_MAX - sz, "limit");
        auto *child = new Node;
        child->path = p;
        child->name = fname;
        child->size = sz;
        child->mtime = fi.lastModified();
        child->parent = parent;
        flagStat(child);
        parent->kids.append(child);
        st.totalBytes += sz;
    } else {
        ++st.skipped;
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

// Decides whether each symlink's SL entries fit its directory record or need
// a CE continuation block, and prebuilds the continuation bytes.
void prepareSymlinks(Node *dir) {
    for (Node *kid : dir->kids) {
        if (kid->dir) {
            prepareSymlinks(kid);
            continue;
        }
        if (!kid->symlink || kid->slBody.isEmpty()) continue;
        const int nameLen = kid->isoIdent.toLatin1().size();
        if (slFitsInline(kid->slBody.size(), nameLen, kid->name.toUtf8().size())) continue;
        kid->slCe = true;
        kid->slCeData = slCeBytes(kid->slBody);
        if (kid->slCeData.isEmpty())        check(!kid->slCeData.isEmpty(), "limit");
    }
}

// ---------------------------------------------------------------------------
// Rock Ridge
// ---------------------------------------------------------------------------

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
    const quint32 mode = n->mode ? n->mode : n->symlink ? (S_IFLNK | 0777) : n->dir ? (S_IFDIR | 0755) : (S_IFREG | 0644);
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
// kind: 0 = child (PX+TF+[SL]+NM[+CE]), 1 = "." (PX+TF; SP+CE on the root dot),
// 2 = ".." (PX+TF).
QByteArray rockRidge(const Node *node, int kind, bool rootDot, int primaryNameLen) {
    // recordBase() is even, the directory record length is rounded up to an
    // even value and must not exceed 255, hence the 254 cap.
    const int maxRr = 254 - int(recordBase(primaryNameLen));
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
    auto appendNm = [&](int reserve) {
        QString name = node->name;
        auto nmBody = [](const QString &text) {
            QByteArray body;
            body.append(char(0)); // no continuation flags
            body.append(text.toUtf8());
            return body;
        };
        QByteArray body = nmBody(name);
        while (rr.size() + reserve + 4 + body.size() > maxRr && name.size() > 1) {
            name.chop(1);
            body = nmBody(name);
        }
        if (rr.size() + reserve + 4 + body.size() <= maxRr) rr += suspEntry('N', 'M', body);
    };
    if (kind == 0) {
        const bool ceSl = node->symlink && !node->slBody.isEmpty() && node->slCe;
        if (node->symlink && !node->slBody.isEmpty() && !node->slCe) {
            // SL: symlink components. Emitted before NM so the fixed-size
            // target always fits; the name is truncated afterwards if tight.
            QByteArray body;
            body.append(char(0)); // no continuation
            body.append(node->slBody);
            const QByteArray sl = suspEntry('S', 'L', body);
            check(rr.size() + sl.size() <= maxRr, "limit");
            rr += sl;
        }
        appendNm(ceSl ? 28 : 0);
        if (ceSl) {
            // Long targets live in a continuation area (CE) block. SUSP wants
            // CE to be the last entry of the record, so NM goes before it.
            QByteArray ce;
            ce += both32(node->slLba);
            ce += both32(0);
            ce += both32(quint32(node->slCeData.size()));
            const QByteArray entry = suspEntry('C', 'E', ce);
            check(rr.size() + entry.size() <= maxRr, "limit");
            rr += entry;
        }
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

int isoSectionCount(const Node *n) {
    if (n->dir || n->symlink) return 1;
    const quint64 size = quint64(qMax<qint64>(n->size, 0));
    if (size == 0) return 1;
    return int((size + kIsoMaxExtent - 1) / kIsoMaxExtent);
}

quint32 dirSize(Node *dir, bool joliet) {
    quint64 n = 0;
    const Node *parent = dir->parent ? dir->parent : dir;
    n += recordTotal(1, joliet ? 0 : rockRidge(dir, 1, dir->parent == nullptr, 1).size());
    n += recordTotal(1, joliet ? 0 : rockRidge(parent, 2, false, 1).size());
    for (Node *kid : dir->kids) {
        const int nameLen = joliet ? jolietBytes(kid->jolietIdent).size() : kid->isoIdent.toLatin1().size();
        const int rr = joliet ? 0 : int(rockRidge(kid, 0, false, nameLen).size());
        n += quint64(recordTotal(nameLen, rr)) * quint64(isoSectionCount(kid));
        check(n <= 0xFFFFFFFFULL, "limit");
    }
    return quint32(n);
}

QByteArray buildDirData(Node *dir, bool joliet) {
    QByteArray out;
    auto addRecord = [&](const QByteArray &name, quint64 extent, quint32 size, quint8 flags,
                         const QDateTime &mtime, const QByteArray &rr) {
        const quint32 base = recordBase(name.size());
        quint32 len = base + quint32(rr.size());
        if (len & 1) ++len;
        check(len <= 255, "limit");
        check(extent <= 0xFFFFFFFFULL, "limit");
        const int start = out.size();
        out.resize(start + int(len));
        char *p = out.data() + start;
        memset(p, 0, len);
        p[0] = char(len);
        le32(out, start + 2, quint32(extent));
        be32(out, start + 6, quint32(extent));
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
    const quint64 ownExtent = joliet ? dir->jolietLba : dir->primaryLba;
    const quint32 ownSize = joliet ? dir->jolietDirSize : dir->primaryDirSize;
    addRecord(QByteArray(1, '\0'), ownExtent, ownSize, 2, dir->mtime,
              joliet ? QByteArray() : rockRidge(dir, 1, dir->parent == nullptr, 1));
    Node *parent = dir->parent ? dir->parent : dir;
    const quint64 parentExtent = joliet ? parent->jolietLba : parent->primaryLba;
    const quint32 parentSize = joliet ? parent->jolietDirSize : parent->primaryDirSize;
    addRecord(QByteArray(1, '\x01'), parentExtent, parentSize, 2, parent->mtime,
              joliet ? QByteArray() : rockRidge(parent, 2, false, 1));
    for (Node *kid : dir->kids) {
        const QByteArray name = joliet ? jolietBytes(kid->jolietIdent) : kid->isoIdent.toLatin1();
        const QByteArray rr = joliet ? QByteArray() : rockRidge(kid, 0, false, name.size());
        if (kid->dir) {
            addRecord(name, joliet ? kid->jolietLba : kid->primaryLba,
                      joliet ? kid->jolietDirSize : kid->primaryDirSize, 2, kid->mtime, rr);
            continue;
        }
        if (kid->symlink) {
            // Rock Ridge symlinks carry their target in SL; no data extent.
            addRecord(name, 0, 0, 0, kid->mtime, rr);
            continue;
        }
        const quint64 size = quint64(qMax<qint64>(kid->size, 0));
        const int sections = isoSectionCount(kid);
        quint64 off = 0;
        for (int i = 0; i < sections; ++i) {
            const quint32 len = quint32(qMin<quint64>(size - off, kIsoMaxExtent));
            const quint8 flags = (i + 1 < sections) ? 0x80 : 0; // multi-extent
            addRecord(name, kid->fileLba + off / kBlock, len, flags, kid->mtime, rr);
            off += len;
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
        check(dir->jolietLba <= 0xFFFFFFFFULL && dir->primaryLba <= 0xFFFFFFFFULL, "limit");
        const quint32 extent = joliet ? quint32(dir->jolietLba) : quint32(dir->primaryLba);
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
    const quint32 extent = quint32(joliet ? root->jolietLba : root->primaryLba);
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

QByteArray volumeStructure(const char *ident) {
    QByteArray b = udfBlock();
    b[0] = 0;
    memcpy(b.data() + 1, ident, 5);
    b[6] = 1;
    return b;
}

QByteArray elToritoRecord(quint32 catalogLba) {
    QByteArray d(2048, '\0');
    d[0] = 0;
    memcpy(d.data() + 1, "CD001", 5);
    d[6] = 1;
    const QByteArray sys("EL TORITO SPECIFICATION");
    memcpy(d.data() + 7, sys.constData(), size_t(sys.size()));
    le32(d, 71, catalogLba);
    return d;
}

QByteArray elToritoCatalog(bool efi, quint32 imageLba, quint32 sectorCount) {
    QByteArray d(2048, '\0');
    // Validation entry.
    d[0] = 1;
    d[1] = char(efi ? 0xEF : 0x00);
    d[30] = char(0x55);
    d[31] = char(0xAA);
    quint32 sum = 0;
    for (int i = 0; i < 32; i += 2) {
        if (i == 28) continue;
        sum += quint32(quint8(d[i])) | (quint32(quint8(d[i + 1])) << 8);
    }
    le16(d, 28, (0x10000u - (sum & 0xffffu)) & 0xffffu);
    // Initial/default entry: bootable, no emulation.
    d[32] = char(0x88);
    d[33] = 0;
    le16(d, 34, 0); // load segment: default
    d[36] = 0;
    d[37] = 0;
    le16(d, 38, sectorCount);
    le32(d, 40, imageLba);
    return d;
}

} // namespace iso9660

int createIso(const List &paths, const Str &stage, const Str &name, const IsoWriteOptions &opts) {
    using namespace iso9660;
    leaf(name);
    check(name.toLower().endsWith(QStringLiteral(".iso")), "format");
    const bool wantIso = opts.iso9660;
    const bool wantUdf = opts.udf;
    const bool wantBoot = !opts.bootPath.isEmpty();
    check(wantIso || wantUdf, "format");
    check(!wantBoot || wantIso, "format");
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
    try {
        ScanState st;
        st.iso = wantIso;
        st.udf = wantUdf;
        st.maxFile = wantUdf ? kMaxFileUdf : kMaxFileIsoOnly;
        for (const Str &p : paths) {
            QFileInfo fi(p);
            addNode(root, fi, fi.absoluteFilePath(), st);
        }
        check(!root->kids.isEmpty(), "path");
        gUdfNameUtf16 = st.udfNeeds16;
        if (wantUdf) pruneUdfNames(root, st);
        check(!root->kids.isEmpty(), "path");
        assignNames(root);
        if (wantIso) prepareSymlinks(root);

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
        QVector<Node *> files; // regular files in layout order
        for (Node *d : dirs)
            for (Node *kid : d->kids)
                if (!kid->dir && !kid->symlink) files.append(kid);

        // ---- Volume layout ----
        const QDateTime created = QDateTime::currentDateTime();
        quint64 next = 16;
        quint32 isoDescriptors = 0;
        if (wantIso) {
            isoDescriptors = 3 + (wantBoot ? 1 : 0); // PVD + [boot record] + SVD + terminator
            next = 16 + isoDescriptors;
        }
        quint32 vrsLba = 0;
        if (wantUdf) {
            // ISO 9660 volume descriptors and the UDF recognition sequence
            // must all precede the fixed UDF descriptor area at block 32.
            check(next + 3 <= 32, "limit");
            vrsLba = quint32(next);
            next = 32;
        }

        UdfInfo info;
        info.created = created;
        quint64 fsdLba = 0, fsdTermLba = 0;
        if (wantUdf) {
            fsdLba = kUdfPartStart;
            fsdTermLba = kUdfPartStart + 1;
            next = kUdfPartStart + 2;
            for (Node *d : dirs) d->udfFeLba = quint32(next++);
            for (Node *f : files) f->udfFeLba = quint32(next++);
            info.numDirs = dirs.size();
            info.numFiles = files.size();
            for (Node *d : dirs) {
                d->udfDataLen = udfDirBlobSize(d);
                check(next <= 0xFFFFFFFFULL, "limit");
                d->udfDataLba = quint32(next);
                next += (quint64(d->udfDataLen) + kBlock - 1) / kBlock;
            }
        }

        quint32 primaryPathSize = 0, jolietPathSize = 0;
        quint32 primaryPathL = 0, primaryPathM = 0, jolietPathL = 0, jolietPathM = 0;
        quint32 rrErLba = 0, bootCatalogLba = 0;
        if (wantIso) {
            for (Node *d : dirs) {
                d->primaryDirSize = dirSize(d, false);
                d->jolietDirSize = dirSize(d, true);
            }
            primaryPathSize = quint32(pathTable(dirs, false, false, root).size());
            jolietPathSize = quint32(pathTable(dirs, true, false, root).size());
            auto sectors = [](quint64 bytes) { return (bytes + kBlock - 1) / kBlock; };
            check(next <= 0xFFFFFFFFULL, "limit");
            primaryPathL = quint32(next); next += sectors(primaryPathSize);
            primaryPathM = quint32(next); next += sectors(primaryPathSize);
            jolietPathL = quint32(next); next += sectors(jolietPathSize);
            jolietPathM = quint32(next); next += sectors(jolietPathSize);
            for (Node *d : dirs) {
                check(next <= 0xFFFFFFFEULL, "limit");
                d->primaryLba = next;
                next += sectors(d->primaryDirSize);
            }
            for (Node *d : dirs) {
                check(next <= 0xFFFFFFFEULL, "limit");
                d->jolietLba = next;
                next += sectors(d->jolietDirSize);
            }
            check(next <= 0xFFFFFFFEULL, "limit");
            rrErLba = quint32(next);
            gRrCeLba = rrErLba;
            next += 1;
            for (Node *d : dirs) {
                for (Node *kid : d->kids) {
                    if (!kid->symlink || !kid->slCe) continue;
                    check(next <= 0xFFFFFFFEULL, "limit");
                    kid->slLba = quint32(next);
                    next += 1;
                }
            }
            if (wantBoot) {
                check(next <= 0xFFFFFFFEULL, "limit");
                bootCatalogLba = quint32(next);
                next += 1;
            }
        }

        // Shared file data and the optional boot image.
        auto sectorsFor = [](quint64 bytes) { return (bytes + kBlock - 1) / kBlock; };
        for (Node *f : files) {
            check(next <= 0xFFFFFFFEULL, "limit");
            f->fileLba = next;
            next += sectorsFor(quint64(qMax<qint64>(f->size, 0)));
        }
        quint64 bootLba = 0;
        qint64 bootSize = 0;
        if (wantBoot) {
            const QFileInfo bi(opts.bootPath);
            check(bi.isAbsolute() && bi.isFile() && !bi.isSymLink() && !linkAt(opts.bootPath), "path");
            bootSize = bi.size();
            check(bootSize > 0 && quint64(bootSize) <= kMaxBootBytes, "limit");
            check(next <= 0xFFFFFFFEULL, "limit");
            bootLba = next;
            next += sectorsFor(quint64(bootSize));
        }
        check(next <= 0xFFFFFFFDULL, "limit");
        const quint64 totalBlocks = next + (wantUdf ? 1 : 0);
        check(totalBlocks > 0 && totalBlocks <= 0xFFFFFFFEULL, "limit");
        quint32 partitionLength = 0;
        if (wantUdf) {
            check(totalBlocks - 1 > kUdfPartStart, "limit");
            partitionLength = quint32(totalBlocks - 1 - kUdfPartStart);
        }
        info.totalBlocks = quint32(totalBlocks);
        info.partitionLength = partitionLength;
        info.rootFe = root->udfFeLba;
        info.fsdLba = quint32(fsdLba);

        {
            const quint64 imageBytes = totalBlocks * kBlock;
            const QStorageInfo storage(stage);
            const qint64 available = storage.bytesAvailable();
            check(available > qint64(imageBytes) + (64LL << 20), "limit");
        }

        // ---- Descriptor blocks ----
        const quint32 totalSectors = quint32(totalBlocks);
        QByteArray pvd, svd, isoTerm(2048, '\0');
        if (wantIso) {
            pvd = descriptor(false, totalSectors, primaryPathSize, primaryPathL, primaryPathM, root, created);
            svd = descriptor(true, totalSectors, jolietPathSize, jolietPathL, jolietPathM, root, created);
            isoTerm[0] = char(255);
            memcpy(isoTerm.data() + 1, "CD001", 5);
            isoTerm[6] = 1;
        }
        QByteArray bootRecord;
        if (wantBoot) bootRecord = elToritoRecord(bootCatalogLba);

        QByteArray udfBlocks[6];
        if (wantUdf) {
            udfBlocks[0] = udfMakePvd(info);
            udfBlocks[1] = udfMakeIuvd(info);
            udfBlocks[2] = udfMakePd(info);
            udfBlocks[3] = udfMakeLvd(info);
            udfBlocks[4] = udfMakeUsd(info);
            udfBlocks[5] = udfMakeTerm(37);
        }

        const Str outPath = stage + QLatin1Char('/') + name;
        Sink sink;
        sink.file.setFileName(outPath);
        check(sink.file.open(QIODevice::NewOnly | QIODevice::WriteOnly), "io");
        auto seekBlock = [&](quint64 block) {
            check(sink.written % kBlock == 0, "io");
            const quint64 cur = quint64(sink.written) / kBlock;
            check(block >= cur, "io");
            if (block > cur) sink.zeros(qint64((block - cur) * kBlock));
        };
        auto putBlock = [&](quint64 block, const QByteArray &data) {
            check(data.size() == int(kBlock), "io");
            seekBlock(block);
            sink.bytes(data);
        };
        auto putPadded = [&](quint64 block, const QByteArray &data) {
            seekBlock(block);
            sink.bytes(data);
            sink.padToSector();
            check(sink.written % kBlock == 0, "io");
        };
        sink.zeros(16 * kBlock);
        quint64 at = 16;
        if (wantIso) {
            putBlock(at++, pvd);
            if (wantBoot) putBlock(at++, bootRecord);
            putBlock(at++, svd);
            putBlock(at++, isoTerm);
        }
        if (wantUdf) {
            putBlock(vrsLba, volumeStructure("BEA01"));
            putBlock(vrsLba + 1, volumeStructure("NSR02"));
            putBlock(vrsLba + 2, volumeStructure("TEA01"));
            for (int i = 0; i < 6; ++i) putBlock(32 + i, udfBlocks[i]);
            for (int i = 0; i < 6; ++i) {
                // Reserve sequence: same descriptors with their own tag location.
                QByteArray copy = udfBlocks[i];
                const quint16 ident = quint16(quint8(copy[0])) | (quint16(quint8(copy[1])) << 8);
                udfTagAt(copy, 0, ident, quint32(48 + i), 496);
                putBlock(48 + i, copy);
            }
            putBlock(64, udfMakeLvid(info));
            putBlock(65, udfMakeTerm(65));
            putBlock(256, udfMakeAnchor(256));
            putBlock(fsdLba, udfMakeFsd(info));
            putBlock(fsdTermLba, udfMakeFsdTerm());
            for (Node *d : dirs) putBlock(d->udfFeLba, udfMakeFileEntry(d, info));
            for (Node *f : files) putBlock(f->udfFeLba, udfMakeFileEntry(f, info));
            for (Node *d : dirs) putPadded(d->udfDataLba, udfBuildDirBlob(d));
        }
        if (wantIso) {
            putPadded(primaryPathL, pathTable(dirs, false, false, root));
            putPadded(primaryPathM, pathTable(dirs, false, true, root));
            putPadded(jolietPathL, pathTable(dirs, true, false, root));
            putPadded(jolietPathM, pathTable(dirs, true, true, root));
            for (Node *d : dirs) putPadded(d->primaryLba, buildDirData(d, false));
            for (Node *d : dirs) putPadded(d->jolietLba, buildDirData(d, true));
            putPadded(rrErLba, gRrErData);
            for (Node *d : dirs)
                for (Node *kid : d->kids)
                    if (kid->symlink && kid->slCe) putPadded(kid->slLba, kid->slCeData);
            if (wantBoot) {
                const quint32 sectorCount = quint32((quint64(bootSize) + 511) / 512);
                putBlock(bootCatalogLba, elToritoCatalog(opts.bootEfi, quint32(bootLba), sectorCount));
            }
        }

        // ---- File data ----
        const quint64 totalProgress = quint64(st.totalBytes) + quint64(bootSize);
        qint64 doneBytes = 0;
        int lastPct = -1;
        auto report = [&]() {
            const int pct = totalProgress > 0 ? int(100.0 * double(doneBytes) / double(totalProgress)) : 100;
            if (pct != lastPct) {
                lastPct = pct;
                send(Obj{{"progress", pct}, {"processed", double(doneBytes)}, {"total", double(totalProgress)}});
            }
        };
        auto copyFile = [&](const Str &path, qint64 size, quint64 lba) {
            seekBlock(lba);
            QFile in(path);
            check(in.open(QIODevice::ReadOnly), "changed");
            check(in.size() == size, "changed");
            while (!in.atEnd()) {
                const QByteArray chunk = in.read(262144);
                check(!chunk.isEmpty(), "changed");
                sink.bytes(chunk);
                doneBytes += chunk.size();
                report();
            }
            check(in.size() == size, "changed");
            in.close();
            sink.padToSector();
        };
        for (Node *f : files) copyFile(f->path, f->size, f->fileLba);
        if (wantBoot) copyFile(opts.bootPath, bootSize, bootLba);
        if (wantUdf) putBlock(totalBlocks - 1, udfMakeAnchor(quint32(totalBlocks - 1)));
        check(sink.written == qint64(totalBlocks) * qint64(kBlock), "verify");
        check(sink.file.flush(), "io");
        sink.file.close();
        verifyInputs();
        delete root;
        return st.skipped;
    } catch (...) {
        delete root;
        throw;
    }
}
