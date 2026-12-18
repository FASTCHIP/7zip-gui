# z-zip Windows x64 installer (NSIS 3, per-user install, no admin).
Unicode true
!include "MUI2.nsh"
!include "FileFunc.nsh"

!ifndef VERSION
  !define VERSION "1.4.1"
!endif
!ifndef VERSION4
  !define VERSION4 "1.4.1.0"
!endif
!ifndef STAGE
  !error "STAGE must point to the standalone tree"
!endif
!ifndef OUTFILE
  !error "OUTFILE must point to the setup .exe"
!endif
!ifndef ICON
  !define ICON "${NSISDIR}\Contrib\Graphics\Icons\modern-install.ico"
!endif

Name "Z-ZIP"
Caption "Z-ZIP ${VERSION} Setup"
BrandingText "Z-ZIP ${VERSION} x64"
OutFile "${OUTFILE}"
InstallDir "$LOCALAPPDATA\Programs\z-zip"
InstallDirRegKey HKCU "Software\z-zip" "InstallDir"
RequestExecutionLevel user
SetCompressor /SOLID lzma
SetCompressorDictSize 32
ShowInstDetails show
ShowUninstDetails show
Icon "${ICON}"
UninstallIcon "${ICON}"
VIProductVersion "${VERSION4}"
VIAddVersionKey "ProductName" "Z-ZIP"
VIAddVersionKey "FileDescription" "Z-ZIP ${VERSION} x64 installer"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "LegalCopyright" "FASTCHIP"
VIAddVersionKey "OriginalFilename" "z-zip-${VERSION}-x64-setup.exe"

!define MUI_ABORTWARNING
!define MUI_ICON "${ICON}"
!define MUI_UNICON "${ICON}"
!define MUI_FINISHPAGE_RUN "$INSTDIR\bin\z-zip.exe"
!define MUI_FINISHPAGE_RUN_TEXT "Launch Z-ZIP"
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"
!insertmacro MUI_LANGUAGE "Russian"

Section "Z-ZIP" SecMain
  SetRegView 64
  SectionIn RO
  SetOutPath "$INSTDIR"
  ; Explorer keeps the classic shell extension DLL mapped. Rename the old copy
  ; so the upgrade can place the new build; Explorer picks it up on restart.
  Delete "$INSTDIRin\z-zip-shell.dll.old"
  ClearErrors
  Rename "$INSTDIRin\z-zip-shell.dll" "$INSTDIRin\z-zip-shell.dll.old"
  IfErrors 0 +2
    Rename "$INSTDIRin\z-zip-shell.dll" "$INSTDIRin\z-zip-shell.dll.old2"
  File /r "${STAGE}\*.*"
  WriteUninstaller "$INSTDIR\uninstall.exe"
  CreateDirectory "$SMPROGRAMS\Z-ZIP"
  CreateShortcut "$SMPROGRAMS\Z-ZIP\Z-ZIP.lnk" \
    "$INSTDIR\bin\z-zip.exe" "" "$INSTDIR\share\icons\z-zip.ico" 0
  CreateShortcut "$SMPROGRAMS\Z-ZIP\Uninstall.lnk" \
    "$INSTDIR\uninstall.exe" "" "$INSTDIR\uninstall.exe" 0
  CreateShortcut "$DESKTOP\Z-ZIP.lnk" \
    "$INSTDIR\bin\z-zip.exe" "" "$INSTDIR\share\icons\z-zip.ico" 0
  WriteRegStr HKCU "Software\z-zip" "InstallDir" "$INSTDIR"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\z-zip" \
    "DisplayName" "Z-ZIP"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\z-zip" \
    "DisplayVersion" "${VERSION}"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\z-zip" \
    "Publisher" "FASTCHIP"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\z-zip" \
    "DisplayIcon" "$INSTDIR\share\icons\z-zip.ico"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\z-zip" \
    "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\z-zip" \
    "UninstallString" '"$INSTDIR\uninstall.exe"'
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\z-zip" \
    "QuietUninstallString" '"$INSTDIR\uninstall.exe" /S'
  WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\z-zip" \
    "NoModify" 1
  WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\z-zip" \
    "NoRepair" 1
  ; Per-user Explorer context menu (classic shell extension DLL).
  DeleteRegKey HKCU "Software\Classes\CLSID\{6E2B7C54-3A1D-4F8B-9C21-7D5E2A9B4C10}"
  DeleteRegKey HKCU "Software\Classes\*\shellex\ContextMenuHandlers\Z-ZIP"
  DeleteRegKey HKCU "Software\Classes\Directory\shellex\ContextMenuHandlers\Z-ZIP"
  DeleteRegKey HKCU "Software\Classes\Directory\Background\shellex\ContextMenuHandlers\Z-ZIP"
  DeleteRegKey HKCU "Software\Classes\Drive\shellex\ContextMenuHandlers\Z-ZIP"
  DeleteRegKey HKCU "Software\Classes\*\shell\Z-ZIP"
  DeleteRegKey HKCU "Software\Classes\Directory\shell\Z-ZIP"
  DeleteRegKey HKCU "Software\Classes\Directory\Background\shell\Z-ZIP"
  DeleteRegKey HKCU "Software\Classes\Drive\shell\Z-ZIP"
  WriteRegStr HKCU "Software\Classes\CLSID\{6E2B7C54-3A1D-4F8B-9C21-7D5E2A9B4C10}" "" "Z-ZIP Shell Extension"
  WriteRegStr HKCU "Software\Classes\CLSID\{6E2B7C54-3A1D-4F8B-9C21-7D5E2A9B4C10}\InprocServer32" "" "$INSTDIR\bin\z-zip-shell.dll"
  WriteRegStr HKCU "Software\Classes\CLSID\{6E2B7C54-3A1D-4F8B-9C21-7D5E2A9B4C10}\InprocServer32" "ThreadingModel" "Apartment"
  WriteRegStr HKCU "Software\Classes\*\shellex\ContextMenuHandlers\Z-ZIP" "" "{6E2B7C54-3A1D-4F8B-9C21-7D5E2A9B4C10}"
  WriteRegStr HKCU "Software\Classes\Directory\shellex\ContextMenuHandlers\Z-ZIP" "" "{6E2B7C54-3A1D-4F8B-9C21-7D5E2A9B4C10}"
  WriteRegStr HKCU "Software\Classes\Directory\Background\shellex\ContextMenuHandlers\Z-ZIP" "" "{6E2B7C54-3A1D-4F8B-9C21-7D5E2A9B4C10}"
  WriteRegStr HKCU "Software\Classes\Drive\shellex\ContextMenuHandlers\Z-ZIP" "" "{6E2B7C54-3A1D-4F8B-9C21-7D5E2A9B4C10}"
  ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
  IntFmt $0 "0x%08X" $0
  WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\z-zip" \
    "EstimatedSize" "$0"
SectionEnd

Section "Uninstall"
  SetRegView 64
  Delete "$DESKTOP\Z-ZIP.lnk"
  Delete "$SMPROGRAMS\Z-ZIP\Z-ZIP.lnk"
  Delete "$SMPROGRAMS\Z-ZIP\Uninstall.lnk"
  RMDir "$SMPROGRAMS\Z-ZIP"
  RMDir /r "$INSTDIR"
  DeleteRegKey HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\z-zip"
  DeleteRegKey HKCU "Software\z-zip"
  DeleteRegKey HKCU "Software\Classes\CLSID\{6E2B7C54-3A1D-4F8B-9C21-7D5E2A9B4C10}"
  DeleteRegKey HKCU "Software\Classes\*\shellex\ContextMenuHandlers\Z-ZIP"
  DeleteRegKey HKCU "Software\Classes\Directory\shellex\ContextMenuHandlers\Z-ZIP"
  DeleteRegKey HKCU "Software\Classes\Directory\Background\shellex\ContextMenuHandlers\Z-ZIP"
  DeleteRegKey HKCU "Software\Classes\Drive\shellex\ContextMenuHandlers\Z-ZIP"
  DeleteRegKey HKCU "Software\Classes\*\shell\Z-ZIP"
  DeleteRegKey HKCU "Software\Classes\Directory\shell\Z-ZIP"
  DeleteRegKey HKCU "Software\Classes\Directory\Background\shell\Z-ZIP"
  DeleteRegKey HKCU "Software\Classes\Drive\shell\Z-ZIP"
SectionEnd
