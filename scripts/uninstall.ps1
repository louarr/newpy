# NewPy Windows Uninstaller
# Removes %LOCALAPPDATA%\NewPy and cleans User PATH.

param(
    [string]$InstallRoot = (Join-Path $env:LOCALAPPDATA "NewPy")
)

$ErrorActionPreference = "Stop"
$InstallBin = Join-Path $InstallRoot "bin"

$UserPath = [Environment]::GetEnvironmentVariable("Path", "User")
if ($UserPath) {
    $Filtered = ($UserPath -split ";") | Where-Object { $_ -ne "" -and $_ -ine $InstallBin }
    $NewPath = $Filtered -join ";"
    if ($NewPath -ne $UserPath) {
        [Environment]::SetEnvironmentVariable("Path", $NewPath, "User")
        Write-Host "Removed $InstallBin from User PATH." -ForegroundColor Green
    }
}

if (Test-Path $InstallRoot) {
    Remove-Item -Recurse -Force $InstallRoot
    Write-Host "Removed $InstallRoot." -ForegroundColor Green
} else {
    Write-Host "$InstallRoot is not installed." -ForegroundColor Cyan
}
