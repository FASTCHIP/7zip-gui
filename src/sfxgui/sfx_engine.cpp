// Extraction driver for the graphical self-extractor.
//
// Layout on disk: this program is built into CPP/7zip/Bundles/SFXGui of the
// pinned 7-Zip tree, so the relative include paths below are the upstream ones.

#include "sfx_engine.h"
#include "sfx_paths.h"

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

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

  const AString nameFs = us2fs(fullPath);
  const std::string name(nameFs.Ptr());
  const NameVerdict verdict = CheckEntryName(name, false);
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

  FString fullProcessedPath = _directoryPath + nameFs;
  _diskFilePath.assign(nameFs.Ptr());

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

bool PathExists(const FString &path)
{
  struct stat st;
  return lstat(path.Ptr(), &st) == 0;
}

FString JoinPath(const FString &base, const char *leaf)
{
  FString result = base;
  result.Add_PathSepar();
  result += FString(leaf);
  return result;
}

bool RemoveTree(const FString &path)
{
  bool ok = true;
  DIR *dir = opendir(path.Ptr());
  if (!dir)
    return false;
  for (;;)
  {
    const struct dirent *entry = readdir(dir);
    if (!entry)
      break;
    if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
      continue;
    const FString child = JoinPath(path, entry->d_name);
    struct stat st;
    if (lstat(child.Ptr(), &st) != 0)
    {
      ok = false;
      continue;
    }
    if (S_ISDIR(st.st_mode))
    {
      if (!RemoveTree(child))
        ok = false;
      continue;
    }
    if (unlink(child.Ptr()) != 0)
      ok = false;
  }
  closedir(dir);
  if (rmdir(path.Ptr()) != 0)
    ok = false;
  return ok;
}

// Merges the staged tree into the destination, refusing every existing file.
bool MergeTree(const FString &from, const FString &to, std::string &blocked)
{
  DIR *dir = opendir(from.Ptr());
  if (!dir)
    return false;
  bool ok = true;
  for (;;)
  {
    const struct dirent *entry = readdir(dir);
    if (!entry)
      break;
    if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
      continue;
    const FString source = JoinPath(from, entry->d_name);
    const FString target = JoinPath(to, entry->d_name);
    struct stat st;
    if (lstat(source.Ptr(), &st) != 0)
    {
      ok = false;
      continue;
    }
    if (S_ISDIR(st.st_mode))
    {
      struct stat dst;
      if (lstat(target.Ptr(), &dst) == 0)
      {
        if (!S_ISDIR(dst.st_mode))
        {
          blocked = std::string(entry->d_name);
          ok = false;
          continue;
        }
      }
      else if (mkdir(target.Ptr(), 0777) != 0)
      {
        ok = false;
        continue;
      }
      if (!MergeTree(source, target, blocked))
        ok = false;
      rmdir(source.Ptr());
      continue;
    }
    if (PathExists(target))
    {
      blocked = std::string(entry->d_name);
      ok = false;
      continue;
    }
    if (rename(source.Ptr(), target.Ptr()) != 0)
      ok = false;
  }
  closedir(dir);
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
  if (!CheckDestination(destDir).ok)
  {
    result.kind = Result::Failed;
    result.code = "dest";
    result.arg = destDir;
    return result;
  }
  const FString destFs(destDir.c_str());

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
      result.code = callbackSpec->Cancelled() ? "" : "open";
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
    const AString nameFs = us2fs(path);
    const std::string name(nameFs.Ptr());
    const NameVerdict verdict = CheckEntryName(name, false);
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
    target += FString(name.c_str());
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
  staging += FString(".7zip-gui-sfx.");
  {
    char suffix[32];
    std::snprintf(suffix, sizeof(suffix), "%ld", (long)getpid());
    staging += FString(suffix);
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
    RemoveTree(staging);
    if (cancelled)
    {
      result.kind = Result::Cancelled;
      return result;
    }
    result.kind = Result::Failed;
    result.code = callbackSpec->FailCode.empty() ? "corrupt" : callbackSpec->FailCode;
    result.arg = callbackSpec->FailArg;
    return result;
  }

  std::string blocked;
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