// Included by native.cpp inside fs7 after archive_update.inc.
// Ordinary TAR changes are prepared on a private uncompressed copy, edited
// only through the internal changeArchive path, recompressed and verified
// before the single outer commit replaces the original.
static quint64 tarField(const char *p, int n, bool *ok) {
    *ok = false;
    if (n <= 0)
        return 0;
    const auto *u = reinterpret_cast<const unsigned char *>(p);
    if (u[0] & 0x80) { // GNU base-256 for very large sizes.
        quint64 v = u[0] & 0x7f;
        for (int i = 1; i < n; ++i) {
            if (v > (~quint64(0) >> 8))
                return 0;
            v = (v << 8) | u[i];
        }
        *ok = true;
        return v;
    }
    int i = 0;
    while (i < n && (p[i] == ' ' || p[i] == '\0'))
        ++i;
    quint64 v = 0;
    bool any = false;
    for (; i < n; ++i) {
        const char c = p[i];
        if (c == '\0' || c == ' ')
            break;
        if (c < '0' || c > '7')
            return 0;
        if (v > (~quint64(0) - 7) / 8)
            return 0;
        v = v * 8 + quint64(c - '0');
        any = true;
    }
    *ok = any;
    return v;
}

static bool tarHeaderSum(const QByteArray &h) {
    bool ok = false;
    const quint64 stored = tarField(h.constData() + 148, 8, &ok);
    if (!ok)
        return false;
    quint64 sum = 0;
    for (int i = 0; i < 512; ++i) {
        const char c = (i >= 148 && i < 156) ? ' ' : h.at(i);
        sum += static_cast<unsigned char>(c);
    }
    return sum == stored;
}

static qint64 tarPax(const QByteArray &payload) {
    qint64 size = -1;
    int start = 0;
    while (start < payload.size()) {
        const int nl = payload.indexOf('\n', start);
        const int end = nl < 0 ? payload.size() : nl;
        const int space = payload.indexOf(' ', start);
        if (space > start && space < end) {
            QByteArray key = payload.mid(space + 1, end - space - 1);
            const int eq = key.indexOf('=');
            if (eq > 0) {
                const QByteArray value = key.mid(eq + 1).trimmed();
                key.truncate(eq);
                check(!key.startsWith("GNU.sparse.") && !key.startsWith("SCHILY.sparse.") &&
                          key != "GNU.sparse.map" && key != "SCHILY.realsize",
                      "readonly");
                if (key == "size") {
                    bool ok = false;
                    const qint64 v = value.toLongLong(&ok);
                    check(ok && v >= 0 && v <= maxBytes, "limit");
                    size = v;
                }
            }
        }
        if (nl < 0)
            break;
        start = nl + 1;
    }
    return size;
}

// Independent structural check: header checksums, sizes, no links or sparse
// variants, bounded padding. It never allocates member data.
static void tarScan(const Str &path) {
    QFile f(path);
    check(f.open(QIODevice::ReadOnly), "backend");
    const qint64 size = f.size();
    check(size > 0 && size <= maxBytes, "limit");
    QByteArray head(512, '\0');
    qint64 pos = 0, paxSize = -1;
    int entries = 0, records = 0, zeros = 0;
    bool ended = false;
    while (pos + 512 <= size) {
        check(f.seek(pos), "backend");
        check(f.read(head.data(), 512) == 512, "backend");
        bool blank = true;
        for (char c : head)
            if (c) {
                blank = false;
                break;
            }
        if (blank) {
            pos += 512;
            if (++zeros == 2) {
                ended = true;
                break;
            }
            continue;
        }
        zeros = 0;
        check(tarHeaderSum(head), "backend");
        bool ok = false;
        const quint64 length = tarField(head.constData() + 124, 12, &ok);
        check(ok && length <= quint64(maxBytes), "limit");
        const char flag = head.at(156);
        check(flag != 'S' && flag != '1' && flag != '2' && flag != '3' && flag != '4' && flag != '6',
              "readonly");
        check(flag == '\0' || flag == '0' || flag == '5' || flag == '7' || flag == 'x' ||
                  flag == 'X' || flag == 'g' || flag == 'L' || flag == 'K',
              "readonly");
        check(++records <= 200000, "limit");
        if (flag != 'x' && flag != 'X' && flag != 'g' && flag != 'L' && flag != 'K')
            check(++entries <= 50000, "limit");
        const qint64 data = pos + 512;
        qint64 dataLength = qint64(length);
        if (flag != 'x' && flag != 'X' && flag != 'g' && flag != 'L' && flag != 'K' && paxSize >= 0)
            dataLength = paxSize;
        check(dataLength <= size - data, "backend");
        if (flag == 'x' || flag == 'X' || flag == 'g') {
            check(length <= 1048576, "limit");
            QByteArray payload;
            payload.resize(int(length));
            if (length)
                check(f.read(payload.data(), qint64(length)) == qint64(length), "backend");
            const qint64 paxOverride = tarPax(payload);
            if ((flag == 'x' || flag == 'X') && paxOverride >= 0)
                paxSize = paxOverride;
        } else if (flag == 'L' || flag == 'K')
            check(length <= 65536, "limit");
        else
            paxSize = -1;
        const quint64 padded = (quint64(dataLength) + 511) & ~quint64(511);
        check(padded <= quint64(size - data), "backend");
        pos = data + qint64(padded);
    }
    check(ended, "backend");
    QByteArray rest(262144, '\0');
    while (pos < size) {
        const qint64 n = qMin<qint64>(rest.size(), size - pos);
        check(f.seek(pos) && f.read(rest.data(), n) == n, "backend");
        for (qint64 i = 0; i < n; ++i)
            check(rest.at(int(i)) == '\0', "backend");
        pos += n;
    }
}

static void tarInflate(const Str &codec, const Str &src, const Str &dst, qint64 cap) {
    QFile out(dst);
    check(out.open(QIODevice::NewOnly | QIODevice::WriteOnly), "io");
    QProcess p;
    p.setStandardErrorFile(QProcess::nullDevice());
    p.start(engine(), List{"x", "-so", "-t" + codec, "--", src});
    check(p.waitForStarted(), "backend");
    qint64 total = 0, since = 0;
    try {
        for (;;) {
            p.waitForReadyRead(80);
            for (;;) {
                check(!stopped, "cancel");
                auto bytes = p.read(262144);
                if (bytes.isEmpty())
                    break;
                check(bytes.size() <= cap - total, "limit");
                total += bytes.size();
                since += bytes.size();
                check(out.write(bytes) == bytes.size(), "io");
                if (since >= (256LL << 20)) {
                    since = 0;
                    ensureSpace(dst, 64LL << 20);
                }
            }
            if (p.state() == QProcess::NotRunning)
                break;
            check(!stopped, "cancel");
        }
        check(p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0, "backend");
        check(out.flush(), "io");
    } catch (...) {
        p.kill();
        p.waitForFinished();
        throw;
    }
}

static void tarDeflate(const Str &codec, const Str &tar, const Str &out) {
    const qint64 n = QFileInfo(tar).size();
    check(n > 0 && n <= maxBytes, "limit");
    ensureSpace(QFileInfo(out).absolutePath(), n + n / 64 + 65536);
    run(List{"a", "-t" + codec, "-mx=6", "-mmt=2", "-bso0", "-bsp1", "--", out, tar}, {}, {}, n);
    const QFileInfo info(out);
    check(info.isFile() && info.size() > 0 && info.size() <= maxBytes, "limit");
}

static void tarVerify(const Str &codec, const Str &packed, const Str &tar, qint64 cap) {
    QFile ref(tar);
    check(ref.open(QIODevice::ReadOnly), "io");
    QProcess p;
    p.setStandardErrorFile(QProcess::nullDevice());
    p.start(engine(), List{"x", "-so", "-t" + codec, "--", packed});
    check(p.waitForStarted(), "backend");
    qint64 total = 0;
    try {
        for (;;) {
            p.waitForReadyRead(80);
            for (;;) {
                check(!stopped, "cancel");
                auto bytes = p.read(262144);
                if (bytes.isEmpty())
                    break;
                check(bytes.size() <= cap - total, "limit");
                total += bytes.size();
                const auto expect = ref.read(bytes.size());
                check(expect.size() == bytes.size() && expect == bytes, "verify");
            }
            if (p.state() == QProcess::NotRunning)
                break;
            check(!stopped, "cancel");
        }
        check(p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0, "backend");
        check(ref.atEnd() && ref.pos() == ref.size(), "verify");
    } catch (...) {
        p.kill();
        p.waitForFinished();
        throw;
    }
}

Obj changeTar(const Str &file, const Obj &r) {
    check(r["op"].toString() == "update" && !r.contains("internal") &&
              !r.contains("child") && !r.contains("replacement"),
          "format");
    check(!r["outer"].toBool() && r["chain"].toArray().isEmpty(), "readonly");
    check(r["password"].toString().isEmpty() && !r["protected"].toBool() &&
              !r.contains("newPassword"),
          "readonly");
    check(List{"rename", "delete", "add", "mkdir", "create", "edit"}.contains(r["action"].toString()),
          "format");
    const List sources = strings(r["sources"]);
    if (r["action"].toString() == "add") {
        check(!sources.isEmpty() && sources.size() <= 4096, "limit");
        for (auto src : sources) {
            check(!src.contains(QChar(0)) && QFileInfo(src).isAbsolute(), "path");
            SezStat item {};
            check(!::sez_lstat(src.toUtf8(), &item) &&
                      (S_ISREG(item.st_mode) || S_ISDIR(item.st_mode)),
                  "special");
            const Str real = QFileInfo(src).canonicalFilePath();
            check(!real.isEmpty() && real != file && !file.startsWith(real + "/") && real != "/",
                  "special");
        }
    }
    const Str lower = file.toLower();
    Str codec;
    if (lower.endsWith(".tar")) {
    } else if (lower.endsWith(".tar.gz"))
        codec = "gzip";
    else if (lower.endsWith(".tar.xz"))
        codec = "xz";
    else
        check(false, "format");
    const QFileInfo original(file);
    check(original.isAbsolute() && original.canonicalFilePath() == file && remember(file), "readonly");
    check(!r["revision"].toString().isEmpty() && revision(file) == r["revision"].toString(), "changed");
    SezStat st {};
    check(!::sez_lstat(file.toUtf8(), &st) && S_ISREG(st.st_mode) && st.st_nlink == 1 &&
              st.st_uid == sez_geteuid() && !(st.st_mode & 07000) && st.st_size > 0 &&
              st.st_size <= maxBytes,
          "readonly");
    QFile lock;
    const int fd = ::sez_open(file.toUtf8(), O_RDWR | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    check(fd >= 0 && lock.open(fd, QIODevice::ReadWrite, QFileDevice::AutoCloseHandle), "readonly");
    check(!sez_flock(fd, LOCK_EX | LOCK_NB), "changed");
    verifyInputs();
    QByteArray attrs(65536, 0);
    // POSIX xattr/ACL inspection is not applied on Windows: sez_flistxattr() reports
    // no attributes there, so the loop below stays empty and the Linux path is unchanged.
    auto n = sez_flistxattr(fd, attrs.data(), attrs.size());
    check(n >= 0, "readonly");
    for (auto key : attrs.left(int(n)).split('\0'))
        check(key.isEmpty() || key == "security.selinux", "readonly");
    const auto magic = lock.peek(6);
    if (codec == "gzip")
        check(magic.startsWith(QByteArray::fromHex("1f8b")), "readonly");
    else if (codec == "xz")
        check(magic.startsWith(QByteArray::fromHex("fd377a585a00")), "readonly");
    const Str parent = updateParent(file, r);
    MarkedDir tmp(parent + "/.7zip-change-XXXXXX");
    check(tmp.isValid(), "readonly");
    for (auto src : sources) {
        const Str real = QFileInfo(src).canonicalFilePath();
        check(!real.isEmpty() && real != tmp.path() && !real.startsWith(tmp.path() + "/"),
              "special");
        if (r.contains("workspace")) {
            const Str ws = r["workspace"].toString();
            check(!ws.isEmpty() && real != ws && !real.startsWith(ws + "/"), "special");
        }
    }
    const Str work = tmp.path() + "/work.tar", source = tmp.path() + "/source";
    ensureSpace(tmp.path(), st.st_size * 2);
    {
        QFile dst(source);
        check(dst.open(QIODevice::NewOnly | QIODevice::WriteOnly), "io");
        qint64 left = st.st_size;
        pump(lock, dst, left);
        check(left == 0 && dst.flush(), "changed");
    }
    if (codec.isEmpty())
        check(!::sez_rename(source.toUtf8(), work.toUtf8()), "io");
    else {
        const qint64 available=QStorageInfo(tmp.path()).bytesAvailable()-(64LL<<20);
        check(available>0,"limit");
        tarInflate(codec,source,work,qMin(maxBytes,available));
        QFile::remove(source);
    }
    verifyInputs();
    check(QFileInfo(work).size() >= 1024 && QFileInfo(work).size() <= maxBytes, "limit");
    tarScan(work);
    {
        Archive listed;
        listed.open(work, {}, 50000, true);
        for (const auto &e : listed.entries)
            check(!e.link && !e.encrypted && e.size >= 0, "readonly");
    }
    Obj inner = r;
    inner.remove("workspace");
    inner["revision"] = revision(work);
    changeArchive(work, inner, true);
    check(QFileInfo(work).isFile(), "backend");
    check(QFileInfo(work).size() >= 1024 && QFileInfo(work).size() <= maxBytes, "limit");
    tarScan(work);
    Str candidate = work;
    if (!codec.isEmpty()) {
        candidate = tmp.path() + "/result.tar." + codec;
        tarDeflate(codec, work, candidate);
        tarVerify(codec, candidate, work, maxBytes);
    }
    QFile result(candidate);
    check(result.open(QIODevice::ReadWrite), "io");
    check(!sez_fchown(result.handle(), st.st_uid, st.st_gid) &&
              !sez_fchmod(result.handle(), st.st_mode & 0777) && !sez_fsync(result.handle()),
          "io");
    result.close();
    Archive edited;
    edited.open(work, {}, 50000, true);
    const Arr items = archiveItems(edited);
    const Obj summary = archiveSummary(edited, QFileInfo(candidate).size(), 1);
    const auto checkedCopy=revision(candidate);
    send({{"ready", true}});
    check(receive()["commit"].toBool(), "cancel");
    verifyInputs();
    check(inputs.value(file).matches(file), "changed");
    check(revision(file)==r["revision"].toString() && revision(candidate)==checkedCopy,"changed");
#ifdef _WIN32
    // Windows cannot rename over a file that still has an open handle.
    lock.close();
    edited.close();
#endif
    check(!::sez_rename(candidate.toUtf8(), file.toUtf8()), "io");
    const int pfd = ::sez_open(original.absolutePath().toUtf8(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (pfd >= 0) {
        sez_fsync(pfd);
        sez_close(pfd);
    }
    return {{"items", items}, {"revision", revision(file)}, {"summary", summary}};
}