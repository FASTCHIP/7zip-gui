#ifndef SEZ7_WIN_FS_H
#define SEZ7_WIN_FS_H

// Win32 adapters for the POSIX file checks used by jobs.cpp and backend.cpp.
//
// Header-only and inline, so the build system stays untouched. The rules keep
// the guarantees of the POSIX code:
//   * never follow a symbolic link, junction or other reparse point -
//     FILE_FLAG_OPEN_REPARSE_POINT is the lstat() analogue;
//   * identify an object by (volume serial, file index) - the st_dev/st_ino
//     pair - plus its change time (the st_ctim analogue), never by its path;
//   * refuse to replace an existing name when publishing output.
// Everything is inside #ifdef _WIN32, so the header is inert elsewhere.

#ifdef _WIN32

#ifndef NOMINMAX
#  define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

// Defined by the SDK since Windows 10 1709; keep a fallback for older SDKs.
#ifndef SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE
#  define SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE 0x2
#endif

#include <QByteArray>
#include <QDir>
#include <QFileInfo>
#include <QString>
#include <QtGlobal>

#include <cstring>
#include <string>
#include <vector>

namespace Sez7 {
namespace winfs {

inline std::wstring wide(const QString &path) {
    return QDir::toNativeSeparators(path).toStdWString();
}

inline qint64 ticks(const FILETIME &time) {
    ULARGE_INTEGER value;
    value.LowPart = time.dwLowDateTime;
    value.HighPart = time.dwHighDateTime;
    return static_cast<qint64>(value.QuadPart);
}

// FILE_BASIC_INFO stores its timestamps as LARGE_INTEGER.
inline qint64 ticks(const LARGE_INTEGER &time) {
    return static_cast<qint64>(time.QuadPart);
}

// Result of a no-follow query: the subset of struct stat the callers use.
struct Info {
    bool ok = false;        // the path was opened and queried
    bool isDir = false;
    bool isReparse = false; // symlink, junction, mount point, OneDrive stub
    bool isDevice = false;
    DWORD links = 0;        // nNumberOfLinks (st_nlink)
    quint64 size = 0;
    quint64 volume = 0;     // volume serial number (st_dev)
    quint64 index = 0;      // file index (st_ino)
    qint64 lastWrite = 0;   // FILETIME ticks of the last write
    qint64 changeTime = 0;  // FILETIME ticks, closest analogue of st_ctim
};

// Fills Info from an already opened handle (never re-resolves the path).
inline Info infoFromHandle(HANDLE handle) {
    Info info;
    BY_HANDLE_FILE_INFORMATION basic{};
    if (::GetFileInformationByHandle(handle, &basic)) {
        info.ok = true;
        info.isDir = (basic.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        info.isReparse = (basic.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
        info.isDevice = (basic.dwFileAttributes & FILE_ATTRIBUTE_DEVICE) != 0;
        info.links = basic.nNumberOfLinks;
        info.size = (static_cast<quint64>(basic.nFileSizeHigh) << 32) | basic.nFileSizeLow;
        info.volume = basic.dwVolumeSerialNumber;
        info.index = (static_cast<quint64>(basic.nFileIndexHigh) << 32) | basic.nFileIndexLow;
        info.lastWrite = ticks(basic.ftLastWriteTime);
        info.changeTime = info.lastWrite;
    }
    // ChangeTime is the real st_ctim analogue and is available on Vista+.
    FILE_BASIC_INFO basicInfo{};
    if (::GetFileInformationByHandleEx(handle, FileBasicInfo, &basicInfo, sizeof(basicInfo)))
        info.changeTime = ticks(basicInfo.ChangeTime);
    return info;
}

// lstat(): opens the entry itself, so a link is reported instead of its target.
inline Info stat(const QString &path) {
    const std::wstring name = wide(path);
    if (name.empty())
        return Info();
    const HANDLE handle = ::CreateFileW(name.c_str(), FILE_READ_ATTRIBUTES,
                                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                        nullptr, OPEN_EXISTING,
                                        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                                        nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return Info();
    const Info info = infoFromHandle(handle);
    ::CloseHandle(handle);
    return info;
}

// Same object on disk: volume serial + file index, like st_dev + st_ino.
inline bool sameObject(const Info &first, const Info &second) {
    return first.ok && second.ok && first.volume == second.volume && first.index == second.index;
}

// Same object with the same size and change stamp: catches an in-place rewrite,
// not only a swap. NTFS may defer stamp updates, so identity is the primary
// signal; size and stamps are the best effort replacement for st_ctim.
inline bool sameObjectAndChangeTime(const Info &first, const Info &second) {
    return sameObject(first, second) && first.size == second.size &&
           first.lastWrite == second.lastWrite && first.changeTime == second.changeTime;
}

// What a staging directory may publish: a real directory, or a plain file with
// a single link and neither a reparse point nor a device attribute.
inline bool publishable(const Info &info) {
    return info.ok && !info.isReparse && !info.isDevice &&
           (info.isDir || info.links == 1);
}

// link()/symlink(): 0 on success, -1 on failure.
inline int createLink(const QString &target, const QString &linkPath, bool hard) {
    const std::wstring from = wide(target);
    const std::wstring to = wide(linkPath);
    if (from.empty() || to.empty())
        return -1;
    if (hard)
        return ::CreateHardLinkW(to.c_str(), from.c_str(), nullptr) ? 0 : -1;
    const Info source = stat(target);
    DWORD flags = source.isDir ? SYMBOLIC_LINK_FLAG_DIRECTORY : 0;
    if (::CreateSymbolicLinkW(to.c_str(), from.c_str(),
                              flags | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE))
        return 0;
    // Pre-1709 systems and older SDKs reject the unprivileged flag outright.
    if (::GetLastError() == ERROR_INVALID_PARAMETER &&
        ::CreateSymbolicLinkW(to.c_str(), from.c_str(), flags))
        return 0;
    return -1;
}

// renameat2(..., RENAME_NOREPLACE): 0 = moved, 1 = destination exists, -1 = other error.
inline int moveNew(const QString &source, const QString &dest) {
    const std::wstring from = wide(source);
    const std::wstring to = wide(dest);
    if (from.empty() || to.empty())
        return -1;

    const HANDLE handle = ::CreateFileW(from.c_str(), DELETE | SYNCHRONIZE | FILE_READ_ATTRIBUTES,
                                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle != INVALID_HANDLE_VALUE) {
        const DWORD nameBytes = static_cast<DWORD>(to.size() * sizeof(wchar_t));
        std::vector<char> buffer(sizeof(FILE_RENAME_INFO) + nameBytes);
        auto *rename = reinterpret_cast<FILE_RENAME_INFO *>(buffer.data());
        rename->ReplaceIfExists = FALSE;
        rename->RootDirectory = nullptr;
        rename->FileNameLength = nameBytes;
        std::memcpy(rename->FileName, to.c_str(), nameBytes);
        const BOOL renamed = ::SetFileInformationByHandle(handle, FileRenameInfo, rename,
                                                          static_cast<DWORD>(buffer.size()));
        const DWORD failure = ::GetLastError();
        ::CloseHandle(handle);
        if (renamed)
            return 0;
        if (failure != ERROR_NOT_SUPPORTED && failure != ERROR_INVALID_PARAMETER &&
            failure != ERROR_INVALID_FUNCTION)
            return QFileInfo::exists(dest) ? 1 : -1;
    }
    // Fallback: a rename that fails instead of replacing an existing name.
    if (::MoveFileExW(from.c_str(), to.c_str(), 0))
        return 0;
    return QFileInfo::exists(dest) ? 1 : -1;
}

enum class ReadStatus {
    Ok,
    Unreadable, // missing, a directory, a reparse point or a multiply-linked name
    TooLarge,
    Changed     // swapped or rewritten while it was being read
};

// open(O_RDONLY|O_NOFOLLOW) + fstat + read + lstat for a file we created.
inline ReadStatus readPrivateFile(const QString &path, qint64 limit, QByteArray *out) {
    if (!out)
        return ReadStatus::Unreadable;
    out->clear();
    const std::wstring name = wide(path);
    if (name.empty())
        return ReadStatus::Unreadable;

    const HANDLE handle = ::CreateFileW(name.c_str(), GENERIC_READ,
                                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                        nullptr, OPEN_EXISTING,
                                        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                                        nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return ReadStatus::Unreadable;

    const Info opened = infoFromHandle(handle);
    if (!opened.ok || opened.isDir || opened.isReparse || opened.isDevice || opened.links != 1) {
        ::CloseHandle(handle);
        return ReadStatus::Unreadable;
    }
    if (opened.size > static_cast<quint64>(limit)) {
        ::CloseHandle(handle);
        return ReadStatus::TooLarge;
    }

    QByteArray body(static_cast<int>(opened.size), '\0');
    quint64 done = 0;
    bool failed = false;
    while (done < opened.size) {
        const DWORD want = static_cast<DWORD>(qMin<quint64>(opened.size - done, 1u << 20));
        DWORD got = 0;
        if (!::ReadFile(handle, body.data() + done, want, &got, nullptr) || got == 0) {
            failed = true;
            break;
        }
        done += got;
    }
    ::CloseHandle(handle);
    if (failed || done != opened.size)
        return ReadStatus::Changed;

    // The name must still resolve to the very same object with the same change
    // stamp, otherwise the editor replaced or rewrote the copy meanwhile.
    if (!sameObjectAndChangeTime(stat(path), opened))
        return ReadStatus::Changed;
    *out = body;
    return ReadStatus::Ok;
}

} // namespace winfs
} // namespace Sez7

#endif // _WIN32

#endif // SEZ7_WIN_FS_H