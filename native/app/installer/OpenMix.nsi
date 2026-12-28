; The installer of OpenMix for Windows (owner: app), built by tools/build-installer.js.
;
; One click, for this user only, without administrator rights: the program, its
; notices, two shortcuts, and what the Windows settings need to remove them.
; OpenMix is never stopped, a mix may be playing: the user is asked to close it.
;
;   OpenMix-Setup-<version>.exe [/S] [/D=FOLDER]
;   Uninstall.exe [/S]
; /S: no window, no question, the data stay. Exit codes: 0 done, 1 given up,
; 2 not this Windows or a file that cannot be written, 3 OpenMix is open, 4 the
; version of before 0.3 could not be removed.
;
; Defined by the script: VERSION, PROGRAM (OpenMix.exe), TEXTS (the folder of the
; notices), OUT, and for a trial TRIAL: a folder that nothing leaves, but for
; registry keys of its own.
Unicode true
ManifestDPIAware true
RequestExecutionLevel user
SetCompressor /SOLID lzma
AllowSkipFiles off

!include FileFunc.nsh
!include LogicLib.nsh
!include MUI2.nsh
!include WinVer.nsh
!include x64.nsh
!include Win\COM.nsh
!include Win\Propkey.nsh

!define SITE "https://github.com/blackmagic42/openmix"
!define IDENTITY "org.openmix.app"  ; the same as in main.cpp: one button in the taskbar
!define LIST "Software\Microsoft\Windows\CurrentVersion\Uninstall"
!define ELECTRON "0e25a546-438c-55cb-a6a4-77581f576559"  ; versions 0.1 and 0.2 in the registry

!ifdef TRIAL
  !define PROGRAMS "${TRIAL}\programs"
  !define DESK "${TRIAL}\desktop"
  !define MENU "${TRIAL}\menu"
  !define DATA "${TRIAL}\data"
  !define OLD_DATA "${TRIAL}\old data"
  !define OLD_COPY "${TRIAL}\old copy"
  !define KEY "Software\OpenMix trial\OpenMix"
  !define OLD_KEY "Software\OpenMix trial\old"
  !define OLD_LIST "Software\OpenMix trial\old list"
  !define OPTIONS ' --data "${DATA}" --no-sound'
!else
  !define PROGRAMS "$LOCALAPPDATA\Programs"
  !define DESK "$DESKTOP"
  !define MENU "$SMPROGRAMS"
  !define DATA "$APPDATA\OpenMix"
  !define OLD_DATA "$APPDATA\Turbo Mix"
  !define OLD_COPY "$LOCALAPPDATA\turbo-mix-updater"
  !define KEY "${LIST}\OpenMix"
  !define OLD_KEY "Software\${ELECTRON}"
  !define OLD_LIST "${LIST}\${ELECTRON}"
  !define OPTIONS ""
!endif

Name "OpenMix"
OutFile "${OUT}"
InstallDir "${PROGRAMS}\OpenMix"
InstallDirRegKey HKCU "${KEY}" "InstallLocation"
AutoCloseWindow true
ShowInstDetails nevershow
ShowUninstDetails nevershow
BrandingText "OpenMix ${VERSION}"
Caption "$(INSTALLING)"
UninstallCaption "$(REMOVING)"

VIProductVersion "${VERSION}.0"
VIAddVersionKey /LANG=0 "ProductName" "OpenMix"
VIAddVersionKey /LANG=0 "ProductVersion" "${VERSION}"
VIAddVersionKey /LANG=0 "FileVersion" "${VERSION}"
VIAddVersionKey /LANG=0 "FileDescription" "OpenMix"
VIAddVersionKey /LANG=0 "CompanyName" "David (blackmagic42)"
VIAddVersionKey /LANG=0 "LegalCopyright" "Copyright © 2026 blackmagic42 and OpenMix contributors"

!define MUI_ICON "..\res\OpenMix.ico"
!define MUI_UNICON "..\res\OpenMix.ico"
!define MUI_PAGE_HEADER_TEXT "$(INSTALLING)"
!define MUI_PAGE_HEADER_SUBTEXT "$(INSTALLING_MORE)"
!insertmacro MUI_PAGE_INSTFILES
!define MUI_PAGE_HEADER_TEXT "$(REMOVING)"
!define MUI_PAGE_HEADER_SUBTEXT "$(REMOVING_MORE)"
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"
!insertmacro MUI_LANGUAGE "French"

LangString INSTALLING ${LANG_ENGLISH} "Installing OpenMix"
LangString INSTALLING ${LANG_FRENCH} "Installation d'OpenMix"
LangString INSTALLING_MORE ${LANG_ENGLISH} "OpenMix opens in a moment."
LangString INSTALLING_MORE ${LANG_FRENCH} "OpenMix s'ouvre dans un instant."
LangString REMOVING ${LANG_ENGLISH} "Removing OpenMix"
LangString REMOVING ${LANG_FRENCH} "Désinstallation d'OpenMix"
LangString REMOVING_MORE ${LANG_ENGLISH} "One moment."
LangString REMOVING_MORE ${LANG_FRENCH} "Un instant."
LangString ABOUT ${LANG_ENGLISH} "Free DJ software"
LangString ABOUT ${LANG_FRENCH} "Logiciel DJ gratuit"
LangString NEEDS ${LANG_ENGLISH} "OpenMix needs Windows 10 or 11, 64-bit."
LangString NEEDS ${LANG_FRENCH} "OpenMix demande Windows 10 ou 11, en 64 bits."
LangString IS_OPEN ${LANG_ENGLISH} "OpenMix is open.$\r$\n$\r$\nClose it, then choose Retry."
LangString IS_OPEN ${LANG_FRENCH} "OpenMix est ouvert.$\r$\n$\r$\nFerme-le, puis choisis Recommencer."
LangString OLD_STAYS ${LANG_ENGLISH} "The old version of OpenMix could not be removed, so nothing was installed.$\r$\n$\r$\nRemove it in the Windows settings (Apps), answer No when asked whether to delete your data, then start this installer again."
LangString OLD_STAYS ${LANG_FRENCH} "L'ancienne version d'OpenMix n'a pas pu être retirée : rien n'a été installé.$\r$\n$\r$\nRetire-la dans les paramètres de Windows (Applications), réponds Non quand on te demande s'il faut supprimer tes données, puis relance cette installation."
LangString REMOVE ${LANG_ENGLISH} "Remove OpenMix from this PC?"
LangString REMOVE ${LANG_FRENCH} "Retirer OpenMix de ce PC ?"
LangString REMOVE_DATA ${LANG_ENGLISH} "Also delete your OpenMix data?$\r$\n$\r$\nLibrary (analyses, beat grids, hot cues, playlists, history), stems, SoundCloud copies, settings, controller mappings, and your SoundCloud and YouTube sign-ins.$\r$\n$\r$\nYour music, your downloads and your mixes are not touched. Choose No to find everything again if you reinstall OpenMix later."
LangString REMOVE_DATA ${LANG_FRENCH} "Supprimer aussi tes données OpenMix ?$\r$\n$\r$\nBibliothèque (analyses, grilles, hot cues, playlists, historique), stems, copies SoundCloud, réglages, mappings des contrôleurs, et tes connexions SoundCloud et YouTube.$\r$\n$\r$\nTa musique, tes téléchargements et tes mixes ne sont pas touchés. Choisis Non pour tout retrouver si tu réinstalles OpenMix plus tard."
LangString DATA_STAYS ${LANG_ENGLISH} "Some of your data could not be deleted. It is in this folder:$\r$\n${DATA}"
LangString DATA_STAYS ${LANG_FRENCH} "Une partie de tes données n'a pas pu être supprimée. Elle est dans ce dossier :$\r$\n${DATA}"
LangString MIXES_STAY ${LANG_ENGLISH} "Mixes you have not saved elsewhere are still in this folder:$\r$\n${DATA}\recordings"
LangString MIXES_STAY ${LANG_FRENCH} "Des mixes que tu n'as pas encore rangés restent dans ce dossier :$\r$\n${DATA}\recordings"
LangString OLD_DATA_STAYS ${LANG_ENGLISH} "The data of the old version of OpenMix (0.2 or earlier) is still in this folder:$\r$\n${OLD_DATA}$\r$\n$\r$\nCheck whether a mix is left in its “recordings” folder, then delete it yourself if you no longer need it."
LangString OLD_DATA_STAYS ${LANG_FRENCH} "Les données de l'ancienne version d'OpenMix (0.2 ou avant) sont encore dans ce dossier :$\r$\n${OLD_DATA}$\r$\n$\r$\nRegarde s'il reste un mix dans son dossier « recordings », puis supprime-le toi-même si tu n'en as plus besoin."

Var Old    ; the uninstaller of the version made with Electron, "" without one
Var First  ; 1 = OpenMix was not installed
Var Erase  ; 1 = the data go too

; ---- shared ------------------------------------------------------------------

; Windows lets nobody write in a program that runs.
!macro UntilClosed
  ${While} ${FileExists} "$INSTDIR\OpenMix.exe"
    ClearErrors
    FileOpen $0 "$INSTDIR\OpenMix.exe" a
    ${IfNot} ${Errors}
      FileClose $0
      ${ExitWhile}
    ${EndIf}
    !insertmacro AskToClose
  ${EndWhile}
!macroend

!macro AskToClose
  ${IfNot} ${Cmd} `MessageBox MB_RETRYCANCEL|MB_ICONEXCLAMATION|MB_SETFOREGROUND "$(IS_OPEN)" /SD IDCANCEL IDRETRY`
    SetErrorLevel 3
    Quit
  ${EndIf}
!macroend

; The program just ended, or an antivirus looks at it: a moment later it can go.
!macro DeleteProgram
  ${For} $0 1 30
    ClearErrors
    Delete "$INSTDIR\OpenMix.exe"
    ${IfNot} ${Errors}
      ${ExitFor}
    ${EndIf}
    Sleep 100
  ${Next}
!macroend

; ---- installation --------------------------------------------------------------

; $0 = 1 when an OpenMix.exe runs, wherever it is.
Function FindRunning
  StrCpy $0 0
  System::Call 'kernel32::CreateToolhelp32Snapshot(i 2, i 0) p .r1'
  System::Call '*(i 556, &i552) p .r2'  ; PROCESSENTRY32W, for a 32-bit program
  System::Call 'kernel32::Process32FirstW(p r1, p r2) i .r3'
  ${While} $3 <> 0
    System::Call '*$2(i, i, i, i, i, i, i, i, i, &w260 .r4)'
    ${If} $4 == "OpenMix.exe"
      StrCpy $0 1
      ${ExitWhile}
    ${EndIf}
    System::Call 'kernel32::Process32NextW(p r1, p r2) i .r3'
  ${EndWhile}
  System::Free $2
  System::Call 'kernel32::CloseHandle(p r1)'
FunctionEnd

; $Old: from "C:\Folder\Uninstall OpenMix.exe" /currentuser, what is between the quotes.
Function FindOld
  ReadRegStr $0 HKCU "${OLD_LIST}" "UninstallString"
  StrCpy $Old $0
  StrCpy $1 $0 1
  ${If} $1 == '"'
    ${For} $2 1 1000
      StrCpy $1 $0 1 $2
      ${If} $1 == '"'
      ${OrIf} $1 == ""
        ${ExitFor}
      ${EndIf}
    ${Next}
    IntOp $2 $2 - 1
    StrCpy $Old $0 $2 1
  ${EndIf}
  ${IfNot} ${FileExists} $Old
    StrCpy $Old ""
  ${EndIf}
FunctionEnd

; Its own uninstaller offers to delete a folder that is now the one of this
; version: it goes first, without its data, and leaves its shortcuts' place.
Function RemoveOld
  ReadRegStr $1 HKCU "${OLD_KEY}" "InstallLocation"
  ${If} $1 == ""
    ${GetParent} $Old $1
  ${EndIf}
  InitPluginsDir
  System::Call 'kernel32::CopyFile(t "$Old", t "$PLUGINSDIR\old.exe", i 0)'  ; it deletes the folder it is in
  ${For} $2 1 5
    ClearErrors
    ExecWait '"$PLUGINSDIR\old.exe" /S /KEEP_APP_DATA /currentuser --updated _?=$1' $0
    ${IfNot} ${Errors}
    ${AndIf} $0 = 0
      Delete "${OLD_COPY}\installer.exe"  ; 100 MB that version 0.1 kept for nothing
      RMDir "${OLD_COPY}"
      Return
    ${EndIf}
    Sleep 1000  ; one of its files may still be in use
  ${Next}
  MessageBox MB_OK|MB_ICONSTOP|MB_SETFOREGROUND "$(OLD_STAYS)" /SD IDOK
  SetErrorLevel 4
  Quit
FunctionEnd

; With the identity of the program: Windows puts its window under the pinned shortcut.
!macro Shortcut LINK
  StrCpy $4 1
  !insertmacro ComHlpr_CreateInProcInstance ${CLSID_ShellLink} ${IID_IShellLink} r0 ""
  ${If} $0 P<> 0
    ${IShellLink::SetPath} $0 '("$INSTDIR\OpenMix.exe")'
    ${IShellLink::SetWorkingDirectory} $0 '("$INSTDIR")'
    ${IShellLink::SetDescription} $0 '("$(ABOUT)")'
    ${IUnknown::QueryInterface} $0 '("${IID_IPropertyStore}", .r1)'
    ${If} $1 P<> 0
      System::Call '*${SYSSTRUCT_PROPERTYKEY}(${PKEY_AppUserModel_ID}) p .r2'
      System::Call '*(&w64 "${IDENTITY}") p .r5'
      System::Call '*(&i2 31, &i6 0, p r5, p 0) p .r3'  ; PROPVARIANT, VT_LPWSTR
      ${IPropertyStore::SetValue} $1 '(r2, r3)'
      ${IPropertyStore::Commit} $1 ""
      System::Free $2
      System::Free $3
      System::Free $5
      ${IUnknown::Release} $1 ""
    ${EndIf}
    ${IUnknown::QueryInterface} $0 '("${IID_IPersistFile}", .r1)'
    ${If} $1 P<> 0
      ${IPersistFile::Save} $1 '("${LINK}", 1) .r4'
      ${IUnknown::Release} $1 ""
    ${EndIf}
    ${IUnknown::Release} $0 ""
  ${EndIf}
  ${If} $4 <> 0
    CreateShortCut "${LINK}" "$INSTDIR\OpenMix.exe"
  ${EndIf}
!macroend

Function .onInit
  SetRegView 64
  ${IfNot} ${RunningX64}
  ${OrIfNot} ${AtLeastWin10}
    MessageBox MB_OK|MB_ICONSTOP "$(NEEDS)" /SD IDOK
    SetErrorLevel 2
    Quit
  ${EndIf}
  System::Call 'kernel32::CreateMutex(p 0, i 0, t "OpenMix setup") p ?e'
  Pop $0
  ${If} $0 = 183  ; ERROR_ALREADY_EXISTS: another one is at work
    SetErrorLevel 1
    Quit
  ${EndIf}
  Call FindOld
  ${If} $Old != ""
    ; Without a window, the uninstaller of that version ends every OpenMix that runs.
    ${Do}
      Call FindRunning
      ${If} $0 = 0
        ${ExitDo}
      ${EndIf}
      !insertmacro AskToClose
    ${Loop}
  ${EndIf}
  !insertmacro UntilClosed
FunctionEnd

Section "OpenMix" Main
  ${If} $Old != ""
    Call RemoveOld
  ${EndIf}
  ReadRegStr $0 HKCU "${KEY}" "InstallLocation"
  ${If} $0 == ""
    StrCpy $First 1
  ${EndIf}

  SetOutPath "$INSTDIR"
  File "/oname=OpenMix.exe" "${PROGRAM}"
  File "${TEXTS}\LICENSE.txt"
  File "${TEXTS}\THIRD_PARTY_NOTICES.txt"
  File "${TEXTS}\PRIVACY.en.txt"
  File "${TEXTS}\PRIVACY.fr.txt"
  WriteUninstaller "$INSTDIR\Uninstall.exe"

  WriteRegStr HKCU "${KEY}" "DisplayName" "OpenMix"
  WriteRegStr HKCU "${KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKCU "${KEY}" "DisplayIcon" "$INSTDIR\OpenMix.exe"
  WriteRegStr HKCU "${KEY}" "Publisher" "blackmagic42"
  WriteRegStr HKCU "${KEY}" "URLInfoAbout" "${SITE}"
  WriteRegStr HKCU "${KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "${KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegStr HKCU "${KEY}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
  SectionGetSize ${Main} $0
  WriteRegDWORD HKCU "${KEY}" "EstimatedSize" $0
  WriteRegDWORD HKCU "${KEY}" "NoModify" 1
  WriteRegDWORD HKCU "${KEY}" "NoRepair" 1

  CreateDirectory "${MENU}"
  !insertmacro Shortcut "${MENU}\OpenMix.lnk"
  ${If} $First = 1
  ${OrIf} ${FileExists} "${DESK}\OpenMix.lnk"  ; an update does not bring back the one that was thrown away
    CreateDirectory "${DESK}"
    !insertmacro Shortcut "${DESK}\OpenMix.lnk"
  ${EndIf}
  System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0, p 0, p 0)'
SectionEnd

Function .onInstSuccess
  ${If} ${Silent}
    Return
  ${EndIf}
  UserInfo::GetAccountType
  Pop $0
  ${If} $0 == "Admin"  ; the installer was started as administrator: OpenMix is not
    Exec '"$WINDIR\explorer.exe" "$INSTDIR\OpenMix.exe"'
  ${Else}
    Exec '"$INSTDIR\OpenMix.exe"${OPTIONS}'
  ${EndIf}
FunctionEnd

; ---- removal ---------------------------------------------------------------------

Function un.onInit
  SetRegView 64
  ${IfNot} ${Cmd} `MessageBox MB_YESNO|MB_ICONQUESTION|MB_SETFOREGROUND|MB_TOPMOST "$(REMOVE)" /SD IDYES IDYES`
    SetErrorLevel 1
    Quit
  ${EndIf}
  !insertmacro UntilClosed
  ${If} ${FileExists} "${DATA}\*.*"
  ${AndIf} ${Cmd} `MessageBox MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2|MB_SETFOREGROUND|MB_TOPMOST "$(REMOVE_DATA)" /SD IDNO IDYES`
    StrCpy $Erase 1
  ${EndIf}
FunctionEnd

Section "Uninstall"
  SetAutoClose true  ; AutoCloseWindow is for the installer only
  ${If} $Erase = 1
    ; OpenMix itself knows what is a copy and what is the user's: same rules as its settings page.
    ClearErrors
    ExecWait '"$INSTDIR\OpenMix.exe" --erase-data${OPTIONS}' $1
    ${If} ${Errors}
      StrCpy $1 1
    ${EndIf}
    RMDir "${DATA}\recordings"  ; these two only go when they are empty
    RMDir "${DATA}"
  ${EndIf}

  SetOutPath "$TEMP"
  !insertmacro DeleteProgram
  Delete "$INSTDIR\LICENSE.txt"
  Delete "$INSTDIR\THIRD_PARTY_NOTICES.txt"
  Delete "$INSTDIR\PRIVACY.en.txt"
  Delete "$INSTDIR\PRIVACY.fr.txt"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"
  Delete "${MENU}\OpenMix.lnk"
  Delete "${DESK}\OpenMix.lnk"
  DeleteRegKey HKCU "${KEY}"
  System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0, p 0, p 0)'

  ${If} $Erase = 1
    ${If} $1 <> 0
      MessageBox MB_OK|MB_ICONEXCLAMATION|MB_SETFOREGROUND "$(DATA_STAYS)" /SD IDOK
    ${ElseIf} ${FileExists} "${DATA}\recordings\*.*"
      MessageBox MB_OK|MB_ICONINFORMATION|MB_SETFOREGROUND "$(MIXES_STAY)" /SD IDOK
    ${EndIf}
    ${If} ${FileExists} "${OLD_DATA}\*.*"
      MessageBox MB_OK|MB_ICONINFORMATION|MB_SETFOREGROUND "$(OLD_DATA_STAYS)" /SD IDOK
    ${EndIf}
  ${EndIf}
SectionEnd
