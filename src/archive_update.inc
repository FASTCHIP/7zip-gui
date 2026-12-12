// Included by native.cpp inside fs7. All changes happen on a private sibling copy.
Arr archiveItems(const Archive &archive) {
    Arr list;
    for (const auto &e : archive.entries)
        list.append(
            Obj{{"path", e.path},
                {"size", qMax(0LL, e.size)},
                {"folder", e.folder},
                {"encrypted", e.encrypted},
                {"modified",
                 e.mtime ? QDateTime::fromSecsSinceEpoch(e.mtime).toString("yyyy-MM-dd HH:mm:ss") : Str()}});
    return list;
}

Obj archiveSummary(const Archive &archive,qint64 packed,int volumes) {
    int files=0,folders=0,encrypted=0;
    qint64 total=0;
    for(const auto &e:archive.entries){
        if(e.folder){++folders;continue;}
        ++files;
        if(e.encrypted)++encrypted;
        if(e.size<0 || total<0 || total>INT64_MAX-e.size)total=-1;
        else total+=e.size;
    }
    auto methods=archive.methods.values();methods.sort();
    return {{"format",archive.format},{"methods",Arr::fromStringList(methods)},
            {"files",files},{"folders",folders},{"encrypted",encrypted},{"size",total},
            {"packed",packed},{"volumes",volumes}};
}

Str revision(const Str &file) {
    struct stat s {};
    check(!lstat(file.toUtf8(), &s) && S_ISREG(s.st_mode), "changed");
    return Str("%1:%2:%3:%4:%5")
        .arg(qulonglong(s.st_dev))
        .arg(qulonglong(s.st_ino))
        .arg(s.st_size)
        .arg(s.st_ctim.tv_sec)
        .arg(s.st_ctim.tv_nsec);
}
using Manifest = QMap<Str, QByteArray>;
const QByteArray directoryMark("dir");
void legalMember(const Str &name) {
    check(name.size() <= 4096 && name.count('/') < 128 && !name.contains('\\') && !name.contains('\r') &&
              !name.contains('\n') && !name.startsWith('@'),
          "path");
    for (const auto &part : name.split('/'))
        leaf(part);
}
void reserveNode(Manifest &items, const Str &name, const QByteArray &digest, bool existingDirectory = false) {
    legalMember(name);
    Str parent = name;
    while (parent.contains('/')) {
        parent.truncate(parent.lastIndexOf('/'));
        check(!items.contains(parent) || items[parent] == directoryMark, "occupied");
        items[parent] = directoryMark;
    }
    if (items.contains(name))
        check(existingDirectory && items[name] == directoryMark && digest == directoryMark, "occupied");
    items[name] = digest;
    check(items.size() <= 50000, "limit");
}
Manifest inventory(Archive &a) {
    Manifest hashes, items;
    for (const auto &e : a.entries) {
        check(!e.link && !e.encrypted && e.size >= 0, "readonly");
        legalMember(e.path);
    }
    a.unpack({}, {}, {}, maxBytes, 50000, nullptr, &hashes);
    for (const auto &e : a.entries) {
        check(e.folder || hashes.contains(e.path), "size");
        reserveNode(items, e.path, e.folder ? directoryMark : hashes[e.path], true);
    }
    return items;
}
void ensureSpace(const Str &path, qint64 n) {
    check(n >= 0 && n <= QStorageInfo(path).bytesAvailable() - (64LL << 20), "limit");
}

Obj changeArchive(const Str &file, const Obj &r) {
    const QFileInfo original(file);
    const Str type = original.suffix().toLower();
    check((type == "7z" || type == "zip") && original.canonicalFilePath() == file && remember(file),
          "readonly");
    check(!r["revision"].toString().isEmpty() && revision(file) == r["revision"].toString(), "changed");
    const auto st = inputs.value(file).value;
    check(st.st_nlink == 1 && st.st_uid == geteuid() && !(st.st_mode & 07000) && st.st_size <= maxBytes,
          "readonly");
    QFile lock;
    const int fd = ::open(file.toUtf8(), O_RDWR | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    check(fd >= 0 && lock.open(fd, QIODevice::ReadWrite, QFileDevice::AutoCloseHandle), "readonly");
    check(!flock(fd, LOCK_EX | LOCK_NB), "changed");
    verifyInputs();
    QByteArray attrs(65536, 0);
    auto n = flistxattr(fd, attrs.data(), attrs.size());
    check(n >= 0, "readonly");
    for (auto key : attrs.left(int(n)).split('\0'))
        check(key.isEmpty() || key == "security.selinux",
              "readonly"); // never silently drop ACLs or user metadata
    auto magic = lock.peek(8);
    check(type == "7z" ? magic.startsWith(QByteArray::fromHex("377abcaf271c"))
                       : (magic.startsWith("PK\003\004") || magic.startsWith("PK\005\006")),
          "readonly");
    Str parentPath=original.absolutePath();
    if(r.contains("workspace")){
        const Str path=r["workspace"].toString();
        const QFileInfo dir(path);struct stat info{};
        check(dir.absolutePath()==parentPath && dir.canonicalFilePath()==path &&
              dir.fileName().startsWith(".7zip-session-") && !lstat(path.toUtf8(),&info) &&
              S_ISDIR(info.st_mode) && info.st_uid==geteuid() && !(info.st_mode&0077),"readonly");
        parentPath=path;
    }
    QTemporaryDir tmp(parentPath + "/.7zip-change-XXXXXX");
    check(tmp.isValid(), "readonly");
    const Str copy = tmp.filePath("update." + type), base = tmp.filePath("data");
    check(QDir().mkdir(base));
    ensureSpace(base, st.st_size * 2);
    {
        QFile dst(copy);
        check(dst.open(QIODevice::NewOnly | QIODevice::WriteOnly));
        qint64 left = st.st_size;
        pump(lock, dst, left);
        check(left == 0 && dst.flush(), "changed");
    }
    verifyInputs();
    Manifest expected;
    QSet<Str> explicitDirs;
    {
        Archive before;
        before.open(copy, {}, 50000);
        for (const auto &entry : before.entries)
            if (entry.folder)
                explicitDirs.insert(entry.path);
        expected = inventory(before);
    }
    Str op = r["action"].toString(), name = r["name"].toString(), prefix = r["prefix"].toString();
    List members = strings(r["members"]), args;
    if (!prefix.isEmpty())
        check(prefix.endsWith('/') && expected.value(prefix.chopped(1)) == directoryMark, "path");
    for (auto member : members)
        check(expected.contains(member), "changed");
    if (op == "rename" || op == "edit")
        check(members.size() == 1, "single");
    if (op == "rename" || op == "create" || op == "mkdir")
        leaf(name);
    const auto below = [](const Str &key, const Str &parent) {
        return key == parent || key.startsWith(parent + "/");
    };
    List files;
    if (op == "rename" || op == "delete") {
        check(!members.isEmpty(), "single");
        QSet<Str> selected(members.begin(), members.end());
        Str old = members.first(), target = old.left(old.lastIndexOf('/') + 1) + name;
        if (op == "rename") {
            legalMember(target);
            check(!expected.contains(target), "occupied");
            args = List{"rn"};
            files = List{old, target};
        } else {
            args = List{"d"};
            files = members;
        }
        Manifest after;
        for (auto it = expected.cbegin(); it != expected.cend(); ++it) {
            Str key = it.key();
            if (it.value() == directoryMark && !explicitDirs.contains(key))
                continue;
            Str parent = key;
            while (!selected.contains(parent) && parent.contains('/'))
                parent.truncate(parent.lastIndexOf('/'));
            if (selected.contains(parent)) {
                if (op == "delete")
                    continue;
                key = target + key.mid(old.size());
            }
            reserveNode(after, key, it.value(), true);
        }
        expected = after;
    } else if (op == "mkdir" || op == "create" || op == "edit" || op == "add") {
        args = List{"a", "-snl", "-up1q1r2x2y2z2w2"};
        if (op == "add") {
            List sources = strings(r["sources"]);
            check(!sources.isEmpty() && sources.size() <= 4096, "limit");
            qint64 remaining = maxBytes;
            QMap<Str, Stamp> dirs;
            std::function<void(Str, Str)> stageSource = [&](Str src, Str key) {
                legalMember(key);
                check(!expected.contains(key), "occupied");
                struct stat stat {};
                check(!::lstat(src.toUtf8(), &stat), "path");
                check(src != file && src != tmp.path() && (S_ISDIR(stat.st_mode) || S_ISREG(stat.st_mode)),
                      "special");
                if (S_ISDIR(stat.st_mode)) {
                    check(!below(file, src) && ::access(src.toUtf8(), R_OK | X_OK) == 0, "path");
                    dirs[src] = Stamp{stat};
                    reserveNode(expected, key, directoryMark);
                    check(QDir().mkpath(base + "/" + key));
                    for (const auto &child : children(src))
                        stageSource(src + "/" + child, key + "/" + child);
                    return;
                }
                check(remember(src) && stat.st_size <= remaining, "limit");
                ensureSpace(base, stat.st_size);
                remaining -= stat.st_size;
                QFile in, out(base + "/" + key);
                check(QDir().mkpath(QFileInfo(out.fileName()).absolutePath()));
                int input = ::open(src.toUtf8(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
                check(input >= 0 && in.open(input, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle),
                      "path");
                check(out.open(QIODevice::NewOnly | QIODevice::WriteOnly));
                QCryptographicHash sha(QCryptographicHash::Sha256);
                qint64 size = stat.st_size;
                while (size) {
                    auto b = in.read(qMin(size, 262144LL));
                    check(!b.isEmpty() && out.write(b) == b.size());
                    sha.addData(b);
                    size -= b.size();
                }
                check(out.flush());
                out.setFileTime(QFileInfo(src).lastModified(), QFileDevice::FileModificationTime);
                reserveNode(expected, key, sha.result());
            };
            for (auto src : sources) {
                check(!src.contains(QChar(0)) && QFileInfo(src).isAbsolute() &&
                          QFileInfo(src).canonicalFilePath() == src,
                      "path");
                Str key = prefix + bn(src);
                stageSource(src, key);
            }
            for (auto it = dirs.cbegin(); it != dirs.cend(); ++it)
                check(it.value().matches(it.key()), "changed");
        } else {
            const Str key = op == "edit" ? members.first() : prefix + name;
            if (op == "edit") {
                check(expected[key] != directoryMark && r["body"].isString(), "single");
                expected.remove(key);
            }
            legalMember(key);
            auto encoded = r["body"].toString().toLatin1();
            auto bytes = QByteArray::fromBase64(encoded);
            check(bytes.size() <= (r["external"].toBool() ? (4 << 20) : (1 << 20)) && bytes.toBase64() == encoded, "limit");
            if (op != "edit")
                check(bytes.isEmpty(), "path");
            const bool folder = op == "mkdir";
            reserveNode(expected, key,
                        folder ? directoryMark : QCryptographicHash::hash(bytes, QCryptographicHash::Sha256));
            QFile out(base + "/" + key);
            check(QDir().mkpath(folder ? out.fileName() : QFileInfo(out.fileName()).absolutePath()));
            if (!folder)
                check(out.open(QIODevice::NewOnly | QIODevice::WriteOnly) &&
                      out.write(bytes) == bytes.size() && out.flush());
        }
        // 7zz strips leading directories from ./dir/file. Supply only staged roots.
        files = children(base);
    } else
        check(false, "format");
    verifyInputs();
    ensureSpace(base, st.st_size);
    run(args + List{"-ssc", "-spd", "-bso0", "-bsp0", "-t" + type, "--", copy} + files, {}, base);
    Archive after;
    after.open(copy, {}, 50000);
    check(inventory(after) == expected, "verify");
    auto items = archiveItems(after);
    QFile result(copy);
    check(result.open(QIODevice::ReadWrite) && !fchown(result.handle(), st.st_uid, st.st_gid) &&
          !fchmod(result.handle(), st.st_mode & 0777) && !fsync(result.handle()));
    send({{"ready", true}});
    check(receive()["commit"].toBool(), "cancel");
    verifyInputs();
    check(inputs.value(file).matches(file), "changed");
    check(!::rename(copy.toUtf8(), file.toUtf8()), "io");
    const int parent = ::open(original.absolutePath().toUtf8(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (parent >= 0) {
        fsync(parent);
        close(parent);
    }
    return {{"items", items}, {"revision", revision(file)}, {"summary",archiveSummary(after,result.size(),1)}};
}
