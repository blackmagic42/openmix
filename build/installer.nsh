# OpenMix: custom NSIS steps for the installer and the uninstaller
# (package.json -> build.nsis.include).
#
# User data lives in %APPDATA%\Turbo Mix: the historical folder name, pinned
# in main.js so the OpenMix rename never lost a library. It is NOT named after
# the product or the package, so electron-builder's deleteAppDataOnUninstall
# and --delete-app-data never reach it. The uninstaller asks instead.
#
# Kept in every case: music files, downloads (Music\OpenMix, Music\TurboMix or
# the folder picked in Settings) and saved recordings are outside that folder.

# Every install also copies the whole setup exe (about 100 MB for 0.2.0) to
# %LOCALAPPDATA%\<package>-updater\installer.exe: electron-builder's
# installApplicationFiles always does, with no option to turn it off. Only
# electron-updater reads that copy, as the base of differential updates.
# OpenMix has no updater, so nothing uses it: drop this cleanup if one is added.
!macro openMixRemoveInstallerCopy
  !ifdef APP_INSTALLER_STORE_FILE
    # electron-builder writes it for the current user, even for a
    # per-machine install
    ${if} $installMode == "all"
      SetShellVarContext current
    ${endif}
    ${GetParent} "$LOCALAPPDATA\${APP_INSTALLER_STORE_FILE}" $R0
    StrCpy $R1 $R0 "" -8
    # Guard: only ever remove the dedicated "...-updater" folder
    ${if} $R1 == "-updater"
      RMDir /r "$R0"
      # Best effort: a file still in use just stays, and must not leave the
      # error flag set for the steps that follow
      ClearErrors
    ${endif}
    ${if} $installMode == "all"
      SetShellVarContext all
    ${endif}
  !endif
!macroend

!macro customInstall
  # End of the install section: the copy has just been made
  !insertmacro openMixRemoveInstallerCopy
!macroend

!macro customUnInstall
  # An update runs the previous uninstaller with --updated: never touch data
  ${ifNot} ${isUpdated}
    StrCpy $R8 "0"
    ${if} ${isDeleteAppData}
      # Scripted uninstall that explicitly asks for the data to go
      StrCpy $R8 "1"
    ${else}
      # The one-click uninstaller turns itself silent right after its own
      # "Are you sure?" box, so ${Silent} is always true here. Look for an
      # explicit /S instead (same test as un.onInit): a silent uninstall
      # (winget, scripts) never asks and keeps the data.
      ${GetParameters} $R0
      ClearErrors
      ${GetOptions} $R0 "/S" $R1
      ${if} ${Errors}
        # French for any French Windows UI, English otherwise
        IntOp $R2 $LANGUAGE & 0x3FF
        ${if} $R2 = 12
          StrCpy $R3 "Supprimer aussi tes données OpenMix ?$\r$\n$\r$\nPlaylists, historique, hot cues, grilles de tempo, analyses des morceaux, stems, cache SoundCloud, réglages et mappings des contrôleurs, ainsi que tes connexions SoundCloud et YouTube (dossier %APPDATA%\Turbo Mix).$\r$\n$\r$\nTes fichiers musicaux, téléchargements et enregistrements ne sont pas touchés. Choisis Non pour tout garder si tu réinstalles OpenMix plus tard."
        ${else}
          StrCpy $R3 "Also delete your OpenMix data?$\r$\n$\r$\nPlaylists, history, hot cues, beat grids, track analysis, stems, the SoundCloud cache, settings and controller mappings, and your SoundCloud and YouTube sign-ins (folder %APPDATA%\Turbo Mix).$\r$\n$\r$\nYour music files, downloads and recordings are not touched. Choose No to keep everything for a later reinstall."
        ${endif}
        # No /SD on purpose: the box must show although the uninstaller now
        # runs silent. No is the default button, so Enter keeps everything.
        ${if} ${Cmd} `MessageBox MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2|MB_SETFOREGROUND|MB_TOPMOST "$R3" IDYES`
          StrCpy $R8 "1"
        ${endif}
      ${endif}
    ${endif}

    ${if} $R8 == "1"
      # Electron keeps app data per user, even for a per-machine install
      ${if} $installMode == "all"
        SetShellVarContext current
      ${endif}
      RMDir /r "$APPDATA\Turbo Mix"
      # Electron's default profile folders (product and package names):
      # unused since main.js pins the data folder, but older builds may have
      # left one behind; --delete-app-data targets the same ones
      RMDir /r "$APPDATA\${APP_FILENAME}"
      !ifdef APP_PRODUCT_FILENAME
        RMDir /r "$APPDATA\${APP_PRODUCT_FILENAME}"
      !endif
      !ifdef APP_PACKAGE_NAME
        RMDir /r "$APPDATA\${APP_PACKAGE_NAME}"
      !endif
      ${if} $installMode == "all"
        SetShellVarContext all
      ${endif}
    ${endif}

    # The installer copy again, in case customInstall could not delete it
    # (file in use): not user data, so it goes either way
    !insertmacro openMixRemoveInstallerCopy
  ${endif}
!macroend
