# NewPy Windows Installer
# Copies build\newpyc.exe, build\newpy_rt.lib, and std\ into %LOCALAPPDATA%\NewPy\bin and updates User PATH.

param(
    [string]$InstallDir = (Join-Path $env:LOCALAPPDATA "NewPy\bin")
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$BuildDir = Join-Path $Root "build"
$Exe = Join-Path $BuildDir "newpyc.exe"
$RtLib = Join-Path $BuildDir "newpy_rt.lib"
$StdSrc = Join-Path $Root "std"

if (-not (Test-Path $Exe)) {
    Write-Error "build\newpyc.exe not found. Build NewPy first with: cmake --build build"
}

New-Item -ItemType Directory -Force -Path $InstallDir | Out-Null
Copy-Item -Force $Exe (Join-Path $InstallDir "newpyc.exe")
if (Test-Path $RtLib) {
    Copy-Item -Force $RtLib (Join-Path $InstallDir "newpy_rt.lib")
}
$StdDst = Join-Path $InstallDir "std"
New-Item -ItemType Directory -Force -Path $StdDst | Out-Null
Copy-Item -Force (Join-Path $StdSrc "*.np") $StdDst

$UserPath = [Environment]::GetEnvironmentVariable("Path", "User")
if (-not ($UserPath -split ";" | Where-Object { $_ -ieq $InstallDir })) {
    $NewPath = if ($UserPath) { "$UserPath;$InstallDir" } else { $InstallDir }
    [Environment]::SetEnvironmentVariable("Path", $NewPath, "User")
    Write-Host "Added $InstallDir to User PATH (restart your terminal to use 'newpyc' globally)." -ForegroundColor Green
} else {
    Write-Host "$InstallDir is already on User PATH." -ForegroundColor Cyan
}

Write-Host "Installed NewPy to $InstallDir" -ForegroundColor Green
