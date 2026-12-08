$ErrorActionPreference = 'Stop'
$project = Split-Path -Parent $PSScriptRoot
$package = Join-Path $project 'firmware/build/windows-package'
$python = Join-Path $package 'venv/Scripts/python.exe'
$app = Join-Path $package 'dist/mPythonRemote'
$installer = Join-Path $package 'mPythonRemote-Setup-x64.exe'
$nsis = (Get-Command makensis.exe).Source

if (-not (Test-Path -LiteralPath $python)) {
    py -3.13-64 -m venv (Join-Path $package 'venv')
    if ($LASTEXITCODE) { throw 'Could not create the Python 3.13 x64 build environment.' }
}
& $python -m pip install pyinstaller==6.22.3 bleak==3.1.0 sounddevice==0.5.6
if ($LASTEXITCODE) { throw 'Could not install the build dependencies.' }

$tclRoot = Join-Path (& $python -c 'import sys; print(sys.base_prefix)') 'tcl'
$env:TCL_LIBRARY = Join-Path $tclRoot 'tcl8.6'
$env:TK_LIBRARY = Join-Path $tclRoot 'tk8.6'
& $python -c 'import tkinter; tkinter.Tcl()'
if ($LASTEXITCODE) { throw 'Python Tcl/Tk is required to build the app.' }

& $python -m PyInstaller --clean --noconfirm --onedir --hide-console hide-early --name mPythonRemote `
    --distpath (Join-Path $package 'dist') --workpath (Join-Path $package 'work') --specpath $package `
    --collect-all winrt --collect-data _sounddevice_data (Join-Path $PSScriptRoot 'remote_app.py')
if ($LASTEXITCODE) { throw 'Could not package mPython Remote.' }

& $nsis "/DAPPDIR=$app" "/DOUTPUT=$installer" (Join-Path $PSScriptRoot 'installer.nsi')
if ($LASTEXITCODE) { throw 'Could not generate the Windows installer.' }
Get-Item -LiteralPath $installer
