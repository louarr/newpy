# NewPy Roadmap

## Project Overview
**NewPy** (`.np`) is a statically typed, type-inferred programming language with Python-like syntax using `end`-delimited blocks (no colons on block headers, no significant indentation). The compiler (`newpyc`) is written in **C++20**, emits **LLVM 18 IR** targeting `x86_64-pc-windows-msvc`, lowers `.ll` to COFF `.obj` via `clang`, and links native Windows x64 `.exe` executables using **MSVC `link.exe`** + the C runtime (`runtime/newpy_rt.c` -> `newpy_rt.lib`).

---

## Completed Milestones

### Core Compiler
- Indentation-free, colon-free `end`-delimited syntax (`if`/`elif`/`else`, `while`, `for ... in ...`, `def`, `class`, semicolons).
- Union-Find static type inference (`src/types.hpp`, `src/typechecker.cpp`) for locals, globals, empty lists (`[]`), class field defaults, and polymorphic function monomorphization.
- Explicit type annotations (`int`, `float`, `bool`, `str`, `void`, `list[T]`, `dict[K, V]`, `tuple[...]`, classes).
- Classes with fields and methods, `extern def` C/MSVC interop, short-circuiting `and`/`or`/`not`, Pythonic `//`, `%`, `**`, negative indexing, and built-ins (`print`, `len`, `str`, `int`, `float`, `bool`, `abs`, `min`, `max`, `sqrt`, `assert`, `range`).
- MSVC/Windows SDK auto-discovery (`src/toolchain.cpp`).

### Milestone 1: Diagnostics, f-Strings & Dictionaries
- **Rust/Clang-style source diagnostics** (`format_compile_error` in `src/common.hpp`): prints `--> file:line:col`, source line, and tab-aligned `^` caret.
- **f-strings** (`f"..."` / `f'...'`): arbitrary expressions inside `{...}`, nested quotes/dicts/lists/classes, and `{{`/`}}` literal brace escapes.
- **Dictionaries (`dict[K, V]`) & Membership (`in` / `not in`)**: insertion-ordered hash map (`NpDict` in `runtime/newpy_rt.c`), empty `{}` type inference (including `counts[w] += 1`), hashable key enforcement (`int`, `float`, `bool`, `str`), `.keys()`, `.values()`, `.get()`, `.pop()`, `.len()`, `for k in d`, and `in` / `not in` across `dict`, `list`, and `str`.

### Milestone 2: Slicing, String/List Methods & Tuples
- **Pythonic slicing** (`seq[start:stop:step]`, `s[::-1]`) for `str` and `list[T]` with negative indices/steps and zero-step runtime checks.
- **String & list methods**: `str` (`strip`, `upper`, `lower`, `startswith`, `endswith`, `find`, `replace`, `split`, `join`), `list` (`reverse`, `clear`, `copy`, `extend`), and `+` list concatenation.
- **Statically typed tuples & unpacking**: `(a, b)`, `(x,)`, `tuple[T0, T1, ...]`, multiple return values (`return q, r`), constant-checked tuple indexing (`t[0]`, `t[-1]`), recursive value equality (`==`/`!=` and `in`), tuple unpacking in assignments (`a, b = b, a`) and `for` loops, `enumerate()`, `zip()`, and `dict.items()`.

### Milestone 3: Multi-File Modules, File I/O, Dunder Methods & Return Checks
- **Multi-file `import` system** (`src/module_loader.hpp`, `src/module_loader.cpp`): `import mod`, `import pkg.mod as alias`, `from pkg.mod import sym as alias`, qualified type annotations (`ma.Box`), per-module symbol/global isolation, circular-import detection, and multi-file Rust-style diagnostics.
- **CLI args, console input & file I/O**: `args()`, `input([prompt])`, `read_file(path)`, `write_file(path, content)`, `file_exists(path)`, `exit([code])`.
- **Class dunder methods**: custom `__init__`, `__str__` (used by `print`, `str`, f-strings), `__eq__` (used by `==`, `!=`, tuple equality, `in`), and `__add__` (`+`).
- **Definite return-path analysis** (`definitely_returns` in `src/typechecker.cpp`): compile-time error when a non-void function can fall off the end without returning.

### Milestone 4: Null Safety (`T?`) & Sum Types (`enum` + `match`)
- **Optional types (`T?`) & `None`** (`src/types.hpp`, `src/typechecker.cpp`, `src/codegen.cpp`): nullable type annotations `T?`, implicit `T -> T?` lifting across assignments/returns/fields/containers/calls, `is None` / `is not None`, value equality, and formatting.
- **Flow-sensitive narrowing**: automatic unwrapping of `T?` to `T` inside `if x != None` / `if x is not None`, `if x == None ... else ...` / `elif` chains, and after early-return null guards (with invalidation on reassignment).
- **Tagged `enum` (ADTs)**: unit (`Color.Red`) and payload (`Shape.Circle(r)`) variants, cross-module `import`/`from` support, value equality, and `str()` formatting.
- **Exhaustive `match ... end` pattern matching**: `case Enum.Var(x, _)`, `case None`, literal (`int`, `bool`, `str`), variable-binding, and `_` wildcard arms, integrated with `definitely_returns`.

### Milestone 5: First-Class Functions, Lambdas & Closures
- **Function types & lambdas** (`src/types.hpp`, `src/parser.cpp`): `(T0, T1) -> R` type annotations, `fn(...) => expr`, multi-statement `fn(...) ... end`, and `lambda ... => expr` with contextual parameter/return inference.
- **Lexical closures & uniform ABI** (`src/typechecker.cpp`, `src/codegen.cpp`): 16-byte closure pairs `{ fn_ptr, env_ptr }`, capture-by-value environments (including nested closures, narrowed `T?`, and `match` bindings), and trampoline wrappers for named `def`/`extern def` functions.
- **Higher-order utilities**: `map(fn, xs)`, `filter(pred, xs)`, `sort(xs[, key_fn])`, and in-place `xs.sort([key_fn])` backed by stable merge sort (`np_list_sort_default`, `np_list_sort_by_keys` in `runtime/newpy_rt.c`).

### Milestone 6: Memory Management, Debug Info & Cross-Platform Backend
- **Conservative mark-and-sweep GC** (`runtime/newpy_rt.c`): tracks all `np_alloc` heap objects via header doubly-linked list + O(1) pointer hash set, scans registered global pointer roots + registers + C stack, automatically collects above threshold, and exposes `gc_collect()` and `gc_stats()`.
- **LLVM `!dbg` & MSVC `/DEBUG` (`.pdb`)** (`src/codegen.cpp`, `src/toolchain.cpp`, `src/main.cpp`): `-g` / `--debug` emits `!DICompileUnit`, `!DIFile`, `!DISubprogram`, `!DILocation`, `CodeView` / `DWARF` module flags, and MSVC `.pdb` debug symbols.
- **Cross-platform POSIX & Windows backend** (`src/toolchain.cpp`, `CMakeLists.txt`): `--target <triple>` IR & object emission plus Linux/macOS POSIX toolchain support (`clang` + `libnewpy_rt.a`).

---

## Future Ideas
- Generics (`class Box[T]`, `def id[T](x: T) -> T`), traits/interfaces, and async/concurrency primitives.

---

## Build & Test Quick Reference

From a Visual Studio x64 Developer Command Prompt (or after `vcvars64.bat`):

```powershell
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl
cmake --build build
pwsh -File tests\run_tests.ps1
```

Current test status: **79 passed, 0 failed** (`tests/run_tests.ps1`).
