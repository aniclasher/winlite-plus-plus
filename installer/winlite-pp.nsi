; WinLite++ NSIS Installer Script (Modern UI 2, Unicode, per-user default)
; Build via: pwsh -File installer/build-installer.ps1 -Version 1.0.0

Unicode true

!ifndef VERSION
  !define VERSION "1.0.0"
!endif

!ifndef VERSION_QUAD
  !define VERSION_QUAD "${VERSION}.0"
!endif

!ifndef SOURCE_DIR
  !define SOURCE_DIR "${__FILEDIR__}\.."
!endif

!ifndef EXE_PATH
  !define EXE_PATH "${SOURCE_DIR}\build\winlite-pp.exe"
!endif

!ifndef HOOK_DLL_PATH
  !define HOOK_DLL_PATH "${SOURCE_DIR}\build\winlite-pp-hook.dll"
!endif

!ifndef OUT_FILE
  !define OUT_FILE "${SOURCE_DIR}\dist\WinLitePP-Setup-${VERSION}.exe"
!endif

!define APP_NAME        "WinLite++"
!define APP_ID          "WinLitePP"
!define APP_EXE         "winlite-pp.exe"
!define APP_HOOK_DLL    "winlite-pp-hook.dll"
!define APP_PUBLISHER   "WinLite++"
!define APP_URL         "https://github.com/aniclasher/winlite-plus-plus"
!define UNINST_KEY      "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_ID}"
!define RUN_KEY         "Software\Microsoft\Windows\CurrentVersion\Run"
!define SERIALIZE_KEY   "Software\Microsoft\Windows\CurrentVersion\Explorer\Serialize"
!define WINLOGON_KEY    "Software\Microsoft\Windows NT\CurrentVersion\Winlogon"
!define MSG_WND_CLASS   "WinLitePPMsgWnd"
!define STARTMENU_DIR   "WinLite++"
!define CONFIG_REL_PATH ".config\winlite-pp"

Name "${APP_NAME} ${VERSION}"
OutFile "${OUT_FILE}"
InstallDir "$LOCALAPPDATA\Programs\${APP_ID}"
InstallDirRegKey HKCU "${UNINST_KEY}" "InstallLocation"
RequestExecutionLevel user
SetCompressor /SOLID lzma
ShowInstDetails show
ShowUnInstDetails show
BrandingText "${APP_NAME} ${VERSION}"

; Version metadata (PE VERSIONINFO)
VIProductVersion "${VERSION_QUAD}"
VIFileVersion "${VERSION_QUAD}"
VIAddVersionKey /LANG=1033 "ProductName"      "${APP_NAME}"
VIAddVersionKey /LANG=1033 "FileDescription"  "${APP_NAME} Setup Installer"
VIAddVersionKey /LANG=1033 "FileVersion"      "${VERSION}"
VIAddVersionKey /LANG=1033 "ProductVersion"   "${VERSION}"
VIAddVersionKey /LANG=1033 "CompanyName"      "${APP_PUBLISHER}"
VIAddVersionKey /LANG=1033 "LegalCopyright"   "${APP_NAME}"
VIAddVersionKey /LANG=1033 "OriginalFilename" "WinLitePP-Setup-${VERSION}.exe"
VIAddVersionKey /LANG=1033 "InternalName"     "WinLitePPSetup"

; Includes
!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "FileFunc.nsh"

!insertmacro GetSize

; Modern UI 2 branding & layout
!define MUI_ICON                         "${__FILEDIR__}\winlite-pp.ico"
!define MUI_UNICON                       "${__FILEDIR__}\winlite-pp.ico"
!define MUI_WELCOMEFINISHPAGE_BITMAP     "${__FILEDIR__}\welcome.bmp"
!define MUI_UNWELCOMEFINISHPAGE_BITMAP   "${__FILEDIR__}\welcome.bmp"
!define MUI_HEADERIMAGE
!define MUI_HEADERIMAGE_RIGHT
!define MUI_HEADERIMAGE_BITMAP           "${__FILEDIR__}\header.bmp"
!define MUI_HEADERIMAGE_UNBITMAP         "${__FILEDIR__}\header.bmp"
!define MUI_ABORTWARNING
!define MUI_COMPONENTSPAGE_SMALLDESC

; Welcome page copy
!define MUI_WELCOMEPAGE_TITLE "Welcome to ${APP_NAME} ${VERSION}"
!define MUI_WELCOMEPAGE_TEXT "This wizard installs ${APP_NAME}, a lightweight native C++20 Win32 / Direct2D desktop shell for Windows.$\r$\n$\r$\nInstalls per-user without requiring administrator privileges. You can turn launch on Windows startup off anytime from the app's Control Center.$\r$\n$\r$\nClick Next to continue."

; Finish page options (automatically skipped in /S silent mode)
!define MUI_FINISHPAGE_TITLE "${APP_NAME} ${VERSION} is installed"
!define MUI_FINISHPAGE_TEXT "${APP_NAME} has been installed on your computer.$\r$\n$\r$\nTip: You can toggle launch on Windows startup anytime in Control Center or via the >startup command in the Launcher."
!define MUI_FINISHPAGE_RUN "$INSTDIR\${APP_EXE}"
!define MUI_FINISHPAGE_RUN_TEXT "Launch ${APP_NAME} now"
!define MUI_FINISHPAGE_SHOWREADME "$INSTDIR\README.md"
!define MUI_FINISHPAGE_SHOWREADME_TEXT "Open README.md"
!define MUI_FINISHPAGE_SHOWREADME_NOTCHECKED

; Installer pages
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

; Uninstaller pages
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_UNPAGE_FINISH

!insertmacro MUI_LANGUAGE "English"

; ============================================================================
; Shared helper: gracefully close running instance ONLY if launched from $INSTDIR
; ============================================================================
!macro DefineCloseRunningApp UN
Function ${UN}CloseRunningIfInInstDir
  Push $0
  Push $1
  Push $2
  Push $3
  Push $4
  Push $5
  Push $6

  StrCpy $6 "$INSTDIR\${APP_EXE}"
  IfFileExists "$6" 0 close_done

  FindWindow $0 "${MSG_WND_CLASS}" ""
  ${If} $0 == 0
    Goto close_done
  ${EndIf}

  ; Query image path of the running instance so we never disturb a copy
  ; running from a different directory (e.g., isolated test installs).
  StrCpy $1 0
  System::Call 'user32::GetWindowThreadProcessId(p r0, *i .r1) i'
  ${If} $1 == 0
    Goto close_done
  ${EndIf}

  ; PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
  System::Call 'kernel32::OpenProcess(i 0x1000, i 0, i r1) p .r2'
  ${If} $2 == 0
    Goto close_done
  ${EndIf}

  StrCpy $4 ${NSIS_MAX_STRLEN}
  System::Call 'kernel32::QueryFullProcessImageNameW(p r2, i 0, t .r3, *i r4 r4) i .r5'
  System::Call 'kernel32::CloseHandle(p r2)'

  ${If} $5 == 0
    Goto close_done
  ${EndIf}

  ${If} $3 != $6
    Goto close_done
  ${EndIf}

  close_retry:
    DetailPrint "Closing running ${APP_NAME} instance gracefully (--exit)..."
    ExecWait '"$6" --exit' $5

    ; Poll up to ~5 seconds (20 x 250ms) for clean shutdown
    StrCpy $4 0
    ${DoWhile} $4 < 20
      FindWindow $0 "${MSG_WND_CLASS}" ""
      ${If} $0 == 0
        ${Break}
      ${EndIf}
      Sleep 250
      IntOp $4 $4 + 1
    ${Loop}

    FindWindow $0 "${MSG_WND_CLASS}" ""
    ${If} $0 != 0
      IfSilent close_done
      MessageBox MB_RETRYCANCEL|MB_ICONEXCLAMATION \
        "${APP_NAME} is still running from:$\r$\n$6$\r$\n$\r$\nPlease close it (Alt+Shift+Q) and click Retry." \
        IDRETRY close_retry
      Abort
    ${EndIf}

  close_done:
  Pop $6
  Pop $5
  Pop $4
  Pop $3
  Pop $2
  Pop $1
  Pop $0
FunctionEnd
!macroend

!insertmacro DefineCloseRunningApp ""
!insertmacro DefineCloseRunningApp "un."

; ============================================================================
; Init callbacks
; ============================================================================
Function .onInit
  SetShellVarContext current
FunctionEnd

Function un.onInit
  SetShellVarContext current
FunctionEnd

; ============================================================================
; Installer Sections
; ============================================================================
Section "${APP_NAME} (required)" SecCore
  SectionIn RO

  Call CloseRunningIfInInstDir

  SetOutPath "$INSTDIR"
  File "${EXE_PATH}"

  ; Clean up stale renamed-aside hook DLLs from earlier upgrades.
  Delete "$INSTDIR\${APP_HOOK_DLL}.old"
  Delete "$INSTDIR\${APP_HOOK_DLL}.*.old"

  ; If Explorer still holds winlite-pp-hook.dll mapped lazily after unhook,
  ; NTFS allows renaming the mapped file aside so the new DLL can be written.
  ${If} ${FileExists} "$INSTDIR\${APP_HOOK_DLL}"
    ClearErrors
    Delete "$INSTDIR\${APP_HOOK_DLL}"
    ${If} ${FileExists} "$INSTDIR\${APP_HOOK_DLL}"
      System::Call 'kernel32::GetTickCount() i .r0'
      StrCpy $2 0
      ${Do}
        ${If} $2 == 0
          StrCpy $3 "${APP_HOOK_DLL}.$0.old"
        ${Else}
          StrCpy $3 "${APP_HOOK_DLL}.$0-$2.old"
        ${EndIf}
        StrCpy $1 "$INSTDIR\$3"
        ${IfNot} ${FileExists} "$1"
          ${Break}
        ${EndIf}
        IntOp $2 $2 + 1
      ${Loop}
      DetailPrint "${APP_HOOK_DLL} is still in use; renaming aside to $3..."
      ClearErrors
      Rename "$INSTDIR\${APP_HOOK_DLL}" "$1"
      ${IfNot} ${Errors}
        Delete /REBOOTOK "$1"
      ${EndIf}
    ${EndIf}
  ${EndIf}

  File "${HOOK_DLL_PATH}"
  File "${SOURCE_DIR}\README.md"

  ; Write clean uninstaller
  WriteUninstaller "$INSTDIR\Uninstall.exe"

  ; Compute installed size in KB for Add/Remove Programs
  ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
  IntFmt $0 "0x%08X" $0

  ; Per-user Uninstall registry metadata (HKCU)
  WriteRegStr   HKCU "${UNINST_KEY}" "DisplayName"          "${APP_NAME}"
  WriteRegStr   HKCU "${UNINST_KEY}" "DisplayVersion"       "${VERSION}"
  WriteRegStr   HKCU "${UNINST_KEY}" "Publisher"            "${APP_PUBLISHER}"
  WriteRegStr   HKCU "${UNINST_KEY}" "InstallLocation"      "$INSTDIR"
  WriteRegStr   HKCU "${UNINST_KEY}" "DisplayIcon"          "$INSTDIR\${APP_EXE},0"
  WriteRegStr   HKCU "${UNINST_KEY}" "UninstallString"      '"$INSTDIR\Uninstall.exe"'
  WriteRegStr   HKCU "${UNINST_KEY}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
  WriteRegStr   HKCU "${UNINST_KEY}" "URLInfoAbout"         "${APP_URL}"
  WriteRegDWORD HKCU "${UNINST_KEY}" "EstimatedSize"        $0
  WriteRegDWORD HKCU "${UNINST_KEY}" "NoModify"             1
  WriteRegDWORD HKCU "${UNINST_KEY}" "NoRepair"             1
SectionEnd

Section "Start Menu shortcut" SecStartMenu
  SetOutPath "$INSTDIR"
  CreateDirectory "$SMPROGRAMS\${STARTMENU_DIR}"
  CreateShortcut "$SMPROGRAMS\${STARTMENU_DIR}\${APP_NAME}.lnk" \
    "$INSTDIR\${APP_EXE}" "" "$INSTDIR\${APP_EXE}" 0
  CreateShortcut "$SMPROGRAMS\${STARTMENU_DIR}\Uninstall ${APP_NAME}.lnk" \
    "$INSTDIR\Uninstall.exe" "" "$INSTDIR\Uninstall.exe" 0
SectionEnd

Section /o "Desktop shortcut" SecDesktop
  SetOutPath "$INSTDIR"
  CreateShortcut "$DESKTOP\${APP_NAME}.lnk" \
    "$INSTDIR\${APP_EXE}" "" "$INSTDIR\${APP_EXE}" 0
SectionEnd

Section "Launch on Windows startup" SecStartup
  WriteRegStr   HKCU "${RUN_KEY}" "${APP_ID}" '"$INSTDIR\${APP_EXE}"'
  WriteRegDWORD HKCU "${SERIALIZE_KEY}" "StartupDelayInMSec" 0
SectionEnd

; Component descriptions
!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${SecCore} \
    "Installs ${APP_EXE}, ${APP_HOOK_DLL}, README.md, and the uninstaller."
  !insertmacro MUI_DESCRIPTION_TEXT ${SecStartMenu} \
    "Creates ${APP_NAME} and Uninstall shortcuts in your Start Menu."
  !insertmacro MUI_DESCRIPTION_TEXT ${SecDesktop} \
    "Creates a ${APP_NAME} shortcut on your Desktop."
  !insertmacro MUI_DESCRIPTION_TEXT ${SecStartup} \
    "Starts ${APP_NAME} automatically at sign-in with zero logon delay (no admin required). Can be toggled off anytime in the app's Control Center."
!insertmacro MUI_FUNCTION_DESCRIPTION_END

; ============================================================================
; Uninstaller Section
; ============================================================================
Section "Uninstall"
  Call un.CloseRunningIfInInstDir

  ; Remove installed files
  Delete "$INSTDIR\${APP_EXE}"
  Delete "$INSTDIR\${APP_HOOK_DLL}"
  Delete "$INSTDIR\README.md"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"

  ; Remove Start Menu shortcuts
  Delete "$SMPROGRAMS\${STARTMENU_DIR}\${APP_NAME}.lnk"
  Delete "$SMPROGRAMS\${STARTMENU_DIR}\Uninstall ${APP_NAME}.lnk"
  RMDir "$SMPROGRAMS\${STARTMENU_DIR}"

  ; Remove Desktop shortcut
  Delete "$DESKTOP\${APP_NAME}.lnk"

  ; Remove HKCU Run entry only if it points to this installation
  ReadRegStr $0 HKCU "${RUN_KEY}" "${APP_ID}"
  ${If} $0 != ""
    ${If} $0 == '"$INSTDIR\${APP_EXE}"'
    ${OrIf} $0 == '$INSTDIR\${APP_EXE}'
      DeleteRegValue HKCU "${RUN_KEY}" "${APP_ID}"
    ${EndIf}
  ${EndIf}

  ; Restore default Explorer shell if -InstantShell pointed Winlogon\Shell to this installation
  ReadRegStr $4 HKCU "${WINLOGON_KEY}" "Shell"
  ${If} $4 != ""
    ${If} $4 == '"$INSTDIR\${APP_EXE}" --shell-boot'
    ${OrIf} $4 == '$INSTDIR\${APP_EXE} --shell-boot'
    ${OrIf} $4 == '"$INSTDIR\${APP_EXE}"'
    ${OrIf} $4 == '$INSTDIR\${APP_EXE}'
      DeleteRegValue HKCU "${WINLOGON_KEY}" "Shell"
      DetailPrint "Removed HKCU Winlogon\Shell override (restored default Explorer shell)."
    ${EndIf}
  ${EndIf}

  ; Remove Uninstall registry key if it belongs to this install location (or is empty)
  ReadRegStr $1 HKCU "${UNINST_KEY}" "InstallLocation"
  ${If} $1 == ""
  ${OrIf} $1 == "$INSTDIR"
    DeleteRegKey HKCU "${UNINST_KEY}"
  ${EndIf}

  ; Preserve %USERPROFILE%\.config\winlite-pp by default; never delete in silent mode
  IfSilent skip_config
  ReadEnvStr $2 "USERPROFILE"
  ${If} $2 != ""
    StrCpy $3 "$2\${CONFIG_REL_PATH}"
    IfFileExists "$3\*.*" 0 skip_config
      MessageBox MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2 \
        "Do you also want to delete your personal ${APP_NAME} configuration and cached data?$\r$\n$\r$\n$3$\r$\n$\r$\nSelect No to keep your settings for future installs." \
        IDNO skip_config
      RMDir /r "$3"
  ${EndIf}
  skip_config:
SectionEnd
