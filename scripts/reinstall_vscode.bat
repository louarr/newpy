@echo off
setlocal enabledelayedexpansion

set "SCRIPT_DIR=%~dp0"
if exist "%SCRIPT_DIR%editors\vscode\package.json" (
    set "ROOT_DIR=%SCRIPT_DIR%"
) else if exist "%SCRIPT_DIR%..\editors\vscode\package.json" (
    for %%I in ("%SCRIPT_DIR%..") do set "ROOT_DIR=%%~fI\"
) else (
    echo [ERROR] Could not locate editors\vscode\package.json relative to %SCRIPT_DIR%
    exit /b 1
)

set "EXT_DIR=%ROOT_DIR%editors\vscode"
set "BUILD_DIR=%ROOT_DIR%build"
if not exist "%BUILD_DIR%" mkdir "%BUILD_DIR%"

for /f "usebackq delims=" %%V in (`node -p "require(process.argv[1]).version" "%EXT_DIR%\package.json"`) do set "VER=%%V"
if "%VER%"=="" (
    echo [ERROR] Failed to read version from %EXT_DIR%\package.json
    exit /b 1
)

set "VSIX=%BUILD_DIR%\newpy-lang-%VER%.vsix"
echo Packaging NewPy VS Code extension v%VER%...

pushd "%EXT_DIR%"
call npx --yes @vscode/vsce package --allow-missing-repository -o "%VSIX%"
set "RC=%ERRORLEVEL%"
popd
if not "%RC%"=="0" (
    echo [ERROR] vsce package failed with exit code %RC%
    exit /b %RC%
)

echo Installing %VSIX%...
call code --install-extension "%VSIX%" --force
if not "%ERRORLEVEL%"=="0" (
    echo [ERROR] code --install-extension failed with exit code %ERRORLEVEL%
    exit /b %ERRORLEVEL%
)

echo Done! NewPy VS Code extension v%VER% installed.
exit /b 0
