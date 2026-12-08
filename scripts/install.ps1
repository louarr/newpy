# NewPy Windows Installer
# Works both from a portable release bundle (bin\ + bin\toolchain\) and a repo checkout (build\).
# Installs into %LOCALAPPDATA%\NewPy\bin, updates User PATH, installs bundled VSIX if VS Code is present,
# and runs `newpyc doctor`.

param(
    [string]$InstallRoot = (Join-Path $env:LOCALAPPDATA "NewPy")
)

$ErrorActionPreference = "Stop"
$ScriptDir = $PSScriptRoot
$InstallBin = Join-Path $InstallRoot "bin"

# Detect portable release bundle vs repo checkout
$BundleBin = Join-Path $ScriptDir "bin"
$IsPortableBundle = Test-Path (Join-Path $BundleBin "newpyc.exe")

if ($IsPortableBundle) {
    $SrcBin = $BundleBin
    $StdSrc = Join-Path $BundleBin "std"
    $DocsSrc = Join-Path $ScriptDir "docs"
    $ExamplesSrc = Join-Path $ScriptDir "examples"
    $EditorsSrc = Join-Path $ScriptDir "editors"
} else {
    $RepoRoot = Split-Path -Parent $ScriptDir
    $SrcBin = Join-Path $RepoRoot "build"
    $StdSrc = Join-Path $RepoRoot "std"
    $DocsSrc = Join-Path $RepoRoot "docs"
    $ExamplesSrc = Join-Path $RepoRoot "examples"
    $RepoPluginsSrc = Join-Path $RepoRoot "mini_ide\plugins"
    $EditorsSrc = $SrcBin
}

$Exe = Join-Path $SrcBin "newpyc.exe"
if (-not (Test-Path $Exe)) {
    Write-Error "newpyc.exe not found at $Exe. Build NewPy first with: cmake --build build"
}

New-Item -ItemType Directory -Force -Path $InstallBin | Out-Null
Copy-Item -Force $Exe (Join-Path $InstallBin "newpyc.exe")

$RtLib = Join-Path $SrcBin "newpy_rt.lib"
if (Test-Path $RtLib) {
    Copy-Item -Force $RtLib (Join-Path $InstallBin "newpy_rt.lib")
}

$MiniIde = Join-Path $SrcBin "mini_ide.exe"
if (Test-Path $MiniIde) {
    Copy-Item -Force $MiniIde (Join-Path $InstallBin "mini_ide.exe")
}

$PluginsSrc = Join-Path $SrcBin "plugins"
$PluginsDst = Join-Path $InstallBin "plugins"
if (Test-Path $PluginsSrc) {
    if (Test-Path $PluginsDst) { Remove-Item -Recurse -Force $PluginsDst }
    Copy-Item -Recurse -Force $PluginsSrc $PluginsDst
    Write-Host "Installed bundled Mini-IDE plugins." -ForegroundColor Green
} elseif ($RepoPluginsSrc -and (Test-Path $RepoPluginsSrc)) {
    if (Test-Path $PluginsDst) { Remove-Item -Recurse -Force $PluginsDst }
    $InstalledCount = 0
    Get-ChildItem -Path $RepoPluginsSrc -Directory | ForEach-Object {
        $pToml = Join-Path $_.FullName "plugin.toml"
        $pBin = Join-Path $_.FullName "bin"
        if ((Test-Path $pToml) -and (Test-Path $pBin)) {
            $dstDir = Join-Path $PluginsDst $_.Name
            New-Item -ItemType Directory -Force -Path $dstDir | Out-Null
            Copy-Item -Force $pToml (Join-Path $dstDir "plugin.toml")
            Copy-Item -Recurse -Force $pBin (Join-Path $dstDir "bin")
            $InstalledCount++
        }
    }
    if ($InstalledCount -gt 0) {
        Write-Host "Installed $InstalledCount built Mini-IDE plugin(s)." -ForegroundColor Green
    }
}

# Copy std/
$StdDst = Join-Path $InstallBin "std"
New-Item -ItemType Directory -Force -Path $StdDst | Out-Null
Copy-Item -Force (Join-Path $StdSrc "*.np") $StdDst

# Copy bundled portable toolchain/ if present
$TcSrc = Join-Path $SrcBin "toolchain"
if (Test-Path $TcSrc) {
    $TcDst = Join-Path $InstallBin "toolchain"
    if (Test-Path $TcDst) { Remove-Item -Recurse -Force $TcDst }
    Copy-Item -Recurse -Force $TcSrc $TcDst
    Write-Host "Installed bundled portable MinGW-UCRT toolchain." -ForegroundColor Green
}

# Copy docs & examples if present
if (Test-Path $DocsSrc) {
    Copy-Item -Recurse -Force $DocsSrc (Join-Path $InstallRoot "docs")
}
if (Test-Path $ExamplesSrc) {
    Copy-Item -Recurse -Force $ExamplesSrc (Join-Path $InstallRoot "examples")
}
if (Test-Path (Join-Path $ScriptDir "uninstall.ps1")) {
    Copy-Item -Force (Join-Path $ScriptDir "uninstall.ps1") (Join-Path $InstallRoot "uninstall.ps1")
}

# Update User PATH idempotently
$UserPath = [Environment]::GetEnvironmentVariable("Path", "User")
$Parts = @()
if ($UserPath) { $Parts = $UserPath -split ";" | Where-Object { $_ -ne "" } }
if (-not ($Parts | Where-Object { $_ -ieq $InstallBin })) {
    $NewPath = if ($UserPath) { "$UserPath;$InstallBin" } else { $InstallBin }
    [Environment]::SetEnvironmentVariable("Path", $NewPath, "User")
    Write-Host "Added $InstallBin to User PATH (restart your terminal to use 'newpyc' globally)." -ForegroundColor Green
} else {
    Write-Host "$InstallBin is already on User PATH." -ForegroundColor Cyan
}

# Auto-install bundled VS Code extension if `code` is available
$CodeCmd = Get-Command "code" -ErrorAction SilentlyContinue
if ($CodeCmd -and (Test-Path $EditorsSrc)) {
    $Vsix = Get-ChildItem -Path $EditorsSrc -Filter "newpy-lang-*.vsix" -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if ($Vsix) {
        Write-Host "Installing VS Code extension $($Vsix.Name)..." -ForegroundColor Cyan
        & $CodeCmd.Source --install-extension $Vsix.FullName --force | Out-Null
    }
}

Write-Host "Installed NewPy to $InstallRoot" -ForegroundColor Green
& (Join-Path $InstallBin "newpyc.exe") doctor
