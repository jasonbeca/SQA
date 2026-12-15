; SQA NSIS Installer Script
; Generates a Windows installer executable for SQA - SVAC3 Bitstream Analyzer

!ifndef VERSION
!define VERSION "1.2.3"
!endif
!ifndef STAGING_DIR
!define STAGING_DIR "SQA"
!endif

;--- General ---
Name "SQA - SVAC3 Bitstream Analyzer v${VERSION}"
OutFile "SQA-${VERSION}-win64-setup.exe"
InstallDir "$PROGRAMFILES64\SQA"
InstallDirRegKey HKLM "Software\SQA" "InstallDir"
RequestExecutionLevel admin
SetCompressor /SOLID lzma

;--- UI ---
!include "MUI2.nsh"

!define MUI_ICON "${STAGING_DIR}\sqa.ico"
!define MUI_UNICON "${STAGING_DIR}\sqa.ico"
!define MUI_ABORTWARNING

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "English"
!insertmacro MUI_LANGUAGE "SimpChinese"

;--- Version resource ---
; VIProductVersion requires exactly four numeric fields, so append the build
; field to the three-part project version (1.2.0 -> 1.2.0.0).
VIProductVersion "${VERSION}.0"
VIAddVersionKey /LANG=${LANG_ENGLISH} "ProductName" "SQA - SVAC3 Bitstream Analyzer"
VIAddVersionKey /LANG=${LANG_ENGLISH} "FileDescription" "SQA Installer (SVAC3 Bitstream Analyzer)"
VIAddVersionKey /LANG=${LANG_ENGLISH} "FileVersion" "${VERSION}"
VIAddVersionKey /LANG=${LANG_ENGLISH} "ProductVersion" "${VERSION}"
VIAddVersionKey /LANG=${LANG_ENGLISH} "CompanyName" "SQA Project"
VIAddVersionKey /LANG=${LANG_ENGLISH} "LegalCopyright" "SQA Project"
VIAddVersionKey /LANG=${LANG_SIMPCHINESE} "ProductName" "SQA - SVAC3 Bitstream Analyzer"
VIAddVersionKey /LANG=${LANG_SIMPCHINESE} "FileDescription" "SQA Installer (SVAC3 Bitstream Analyzer)"
VIAddVersionKey /LANG=${LANG_SIMPCHINESE} "FileVersion" "${VERSION}"
VIAddVersionKey /LANG=${LANG_SIMPCHINESE} "ProductVersion" "${VERSION}"
VIAddVersionKey /LANG=${LANG_SIMPCHINESE} "CompanyName" "SQA Project"
VIAddVersionKey /LANG=${LANG_SIMPCHINESE} "LegalCopyright" "SQA Project"

;--- Install Section ---
Section "SQA Application" SecMain
  SectionIn RO
  SetOutPath "$INSTDIR"

  ; Copy all files from staging directory
  File /r "${STAGING_DIR}\*.*"

  ; Write registry keys
  WriteRegStr HKLM "Software\SQA" "InstallDir" "$INSTDIR"
  WriteRegStr HKLM "Software\SQA" "Version" "${VERSION}"

  ; Add/Remove Programs entry
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\SQA" \
    "DisplayName" "SQA - SVAC3 Bitstream Analyzer"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\SQA" \
    "DisplayVersion" "${VERSION}"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\SQA" \
    "Publisher" "SQA Project"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\SQA" \
    "UninstallString" "$\"$INSTDIR\uninstall.exe$\""
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\SQA" \
    "DisplayIcon" "$INSTDIR\sqa.exe"
  WriteRegDWORD HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\SQA" \
    "NoModify" 1
  WriteRegDWORD HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\SQA" \
    "NoRepair" 1

  ; Create uninstaller
  WriteUninstaller "$INSTDIR\uninstall.exe"

  ; Start menu shortcuts
  CreateDirectory "$SMPROGRAMS\SQA"
  CreateShortcut "$SMPROGRAMS\SQA\SQA.lnk" "$INSTDIR\sqa.exe" "" "$INSTDIR\sqa.ico"
  CreateShortcut "$SMPROGRAMS\SQA\Uninstall SQA.lnk" "$INSTDIR\uninstall.exe"

  ; Desktop shortcut
  CreateShortcut "$DESKTOP\SQA.lnk" "$INSTDIR\sqa.exe" "" "$INSTDIR\sqa.ico"

  ; File association: .svac3
  WriteRegStr HKCR ".svac3" "" "SQA.Bitstream"
  WriteRegStr HKCR "SQA.Bitstream" "" "SVAC3 Bitstream"
  WriteRegStr HKCR "SQA.Bitstream\DefaultIcon" "" "$INSTDIR\sqa.ico"
  WriteRegStr HKCR "SQA.Bitstream\shell\open\command" "" '"$INSTDIR\sqa.exe" "%1"'
SectionEnd

;--- Uninstall Section ---
Section "Uninstall"
  ; Remove files
  RMDir /r "$INSTDIR"

  ; Remove shortcuts
  Delete "$DESKTOP\SQA.lnk"
  RMDir /r "$SMPROGRAMS\SQA"

  ; Remove registry entries
  DeleteRegKey HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\SQA"
  DeleteRegKey HKLM "Software\SQA"
  DeleteRegKey HKCR ".svac3"
  DeleteRegKey HKCR "SQA.Bitstream"
SectionEnd
