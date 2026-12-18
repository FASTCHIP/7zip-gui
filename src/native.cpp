// Archive operations run outside the GUI. A line of JSON in each direction.
#include <QtCore>
#include "archivemask.h"
#include <QImageReader>
#include <QImage>
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <csignal>
#include <zstd.h>
#include "Common/MyWindows.h"
#include "Common/MyInitGuid.h"
#include "Common/MyCom.h"
#include "7zip/Archive/IArchive.h"
#include "7zip/IPassword.h"
#include "7zip/ICoder.h"
// POSIX surface for the worker: real POSIX on Linux, a Win32/CRT shim on Windows.
// Included after Qt, zstd and 7-Zip headers so the Windows headers it may pull in
// are already in place and cannot upset the Qt declarations above.
#include "posix_compat.h"
extern "C" HRESULT GetHashers(IHashers **);
extern "C" HRESULT GetNumberOfFormats(UInt32 *);
extern "C" HRESULT GetHandlerProperty2(UInt32, PROPID, PROPVARIANT *);
extern "C" HRESULT CreateObject(const GUID *, const GUID *, void **);
using Obj = QJsonObject;
using Arr = QJsonArray;
using Str = QString;
using List = QStringList;
namespace fs7 {
constexpr qint64 maxBytes = 16LL << 30;
static volatile sig_atomic_t stopped = 0;
static void stop(int) { stopped = 1; }
void check(bool ok, const char *why = "io") {
    if (stopped)
        throw "cancel";
    if (!ok)
        throw why;
}
// One worker handles one request. Remember files, not just names, across GUI prompts.
struct Stamp {
    SezStat value{};
    bool matches(const Str &path) const {
        SezStat now{};
        return !sez_lstat(path.toUtf8(), &now) && value.st_dev == now.st_dev && value.st_ino == now.st_ino &&
               value.st_size == now.st_size && value.st_ctim.tv_sec == now.st_ctim.tv_sec &&
               value.st_ctim.tv_nsec == now.st_ctim.tv_nsec;
    }
};
static QMap<Str, Stamp> inputs;
bool remember(const Str &path) {
    if (inputs.contains(path)) return inputs.value(path).matches(path);
    Stamp stamp;
    if (inputs.size() >= 50000 || sez_lstat(path.toUtf8(), &stamp.value) || !S_ISREG(stamp.value.st_mode))
        return false;
    inputs.insert(path, stamp);
    return true;
}
void verifyInputs() {
    for (auto it = inputs.cbegin(); it != inputs.cend(); ++it)
        check(it.value().matches(it.key()), "changed");
}
#include "workdir.inc"
Obj receive() {
    QByteArray data;
    char buf[8192];
    while (fgets(buf, sizeof buf, stdin)) {
        data += buf;
        check(data.size() < 8 * 1024 * 1024, "limit");
        if (data.endsWith('\n'))
            break;
    }
    check(!data.isEmpty(), "cancel");
    return QJsonDocument::fromJson(data).object();
}
void send(Obj o) {
    QByteArray bytes = QJsonDocument(o).toJson(QJsonDocument::Compact);
    fwrite(bytes.data(), 1, bytes.size(), stdout);
    puts("");
    fflush(stdout);
}
List strings(QJsonValue v) {
    List l;
    for (auto e : v.toArray())
        l << e.toString();
    return l;
}
void leaf(Str s) {
    check(!s.isEmpty() && s != "." && s != ".." && !s.contains('/') && !s.contains(QChar(0)), "path");
}
Str bn(Str p) { return QFileInfo(p).fileName(); }
bool exists(Str s) {
    QFileInfo f(s);
    return f.isSymLink() || f.exists();
}
// A symbolic link, a junction, a mount point or a cloud stub: an entry that
// redirects to another object. Qt's isSymLink() misses junctions on Windows,
// and a write through one lands outside the tree we were asked to fill, so the
// decision is made on the entry itself (lstat: the reparse point is opened, not
// followed).
bool linkAt(const Str &path) {
    SezStat st{};
    return !sez_lstat(path.toUtf8(), &st) && S_ISLNK(st.st_mode);
}
#ifdef _WIN32
// NTFS refuses some names, silently rewrites others (a trailing dot or space
// disappears), routes CON/NUL/COM1 to devices and treats A.txt and a.txt as one
// file. A member name is therefore checked before the first byte is written.
bool legalWinPart(const Str &part) {
    static const QRegularExpression invalid(
        R"rx([<>:"/\\|?*\x00-\x1f]|[. ]$|^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(\..*)?$)rx",
        QRegularExpression::CaseInsensitiveOption);
    return !part.isEmpty() && !invalid.match(part).hasMatch();
}
#endif
struct Prop : PROPVARIANT {
    Prop() : PROPVARIANT{} {}
    // On Windows the SDK declares VariantClear(VARIANTARG *), a distinct type from
    // PROPVARIANT though with the same layout, so use the PROPVARIANT entry point.
    ~Prop() {
#ifdef _WIN32
        PropVariantClear(this);
#else
        VariantClear(this);
#endif
    }
    Str text() const { return vt == VT_BSTR ? Str::fromWCharArray(bstrVal, SysStringLen(bstrVal)) : Str(); }
};
class Input final : public IInStream, public CMyUnknownImp {
    Z7_IFACES_IMP_UNK_1(IInStream)
    Z7_IFACE_COM7_IMP(ISequentialInStream)
  public:
    QFile f;
};
Z7_COM7F_IMF(Input::Read(void *data, UInt32 len, UInt32 *got)) {
    auto n = f.read(static_cast<char *>(data), len);
    if (got)
        *got = n < 0 ? 0 : n;
    return n < 0 || stopped ? E_ABORT : S_OK;
}
Z7_COM7F_IMF(Input::Seek(Int64 n, UInt32 origin, UInt64 *pos)) {
    qint64 base = origin == 0 ? 0 : origin == 1 ? f.pos() : f.size();
    if (origin > 2 || base < 0 || n < -base || n > INT64_MAX - base || !f.seek(base + n))
        return E_FAIL;
    if (pos)
        *pos = f.pos();
    return S_OK;
}
static bool passwordRequested = false;
static bool passwordTried = false;
struct Secret {
    Str pw;
    HRESULT provide(BSTR *value) {
        passwordTried = true;
        if (pw.isEmpty()) {
            passwordRequested = true;
            return E_ABORT;
        }
        *value = SysAllocString(pw.toStdWString().c_str());
        return *value ? S_OK : E_FAIL;
    }
};
class Opening final : public IArchiveOpenCallback,
                      public IArchiveOpenVolumeCallback,
                      public ICryptoGetTextPassword,
                      public CMyUnknownImp,
                      public Secret {
    Z7_IFACES_IMP_UNK_3(IArchiveOpenCallback, IArchiveOpenVolumeCallback, ICryptoGetTextPassword)
  public:
    Str file;
};
Z7_COM7F_IMF(Opening::SetTotal(const UInt64 *, const UInt64 *)) { return stopped ? E_ABORT : S_OK; }
Z7_COM7F_IMF(Opening::SetCompleted(const UInt64 *, const UInt64 *)) { return stopped ? E_ABORT : S_OK; }
Z7_COM7F_IMF(Opening::GetProperty(PROPID id, PROPVARIANT *v)) {
    v->vt = VT_EMPTY;
    if (id == kpidName) {
        v->bstrVal = SysAllocString(bn(file).toStdWString().c_str());
        v->vt = VT_BSTR;
    }
    if (id == kpidSize) {
        v->uhVal.QuadPart = QFileInfo(file).size();
        v->vt = VT_UI8;
    }
    return S_OK;
}
Z7_COM7F_IMF(Opening::GetStream(const wchar_t *name, IInStream **stream)) {
    *stream = nullptr;
    Str next = Str::fromWCharArray(name);
    static const QRegularExpression tail("(?:\\.part[0-9]+\\.rar|\\.rar|\\.r[0-9]+|\\.zip|\\.z[0-9]+)$",
                                         QRegularExpression::CaseInsensitiveOption);
    if (next.contains('/') || next.contains('\\') || !tail.match(next).hasMatch() ||
        !tail.match(bn(file)).hasMatch() || Str(next).remove(tail) != bn(file).remove(tail))
        return S_FALSE;
    QFileInfo info(QFileInfo(file).absolutePath() + "/" + next);
    if (!info.isFile() || info.isSymLink() || !remember(info.absoluteFilePath()))
        return S_FALSE;
    auto *p = new Input;
    CMyComPtr<IInStream> input = p;
    p->f.setFileName(info.absoluteFilePath());
    if (!p->f.open(QIODevice::ReadOnly))
        return S_FALSE;
    *stream = input.Detach();
    return S_OK;
}
Z7_COM7F_IMF(Opening::CryptoGetTextPassword(BSTR *v)) { return provide(v); }
struct Entry {
    Str path;
    bool folder = false, link = false, encrypted = false;
    qint64 size = -1, mtime = 0;
};
#ifdef _WIN32
// Case-folded identity of every member and of every implicit parent: two
// spellings would be one file on NTFS, so the pair is refused instead of one
// silently replacing the other. Nothing is written before this returns.
void checkWinNames(const QVector<Entry> &entries, const QVector<UInt32> &indices) {
    QMap<Str, Str> folded;
    for (auto index : indices) {
        const Str &path = entries.at(int(index)).path;
        Str prefix;
        for (const auto &part : path.split('/')) {
            check(legalWinPart(part), "path");
            if (!prefix.isEmpty()) prefix += '/';
            prefix += part;
            const Str key = prefix.toCaseFolded();
            auto it = folded.find(key);
            if (it == folded.end()) folded.insert(key, prefix);
            else check(it.value() == prefix, "occupied");
        }
    }
}
#endif
// Single pass through the same bounded decoder as Test. No data is written
// to disk and neither the query nor the text leaves the worker in results.
struct ArchiveFinder {
    Str query;
    Qt::CaseSensitivity comparison=Qt::CaseInsensitive;
    QVector<uint> mask;
    Arr matches;
    QByteArray bytes;
    int skipped=0;
    bool truncated=false;
    static constexpr qint64 fileLimit=1LL<<20;
    static constexpr qint64 scanLimit=64LL<<20;
    bool nameMatches(const Entry &e) const {
        if(mask.isEmpty()) return e.path.contains(query,comparison);
        Str path=e.path;
        while(path.endsWith(QLatin1Char('/')))path.chop(1);
        return archivemask::matches(mask,path.toUcs4(),[this](uint a,uint b){
            return a==b || (comparison==Qt::CaseInsensitive &&
                            QChar::toCaseFolded(a)==QChar::toCaseFolded(b));
        });
    }
    void match(const Entry &e){
        if(matches.size()>=1000){truncated=true;return;}
        matches.append(Obj{{"path",e.path},{"folder",e.folder},{"size",qMax(0LL,e.size)}});
    }
    void examine(const Entry &e){
        if(bytes.contains('\0')){++skipped;return;}
        const auto text=Str::fromUtf8(bytes.constData(),bytes.size());
        const int bom=bytes.startsWith("\xef\xbb\xbf")?3:0;
        if(text.toUtf8()!=bytes.mid(bom)){++skipped;return;}
        if(text.contains(query,comparison))match(e);
    }
    Obj result() const {return {{"matches",matches},{"skipped",skipped},{"truncated",truncated}};}
};
class Output final : public ISequentialOutStream, public CMyUnknownImp {
  public:
    Z7_IFACES_IMP_UNK_1(ISequentialOutStream)
  public:
    QFile f;
    qint64 *budget = nullptr;
    qint64 remaining = 0;
    bool discard = false;
    QCryptographicHash *hash = nullptr;
    bool *overflow = nullptr;
    QByteArray *preview = nullptr;
};
Z7_COM7F_IMF(Output::Write(const void *data, UInt32 len, UInt32 *written)) {
    if (written)
        *written = 0;
    if (stopped)
        return E_ABORT;
    if (len > *budget || len > remaining) {
        *overflow = true;
        return E_ABORT;
    }
    if (!discard && f.write(static_cast<const char *>(data), len) != len)
        return E_FAIL;
    if (preview && len) preview->append(static_cast<const char *>(data), int(len));
    if (hash && len) hash->addData(static_cast<const char *>(data), int(len));
    *budget -= len;
    remaining -= len;
    if (written)
        *written = len;
    return S_OK;
}
class Extract final : public IArchiveExtractCallback,
                      public ICryptoGetTextPassword,
                      public CMyUnknownImp,
                      public Secret {
    Z7_IFACES_IMP_UNK_2(IArchiveExtractCallback, ICryptoGetTextPassword)
    Z7_IFACE_COM7_IMP(IProgress)
  public:
    QVector<Entry> entries;
    Str base;
    qint64 budget = maxBytes;
    bool bad = false, overflow = false;
    QByteArray *preview = nullptr;
    QMap<Str,QByteArray> *hashes = nullptr;
    ArchiveFinder *finder = nullptr;
    QCryptographicHash digest{QCryptographicHash::Sha256};
    int currentIndex = -1;
    int wanted = -1;
    int last = -1;
    UInt64 total = 0;
    CMyComPtr<ISequentialOutStream> current;
};
Z7_COM7F_IMF(Extract::CryptoGetTextPassword(BSTR *v)) { return provide(v); }
Z7_COM7F_IMF(Extract::SetTotal(UInt64 n)) {
    total = n;
    return S_OK;
}
Z7_COM7F_IMF(Extract::SetCompleted(const UInt64 *n)) {
    if (n && total && *n <= total) {
        int pct = int(100.0 * (*n) / total);
        if (last != pct) {
            send({{"progress",pct},{"processed",double(*n)},{"total",double(total)}});
            last = pct;
        }
    }
    return stopped ? E_ABORT : S_OK;
}
Z7_COM7F_IMF(Extract::GetStream(UInt32 i, ISequentialOutStream **out, Int32 mode)) {
    *out = nullptr;
    current.Release();
    if (stopped || i >= UInt32(entries.size()))
        return E_ABORT;
    if (mode != NArchive::NExtract::NAskMode::kExtract)
        return S_OK;
    if (preview && i != UInt32(wanted)) return E_ABORT;
    const Entry &e = entries.at(i);
    Str path = base + "/" + e.path;
    if (!base.isEmpty() && !QDir().mkpath(e.folder ? path : QFileInfo(path).absolutePath()))
        return E_FAIL;
    if (e.folder)return S_OK;
    if(finder){
        if(e.link||e.size<0||e.size>ArchiveFinder::fileLimit)return E_ABORT;
        currentIndex=int(i);finder->bytes.clear();
    }
    auto *p = new Output;
    current = p;
    p->preview = finder ? &finder->bytes : preview;
    if (hashes) { currentIndex=int(i); digest.reset(); p->hash=&digest; }
    p->budget = &budget;
    p->remaining = e.size < 0 ? budget : e.size;
    p->overflow = &overflow;
    p->discard = base.isEmpty();
    p->f.setFileName(path);
    if (!p->discard && !p->f.open(QIODevice::NewOnly | QIODevice::WriteOnly))
        return E_FAIL;
    *out = p;
    (*out)->AddRef();
    return S_OK;
}
Z7_COM7F_IMF(Extract::PrepareOperation(Int32)) { return S_OK; }
Z7_COM7F_IMF(Extract::SetOperationResult(Int32 res)) {
    if (res != 0)
        bad = true;
    if (current) {
        auto *p = static_cast<Output *>((ISequentialOutStream *)current);
        if (hashes) {
            if(p->remaining!=0 || currentIndex<0)bad=true;
            else hashes->insert(entries.at(currentIndex).path,digest.result());
        }
        if(finder && !bad){
            if(p->remaining!=0 || currentIndex<0)bad=true;
            else finder->examine(entries.at(currentIndex));
        }
        if (!p->discard && !p->f.flush())
            bad = true;
        p->f.close();
        current.Release();
    }
    return bad ? E_FAIL : S_OK;
}
struct Archive {
    Str format;
    QSet<Str> methods;
    CMyComPtr<IInArchive> a;
    QVector<Entry> entries;
    ~Archive() {
        close();
    }
    void close() {
        if (a) {
            a->Close();
            a.Release();
        }
    }
    void open(Str file, Str pw, int count, bool tarOnly = false, bool nested = false) {
        auto *in = new Input;
        CMyComPtr<IInStream> input = in;
        in->f.setFileName(file);
#ifdef _WIN32
        const int inFd = ::sez_open(file.toUtf8(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
        check(inFd >= 0 && in->f.open(inFd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle));
#else
        check(in->f.open(QIODevice::ReadOnly));
#endif
        auto *cb = new Opening;
        cb->file = file;
        cb->pw = pw;
        CMyComPtr<IArchiveOpenCallback> callback = cb;
        UInt32 n = 0;
        check(GetNumberOfFormats(&n) == S_OK, "backend");
        Str ext = QFileInfo(file).suffix().toLower();
        if(ext=="run"||ext=="exe")ext="7z"; // inspect the embedded stream; never execute inputs
        QList<UInt32> order;
        using namespace NArchive::NHandlerPropID;
        for (UInt32 i = 0; i < n; ++i) {
            Prop p;
            GetHandlerProperty2(i, kExtension, &p);
            auto formats = p.text().split(' ');
            if (tarOnly && !formats.contains("tar")) continue;
            if (formats.contains(ext) && !ext.isEmpty())
                order.prepend(i);
            else if (formats.contains("7z") || formats.contains("zip") || formats.contains("rar") ||
                     formats.contains("tar") || (nested && (formats.contains("ext4") || formats.contains("fat") ||
                     formats.contains("ntfs") || formats.contains("gpt") || formats.contains("mbr") || formats.contains("cpio"))))
                order.append(i);
        }
        for (auto i : order) {
            Prop id;
            GetHandlerProperty2(i, kClassID, &id);
            if (id.vt != VT_BSTR || SysStringByteLen(id.bstrVal) != sizeof(GUID))
                continue;
            GUID guid;
            memcpy(&guid, id.bstrVal, sizeof guid);
            IInArchive *raw = nullptr;
            if (CreateObject(&guid, &IID_IInArchive, (void **)&raw) != S_OK)
                continue;
            a.Attach(raw);
            check(in->f.seek(0));
            UInt64 scan = 1 << 22;
            auto result = a->Open(input, &scan, callback);
            if (result == S_OK) {
                Prop kind;
                if(GetHandlerProperty2(i,NArchive::NHandlerPropID::kName,&kind)==S_OK)format=kind.text().left(40);
                break;
            }
            a->Close();
            a.Release();
            if (result == E_ABORT)
                break;
        }
        check(a != nullptr, passwordRequested ? "password" : "backend");
        check(a->GetNumberOfItems(&n) == S_OK, "listing");
        check(n <= UInt32(count), "limit");
        QSet<Str> seen;
        seen.reserve(int(n));entries.reserve(int(n));
        int chars = 0;
        for (UInt32 i = 0; i < n; i++) {
            Entry e;
            auto get = [&](PROPID k, Prop &v) { check(a->GetProperty(i, k, &v) == S_OK, "listing"); };
            Prop path, dir, size, sy, hard, anti, enc, mtime, mode;
            if(methods.size()<32){
                Prop method;
                if(a->GetProperty(i,kpidMethod,&method)==S_OK&&!method.text().isEmpty())methods.insert(method.text().left(120));
            }
            get(kpidPath, path);
            get(kpidIsDir, dir);
            get(kpidSize, size);
            get(kpidSymLink, sy);
            get(kpidHardLink, hard);
            get(kpidIsAnti, anti);
            get(kpidEncrypted, enc);
            get(kpidMTime, mtime);
            get(kpidPosixAttrib, mode);
            e.path = path.text();
#ifdef _WIN32
            // 7-Zip exposes item paths with backslash separators on Windows.
            // Archive member names and the JSON protocol always use '/'.
            e.path.replace(QLatin1Char('\\'), QLatin1Char('/'));
#endif
            if (e.path.isEmpty() && n == 1)
                e.path = QFileInfo(file).completeBaseName();
            while (e.path.startsWith("./"))
                e.path.remove(0, 2);
            e.folder = dir.vt == VT_BOOL && dir.boolVal;
            e.encrypted = enc.vt == VT_BOOL && enc.boolVal;
            e.link = !sy.text().isEmpty() || !hard.text().isEmpty() || (anti.vt == VT_BOOL && anti.boolVal) ||
                     (mode.vt == VT_UI4 && S_ISLNK(mode.ulVal));
            if (e.folder)
                e.size = 0;
            else if (size.vt == VT_UI8) {
                check(size.uhVal.QuadPart <= INT64_MAX, "limit");
                e.size = size.uhVal.QuadPart;
            } else if (size.vt == VT_UI4)
                e.size = size.ulVal;
            if (mtime.vt == VT_FILETIME)
                e.mtime =
                    qint64(((quint64(mtime.filetime.dwHighDateTime) << 32) | mtime.filetime.dwLowDateTime) /
                           10000000) -
                    11644473600LL;
            check(e.path.size() <= 4096 && (chars += e.path.size()) <= 4000000 && e.path.count('/') < 128,
                  "limit");
            check(!e.path.isEmpty()&&!e.path.contains(QChar(0)),"path");
            for(int start=0;;){
                int slash=e.path.indexOf('/',start);
                const int end=slash<0?e.path.size():slash;
                auto part=e.path.midRef(start,end-start);
                check(!part.isEmpty()&&part!="."&&part!="..","path");
                if(slash<0)break;
                start=slash+1;
            }
            check(!seen.contains(e.path), "path");
            seen.insert(e.path);
            entries.append(e);
        }
    }
    Obj search(const Obj &r,const Str &pw,qint64 cap,const Str &source){
        ArchiveFinder f;
        f.query=r["query"].toString();
        check(!f.query.trimmed().isEmpty() && f.query.size()<=256 && !f.query.contains(QChar(0)) &&
              (!r.contains("content")||r["content"].isBool()) &&
              (!r.contains("caseSensitive")||r["caseSensitive"].isBool()) &&
              (!r.contains("wildcard")||r["wildcard"].isBool()),"query");
        if(r["caseSensitive"].toBool())f.comparison=Qt::CaseSensitive;
        const bool content=r["content"].toBool();
        // Wildcards describe names only: the contents scan stays literal.
        if(r["wildcard"].toBool()) {
            check(!content,"query");
            f.mask=f.query.toUcs4();
        }
        // The cursor points at the first unreported matching entry, not a
        // count of hits. Bind it to the exact container, query and revision.
        const auto cursorAt=[&](int i){
            const Arr key{source,r["paths"].toArray(),r["chain"].toArray(),r["outer"].toBool(),
                          f.query,r["caseSensitive"].toBool(),r["wildcard"].toBool(),i};
            const auto payload=QJsonDocument(key).toJson(QJsonDocument::Compact);
            return Str::number(i)+":"+Str::fromLatin1(QCryptographicHash::hash(payload,QCryptographicHash::Sha256).toHex());
        };
        int start=0;
        if(r.contains("cursor")){
            const auto token=r["cursor"].toString();
            const int sep=token.indexOf(':');
            check(!content&&sep>0&&sep<=6&&token.size()==sep+65,"query");
            bool valid=false;start=token.left(sep).toInt(&valid);
            check(valid&&start>=1000&&start<200000,"query");
            check(token==cursorAt(start)&&start<entries.size()&&f.nameMatches(entries.at(start)),"changed");
        }
        QVector<UInt32> indices;
        const auto budget=qMin(cap,ArchiveFinder::scanLimit);
        qint64 left=budget;
        for(int i=start;i<entries.size();++i){
            check(true);
            const auto &e=entries.at(i);
            if(!content){
                if(f.nameMatches(e))f.match(e);
                if(f.truncated){auto page=f.result();page["next"]=cursorAt(i);return page;}
                continue;
            }
            if(e.folder)continue;
            // Include solid-block neighbours in the ceiling even when a file
            // is skipped. Do not decode unknown-length streams for search.
            check(e.size>=0 && e.size<=left,"limit");left-=e.size;
            if(e.link||e.size>ArchiveFinder::fileLimit){++f.skipped;continue;}
            check(!e.encrypted||!pw.isEmpty(),"password");
            indices.append(UInt32(i));
        }
        if(!indices.isEmpty()){
            auto *out=new Extract;
            CMyComPtr<IArchiveExtractCallback> callback=out;
            out->entries=entries;out->pw=pw;out->budget=budget;out->finder=&f;
            const auto rc=a->Extract(indices.constData(),indices.size(),0,callback);
            check(!out->overflow,"limit");
            check(rc==S_OK&&!out->bad,passwordRequested?"password":"backend");
        }
        return f.result();
    }
    void unpack(Str pw, Str base, List members, qint64 cap, int count, QByteArray *preview = nullptr, QMap<Str,QByteArray> *hashes = nullptr) {
        QVector<UInt32> indices;
        // Entries are already unique. Count only implicit ancestor directories
        // separately; avoid a second full table of paths for whole-archive tests.
        QSet<Str> parents;
        qint64 sum = 0;
        QSet<Str> selected(members.begin(), members.end());
        auto missing = selected;
        indices.reserve(entries.size());
        for (int i = 0; i < entries.size(); ++i) {
            const auto &e=entries.at(i);
            if(!selected.isEmpty()){
                bool include=false;
                for(int end=e.path.size();end>0;end=e.path.lastIndexOf('/',end-1)){
                    const Str key=e.path.left(end);
                    if(selected.contains(key)){missing.remove(key);include=true;}
                }
                if(!include)continue;
            }
            check(!e.link,"special");
            check(!e.encrypted || !pw.isEmpty(),"password");
            check(e.size<=cap-sum,"limit");
            if(e.size>0)sum+=e.size;
            for(int slash=e.path.lastIndexOf('/');slash>0;slash=e.path.lastIndexOf('/',slash-1)){
                const Str folder=e.path.left(slash);
                if(parents.contains(folder))break;
                parents.insert(folder);
                check(parents.size()<=count,"limit");
            }
            indices.append(i);
        }
        for(auto index:indices){
            const auto &e=entries.at(index);
            if(e.folder)parents.remove(e.path);else check(!parents.contains(e.path),"path");
        }
        check(indices.size()<=count-parents.size(),"limit");
        parents.clear();
        check(missing.isEmpty(), "changed");
#ifdef _WIN32
        // Nothing is written before the whole selection passes the Windows
        // name rules; base.isEmpty() means the data is only verified.
        if (!base.isEmpty()) checkWinNames(entries, indices);
#endif
        if (preview) {
            check(base.isEmpty() && members.size()==1 && indices.size()==1, "single");
            const auto &entry=entries.at(indices.first());
            check(!entry.folder && entry.path==members.first(), "single");
        }
        if (indices.isEmpty())
            return;
        auto *out = new Extract;
        CMyComPtr<IArchiveExtractCallback> callback = out;
        out->entries = entries;
        out->pw = pw;
        out->base = base;
        out->budget = cap;
        out->preview = preview;
        out->hashes = hashes;
        if (preview) out->wanted=int(indices.first());
        auto rc = a->Extract(indices.constData(), indices.size(), 0, callback);
        check(!out->overflow, "limit");
        check(rc == S_OK && !out->bad, passwordRequested ? "password" : "backend");
        if (preview) {
            auto size=entries.at(indices.first()).size;
            check(size<0 || size==preview->size(), "size");
        }
        if (base.isEmpty()) return; // Verify data and CRCs without writing files.
        for (auto i : indices) {
            const auto &e = entries.at(i);
            QFileInfo f(base + "/" + e.path);
            check(!f.isSymLink() && (e.folder ? f.isDir() : f.isFile() && (e.size < 0 || e.size == f.size())),
                  "size");
        }
    }
};

Str engine() {
#ifdef _WIN32
    return QCoreApplication::applicationDirPath() + "/7zz.exe";
#else
    return QCoreApplication::applicationDirPath() + "/7zz";
#endif
}
QByteArray run(List args, Str pw = {}, Str cwd = {}, qint64 total = -1, bool reopenProtected = false) {
    QProcess p;
    if (!cwd.isEmpty()) p.setWorkingDirectory(cwd);
    p.setStandardErrorFile(QProcess::nullDevice());
    p.start(engine(), args);
    check(p.waitForStarted(), "backend");
    if(!pw.isEmpty()){
        // An encrypted 7z update asks separately for the existing archive
        // and the output. Both prompts use the same private pipe, not argv.
        auto answer=pw.toUtf8()+"\n";
        p.write(answer);
        if(reopenProtected)p.write(answer);
        answer.fill(0);
    }
    p.closeWriteChannel();
    QByteArray data;
    int last=-1;
    // Handle the bundled CLI's progress records: horizontal-tab/backspace on
    // some platforms, carriage-return-delimited on Windows. Never forward file names.
    auto progress=[&]{
        if(total<0)return;
        data+=p.readAllStandardOutput();
        for (;;) {
            const int bs=data.indexOf('\b'), cr=data.indexOf('\r');
            if (bs<0 && cr<0)
                break;
            const int end = bs>=0 && (cr<0 || bs<cr) ? bs : cr;
            const auto part=data.left(end).trimmed();data.remove(0,end+1);
            int sep=part.indexOf('%');
            if(sep<1||sep>3)continue;
            bool ok=false;int pct=part.left(sep).toInt(&ok);
            if(!ok||pct<=last||pct>100)continue;
            last=pct;Obj record{{"progress",pct},{"estimated",true}};
            if(total>0){record["processed"]=double(total)*pct/100;record["total"]=total;}
            send(record);
        }
        if(data.size()>4096)data.clear();
    };
    while (!p.waitForFinished(100) && p.state() != QProcess::NotRunning) {
        progress();
        if (stopped || p.bytesAvailable() > 16000000) {
            p.kill();
            p.waitForFinished();
            check(false, "limit");
        }
    }
    check(p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0, "backend");
    progress();
    return total<0?p.readAllStandardOutput():QByteArray{};
}
List children(Str dir) {
    return QDir(dir).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
}
struct Publish {
    Str action;
    QSet<Str> sources;
    int skipped = 0;
    void put(Str src, Str dst) {
        check(true);
        QFileInfo f(dst);
        // A directory is merged into an existing directory only when the
        // existing name is that directory itself, never a link to another one.
        if (QFileInfo(src).isDir() && !linkAt(dst) && f.isDir()) {
            for (auto name : children(src))
                put(src + "/" + name, dst + "/" + name);
            return;
        }
        if (exists(dst)) {
            Stamp before;
            check(!sez_lstat(dst.toUtf8(), &before.value), "changed");
            Str choice = action;
            if (choice.isEmpty()) {
                send({{"conflict", dst}});
                auto r = receive();
                verifyInputs();
                choice = r["action"].toString();
                if (r["all"].toBool())
                    action = choice;
            }
            if (choice == "skip") {
                ++skipped;
                return;
            }
            if (choice == "replace") {
                check(before.matches(dst), "changed");
                f.refresh();
                check(!inputs.contains(f.absoluteFilePath()) && !linkAt(dst) && f.isFile() && QFileInfo(src).isFile() &&
                          !sources.contains(f.canonicalFilePath()),
                      "replace");
                check(sez_rename(src.toUtf8(), dst.toUtf8()) == 0);
                return;
            }
            check(choice == "rename", "cancel");
            int i = 0;
            do {
                dst = f.absolutePath() + "/" + f.completeBaseName() + Str(" (%1)").arg(++i) +
                      (f.suffix().isEmpty() ? Str() : "." + f.suffix());
            } while (exists(dst));
        }
        check(sez_renameat2(AT_FDCWD, src.toUtf8(), AT_FDCWD, dst.toUtf8(), RENAME_NOREPLACE) == 0);
    }
};
struct Meter {
    qint64 total;
    int last=-1;
    void update(qint64 bytes) {
        if(total<=0||bytes<0||bytes>total)return;
        int pct=int(100.0*bytes/total);
        if(pct!=last){send({{"progress",pct},{"processed",bytes},{"total",total}});last=pct;}
    }
};
void pump(QFile &from, QFile &to, qint64 &cap) {
    Meter meter{from.size()};
    while (!from.atEnd()) {
        auto b = from.read(262144);
        check(!b.isEmpty());
        check(b.size() <= cap, "limit");
        cap -= b.size();
        check(to.write(b) == b.size());
        meter.update(from.pos());
    }
}
// Raw split parts are not archives. Never overwrite or merge with an old sequence.
// Each rename is no-replace. A failure half way removes exactly the volumes
// this call published (inode verified), never a foreign file that appeared
// later. The publication is a compensating rollback, not an atomic swap.
void publishVolumes(const List &from, const List &to) {
    struct Moved { Str path; unsigned long long dev; unsigned long long ino; };
    QVector<Moved> moved;
    for (int i = 0; i < from.size(); ++i) {
        SezStat st{};
        check(!sez_lstat(from.at(i).toUtf8(), &st) && S_ISREG(st.st_mode), "sequence");
        if (sez_renameat2(AT_FDCWD, from.at(i).toUtf8(), AT_FDCWD, to.at(i).toUtf8(), RENAME_NOREPLACE)) {
            const int failure = errno;
            for (int j = moved.size() - 1; j >= 0; --j) {
                SezStat now{};
                if (!sez_lstat(moved[j].path.toUtf8(), &now) && S_ISREG(now.st_mode) &&
                    now.st_dev == moved[j].dev && now.st_ino == moved[j].ino)
                    sez_unlink(moved[j].path.toUtf8());
            }
            throw (failure == EEXIST || failure == ENOTEMPTY) ? "occupied" : "io";
        }
        moved.append({to.at(i), st.st_dev, st.st_ino});
    }
}
void parts(const Str &source, const Str &dest, const Str &stage, qint64 unit, bool join) {
    check(remember(source), "path");
    const Str name = bn(source);
    check(!join || name.endsWith(".001"), "firstPart");
    const Str stem = join ? name.chopped(4) : name;
    leaf(stem);
    const auto number = [stem](int n) { return stem + Str(".%1").arg(n,3,10,QChar('0')); };
    const auto list = [&](const Str &dir) {
        QMap<int,Str> result;
        for (auto file : children(dir)) {
            if (!file.startsWith(stem + ".")) continue;
            const auto digits = file.mid(stem.size()+1);
            if (digits.size()<3 || !QRegularExpression("^[0-9]+$").match(digits).hasMatch()) continue;
            const int i=digits.toInt();
            check(i>0 && i<=50000 && file==number(i),"sequence");
            result.insert(i,dir+"/"+file);
        }
        return result;
    };
    const auto parent=QFileInfo(source).absolutePath();
    QMap<int,Str> files;
    qint64 total=0;
    if(join) {
        check(!exists(dest+"/"+stem),"occupied");
        files=list(parent);
        check(!files.isEmpty() && files.lastKey()==files.size(),"sequence");
        unit=QFileInfo(source).size();
        for(auto it=files.cbegin();it!=files.cend();++it){
            check(remember(it.value()),"path");
            const auto n=QFileInfo(it.value()).size();
            check(n>0 && (n==unit || (it.key()==files.size() && n<unit)),"sequence");
            check(n<=INT64_MAX-total,"limit"); total+=n;
        }
    } else {
        check(list(dest).isEmpty(),"occupied");
        total=QFileInfo(source).size();
        check(unit>0 && total>0 && (total-1)/unit<50000,"limit");
    }
    check(total<=QStorageInfo(dest).bytesAvailable()-(64LL<<20),"limit");
    QFile input(source), output(stage+"/"+stem);
    if(join) check(output.open(QIODevice::NewOnly|QIODevice::WriteOnly));
    else check(input.open(QIODevice::ReadOnly));
    int last=-1, index=0;
    qint64 done=0;
    while(done<total){
        ++index;
        if(join){input.setFileName(files.value(index));check(input.open(QIODevice::ReadOnly));}
        else {output.setFileName(stage+"/"+number(index));check(output.open(QIODevice::NewOnly|QIODevice::WriteOnly));}
        qint64 remaining=qMin(unit,total-done);
        while(remaining){
            auto bytes=input.read(qMin(remaining,262144LL));check(!bytes.isEmpty(),"changed");
            check(output.write(bytes)==bytes.size());remaining-=bytes.size();done+=bytes.size();
            const int pct=int(100.0*done/total);if(last!=pct){send({{"progress",pct},{"processed",done},{"total",total}});last=pct;}
        }
        if(join) input.close();else {check(output.flush());output.close();}
    }
    if(join){check(output.flush());output.close();check(list(parent)==files,"changed");}
    verifyInputs();
    // Don't interrupt the short publication loop on user cancel; a failure rolls
    // back only the volumes this request already moved.
    if(join)publishVolumes(List{stage+"/"+stem},List{dest+"/"+stem});
    else{
        List from,to;
        for(int i=1;i<=index;++i){from.append(stage+"/"+number(i));to.append(dest+"/"+number(i));}
        publishVolumes(from,to);
    }
}
Obj compareFiles(List paths){
    check(paths.size()==2 && remember(paths[0]) && remember(paths[1]),"path");
    QFile a(paths[0]),b(paths[1]);check(a.open(QIODevice::ReadOnly)&&b.open(QIODevice::ReadOnly));
    const qint64 length=qMin(a.size(),b.size());qint64 pos=0;int last=-1;
    while(pos<length){
        const auto n=qMin(262144LL,length-pos);auto x=a.read(n),y=b.read(n);
        check(x.size()==n && y.size()==n,"changed");
        if(x!=y){int j=0;while(j<x.size()&&x[j]==y[j])++j;pos+=j;break;}
        pos+=n;int pct=int(100.0*pos/length);if(pct!=last){last=pct;send({{"progress",pct},{"processed",pos},{"total",length}});}
    }
    verifyInputs();return {{"offset",Str::number(pos==length && a.size()==b.size()?-1:pos)}};
}
void transfer(List paths, Str dest, Str stage, Publish &pub, bool move) {
    QSet<Str> names;
    for (auto p : paths) {
        QFileInfo f(p);
        Str real = f.canonicalFilePath();
        check(!f.isSymLink() && !linkAt(p) && !real.isEmpty() && !names.contains(f.fileName()) && real != "/" &&
                  dest != real && !dest.startsWith(real + "/") && real != dest + "/" + f.fileName(),
              "path");
        names.insert(f.fileName());
        for (auto q : pub.sources)
            check(!real.startsWith(q + "/"), "path");
    }
    int i = 0;
    for (auto p : paths) {
        send({{"progress", 100 * i++ / paths.size()}});
        Str tmp = stage + "/" + bn(p);
        int skipped = pub.skipped;
        // Atomic rename where possible. Across devices remove only verified snapshots.
        SezStat a {
        }, b{};
        check(!sez_lstat(p.toUtf8(), &a) && !sez_stat(dest.toUtf8(), &b));
        if (move && a.st_dev == b.st_dev && !(QFileInfo(p).isDir() && exists(dest + "/" + bn(p)))) {
            pub.put(p, dest + "/" + bn(p));
            continue;
        }
        struct Snapshot {
            Str src;
            SezStat st;
        };
        QVector<Snapshot> all;
        std::function<void(Str, Str, int)> copy = [&](Str src, Str dst, int depth) {
            check(depth < 256, "limit");
            SezStat st {};
            check(!sez_lstat(src.toUtf8(), &st));
            if (S_ISDIR(st.st_mode)) {
                check(QFileInfo(src).isReadable() && QDir().mkdir(dst));
                for (auto name : children(src))
                    copy(src + "/" + name, dst + "/" + name, depth + 1);
            } else {
                check(S_ISREG(st.st_mode), "special");
                QFile in, out(dst);
                int fd = sez_open(src.toUtf8(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
                check(fd >= 0);
                if (!in.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
                    sez_close(fd);
                    check(false);
                }
                check(out.open(QIODevice::NewOnly | QIODevice::WriteOnly));
                qint64 cap = st.st_size;
                pump(in, out, cap);
                check(!cap && out.flush() && sez_fsync(out.handle()) == 0, "changed");
                check(!sez_fchmod(out.handle(), st.st_mode & 0777));
                out.setFileTime(QFileInfo(src).lastModified(), QFileDevice::FileModificationTime);
            }
            all.append({src, st});
        };
        auto same = [](const Snapshot &s) {
            SezStat x {};
            return !sez_lstat(s.src.toUtf8(), &x) && x.st_dev == s.st.st_dev && x.st_ino == s.st.st_ino &&
                   x.st_size == s.st.st_size && x.st_ctim.tv_sec == s.st.st_ctim.tv_sec &&
                   x.st_ctim.tv_nsec == s.st.st_ctim.tv_nsec;
        };
        copy(p, tmp, 0);
        for (auto &s : all)
            check(same(s), "changed");
        pub.put(tmp, dest + "/" + bn(p));
        if (move && skipped == pub.skipped) {
            for (auto &s : all)
                check(same(s), "changed");
            for (auto &s : all) {
                check(true);
                if (S_ISDIR(s.st.st_mode))
                    check(!sez_rmdir(s.src.toUtf8()));
                else {
                    check(same(s), "changed");
                    check(!sez_unlink(s.src.toUtf8()));
                }
            }
        }
    }
}
void zcompress(Str src, Str dst, int level) {
    QFile a(src), b(dst);
    check(a.open(QIODevice::ReadOnly) && b.open(QIODevice::WriteOnly | QIODevice::NewOnly));
    std::unique_ptr<ZSTD_CCtx, decltype(&ZSTD_freeCCtx)> c(ZSTD_createCCtx(), ZSTD_freeCCtx);
    check(c != nullptr);
    ZSTD_CCtx_setParameter(c.get(), ZSTD_c_compressionLevel, level);
    ZSTD_CCtx_setPledgedSrcSize(c.get(), a.size());
    Meter meter{a.size()};
    QByteArray out(int(ZSTD_CStreamOutSize()), 0);
    bool last = false;
    do {
        auto bytes = a.read(262144);
        check(a.error() == QFileDevice::NoError);
        last = a.atEnd();
        ZSTD_inBuffer input{bytes.data(), size_t(bytes.size()), 0};
        size_t left;
        do {
            ZSTD_outBuffer o{out.data(), size_t(out.size()), 0};
            left = ZSTD_compressStream2(c.get(), &o, &input, last ? ZSTD_e_end : ZSTD_e_continue);
            check(!ZSTD_isError(left) && b.write(out.data(), o.pos) == qint64(o.pos));
        } while (input.pos < input.size || (last && left));
        meter.update(a.pos());
    } while (!last);
    check(b.flush());
}
Str codec(Str path) {
    static const QMap<Str, Str> names = {{"br", "brotli"}, {"lz4", "lz4"}, {"lz", "lzip"}};
    return names.value(QFileInfo(path).suffix().toLower());
}
// Size of the tar stream before it is produced: headers, padding and the end
// marker. Directories are walked once. A very large tree gets no percentage
// instead of a wrong one.
qint64 tarEstimate(const List &paths) {
    qint64 bytes = 0;
    int entries = 0;
    for (const auto &p : paths) {
        const QFileInfo info(p);
        if (!info.exists() || info.isSymLink()) continue;
        if (!info.isDir()) {
            bytes += info.size();
            ++entries;
        } else {
            QDirIterator it(p, QDir::Files | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                            QDirIterator::Subdirectories);
            while (it.hasNext()) {
                const QFileInfo entry(it.next());
                if (!entry.isSymLink() && entry.isFile()) bytes += entry.size();
                if (++entries > 200000) return 0;
            }
        }
        if (entries > 200000) return 0;
    }
    return bytes ? bytes + qint64(entries) * 512 + 4096 + bytes / 50 : 0;
}
// The tar stream is handed to the compressor as it is produced, so the staging
// directory never holds an intermediate archive and the data is written once.
// `write` must throw when the consumer dies; `flush` finishes the stream.
void pumpTar(const List &tarArgs, qint64 estimate, const std::function<void(const QByteArray &)> &write,
             const std::function<void()> &flush) {
    QProcess tar;
    tar.setStandardErrorFile(QProcess::nullDevice());
    tar.start(engine(), tarArgs);
    check(tar.waitForStarted(), "backend");
    Meter meter{estimate};
    qint64 sent = 0;
    try {
        for (;;) {
            check(true); // A pending cancel stops the producer before more work.
            if (tar.bytesAvailable() == 0 && !tar.waitForReadyRead(80) && tar.state() == QProcess::NotRunning)
                break;
            const auto bytes = tar.readAllStandardOutput();
            if (bytes.isEmpty()) continue;
            write(bytes);
            sent += bytes.size();
            meter.update(sent);
        }
        check(tar.exitStatus() == QProcess::NormalExit && tar.exitCode() == 0, "backend");
        flush();
    } catch (...) {
        tar.kill();
        tar.waitForFinished();
        throw;
    }
}
// Feed a child process through its stdin and close it once the tar stream ends.
void feedStream(QProcess &comp, const List &tarArgs, qint64 estimate) {
    const auto write = [&](const QByteArray &bytes) {
        comp.write(bytes);
        while (comp.bytesToWrite() > 0 && comp.waitForBytesWritten(200)) {}
        check(comp.bytesToWrite() == 0 && comp.state() != QProcess::NotRunning, "io");
    };
    const auto flush = [&] {
        comp.closeWriteChannel();
        QCoreApplication::processEvents();
        // A fast codec can exit before waitForFinished() is entered; Qt then
        // returns false because the process is already NotRunning, which is
        // success, not a backend failure.
        if (comp.state() != QProcess::NotRunning)
            comp.waitForFinished(-1);
        check(comp.state() == QProcess::NotRunning && comp.exitStatus() == QProcess::NormalExit &&
                  comp.exitCode() == 0,
              "backend");
    };
    try {
        pumpTar(tarArgs, estimate, write, flush);
    } catch (...) {
        comp.kill();
        comp.waitForFinished();
        throw;
    }
}
// The bundled engine compresses the stream it reads from stdin (-si).
void compressTar(const Str &type, Str out, int level, int threads, const List &tarArgs, qint64 estimate) {
    QProcess comp;
    comp.setStandardErrorFile(QProcess::nullDevice());
    comp.start(engine(), List{"a", "-t" + type, Str("-mx=%1").arg(level), Str("-mmt=%1").arg(threads),
                              "-bso0", "-si", out});
    check(comp.waitForStarted(), "backend");
    feedStream(comp, tarArgs, estimate);
}
// Standalone filters (brotli, lz4, lzip) write the compressed stream to stdout.
void filterTar(const Str &program, const Str &out, int level, const List &tarArgs, qint64 estimate) {
    QProcess comp;
    comp.setStandardOutputFile(out);
    comp.setStandardErrorFile(QProcess::nullDevice());
    comp.start(QCoreApplication::applicationDirPath() + "/" + program,
               List{"-c", Str("-%1").arg(qMax(1, level))});
    check(comp.waitForStarted(), "backend");
    feedStream(comp, tarArgs, estimate);
}
// The same frame as zcompress(), but from a stream of unknown length.
void zstdTar(const Str &out, int level, const List &tarArgs, qint64 estimate) {
    QFile dst(out);
    check(dst.open(QIODevice::NewOnly | QIODevice::WriteOnly));
    std::unique_ptr<ZSTD_CCtx, decltype(&ZSTD_freeCCtx)> c(ZSTD_createCCtx(), ZSTD_freeCCtx);
    check(c != nullptr);
    ZSTD_CCtx_setParameter(c.get(), ZSTD_c_compressionLevel, level);
    QByteArray frame(int(ZSTD_CStreamOutSize()), 0);
    const auto write = [&](const QByteArray &bytes) {
        ZSTD_inBuffer input{bytes.constData(), size_t(bytes.size()), 0};
        while (input.pos < input.size) {
            ZSTD_outBuffer o{frame.data(), size_t(frame.size()), 0};
            check(!ZSTD_isError(ZSTD_compressStream2(c.get(), &o, &input, ZSTD_e_continue)) &&
                  dst.write(frame.constData(), o.pos) == qint64(o.pos));
        }
    };
    const auto flush = [&] {
        size_t left;
        do {
            ZSTD_outBuffer o{frame.data(), size_t(frame.size()), 0};
            ZSTD_inBuffer empty{nullptr, 0, 0};
            left = ZSTD_compressStream2(c.get(), &o, &empty, ZSTD_e_end);
            check(!ZSTD_isError(left) && dst.write(frame.constData(), o.pos) == qint64(o.pos));
        } while (left);
        check(dst.flush());
    };
    pumpTar(tarArgs, estimate, write, flush);
}
void filter(Str program, Str file, Str output, int level, qint64 cap, QByteArray *preview=nullptr) {
    QFile dst(output);
    if (!output.isEmpty())
        check(dst.open(QIODevice::NewOnly | QIODevice::WriteOnly));
    QProcess p;
    p.setStandardInputFile(file);
    p.setStandardErrorFile(QProcess::nullDevice());
    List flags = {"-c"};
    if (level < 0)
        flags << "-d";
    else
        flags << Str("-%1").arg(qMax(1, level));
    p.start(QCoreApplication::applicationDirPath() + "/" + program, flags);
    check(p.waitForStarted(), "backend");
    try {
        do {
            p.waitForReadyRead(80);
            auto b = p.readAllStandardOutput();
            cap -= b.size();
            check(cap >= 0, "limit");
            if (preview) preview->append(b);
            if (!output.isEmpty())
                check(dst.write(b) == b.size());
        } while (p.state() != QProcess::NotRunning);
        check(p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0, "backend");
        if (!output.isEmpty())
            check(dst.flush());
    } catch (...) {
        p.kill();
        p.waitForFinished();
        throw;
    }
}
void legalMember(const Str &name);
void create(Obj r, List paths, Str stage, Str pw) {
    Str name = r["name"].toString();
    leaf(name);
    Str ext = QFileInfo(name).suffix().toLower();
    const auto sfx=r.value("sfx").toString();
    const bool asSfx=!sfx.isEmpty();
    // Two front-ends per platform: the console extractor and the graphical one.
    const bool guiSfx=sfx.endsWith("-gui");
    const Str sfxOs=guiSfx?sfx.left(sfx.size()-4):sfx;
    check(!r.contains("sfx")||r.value("sfx").isString(),"format");
    if(asSfx){
        check(((sfxOs=="linux" && ext=="run")||(sfxOs=="windows" && ext=="exe")) &&
              (sfxOs=="linux"||!guiSfx),"format");
        ext="7z";
    }
    bool tar = name.toLower().contains(".tar.");
    QMap<Str, Str> types = {{"7z", "7z"},   {"zip", "zip"}, {"tar", "tar"},   {"wim", "wim"},
                            {"gz", "gzip"}, {"xz", "xz"},   {"bz2", "bzip2"}, {"zst", "zstd"}};
    check(types.contains(ext) || !codec(name).isEmpty(), "format");
    bool stream = List{"gz", "xz", "bz2", "zst"}.contains(ext) || !codec(name).isEmpty();
    tar = stream && tar;
    int mx = qBound(0, r["level"].toInt(5), 9), threads = qBound(1, r["threads"].toInt(2), 64),
        dict = r["dict"].toInt(), volume = r["volume"].toInt();
    check(pw.isEmpty() || ext == "7z" || ext == "zip", "format");
    const int solid=r.contains("solidMiB")?r.value("solidMiB").toInt(-2):-1;
    check(solid==-1 || (ext=="7z" && mx && QList<int>{0,1,16,64,256,1024,4096}.contains(solid)),"format");
    check(!r.contains("hideNames") || (r.value("hideNames").isBool() && ext=="7z" && !pw.isEmpty()),"format");
    check(!asSfx || (!volume && r.value("method").toString()!="BZip2"),"format");
    check(!volume || (volume > 0 && volume <= 1048576 && (ext == "7z" || ext == "zip")), "format");
    List args = {"a", "-snl", "-spd", "-sae", "-bso0", "-bsp1", "-t" + types[ext]};
    if (ext != "tar" && ext != "wim")
        args << Str("-mx=%1").arg(mx) << Str("-mmt=%1").arg(threads);
    const int fast=r.value("fastBytes").toInt(-1);
    check(!r.contains("fastBytes")||fast==0||(ext=="7z"&&mx&&fast>=5&&fast<=273&&
          List{"LZMA","LZMA2"}.contains(r.value("method").toString("LZMA2"))),"format");
    // Match finder cycles: 0 keeps the engine default. The engine accepts any
    // value, so the range and the LZMA-only rule are enforced here.
    const int cycles=r.value("searchCycles").toInt(-1);
    check(!r.contains("searchCycles")||cycles==0||(ext=="7z"&&mx&&cycles>=4&&cycles<=1000&&
          List{"LZMA","LZMA2"}.contains(r.value("method").toString("LZMA2"))),"format");
    // Match finder is the same kind of option: LZMA/LZMA2 only, engine-enforced
    // values rechecked here.
    const Str match=r.value("matchFinder").toString();
    check(!r.contains("matchFinder")||(r.value("matchFinder").isString()&&
          (match.isEmpty()||(ext=="7z"&&mx&&List{"bt2","bt3","bt4","hc4"}.contains(match)&&
          List{"LZMA","LZMA2"}.contains(r.value("method").toString("LZMA2"))))),"format");
    if (ext == "7z" && mx) {
        Str method = r["method"].toString("LZMA2");
        check(List{"LZMA2", "LZMA", "PPMd", "BZip2"}.contains(method), "format");
        args << "-m0=" + method;
        if(fast>0)args<<Str("-mfb=%1").arg(fast);
        if(cycles>0)args<<Str("-mmc=%1").arg(cycles);
        if(!match.isEmpty())args<<"-mmf="+match;
        if (dict && dict <= 256 && dict > 0 && method.startsWith("LZMA"))
            args << Str("-md=%1m").arg(dict);
    }
    if(solid>=0)args<<(solid?Str("-ms=%1m").arg(solid):Str("-ms=off"));
    if(asSfx){
        const Str module=QCoreApplication::applicationDirPath()+"/"+(guiSfx?"7zGui-":"7zCon-")+sfxOs+".sfx";
        QFile stub(module);QFileInfo info(module);
        check(info.isFile()&&!info.isSymLink()&&info.size()>0&&info.size()<(4<<20)&&stub.open(QIODevice::ReadOnly),"backend");
        const auto stubBytes=stub.readAll();
        if(sfxOs=="windows")check(QCryptographicHash::hash(stubBytes,QCryptographicHash::Sha256).toHex()==
            "0aee2fc9478ca520068fc758d6b21854fd9993034a045364a8991e068080706c","verify");
        else check(stubBytes.startsWith(QByteArray::fromHex("7f454c46")),"verify");
        for(const auto &path:paths)check(!QFileInfo(path).isSymLink(),"special");
        args<<"-sfx"+module;
    }
    if (volume)
        args << Str("-v%1m").arg(volume);
    if (!pw.isEmpty())
        args << "-p" << (ext=="zip"?"-mem=AES256":r.value("hideNames").toBool(true)?"-mhe=on":"-mhe=off");
    MarkedDir tmp(stage + "/.7zip-prep-XXXXXX");
    check(tmp.isValid());
    Str out = stage + "/" + name;
    const Str base = QFileInfo(name).completeBaseName();
    // .tar.* is built in one pass: the tar stream goes into the compressor, so
    // the staging directory holds nothing but the final file.
    if (tar && stream) {
        const List chain = List{"a", "-ttar", "-snl", "-spd", "-sae", "-bso0", "-so", base, "--"} + paths;
        const qint64 estimate = tarEstimate(paths);
        if (!codec(name).isEmpty())
            filterTar(codec(name), out, mx, chain, estimate);
        else if (ext == "zst")
            zstdTar(out, mx, chain, estimate);
        else
            compressTar(types[ext], out, mx, threads, chain, estimate);
    } else {
        if (tar) {
            Str t = tmp.filePath(base);
            run(List{"a", "-ttar", "-snl", "-spd", "-sae", "-bso0", "--", t} + paths);
            paths = List{t};
        }
        if (stream)
            check(paths.size() == 1 && QFileInfo(paths.first()).isFile(), "single");
        if (!codec(name).isEmpty())
            filter(codec(name), paths.first(), out, mx, INT64_MAX);
        else if (ext == "zst")
            zcompress(paths.first(), out, mx);
        else {
            qint64 total=0;
            for(const auto &path:paths){
                QFileInfo info(path);
                if(!info.isFile()||info.isSymLink()||info.size()>INT64_MAX-total){total=0;break;}
                total+=info.size();
            }
            run(args + List{"--", out} + paths,pw,{},total);
        }
    }
    Str first = out + (volume ? ".001" : "");
    check(QFileInfo(first).isFile());
    if(asSfx){
        Archive verify;verify.open(first,pw,50000);
        check(verify.format=="7z"&&!verify.entries.isEmpty(),"verify");
        QSet<Str> sfxNames;
        for(const auto &e:verify.entries){
            check(!e.link && e.size>=0,"special");legalMember(e.path);
            if(sfxOs!="windows")continue;
            const auto folded=e.path.toCaseFolded();check(!sfxNames.contains(folded),"occupied");sfxNames.insert(folded);
            for(const auto &part:e.path.split('/')){
                static const QRegularExpression invalid(R"rx([<>:"|?*\x00-\x1f]|[. ]$|^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\.|$))rx",QRegularExpression::CaseInsensitiveOption);
                check(!invalid.match(part).hasMatch(),"path");
            }
        }
        verify.unpack(pw,{},{},maxBytes,50000);
        check(!::chmod(first.toUtf8(),sfxOs=="linux"?0700:0600));
    }
    if (!pw.isEmpty()) {
        Archive a;
        if (!volume) {
            a.open(first, pw, 50000);
            bool enc = false;
            for (auto e : a.entries)
                if (!e.folder && e.size) {
                    check(e.encrypted, "encryption");
                    enc = true;
                }
            check(enc, "encryption");
        }
        run({"t", "-bso0", "--", first}, pw);
    }
}
Obj rasterPreview(const QByteArray &bytes) {
    QBuffer buffer;
    buffer.setData(bytes);check(buffer.open(QIODevice::ReadOnly));
    QByteArray fmt;
    if(bytes.startsWith(QByteArray::fromHex("89504e470d0a1a0a")))fmt="png";
    else if(bytes.startsWith(QByteArray::fromHex("ffd8ff")))fmt="jpeg";
    else if(bytes.startsWith("GIF87a") || bytes.startsWith("GIF89a"))fmt="gif";
    else if(bytes.startsWith("BM"))fmt="bmp";
    else check(false,"image");
    QImageReader reader(&buffer,fmt);reader.setAutoDetectImageFormat(false);
    const QSize source=reader.size();
    check(source.width()>0&&source.height()>0&&source.width()<=8192&&source.height()<=8192&&
          qint64(source.width())*source.height()<=16000000,"image");
    QImage img=reader.read();
    check(!img.isNull() && img.size()==source,"image");
    if(img.width()>1280 || img.height()>960)
        img=img.scaled(1280,960,Qt::KeepAspectRatio,Qt::SmoothTransformation);
    img=img.convertToFormat(QImage::Format_RGBA8888);
    check(!img.isNull()&&img.bytesPerLine()==img.width()*4,"image");
    const auto data=QByteArray::fromRawData(reinterpret_cast<const char*>(img.constBits()),int(img.sizeInBytes()));
    return {{"rgba",Str::fromLatin1(data.toBase64())},{"width",img.width()},{"height",img.height()},
            {"originalWidth",source.width()},{"originalHeight",source.height()}};
}
#include "measure.inc"
#include "archive_update.inc"
#include "recover_zip.inc"
#include "tar_update.inc"
#include "nested_update.inc"
#include "volume_sets.inc"
#include "iso_create.inc"

Obj job(Obj r) {
    List paths = strings(r["paths"]);
#ifdef _WIN32
    // Accept native separators from callers while the protocol uses '/'.
    auto winPath = [](Str p) { p.replace(QLatin1Char('\\'), QLatin1Char('/')); return p; };
    for (auto &p : paths) p = winPath(p);
    r["paths"] = QJsonArray::fromStringList(paths);
    for (const char *key : {"dest", "workspace", "replacement"})
        if (r.value(key).isString()) r[key] = winPath(r.value(key).toString());
    if (r.value("sources").isArray()) {
        List sources = strings(r["sources"]);
        for (auto &p : sources) p = winPath(p);
        r["sources"] = QJsonArray::fromStringList(sources);
    }
#endif
    check(!paths.isEmpty(), "path");
    Str first = paths.first(), op = r.value("op").toString(), pw = r.value("password").toString();
    check(!pw.contains('\n') && !pw.contains('\r') && !pw.contains(QChar(0)) && pw.toUtf8().size() <= 1024,
          "password");
    const Str sourcePw = r.value("sourcePassword").toString();
    if(op=="convert")
        check(!sourcePw.contains('\n') && !sourcePw.contains('\r') && !sourcePw.contains(QChar(0)) &&
              sourcePw.toUtf8().size() <= 1024, "password");
    Publish pub;
    pub.action = r["policy"].toString();
    for (auto p : paths) {
        QFileInfo f(p);
        check(f.isAbsolute() && f.exists() && !p.contains(QChar(0)), "path");
        pub.sources.insert(f.canonicalFilePath());
    }
    if(op=="cleanup"){
        // Removes only leftovers that carry a matching marker of this user and
        // are not locked by a live operation; everything else stays.
        check(paths.size()==1&&!r.contains("password")&&!r.contains("chain"),"single");
        const QFileInfo dir(first);
        check(dir.isAbsolute()&&dir.isDir()&&!dir.isSymLink()&&dir.canonicalFilePath()==first,"path");
        return Obj{{"removed",sweepLeftovers(first)},{"done",true}};
    }
#ifdef SEZ7_TEST_HOOKS
    if(op=="workdir-probe"){
        check(paths.size()==1&&!r.contains("password")&&!r.contains("chain"),"single");
        const QFileInfo dir(first);
        check(dir.isAbsolute()&&dir.isDir()&&!dir.isSymLink()&&dir.canonicalFilePath()==first,"path");
        MarkedDir probe(first+"/.7zip-change-XXXXXX");
        check(probe.isValid(),"readonly");
        const auto mode=r.value("mode").toString();
        check(mode.isEmpty()||mode=="crash"||mode=="hold","format");
        if(mode=="crash")std::_Exit(9);     // leftover with a real marker, no owner
        if(mode=="hold")sez_sleep(10);      // live operation holding the marker lock
        return Obj{{"path",probe.path()},{"done",true}};
    }
#endif
    if(op=="recover"){
        check(paths.size()==1&&!r.contains("chain")&&!r.contains("password"),"single");
        return recoverZip(first,r);
    }
    if(op=="update") {
        check(paths.size()==1&&!r["outer"].toBool()&&(!r.contains("chain")||r["chain"].isArray()),"readonly");
        check(!r.contains("internal")&&!r.contains("child")&&!r.contains("replacement")&&
              r["action"].toString()!="replace-child","readonly");
        if(numberedArchive(first))return changeVolumeSet(first,r);
        check(!r.contains("setFolder")&&!r.contains("volumeMiB")&&r.value("action")!="revolume","readonly");
        if(r.contains("mode")){
            const auto mode=r.value("mode").toString();
            check(List{"strict","newer","replace","sync"}.contains(mode)&&r.value("action")=="add","format");
            if(mode!="strict")check(r.value("chain").toArray().isEmpty() && pw.isEmpty() && !r.value("protected").toBool() &&
               List{"7z","zip"}.contains(QFileInfo(first).suffix().toLower()),"readonly");
        }
        if(!r["chain"].toArray().isEmpty())return changeNested(first,r);
        const auto lower=first.toLower();
        if(lower.endsWith(".tar")||lower.endsWith(".tar.gz")||lower.endsWith(".tar.xz"))return changeTar(first,r);
        if(r.contains("mode") && r.value("mode")!="strict")nestedVolumes(first);
        return changeArchive(first,r);
    }
    // Parser mode is a read-only report. Its text never becomes a filesystem path.
    if (op == "parser") {
        check(remember(first),"path");
        auto text=run({"l","-t#","-slt","-ba","-sccUTF-8","-spd","--",first});
        verifyInputs();
        check(text.size()<=4*1024*1024,"limit");
        return {{"text",Str::fromUtf8(text)}};
    }
    if (op == "compare") return compareFiles(paths);
    if(op=="benchmark")return measureCpu(r);
    if(op=="hash")return batchHash(paths,r.value("name").toString());
    const bool searching=op=="search";
    if(searching)check(paths.size()==1,"single");
    const bool testing = op == "test";
    const bool viewing = op == "preview";
    const bool raster=viewing&&r["raster"].toBool();
    const qint64 previewCap = raster ? (8LL<<20) : r["external"].toBool() ? (4LL<<20) : (1LL<<20);
    if (viewing) check(paths.size()==1 && r["members"].toArray().size()==1, "single");
    if (searching || viewing || testing || op == "extract" || op == "list")
        check(remember(first), "path");
    const bool numbered=numberedArchive(first)&&(searching||viewing||testing||op=="extract"||op=="list");
    NumberedSet volumes;
    if(numbered)volumes=NumberedSet::scan(first,true);
    const Str sourceRevision=(searching||r.contains("revision"))?(numbered?volumes.token:revision(first)):Str();
    if(r.contains("revision"))check(sourceRevision==r["revision"].toString(),"changed");
    QCryptographicHash searchIdentity(QCryptographicHash::Sha256);
    if(searching)searchIdentity.addData(sourceRevision.toUtf8());
    const auto verifyRead=[&]{if(numbered)volumes.unchanged();else verifyInputs();};
    QTemporaryDir temp;
    check(temp.isValid());
    Str stage, dest;
    if (op != "list" && !testing && !viewing && !searching) {
        const QFileInfo d(r["dest"].toString());
        // A link is not a destination: publishing through one would write into
        // whatever it points at. This mirrors the POSIX isSymLink() rule.
        check(d.isAbsolute() && d.isDir() && !d.isSymLink() && !linkAt(r["dest"].toString()), "path");
        dest = d.canonicalFilePath();
    }
    MarkedDir output((dest.isEmpty() ? temp.path() : dest) + "/.7zip-extract-XXXXXX");
    check(output.isValid());
    stage = output.path();
    if (op == "split" || op == "combine") {
        check(paths.size()==1,"path");
        parts(first,dest,stage,r["bytes"].toVariant().toLongLong(),op=="combine");
    } else if (op == "move" || op == "copy")
        transfer(paths, dest, stage, pub, op == "move");
    else if (op == "iso") {
        for (auto p : pub.sources)
            check(p != "/" && dest != p && !dest.startsWith(p + "/"), "path");
        const auto name = r.value("name").toString();
        IsoWriteOptions isoOpts;
        if (r.contains("iso9660")) {
            check(r["iso9660"].isBool(), "format");
            isoOpts.iso9660 = r["iso9660"].toBool();
        }
        if (r.contains("udf")) {
            check(r["udf"].isBool(), "format");
            isoOpts.udf = r["udf"].toBool();
        }
        check(isoOpts.iso9660 || isoOpts.udf, "format");
        if (r.contains("boot")) {
            check(r["boot"].isString() && isoOpts.iso9660, "path");
            const Str boot = r["boot"].toString();
            const QFileInfo bf(boot);
            check(bf.isAbsolute() && bf.isFile() && !bf.isSymLink() && !linkAt(boot) && bf.size() > 0 &&
                  bf.size() <= 65535LL * 512, "path");
            check(remember(boot), "path");
            isoOpts.bootPath = boot;
            const Str platform = r.value("bootPlatform").toString();
            check(platform.isEmpty() || platform == "bios" || platform == "efi", "format");
            isoOpts.bootEfi = platform == "efi";
        } else {
            check(!r.contains("bootPlatform"), "format");
        }
        const int skippedIso = createIso(paths, stage, name, isoOpts);
        auto files = children(stage);
        for (auto f : files)
            check(!exists(dest + "/" + f), "occupied");
        for (auto f : files)
            pub.put(stage + "/" + f, dest + "/" + f);
        return {{"skipped", skippedIso}};
    } else if (op == "convert") {
        check(paths.size() == 1 && !r.contains("chain") && QFileInfo(first).isFile(), "single");
        check(r.value("volume").toInt() == 0, "volume");
        const QFileInfo srcInfo(first);
        check(!srcInfo.isSymLink() && srcInfo.isFile(), "path");
        check(!r.value("name").toString().isEmpty(), "format");
        const auto setting=[&](const char *key,int fallback,int low,int high){
            if(!r.contains(key))return fallback;
            const int v=r.value(key).toInt(-1);
            check(v>=low&&v<=high,"limit");return v;
        };
        const int maxEntries=setting("allowEntries",50000,1000,200000);
        const int count=qMin(maxEntries,setting("count",maxEntries,1,200000));
        const qint64 ceiling=qint64(setting("allowGiB",16,1,256))<<30;
        const qint64 reserve=qint64(setting("reserveMiB",64,64,4096))<<20;
        const qint64 cap=qMin(ceiling,QStorageInfo(stage).bytesAvailable()-reserve);
        check(cap>0,"limit");
        const bool numberedSource=numberedArchive(first);
        NumberedSet sourceVolumes;
        Str sourcePath=first;
        if(numberedSource){
            sourceVolumes=NumberedSet::scan(first,true);
            for(const auto &path:sourceVolumes.files)
                pub.sources.insert(QFileInfo(path).canonicalFilePath());
            const Str combined=temp.filePath(bn(first.chopped(4)));
            sourceVolumes.join(combined,qMin(ceiling,QStorageInfo(temp.path()).bytesAvailable()-reserve));
            sourcePath=combined;
        } else if(first.endsWith(".001",Qt::CaseInsensitive)){
            const Str prefix=first.chopped(3);
            const Str joined=temp.filePath(bn(first.chopped(4)));
            QFile out(joined);
            check(out.open(QIODevice::NewOnly|QIODevice::WriteOnly));
            qint64 left=qMin(ceiling,QStorageInfo(temp.path()).bytesAvailable()-reserve);
            for(int i=1;i<=50000;i++){
                const Str file=prefix+Str("%1").arg(i,3,10,QChar('0'));
                if(!exists(file))break;
                check(remember(file),"path");
                QFileInfo part(file);
                check(!part.isSymLink() && part.isFile(),"path");
                QFile in(file);
                check(in.open(QIODevice::ReadOnly));
                pub.sources.insert(part.canonicalFilePath());
                pump(in,out,left);
            }
            check(out.flush());
            out.close();
            sourcePath=joined;
        } else {
            check(remember(first),"path");
        }
        const auto sourceError=[&](const char *why){
            if(passwordTried && QByteArray(why)=="backend")check(false,"password");
        };
        std::unique_ptr<Archive> source;
        try {
            source=std::make_unique<Archive>();
            source->open(sourcePath,sourcePw,count,false,false);
        } catch (const char *why) {
            sourceError(why);
            throw;
        }
        if(numberedSource)sourceVolumes.verifyContainer(*source);
        for(const auto &e:source->entries)check(!e.link,"special");
        const Str work=stage+"/content";
        check(QDir().mkdir(work),"path");
        try {
            source->unpack(sourcePw,work,{},cap,count);
        } catch (const char *why) {
            sourceError(why);
            throw;
        }
        source.reset();
        if(numberedSource)sourceVolumes.unchanged();else verifyInputs();
        List contents;
        for(const auto &name:children(work))contents.append(work+"/"+name);
        check(!contents.isEmpty(),"empty");
        create(r,contents,stage,pw);
        QDir(work).removeRecursively();
        const auto files=children(stage);
        check(!files.isEmpty(),"verify");
        for(auto f:files)check(!exists(dest+"/"+f),"occupied");
        for(auto f:files)pub.put(stage+"/"+f,dest+"/"+f);
        if(numberedSource)sourceVolumes.unchanged();else verifyInputs();
        return {{"skipped",pub.skipped}};
    } else if (op == "add") {
        for (auto p : pub.sources)
            check(p != "/" && dest != p && !dest.startsWith(p + "/"), "path");
        const bool split=r.value("volume").toInt()>0;
        const auto name=r.value("name").toString();
        if(split)freeVolumeNames(dest,name);
        create(r, paths, stage, pw);
        if(split){
            // Publish the entry point last; never invoke single-file conflict
            // policies, which could mix unrelated generations or rename one part.
            const auto created=NumberedSet::scan(QDir(stage).filePath(name+".001"),false);
            check(created.files.size()==children(stage).size(),"verify");
            freeVolumeNames(dest,name);
            List from,to;
            for(int i=created.files.size()-1;i>=0;--i){
                from.append(created.files.at(i));
                to.append(QDir(dest).filePath(bn(created.files.at(i))));
            }
            publishVolumes(from,to);
            return {{"skipped",0},{"volumes",created.files.size()}};
        }
        auto files = children(stage);
        if (files.size() > 1)
            for (auto f : files)
                check(!exists(dest + "/" + f), "replace");
        for (auto f : files)
            pub.put(stage + "/" + f, dest + "/" + f);
    } else {
        check((searching || viewing || testing || op == "list" || op == "extract") && QFileInfo(first).isFile(), "path");
        // The extraction envelope is opt-in. Per-request limits (preview, drag)
        // may only reduce it; editing and volume addressing keep independent caps.
        const auto setting=[&](const char *key,int fallback,int low,int high){
            if(!r.contains(key))return fallback;
            const int v=r.value(key).toInt(-1);
            check(v>=low && v<=high,"limit");return v;
        };
        const int maxEntries=setting("allowEntries",50000,1000,200000);
        const int count=qMin(maxEntries,setting("count",maxEntries,1,200000));
        const qint64 ceiling=qint64(setting("allowGiB",16,1,256))<<30;
        const qint64 reserve=qint64(setting("reserveMiB",64,64,4096))<<20;
        qint64 cap=ceiling;
        if(r.contains("limit")){
            const auto v=r.value("limit").toDouble(-1);
            check(v>=1&&v<=double(256LL<<30)&&v==double(qint64(v)),"limit");
            cap=qMin(cap,qint64(v));
        }
        if(numbered){
            const auto combined=temp.filePath(bn(first.chopped(4)));
            volumes.join(combined,qMin(ceiling,QStorageInfo(temp.path()).bytesAvailable()-reserve));
            for(const auto &path:volumes.files)pub.sources.insert(QFileInfo(path).canonicalFilePath());
            first=combined;
        }else if (first.endsWith(".001")) {
            Str prefix = first.chopped(3);
            Str joined = temp.filePath(bn(first.chopped(4)));
            QFile out(joined);
            check(out.open(QIODevice::NewOnly | QIODevice::WriteOnly));
            qint64 left = qMin(ceiling,QStorageInfo(temp.path()).bytesAvailable()-reserve);
            for (int i = 1; i <= 50000; i++) {
                Str file = prefix + Str("%1").arg(i, 3, 10, QChar('0'));
                if (!exists(file))
                    break;
                check(remember(file), "path");
                if(searching)searchIdentity.addData(";"+revision(file).toUtf8());
                QFile in(file);
                check(!QFileInfo(file).isSymLink() && QFileInfo(file).isFile() &&
                      in.open(QIODevice::ReadOnly));
                pub.sources.insert(QFileInfo(file).canonicalFilePath());
                pump(in, out, left);
            }
            check(out.flush());
            out.close();
            first = joined;
        }
        const List chain=strings(r["chain"]);
        check(chain.size()<=8,"limit");
        // Reading a chain takes one key per level, level 0 being the outer file.
        // The legacy single password still covers every level: reading never
        // asserts how a level is sealed, so it needs no protection flag.
        nestedkeys::Request keyRequest;
        keyRequest.levels=std::size_t(chain.size())+1;
        keyRequest.maxLevels=9;
        if(r.contains("password")){
            keyRequest.hasPassword=true;
            keyRequest.password=r["password"].toString().toUtf8().toStdString();
        }
        if(r.contains("passwords")){
            check(r["passwords"].isArray(),"format");
            keyRequest.hasPasswords=true;
            for(const auto &value:r["passwords"].toArray()){
                check(value.isString(),"format");
                keyRequest.passwords.push_back(value.toString().toUtf8().toStdString());
            }
        }
        const nestedkeys::Plan keys=nestedkeys::planRead(keyRequest);
        check(keys.code!=nestedkeys::Code::limit,"limit");
        check(keys.code!=nestedkeys::Code::format,"format");
        check(keys.code!=nestedkeys::Code::password,"password");
        const auto keyAt=[&keys](std::size_t level){
            return Str::fromUtf8(QByteArray::fromStdString(keys.keys.at(level)));
        };
        const Str innerKey=keyAt(std::size_t(chain.size()));
        std::unique_ptr<Archive> inner;
        qint64 layerBudget=ceiling;
        for (int depth=0;depth<=chain.size();++depth) {
        const Str levelKey=keyAt(std::size_t(depth));
        const bool outer = depth==0 && r["outer"].toBool();
        Str scratch=temp.filePath(Str("level-%1").arg(depth));
        check(QDir().mkdir(scratch));
        auto available=[&]{return qMin(qMin(cap,layerBudget),QStorageInfo(scratch).bytesAvailable()-reserve);};
        bool tarOnly = false;
        if (!codec(first).isEmpty()) {
            Str name = QFileInfo(first).completeBaseName();
            leaf(name);
            if (!outer && name.endsWith(".tar", Qt::CaseInsensitive)) {
                Str t = scratch+"/extra.tar";
                filter(codec(first), first, t, -1,available());
                layerBudget-=QFileInfo(t).size();
                first = t;
                tarOnly = true;
            } else {
                if(depth<chain.size()){
                    check(chain.at(depth)==name,"changed");
                    const Str next=scratch+"/"+name;
                    filter(codec(first),first,next,-1,available());
                    layerBudget-=QFileInfo(next).size();first=next;continue;
                }
                check(!searching,"format");
                if (testing || op == "list") {
                    filter(codec(first), first, {}, -1, cap);
                    verifyRead();
                    if (testing) return {};
                    return {{"items", Arr{Obj{{"path", name}, {"folder", false}, {"size", 0}}}}, {"revision",revision(paths.first())}};
                }
                auto selected = strings(r["members"]);
                if (viewing) {
                    check(selected == List{name}, "changed");
                    QByteArray bytes;
                    filter(codec(first),first,{},-1,qMin(cap,previewCap),&bytes);
                    verifyRead();
                    return raster?rasterPreview(bytes):Obj{{"preview",Str::fromLatin1(bytes.toBase64())}};
                }
                check(selected.isEmpty() || selected.contains(name), "changed");
                const auto room=qMin(cap,QStorageInfo(dest).bytesAvailable()-reserve);
                check(room>0,"limit");
                filter(codec(first),first,stage+"/"+name,-1,room);
                verifyRead();
                pub.put(stage + "/" + name, dest + "/" + name);
                return {{"skipped", pub.skipped}};
            }
        }
        inner = std::make_unique<Archive>();
        inner->open(first, levelKey, count, tarOnly, depth>0);
        if(numbered&&!depth)volumes.verifyContainer(*inner);
        if (!outer && QRegularExpression("(\\.tar\\.(gz|xz|bz2|zst)|\\.t(gz|bz2|xz|zst))$",
                               QRegularExpression::CaseInsensitiveOption)
                .match(first)
                .hasMatch()) {
            check(inner->entries.size() == 1, "listing");
            Str folder = scratch+"/layer";
            check(QDir().mkdir(folder));
            inner->unpack(levelKey,folder,{},available(),count);
            Str next = scratch+"/inner.tar";
            check(QFile::rename(folder + "/" + inner->entries.first().path, next));
            inner = std::make_unique<Archive>();
            layerBudget-=QFileInfo(next).size();
            inner->open(next, levelKey, count, true);
        }
        if(depth==chain.size())break;
        const Str member=chain.at(depth);
        legalMember(member);
        auto it=std::find_if(inner->entries.cbegin(),inner->entries.cend(),[&](const auto &e){return e.path==member&&!e.folder;});
        check(it!=inner->entries.cend(),"changed");
        const Str folder=scratch+"/member";
        check(QDir().mkdir(folder));
        inner->unpack(levelKey,folder,List{member},available(),count);
        first=folder+"/"+member;
        check(QFileInfo(first).isFile()&&!QFileInfo(first).isSymLink(),"path");
        layerBudget-=QFileInfo(first).size();
        verifyRead();
        }
        if(searching){
            auto result=inner->search(r,innerKey,cap,Str::fromLatin1(searchIdentity.result().toHex()));
            verifyRead();return result;
        }
        if (viewing) {
            QByteArray bytes;
            inner->unpack(innerKey,{},strings(r["members"]),qMin(cap,previewCap),count,&bytes);
            verifyRead();
            return raster?rasterPreview(bytes):Obj{{"preview",Str::fromLatin1(bytes.toBase64())}};
        }
        if (testing) {
            inner->unpack(innerKey, {}, {}, cap, count);
            verifyRead();
            return {};
        }
        if (op == "list") {
            verifyRead();
            qint64 packed=0;int volumeCount=0;
            if(chain.isEmpty()){
                for(const auto &input:inputs){
                    const auto size=input.value.st_size;
                    if(size>=0 && packed<=INT64_MAX-size)packed+=size;
                    ++volumeCount;
                }
            }else {packed=QFileInfo(first).size();volumeCount=1;}
            auto summary=archiveSummary(*inner,packed,volumeCount);
            if(numbered&&chain.isEmpty())summary["volumeBytes"]=volumes.unit;
            return {{"items",archiveItems(*inner)},{"revision",numbered?volumes.token:revision(paths.first())},
                    {"summary",summary}};
        }
        cap = qMin(cap, QStorageInfo(stage).bytesAvailable()-reserve);
        check(cap > 0, "limit");
        inner->unpack(innerKey, stage, strings(r["members"]), cap, count);
        verifyRead();
        for (auto f : children(stage))
            pub.put(stage + "/" + f, dest + "/" + f);
    }
    return {{"skipped", pub.skipped}};
}
} // namespace fs7
int main(int argc, char **argv) {
    QTextCodec::setCodecForLocale(QTextCodec::codecForName("UTF-8"));
    QCoreApplication app(argc, argv);
    sez_umask(0077);
#ifdef PR_SET_DUMPABLE
    sez_prctl(PR_SET_DUMPABLE, 0);
#endif
    signal(SIGTERM, fs7::stop);
#ifdef _WIN32
    // Ctrl+Break and Ctrl+C are the only cancel channels a console worker has
    // on Windows. Without a handler the CRT terminates the process at once, so
    // staging is left behind and the caller cannot tell cancel from a crash.
    signal(SIGBREAK, fs7::stop);
    signal(SIGINT, fs7::stop);
#endif
    try {
        auto out = fs7::job(fs7::receive());
        out["done"] = true;
        fs7::send(out);
    } catch (const char *e) {
        fs7::send({{"error", e}});
        return 1;
    } catch (...) {
        fs7::send({{"error", "io"}});
        return 1;
    }
    return 0;
}
