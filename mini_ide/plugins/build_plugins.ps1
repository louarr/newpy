# Builds all built-in Mini-IDE plugins into mini_ide/plugins/<name>/bin/<name>.exe
param(
    [string]$Compiler = ""
)
$ErrorActionPreference = "Stop"
$PluginsRoot = $PSScriptRoot
$RepoRoot = Split-Path -Parent (Split-Path -Parent $PluginsRoot)

if ([string]::IsNullOrWhiteSpace($Compiler)) {
    $cand = Join-Path $RepoRoot "build\newpyc.exe"
    if (Test-Path $cand) { $Compiler = $cand }
    else { $Compiler = "newpyc" }
}

foreach ($name in @("todo_scanner", "text_tools", "style_linter")) {
    $pdir = Join-Path $PluginsRoot $name
    $src = Join-Path $pdir "src\main.np"
    $binDir = Join-Path $pdir "bin"
    New-Item -ItemType Directory -Force -Path $binDir | Out-Null
    $outExe = Join-Path $binDir "$name.exe"
    Write-Host "Building plugin $name -> $outExe" -ForegroundColor Cyan
    & $Compiler $src -O2 -o $outExe
    if ($LASTEXITCODE -ne 0) { throw "Failed to build plugin $name" }
}
Write-Host "All Mini-IDE plugins built!" -ForegroundColor Green
