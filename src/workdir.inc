// Marked staging directories.
//
// Every work directory carries a private sibling lock file that records the
// owning uid, the kind and the inode of the directory. The owner keeps an
// exclusive flock on that file for the whole life of the operation. A leftover
// is swept only when the lock file matches this user and this directory and the
// lock is free; anything else - a foreign owner, a replaced path, a symlink, a
// special file or a live operation - is left untouched. Nothing is ever removed
// by name prefix or age alone, and the directory being published never contains
// the lock, so publishing cannot copy it.
static const QByteArray kWorkMagic("7zip-gui workdir v1\n");
static const QStringList kWorkKinds{"change", "layer", "volumes", "recover", "prep", "extract"};

static Str workKind(const Str &base) {
    if (!base.startsWith(".7zip-")) return Str();
    const Str rest = base.mid(6);
    const int dash = rest.lastIndexOf('-');
    if (dash <= 0) return Str();
    const Str kind = rest.left(dash), tail = rest.mid(dash + 1);
    if (kind.isEmpty() || !kWorkKinds.contains(kind) || tail.size() != 6) return Str();
    for (const auto c : tail)
        if (!(c.isDigit() || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) return Str();
    return kind;
}

static Str workLockName(const Str &base) { return base + ".lock"; }

static QByteArray workMarkerBody(const Str &kind, const SezStat &st) {
    return kWorkMagic + "uid=" + QByteArray::number(qint64(sez_geteuid())) + "\nkind=" + kind.toUtf8() +
           "\ninode=" + QByteArray::number(qint64(st.st_dev)) + ":" + QByteArray::number(qint64(st.st_ino)) +
           "\n";
}

static bool writeAll(int fd, const QByteArray &data) {
    for (int off = 0; off < data.size();) {
        const ssize_t n = ::write(fd, data.constData() + off, size_t(data.size() - off));
        if (n <= 0) return false;
        off += int(n);
    }
    return true;
}

// Removes only entries that belong to this user and are neither symlinks nor
// special files. A foreign entry aborts the walk with everything already
// removed, never with anything that was not ours.
static bool cleanTree(int dfd, int depth, int *budget) {
    if (depth > 16 || --*budget < 0) return false;
    const int scan = sez_dup(dfd);
    if (scan < 0) return false;
    DIR *raw = sez_fdopendir(scan);
    if (!raw) {
        sez_close(scan);
        return false;
    }
    QStringList names;
    for (;;) {
        errno = 0;
        auto *entry = sez_readdir(raw);
        if (!entry) {
            const bool failed = errno != 0;
            sez_closedir(raw);
            if (failed) return false;
            break;
        }
        const QByteArray name(entry->d_name);
        if (name == "." || name == "..") continue;
        const Str text = Str::fromUtf8(name);
        if (text.toUtf8() != name) return false; // unrepresentable name: not ours to delete
        names.append(text);
        if (names.size() > 20000) {
            sez_closedir(raw);
            return false;
        }
    }
    for (const auto &name : names) {
        const QByteArray bytes = name.toUtf8();
        SezStat st{};
        if (sez_fstatat(dfd, bytes.constData(), &st, AT_SYMLINK_NOFOLLOW)) return false;
        if (st.st_uid != sez_geteuid()) return false;
        if (S_ISDIR(st.st_mode)) {
            const int child = sez_openat(dfd, bytes.constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            if (child < 0) return false;
            const bool ok = cleanTree(child, depth + 1, budget);
            sez_close(child);
            if (!ok) return false;
            if (sez_unlinkat(dfd, bytes.constData(), AT_REMOVEDIR)) return false;
        } else if (S_ISREG(st.st_mode)) {
            if (sez_unlinkat(dfd, bytes.constData(), 0)) return false;
        } else {
            return false;
        }
    }
    return true;
}

// One directory at a time. Returns 1 when it was removed.
static int sweepOne(int parentfd, const Str &name) {
    const QByteArray bytes = name.toUtf8(), lock = workLockName(name).toUtf8();
    SezStat ds{};
    if (sez_fstatat(parentfd, bytes.constData(), &ds, AT_SYMLINK_NOFOLLOW)) return 0;
    if (!S_ISDIR(ds.st_mode) || ds.st_uid != sez_geteuid() || (ds.st_mode & 0077)) return 0;
    const int dfd = sez_openat(parentfd, bytes.constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dfd < 0) return 0;
    SezStat now{};
    if (sez_fstat(dfd, &now) || now.st_dev != ds.st_dev || now.st_ino != ds.st_ino) {
        sez_close(dfd);
        return 0;
    }
    const int mfd = sez_openat(parentfd, lock.constData(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (mfd < 0) {
        sez_close(dfd);
        return 0;
    }
    SezStat ms{};
    char buf[4097] = {0};
    const ssize_t got = sez_fstat(mfd, &ms) ? -1 : ::read(mfd, buf, sizeof buf - 1);
    const Str kind = workKind(name);
    const bool marked = got > 0 && S_ISREG(ms.st_mode) && ms.st_uid == sez_geteuid() && (ms.st_mode & 0777) == 0600 &&
                        ms.st_size == got && !kind.isEmpty() &&
                        QByteArray(buf, int(got)) == workMarkerBody(kind, ds);
    if (!marked || sez_flock(mfd, LOCK_EX | LOCK_NB)) {
        sez_close(mfd);
        sez_close(dfd);
        return 0;
    }
    // The path may have been replaced while the lock was being taken.
    SezStat again{};
    if (sez_fstat(dfd, &again) || again.st_dev != ds.st_dev || again.st_ino != ds.st_ino) {
        sez_close(mfd);
        sez_close(dfd);
        return 0;
    }
    int budget = 20000;
    const bool empty = cleanTree(dfd, 0, &budget);
    if (!empty || sez_unlinkat(parentfd, lock.constData(), 0) ||
        sez_unlinkat(parentfd, bytes.constData(), AT_REMOVEDIR)) {
        sez_close(mfd);
        sez_close(dfd);
        return 0;
    }
    sez_close(mfd);
    sez_close(dfd);
    return 1;
}

// Removes verified leftovers of this application in one directory.
static int sweepLeftovers(const Str &parent) {
    if (parent.isEmpty()) return 0;
    const QByteArray path = QFileInfo(parent).canonicalFilePath().toUtf8();
    if (path.isEmpty()) return 0;
    const int dirfd = sez_open(path.constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dirfd < 0) return 0;
    const int scan = sez_dup(dirfd);
    DIR *raw = scan < 0 ? nullptr : sez_fdopendir(scan);
    QStringList names;
    if (raw) {
        for (;;) {
            auto *entry = sez_readdir(raw);
            if (!entry) break;
            const Str text = Str::fromUtf8(QByteArray(entry->d_name));
            if (workKind(text).isEmpty()) continue;
            names.append(text);
            if (names.size() > 5000) break;
        }
        sez_closedir(raw);
    } else if (scan >= 0) {
        sez_close(scan);
    }
    int removed = 0;
    for (const auto &name : names) removed += sweepOne(dirfd, name);
    sez_close(dirfd);
    return removed;
}

// A staging directory owned by this process. The lock file is created next to
// the directory and removed with it, so publishing the directory contents can
// never carry the lock along.
class MarkedDir {
    QTemporaryDir m_dir;
    int m_fd = -1;
    unsigned long long m_dev = 0;
    unsigned long long m_ino = 0;
public:
    explicit MarkedDir(const Str &templ) : m_dir(templ) {
        m_dir.setAutoRemove(false);
        if (!m_dir.isValid()) return;
        // Old leftovers beside the new directory are removed first: a live
        // operation holds the lock and is therefore never touched.
        sweepLeftovers(QFileInfo(templ).absolutePath());
        const QFileInfo path(m_dir.path());
        SezStat st{};
        const QByteArray bytes = path.filePath().toUtf8();
        if (sez_lstat(bytes.constData(), &st) || !S_ISDIR(st.st_mode) || st.st_uid != sez_geteuid() ||
            (st.st_mode & 0077)) {
            cleanup();
            return;
        }
        m_dev = st.st_dev;
        m_ino = st.st_ino;
        const Str kind = workKind(path.fileName());
        const Str lock = QFileInfo(templ).absolutePath() + "/" + workLockName(path.fileName());
        m_lock = lock;
        m_fd = sez_open(lock.toUtf8().constData(), O_CREAT | O_EXCL | O_RDWR | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (kind.isEmpty() || m_fd < 0 || sez_flock(m_fd, LOCK_EX | LOCK_NB) ||
            !writeAll(m_fd, workMarkerBody(kind, st))) {
            cleanup();
            return;
        }
    }
    MarkedDir(const MarkedDir &) = delete;
    MarkedDir &operator=(const MarkedDir &) = delete;
    ~MarkedDir() { finish(); }
    bool isValid() const { return m_fd >= 0 && m_dir.isValid(); }
    Str path() const { return m_dir.path(); }
    Str filePath(const Str &name) const { return m_dir.filePath(name); }
    void finish() {
        if (m_fd < 0) {
            if (m_dir.isValid()) m_dir.remove();
            return;
        }
        const QByteArray bytes = m_dir.path().toUtf8();
        SezStat st{};
        if (!sez_lstat(bytes.constData(), &st) && st.st_dev == m_dev && st.st_ino == m_ino &&
            S_ISDIR(st.st_mode)) {
            const int dfd = sez_open(bytes.constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            if (dfd >= 0) {
                int budget = 20000;
                if (cleanTree(dfd, 0, &budget)) sez_rmdir(bytes.constData());
                sez_close(dfd);
            }
        }
        sez_close(m_fd);
        m_fd = -1;
        sez_unlink(m_lock.toUtf8().constData());
    }
private:
    Str m_lock;
    void cleanup() {
        if (m_fd >= 0) {
            sez_close(m_fd);
            m_fd = -1;
        }
        if (!m_lock.isEmpty()) sez_unlink(m_lock.toUtf8().constData());
        if (m_dir.isValid()) m_dir.remove();
    }
};