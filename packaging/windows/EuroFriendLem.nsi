; EuroFriend Lem — Windows x64 VST3 installer (NSIS 3 / MUI2).
;
; Build with:
;   makensis -DSOURCE_DIR=<EuroFriendLem.vst3 bundle> \
;            -DOUTPUT_FILE=<setup.exe> packaging/windows/EuroFriendLem.nsi
;
; The installer lets the user choose between a per-machine install
; (C:\Program Files\Common Files\VST3, UAC) and a per-user install
; (%LOCALAPPDATA%\Programs\Common\VST3). The per-machine mode is the default.

Unicode True

!ifndef VERSION
    !define VERSION "0.1.0"
!endif
!ifndef SOURCE_DIR
    !error "SOURCE_DIR must point to the built EuroFriendLem.vst3 bundle"
!endif
!ifndef OUTPUT_FILE
    !define OUTPUT_FILE "EuroFriendLem-Setup-${VERSION}-x64.exe"
!endif
!ifndef LICENSE_FILE
    !define LICENSE_FILE "NOTICE.txt"
!endif
!ifndef CODE_LICENSE_FILE
    !define CODE_LICENSE_FILE ""
!endif
!ifndef NOTICES_FILE
    !define NOTICES_FILE ""
!endif

!define APP_NAME "EuroFriend Lem"
!define APP_PUBLISHER "EuroFriend"
!define APP_KEY "Software\EuroFriend\EuroFriendLem"
!define UNINSTALL_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\EuroFriendLem"
!define VST3_FOLDER "EuroFriendLem.vst3"

; Mixed-mode installation: the user picks all users or current user.
; These defines must be set BEFORE including MultiUser.nsh.
!define MULTIUSER_MUI
!define MULTIUSER_EXECUTIONLEVEL Highest
!define MULTIUSER_INSTALLMODE_COMMANDLINE
!define MULTIUSER_USE_PROGRAMFILES64
!define MULTIUSER_INSTALLMODE_INSTDIR "Common Files\VST3\${VST3_FOLDER}"
!define MULTIUSER_INSTALLMODE_FUNCTION SetInstallDirForMode
!define MULTIUSER_INSTALLMODE_UNFUNCTION un.SetInstallDirForMode
!define MULTIUSER_INSTALLMODE_DEFAULT_REGISTRY_KEY "${APP_KEY}"
!define MULTIUSER_INSTALLMODE_DEFAULT_REGISTRY_VALUENAME "InstallMode"

!include "MUI2.nsh"
!include "MultiUser.nsh"
!include "LogicLib.nsh"
!include "x64.nsh"

Name "${APP_NAME} ${VERSION}"
OutFile "${OUTPUT_FILE}"
InstallDir "$PROGRAMFILES64\Common Files\VST3\${VST3_FOLDER}"
ShowInstDetails show
ShowUninstDetails show
RequestExecutionLevel highest
SetCompressor /SOLID lzma

VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "${APP_NAME}"
VIAddVersionKey "CompanyName" "${APP_PUBLISHER}"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "FileDescription" "${APP_NAME} VST3 instrument installer"
VIAddVersionKey "LegalCopyright" "${APP_PUBLISHER}"

!define MUI_ABORTWARNING
!define MUI_WELCOMEPAGE_TITLE "${APP_NAME} ${VERSION}"
!define MUI_WELCOMEPAGE_TEXT "${APP_NAME} is a 64-bit VST3 singing instrument.$\r$\n$\r$\nSetup will copy the plug-in into the VST3 folder. On the next page you can choose to install it for all users or only for the current user.$\r$\n$\r$\nAfter installation, rescan plug-ins in your DAW."

!insertmacro MUI_PAGE_WELCOME
!insertmacro MULTIUSER_PAGE_INSTALLMODE
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_TITLE "${APP_NAME} has been installed"
!define MUI_FINISHPAGE_TEXT "${APP_NAME} has been installed to:$\r$\n$INSTDIR$\r$\n$\r$\nRestart or rescan plug-ins in your DAW."
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "English"

; MultiUser.nsh calls this after choosing the install mode.
Function SetInstallDirForMode
    ${If} $MultiUser.InstallMode == "AllUsers"
        StrCpy $INSTDIR "$PROGRAMFILES64\Common Files\VST3\${VST3_FOLDER}"
    ${Else}
        StrCpy $INSTDIR "$LOCALAPPDATA\Programs\Common\VST3\${VST3_FOLDER}"
    ${EndIf}
FunctionEnd

Function un.SetInstallDirForMode
    ${If} $MultiUser.InstallMode == "AllUsers"
        StrCpy $INSTDIR "$PROGRAMFILES64\Common Files\VST3\${VST3_FOLDER}"
    ${Else}
        StrCpy $INSTDIR "$LOCALAPPDATA\Programs\Common\VST3\${VST3_FOLDER}"
    ${EndIf}
FunctionEnd

Function .onInit
    ; The plug-in is 64-bit only; run the installer in the 64-bit registry view.
    ${IfNot} ${RunningX64}
        MessageBox MB_OK|MB_ICONSTOP "${APP_NAME} requires 64-bit Windows."
        Abort
    ${EndIf}
    SetRegView 64
    !insertmacro MULTIUSER_INIT
FunctionEnd

Function un.onInit
    SetRegView 64
    !insertmacro MULTIUSER_UNINIT
FunctionEnd

Section "EuroFriend Lem VST3" SecMain
    SectionIn RO
    SetShellVarContext all
    ${If} $MultiUser.InstallMode != "AllUsers"
        SetShellVarContext current
    ${EndIf}

    SetOutPath "$INSTDIR"
    File /r "${SOURCE_DIR}/*"

    ; Attribution / licence for the bundled Lem Singing Corpus data.
    ${If} ${FileExists} "${LICENSE_FILE}"
        File "/oname=NOTICE.txt" "${LICENSE_FILE}"
    ${EndIf}
    !if "${CODE_LICENSE_FILE}" != ""
        ${If} ${FileExists} "${CODE_LICENSE_FILE}"
            File "/oname=LICENSE.txt" "${CODE_LICENSE_FILE}"
        ${EndIf}
    !endif
    !if "${NOTICES_FILE}" != ""
        ${If} ${FileExists} "${NOTICES_FILE}"
            File "/oname=THIRD_PARTY_NOTICES.md" "${NOTICES_FILE}"
        ${EndIf}
    !endif

    WriteUninstaller "$INSTDIR\Uninstall.exe"

    WriteRegStr SHCTX "${APP_KEY}" "InstallMode" "$MultiUser.InstallMode"
    WriteRegStr SHCTX "${APP_KEY}" "InstallDir" "$INSTDIR"
    WriteRegStr SHCTX "${APP_KEY}" "Version" "${VERSION}"

    WriteRegStr SHCTX "${UNINSTALL_KEY}" "DisplayName" "${APP_NAME}"
    WriteRegStr SHCTX "${UNINSTALL_KEY}" "DisplayVersion" "${VERSION}"
    WriteRegStr SHCTX "${UNINSTALL_KEY}" "Publisher" "${APP_PUBLISHER}"
    WriteRegStr SHCTX "${UNINSTALL_KEY}" "InstallLocation" "$INSTDIR"
    WriteRegStr SHCTX "${UNINSTALL_KEY}" "DisplayIcon" "$INSTDIR\PlugIn.ico"
    WriteRegStr SHCTX "${UNINSTALL_KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
    WriteRegStr SHCTX "${UNINSTALL_KEY}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
    WriteRegDWORD SHCTX "${UNINSTALL_KEY}" "NoModify" 1
    WriteRegDWORD SHCTX "${UNINSTALL_KEY}" "NoRepair" 1
SectionEnd

Section "Uninstall"
    SetShellVarContext all
    ${If} $MultiUser.InstallMode != "AllUsers"
        SetShellVarContext current
    ${EndIf}

    ; Remove the VST3 bundle (including user-added caches are not stored here;
    ; only the plug-in files and uninstaller live in $INSTDIR).
    RMDir /r "$INSTDIR"

    DeleteRegKey SHCTX "${APP_KEY}"
    DeleteRegKey SHCTX "${UNINSTALL_KEY}"
SectionEnd
