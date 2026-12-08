# Native Interop Demo (`newpy.toml` `[native]` + `std/ffi.Handle`)

This project shows how to link an external C shared library (`counter.dll` / `libcounter.so`) with zero manual `-L`/`-l` flags or DLL copying, and wrap its opaque handle safely with `ffi.Handle` (`with` RAII + GC finalizer fallback).

## 1. Build the C library
**Windows (Developer PowerShell or Clang on PATH):**
```powershell
pwsh -File native\build_native.ps1
```

**Linux / macOS:**
```bash
bash native/build_native.sh
```

## 2. Inspect resolved `[native]` configuration
```powershell
newpyc deps
```
You should see `-l counter`, `-L .../native/lib`, and `stage .../counter.dll` (or `libcounter.so`).

## 3. Build, run, and test
```powershell
newpyc run
newpyc test
```
`newpyc` automatically links `counter`, copies `counter.dll` next to `target\native_interop_demo.exe` and `target\tests\counter_test.exe`, and cleans up every `Counter*` via `ffi.Handle`.
