# NewPy Project Rules

## Working Efficiently
- Inspect exact APIs/signatures in code before writing new calls (avoid guess-and-recompile loops).
- Batch independent file reads, edits, and checks in parallel.
- Keep responses concise and changes focused on the user's request.

## Versioning & Releases
- Bump the version on **every code commit** (compiler, runtime, stdlib, or VS Code extension); skip bumping on docs/CI-only commits:
  - **Compiler (`newpyc`)** in `src/main.cpp` (`-V` / `--version`):
    - Bump **patch** (`0.3.x`) by default on every compiler/runtime/stdlib commit.
    - Bump **minor** (`0.x.0`) for new language features, CLI subcommands, or major stdlib/tooling milestones.
  - **VS Code Extension** in `editors/vscode/package.json` (`"version"`):
    - Bump **patch** on every `editors/vscode/` commit, **minor** for new commands or LSP capabilities.
  - **Mini-IDE** in `mini_ide/newpy.toml` (`version`) and `mini_ide/src/main.np` (`APP_VERSION`):
    - Bump **patch** on every `mini_ide/` commit, **minor** for new panels/features.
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
- **Update documentation on every build:** Whenever adding or changing features, CLI flags, runtime behavior, or stdlib APIs, update all related docs in the same build (`src/main.cpp` `print_usage()`/`--help`, `README.md`, `ROADMAP.md`, `docs/QUICKSTART.md`, `docs/LANGUAGE.md`, `docs/STDLIB.md`, `examples/help_docs/*.html`, and `editors/vscode/README.md` as applicable).

## Directory Structure
- `src/` — C++20 compiler (`newpyc`): lexer, parser, AST, module loader, typechecker, LLVM IR codegen, toolchain, and CLI (`main.cpp`).
- `runtime/` — C11 static runtime library (`newpy_rt.lib`): GC & containers (`newpy_rt.c`), networking (`newpy_net.c`), regex (`newpy_re.c`), SQLite (`newpy_db.c`), crypto (`newpy_crypto.c`), WIC image engine (`newpy_image.c`), PDFium/CPython bridges, Win32 GUI (`newpy_gui.c`, `newpy_codeedit.c`, `newpy_htmllite.c`, `newpy_canvas.c`, `newpy_scintilla.c`), WebView2, TUI, ZIP, and subprocess.
- `std/` — Built-in NewPy standard library modules (`*.np`), synced into `build/std/` on build.
- `editors/vscode/` — Zero-dependency VS Code extension and TextMate grammar backed by native `newpyc lsp`.
- `examples/` — Runnable `.np` example programs and desktop GUI/TUI demos.
- `tests/` — End-to-end test suite (`run_tests.ps1`).
- `scripts/` — Helper/install scripts (e.g. `install.ps1`).
- `.github/workflows/` — CI workflows (`ci.yml` for Windows + Linux).
- `build/` — CMake/Ninja build output (`newpyc.exe`, `newpy_rt.lib`, `std/`, `.vsix` packages; git-ignored).
- `assets/` — Local test/runtime binaries & sample images (e.g. `pdfium.dll`, `.bmp`; keep untracked).

## Compiler & AST Gotchas
- **Clone new AST fields:** Whenever a field is added to an AST node in `src/ast.hpp`, also copy/clone it in `clone_expr` / `clone_stmt` (`src/parser.cpp`) so monomorphization and generics preserve it.
- **Built-in whitelist:** New compiler built-ins must be added to the built-in name list in `TypeChecker::check_call()` (`src/typechecker.cpp`) in addition to `check_builtin_call()` and `CodeGen`.
- **Multi-error safety:** Validate inputs before moving AST nodes (e.g. `reorder_call_args`), and keep `if (!errors_.empty()) throw CompileErrorList(errors_);` before Pass 7 (`finalize_stmts`).

## Runtime & Toolchain Conventions
- **Keep `/MD` CRT:** Do not switch to `/MT` — `/MD` is required for safe heap/CRT sharing across `--shared` DLLs and C FFI.
- **Dynamic native deps & POSIX stubs:** Optional native libs (`sqlite3`, `pdfium`, `python3`, `WebView2`) are loaded dynamically; Win32-only runtime files (`runtime/newpy_htmllite.c`, etc.) must keep matching `#else` POSIX stubs so Linux CI stays green.
- **Windows `NOMINMAX`:** Watch out for `<windows.h>` `min`/`max` macro collisions with `std::min`/`std::max` on MSVC (error `C2589`). Always keep `NOMINMAX` in `CMakeLists.txt` (`target_compile_definitions`) and guard every `#include <windows.h>` in C++ files with `#ifndef NOMINMAX` / `#define NOMINMAX` / `#endif`.
- **MSVC environment:** Always load `vcvars64.bat` before running `cmake --build build`.

## Language & Testing Conventions
- **Colon-free `end` syntax:** Blocks never use `:`; colons are only for type annotations, dict literals, slices, and f-string format specs.
- **Test helpers:** In `tests/run_tests.ps1`, use `Run-Inline`, `Run-NewPyFile`, and `Expect-CompileError` for new end-to-end tests.
