# NewPy Portable Windows Release Packager (Zero-Prerequisite Unzip-and-Go Bundle)
# Builds libnewpy_rt.a with llvm-mingw (UCRT), bundles minimal clang/lld + UCRT import libs,
# smoke-tests with a stripped PATH, and produces dist\newpy-<ver>-win64-portable.zip.

param(
    [string]$LlvmMingwDir = "",
    [switch]$SkipSmokeTest,
    [switch]$SkipMiniIde
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$BuildDir = Join-Path $Root "build"
$MingwBuildDir = Join-Path $Root "build_mingw"
$DistDir = Join-Path $Root "dist"

$NewpycExe = Join-Path $BuildDir "newpyc.exe"
if (-not (Test-Path $NewpycExe)) {
    throw "build\newpyc.exe not found. Build newpyc first: cmake --build build"
}

# Detect compiler version from `newpyc --version`
$VerOut = (& $NewpycExe --version) | Out-String
$Ver = "0.46.0"
if ($VerOut -match "newpyc\s+([0-9]+\.[0-9]+\.[0-9]+)") {
    $Ver = $Matches[1]
}

# Auto-detect llvm-mingw UCRT directory
if ([string]::IsNullOrWhiteSpace($LlvmMingwDir)) {
    $Cands = @(
        (Join-Path $Root "toolchain\llvm-mingw"),
        "C:\tools\llvm-mingw"
    )
    foreach ($c in $Cands) {
        if (Test-Path (Join-Path $c "bin\x86_64-w64-mingw32-clang.exe")) {
            $LlvmMingwDir = $c
            break
        }
    }
    if ([string]::IsNullOrWhiteSpace($LlvmMingwDir)) {
        $found = Get-Command "x86_64-w64-mingw32-clang.exe" -ErrorAction SilentlyContinue
        if ($found) {
            $LlvmMingwDir = Split-Path -Parent (Split-Path -Parent $found.Source)
        }
    }
}

if ([string]::IsNullOrWhiteSpace($LlvmMingwDir) -or -not (Test-Path (Join-Path $LlvmMingwDir "bin\x86_64-w64-mingw32-clang.exe"))) {
    throw "Could not find llvm-mingw UCRT. Download llvm-mingw-*-ucrt-x86_64.zip, extract to C:\tools\llvm-mingw (or toolchain\llvm-mingw), or pass -LlvmMingwDir <path>."
}
$LlvmMingwDir = (Resolve-Path -LiteralPath $LlvmMingwDir).Path.TrimEnd("\", "/")

$MingwBin = Join-Path $LlvmMingwDir "bin"
$MingwClang = Join-Path $MingwBin "x86_64-w64-mingw32-clang.exe"
$LlvmAr = Join-Path $MingwBin "llvm-ar.exe"
$SysrootLibSrc = Join-Path $LlvmMingwDir "x86_64-w64-mingw32\lib"

Write-Host "=== Packaging NewPy v$Ver Portable (llvm-mingw: $LlvmMingwDir) ===" -ForegroundColor Cyan

# 1. Compile all runtime/newpy_*.c into build_mingw\libnewpy_rt.a
$ObjDir = Join-Path $MingwBuildDir "obj"
New-Item -ItemType Directory -Force -Path $ObjDir | Out-Null

$RtFiles = @(
    "runtime\newpy_rt.c",
    "runtime\newpy_net.c",
    "runtime\newpy_tls.c",
    "runtime\newpy_re.c",
    "runtime\newpy_db.c",
    "runtime\newpy_crypto.c",
    "runtime\newpy_webview.c",
    "runtime\newpy_gui.c",
    "runtime\newpy_gui_dock.c",
    "runtime\newpy_gui_propgrid.c",
    "runtime\newpy_htmllite.c",
    "runtime\newpy_canvas.c",
    "runtime\newpy_codeedit.c",
    "runtime\newpy_codeedit_lex.c",
    "runtime\newpy_scintilla.c",
    "runtime\newpy_subprocess.c",
    "runtime\newpy_py.c",
    "runtime\newpy_zip.c",
    "runtime\newpy_tui.c",
    "runtime\newpy_pdf.c",
    "runtime\newpy_image.c",
    "runtime\newpy_ndarray.c",
    "runtime\newpy_com.c"
)

$Objs = @()
foreach ($rf in $RtFiles) {
    $src = Join-Path $Root $rf
    $base = [System.IO.Path]::GetFileNameWithoutExtension($rf)
    $obj = Join-Path $ObjDir "$base.o"
    Write-Host "  [CC] $rf"
    & $MingwClang -std=c11 -O2 -ffunction-sections -fdata-sections -Wno-unused-parameter -c $src -o $obj
    if ($LASTEXITCODE -ne 0) {
        throw "Failed to compile $rf with llvm-mingw (exit $LASTEXITCODE)"
    }
    $Objs += $obj
}

$RtArchive = Join-Path $MingwBuildDir "libnewpy_rt.a"
if (Test-Path $RtArchive) { Remove-Item -Force $RtArchive }
& $LlvmAr rcs $RtArchive @Objs
if ($LASTEXITCODE -ne 0) {
    throw "llvm-ar failed (exit $LASTEXITCODE)"
}
Write-Host "  [AR] $RtArchive" -ForegroundColor Green

# 2. Stage portable bundle under dist\newpy-<ver>-win64-portable\
$BundleName = "newpy-$Ver-win64-portable"
$Stage = Join-Path $DistDir $BundleName
if (Test-Path $Stage) { Remove-Item -Recurse -Force $Stage }

$StageBin = Join-Path $Stage "bin"
$StageStd = Join-Path $StageBin "std"
$StageTcBin = Join-Path $StageBin "toolchain\bin"
$StageTcLib = Join-Path $StageBin "toolchain\lib"
$StageTcSysLib = Join-Path $StageBin "toolchain\x86_64-w64-mingw32\lib"

New-Item -ItemType Directory -Force -Path $StageBin, $StageStd, $StageTcBin, $StageTcLib, $StageTcSysLib | Out-Null

# Core NewPy binaries & stdlib
Copy-Item -Force $NewpycExe (Join-Path $StageBin "newpyc.exe")
Copy-Item -Force (Join-Path $Root "std\*.np") $StageStd
Copy-Item -Force $RtArchive (Join-Path $StageTcLib "libnewpy_rt.a")

# Prebuilt Mini-IDE (copy existing or compile directly with portable newpyc)
$MiniIdeCand = Join-Path $Root "mini_ide\target\mini_ide.exe"
if (-not (Test-Path $MiniIdeCand)) { $MiniIdeCand = Join-Path $BuildDir "mini_ide.exe" }
if (Test-Path $MiniIdeCand) {
    Copy-Item -Force $MiniIdeCand (Join-Path $StageBin "mini_ide.exe")
}

# Bundled LLVM backend (clang.exe + clang-<ver>.exe wrapper target) + LLD linker + runtime DLLs
$ToolBins = @("clang.exe", "ld.lld.exe", "lld.exe")
foreach ($tb in $ToolBins) {
    $src = Join-Path $MingwBin $tb
    if (Test-Path $src) {
        Copy-Item -Force $src (Join-Path $StageTcBin $tb)
    }
}
Get-ChildItem -Path $MingwBin -Filter "clang-*.exe" -ErrorAction SilentlyContinue | Where-Object { $_.Name -match "^clang-\d+\.exe$" } | ForEach-Object {
    Copy-Item -Force $_.FullName (Join-Path $StageTcBin $_.Name)
}
Get-ChildItem -Path $MingwBin -Filter "*.dll" -ErrorAction SilentlyContinue | ForEach-Object {
    Copy-Item -Force $_.FullName (Join-Path $StageTcBin $_.Name)
}

# Copy clang builtin runtime (libclang_rt.builtins-x86_64.a) if present under lib\clang
$ClangLibRoot = Join-Path $LlvmMingwDir "lib\clang"
if (Test-Path $ClangLibRoot) {
    Get-ChildItem -Path $ClangLibRoot -Recurse -Filter "libclang_rt.builtins*.a" -ErrorAction SilentlyContinue | Where-Object { $_.FullName -match "x86_64" } | ForEach-Object {
        $rel = $_.FullName.Substring($LlvmMingwDir.Length).TrimStart("\")
        $dst = Join-Path (Join-Path $StageBin "toolchain") $rel
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dst) | Out-Null
        Copy-Item -Force $_.FullName $dst
        Copy-Item -Force $_.FullName (Join-Path $StageTcSysLib $_.Name)
        Write-Host "  [RT] $rel"
    }
}

# Copy minimal MinGW-w64 UCRT .o and .a import libraries (no headers needed)
Get-ChildItem -Path $SysrootLibSrc -File | Where-Object {
    $_.Extension -eq ".o" -or $_.Extension -eq ".a"
} | ForEach-Object {
    Copy-Item -Force $_.FullName (Join-Path $StageTcSysLib $_.Name)
}

# Installer scripts, docs, examples, and optional VSIX
Copy-Item -Force (Join-Path $Root "scripts\install.cmd") (Join-Path $Stage "install.cmd")
Copy-Item -Force (Join-Path $Root "scripts\install.ps1") (Join-Path $Stage "install.ps1")
Copy-Item -Force (Join-Path $Root "scripts\uninstall.ps1") (Join-Path $Stage "uninstall.ps1")
Copy-Item -Recurse -Force (Join-Path $Root "docs") (Join-Path $Stage "docs")
Copy-Item -Recurse -Force (Join-Path $Root "examples") (Join-Path $Stage "examples")

$Vsix = Get-ChildItem -Path $BuildDir -Filter "newpy-lang-*.vsix" -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 1
if ($Vsix) {
    $StageEd = Join-Path $Stage "editors"
    New-Item -ItemType Directory -Force -Path $StageEd | Out-Null
    Copy-Item -Force $Vsix.FullName (Join-Path $StageEd $Vsix.Name)
}

# 3. Clean-PATH self-contained smoke test
if (-not $SkipSmokeTest) {
    Write-Host "=== Running Clean-PATH Portable Smoke Test ===" -ForegroundColor Cyan
    $OrigPath = $env:PATH
    try {
        $env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
        $PortNewpyc = Join-Path $StageBin "newpyc.exe"
        & $PortNewpyc doctor
        if ($LASTEXITCODE -ne 0) { throw "Portable doctor failed!" }

        $TestOut = Join-Path $MingwBuildDir "portable_smoke.exe"
        & $PortNewpyc (Join-Path $Root "examples\ndarray_demo.np") -o $TestOut --run
        if ($LASTEXITCODE -ne 0) { throw "Portable ndarray_demo failed!" }
        Write-Host "  [PASS] Portable clean-PATH compile + run succeeded!" -ForegroundColor Green
    } finally {
        $env:PATH = $OrigPath
    }
}

# 3b. Auto-build mini_ide.exe with the portable compiler if not already staged
$StageMiniIde = Join-Path $StageBin "mini_ide.exe"
$MiniIdeEntry = Join-Path $Root "mini_ide\src\main.np"
if (-not $SkipMiniIde -and -not (Test-Path $StageMiniIde) -and (Test-Path $MiniIdeEntry)) {
    Write-Host "=== Building mini_ide.exe with portable toolchain ===" -ForegroundColor Cyan
    $PortNewpyc = Join-Path $StageBin "newpyc.exe"
    & $PortNewpyc $MiniIdeEntry -I (Join-Path $Root "mini_ide\src") --windows -Oz --no-trace -o $StageMiniIde
    if ($LASTEXITCODE -ne 0) {
        Write-Warning "mini_ide.exe build failed (exit $LASTEXITCODE); continuing without mini_ide.exe"
    } else {
        Write-Host "  [OK] Built portable mini_ide.exe" -ForegroundColor Green
    }
}

# 3c. Build & bundle built-in Mini-IDE plugins into bin\plugins\<name>\
$PluginsSrcRoot = Join-Path $Root "mini_ide\plugins"
if (-not $SkipMiniIde -and (Test-Path $PluginsSrcRoot)) {
    Write-Host "=== Building Mini-IDE plugins with portable toolchain ===" -ForegroundColor Cyan
    $PortNewpyc = Join-Path $StageBin "newpyc.exe"
    $StagePlugins = Join-Path $StageBin "plugins"
    Get-ChildItem -Path $PluginsSrcRoot -Directory | ForEach-Object {
        $pName = $_.Name
        $pToml = Join-Path $_.FullName "plugin.toml"
        $pSrc = Join-Path $_.FullName "src\main.np"
        if ((Test-Path $pToml) -and (Test-Path $pSrc)) {
            $dstDir = Join-Path $StagePlugins $pName
            $dstBin = Join-Path $dstDir "bin"
            New-Item -ItemType Directory -Force -Path $dstBin | Out-Null
            $dstExe = Join-Path $dstBin "$pName.exe"
            & $PortNewpyc $pSrc -O2 -o $dstExe
            if ($LASTEXITCODE -ne 0) {
                if (Test-Path $dstDir) { Remove-Item -Recurse -Force $dstDir }
                Write-Warning "Plugin '$pName' build failed (exit $LASTEXITCODE); skipping"
            } else {
                Copy-Item -Force $pToml (Join-Path $dstDir "plugin.toml")
                Write-Host "  [OK] Built plugin $pName.exe" -ForegroundColor Green
            }
        }
    }
}

# 4. Zip bundle & write SHA256SUMS.txt
$ZipPath = Join-Path $DistDir "$BundleName.zip"
if (Test-Path $ZipPath) { Remove-Item -Force $ZipPath }
Compress-Archive -Path $Stage -DestinationPath $ZipPath -CompressionLevel Optimal
$Hash = (Get-FileHash -Algorithm SHA256 -Path $ZipPath).Hash.ToLower()
$SumLine = "$Hash  $BundleName.zip"
Set-Content -LiteralPath (Join-Path $DistDir "SHA256SUMS.txt") -Value $SumLine -Encoding ASCII
$SizeMB = [Math]::Round((Get-Item $ZipPath).Length / 1MB, 1)
Write-Host "=== Done: $ZipPath ($SizeMB MB) ===" -ForegroundColor Green
Write-Host "    SHA256: $Hash" -ForegroundColor Cyan
