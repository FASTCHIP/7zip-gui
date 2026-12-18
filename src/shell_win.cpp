// Z-ZIP Explorer context-menu handler (classic shell extension).
//
// Registered per user under HKCU\Software\Classes: the CLSID points at this
// DLL and the * / Directory / Directory\Background / Drive contexts add it as
// a ContextMenuHandler. Explorer calls IShellExtInit::Initialize with the
// selected paths, then IContextMenu::QueryContextMenu builds a submenu with
// only the actions relevant to that selection (like the 7-Zip handler), and
// InvokeCommand starts z-zip.exe from the same directory as this DLL.

#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>

#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <string>
#include <vector>

namespace {

const GUID CLSID_ZZipShell = {0x6e2b7c54, 0x3a1d, 0x4f8b, {0x9c, 0x21, 0x7d, 0x5e, 0x2a, 0x9b, 0x4c, 0x10}};
const wchar_t *const kClsidText = L"{6E2B7C54-3A1D-4F8B-9C21-7D5E2A9B4C10}";

HMODULE g_module = nullptr;
LONG g_locks = 0;

enum class Verb {
    None, Open, Add, Add7z, AddZip, AddIso, Convert, ExtractHere, ExtractFolder, ExtractTo, Test, Combine
};

struct Action {
    Verb verb = Verb::None;
    std::wstring label;
    bool allPaths = false;
};

const wchar_t *verbText(Verb verb) {
    switch (verb) {
    case Verb::Open: return L"open";
    case Verb::Add: return L"add";
    case Verb::Add7z: return L"add-7z";
    case Verb::AddZip: return L"add-zip";
    case Verb::AddIso: return L"add-iso";
    case Verb::Convert: return L"convert";
    case Verb::ExtractHere: return L"extract-here";
    case Verb::ExtractFolder: return L"extract-folder";
    case Verb::ExtractTo: return L"extract-to";
    case Verb::Test: return L"test";
    case Verb::Combine: return L"combine";
    default: return L"";
    }
}

bool russianUi() {
    return PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_RUSSIAN;
}

std::wstring lowerExtension(const std::wstring &path) {
    const size_t slash = path.find_last_of(L"\\/");
    const size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash)) return L"";
    std::wstring ext = path.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](wchar_t c) { return wchar_t(std::towlower(c)); });
    return ext;
}

bool isKnownArchive(const std::wstring &path) {
    static const wchar_t *const known[] = {
        L".7z", L".zip", L".rar", L".tar", L".gz", L".tgz", L".bz2", L".xz", L".zst",
        L".lzma", L".tbz2", L".cpio", L".ar", L".deb", L".rpm", L".iso", L".fat", L".ntfs",
        L".ext4", L".vhd", L".dmg", L".cab", L".nsis", L".chm", L".apm", L".wim", L".arj",
        L".lzh", L".lha", L".z", L".taz", L".txz", L".tzst", L".zstd", L".bzip2", L".gzip",
        L".msi", L".msp", L".vhdx", L".avhdx", L".vdi", L".vmdk", L".qcow", L".qcow2",
        L".ext", L".ext2", L".ext3", L".hfs", L".hfsx", L".apfs", L".squashfs", L".cramfs",
        L".udf", L".xar", L".pkg", L".xip", L".img", L".mbr", L".gpt", L".scap", L".uefif",
        L".esd", L".swm", L".ova", L".br", L".lz4", L".lz"};
    const std::wstring ext = lowerExtension(path);
    for (const wchar_t *item : known)
        if (ext == item) return true;
    return false;
}

bool isDirectory(const std::wstring &path) {
    const DWORD attr = ::GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool endsWith001(const std::wstring &path) {
    return path.size() >= 4 && _wcsicmp(path.c_str() + path.size() - 4, L".001") == 0;
}

std::wstring fileName(const std::wstring &path) {
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

std::wstring stemOf(const std::wstring &path) {
    std::wstring name = fileName(path);
    if (!isDirectory(path)) {
        const size_t dot = name.find_last_of(L'.');
        if (dot != std::wstring::npos && dot > 0) name.resize(dot);
    }
    if (name.empty()) name = L"archive";
    return name;
}

std::wstring escapeAmpersands(std::wstring text) {
    std::wstring out;
    out.reserve(text.size() + 4);
    for (wchar_t c : text) {
        if (c == L'&') out += L"&&";
        else if (c >= 0x20) out += c;
    }
    return out;
}

std::wstring shorten(std::wstring text, size_t limit = 64) {
    if (text.size() <= limit) return text;
    const size_t head = limit * 2 / 3;
    return text.substr(0, head) + L"…" + text.substr(text.size() - (limit - head - 1));
}

std::wstring modulePath() {
    std::wstring path(32768, L'\0');
    const DWORD length = ::GetModuleFileNameW(g_module, &path[0], DWORD(path.size()));
    path.resize(length);
    return path;
}

std::wstring exePath() {
    std::wstring path = modulePath();
    const size_t slash = path.find_last_of(L"\\/");
    if (slash != std::wstring::npos) path.resize(slash + 1);
    else path.clear();
    path += L"z-zip.exe";
    return path;
}

bool regWrite(const std::wstring &path, const wchar_t *name, const std::wstring &value) {
    HKEY key = nullptr;
    LONG rc = ::RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, 0,
                                KEY_WRITE, nullptr, &key, nullptr);
    if (rc != ERROR_SUCCESS) return false;
    rc = ::RegSetValueExW(key, name, 0, REG_SZ,
                          reinterpret_cast<const BYTE *>(value.c_str()),
                          DWORD((value.size() + 1) * sizeof(wchar_t)));
    ::RegCloseKey(key);
    return rc == ERROR_SUCCESS;
}

bool regDeleteTree(const std::wstring &path) {
    const LONG rc = ::RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str());
    return rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND || rc == ERROR_PATH_NOT_FOUND;
}

bool registerServer() {
    const std::wstring dll = modulePath();
    const std::wstring clsidKey = std::wstring(L"Software\\Classes\\CLSID\\") + kClsidText;
    bool ok = regWrite(clsidKey, nullptr, L"Z-ZIP Shell Extension");
    ok = regWrite(clsidKey + L"\\InprocServer32", nullptr, dll) && ok;
    ok = regWrite(clsidKey + L"\\InprocServer32", L"ThreadingModel", L"Apartment") && ok;
    const wchar_t *const handlers[] = {
        L"Software\\Classes\\*\\shellex\\ContextMenuHandlers\\Z-ZIP",
        L"Software\\Classes\\Directory\\shellex\\ContextMenuHandlers\\Z-ZIP",
        L"Software\\Classes\\Directory\\Background\\shellex\\ContextMenuHandlers\\Z-ZIP",
        L"Software\\Classes\\Drive\\shellex\\ContextMenuHandlers\\Z-ZIP"};
    for (const wchar_t *handler : handlers) ok = regWrite(handler, nullptr, kClsidText) && ok;
    // Drop the static cascade written by older Z-ZIP builds.
    for (const wchar_t *legacy : {
             L"Software\\Classes\\*\\shell\\Z-ZIP",
             L"Software\\Classes\\Directory\\shell\\Z-ZIP",
             L"Software\\Classes\\Directory\\Background\\shell\\Z-ZIP",
             L"Software\\Classes\\Drive\\shell\\Z-ZIP"})
        regDeleteTree(legacy);
    ::SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return ok;
}

bool unregisterServer() {
    bool ok = true;
    for (const wchar_t *handler : {
             L"Software\\Classes\\*\\shellex\\ContextMenuHandlers\\Z-ZIP",
             L"Software\\Classes\\Directory\\shellex\\ContextMenuHandlers\\Z-ZIP",
             L"Software\\Classes\\Directory\\Background\\shellex\\ContextMenuHandlers\\Z-ZIP",
             L"Software\\Classes\\Drive\\shellex\\ContextMenuHandlers\\Z-ZIP"})
        ok = regDeleteTree(handler) && ok;
    ok = regDeleteTree(std::wstring(L"Software\\Classes\\CLSID\\") + kClsidText) && ok;
    for (const wchar_t *legacy : {
             L"Software\\Classes\\*\\shell\\Z-ZIP",
             L"Software\\Classes\\Directory\\shell\\Z-ZIP",
             L"Software\\Classes\\Directory\\Background\\shell\\Z-ZIP",
             L"Software\\Classes\\Drive\\shell\\Z-ZIP"})
        regDeleteTree(legacy);
    ::SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return ok;
}

class ZZipShell final : public IShellExtInit, public IContextMenu {
public:
    ZZipShell() = default;
    ZZipShell(const ZZipShell &) = delete;
    ZZipShell &operator=(const ZZipShell &) = delete;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override {
        if (!out) return E_INVALIDARG;
        *out = nullptr;
        if (riid == IID_IUnknown || riid == IID_IShellExtInit) {
            *out = static_cast<IShellExtInit *>(this);
            AddRef();
            return S_OK;
        }
        if (riid == IID_IContextMenu) {
            *out = static_cast<IContextMenu *>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ULONG(::InterlockedIncrement(&m_refs)); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG left = ::InterlockedDecrement(&m_refs);
        if (left == 0) delete this;
        return ULONG(left);
    }

    HRESULT STDMETHODCALLTYPE Initialize(PCIDLIST_ABSOLUTE, IDataObject *data, HKEY) override {
        m_paths.clear();
        if (!data) return S_OK;
        FORMATETC format = {CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        STGMEDIUM medium{};
        if (FAILED(data->GetData(&format, &medium))) return S_OK;
        if (HDROP drop = static_cast<HDROP>(::GlobalLock(medium.hGlobal))) {
            const UINT count = ::DragQueryFileW(drop, 0xFFFFFFFFu, nullptr, 0);
            for (UINT i = 0; i < count; ++i) {
                const UINT length = ::DragQueryFileW(drop, i, nullptr, 0);
                if (!length) continue;
                std::wstring path(length + 1, L'\0');
                const UINT got = ::DragQueryFileW(drop, i, &path[0], length + 1);
                path.resize(got);
                if (!path.empty()) m_paths.push_back(path);
            }
            ::GlobalUnlock(medium.hGlobal);
        }
        ::ReleaseStgMedium(&medium);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE QueryContextMenu(HMENU menu, UINT indexMenu, UINT idCmdFirst,
                                               UINT idCmdLast, UINT flags) override {
        if (flags & CMF_DEFAULTONLY) return MAKE_HRESULT(SEVERITY_SUCCESS, 0, 0);
        m_actions = buildActions();
        if (m_actions.empty()) return MAKE_HRESULT(SEVERITY_SUCCESS, 0, 0);
        if (m_actions.size() > idCmdLast - idCmdFirst + 1) return E_FAIL;
        HMENU popup = ::CreatePopupMenu();
        if (!popup) return E_OUTOFMEMORY;
        for (UINT i = 0; i < m_actions.size(); ++i) {
            const std::wstring label = escapeAmpersands(m_actions[i].label);
            ::AppendMenuW(popup, MF_STRING, idCmdFirst + i, label.c_str());
        }
        const int defaultIndex = defaultAction();
        if (defaultIndex >= 0)
            ::SetMenuDefaultItem(popup, idCmdFirst + UINT(defaultIndex), FALSE);
        MENUITEMINFOW info{};
        info.cbSize = sizeof(info);
        info.fMask = MIIM_FTYPE | MIIM_ID | MIIM_SUBMENU | MIIM_STRING | MIIM_STATE;
        info.fType = MFT_STRING;
        info.fState = MFS_ENABLED;
        info.wID = idCmdFirst;
        info.hSubMenu = popup;
        wchar_t title[] = L"Z-ZIP";
        info.dwTypeData = title;
        info.cch = 5;
        if (!::InsertMenuItemW(menu, indexMenu, TRUE, &info)) {
            ::DestroyMenu(popup);
            return E_FAIL;
        }
        return MAKE_HRESULT(SEVERITY_SUCCESS, 0, UINT(m_actions.size()));
    }

    HRESULT STDMETHODCALLTYPE GetCommandString(UINT_PTR idCmd, UINT type, UINT *,
                                               LPSTR name, UINT maxChars) override {
        if (idCmd >= m_actions.size() || !name) return E_INVALIDARG;
        const Action &action = m_actions[idCmd];
        const bool wide = type == GCS_VERBW || type == GCS_HELPTEXTW || type == GCS_VALIDATEW;
        if (type == GCS_VALIDATEA || type == GCS_VALIDATEW) return S_OK;
        const bool isVerb = type == GCS_VERBA || type == GCS_VERBW;
        const std::wstring text = isVerb ? std::wstring(verbText(action.verb)) : action.label;
        if (wide) {
            if (maxChars == 0) return E_INVALIDARG;
            wcsncpy_s(reinterpret_cast<wchar_t *>(name), maxChars, text.c_str(), _TRUNCATE);
        } else {
            if (maxChars == 0) return E_INVALIDARG;
            ::WideCharToMultiByte(CP_ACP, 0, text.c_str(), -1, name, int(maxChars), nullptr, nullptr);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE InvokeCommand(CMINVOKECOMMANDINFO *info) override {
        if (!info) return E_INVALIDARG;
        if (HIWORD(info->lpVerb) != 0) return E_INVALIDARG;
        const UINT index = LOWORD(info->lpVerb);
        if (index >= m_actions.size()) return E_INVALIDARG;
        const Action &action = m_actions[index];
        const std::wstring exe = exePath();
        if (exe.empty() || ::GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES)
            return E_FAIL;
        std::wstring command = L"\"" + exe + L"\" " + verbText(action.verb);
        if (action.verb == Verb::Open && m_paths.empty()) {
            // Directory background: just open the main window.
        } else if (action.allPaths) {
            for (const auto &path : m_paths) command += L" \"" + path + L"\"";
        } else if (!m_paths.empty()) {
            command += L" \"" + m_paths.front() + L"\"";
        }
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        std::vector<wchar_t> buffer(command.begin(), command.end());
        buffer.push_back(L'\0');
        const BOOL started = ::CreateProcessW(
            exe.c_str(), buffer.data(), nullptr, nullptr, FALSE,
            CREATE_UNICODE_ENVIRONMENT, nullptr, nullptr, &startup, &process);
        if (!started) return HRESULT_FROM_WIN32(::GetLastError());
        ::CloseHandle(process.hThread);
        ::CloseHandle(process.hProcess);
        return S_OK;
    }

private:
    int defaultAction() const {
        for (size_t i = 0; i < m_actions.size(); ++i) {
            if (m_actions[i].verb == Verb::Open) return int(i);
            if (m_actions[i].verb == Verb::ExtractTo) return int(i);
        }
        return m_actions.empty() ? -1 : 0;
    }

    std::vector<Action> buildActions() const {
        const bool ru = russianUi();
        std::vector<Action> actions;
        if (m_paths.empty()) {
            actions.push_back({Verb::Open, ru ? L"Открыть Z-ZIP" : L"Open Z-ZIP", false});
            return actions;
        }
        const bool single = m_paths.size() == 1;
        const std::wstring &first = m_paths.front();
        const bool directory = single && isDirectory(first);
        if (single && !directory && isKnownArchive(first)) {
            const std::wstring name = shorten(stemOf(first));
            actions.push_back({Verb::ExtractTo, ru ? L"Распаковать файлы…" : L"Extract files…", false});
            actions.push_back({Verb::ExtractHere, ru ? L"Распаковать здесь" : L"Extract here", false});
            actions.push_back({Verb::ExtractFolder,
                               ru ? L"Распаковать в «" + name + L"/»"
                                  : L"Extract to “" + name + L"/”", false});
            actions.push_back({Verb::Test, ru ? L"Проверить архив" : L"Test archive", false});
            actions.push_back({Verb::Add, ru ? L"Добавить к архиву…" : L"Add to archive…", true});
            actions.push_back({Verb::Add7z,
                               ru ? L"Сжать в «" + name + L".7z»"
                                  : L"Compress to “" + name + L".7z”", true});
            actions.push_back({Verb::AddZip,
                               ru ? L"Сжать в «" + name + L".zip»"
                                  : L"Compress to “" + name + L".zip”", true});
            actions.push_back({Verb::Convert, ru ? L"Конвертировать архив…" : L"Convert archive…", true});
            actions.push_back({Verb::Open, ru ? L"Открыть в Z-ZIP" : L"Open in Z-ZIP", false});
            return actions;
        }
        if (single && !directory && endsWith001(first)) {
            actions.push_back({Verb::Combine, ru ? L"Объединить части…" : L"Combine parts…", false});
        }
        actions.push_back({Verb::Add, ru ? L"Добавить к архиву…" : L"Add to archive…", true});
        if (single) {
            const std::wstring name = shorten(stemOf(first));
            actions.push_back({Verb::Add7z,
                               ru ? L"Сжать в «" + name + L".7z»"
                                  : L"Compress to “" + name + L".7z”", true});
            actions.push_back({Verb::AddZip,
                               ru ? L"Сжать в «" + name + L".zip»"
                                  : L"Compress to “" + name + L".zip”", true});
        } else {
            actions.push_back({Verb::Add7z, ru ? L"Сжать в 7z" : L"Compress to 7z", true});
            actions.push_back({Verb::AddZip, ru ? L"Сжать в ZIP" : L"Compress to ZIP", true});
        }
        if (directory || !single)
            actions.push_back({Verb::AddIso, ru ? L"Создать ISO-образ…" : L"Create ISO image…", true});
        if (directory) actions.push_back({Verb::Open, ru ? L"Открыть в Z-ZIP" : L"Open in Z-ZIP", false});
        return actions;
    }

    LONG m_refs = 1;
    std::vector<std::wstring> m_paths;
    std::vector<Action> m_actions;
};

class Factory final : public IClassFactory {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override {
        if (!out) return E_INVALIDARG;
        *out = nullptr;
        if (riid == IID_IUnknown || riid == IID_IClassFactory) {
            *out = static_cast<IClassFactory *>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ULONG(::InterlockedIncrement(&m_refs)); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG left = ::InterlockedDecrement(&m_refs);
        if (left == 0) delete this;
        return ULONG(left);
    }
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown *outer, REFIID riid, void **out) override {
        if (outer) return CLASS_E_NOAGGREGATION;
        auto *shell = new ZZipShell();
        const HRESULT hr = shell->QueryInterface(riid, out);
        shell->Release();
        return hr;
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) override {
        if (lock) ::InterlockedIncrement(&g_locks);
        else ::InterlockedDecrement(&g_locks);
        return S_OK;
    }

private:
    LONG m_refs = 1;
};

} // namespace

STDAPI DllGetClassObject(REFCLSID clsid, REFIID riid, LPVOID *out) {
    if (!out) return E_INVALIDARG;
    *out = nullptr;
    if (clsid != CLSID_ZZipShell) return CLASS_E_CLASSNOTAVAILABLE;
    auto *factory = new Factory();
    const HRESULT hr = factory->QueryInterface(riid, out);
    factory->Release();
    return hr;
}

STDAPI DllCanUnloadNow(void) {
    return g_locks == 0 ? S_OK : S_FALSE;
}

STDAPI DllRegisterServer(void) {
    return registerServer() ? S_OK : E_FAIL;
}

STDAPI DllUnregisterServer(void) {
    return unregisterServer() ? S_OK : E_FAIL;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = instance;
        ::DisableThreadLibraryCalls(instance);
    }
    return TRUE;
}
