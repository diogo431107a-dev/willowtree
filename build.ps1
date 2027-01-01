# Builds build\willow.exe. Finds Visual Studio by itself, so any PowerShell window will do.
#   .\build.ps1               builds the program
#   .\build.ps1 -Test         also builds and runs the tests
#   .\build.ps1 -TestWindow   also drives the window itself; hands off the keyboard meanwhile
param([switch]$Test, [switch]$TestWindow)
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot

if ($env:VSCMD_ARG_TGT_ARCH -ne 'x64') {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) { throw 'Visual Studio or its Build Tools were not found.' }
    $vs = & $vswhere -latest -prerelease -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { throw 'The C++ tools of Visual Studio were not found.' }
    & "$vs\Common7\Tools\Launch-VsDevShell.ps1" -Arch amd64 -HostArch amd64 -SkipAutomaticLocation | Out-Null
}

New-Item -ItemType Directory build -Force | Out-Null
$flags = '/nologo /std:c++20 /O2 /EHsc /W4 /utf-8 /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /MT /MP /Fobuild\' -split ' '
$core = 'outline', 'reader', 'writer', 'disk', 'editor', 'markdown' | ForEach-Object { "src\$_.cpp" }
$libs = 'user32.lib gdi32.lib shell32.lib shlwapi.lib advapi32.lib comdlg32.lib d2d1.lib dwrite.lib' -split ' '

function Invoke-Checked([string]$program, [string[]]$arguments) {
    & $program @arguments
    if ($LASTEXITCODE -ne 0) { throw "$program failed" }
}

Invoke-Checked rc ('/nologo', '/fo', 'build\app.res', 'res\app.rc')
Invoke-Checked cl ($flags + $core + 'src\window.cpp', 'build\app.res', '/Fe:build\willow.exe', '/link', '/SUBSYSTEM:WINDOWS', '/MANIFEST:EMBED' + $libs)
if ($Test -or $TestWindow) {
    Invoke-Checked cl ($flags + $core + 'tests\tests.cpp', '/Fe:build\tests.exe')
    Invoke-Checked build\tests.exe
}
if ($TestWindow) {
    Invoke-Checked cl ($flags + $core + 'tests\window_test.cpp', '/Fe:build\window_test.exe', '/link' + $libs)
    Invoke-Checked build\window_test.exe 'build\willow.exe', 'build\window'
}
