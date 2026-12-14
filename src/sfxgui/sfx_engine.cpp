// Extraction driver for the graphical self-extractor.
//
// Layout on disk: this program is built into CPP/7zip/Bundles/SFXGui of the
// pinned 7-Zip tree, so the relative include paths below are the upstream ones.

#include "sfx_engine.h"
#include "sfx_paths.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <windows.h>

#include <cwchar>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "../../../../C/CpuArch.h"
#include "../../../Common/MyWindows.h"
#include "../../../Common/MyInitGuid.h"
#include "../../../Common/MyString.h"
#include "../../../Common/MyVector.h"
#include "../../../Common/MyCom.h"
#include "../../../Windows/FileDir.h"
#include "../../../Windows/FileFind.h"
#include "../../../Windows/FileName.h"
#include "../../../Windows/PropVariant.h"
#include "../../Common/FileStreams.h"
#include "../../../Common/StringConvert.h"
#include "../../UI/Common/LoadCodecs.h"
#include "../../UI/Common/OpenArchive.h"
#include "../../IPassword.h"

using namespace NWindows;
using namespace NFile;
using namespace NDir;

namespace sez7sfx
{
namespace
{
FString JoinPath(const FString &base, const FChar *leaf)
{
  FString result = base;
  result.Add_PathSepar();
  result += leaf;
  return result;
}

// ------------------------------------------------------ text and file system
// FString holds wchar_t on Windows and char elsewhere, so every path crosses
// the boundary through these helpers instead of a #ifdef at each call site.
#if defined(_WIN32)
const bool kWindowsRules = true;

inline FString FromUtf8(const std::string &text)
{
  AString ansi;
  ansi = text.c_str();
  return MultiByteToUnicodeString(ansi, CP_UTF8);
}

inline std::string ToUtf8(const FString &path)
{
  const AString ansi = UnicodeStringToMultiByte(UString(path), CP_UTF8);
  return std::string(ansi.Ptr(), ansi.Len());
}

inline bool OsExists(const FString &path)
{
  return GetFileAttributesW(path.Ptr()) != INVALID_FILE_ATTRIBUTES;
}

inline bool OsIsDir(const FString &path)
{
  const DWORD attributes = GetFileAttributesW(path.Ptr());
  return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

inline bool OsUnlink(const FString &path) { return DeleteFileW(path.Ptr()) != 0; }
inline bool OsRmdir(const FString &path) { return RemoveDirectoryW(path.Ptr()) != 0; }
inline bool OsMkdir(const FString &path) { return CreateDirectoryW(path.Ptr(), NULL) != 0; }
inline bool OsRename(const FString &from, const FString &to)
{
  return MoveFileExW(from.Ptr(), to.Ptr(), MOVEFILE_WRITE_THROUGH) != 0;
}

struct DirEntry
{
  FString name;
  bool isDir = false;
};

inline bool ListDir(const FString &dir, std::vector<DirEntry> &entries)
{
  entries.clear();
  FString pattern = dir;
  pattern.Add_PathSepar();
  pattern += FTEXT("*");
  WIN32_FIND_DATAW found;
  HANDLE handle = FindFirstFileW(pattern.Ptr(), &found);
  if (handle == INVALID_HANDLE_VALUE)
    return false;
  do
  {
    if (wcscmp(found.cFileName, L".") == 0 || wcscmp(found.cFileName, L"..") == 0)
      continue;
    DirEntry entry;
    entry.name = found.cFileName;
    entry.isDir = (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    entries.push_back(entry);
  } while (FindNextFileW(handle, &found));
  FindClose(handle);
  return true;
}

inline unsigned long ProcessId() { return (unsigned long)GetCurrentProcessId(); }
#else
const bool kWindowsRules = false;

inline FString FromUtf8(const std::string &text) { return FString(text.c_str()); }
inline std::string ToUtf8(const FString &path) { return std::string(path.Ptr()); }

inline bool OsExists(const FString &path)
{
  struct stat st;
  return lstat(path.Ptr(), &st) == 0;
}

inline bool OsIsDir(const FString &path)
{
  struct stat st;
  return lstat(path.Ptr(), &st) == 0 && S_ISDIR(st.st_mode);
}

inline bool OsUnlink(const FString &path) { return unlink(path.Ptr()) == 0; }
inline bool OsRmdir(const FString &path) { return rmdir(path.Ptr()) == 0; }
inline bool OsMkdir(const FString &path) { return mkdir(path.Ptr(), 0777) == 0; }
inline bool OsRename(const FString &from, const FString &to) { return rename(from.Ptr(), to.Ptr()) == 0; }

struct DirEntry
{
  FString name;
  bool isDir = false;
};

// lstat, so a symbolic link counts as a file: it is removed, never followed.
inline bool ListDir(const FString &dir, std::vector<DirEntry> &entries)
{
  entries.clear();
  DIR *handle = opendir(dir.Ptr());
  if (!handle)
    return false;
  for (;;)
  {
    const struct dirent *item = readdir(handle);
    if (!item)
      break;
    if (strcmp(item->d_name, ".") == 0 || strcmp(item->d_name, "..") == 0)
      continue;
    DirEntry entry;
    entry.name = item->d_name;
    const FString child = JoinPath(dir, item->d_name);
    struct stat st;
    entry.isDir = lstat(child.Ptr(), &st) == 0 && S_ISDIR(st.st_mode);
    entries.push_back(entry);
  }
  closedir(handle);
  return true;
}

inline unsigned long ProcessId() { return (unsigned long)getpid(); }
#endif

struct CProcessedFileInfo
{
  FILETIME MTime;
  bool IsDir;
  UInt32 Attributes;
};

class CSfxExtractCallback Z7_final : public IArchiveExtractCallback,
                                     public ICryptoGetTextPassword,
                                     public IOpenCallbackUI,
                                     public CMyUnknownImp
{
  Z7_COM_QI_BEGIN2(IArchiveExtractCallback)
  Z7_COM_QI_ENTRY(ICryptoGetTextPassword)
  Z7_COM_QI_END
  Z7_COM_ADDREF_RELEASE

  Z7_IFACE_COM7_IMP(IProgress)
  Z7_IFACE_COM7_IMP(IArchiveExtractCallback)
  Z7_IFACE_COM7_IMP(ICryptoGetTextPassword)
  Z7_IFACE_IMP(IOpenCallbackUI)

  CMyComPtr<IInArchive> _archiveHandler;
  FString _directoryPath;
  UString _itemDefaultName;
  FILETIME _defaultMTime;
  UInt32 _defaultAttributes;
  bool _extractMode;
  bool _cancelled;
  UString _password;
  bool _passwordAsked;
  unsigned _files;
  UInt64 _total;
  COutFileStream *_outFileStreamSpec;
  CMyComPtr<ISequentialOutStream> _outFileStream;
  CProcessedFileInfo _processedFileInfo;
  std::string _diskFilePath;

  Ui *_ui;

public:
  bool IsCorrupt;
  std::string FailCode;
  std::string FailArg;
  // True once the archive asked for a password. A failed open after that is a
  // password problem, not a damaged file.
  bool PasswordAsked() const { return _passwordAsked; }
  // Drop the open output file. Windows cannot delete a directory whose file is
  // still open, so the staging tree is removed only after this call.
  void CloseOutput()
  {
    if (_outFileStreamSpec)
      _outFileStreamSpec->Close();
    _outFileStream.Release();
  }

  CSfxExtractCallback() : _defaultAttributes(0), _extractMode(false), _cancelled(false),
                          _passwordAsked(false), _files(0), _total(0),
                          _outFileStreamSpec(NULL), _ui(NULL), IsCorrupt(false)
  {
    _defaultMTime.dwLowDateTime = 0;
    _defaultMTime.dwHighDateTime = 0;
    _processedFileInfo.MTime = _defaultMTime;
    _processedFileInfo.IsDir = false;
    _processedFileInfo.Attributes = 0;
  }

  void Init(IInArchive *archiveHandler, const FString &directoryPath, Ui *ui)
  {
    _archiveHandler = archiveHandler;
    _directoryPath = directoryPath;
    NName::NormalizeDirPathPrefix(_directoryPath);
    _itemDefaultName = (UString) "Default";
    _ui = ui;
  }

  bool Cancelled() const { return _cancelled; }
};

Z7_COM7F_IMF(CSfxExtractCallback::SetTotal(UInt64 size))
{
  _total = size;
  if (_ui)
  {
    _ui->Pump();
    if (_ui->Cancelled())
    {
      _cancelled = true;
      return E_ABORT;
    }
    _ui->Progress(0, _total);
  }
  return S_OK;
}

Z7_COM7F_IMF(CSfxExtractCallback::SetCompleted(const UInt64 *completeValue))
{
  if (_ui)
  {
    _ui->Pump();
    if (_ui->Cancelled())
    {
      _cancelled = true;
      return E_ABORT;
    }
    _ui->Progress(completeValue ? *completeValue : 0, _total);
  }
  return S_OK;
}

Z7_COM7F_IMF(CSfxExtractCallback::GetStream(UInt32 index,
                                            ISequentialOutStream **outStream, Int32 askExtractMode))
{
  *outStream = NULL;
  _outFileStream.Release();
  if (_ui)
  {
    _ui->Pump();
    if (_ui->Cancelled())
    {
      _cancelled = true;
      return E_ABORT;
    }
  }

  UString fullPath;
  {
    NCOM::CPropVariant prop;
    RINOK(_archiveHandler->GetProperty(index, kpidPath, &prop))
    if (prop.vt == VT_EMPTY)
      fullPath = _itemDefaultName;
    else
    {
      if (prop.vt != VT_BSTR)
        return E_FAIL;
      fullPath.SetFromBstr(prop.bstrVal);
    }
  }

  const std::string name = ToUtf8(us2fs(fullPath));
  const NameVerdict verdict = CheckEntryName(name, kWindowsRules);
  if (!verdict.ok)
  {
    FailCode = "unsafe";
    FailArg = name;
    return E_ABORT;
  }

  if (askExtractMode != NArchive::NExtract::NAskMode::kExtract)
    return S_OK;

  {
    NCOM::CPropVariant prop;
    RINOK(_archiveHandler->GetProperty(index, kpidAttrib, &prop))
    _processedFileInfo.Attributes = (prop.vt == VT_UI4) ? prop.ulVal : _defaultAttributes;
    RINOK(_archiveHandler->GetProperty(index, kpidIsDir, &prop))
    _processedFileInfo.IsDir = (prop.vt == VT_BOOL) ? VARIANT_BOOLToBool(prop.boolVal) : false;
    RINOK(_archiveHandler->GetProperty(index, kpidMTime, &prop))
    _processedFileInfo.MTime = (prop.vt == VT_FILETIME) ? prop.filetime : _defaultMTime;

    NCOM::CPropVariant antiProp;
    RINOK(_archiveHandler->GetProperty(index, kpidIsAnti, &antiProp))
    if (antiProp.vt == VT_BOOL && VARIANT_BOOLToBool(antiProp.boolVal))
    {
      FailCode = "unsafe";
      FailArg = name;
      return E_ABORT;
    }
  }

  FString fullProcessedPath = _directoryPath + FromUtf8(name);
  _diskFilePath.assign(name);

  if (_processedFileInfo.IsDir)
  {
    CreateComplexDir(fullProcessedPath);
    return S_OK;
  }

  {
    const size_t slash = _diskFilePath.find_last_of('/');
    if (slash != std::string::npos && slash > 0)
    {
      const FString parent(_diskFilePath.substr(0, slash).c_str());
      CreateComplexDir(parent);
    }
  }

  _outFileStreamSpec = new COutFileStream;
  CMyComPtr<ISequentialOutStream> outStreamLoc(_outFileStreamSpec);
  if (!_outFileStreamSpec->Create_ALWAYS(fullProcessedPath))
  {
    FailCode = "write";
    FailArg = _diskFilePath;
    return E_ABORT;
  }
  _outFileStream = outStreamLoc;
  *outStream = outStreamLoc.Detach();
  return S_OK;
}

Z7_COM7F_IMF(CSfxExtractCallback::PrepareOperation(Int32 askExtractMode))
{
  _extractMode = (askExtractMode == NArchive::NExtract::NAskMode::kExtract);
  return S_OK;
}

Z7_COM7F_IMF(CSfxExtractCallback::SetOperationResult(Int32 resultEOperationResult))
{
  switch (resultEOperationResult)
  {
  case NArchive::NExtract::NOperationResult::kOK:
    break;
  default:
  {
    _outFileStream.Release();
    if (resultEOperationResult == NArchive::NExtract::NOperationResult::kUnsupportedMethod)
    {
      FailCode = "unsupported";
    }
    else
    {
      IsCorrupt = true;
      FailCode = "corrupt";
    }
    return E_ABORT;
  }
  }
  if (_outFileStream != NULL)
  {
    RINOK(_outFileStreamSpec->Close())
  }
  _outFileStream.Release();
  if (_extractMode && !_processedFileInfo.IsDir)
    ++_files;
  return S_OK;
}

Z7_COM7F_IMF(CSfxExtractCallback::CryptoGetTextPassword(BSTR *password))
{
  if (!_passwordAsked)
  {
    _passwordAsked = true;
    std::string utf8;
    if (_ui && _ui->AskPassword(utf8) && !utf8.empty())
      _password = fs2us(FString(utf8.c_str()));
  }
  if (_password.IsEmpty())
    return E_ABORT;
  return StringToBstr(_password.Ptr(), password);
}

HRESULT CSfxExtractCallback::Open_CheckBreak()
{
  if (_ui)
  {
    _ui->Pump();
    if (_ui->Cancelled())
    {
      _cancelled = true;
      return E_ABORT;
    }
  }
  return S_OK;
}

HRESULT CSfxExtractCallback::Open_SetTotal(const UInt64 * /* numFiles */, const UInt64 * /* numBytes */)
{
  return S_OK;
}

HRESULT CSfxExtractCallback::Open_SetCompleted(const UInt64 * /* numFiles */, const UInt64 * /* numBytes */)
{
  return Open_CheckBreak();
}

HRESULT CSfxExtractCallback::Open_Finished()
{
  return S_OK;
}

HRESULT CSfxExtractCallback::Open_CryptoGetTextPassword(BSTR *password)
{
  return CryptoGetTextPassword(password);
}

// ---------------------------------------------------------------- file system

bool PathExists(const FString &path) { return OsExists(path); }

bool RemoveTree(const FString &path)
{
  std::vector<DirEntry> entries;
  if (!ListDir(path, entries))
    return false;
  bool ok = true;
  for (size_t i = 0; i < entries.size(); ++i)
  {
    const FString child = JoinPath(path, entries[i].name.Ptr());
    if (entries[i].isDir)
    {
      if (!RemoveTree(child))
        ok = false;
      continue;
    }
    if (!OsUnlink(child))
      ok = false;
  }
  if (!OsRmdir(path))
    ok = false;
  return ok;
}

// Merges the staged tree into the destination, refusing every existing file.
bool MergeTree(const FString &from, const FString &to, std::string &blocked)
{
  std::vector<DirEntry> entries;
  if (!ListDir(from, entries))
    return false;
  bool ok = true;
  for (size_t i = 0; i < entries.size(); ++i)
  {
    const FString source = JoinPath(from, entries[i].name.Ptr());
    const FString target = JoinPath(to, entries[i].name.Ptr());
    if (entries[i].isDir)
    {
      if (OsExists(target))
      {
        if (!OsIsDir(target))
        {
          blocked = ToUtf8(entries[i].name);
          ok = false;
          continue;
        }
      }
      else if (!OsMkdir(target))
      {
        ok = false;
        continue;
      }
      if (!MergeTree(source, target, blocked))
        ok = false;
      OsRmdir(source);
      continue;
    }
    if (PathExists(target))
    {
      blocked = ToUtf8(entries[i].name);
      ok = false;
      continue;
    }
    if (!OsRename(source, target))
      ok = false;
  }
  return ok;
}

bool ReadItem(IInArchive *archive, UInt32 index, UString &path, bool &isDir, UInt64 &size, bool &isAnti)
{
  NCOM::CPropVariant prop;
  if (archive->GetProperty(index, kpidPath, &prop) != S_OK)
    return false;
  path.Empty();
  if (prop.vt == VT_BSTR)
    path.SetFromBstr(prop.bstrVal);
  if (archive->GetProperty(index, kpidIsDir, &prop) != S_OK)
    return false;
  isDir = (prop.vt == VT_BOOL) ? VARIANT_BOOLToBool(prop.boolVal) : false;
  if (archive->GetProperty(index, kpidSize, &prop) != S_OK)
    return false;
  size = (prop.vt == VT_UI8) ? prop.uhVal.QuadPart : 0;
  if (archive->GetProperty(index, kpidIsAnti, &prop) != S_OK)
    return false;
  isAnti = (prop.vt == VT_BOOL) ? VARIANT_BOOLToBool(prop.boolVal) : false;
  return true;
}

} // namespace

Result Extract(const std::string &archivePath, const std::string &destDir, Ui *ui)
{
  Result result;
  if (!CheckDestination(destDir, kWindowsRules).ok)
  {
    result.kind = Result::Failed;
    result.code = "dest";
    result.arg = destDir;
    return result;
  }
  const FString destFs = FromUtf8(destDir);

  CCodecs *codecsSpec = new CCodecs;
  CMyComPtr<IUnknown> codecsRef = codecsSpec;
  {
    const HRESULT hr = codecsSpec->Load();
    if (hr != S_OK)
    {
      result.kind = Result::Failed;
      result.code = "open";
      return result;
    }
  }

  CSfxExtractCallback *callbackSpec = new CSfxExtractCallback;
  CMyComPtr<IArchiveExtractCallback> callback = callbackSpec;
  callbackSpec->Init(NULL, FString(), ui);

  CArchiveLink archiveLink;
  {
    CObjectVector<COpenType> incl;
    CIntVector excl;
    COpenOptions options;
    options.codecs = codecsSpec;
    options.types = &incl;
    options.excludedFormats = &excl;
    options.filePath = fs2us(FString(archivePath.c_str()));
    const HRESULT hr = archiveLink.Open2(options, callbackSpec);
    if (hr != S_OK || !archiveLink.IsOpen)
    {
      result.kind = callbackSpec->Cancelled() ? Result::Cancelled : Result::Failed;
      // Missing or wrong password: the archive asked and the open still failed.
      // Front-ends show "a correct password is required" and keep the window
      // open so the user can enter one and try again.
      result.code = callbackSpec->Cancelled() ? ""
                                              : callbackSpec->PasswordAsked() ? "password" : "open";
      return result;
    }
  }

  IInArchive *archive = archiveLink.GetArchive();
  UInt32 items = 0;
  if (!archive || archive->GetNumberOfItems(&items) != S_OK || items == 0)
  {
    result.kind = Result::Failed;
    result.code = "empty";
    return result;
  }

  // Validate every name and look for collisions before touching the disk.
  UInt64 total = 0;
  UInt32 fileCount = 0;
  for (UInt32 i = 0; i < items; i++)
  {
    UString path;
    bool isDir = false;
    bool isAnti = false;
    UInt64 size = 0;
    if (!ReadItem(archive, i, path, isDir, size, isAnti))
    {
      result.kind = Result::Failed;
      result.code = "open";
      return result;
    }
    const std::string name = ToUtf8(us2fs(path));
    const NameVerdict verdict = CheckEntryName(name, kWindowsRules);
    if (!verdict.ok || isAnti)
    {
      result.kind = Result::Failed;
      result.code = "unsafe";
      result.arg = name;
      return result;
    }
    if (isDir)
      continue;
    total += size;
    ++fileCount;
    FString target = destFs;
    target.Add_PathSepar();
    target += FromUtf8(name);
    if (PathExists(target))
    {
      result.kind = Result::Failed;
      result.code = "exists";
      result.arg = name;
      return result;
    }
  }
  result.bytes = total;

  // Stage everything inside the destination so the final move is a rename.
  FString staging = destFs;
  staging.Add_PathSepar();
  staging += FromUtf8(".7zip-gui-sfx.");
  {
    char suffix[32];
    std::snprintf(suffix, sizeof(suffix), "%lu", ProcessId());
    staging += FromUtf8(suffix);
  }
  if (PathExists(staging))
    RemoveTree(staging);
  if (!CreateComplexDir(staging))
  {
    result.kind = Result::Failed;
    result.code = "temp";
    return result;
  }

  callbackSpec->Init(archive, staging, ui);
  if (ui)
    ui->SetStatus("extract", std::string());
  const HRESULT hr = archive->Extract(NULL, (UInt32)(Int32)-1, false, callback);

  if (hr != S_OK || callbackSpec->IsCorrupt || !callbackSpec->FailCode.empty())
  {
    const bool cancelled = callbackSpec->Cancelled();
    callbackSpec->CloseOutput();
    RemoveTree(staging);
    if (cancelled)
    {
      result.kind = Result::Cancelled;
      // A staging tree that survived cleanup would leave partial data behind.
      if (PathExists(staging))
      {
        result.kind = Result::Failed;
        result.code = "cleanup";
        result.arg = ToUtf8(staging);
      }
      return result;
    }
    result.kind = Result::Failed;
    result.code = callbackSpec->FailCode.empty() ? "corrupt" : callbackSpec->FailCode;
    result.arg = callbackSpec->FailArg;
    return result;
  }

  std::string blocked;
  callbackSpec->CloseOutput();
  if (!MergeTree(staging, destFs, blocked))
  {
    RemoveTree(staging);
    result.kind = Result::Failed;
    result.code = blocked.empty() ? "move" : "exists";
    result.arg = blocked;
    return result;
  }
  if (PathExists(staging))
    RemoveTree(staging);
  result.kind = Result::Ok;
  result.files = fileCount;
  return result;
}
} // namespace sez7sfx