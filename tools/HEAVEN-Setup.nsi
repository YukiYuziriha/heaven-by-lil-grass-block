Unicode true
!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "Sections.nsh"
!include "x64.nsh"

!define PRODUCT "HEAVEN by lil grass block"
!define PLUGINS "$LOCALAPPDATA\Programs\Common"
!define CLAP_FILE "${PLUGINS}\CLAP\${PRODUCT}.clap"
!define VST3_BUNDLE "${PLUGINS}\VST3\${PRODUCT}.vst3"
!define VST3_FILE "${VST3_BUNDLE}\Contents\x86_64-win\${PRODUCT}.vst3"
!define SUPPORT "$LOCALAPPDATA\Programs\${PRODUCT}\Setup"
!define UNINSTALL_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\HEAVEN-by-lil-grass-block"
!define PROJECT_URL "https://github.com/YukiYuziriha/heaven-by-lil-grass-block"

Name "${PRODUCT} ${VERSION}"
OutFile "${SETUP_OUTPUT}"
RequestExecutionLevel user
SetCompressor /SOLID lzma
VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "${PRODUCT}"
VIAddVersionKey "FileDescription" "HEAVEN Windows x64 Setup"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "LegalCopyright" "HEAVEN contributors"

!define MUI_ABORTWARNING
!define MUI_WELCOMEPAGE_TEXT "Install HEAVEN for the current Windows user. No administrator access is required.$\r$\n$\r$\nClose Bitwig and any other DAWs before continuing. Setup updates the selected per-user plugin formats in LocalAppData\Programs\Common. It does not remove copies installed for all users."
!define MUI_FINISHPAGE_TEXT "Open your DAW and rescan plugins. If HEAVEN is not listed, add the per-user CLAP or VST3 folder under LocalAppData\Programs\Common to your DAW's scan paths."
!define MUI_FINISHPAGE_LINK "HEAVEN release and corresponding source"
!define MUI_FINISHPAGE_LINK_LOCATION "${PROJECT_URL}/releases/tag/v${VERSION}"
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

Section -Preflight
  Call CheckSelectedFormats
SectionEnd

Section "CLAP (64-bit)" ClAp
  SetOutPath "${PLUGINS}\CLAP"
  ClearErrors
  File "${PAYLOAD}\CLAP\${PRODUCT}.clap"
  IfErrors InstallError
  WriteRegDWORD HKCU "${UNINSTALL_KEY}" "InstalledCLAP" 1
  Goto Done
  InstallError:
    Abort "Could not write the CLAP plugin. Close your DAW and run Setup again."
  Done:
SectionEnd

Section "VST3 (64-bit)" Vst3
  SetOutPath "${VST3_BUNDLE}"
  ClearErrors
  File /r "${PAYLOAD}\VST3\${PRODUCT}.vst3\*"
  IfErrors InstallError
  WriteRegDWORD HKCU "${UNINSTALL_KEY}" "InstalledVST3" 1
  Goto Done
  InstallError:
    Abort "Could not write the VST3 plugin. Close your DAW and run Setup again."
  Done:
SectionEnd

Section -NoticesAndUninstaller
  SetOutPath "${SUPPORT}"
  File "${PAYLOAD}\LICENSE.txt"
  File "${PAYLOAD}\COPYING.AGPLv3"
  File "${PAYLOAD}\PixelifySans-OFL.txt"
  File "${PAYLOAD}\SOURCE.md"
  File "${PAYLOAD}\BUILD-PROVENANCE.json"
  File /r "${PAYLOAD}\ThirdParty"
  WriteUninstaller "${SUPPORT}\Uninstall.exe"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayName" "${PRODUCT}"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "Publisher" "lil grass block"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayIcon" "${SUPPORT}\Uninstall.exe"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "URLInfoAbout" "${PROJECT_URL}/releases/tag/v${VERSION}"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "UninstallString" '$\"${SUPPORT}\Uninstall.exe$\"'
  WriteRegDWORD HKCU "${UNINSTALL_KEY}" "NoModify" 1
  WriteRegDWORD HKCU "${UNINSTALL_KEY}" "NoRepair" 1
SectionEnd

!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${ClAp} "Install the CLAP plugin for the current Windows user."
  !insertmacro MUI_DESCRIPTION_TEXT ${Vst3} "Install the complete VST3 bundle for the current Windows user."
!insertmacro MUI_FUNCTION_DESCRIPTION_END

Function .onInit
  ${IfNot} ${IsNativeAMD64}
    Abort "HEAVEN requires x64 Windows."
  ${EndIf}
  SetRegView 64
FunctionEnd

; Probe without writing or scheduling a replacement at reboot. Check both
; selected binaries before installing either, so a loaded format blocks setup.
!macro DefineFileProbe prefix
Function ${prefix}RequireUnlocked
  IfFileExists "$0" 0 Done
  System::Call 'kernel32::CreateFileW(w r0, i 0x40000000, i 0, p 0, i 3, i 0, p 0) p.r1'
  StrCmp $1 -1 Locked
  System::Call 'kernel32::CloseHandle(p r1)'
  Goto Done
  Locked:
    Abort "Cannot access $0. Close Bitwig and any other DAWs, then try again."
  Done:
FunctionEnd
!macroend
!insertmacro DefineFileProbe ""
!insertmacro DefineFileProbe "un."

Function CheckSelectedFormats
  ${IfNot} ${SectionIsSelected} ${ClAp}
  ${AndIfNot} ${SectionIsSelected} ${Vst3}
    Abort "Select at least one plugin format."
  ${EndIf}
  ${If} ${SectionIsSelected} ${ClAp}
    StrCpy $0 "${CLAP_FILE}"
    Call RequireUnlocked
  ${EndIf}
  ${If} ${SectionIsSelected} ${Vst3}
    StrCpy $0 "${VST3_FILE}"
    Call RequireUnlocked
  ${EndIf}
FunctionEnd

Function un.onInit
  SetRegView 64
FunctionEnd

Section Uninstall
  ReadRegDWORD $2 HKCU "${UNINSTALL_KEY}" "InstalledCLAP"
  ReadRegDWORD $3 HKCU "${UNINSTALL_KEY}" "InstalledVST3"
  ${If} $2 == 1
    StrCpy $0 "${CLAP_FILE}"
    Call un.RequireUnlocked
  ${EndIf}
  ${If} $3 == 1
    StrCpy $0 "${VST3_FILE}"
    Call un.RequireUnlocked
  ${EndIf}
  ${If} $2 == 1
    Delete "${CLAP_FILE}"
    IfFileExists "${CLAP_FILE}" Failed
  ${EndIf}
  ${If} $3 == 1
    Delete "${VST3_FILE}"
    IfFileExists "${VST3_FILE}" Failed
    RMDir /r "${VST3_BUNDLE}"
  ${EndIf}
  Delete "${SUPPORT}\LICENSE.txt"
  Delete "${SUPPORT}\COPYING.AGPLv3"
  Delete "${SUPPORT}\PixelifySans-OFL.txt"
  Delete "${SUPPORT}\SOURCE.md"
  Delete "${SUPPORT}\BUILD-PROVENANCE.json"
  RMDir /r "${SUPPORT}\ThirdParty"
  Delete "${SUPPORT}\Uninstall.exe"
  RMDir "${SUPPORT}"
  RMDir "$LOCALAPPDATA\Programs\${PRODUCT}"
  DeleteRegKey HKCU "${UNINSTALL_KEY}"
  Goto Done
  Failed:
    Abort "Could not remove a plugin. Close your DAW and run the uninstaller again."
  Done:
SectionEnd
