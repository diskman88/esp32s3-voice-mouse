Unicode true
Name "mPython Remote"
OutFile "${OUTPUT}"
InstallDir "$LOCALAPPDATA\Programs\mPython Remote"
RequestExecutionLevel user
SetCompressor /SOLID lzma

Page directory
Page instfiles
UninstPage uninstConfirm
UninstPage instfiles

Section
    SetOutPath "$INSTDIR"
    File /r "${APPDIR}\*"
    WriteUninstaller "$INSTDIR\Uninstall.exe"
    CreateShortCut "$SMPROGRAMS\mPython Remote.lnk" "$INSTDIR\mPythonRemote.exe"
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\mPythonRemote" "DisplayName" "mPython Remote"
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\mPythonRemote" "UninstallString" '"$INSTDIR\Uninstall.exe"'
    WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\mPythonRemote" "NoModify" 1
    WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\mPythonRemote" "NoRepair" 1
SectionEnd

Section "Uninstall"
    Delete "$SMPROGRAMS\mPython Remote.lnk"
    Delete "$INSTDIR\mPythonRemote.exe"
    Delete "$INSTDIR\Uninstall.exe"
    RMDir /r "$INSTDIR\_internal"
    RMDir "$INSTDIR"
    DeleteRegKey HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\mPythonRemote"
SectionEnd
