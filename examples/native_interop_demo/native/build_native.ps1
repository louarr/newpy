# Builds native/bin/counter.dll and native/lib/counter.lib on Windows.
# Uses MSVC cl.exe if available, otherwise falls back to clang.
$ErrorActionPreference = "Stop"
$NativeDir = $PSScriptRoot
$BinDir = Join-Path $NativeDir "bin"
$LibDir = Join-Path $NativeDir "lib"
New-Item -ItemType Directory -Force -Path $BinDir, $LibDir | Out-Null

$Src = Join-Path $NativeDir "counter.c"
$Dll = Join-Path $BinDir "counter.dll"
$Implib = Join-Path $LibDir "counter.lib"

if (Get-Command cl.exe -ErrorAction SilentlyContinue) {
    Write-Host "Building counter.dll with MSVC cl.exe..." -ForegroundColor Cyan
    & cl.exe /nologo /O2 /LD $Src /Fe:$Dll /link /IMPLIB:$Implib
    if ($LASTEXITCODE -ne 0) { throw "cl.exe failed" }
    Remove-Item -Force -ErrorAction SilentlyContinue (Join-Path $PWD "counter.obj"), (Join-Path $LibDir "counter.exp")
} elseif (Get-Command clang.exe -ErrorAction SilentlyContinue) {
    Write-Host "Building counter.dll with clang.exe..." -ForegroundColor Cyan
    & clang.exe -O2 -shared $Src -o $Dll "-Wl,--out-implib,$Implib"
    if ($LASTEXITCODE -ne 0) { throw "clang.exe failed" }
} else {
    throw "Neither cl.exe nor clang.exe found on PATH. Run from a Developer PowerShell or with portable NewPy toolchain on PATH."
}

Write-Host "Built: $Dll and $Implib" -ForegroundColor Green
