Unicode True
Name "JopXP 0.3.6 Beta"
Caption "JopXP 0.3.6 Beta Setup"
OutFile "../dist/JopXP-0.3.6-beta-Setup.exe"
InstallDir "$PROGRAMFILES\JopXP"
InstallDirRegKey HKLM "Software\JopXP" "InstallDir"
RequestExecutionLevel admin
SetCompressor /SOLID lzma

!include "MUI2.nsh"

!define MUI_ABORTWARNING

VIProductVersion "0.3.6.0"
VIAddVersionKey "ProductName" "JopXP"
VIAddVersionKey "FileDescription" "JopXP 0.3.6 Beta Setup"
VIAddVersionKey "FileVersion" "0.3.6-beta"
VIAddVersionKey "ProductVersion" "0.3.6-beta"
VIAddVersionKey "CompanyName" "JopXP project"
VIAddVersionKey "LegalCopyright" "JopXP contributors"

!define MUI_ICON "../resources/app.ico"
!define MUI_UNICON "../resources/app.ico"
!define MUI_WELCOMEPAGE_TITLE "Install JopXP 0.3.6 Beta"
!define MUI_WELCOMEPAGE_TEXT "JopXP is a native 32-bit notes app for Windows XP, Vista and 7.$\r$\n$\r$\nThis wizard will install JopXP and its help file on your computer.$\r$\n$\r$\nClick Next to continue."
!define MUI_FINISHPAGE_RUN "$INSTDIR\JopXP.exe"
!define MUI_FINISHPAGE_RUN_TEXT "Run JopXP"
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

Section "JopXP" SecMain
  SetShellVarContext all
  SetOutPath "$INSTDIR"
  File "../dist/JopXP.exe"
  File "../dist/JopXP.chm"
  File "../README.md"
  SetOutPath "$INSTDIR\lang"
  File "../lang/en.ini"
  File "../lang/es.ini"
  File "../lang/fr.ini"
  SetOutPath "$INSTDIR"
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  CreateDirectory "$SMPROGRAMS\JopXP"
  CreateShortCut "$SMPROGRAMS\JopXP\JopXP.lnk" "$INSTDIR\JopXP.exe" "" "$INSTDIR\JopXP.exe" 0
  CreateShortCut "$SMPROGRAMS\JopXP\Uninstall JopXP.lnk" "$INSTDIR\Uninstall.exe" "" "$INSTDIR\Uninstall.exe" 0
  CreateShortCut "$DESKTOP\JopXP.lnk" "$INSTDIR\JopXP.exe" "" "$INSTDIR\JopXP.exe" 0
  WriteRegStr HKLM "Software\JopXP" "InstallDir" "$INSTDIR"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\JopXP" "DisplayName" "JopXP 0.3.6 Beta"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\JopXP" "DisplayVersion" "0.3.6-beta"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\JopXP" "Publisher" "JopXP project"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\JopXP" "DisplayIcon" "$INSTDIR\JopXP.exe"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\JopXP" "InstallLocation" "$INSTDIR"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\JopXP" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegDWORD HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\JopXP" "NoModify" 1
  WriteRegDWORD HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\JopXP" "NoRepair" 1
SectionEnd

Section "Uninstall"
  SetShellVarContext all
  Delete "$DESKTOP\JopXP.lnk"
  Delete "$SMPROGRAMS\JopXP\JopXP.lnk"
  Delete "$SMPROGRAMS\JopXP\Uninstall JopXP.lnk"
  RMDir "$SMPROGRAMS\JopXP"
  Delete "$INSTDIR\JopXP.exe"
  Delete "$INSTDIR\JopXP.chm"
  Delete "$INSTDIR\README.md"
  Delete "$INSTDIR\lang\en.ini"
  Delete "$INSTDIR\lang\es.ini"
  Delete "$INSTDIR\lang\fr.ini"
  RMDir "$INSTDIR\lang"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"
  DeleteRegKey HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\JopXP"
  DeleteRegKey HKLM "Software\JopXP"
SectionEnd
