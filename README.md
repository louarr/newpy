# NewPy

A statically typed, type-inferred programming language implemented in **C++20** with Python-like syntax using `end`-delimited blocks (no colons on blocks, no significant indentation), compiling to **LLVM IR** (`.ll`) and linking native Windows x64 `.exe` executables via **MSVC (`link.exe`)**.

## Language Highlights

- **Python-like syntax, free-form formatting**: No `:` on block headers and no indentation sensitivity — blocks (`if`/`elif`/`else`, `while`, `for`, `def`, `class`, `enum`, `match`) are closed with `end`.
- **Null Safety & Optional Types (`T?`)**: `None`, `T?` type annotations, implicit `T -> T?` lifting, `is None` / `is not None`, and flow-sensitive narrowing (`if x != None ... end`, early-return `if x == None ... return ... end`, `elif`/`else` chains).
- **Tagged `enum` & Exhaustive `match`**: Unit and payload `enum` variants (with cross-module `import`/`from` support and value equality), plus compile-time exhaustive `match` / `case` pattern matching with payload destructuring, OR-patterns (`case 1 | 2 | 3`), integer ranges (`case 90..=100`, `case 0..10`), `match` as an expression (`case pat => value`), `if let` / `while let` optional sugar, `if` guards, `_` wildcards, and definite return-path checking.
- **First-Class Functions, Lambdas & Closures**: `(T0, T1) -> R` function types, `fn(...) => expr`, multi-statement `fn(...) ... end`, `lambda x => expr`, lexical closures (capture-by-value with mutable heap cell support), named functions as values, and higher-order `map`, `filter`, `sort`, and `list.sort`.
- **Automatic Memory Management (Conservative GC)**: Mark-and-sweep collector in `runtime/newpy_rt.c` tracking all NewPy heap allocations (`str`, `list`, `dict`, `tuple`, `class`, `enum`, optionals, closures) with global/stack root scanning plus `gc_collect()` and `gc_stats()` built-ins.
- **Debug Symbols (`-g`) & Cross-Platform Backend**: Emit LLVM `!dbg` metadata (`CodeView` + MSVC `/DEBUG` `.pdb` on Windows; `DWARF` on Linux/macOS) and override target triples with `--target <triple>`.
- **Bitwise Operators**: Native integer `&`, `|`, `^`, `~`, `<<`, and `>>` compiling directly to LLVM `and`/`or`/`xor`/`shl`/`ashr` instructions.
- **f-strings & Membership Operators**: `f"Hello {name}, 2+2={2 + 2}"` (with `{{`/`}}` literal brace escaping) and `in` / `not in` on strings, lists, and dictionaries.
- **Slicing, Tuples & Unpacking**: Pythonic `xs[start:stop:step]` / `s[::-1]`, statically typed tuples (`(a, b)`, `(x,)`, `tuple[int, str]`), multiple return values (`return q, r`), tuple unpacking (`a, b = b, a`), `enumerate()`, `zip()`, and `dict.items()`.
- **String & List Methods**: `strip`, `split`, `join`, `replace`, `upper`, `lower`, `startswith`, `endswith`, `find`, plus `reverse`, `clear`, `copy`, `extend`, and list `+` concatenation.
- **Multi-File `import` System & File I/O**: `import mod [as alias]` and `from pkg.mod import sym [as alias]` with per-module symbol isolation, plus built-ins `args()`, `input([prompt])`, `read_file()`, `write_file()`, `file_exists()`, and `exit([code])`.
- **Class Dunder Methods & Return-Path Checks**: `__init__`, `__str__`, `__eq__`, arithmetic (`__add__`, `__sub__`, `__mul__`, `__truediv__`, `__floordiv__`, `__mod__`, unary `__neg__`), ordering (`__lt__`, `__le__`, `__gt__`, `__ge__`), reverse operators (`__radd__`, `__rsub__`, `__rmul__`, `__rtruediv__`, `__rfloordiv__`, `__rmod__`), indexing (`__getitem__`/`__setitem__` and 2D multi-index `obj[r, c]` via `__getitem2__`/`__setitem2__`, including augmented `obj[r, c] += val`), and context managers (`__enter__`, `__exit__`), plus compile-time verification that all control-flow paths in non-void functions return a value.
- **Static typing with type inference**:
  - Local/global variable types inferred from initializers (`x = 42`, `pi = 3.14`, `nums = [1, 2, 3]`, `scores = {"alice": 10}`).
  - Optional explicit annotations (`x: int = 42`, `xs: list[int] = []`, `d: dict[str, int] = {}`, `def fib(n: int) -> int`).
  - Unification-based inference for empty collections (`xs = []` followed by `xs.append(10)` infers `list[int]`; `counts = {}` followed by `counts["a"] = 1` infers `dict[str, int]`).
  - Polymorphic monomorphization for unannotated functions (`def add(a, b) return a + b end` works statically for `int`, `float`, and `str`, including unannotated recursive functions like `def fib(n)`).
  - Strict compile-time type checks with Rust/Clang-style source diagnostics (`--> file:line:col` + `^` caret).
- **Classes & Methods**: Fields with annotations or inferred defaults, automatic positional constructors, methods with `self`, and object mutation.
- **Exception Handling (`try`/`catch`/`raise`)**: Colon-free `try ... catch [err] ... end` blocks and `raise msg` catching both user exceptions and recoverable runtime errors (`IOError`, `IndexError`, `KeyError`, `ZeroDivisionError`, `ValueError`, `AssertionError`).
- **Binary `bytes` & File I/O**: Mutable GC-managed `bytes` (`b"...\x00\xff"`, `bytes(...)`, `bytes_from_hex()`, indexing/slicing, `+`, `in`, `.append`, `.extend`, `.to_str`, `.to_hex`, `.ptr()`, plus `fs.read_bytes` / `fs.write_bytes`).
- **Ergonomic Core Additions**: Default parameter values (`def f(x: int, y: int = 10)`), keyword arguments, list/dict comprehensions, ternary `a if cond else b`, null-coalescing `??`, optional chaining `?.`, postfix `?` propagation, `const` bindings, `type` aliases, `impl` blocks, `defer`, `with` context managers, `trait`, generics (`def id[T]`, `class Box[T]`, `enum Result[T, E]`, qualified generic instantiation `mod.Class[T](...)` / `mod.fn[T](...)`, typed generic `__init__(self, x: T)`, and method-level generics like `Result.map[U]` / `and_then[U]`), deep `==`/`!=` value equality on `list` and `dict`, `chr()`/`ord()`, and `os.capture()`.
- **Built-in Standard Library (`std`)**: 34 built-in modules shipped in `std/` — `math`, `ndarray`, `sys`, `os`, `path`, `fs`, `io`, `time`, `datetime`, `random`, `encoding`, `cli`, `err`, `json`, `toml`, `csv`, `re`, `zip`, `pdf`, `soup`, `net`, `http` (client, `Server`, SSE streaming), `mcp` (Model Context Protocol server), `db`, `thread`, `subprocess`, `ffi`, `com`, `py`, `tui`, `gui`, `webview`, `ui`, `scintilla`, and `image` (run `newpyc doc` to list all modules and `newpyc doc <module>` to inspect any module's public API). Includes `impl Json`/`impl Toml` methods, `with` context managers (`fs.File`, `db.Connection`, `thread.Mutex.guard()`, `tui.session()`, `py.PyObj`, etc.), uniform `Result[T, str]` `try_*` helpers across I/O, parsing, networking, media, and CPython modules, GC-finalized `py.PyObj` with `to_list`/`to_dict` helpers, and closure-backed `*_fn` callbacks across `gui`, `webview`, `ui`, and `scintilla`.
- **`image`** (`std/image.np`): Pillow-inspired RGBA image processing with Windows WIC PNG/JPEG/BMP/GIF/TIFF/WebP I/O, resize, rotate, filters, `draw_text`, and `std/gui` bitmap bridge.
- **Package Imports & Native Module Ecosystem**: Directory packages (`pkg/init.np` / `pkg/__init__.np`), `-I <dir>` and `NEWPY_PATH` module search paths, automatic `-L` and local DLL staging next to compiled executables, and `--emit-stub` auto-generated `.np` bindings when building `--shared` DLLs.
- **C / DLL Interop, Structs & Callbacks**: Consume both static import libraries (`extern "kernel32.lib"`) and dynamically loaded DLLs/shared libraries (`extern "kernel32.dll"`) with grouped `extern ... end` blocks, `as` symbol aliases, calling conventions (`"C"`/`"cdecl"`, `"stdcall"`/`"winapi"`, `"fastcall"`, `"vectorcall"`, `"win64"`, `"sysv64"`), C FFI boundary types (`i8`–`u64`, `f32`, `f64`, `bool`, `str`, `ptr`, `void`, `null_ptr()`), C-ABI `struct Name ... end` definitions (with fixed arrays `T[N]`, `sizeof()`, `addr_of()`, `.from_ptr()`, `.write_to()`, by-value & `sret` struct passing), `std/ffi` typed `Buffer` helpers, and C-callable callbacks via `fn_ptr()`.
- **Building Shared Libraries (`export def` + `--shared`)**: Export functions from NewPy with `export ["cc"] def name(...) [as alias]` and build native `.dll` + `.lib` (or `.so`/`.dylib`) with `--shared`/`--dll`, `-L`, and `-l`.
- **LLVM IR -> MSVC `.exe` / `.dll` Pipeline**:
  1. `newpyc` lexes, parses, type-checks/monomorphizes, and emits clean LLVM 18 IR (`.ll`) targeting `x86_64-pc-windows-msvc`.
  2. `clang -c -O2 --target=x86_64-pc-windows-msvc` lowers `.ll` to a native x64 COFF `.obj`.
  3. MSVC `link.exe` links the `.obj` with `newpy_rt.lib` and the MSVC/Windows SDK CRT libraries into a standalone Windows `.exe`.

## Example

``ruby
def add(a, b)
    return a + b
end

def fib(n)
    if n <= 1
        return n
    end
    return fib(n - 1) + fib(n - 2)
end

nums = []
for i in range(1, 6)
    nums.append(i * i)
end

print("sum =", add(10, 32))
print("str =", add("Hello, ", "NewPy!"))
print("fib(12) =", fib(12))
print("squares =", nums)
``

## Building the Compiler (MSVC + CMake)

From a Visual Studio x64 Developer Command Prompt (or after calling `vcvars64.bat`):

``powershell
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl
cmake --build build
``

This builds `build\newpyc.exe` and `build\newpy_rt.lib`.

## Usage

``powershell
# Quick-run a single .np file (compiles to temp dir without cluttering source dir)
.\build\newpyc.exe run examples\hello.np

# Project workflow (newpy.toml)
.\build\newpyc.exe new my_app --gui
.\build\newpyc.exe add geom --path ..\geom
.\build\newpyc.exe add utils --git https://github.com/user/utils.git --tag v0.1.0
.\build\newpyc.exe deps --fetch
.\build\newpyc.exe build --release
.\build\newpyc.exe test --parallel
.\build\newpyc.exe install
.\build\newpyc.exe check
.\build\newpyc.exe run -- arg1 arg2
.\build\newpyc.exe run --watch src\main.np
.\build\newpyc.exe test [filter]
.\build\newpyc.exe fmt src\main.np
.\build\newpyc.exe doctor
.\build\newpyc.exe repl
.\build\newpyc.exe clean

# Browse the standard library API
.\build\newpyc.exe doc
.\build\newpyc.exe doc fs

# Compile to native Windows .exe and run immediately
.\build\newpyc.exe examples\type_inference.np -o build\type_inference.exe --run

# Emit LLVM IR (.ll) only
.\build\newpyc.exe examples\hello.np --emit-ll -o build\hello.ll

# Keep the generated .ll alongside the .exe and show the exact clang/MSVC link.exe commands
.\build\newpyc.exe examples\classes.np -o build\classes.exe --keep-ll -v --run

# Null safety (T?), tagged enums, and exhaustive match
.\build\newpyc.exe examples\optionals_and_enums.np -o build\optionals_and_enums.exe --run

# First-class functions, lambdas, closures, map, filter, and sort
.\build\newpyc.exe examples\functions_and_closures.np -o build\functions_and_closures.exe --run

# Garbage collection stats & building with MSVC .pdb debug symbols (-g)
.\build\newpyc.exe examples\memory_and_debug.np -g -o build\memory_and_debug.exe --run

# Cross-target LLVM IR generation (Linux ELF / macOS Mach-O)
.\build\newpyc.exe examples\hello.np --emit-ll --target x86_64-unknown-linux-gnu -g -o build\hello_linux.ll

# Standard library showcase (math, sys, os, path, fs, io, time, random)
.\build\newpyc.exe examples\stdlib_showcase.np -o build\stdlib_showcase.exe --run

# Bytes, binary file I/O, try/catch exceptions, default parameters, and deep equality
.\build\newpyc.exe examples\bytes_and_try.np -o build\bytes_and_try.exe --run

# Structured data formats: json, toml, csv
.\build\newpyc.exe examples\data_formats.np -o build\data_formats.exe --run

# Networking: loopback TCP, UDP, DNS, and HTTP/URL utilities
.\build\newpyc.exe examples\net_and_http.np -o build\net_and_http.exe --run

# C-layout structs, FFI typed buffers, and C callbacks (qsort + kernel32)
.\build\newpyc.exe examples\ffi_structs_and_callbacks.np -o build\ffi_structs_and_callbacks.exe --run

# Regular expressions (std/re)
.\build\newpyc.exe examples\regex_demo.np -o build\regex_demo.exe --run

# Dynamic SQLite3 database (std/db)
.\build\newpyc.exe examples\sqlite_demo.np -o build\sqlite_demo.exe --run

# Build a native Windows DLL (+ import .lib) from NewPy and call it from a host executable
.\build\newpyc.exe examples\dll_plugin.np --shared -o examples\dll_plugin.dll
.\build\newpyc.exe examples\dll_host.np -o examples\dll_host.exe -L examples --run
``

## Running Tests

``powershell
# Run full end-to-end test suite
pwsh -File tests\run_tests.ps1

# Run a filtered subset of tests
pwsh -File tests\run_tests.ps1 -Filter match
``

## Documentation

- [Quickstart & Cookbook](docs/QUICKSTART.md)
- [Language Reference](docs/LANGUAGE.md)
- [GUI Layouts Guide (`VStack`/`HStack` & `VBox`/`HBox`/`GridLayout`)](docs/GUI_LAYOUTS.md)
- [Standard Library Reference](docs/STDLIB.md)
- [Project Roadmap](ROADMAP.md)

## Portable Windows Distribution (Unzip-and-Go)
Build a zero-prerequisite Windows zip (bundled `llvm-mingw` UCRT + `lld` + `libnewpy_rt.a` + `std/` + `install.cmd`/`uninstall.ps1`):

``powershell
pwsh -File scripts\package_portable.ps1 -LlvmMingwDir C:\tools\llvm-mingw
``

Teammates unzip `dist\newpy-<ver>-win64-portable.zip` and double-click `install.cmd` — no Visual Studio Build Tools or LLVM install required. See [`docs/TEAM_ONBOARDING.md`](docs/TEAM_ONBOARDING.md) for the 1-page team quickstart.
