# 7zip-gui Windows x64 installer (NSIS 3, per-user install, no admin).
Unicode true
!include "MUI2.nsh"
!include "FileFunc.nsh"

!ifndef VERSION
  !define VERSION "1.2.0"
!endif
!ifndef VERSION4
  !define VERSION4 "1.2.0.0"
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

Name "7-Zip File Manager"
Caption "7-Zip File Manager ${VERSION} Setup"
BrandingText "7-Zip File Manager ${VERSION} x64"
OutFile "${OUTFILE}"
InstallDir "$LOCALAPPDATA\Programs\7zip-gui"
InstallDirRegKey HKCU "Software\7zip-gui" "InstallDir"
RequestExecutionLevel user
SetCompressor /SOLID lzma
SetCompressorDictSize 32
ShowInstDetails show
ShowUninstDetails show
Icon "${ICON}"
UninstallIcon "${ICON}"
VIProductVersion "${VERSION4}"
VIAddVersionKey "ProductName" "7-Zip File Manager"
VIAddVersionKey "FileDescription" "7-Zip File Manager ${VERSION} x64 installer"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "LegalCopyright" "FASTCHIP"
VIAddVersionKey "OriginalFilename" "7zip-gui-${VERSION}-x64-setup.exe"

!define MUI_ABORTWARNING
!define MUI_ICON "${ICON}"
!define MUI_UNICON "${ICON}"
!define MUI_FINISHPAGE_RUN "$INSTDIR\bin\7zip-gui.exe"
!define MUI_FINISHPAGE_RUN_TEXT "Launch 7-Zip File Manager"
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"
!insertmacro MUI_LANGUAGE "Russian"

Section "7-Zip File Manager" SecMain
  SectionIn RO
  SetOutPath "$INSTDIR"
  File /r "${STAGE}\*.*"
  WriteUninstaller "$INSTDIR\uninstall.exe"
  CreateDirectory "$SMPROGRAMS\7-Zip File Manager"
  CreateShortcut "$SMPROGRAMS\7-Zip File Manager\7-Zip File Manager.lnk" \
    "$INSTDIR\bin\7zip-gui.exe" "" "$INSTDIR\share\icons\7zip-gui.ico" 0
  CreateShortcut "$SMPROGRAMS\7-Zip File Manager\Uninstall.lnk" \
    "$INSTDIR\uninstall.exe" "" "$INSTDIR\uninstall.exe" 0
  CreateShortcut "$DESKTOP\7-Zip File Manager.lnk" \
    "$INSTDIR\bin\7zip-gui.exe" "" "$INSTDIR\share\icons\7zip-gui.ico" 0
  WriteRegStr HKCU "Software\7zip-gui" "InstallDir" "$INSTDIR"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\7zip-gui" \
    "DisplayName" "7-Zip File Manager"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\7zip-gui" \
    "DisplayVersion" "${VERSION}"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\7zip-gui" \
    "Publisher" "FASTCHIP"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\7zip-gui" \
    "DisplayIcon" "$INSTDIR\share\icons\7zip-gui.ico"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\7zip-gui" \
    "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\7zip-gui" \
    "UninstallString" '"$INSTDIR\uninstall.exe"'
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\7zip-gui" \
    "QuietUninstallString" '"$INSTDIR\uninstall.exe" /S'
  WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\7zip-gui" \
    "NoModify" 1
  WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\7zip-gui" \
    "NoRepair" 1
  ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
  IntFmt $0 "0x%08X" $0
  WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\7zip-gui" \
    "EstimatedSize" "$0"
SectionEnd

Section "Uninstall"
  Delete "$DESKTOP\7-Zip File Manager.lnk"
  Delete "$SMPROGRAMS\7-Zip File Manager\7-Zip File Manager.lnk"
  Delete "$SMPROGRAMS\7-Zip File Manager\Uninstall.lnk"
  RMDir "$SMPROGRAMS\7-Zip File Manager"
  RMDir /r "$INSTDIR"
  DeleteRegKey HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\7zip-gui"
  DeleteRegKey HKCU "Software\7zip-gui"
SectionEnd
