# z-zip Windows x64 installer (NSIS 3, per-user install, no admin).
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
LangString CM_ADD ${LANG_RUSSIAN} "Добавить к архиву…"
LangString CM_ADD ${LANG_ENGLISH} "Add to archive…"
LangString CM_ADD7Z ${LANG_RUSSIAN} "Быстро сжать в 7z"
LangString CM_ADD7Z ${LANG_ENGLISH} "Quick compress to 7z"
LangString CM_ADDZIP ${LANG_RUSSIAN} "Быстро сжать в ZIP"
LangString CM_ADDZIP ${LANG_ENGLISH} "Quick compress to ZIP"
LangString CM_ADDVOL ${LANG_RUSSIAN} "Создать многотомный архив…"
LangString CM_ADDVOL ${LANG_ENGLISH} "Split archive into volumes…"
LangString CM_SPLIT ${LANG_RUSSIAN} "Разделить файл без сжатия…"
LangString CM_SPLIT ${LANG_ENGLISH} "Split file without compression…"
LangString CM_COMBINE ${LANG_RUSSIAN} "Объединить части (.001)…"
LangString CM_COMBINE ${LANG_ENGLISH} "Combine parts (.001)…"
LangString CM_EXTRACT_HERE ${LANG_RUSSIAN} "Распаковать здесь"
LangString CM_EXTRACT_HERE ${LANG_ENGLISH} "Extract here"
LangString CM_EXTRACT_FOLDER ${LANG_RUSSIAN} "Распаковать в подпапку"
LangString CM_EXTRACT_FOLDER ${LANG_ENGLISH} "Extract to subfolder"
LangString CM_EXTRACT_TO ${LANG_RUSSIAN} "Распаковать в…"
LangString CM_EXTRACT_TO ${LANG_ENGLISH} "Extract to…"
LangString CM_TEST ${LANG_RUSSIAN} "Тестировать"
LangString CM_TEST ${LANG_ENGLISH} "Test"
LangString CM_OPEN ${LANG_RUSSIAN} "Открыть в Z-ZIP"
LangString CM_OPEN ${LANG_ENGLISH} "Open in Z-ZIP"

Section "Z-ZIP" SecMain
  SectionIn RO
  SetOutPath "$INSTDIR"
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
  ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
  ; Classic Explorer context menu cascade, per-user.
  DeleteRegKey HKCU "Software\Classes\*\shell\Z-ZIP"
  DeleteRegKey HKCU "Software\Classes\Directory\shell\Z-ZIP"
  DeleteRegKey HKCU "Software\Classes\Directory\Background\shell\Z-ZIP"
  DeleteRegKey HKCU "Software\Classes\Drive\shell\Z-ZIP"
  WriteRegStr HKCU "Software\Classes\*\shell\Z-ZIP" "MUIVerb" "Z-ZIP"
  WriteRegStr HKCU "Software\Classes\*\shell\Z-ZIP" "SubCommands" ""
  WriteRegStr HKCU "Software\Classes\*\shell\Z-ZIP" "Icon" "$INSTDIR\bin\z-zip.exe"
  WriteRegStr HKCU "Software\Classes\*\shell\Z-ZIP\shell\add" "MUIVerb" "$(CM_ADD)"
  WriteRegStr HKCU "Software\Classes\*\shell\Z-ZIP\shell\add\command" "" '"$INSTDIR\bin\z-zip.exe" add "%1"'
  WriteRegStr HKCU "Software\Classes\*\shell\Z-ZIP\shell\add-7z" "MUIVerb" "$(CM_ADD7Z)"
  WriteRegStr HKCU "Software\Classes\*\shell\Z-ZIP\shell\add-7z\command" "" '"$INSTDIR\bin\z-zip.exe" add-7z "%1"'
  WriteRegStr HKCU "Software\Classes\*\shell\Z-ZIP\shell\add-zip" "MUIVerb" "$(CM_ADDZIP)"
  WriteRegStr HKCU "Software\Classes\*\shell\Z-ZIP\shell\add-zip\command" "" '"$INSTDIR\bin\z-zip.exe" add-zip "%1"'
  WriteRegStr HKCU "Software\Classes\*\shell\Z-ZIP\shell\add-volume" "MUIVerb" "$(CM_ADDVOL)"
  WriteRegStr HKCU "Software\Classes\*\shell\Z-ZIP\shell\add-volume\command" "" '"$INSTDIR\bin\z-zip.exe" add-volume "%1"'
  WriteRegStr HKCU "Software\Classes\*\shell\Z-ZIP\shell\split" "MUIVerb" "$(CM_SPLIT)"
  WriteRegStr HKCU "Software\Classes\*\shell\Z-ZIP\shell\split\command" "" '"$INSTDIR\bin\z-zip.exe" split "%1"'
  WriteRegStr HKCU "Software\Classes\*\shell\Z-ZIP\shell\combine" "MUIVerb" "$(CM_COMBINE)"
  WriteRegStr HKCU "Software\Classes\*\shell\Z-ZIP\shell\combine\command" "" '"$INSTDIR\bin\z-zip.exe" combine "%1"'
  WriteRegStr HKCU "Software\Classes\*\shell\Z-ZIP\shell\extract-here" "MUIVerb" "$(CM_EXTRACT_HERE)"
  WriteRegStr HKCU "Software\Classes\*\shell\Z-ZIP\shell\extract-here\command" "" '"$INSTDIR\bin\z-zip.exe" extract-here "%1"'
  WriteRegStr HKCU "Software\Classes\*\shell\Z-ZIP\shell\extract-folder" "MUIVerb" "$(CM_EXTRACT_FOLDER)"
  WriteRegStr HKCU "Software\Classes\*\shell\Z-ZIP\shell\extract-folder\command" "" '"$INSTDIR\bin\z-zip.exe" extract-folder "%1"'
  WriteRegStr HKCU "Software\Classes\*\shell\Z-ZIP\shell\extract-to" "MUIVerb" "$(CM_EXTRACT_TO)"
  WriteRegStr HKCU "Software\Classes\*\shell\Z-ZIP\shell\extract-to\command" "" '"$INSTDIR\bin\z-zip.exe" extract-to "%1"'
  WriteRegStr HKCU "Software\Classes\*\shell\Z-ZIP\shell\test" "MUIVerb" "$(CM_TEST)"
  WriteRegStr HKCU "Software\Classes\*\shell\Z-ZIP\shell\test\command" "" '"$INSTDIR\bin\z-zip.exe" test "%1"'
  WriteRegStr HKCU "Software\Classes\*\shell\Z-ZIP\shell\open" "MUIVerb" "$(CM_OPEN)"
  WriteRegStr HKCU "Software\Classes\*\shell\Z-ZIP\shell\open\command" "" '"$INSTDIR\bin\z-zip.exe" open "%1"'

  WriteRegStr HKCU "Software\Classes\Directory\shell\Z-ZIP" "MUIVerb" "Z-ZIP"
  WriteRegStr HKCU "Software\Classes\Directory\shell\Z-ZIP" "SubCommands" ""
  WriteRegStr HKCU "Software\Classes\Directory\shell\Z-ZIP" "Icon" "$INSTDIR\bin\z-zip.exe"
  WriteRegStr HKCU "Software\Classes\Directory\shell\Z-ZIP\shell\add" "MUIVerb" "$(CM_ADD)"
  WriteRegStr HKCU "Software\Classes\Directory\shell\Z-ZIP\shell\add\command" "" '"$INSTDIR\bin\z-zip.exe" add "%1"'
  WriteRegStr HKCU "Software\Classes\Directory\shell\Z-ZIP\shell\add-7z" "MUIVerb" "$(CM_ADD7Z)"
  WriteRegStr HKCU "Software\Classes\Directory\shell\Z-ZIP\shell\add-7z\command" "" '"$INSTDIR\bin\z-zip.exe" add-7z "%1"'
  WriteRegStr HKCU "Software\Classes\Directory\shell\Z-ZIP\shell\add-zip" "MUIVerb" "$(CM_ADDZIP)"
  WriteRegStr HKCU "Software\Classes\Directory\shell\Z-ZIP\shell\add-zip\command" "" '"$INSTDIR\bin\z-zip.exe" add-zip "%1"'
  WriteRegStr HKCU "Software\Classes\Directory\shell\Z-ZIP\shell\add-volume" "MUIVerb" "$(CM_ADDVOL)"
  WriteRegStr HKCU "Software\Classes\Directory\shell\Z-ZIP\shell\add-volume\command" "" '"$INSTDIR\bin\z-zip.exe" add-volume "%1"'
  WriteRegStr HKCU "Software\Classes\Directory\shell\Z-ZIP\shell\open" "MUIVerb" "$(CM_OPEN)"
  WriteRegStr HKCU "Software\Classes\Directory\shell\Z-ZIP\shell\open\command" "" '"$INSTDIR\bin\z-zip.exe" open "%1"'

  WriteRegStr HKCU "Software\Classes\Drive\shell\Z-ZIP" "MUIVerb" "Z-ZIP"
  WriteRegStr HKCU "Software\Classes\Drive\shell\Z-ZIP" "SubCommands" ""
  WriteRegStr HKCU "Software\Classes\Drive\shell\Z-ZIP" "Icon" "$INSTDIR\bin\z-zip.exe"
  WriteRegStr HKCU "Software\Classes\Drive\shell\Z-ZIP\shell\open" "MUIVerb" "$(CM_OPEN)"
  WriteRegStr HKCU "Software\Classes\Drive\shell\Z-ZIP\shell\open\command" "" '"$INSTDIR\bin\z-zip.exe" open "%1"'

  WriteRegStr HKCU "Software\Classes\Directory\Background\shell\Z-ZIP" "MUIVerb" "Z-ZIP"
  WriteRegStr HKCU "Software\Classes\Directory\Background\shell\Z-ZIP" "SubCommands" ""
  WriteRegStr HKCU "Software\Classes\Directory\Background\shell\Z-ZIP" "Icon" "$INSTDIR\bin\z-zip.exe"
  WriteRegStr HKCU "Software\Classes\Directory\Background\shell\Z-ZIP\shell\open" "MUIVerb" "$(CM_OPEN)"
  WriteRegStr HKCU "Software\Classes\Directory\Background\shell\Z-ZIP\shell\open\command" "" '"$INSTDIR\bin\z-zip.exe" open'
  IntFmt $0 "0x%08X" $0
  WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\z-zip" \
    "EstimatedSize" "$0"
SectionEnd

Section "Uninstall"
  Delete "$DESKTOP\Z-ZIP.lnk"
  Delete "$SMPROGRAMS\Z-ZIP\Z-ZIP.lnk"
  Delete "$SMPROGRAMS\Z-ZIP\Uninstall.lnk"
  RMDir "$SMPROGRAMS\Z-ZIP"
  RMDir /r "$INSTDIR"
  DeleteRegKey HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\z-zip"
  DeleteRegKey HKCU "Software\z-zip"
  DeleteRegKey HKCU "Software\Classes\*\shell\Z-ZIP"
  DeleteRegKey HKCU "Software\Classes\Directory\shell\Z-ZIP"
  DeleteRegKey HKCU "Software\Classes\Directory\Background\shell\Z-ZIP"
  DeleteRegKey HKCU "Software\Classes\Drive\shell\Z-ZIP"
SectionEnd
