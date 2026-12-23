; Instalator NSIS dla Mercusys MC200 — Lokalny Panel Sterowania
!include "MUI2.nsh"

!define APP_NAME "MercusysMC200"
!define APP_DISPLAY "Mercusys MC200 Panel"
!define APP_VERSION "0.6.3"
!define APP_EXE "MercusysMC200.exe"
!define MUI_ICON "app.ico"
!define MUI_UNICON "app.ico"

Name "${APP_DISPLAY} ${APP_VERSION}"
OutFile "MercusysMC200_Setup.exe"
InstallDir "$PROGRAMFILES64\${APP_NAME}"
RequestExecutionLevel admin
Unicode True

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "Polish"

Section "Instalacja główna" SecMain
    SetOutPath "$INSTDIR"
    File "dist\${APP_EXE}"
    File "dist\ffmpeg.exe"

    WriteUninstaller "$INSTDIR\Uninstall.exe"

    ; Skróty w Menu Start i na Pulpicie
    CreateDirectory "$SMPROGRAMS\${APP_DISPLAY}"
    CreateShortcut "$SMPROGRAMS\${APP_DISPLAY}\${APP_DISPLAY}.lnk" "$INSTDIR\${APP_EXE}" "" "$INSTDIR\${APP_EXE}" 0
    CreateShortcut "$SMPROGRAMS\${APP_DISPLAY}\Odinstaluj.lnk" "$INSTDIR\Uninstall.exe"
    CreateShortcut "$DESKTOP\${APP_DISPLAY}.lnk" "$INSTDIR\${APP_EXE}" "" "$INSTDIR\${APP_EXE}" 0

    ; Wpis w Dodaj/Usuń programy
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_NAME}" "DisplayName" "${APP_DISPLAY}"
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_NAME}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_NAME}" "DisplayVersion" "${APP_VERSION}"
SectionEnd

Section "Uninstall"
    Delete "$DESKTOP\${APP_DISPLAY}.lnk"
    RMDir /r "$SMPROGRAMS\${APP_DISPLAY}"
    RMDir /r "$INSTDIR"
    DeleteRegKey HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_NAME}"
SectionEnd
