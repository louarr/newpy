# NewPy Project Rules

## Versioning & Releases
- Track and bump versions appropriately when making changes:
  - **Compiler (`newpyc`)** in `src/main.cpp` (`-V` / `--version`):
    - Bump **patch** (`0.3.x`) for bug fixes, diagnostic tweaks, or small stdlib additions.
    - Bump **minor** (`0.x.0`) for new language features, CLI subcommands, or major stdlib/tooling milestones.
  - **VS Code Extension** in `editors/vscode/package.json` (`"version"`):
    - Bump **patch** for small grammar/completion fixes, **minor** for new commands or LSP capabilities.
- When cutting a release, tag `v<compiler-version>` and push both `main` and the tag.

## VS Code Extension Installation
- Whenever `editors/vscode/` is updated, package and reinstall it via VSIX (do not manually copy files into `~/.vscode/extensions/`):
  ```powershell
  Push-Location editors\vscode
  npx --yes @vscode/vsce package --allow-missing-repository -o ..\..\build\newpy-lang-<version>.vsix
  Pop-Location
  code --install-extension build\newpy-lang-<version>.vsix --force
  ```

## Build & Verification
- Build with MSVC + Ninja (`vcvars64.bat` + `cmake --build build`) and verify with `pwsh -File tests\run_tests.ps1`.
