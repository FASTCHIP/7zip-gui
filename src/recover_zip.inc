// Included by native.cpp inside namespace fs7, after archive_update.inc.
//
// Lane B: rebuild a ZIP32 central directory that was lost, damaged or
// truncated. Only the contiguous local records starting at offset zero are
// trusted; member payload is never scanned for signatures, so no decision here
// depends on compressed data. The source is opened read-only and never
// written. The replacement is built in a private sibling directory, re-read by
// the bundled engine (entry set, sizes and CRC-32 of every member) and
// published with a no-replace rename only after an explicit commit.
//
// Accepted: ZIP32 or ZIP64 local records, stored or deflate, sizes and CRC-32 in
// the local header or in its zip64 extra field (0x0001) with the 32-bit
// sentinel; that field is parsed strictly. Member names are ASCII or UTF-8 with
// the UTF-8 flag. A copy of a source that used zip64 sizes keeps a zip64
// directory: the sizes travel in the extra field and an EOCD64 record with its
// locator follows the central directory. A member whose size or packed size does
// not fit its 32-bit slot is written with zip64 sizes, and a member placed past
// 4 GiB-1 carries a zip64 directory offset, so a large source is recovered, not
// refused. Refused: encryption, data descriptors, other methods, unsafe,
// duplicated or legacy-coded names, an archive whose central directory still
// parses (ZIP32 or ZIP64 tail), and anything that does not start with a local
// record at byte zero.
//
// Limits: <= 50000 records, <= 16 GiB declared and packed payload, <= 16 GiB of
// output, free space checked first. Only the zip64 size and offset fields are
// regenerated; other member extra fields are not carried over, the DOS timestamp
// is kept.

struct ZipRecord {
    Str name;          // legal path without the trailing slash
    QByteArray raw;    // name bytes exactly as stored, so the UTF-8 flag stays honest
    bool folder = false, zip64 = false;
    quint16 flags = 0, method = 0, time = 0, date = 0;
    quint32 crc = 0;
    qint64 packed = 0, size = 0, data = 0;
};

static quint16 zipWord(const char *p) {
    return quint16(quint8(p[0])) | (quint16(quint8(p[1])) << 8);
}
static quint32 zipDword(const char *p) {
    return quint32(quint8(p[0])) | (quint32(quint8(p[1])) << 8) | (quint32(quint8(p[2])) << 16) |
           (quint32(quint8(p[3])) << 24);
}
static quint64 zipQword(const char *p) {
    return quint64(zipDword(p)) | (quint64(zipDword(p + 4)) << 32);
}
static void zipPutWord(QByteArray &b, int at, quint16 v) {
    b[at] = char(v & 0xFF);
    b[at + 1] = char(v >> 8);
}
static void zipPutDword(QByteArray &b, int at, quint32 v) {
    for (int i = 0; i < 4; ++i)
        b[at + i] = char((v >> (8 * i)) & 0xFF);
}
static void zipPutQword(QByteArray &b, int at, quint64 v) {
    zipPutDword(b, at, quint32(v & 0xFFFFFFFFu));
    zipPutDword(b, at + 4, quint32(v >> 32));
}
// A member whose source declared zip64 sizes keeps them in a 16-byte extra field
// while both 32-bit slots hold the sentinel. Values stay in format order:
// uncompressed size, then compressed size.
static QByteArray zip64Extra(const ZipRecord &item) {
    QByteArray extra;
    if (!item.zip64)
        return extra;
    extra.resize(20);
    zipPutWord(extra, 0, 0x0001);
    zipPutWord(extra, 2, 16);
    zipPutQword(extra, 4, quint64(item.size));
    zipPutQword(extra, 12, quint64(item.packed));
    return extra;
}
// The central entry carries the same field, and when the member starts past
// 4 GiB-1 its offset joins the same 0x0001 field after the sizes: exactly one
// such field per extra area, values only for the slots that hold a sentinel.
static QByteArray zipCentralExtra(const ZipRecord &item, qint64 at) {
    const bool wide = item.zip64 || at >= 0xFFFFFFFFLL;
    QByteArray extra;
    if (!wide)
        return extra;
    QByteArray body;
    if (item.zip64) {
        body.resize(16);
        zipPutQword(body, 0, quint64(item.size));
        zipPutQword(body, 8, quint64(item.packed));
    }
    if (at >= 0xFFFFFFFFLL) {
        const int base = body.size();
        body.resize(base + 8);
        zipPutQword(body, base, quint64(at));
    }
    extra.resize(4);
    zipPutWord(extra, 0, 0x0001);
    zipPutWord(extra, 2, quint16(body.size()));
    return extra + body;
}
// Independent CRC-32 for stored members: the engine checks the rest.
static quint32 zipCrc(quint32 crc, const char *data, int size) {
    static quint32 table[256];
    static bool ready = false;
    if (!ready) {
        for (quint32 i = 0; i < 256; ++i) {
            quint32 c = i;
            for (int k = 0; k < 8; ++k)
                c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        ready = true;
    }
    for (int i = 0; i < size; ++i)
        crc = table[(crc ^ quint8(data[i])) & 0xFF] ^ (crc >> 8);
    return crc;
}
static QByteArray zipRead(QFile &in, qint64 at, qint64 n) {
    check(n >= 0 && n <= (1 << 20), "limit");
    check(in.seek(at), "changed");
    const QByteArray bytes = in.read(n);
    check(bytes.size() == n, "truncated");
    return bytes;
}
// A zip64 archive stores the sizes that do not fit 32 bits in the 0x0001 extra
// field and puts the sentinel in the fixed slots. The values appear in format
// order: uncompressed size, then compressed size. The field must be exact: a
// missing, duplicated, short or padded field is a broken layout, never a guess.
static bool zip64Sizes(const QByteArray &extra, bool wantSize, bool wantPacked, qint64 &size,
                       qint64 &packed) {
    int pos = 0;
    bool found = false;
    while (pos + 4 <= extra.size()) {
        const quint16 id = zipWord(extra.constData() + pos),
                      len = zipWord(extra.constData() + pos + 2);
        pos += 4;
        if (pos + int(len) > extra.size())
            return false;
        if (id == 0x0001) {
            if (found || int(len) != (wantSize ? 8 : 0) + (wantPacked ? 8 : 0))
                return false;
            found = true;
            int at = pos;
            if (wantSize) {
                size = qint64(zipQword(extra.constData() + at));
                at += 8;
            }
            if (wantPacked) {
                packed = qint64(zipQword(extra.constData() + at));
                at += 8;
            }
        }
        pos += len;
    }
    return found;
}
// A central directory that parses, names every record in order and ends with a
// consistent EOCD means the archive is intact and needs no recovery.
static bool zipCentralValid(QFile &in, qint64 at, qint64 length, const QVector<ZipRecord> &records) {
    qint64 pos = at;
    int seen = 0;
    while (pos + 46 <= length && zipDword(zipRead(in, pos, 4).constData()) == 0x02014b50u) {
        const QByteArray head = zipRead(in, pos, 46);
        const int name = zipWord(head.constData() + 28), extra = zipWord(head.constData() + 30),
                  comment = zipWord(head.constData() + 32);
        if (pos + 46 + name + extra + comment > length)
            return false;
        if (seen >= records.size() || zipRead(in, pos + 46, name) != records.at(seen).raw)
            return false;
        pos += 46 + name + extra + comment;
        ++seen;
    }
    if (pos + 22 > length)
        return false;
    if (zipDword(zipRead(in, pos, 4).constData()) == 0x06064b50u) {
        // Intact ZIP64 tail: EOCD64 record, locator, then the classic EOCD.
        if (pos + 56 > length)
            return false;
        const QByteArray big = zipRead(in, pos, 56);
        const qint64 recordSize = qint64(zipQword(big.constData() + 4));
        const qint64 tail = pos + 12 + recordSize;
        if (recordSize < 44 || tail + 20 + 22 > length ||
            zipDword(zipRead(in, tail, 4).constData()) != 0x07064b50u ||
            zipDword(zipRead(in, tail + 20, 4).constData()) != 0x06054b50u)
            return false;
        const QByteArray end = zipRead(in, tail + 20, 22);
        return zipQword(big.constData() + 24) == quint64(records.size()) &&
               zipQword(big.constData() + 32) == quint64(records.size()) &&
               tail + 20 + 22 + zipWord(end.constData() + 20) == length;
    }
    if (zipDword(zipRead(in, pos, 4).constData()) != 0x06054b50u)
        return false;
    const QByteArray end = zipRead(in, pos, 22);
    return seen == records.size() && zipWord(end.constData() + 10) == records.size() &&
           pos + 22 + zipWord(end.constData() + 20) == length;
}

Obj recoverZip(const Str &file, const Obj &r) {
    const QFileInfo source(file);
    check(source.isAbsolute() && source.canonicalFilePath() == file && source.isFile() &&
              !source.isSymLink() && remember(file),
          "path");
    const auto st = inputs.value(file).value;
    check(st.st_nlink == 1 && st.st_uid == sez_geteuid() && !(st.st_mode & 07000) && st.st_size > 0 &&
              st.st_size <= maxBytes,
          "readonly");
    const Str name = r["name"].toString();
    leaf(name);
    check(name.toUtf8().size()<=255 && !name.contains('\\') && name.toLower().endsWith(".zip"), "path");
    const QFileInfo dest(r["dest"].toString());
    check(dest.isAbsolute() && dest.isDir() && !dest.isSymLink(), "path");
    const Str folder = dest.canonicalFilePath(), target = folder + "/" + name;
    check(!folder.isEmpty() && folder != "/", "path");
    check(target != file && !exists(target), "occupied");
    SezStat destination{};
    check(!::sez_stat(folder.toUtf8(),&destination) && S_ISDIR(destination.st_mode),"path");
    const int fd = ::sez_open(file.toUtf8(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    check(fd >= 0, "readonly");
    QFile in;
    check(in.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle), "readonly");
    check(!sez_flock(fd, LOCK_SH | LOCK_NB), "changed");
    verifyInputs();
    check(in.peek(4) == QByteArray("PK\003\004", 4), "format");

    const qint64 length = st.st_size;
    QVector<ZipRecord> records;
    Manifest expected;
    QMap<Str, qint64> sizes;
    QSet<Str> names, declared;
    const QByteArray fileMark("file");
    qint64 offset = 0, payload = 0, packed = 0, chars = 0;
    while (offset < length) {
        check(offset + 4 <= length, "truncated");
        if (zipDword(zipRead(in, offset, 4).constData()) != 0x04034b50u)
            break;
        check(offset + 30 <= length, "truncated");
        const QByteArray head = zipRead(in, offset, 30);
        const quint16 flags = zipWord(head.constData() + 6), method = zipWord(head.constData() + 8),
                      time = zipWord(head.constData() + 10), date = zipWord(head.constData() + 12);
        const quint32 crc = zipDword(head.constData() + 14);
        const quint32 csizeRaw = zipDword(head.constData() + 18),
                      usizeRaw = zipDword(head.constData() + 22);
        const int nlen = zipWord(head.constData() + 26), xlen = zipWord(head.constData() + 28);
        check(nlen > 0 && nlen <= 4096 && xlen <= 4096, "path");
        check(nlen + xlen <= length - offset - 30, "truncated");
        // Unsupported layouts are refused, never guessed.
        check((flags & ~0x0806) == 0, "format"); // encryption, descriptor, patched, masked
        check(method == 0 || method == 8, "format");
        qint64 csize = csizeRaw, usize = usizeRaw;
        if (csizeRaw == 0xFFFFFFFFu || usizeRaw == 0xFFFFFFFFu) {
            const QByteArray extra = xlen ? zipRead(in, offset + 30 + nlen, xlen) : QByteArray();
            check(zip64Sizes(extra, usizeRaw == 0xFFFFFFFFu, csizeRaw == 0xFFFFFFFFu, usize, csize),
                  "format");
        }
        check(csize >= 0 && usize >= 0 && csize <= length - offset - 30 - nlen - xlen, "truncated");
        const QByteArray raw = zipRead(in, offset + 30, nlen);
        Str member;
        if (flags & 0x800) {
            member = Str::fromUtf8(raw);
            check(!member.isEmpty() && member.toUtf8() == raw, "path");
        } else {
            for (const char c : raw)
                check(uchar(c) < 0x80, "path"); // legacy code pages are ambiguous
            member = Str::fromLatin1(raw);
        }
        const bool folderMember = member.endsWith('/');
        if (folderMember)
            member.chop(1);
        legalMember(member);
        check(!(member.size()>=2 && member[0].isLetter() && member[1]==':'),"path");
        for (const auto c : member)
            check(c.unicode() >= 0x20 && c.unicode() != 0x7f, "path");
        if(folderMember)check(crc==0 && usize==0 && (method==0 ? csize==0 : csize==2),"format");
        if(method==8)check(csize>=2,"format");
        if(usize==0)check(crc==0,"verify");
        check(!names.contains(member), "path");
        names.insert(member);
        chars += member.size();
        check(chars <= 4000000, "limit");
        check(usize <= maxBytes - payload && csize <= maxBytes - packed, "limit");
        check(records.size() < 50000, "limit");
        payload += usize;
        packed += csize;
        reserveNode(expected, member, folderMember ? directoryMark : fileMark, folderMember);
        sizes.insert(member, usize);
        if (folderMember)
            declared.insert(member);
        ZipRecord item;
        item.name = member;
        item.raw = raw;
        item.folder = folderMember;
        item.flags = flags & 0x0806;
        item.method = method;
        item.time = time;
        item.date = date;
        item.crc = crc;
        item.packed = csize;
        item.size = usize;
        item.zip64 = csizeRaw == 0xFFFFFFFFu || usizeRaw == 0xFFFFFFFFu;
        item.data = offset + 30 + nlen + xlen;
        records.append(item);
        offset += 30 + nlen + xlen + qint64(csize);
    }
    check(!records.isEmpty(), "format");
    if (offset < length && offset + 4 <= length) {
        // A broken local header could hide later entries. Never silently
        // return a partial archive or search the payload for another header.
        check(zipDword(zipRead(in,offset,4).constData())==0x02014b50u,"truncated");
        check(!zipCentralValid(in,offset,length,records),"format");
    }
    // Lay out the copy before writing anything. A member whose size or packed
    // size no longer fits its 32-bit slot is written with zip64 sizes in both its
    // own header and its directory entry; a member that starts past 4 GiB-1 needs
    // its offset in the directory extra field. All of it is 64-bit arithmetic with
    // an explicit ceiling, so a large source is recovered instead of refused.
    QVector<qint64> placed;
    placed.reserve(records.size());
    qint64 placedAt = 0, directorySize = 0;
    for (auto &item : records) {
        check(item.method != 0 || item.packed == item.size, "verify");
        item.zip64 = item.zip64 || item.packed >= 0xFFFFFFFFLL || item.size >= 0xFFFFFFFFLL;
        const qint64 localExtra = item.zip64 ? 20 : 0;
        const qint64 centralExtra = qint64(zipCentralExtra(item, placedAt).size());
        placed.append(placedAt);
        placedAt += 30 + qint64(item.raw.size()) + localExtra + item.packed;
        check(placedAt > 0 && placedAt <= maxBytes, "limit");
        directorySize += 46 + qint64(item.raw.size()) + centralExtra;
    }
    bool zip64 = placedAt >= 0xFFFFFFFFLL || directorySize >= 0xFFFFFFFFLL ||
                 records.size() >= 0xFFFF;
    for (const auto &item : records)
        zip64 = zip64 || item.zip64;
    const qint64 outSize = placedAt + directorySize + 22 + (zip64 ? 76 : 0);
    check(outSize > 0 && outSize <= maxBytes, "limit");
    ensureSpace(folder, outSize);

    MarkedDir tmp(folder + "/.7zip-recover-XXXXXX");
    check(tmp.isValid(), "readonly");
    const Str copy = tmp.filePath("recovered.zip");
    QFile out(copy);
    check(out.open(QIODevice::NewOnly | QIODevice::WriteOnly), "readonly");
    QByteArray directory;
    Meter meter{outSize};
    for (int i = 0; i < records.size(); ++i) {
        const auto &item = records.at(i);
        const qint64 start = placed.at(i);
        check(out.pos() == start, "io");
        const QByteArray extra = zip64Extra(item);
        const QByteArray central = zipCentralExtra(item, start);
        QByteArray head(30, '\0');
        zipPutDword(head, 0, 0x04034b50u);
        zipPutWord(head, 4, zip64 ? 45 : 20);
        zipPutWord(head, 6, item.flags);
        zipPutWord(head, 8, item.method);
        zipPutWord(head, 10, item.time);
        zipPutWord(head, 12, item.date);
        zipPutDword(head, 14, item.crc);
        zipPutDword(head, 18, item.zip64 ? 0xFFFFFFFFu : quint32(item.packed));
        zipPutDword(head, 22, item.zip64 ? 0xFFFFFFFFu : quint32(item.size));
        zipPutWord(head, 26, quint16(item.raw.size()));
        zipPutWord(head, 28, quint16(extra.size()));
        check(out.write(head) == head.size() && out.write(item.raw) == item.raw.size() &&
                  out.write(extra) == extra.size(),
              "io");
        check(in.seek(item.data), "changed");
        qint64 left = item.packed;
        quint32 crcState = 0xFFFFFFFFu;
        while (left > 0) {
            const QByteArray bytes = in.read(qMin<qint64>(left, 262144));
            check(!bytes.isEmpty(), "changed");
            check(out.write(bytes) == bytes.size(), "io");
            if (item.method == 0)
                crcState = zipCrc(crcState, bytes.constData(), bytes.size());
            left -= bytes.size();
            meter.update(out.pos());
        }
        if (!item.folder && item.method == 0)
            check((crcState ^ 0xFFFFFFFFu) == item.crc, "verify");
        QByteArray entry(46, '\0');
        zipPutDword(entry, 0, 0x02014b50u);
        zipPutWord(entry, 4, zip64 ? 45 : 0x0014);
        zipPutWord(entry, 6, zip64 ? 45 : 20);
        zipPutWord(entry, 8, item.flags);
        zipPutWord(entry, 10, item.method);
        zipPutWord(entry, 12, item.time);
        zipPutWord(entry, 14, item.date);
        zipPutDword(entry, 16, item.crc);
        zipPutDword(entry, 20, item.zip64 ? 0xFFFFFFFFu : quint32(item.packed));
        zipPutDword(entry, 24, item.zip64 ? 0xFFFFFFFFu : quint32(item.size));
        zipPutWord(entry, 28, quint16(item.raw.size()));
        zipPutWord(entry, 30, quint16(central.size()));
        zipPutDword(entry, 38, item.folder ? 0x10u : 0u);
        zipPutDword(entry, 42, start >= 0xFFFFFFFFLL ? 0xFFFFFFFFu : quint32(start));
        directory += entry;
        directory += item.raw;
        directory += central;
    }
    check(directory.size() == directorySize, "io");
    const qint64 directoryAt = out.pos();
    check(out.write(directory) == directory.size(), "io");
    const qint64 directoryEnd = out.pos();
    QByteArray end(22, '\0');
    zipPutDword(end, 0, 0x06054b50u);
    zipPutWord(end, 8, quint16(records.size()));
    zipPutWord(end, 10, quint16(records.size()));
    zipPutDword(end, 12, quint32(directory.size()));
    zipPutDword(end, 16, quint32(directoryAt));
    if (zip64) {
        // EOCD64 record, its locator, then the classic end record whose counts and
        // offsets are the 16/32-bit sentinels. The record length counts the bytes
        // that follow its own size field.
        QByteArray big(56, '\0');
        zipPutDword(big, 0, 0x06064b50u);
        zipPutQword(big, 4, 44);
        zipPutWord(big, 12, 45);
        zipPutWord(big, 14, 45);
        zipPutQword(big, 24, quint64(records.size()));
        zipPutQword(big, 32, quint64(records.size()));
        zipPutQword(big, 40, quint64(directory.size()));
        zipPutQword(big, 48, quint64(directoryAt));
        QByteArray locator(20, '\0');
        zipPutDword(locator, 0, 0x07064b50u);
        zipPutQword(locator, 8, quint64(directoryEnd));
        zipPutDword(locator, 16, 1);
        check(out.write(big) == big.size() && out.write(locator) == locator.size(), "io");
        zipPutWord(end, 8, 0xFFFFu);
        zipPutWord(end, 10, 0xFFFFu);
        zipPutDword(end, 12, 0xFFFFFFFFu);
        zipPutDword(end, 16, 0xFFFFFFFFu);
    }
    check(out.write(end) == end.size() && out.pos() == outSize, "io");
    check(out.flush(), "io");

    // Independent expectation from the source bytes, then the engine's own
    // reading of the replacement: names, folders, sizes and CRC-32.
    {
        Archive verify;
        verify.open(copy, {}, 50000);
        check(verify.entries.size() == records.size(), "verify");
        const Manifest actual = inventory(verify);
        check(actual.size() == expected.size(), "verify");
        for (auto it = expected.cbegin(); it != expected.cend(); ++it) {
            check(actual.contains(it.key()), "verify");
            check((actual.value(it.key()) == directoryMark) == (it.value() == directoryMark),
                  "verify");
        }
        for (int i = 0; i < records.size(); ++i)
            check(verify.entries.at(i).path == records.at(i).name, "verify");
        for (const auto &e : verify.entries) {
            const auto listed = sizes.constFind(e.path);
            check(listed != sizes.cend() && *listed == e.size, "verify");
            check(e.folder == declared.contains(e.path), "verify");
        }
    }
    check(!sez_fchmod(out.handle(),0600) && !sez_fsync(out.handle()), "io");
    out.close();
    const auto checkedCopy=revision(copy);
    send({{"ready", true}});
    check(receive()["commit"].toBool(), "cancel");
    verifyInputs();
    check(inputs.value(file).matches(file), "changed");
    const QFileInfo again(folder);
    SezStat current{};
    check(again.isDir() && !again.isSymLink() && again.canonicalFilePath()==folder &&
          !::sez_stat(folder.toUtf8(),&current) && current.st_ino==destination.st_ino && current.st_dev==destination.st_dev &&
          revision(copy)==checkedCopy,"changed");
    check(!exists(target), "occupied");
    check(!::sez_renameat2(AT_FDCWD, copy.toUtf8(), AT_FDCWD, target.toUtf8(), RENAME_NOREPLACE),
          "occupied");
    const int parent = ::sez_open(folder.toUtf8(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (parent >= 0) {
        sez_fsync(parent);
        sez_close(parent);
    }
    return {{"recovered", records.size()}, {"output", target}};
}