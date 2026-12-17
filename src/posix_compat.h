#ifndef SEZ7_POSIX_COMPAT_H
#define SEZ7_POSIX_COMPAT_H

// POSIX file-system compatibility layer for the 7-Zip GUI worker
// (src/native.cpp and the *.inc files it includes).
//
// The worker was written against POSIX: it identifies objects by
// (st_dev, st_ino), refuses to follow symlinks, takes directory-relative
// paths, and publishes output with renameat2(RENAME_NOREPLACE).  This header
// provides those exact semantics on Windows and is a thin pass-through on
// Linux, so the RHEL/RED OS build keeps using the real libc calls.
//
// Include it LAST: after the Qt and 7-Zip headers and after every system
// header.  Nothing here includes <sys/stat.h> on Windows, and the Windows
// declarations are the CRT/Win32 ones, so nothing above is disturbed.
//
// Two layers, both global (the worker calls ::lstat, ::stat, fsync(...)):
//   * sez_*  - the implementation, one function per operation, unambiguous;
//   * POSIX names (stat, lstat, readdir, openat, ...) - inline forwarders to
//     sez_*, so existing call sites compile untouched.  Define
//     SEZ7_POSIX_NO_SHORT_NAMES before including this header to keep only the
//     sez_* layer.
//     open/close/access/unlink/dup/rmdir/rename are exceptions: the CRT
//     declares them as dllimport aliases, which a definition cannot replace, so
//     those call sites must use the sez_* names (see SEZ7_POSIX_MACRO_ALIASES
//     at the end of the Windows section).
//
// Windows notes:
//   * paths are UTF-8 in, converted with MB_ERR_INVALID_CHARS, extended to
//     absolute \\?\ form for long paths.  Invalid UTF-8 is rejected (EILSEQ),
//     an embedded NUL/empty path is rejected (EINVAL/ENOENT), never silently
//     repaired;
//   * every path-taking call re-opens by name with FILE_FLAG_OPEN_REPARSE_POINT
//     for the no-follow variants (symlink, junction, mount point, cloud stub),
//     so a swap between check and use is detected as a link instead of being
//     followed;
//   * identity is (dwVolumeSerialNumber, 64-bit file index) and the change
//     time is FileBasicInfo.ChangeTime, the closest st_ctim analogue;
//   * there are no POSIX permissions on NTFS: st_uid/st_gid are 0,
//     fchmod/fchown are successful no-ops, flistxattr reports none.

// ---------------------------------------------------------------------------
// Shared: qintptr (QFile::handle() type) without forcing a Qt dependency.
// ---------------------------------------------------------------------------
#if defined(__has_include)
#  if __has_include(<QtGlobal>)
#    include <QtGlobal>
#  endif
#endif
#if !defined(QT_VERSION) && !defined(QT_CORE_LIB) && !defined(QT_GLOBAL_H)
#  include <cstddef>
typedef std::ptrdiff_t qintptr;
#endif

// ===========================================================================
// Windows
// ===========================================================================
#if defined(_WIN32)

#if defined(_MSC_VER)
// _wopen/_wmkdir/_wunlink are flagged as deprecated in favour of the _s
// variants, which have no advantage here: the paths are already validated and
// the buffer sizes are fixed at compile time.
#  pragma warning(push)
#  pragma warning(disable : 4996)
#endif

#ifndef NOMINMAX
#  define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <direct.h>
#include <fcntl.h>
#include <io.h>

#include <cerrno>
#include <cstdarg>
#include <cstddef>
#include <cstring>
#include <new>
#include <string>

// ---------------------------------------------------------------------------
// Types
// ---------------------------------------------------------------------------
struct SezStat {
    unsigned long long st_dev;
    unsigned long long st_ino;
    unsigned int st_mode;
    unsigned long long st_nlink;
    long long st_uid;
    long long st_gid;
    long long st_size;
    struct SezTime {
        long long tv_sec;
        long tv_nsec;
    } st_atim, st_mtim, st_ctim;
};

struct SezDir;
typedef struct SezDir DIR;

// The worker only reads d_name; 2048 bytes covers every NTFS name plus the
// worst-case UTF-8 expansion of a 255-unit UTF-16 name.
struct dirent {
    char d_name[2048];
};

#if !defined(_SSIZE_T_DEFINED)
typedef SSIZE_T ssize_t;
#endif

// ---------------------------------------------------------------------------
// Constants that <sys/stat.h> / <fcntl.h> would normally provide.
// S_IF* values are the POSIX ones; MSVC's _S_IF* use the same numbers.
// ---------------------------------------------------------------------------
#ifndef S_IFMT
#  define S_IFMT 0170000
#endif
#ifndef S_IFREG
#  define S_IFREG 0100000
#endif
#ifndef S_IFDIR
#  define S_IFDIR 0040000
#endif
#ifndef S_IFLNK
#  define S_IFLNK 0120000
#endif
#ifndef S_ISREG
#  define S_ISREG(m) (((m) & S_IFMT) == S_IFREG)
#endif
#ifndef S_ISDIR
#  define S_ISDIR(m) (((m) & S_IFMT) == S_IFDIR)
#endif
#ifndef S_ISLNK
#  define S_ISLNK(m) (((m) & S_IFMT) == S_IFLNK)
#endif
#ifndef S_IRWXU
#  define S_IRWXU 0700
#endif
#ifndef S_IRUSR
#  define S_IRUSR 0400
#endif
#ifndef S_IWUSR
#  define S_IWUSR 0200
#endif
#ifndef S_IXUSR
#  define S_IXUSR 0100
#endif

// Access flags for sez_access().
#ifndef F_OK
#  define F_OK 0
#endif
#ifndef X_OK
#  define X_OK 1
#endif
#ifndef W_OK
#  define W_OK 2
#endif
#ifndef R_OK
#  define R_OK 4
#endif

// Open flags.  The CRT bits are reused where they exist (<= 0x8000 range),
// the POSIX-only ones live above them and never overlap.
#ifndef O_RDONLY
#  define O_RDONLY _O_RDONLY
#endif
#ifndef O_WRONLY
#  define O_WRONLY _O_WRONLY
#endif
#ifndef O_RDWR
#  define O_RDWR _O_RDWR
#endif
#ifndef O_APPEND
#  define O_APPEND _O_APPEND
#endif
#ifndef O_CREAT
#  define O_CREAT _O_CREAT
#endif
#ifndef O_TRUNC
#  define O_TRUNC _O_TRUNC
#endif
#ifndef O_EXCL
#  define O_EXCL _O_EXCL
#endif
#ifndef O_BINARY
#  define O_BINARY _O_BINARY
#endif
#ifndef O_NOINHERIT
#  define O_NOINHERIT _O_NOINHERIT
#endif
#ifndef O_DIRECTORY
#  define O_DIRECTORY 0x10000000
#endif
#ifndef O_NOFOLLOW
#  define O_NOFOLLOW 0x20000000
#endif
#ifndef O_CLOEXEC
#  define O_CLOEXEC 0x40000000u
#endif
#ifndef O_NONBLOCK
#  define O_NONBLOCK 0x80000000u
#endif

// flock() operations (POSIX <sys/file.h> values).
#ifndef LOCK_SH
#  define LOCK_SH 1
#endif
#ifndef LOCK_EX
#  define LOCK_EX 2
#endif
#ifndef LOCK_NB
#  define LOCK_NB 4
#endif
#ifndef LOCK_UN
#  define LOCK_UN 8
#endif

// *at() flags (Linux values).
#ifndef AT_FDCWD
#  define AT_FDCWD (-100)
#endif
#ifndef AT_SYMLINK_NOFOLLOW
#  define AT_SYMLINK_NOFOLLOW 0x100
#endif
#ifndef AT_REMOVEDIR
#  define AT_REMOVEDIR 0x200
#endif
#ifndef RENAME_NOREPLACE
#  define RENAME_NOREPLACE 1
#endif
#ifndef RENAME_EXCHANGE
#  define RENAME_EXCHANGE 2
#endif
#ifndef RENAME_WHITEOUT
#  define RENAME_WHITEOUT 4
#endif
#ifndef PR_SET_DUMPABLE
#  define PR_SET_DUMPABLE 4
#endif

// Mode used when sez_open() creates a file: owner read/write, nothing else.
#define SEZ7_CREATE_MODE 0600

// ---------------------------------------------------------------------------
// Implementation helpers
// ---------------------------------------------------------------------------
namespace sez7_posix {

// Windows terminates the process when a CRT descriptor that is already closed
// reaches _get_osfhandle()/_fstat64() ("invalid parameter", no return), while
// POSIX promises EBADF.  Every descriptor this layer hands out is therefore
// recorded here and stale values are refused before the CRT sees them.
enum { kMaxTrackedFd = 4096 };

struct FdRegistry {
    SRWLOCK lock;
    unsigned char open[kMaxTrackedFd];
};

inline FdRegistry &fdRegistry() {
    static FdRegistry registry = {SRWLOCK_INIT, {0}};
    return registry;
}

inline void trackFd(int fd) {
    if (fd < 0 || fd >= static_cast<int>(kMaxTrackedFd))
        return;
    FdRegistry &registry = fdRegistry();
    ::AcquireSRWLockExclusive(&registry.lock);
    registry.open[fd] = 1;
    ::ReleaseSRWLockExclusive(&registry.lock);
}

inline void untrackFd(int fd) {
    if (fd < 0 || fd >= static_cast<int>(kMaxTrackedFd))
        return;
    FdRegistry &registry = fdRegistry();
    ::AcquireSRWLockExclusive(&registry.lock);
    registry.open[fd] = 0;
    ::ReleaseSRWLockExclusive(&registry.lock);
}

inline bool trackedFd(int fd) {
    if (fd < 0 || fd >= static_cast<int>(kMaxTrackedFd))
        return false;
    FdRegistry &registry = fdRegistry();
    ::AcquireSRWLockShared(&registry.lock);
    const bool open = registry.open[fd] != 0;
    ::ReleaseSRWLockShared(&registry.lock);
    return open;
}

// Descriptor -> HANDLE, with EBADF instead of a fatal CRT assertion.
inline bool handleFromFd(int fd, HANDLE* out) {
    if (out == nullptr) {
        errno = EFAULT;
        return false;
    }
    if (!trackedFd(fd)) {
        errno = EBADF;
        return false;
    }
    const intptr_t osHandle = _get_osfhandle(fd);
    if (osHandle == -1) {
        errno = EBADF;
        return false;
    }
    *out = reinterpret_cast<HANDLE>(osHandle);
    return true;
}

// Maps a Win32 error to errno and returns -1, so call sites read
// "return fail(::GetLastError());".
inline int fail(DWORD error) {
    switch (error) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_INVALID_DRIVE:
    case ERROR_BAD_NETPATH:
    case ERROR_BAD_NET_NAME:
    case ERROR_INVALID_NAME:
    case ERROR_NO_MORE_FILES:
        errno = ENOENT;
        break;
    case ERROR_TOO_MANY_OPEN_FILES:
        errno = EMFILE;
        break;
    case ERROR_ACCESS_DENIED:
    case ERROR_PRIVILEGE_NOT_HELD:
    case ERROR_CANNOT_MAKE:
    case ERROR_CURRENT_DIRECTORY:
        errno = EACCES;
        break;
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
    case ERROR_BUSY:
        errno = EBUSY;
        break;
    case ERROR_FILE_EXISTS:
    case ERROR_ALREADY_EXISTS:
        errno = EEXIST;
        break;
    case ERROR_DIR_NOT_EMPTY:
        errno = ENOTEMPTY;
        break;
    case ERROR_NOT_SAME_DEVICE:
        errno = EXDEV;
        break;
    case ERROR_DIRECTORY:
        errno = ENOTDIR;
        break;
    case ERROR_INVALID_HANDLE:
        errno = EBADF;
        break;
    case ERROR_DISK_FULL:
    case ERROR_HANDLE_DISK_FULL:
        errno = ENOSPC;
        break;
    case ERROR_FILENAME_EXCED_RANGE:
        errno = ENAMETOOLONG;
        break;
    case ERROR_NOT_ENOUGH_MEMORY:
    case ERROR_OUTOFMEMORY:
        errno = ENOMEM;
        break;
    case ERROR_WRITE_PROTECT:
        errno = EROFS;
        break;
    case ERROR_NOT_SUPPORTED:
    case ERROR_INVALID_FUNCTION:
        errno = ENOTSUP;
        break;
    default:
        errno = EIO;
        break;
    }
    return -1;
}

// UTF-8 -> UTF-16 (strict).  Rejects NULL, empty input and invalid sequences.
inline bool utf8ToWide(const char* utf8, std::wstring &out) {
    out.clear();
    if (utf8 == nullptr || *utf8 == '\0') {
        errno = ENOENT;
        return false;
    }
    const int need = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, nullptr, 0);
    if (need <= 0) {
        errno = EILSEQ;
        return false;
    }
    out.resize(static_cast<size_t>(need));
    if (::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, &out[0], need) != need) {
        out.clear();
        errno = EILSEQ;
        return false;
    }
    out.resize(static_cast<size_t>(need - 1)); // drop the terminator
    if (out.empty()) {
        errno = ENOENT;
        return false;
    }
    if (out.find(L'\0') != std::wstring::npos) { // cannot happen from a C string
        out.clear();
        errno = EINVAL;
        return false;
    }
    for (size_t i = 0; i < out.size(); ++i) {
        if (out[i] == L'/')
            out[i] = L'\\';
    }
    return true;
}

// UTF-16 -> UTF-8 (strict: an unpaired surrogate is an error, not '?').
inline bool wideToUtf8(const std::wstring &in, std::string &out) {
    out.clear();
    if (in.empty()) {
        errno = ENOENT;
        return false;
    }
    const int length = static_cast<int>(in.size());
    const int need = ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, in.c_str(), length,
                                           nullptr, 0, nullptr, nullptr);
    if (need <= 0) {
        errno = EILSEQ;
        return false;
    }
    out.resize(static_cast<size_t>(need));
    if (::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, in.c_str(), length, &out[0], need,
                              nullptr, nullptr) != need) {
        out.clear();
        errno = EILSEQ;
        return false;
    }
    return true;
}

inline bool makeAbsolute(const std::wstring &in, std::wstring &out) {
    out.clear();
    if (in.size() >= 2 && (in[1] == L':' || (in[0] == L'\\' && in[1] == L'\\'))) {
        out = in;
        return true;
    }
    const DWORD need = ::GetFullPathNameW(in.c_str(), 0, nullptr, nullptr);
    if (need == 0)
        return fail(::GetLastError()) == -1;
    std::wstring buffer(static_cast<size_t>(need), L'\0');
    const DWORD written = ::GetFullPathNameW(in.c_str(), need, &buffer[0], nullptr);
    if (written == 0 || written >= need)
        return fail(::GetLastError()) == -1;
    buffer.resize(static_cast<size_t>(written));
    out.swap(buffer);
    return true;
}

// \\?\ form: required past MAX_PATH, harmless otherwise.  UNC paths use the
// \\?\UNC\ spelling because the plain \\server\share form has no long variant.
inline std::wstring extendedPrefix(const std::wstring &absolute) {
    if (absolute.compare(0, 4, L"\\\\?\\") == 0)
        return absolute;
    if (absolute.size() >= 2 && absolute[0] == L'\\' && absolute[1] == L'\\')
        return std::wstring(L"\\\\?\\UNC\\") + absolute.substr(2);
    return std::wstring(L"\\\\?\\") + absolute;
}

// Full path preparation: strict UTF-8, absolute, long-path aware.
inline bool preparePath(const char* utf8path, std::wstring &out) {
    std::wstring relative;
    if (!utf8ToWide(utf8path, relative))
        return false;
    std::wstring absolute;
    if (!makeAbsolute(relative, absolute))
        return false;
    // 260 - 12 leaves room for the longest suffix the API may append.
    out = (absolute.size() >= 248) ? extendedPrefix(absolute) : absolute;
    return true;
}

// Same, for a path already held as UTF-16 (directory handles).
inline bool preparePathW(const std::wstring &path, std::wstring &out) {
    std::wstring absolute;
    if (!makeAbsolute(path, absolute))
        return false;
    out = (absolute.size() >= 248) ? extendedPrefix(absolute) : absolute;
    return true;
}

// Path a handle refers to, without the \\?\ indirection.
inline bool pathFromHandle(HANDLE handle, std::wstring &out) {
    out.clear();
    const DWORD need = ::GetFinalPathNameByHandleW(handle, nullptr, 0, FILE_NAME_NORMALIZED);
    if (need == 0)
        return fail(::GetLastError()) == -1;
    std::wstring buffer(static_cast<size_t>(need), L'\0');
    const DWORD written = ::GetFinalPathNameByHandleW(handle, &buffer[0], need, FILE_NAME_NORMALIZED);
    if (written == 0 || written >= need)
        return fail(::GetLastError()) == -1;
    buffer.resize(static_cast<size_t>(written));
    if (buffer.compare(0, 8, L"\\\\?\\UNC\\") == 0)
        buffer = std::wstring(L"\\\\") + buffer.substr(8);
    else if (buffer.compare(0, 4, L"\\\\?\\") == 0)
        buffer.erase(0, 4);
    out.swap(buffer);
    return true;
}

// FILETIME (100 ns since 1601-01-01) -> unix seconds + nanoseconds.
inline void filetimeToTimes(const FILETIME &time, long long &sec, long &nsec) {
    ULARGE_INTEGER value;
    value.LowPart = time.dwLowDateTime;
    value.HighPart = time.dwHighDateTime;
    const unsigned long long ticks = value.QuadPart;
    const unsigned long long epoch = 116444736000000000ULL; // 1970-01-01 in FILETIME
    if (ticks <= epoch) {
        sec = 0;
        nsec = 0;
        return;
    }
    const unsigned long long since = ticks - epoch;
    sec = static_cast<long long>(since / 10000000ULL);
    nsec = static_cast<long>(since % 10000000ULL) * 100;
}

// Fills SezStat from an open handle.  honourReparse must be true for handles
// opened with FILE_FLAG_OPEN_REPARSE_POINT (the entry itself was opened) and
// false for followed handles (fstat semantics: a link reports its target).
inline int statFromHandle(HANDLE handle, bool honourReparse, SezStat* out) {
    if (out == nullptr) {
        errno = EFAULT;
        return -1;
    }
    BY_HANDLE_FILE_INFORMATION info;
    ::ZeroMemory(&info, sizeof(info));
    if (!::GetFileInformationByHandle(handle, &info))
        return fail(::GetLastError());

    FILETIME atime = info.ftLastAccessTime;
    FILETIME mtime = info.ftLastWriteTime;
    FILETIME ctime = info.ftCreationTime;

    // ChangeTime has no BY_HANDLE_FILE_INFORMATION counterpart and is the real
    // st_ctim analogue; LastAccessTime is exact there too.
    FILE_BASIC_INFO basic;
    ::ZeroMemory(&basic, sizeof(basic));
    if (::GetFileInformationByHandleEx(handle, FileBasicInfo, &basic, sizeof(basic))) {
        if (basic.ChangeTime.QuadPart != 0) {
            ctime.dwLowDateTime = basic.ChangeTime.LowPart;
            ctime.dwHighDateTime = static_cast<DWORD>(basic.ChangeTime.HighPart);
        }
        if (basic.LastAccessTime.QuadPart != 0) {
            atime.dwLowDateTime = basic.LastAccessTime.LowPart;
            atime.dwHighDateTime = static_cast<DWORD>(basic.LastAccessTime.HighPart);
        }
    }

    out->st_dev = info.dwVolumeSerialNumber;
    out->st_ino = (static_cast<unsigned long long>(info.nFileIndexHigh) << 32) |
                  static_cast<unsigned long long>(info.nFileIndexLow);
    out->st_nlink = info.nNumberOfLinks != 0 ? info.nNumberOfLinks : 1;
    out->st_size = static_cast<long long>((static_cast<unsigned long long>(info.nFileSizeHigh) << 32) |
                                          static_cast<unsigned long long>(info.nFileSizeLow));
    out->st_uid = 0;
    out->st_gid = 0;
    filetimeToTimes(atime, out->st_atim.tv_sec, out->st_atim.tv_nsec);
    filetimeToTimes(mtime, out->st_mtim.tv_sec, out->st_mtim.tv_nsec);
    filetimeToTimes(ctime, out->st_ctim.tv_sec, out->st_ctim.tv_nsec);

    const DWORD attributes = info.dwFileAttributes;
    if (honourReparse && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
        out->st_mode = S_IFLNK | 0777; // symlink, junction, mount point, cloud stub
    else if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
        out->st_mode = S_IFDIR | 0700;
    else
        out->st_mode = S_IFREG | 0600;
    return 0;
}

inline int statEntry(const char* utf8path, SezStat* out, bool follow) {
    if (out == nullptr) {
        errno = EFAULT;
        return -1;
    }
    std::wstring path;
    if (!preparePath(utf8path, path))
        return -1;
    DWORD flags = FILE_FLAG_BACKUP_SEMANTICS;
    if (!follow)
        flags |= FILE_FLAG_OPEN_REPARSE_POINT;
    HANDLE handle = ::CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                  OPEN_EXISTING, flags, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return fail(::GetLastError());
    const int result = statFromHandle(handle, !follow, out);
    ::CloseHandle(handle);
    return result;
}

// Directory-relative name validation: one ordinary component, no escapes.
inline bool relativeName(const char* name, std::wstring &out) {
    std::wstring wide;
    if (!utf8ToWide(name, wide))
        return false;
    if (wide == L"." || wide == L"..") {
        errno = EINVAL;
        return false;
    }
    if (wide.find(L'\\') != std::wstring::npos || wide.find(L'/') != std::wstring::npos ||
        wide.find(L':') != std::wstring::npos) {
        errno = EINVAL;
        return false;
    }
    out.swap(wide);
    return true;
}

inline bool baseForDirFd(int dirfd, std::wstring &out) {
    out.clear();
    if (dirfd == AT_FDCWD)
        return true; // relative names are resolved against the process cwd
    HANDLE handle = nullptr;
    if (!handleFromFd(dirfd, &handle))
        return false;
    return pathFromHandle(handle, out);
}

// Composes "<dirfd path>\<name>" as UTF-8 for the path-taking entry points.
inline bool atPath(int dirfd, const char* name, std::string &out) {
    std::wstring base;
    std::wstring leaf;
    if (!baseForDirFd(dirfd, base))
        return false;
    if (!relativeName(name, leaf))
        return false;
    if (base.empty())
        return wideToUtf8(leaf, out);
    std::wstring full = base;
    if (full.empty() || full[full.size() - 1] != L'\\')
        full.push_back(L'\\');
    full += leaf;
    return wideToUtf8(full, out);
}

} // namespace sez7_posix

// ---------------------------------------------------------------------------
// Metadata
// ---------------------------------------------------------------------------
inline int sez_stat(const char* utf8path, SezStat* out) {
    return sez7_posix::statEntry(utf8path, out, true);
}

inline int sez_lstat(const char* utf8path, SezStat* out) {
    return sez7_posix::statEntry(utf8path, out, false);
}

inline int sez_fstat(int fd, SezStat* out) {
    if (out == nullptr) {
        errno = EFAULT;
        return -1;
    }
    HANDLE handle = nullptr;
    if (!sez7_posix::handleFromFd(fd, &handle))
        return -1;
    // The CRT fd already resolved any link when it was opened.
    return sez7_posix::statFromHandle(handle, false, out);
}

inline int sez_fstatat(int dirfd, const char* name, SezStat* out, int flags) {
    std::string path;
    if (!sez7_posix::atPath(dirfd, name, path))
        return -1;
    const bool follow = (flags & AT_SYMLINK_NOFOLLOW) == 0;
    return sez7_posix::statEntry(path.c_str(), out, follow);
}

// ---------------------------------------------------------------------------
// Open / close
// ---------------------------------------------------------------------------
inline int sez_open(const char* utf8path, int flags, ...) {
    // POSIX passes a mode as the third argument when O_CREAT is set; NTFS has
    // no permission bits, so the mode is deliberately ignored.
    std::wstring path;
    if (!sez7_posix::preparePath(utf8path, path))
        return -1;

    const DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    const int access = flags & 3; // O_RDONLY 0, O_WRONLY 1, O_RDWR 2 - same as _O_*

    if ((flags & O_DIRECTORY) != 0) {
        DWORD openFlags = FILE_FLAG_BACKUP_SEMANTICS;
        if ((flags & O_NOFOLLOW) != 0)
            openFlags |= FILE_FLAG_OPEN_REPARSE_POINT;
        HANDLE handle = ::CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES | SYNCHRONIZE, share,
                                      nullptr, OPEN_EXISTING, openFlags, nullptr);
        if (handle == INVALID_HANDLE_VALUE)
            return sez7_posix::fail(::GetLastError());
        SezStat info;
        if (sez7_posix::statFromHandle(handle, true, &info) != 0) {
            const int saved = errno;
            ::CloseHandle(handle);
            errno = saved;
            return -1;
        }
        if (S_ISLNK(info.st_mode)) {
            ::CloseHandle(handle);
            errno = ELOOP;
            return -1;
        }
        if (!S_ISDIR(info.st_mode)) {
            ::CloseHandle(handle);
            errno = ENOTDIR;
            return -1;
        }
        const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle),
                                       _O_RDONLY | _O_BINARY | _O_NOINHERIT);
        if (fd == -1) {
            ::CloseHandle(handle);
            errno = EMFILE;
            return -1;
        }
        sez7_posix::trackFd(fd);
        return fd;
    }

    if ((flags & O_NOFOLLOW) != 0) {
        // Opened through the handle so the "is it a link" decision and the
        // actual open cannot be separated by a rename.
        DWORD desired = (access == 0) ? GENERIC_READ
                        : (access == 1) ? GENERIC_WRITE
                                        : (GENERIC_READ | GENERIC_WRITE);
        if ((flags & O_APPEND) != 0)
            desired |= FILE_APPEND_DATA;
        DWORD disposition = OPEN_EXISTING;
        if ((flags & O_CREAT) != 0 && (flags & O_EXCL) != 0)
            disposition = CREATE_NEW;
        else if ((flags & O_CREAT) != 0 && (flags & O_TRUNC) != 0)
            disposition = CREATE_ALWAYS;
        else if ((flags & O_CREAT) != 0)
            disposition = OPEN_ALWAYS;
        else if ((flags & O_TRUNC) != 0)
            disposition = TRUNCATE_EXISTING;

        HANDLE handle = ::CreateFileW(path.c_str(), desired | FILE_READ_ATTRIBUTES, share, nullptr,
                                      disposition,
                                      FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                                      nullptr);
        if (handle == INVALID_HANDLE_VALUE)
            return sez7_posix::fail(::GetLastError());
        SezStat info;
        if (sez7_posix::statFromHandle(handle, true, &info) != 0) {
            const int saved = errno;
            ::CloseHandle(handle);
            errno = saved;
            return -1;
        }
        if (S_ISLNK(info.st_mode)) {
            ::CloseHandle(handle);
            errno = ELOOP;
            return -1;
        }
        if (S_ISDIR(info.st_mode)) {
            ::CloseHandle(handle);
            errno = EISDIR;
            return -1;
        }
        if (!S_ISREG(info.st_mode)) {
            ::CloseHandle(handle);
            errno = EINVAL;
            return -1;
        }
        int crtMode = _O_BINARY | _O_NOINHERIT |
                      ((access == 0) ? _O_RDONLY : (access == 1) ? _O_WRONLY : _O_RDWR);
        if ((flags & O_APPEND) != 0)
            crtMode |= _O_APPEND;
        const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle), crtMode);
        if (fd == -1) {
            ::CloseHandle(handle);
            errno = EMFILE;
            return -1;
        }
        sez7_posix::trackFd(fd);
        return fd;
    }

    int crtFlags = _O_BINARY | _O_NOINHERIT | access;
    if ((flags & O_CREAT) != 0)
        crtFlags |= _O_CREAT;
    if ((flags & O_EXCL) != 0)
        crtFlags |= _O_EXCL;
    if ((flags & O_TRUNC) != 0)
        crtFlags |= _O_TRUNC;
    if ((flags & O_APPEND) != 0)
        crtFlags |= _O_APPEND;
    // O_CLOEXEC maps onto _O_NOINHERIT, which is already always set.
    // O_NONBLOCK has no CRT equivalent and is ignored.

    const int fd = _wopen(path.c_str(), crtFlags, SEZ7_CREATE_MODE);
    if (fd == -1) {
        if (errno == 0)
            errno = EIO;
        return -1;
    }
    sez7_posix::trackFd(fd);
    return fd;
}

inline int sez_openat(int dirfd, const char* name, int flags, ...) {
    std::string path;
    if (!sez7_posix::atPath(dirfd, name, path))
        return -1;
    return sez_open(path.c_str(), flags);
}

inline int sez_close(int fd) {
    // _close() terminates the process on a descriptor that was already closed,
    // so only descriptors this layer handed out (and still owns) are closed.
    if (!sez7_posix::trackedFd(fd)) {
        errno = EBADF;
        return -1;
    }
    sez7_posix::untrackFd(fd);
    if (_close(fd) != 0) {
        if (errno == 0)
            errno = EBADF;
        return -1;
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Locking, durability, ownership
// ---------------------------------------------------------------------------
inline int sez_flock(int fd, int operation) {
    HANDLE handle = nullptr;
    if (!sez7_posix::handleFromFd(fd, &handle))
        return -1;
    OVERLAPPED overlapped;
    ::ZeroMemory(&overlapped, sizeof(overlapped));

    if ((operation & ~(LOCK_EX | LOCK_SH | LOCK_NB)) == LOCK_UN) {
        if (!::UnlockFileEx(handle, 0, 0xFFFFFFFF, 0xFFFFFFFF, &overlapped))
            return sez7_posix::fail(::GetLastError());
        return 0;
    }

    DWORD flags = 0;
    if ((operation & LOCK_EX) != 0)
        flags |= LOCKFILE_EXCLUSIVE_LOCK;
    if ((operation & LOCK_NB) != 0)
        flags |= LOCKFILE_FAIL_IMMEDIATELY;
    // Whole file: both halves of the 64-bit range.
    if (!::LockFileEx(handle, flags, 0, 0xFFFFFFFF, 0xFFFFFFFF, &overlapped)) {
        const DWORD error = ::GetLastError();
        errno = (error == ERROR_LOCK_VIOLATION || error == ERROR_SHARING_VIOLATION)
                    ? EBUSY
                    : (error == ERROR_INVALID_HANDLE ? EBADF : EIO);
        return -1;
    }
    return 0;
}

// QFile::handle() is a HANDLE on Windows while sez_open() returns a CRT fd, so
// the value is classified in that order: a tracked descriptor is ours, anything
// else that Win32 recognises is a HANDLE.  A stale descriptor whose number
// happens to coincide with a live HANDLE is therefore treated as that HANDLE -
// flushing an unrelated object is harmless, an abort would not be.
inline int sez_fsync(qintptr fdOrHandle) {
    const intptr_t raw = static_cast<intptr_t>(fdOrHandle);
    if (raw == -1 || raw == 0) {
        errno = EBADF;
        return -1;
    }

    int crtFd = -1;
    // Qt 5 on Windows returns a CRT file descriptor from QFile::handle(),
    // while other callers pass a Win32 HANDLE. A small live descriptor is
    // treated as a CRT fd even if it was opened by Qt rather than sez_open().
    if (raw > 0 && raw < static_cast<intptr_t>(sez7_posix::kMaxTrackedFd)) {
        if (_get_osfhandle(static_cast<int>(raw)) != -1)
            crtFd = static_cast<int>(raw);
        else if (sez7_posix::trackedFd(static_cast<int>(raw)))
            crtFd = static_cast<int>(raw);
    }

    HANDLE handle = nullptr;
    if (crtFd >= 0) {
        const intptr_t osHandle = _get_osfhandle(crtFd);
        if (osHandle == -1) {
            errno = EBADF;
            return -1;
        }
        handle = reinterpret_cast<HANDLE>(osHandle);
    } else {
        // Only a disk handle can be a file this layer is asked to flush; a
        // character device, pipe or invalid handle is a stale descriptor or
        // simply not a file.
        if (::GetFileType(reinterpret_cast<HANDLE>(raw)) != FILE_TYPE_DISK) {
            errno = EBADF;
            return -1;
        }
        handle = reinterpret_cast<HANDLE>(raw);
    }

    BY_HANDLE_FILE_INFORMATION info;
    ::ZeroMemory(&info, sizeof(info));
    if (::GetFileInformationByHandle(handle, &info) &&
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
        return 0; // directories carry no buffered data to flush

    if (crtFd >= 0) {
        if (_commit(crtFd) == 0)
            return 0;
        // _commit() cannot flush a handle that was opened read-only; POSIX
        // treats fsync() on such a descriptor as a successful no-op.
        if (::GetLastError() == ERROR_ACCESS_DENIED)
            return 0;
        errno = EBADF;
        return -1;
    }
    if (!::FlushFileBuffers(handle)) {
        if (::GetLastError() == ERROR_ACCESS_DENIED)
            return 0; // read-only handle: nothing can be buffered
        return sez7_posix::fail(::GetLastError());
    }
    return 0;
}

inline int sez_fchmod(qintptr, int) {
    return 0; // NTFS has no POSIX permission bits
}

inline int sez_fchown(qintptr, int, int) {
    return 0; // no uid/gid ownership on NTFS
}

inline long long sez_flistxattr(int, char*, unsigned long long) {
    return 0; // no POSIX extended attributes on NTFS
}

// ---------------------------------------------------------------------------
// Namespace mutations
// ---------------------------------------------------------------------------
inline int sez_mkdir(const char* utf8path, int mode) {
    (void)mode; // NTFS has no permission bits; the directory inherits its parent
    std::wstring path;
    if (!sez7_posix::preparePath(utf8path, path))
        return -1;
    if (_wmkdir(path.c_str()) != 0) {
        if (errno == 0)
            errno = EIO;
        return -1;
    }
    return 0;
}

inline int sez_rmdir(const char* utf8path) {
    std::wstring path;
    if (!sez7_posix::preparePath(utf8path, path))
        return -1;
    if (_wrmdir(path.c_str()) != 0) {
        if (errno == 0)
            errno = EIO;
        return -1;
    }
    return 0;
}

inline int sez_unlink(const char* utf8path) {
    std::wstring path;
    if (!sez7_posix::preparePath(utf8path, path))
        return -1;
    if (_wunlink(path.c_str()) != 0) {
        if (errno == 0)
            errno = EIO;
        return -1;
    }
    return 0;
}

inline int sez_unlinkat(int dirfd, const char* name, int flags) {
    std::string path;
    if (!sez7_posix::atPath(dirfd, name, path))
        return -1;
    return ((flags & AT_REMOVEDIR) != 0) ? sez_rmdir(path.c_str()) : sez_unlink(path.c_str());
}

inline int sez_rename(const char* from, const char* to) {
    std::wstring oldPath;
    std::wstring newPath;
    if (!sez7_posix::preparePath(from, oldPath))
        return -1;
    if (!sez7_posix::preparePath(to, newPath))
        return -1;
    if (!::MoveFileExW(oldPath.c_str(), newPath.c_str(), MOVEFILE_REPLACE_EXISTING))
        return sez7_posix::fail(::GetLastError());
    return 0;
}

// Only AT_FDCWD is accepted (the worker always passes it); RENAME_NOREPLACE is
// honoured by a move that refuses to replace, everything else is reported as
// unsupported instead of being silently downgraded to a replacing rename.
inline int sez_renameat2(int olddirfd, const char* oldname, int newdirfd, const char* newname,
                         unsigned int flags) {
    if (olddirfd != AT_FDCWD || newdirfd != AT_FDCWD) {
        errno = EINVAL;
        return -1;
    }
    if ((flags & ~static_cast<unsigned int>(RENAME_NOREPLACE)) != 0) {
        errno = EINVAL;
        return -1;
    }
    std::wstring oldPath;
    std::wstring newPath;
    if (!sez7_posix::preparePath(oldname, oldPath))
        return -1;
    if (!sez7_posix::preparePath(newname, newPath))
        return -1;

    if ((flags & RENAME_NOREPLACE) != 0) {
        const DWORD existing = ::GetFileAttributesW(newPath.c_str());
        if (existing != INVALID_FILE_ATTRIBUTES) {
            errno = EEXIST;
            return -1;
        }
        if (::MoveFileExW(oldPath.c_str(), newPath.c_str(), 0))
            return 0;
        const DWORD error = ::GetLastError();
        if (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS) {
            errno = EEXIST;
            return -1;
        }
        return sez7_posix::fail(error);
    }
    if (!::MoveFileExW(oldPath.c_str(), newPath.c_str(), MOVEFILE_REPLACE_EXISTING))
        return sez7_posix::fail(::GetLastError());
    return 0;
}

// ---------------------------------------------------------------------------
// Identity and access
// ---------------------------------------------------------------------------
inline int sez_geteuid(void) {
    return 0; // a single implicit owner on NTFS
}

inline int sez_access(const char* utf8path, int mode) {
    std::wstring path;
    if (!sez7_posix::preparePath(utf8path, path))
        return -1;
    const DWORD attributes = ::GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES)
        return sez7_posix::fail(::GetLastError());
    if ((mode & W_OK) != 0 && (attributes & FILE_ATTRIBUTE_READONLY) != 0) {
        errno = EACCES;
        return -1;
    }
    // X_OK: Windows has no executable bit, an existing object is callable
    // through its association, so existence is the whole answer.
    return 0;
}

inline int sez_dup(int fd) {
    if (!sez7_posix::trackedFd(fd)) {
        errno = EBADF;
        return -1;
    }
    const int copy = _dup(fd);
    if (copy == -1) {
        if (errno == 0)
            errno = EBADF;
        return -1;
    }
    sez7_posix::trackFd(copy);
    return copy;
}

// ---------------------------------------------------------------------------
// Directory iteration
// ---------------------------------------------------------------------------
struct SezDir {
    HANDLE find = INVALID_HANDLE_VALUE;
    WIN32_FIND_DATAW data;
    struct dirent entry;
    bool pending = false; // data holds an entry that has not been returned yet
    bool done = false;
    int fd = -1;      // set by sez_fdopendir()
    bool ownsFd = false;
};

inline DIR* sez_opendir(const char* utf8path) {
    std::wstring path;
    if (!sez7_posix::preparePath(utf8path, path))
        return nullptr;
    if (path.empty() || path[path.size() - 1] != L'\\')
        path.push_back(L'\\');
    path.push_back(L'*');

    SezDir* dir = new (std::nothrow) SezDir();
    if (dir == nullptr) {
        errno = ENOMEM;
        return nullptr;
    }
    ::ZeroMemory(&dir->data, sizeof(dir->data));
    ::ZeroMemory(&dir->entry, sizeof(dir->entry));

    dir->find = ::FindFirstFileExW(path.c_str(), FindExInfoBasic, &dir->data,
                                   FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (dir->find == INVALID_HANDLE_VALUE) {
        const DWORD error = ::GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_NO_MORE_FILES) {
            dir->done = true; // a valid, empty directory
            return dir;
        }
        delete dir;
        sez7_posix::fail(error);
        return nullptr;
    }
    dir->pending = true;
    return dir;
}

inline struct dirent* sez_readdir(DIR* dir) {
    if (dir == nullptr) {
        errno = EBADF;
        return nullptr;
    }
    for (;;) {
        if (dir->done) {
            errno = 0;
            return nullptr;
        }
        if (!dir->pending) {
            if (!::FindNextFileW(dir->find, &dir->data)) {
                const DWORD error = ::GetLastError();
                dir->done = true;
                if (error == ERROR_NO_MORE_FILES)
                    errno = 0;
                else
                    sez7_posix::fail(error);
                return nullptr;
            }
        }
        dir->pending = false;
        const wchar_t* name = dir->data.cFileName;
        if (name[0] == L'.' && (name[1] == L'\0' || (name[1] == L'.' && name[2] == L'\0')))
            continue; // "." and ".."
        std::wstring wide(name);
        std::string utf8;
        if (!sez7_posix::wideToUtf8(wide, utf8) || utf8.size() >= sizeof(dir->entry.d_name))
            continue; // unconvertible or longer than the POSIX buffer: skip it
        std::memcpy(dir->entry.d_name, utf8.c_str(), utf8.size());
        dir->entry.d_name[utf8.size()] = '\0';
        return &dir->entry;
    }
}

inline int sez_closedir(DIR* dir) {
    if (dir == nullptr) {
        errno = EBADF;
        return -1;
    }
    if (dir->find != INVALID_HANDLE_VALUE)
        ::FindClose(dir->find);
    int result = 0;
    if (dir->ownsFd && dir->fd != -1) {
        sez7_posix::untrackFd(dir->fd);
        if (_close(dir->fd) != 0) {
            errno = EBADF;
            result = -1;
        }
    }
    delete dir;
    return result;
}

inline DIR* sez_fdopendir(int fd) {
    HANDLE handle = nullptr;
    if (!sez7_posix::handleFromFd(fd, &handle))
        return nullptr;
    std::wstring path;
    std::string utf8;
    if (!sez7_posix::pathFromHandle(handle, path))
        return nullptr;
    if (!sez7_posix::wideToUtf8(path, utf8))
        return nullptr;
    DIR* dir = sez_opendir(utf8.c_str());
    if (dir == nullptr)
        return nullptr;
    // The descriptor stays owned by the stream and is closed with it.
    dir->fd = fd;
    dir->ownsFd = true;
    return dir;
}

// ---------------------------------------------------------------------------
// Process-level no-ops
// ---------------------------------------------------------------------------
inline int sez_sleep(unsigned seconds) {
    ::Sleep(seconds * 1000u);
    return 0;
}

inline int sez_prctl(int, unsigned long, ...) {
    return 0; // PR_SET_DUMPABLE and friends have no Windows counterpart
}

inline int sez_umask(int mask) {
    static int current = 0;
    const int previous = current;
    current = mask & 0777;
    return previous;
}

inline int sez_kill(int, int) {
    errno = ENOSYS;
    return -1; // no signal delivery; callers must use a Windows liveness check
}

// ---------------------------------------------------------------------------
// POSIX names (global inline forwarders)
// ---------------------------------------------------------------------------
// Only the names the CRT does not declare with an identical signature can be
// provided as definitions: the compiler prefers the CRT's dllimport declaration
// over a local definition of the same signature, so open/close/access/unlink/
// dup/rmdir/rename are handled at the end of this section instead.
#ifndef SEZ7_POSIX_NO_SHORT_NAMES

inline int stat(const char* utf8path, SezStat* out) { return sez_stat(utf8path, out); }
inline int lstat(const char* utf8path, SezStat* out) { return sez_lstat(utf8path, out); }
inline int fstat(int fd, SezStat* out) { return sez_fstat(fd, out); }
inline int fstatat(int dirfd, const char* name, SezStat* out, int flags) {
    return sez_fstatat(dirfd, name, out, flags);
}
inline int openat(int dirfd, const char* name, int flags, ...) {
    return sez_openat(dirfd, name, flags);
}
inline int unlinkat(int dirfd, const char* name, int flags) {
    return sez_unlinkat(dirfd, name, flags);
}
inline int flock(int fd, int operation) { return sez_flock(fd, operation); }
inline int fsync(qintptr fdOrHandle) { return sez_fsync(fdOrHandle); }
inline int fchmod(qintptr fdOrHandle, int mode) { return sez_fchmod(fdOrHandle, mode); }
inline int fchown(qintptr fdOrHandle, int uid, int gid) {
    return sez_fchown(fdOrHandle, uid, gid);
}
// mkdir() keeps its POSIX arity: the CRT's mkdir(const char*) is a different
// signature, so calls with a mode resolve to this overload.
inline int mkdir(const char* utf8path, int mode) { return sez_mkdir(utf8path, mode); }
inline int renameat2(int olddirfd, const char* oldname, int newdirfd, const char* newname,
                     unsigned int flags) {
    return sez_renameat2(olddirfd, oldname, newdirfd, newname, flags);
}
inline int geteuid(void) { return sez_geteuid(); }
inline DIR* opendir(const char* utf8path) { return sez_opendir(utf8path); }
inline struct dirent* readdir(DIR* dir) { return sez_readdir(dir); }
inline int closedir(DIR* dir) { return sez_closedir(dir); }
inline DIR* fdopendir(int fd) { return sez_fdopendir(fd); }
inline long long flistxattr(int fd, char* list, unsigned long long size) {
    return sez_flistxattr(fd, list, size);
}
inline int sleep(unsigned seconds) { return sez_sleep(seconds); }
inline int prctl(int option, unsigned long arg2, ...) { return sez_prctl(option, arg2); }
inline int umask(int mask) { return sez_umask(mask); }
inline int kill(int pid, int signal) { return sez_kill(pid, signal); }

#endif // SEZ7_POSIX_NO_SHORT_NAMES

// open/close/access/unlink/dup/rmdir come from corecrt_io.h and direct.h, and
// rename from stdio.h, as deprecated dllimport POSIX aliases.  A definition of
// the same signature cannot replace them, so a plain call silently gets the ANSI
// CRT entry point, which mangles non-ASCII paths.  Every call site in the worker
// uses the sez_* names for these.  A caller that owns all of its call sites and
// has no member functions with these names may opt in to macros instead:
#ifdef SEZ7_POSIX_MACRO_ALIASES
#  define open(...) sez_open(__VA_ARGS__)
#  define close(...) sez_close(__VA_ARGS__)
#  define access(...) sez_access(__VA_ARGS__)
#  define unlink(...) sez_unlink(__VA_ARGS__)
#  define dup(...) sez_dup(__VA_ARGS__)
#  define rmdir(...) sez_rmdir(__VA_ARGS__)
#  define rename(...) sez_rename(__VA_ARGS__)
#endif // SEZ7_POSIX_MACRO_ALIASES

#if defined(_MSC_VER)
#  pragma warning(pop)
#endif

// ===========================================================================
// POSIX: the real thing
// ===========================================================================
#else

#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/xattr.h>
#include <unistd.h>

#include <cerrno>
#include <cstdarg>
// rename() and renameat2() are declared in <stdio.h>, which none of the headers
// above guarantee; without it the wrappers below need an earlier stdio include
// (Qt happens to pull one in, a plain translation unit does not).
#include <cstdio>

using SezStat = struct stat;

inline int sez_stat(const char* path, SezStat* out) {
    return ::stat(path, out);
}

inline int sez_lstat(const char* path, SezStat* out) {
    return ::lstat(path, out);
}

inline int sez_fstat(int fd, SezStat* out) {
    return ::fstat(fd, out);
}

inline int sez_open(const char* path, int flags, ...) {
    if ((flags & O_CREAT) == 0)
        return ::open(path, flags);
    va_list args;
    va_start(args, flags);
    const int mode = va_arg(args, int);
    va_end(args);
    return ::open(path, flags, mode);
}

inline int sez_openat(int dirfd, const char* name, int flags, ...) {
    if ((flags & O_CREAT) == 0)
        return ::openat(dirfd, name, flags);
    va_list args;
    va_start(args, flags);
    const int mode = va_arg(args, int);
    va_end(args);
    return ::openat(dirfd, name, flags, mode);
}

inline int sez_close(int fd) {
    return ::close(fd);
}

inline int sez_flock(int fd, int operation) {
    return ::flock(fd, operation);
}

inline int sez_fsync(qintptr fdOrHandle) {
    return ::fsync(static_cast<int>(fdOrHandle));
}

inline int sez_fchmod(qintptr fdOrHandle, int mode) {
    return ::fchmod(static_cast<int>(fdOrHandle), static_cast<mode_t>(mode));
}

inline int sez_fchown(qintptr fdOrHandle, int uid, int gid) {
    return ::fchown(static_cast<int>(fdOrHandle), static_cast<uid_t>(uid),
                    static_cast<gid_t>(gid));
}

inline int sez_mkdir(const char* path, int mode) {
    return ::mkdir(path, static_cast<mode_t>(mode));
}

inline int sez_rmdir(const char* path) {
    return ::rmdir(path);
}

inline int sez_unlink(const char* path) {
    return ::unlink(path);
}

inline int sez_unlinkat(int dirfd, const char* name, int flags) {
    return ::unlinkat(dirfd, name, flags);
}

inline int sez_rename(const char* from, const char* to) {
    return ::rename(from, to);
}

inline int sez_renameat2(int olddirfd, const char* oldname, int newdirfd, const char* newname,
                         unsigned int flags) {
    return ::renameat2(olddirfd, oldname, newdirfd, newname, flags);
}

inline int sez_geteuid(void) {
    return static_cast<int>(::geteuid());
}

inline int sez_access(const char* path, int mode) {
    return ::access(path, mode);
}

inline int sez_dup(int fd) {
    return ::dup(fd);
}

inline DIR* sez_opendir(const char* path) {
    return ::opendir(path);
}

inline struct dirent* sez_readdir(DIR* dir) {
    return ::readdir(dir);
}

inline int sez_closedir(DIR* dir) {
    return ::closedir(dir);
}

inline DIR* sez_fdopendir(int fd) {
    return ::fdopendir(fd);
}

inline int sez_fstatat(int dirfd, const char* name, SezStat* out, int flags) {
    return ::fstatat(dirfd, name, out, flags);
}

inline long long sez_flistxattr(int fd, char* list, unsigned long long size) {
    return static_cast<long long>(::flistxattr(fd, list, static_cast<size_t>(size)));
}

inline int sez_sleep(unsigned seconds) {
    return ::sleep(seconds);
}

// Options that need a third argument (PR_SET_NAME, PR_SET_SECCOMP, ...) must be
// called through ::prctl directly; the worker only uses PR_SET_DUMPABLE.
inline int sez_prctl(int option, unsigned long arg2, ...) {
    return ::prctl(option, arg2);
}

inline int sez_umask(int mask) {
    return static_cast<int>(::umask(static_cast<mode_t>(mask)));
}

inline int sez_kill(int pid, int signal) {
    return ::kill(pid, signal);
}

#endif // _WIN32

#endif // SEZ7_POSIX_COMPAT_H