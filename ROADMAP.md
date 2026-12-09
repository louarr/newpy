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

### Milestone 7: DLL Interop, Calling Conventions, FFI Types & Shared Libraries
- **Dual DLL consumption modes** (`src/ast.hpp`, `src/parser.cpp`, `src/typechecker.cpp`, `src/codegen.cpp`): supports both import-library linking (`.lib`/`.a`/bare names via LLVM `dllimport` + linker forwarding) and runtime dynamic loading (`.dll`/`.so`/`.dylib` via cached `LoadLibraryA`/`GetProcAddress` or `dlopen`/`dlsym` in `runtime/newpy_rt.c`).
- **Calling conventions & `extern ... end` blocks**: `"C"`/`"cdecl"`, `"stdcall"`/`"winapi"`, `"fastcall"`, `"vectorcall"`, `"win64"`, and `"sysv64"`, grouped `extern ... end` blocks, and `as <symbol>` aliasing (including first-class extern function values).
- **FFI boundary types & opaque pointers**: `i8`, `u8`, `i16`, `u16`, `i32`, `u32`, `i64`, `u64`, `f32`, `f64`, `bool`, `str`, `ptr` (nullable with `None` and `null_ptr()`), and `void`, with automatic ABI width marshaling (`sext`/`zext`/`trunc`/`fpext`/`fptrunc`).
- **Exporting NewPy DLLs / shared libraries**: `export ["cc"] def ... [as export_name]` with automatic one-time GC/module initialization on first exported call, plus CLI flags `--shared`/`--dll`, `-L`, and `-l`.

### Milestone 8: Built-in Standard Library (`std`) & Native Module Ecosystem
- **Built-in `std` modules** (`std/*.np` + C runtime helpers in `runtime/newpy_rt.c`): `math`, `sys`, `os`, `path`, `fs`, `io`, `time`, and `random`, while preserving backwards-compatible global built-ins.
- **Package & native module resolution** (`src/module_loader.cpp`, `src/main.cpp`): search path precedence (`importer_dir` -> `entry_dir` -> `-I <dir>` -> `NEWPY_PATH` -> `<exe_dir>/std`), package `init.np` / `__init__.np` imports, automatic `-L` forwarding from module directories, local dynamic DLL staging next to executables, and `--emit-stub` binding generation for `--shared` libraries.
- **Entry `def main()` + module initializers fix** (`src/codegen.cpp`): ensures `def main()` runs even when imported modules contain top-level initializers (`PI`, `SEP`, etc.).

### Milestone 9: Exceptions (`try`/`catch`/`raise`), `bytes`, Deep Equality & Default Parameters
- **Exception handling** (`src/parser.cpp`, `src/typechecker.cpp`, `src/codegen.cpp`, `runtime/newpy_rt.c`): `try ... catch [err] ... end` and `raise` backed by `jmp_buf` frames (`_setjmp`/`setjmp` + `returns_twice`), popping frames automatically on `return`/`break`/`continue`, catching both `raise` and runtime errors (`IOError`, `IndexError`, `KeyError`, `ZeroDivisionError`, `ValueError`, `AssertionError`).
- **`bytes` type & binary I/O**: `b"...\xHH"` literals with embedded NUL bytes, `NpBytes` runtime buffer, indexing/mutation/slicing/concatenation/membership/iteration, `bytes(...)`, `bytes_from_hex()`, `.append()`, `.extend()`, `.to_str()`, `.to_hex()`, `.ptr()`, and `fs.read_bytes()` / `fs.write_bytes()`.
- **Practical language ergonomics**: Default parameter values (`def foo(a: int, b: int = 10)` including `__init__` and cross-module defaults), deep `list` & `dict` value equality (`==`/`!=`), UTF-8 `chr()` / `ord()`, and `os.capture()`.

### Milestone 10: Recursive Enums & Structured Data (`std/json`, `std/toml`, `std/csv`)
- **Recursive ADT codegen helpers** (`src/codegen.cpp`): emits runtime `@__np_enum_str_*` and `@__np_enum_eq_*` helpers for each enum, enabling arbitrarily nested recursive sum types (`enum Json`, `enum Toml`).
- **`std/json`**: RFC 8259 recursive-descent parser (`parse`, `load`), Unicode `\uXXXX` + UTF-16 surrogate-pair escapes, compact & pretty `stringify` / `dump`, and `get` / `at` / `as_*` / `get_*` helpers.
- **`std/toml`**: TOML parser (`parse`, `load`) supporting tables `[a.b]`, array-of-tables `[[items]]`, dotted & quoted keys, basic/literal strings, base-prefixed/underscored ints, floats, multi-line arrays, inline tables, `stringify` / `dump`, and dotted `toml.get`.
- **`std/csv`**: RFC 4180 parser (`parse`, `parse_dicts`, `load`) and serializer (`stringify`, `dump`) with configurable delimiters and quote escaping.

### Milestone 11: Networking (`std/net`, `std/http`)
- **`std/net`**: Cross-platform Winsock2 (`ws2_32.lib`) / POSIX BSD sockets providing `TcpStream`, `TcpListener`, `UdpSocket`, and `net.resolve()` DNS lookups, timeouts, `TCP_NODELAY`, `shutdown`, local/peer endpoints, and `NetError` exceptions.
- **`std/http`**: Native HTTP/HTTPS client backed by WinHTTP (`winhttp.lib`) on Windows (zero external OpenSSL dependencies, full TLS) with POSIX HTTP/1.1 fallback: `Response` (`status`, `headers`, `content`, `body`, `ok`, `.text()`, `.header()`, `.json()`), `get`, `post`, `put`, `patch`, `delete`, `head`, `post_bytes`, `post_json`, `get_json`, `url_encode`, `build_query`, and `HttpError` exceptions.
- **CMake `sync_std` target**: Automatically syncs `std/*.np` into `build/std/` on every build.

### Milestone 12: C-Layout FFI Structs, Typed Buffers (`std/ffi`) & Callbacks (`fn_ptr`)
- **C-layout `struct ... end` & fixed arrays (`T[N]`)**: Exact C ABI alignment, padding, cycle checking, `.from_ptr(p)`, `.write_to(p)`, `.copy()`, `==`/`!=`, `str()`, `sizeof()`, `addr_of()`, and `--emit-stub` struct export generation.
- **Win64 / SysV64 C Struct ABI**: By-value integer/float struct passing & returning (`i8`/`i16`/`i32`/`i64` for 1/2/4/8-byte structs; caller-copied `ptr` + `sret` for all other struct sizes) across `extern`, `export def`, first-class extern wrappers, and `fn_ptr` callbacks.
- **`std/ffi` & `fn_ptr()`**: Typed `Buffer` class (`out_ptr`, `out_i32`, `out_i64`, `out_f64`), raw pointer/memory/C-string/`dlopen`/`dlsym` helpers, and C-callable ABI trampoline generation via `fn_ptr(func[, cc])`.

### Milestone 13: Regular Expressions (`std/re`)
- **Zero-dependency bytecode regex engine** (`runtime/newpy_rt.c`): GC-managed `NpRegex` / `NpReMatch` supporting literals, escapes, character classes `[a-z]`/`[^...]`, shorthands (`\d`/`\D`/`\w`/`\W`/`\s`/`\S`), `.`, anchors (`^`/`$`/`\b`/`\B`), greedy & lazy quantifiers (`*`, `+`, `?`, `{m,n}`, `*?`, `+?`, `??`, `{m,n}?`), capturing `(...)` & non-capturing `(?:...)` groups, alternation `|`, flags (`IGNORECASE`, `MULTILINE`, `DOTALL`), and `RegexError` diagnostics.
- **`std/re`**: `compile`, `match_start`, `full_match`, `search`, `find_all`, `sub` (with `\0`–`\9` backreferences), `split`, `escape`, `Match` (`group`, `groups`, `start`, `stop`, `span`), and `Regex`.

### Milestone 14: Dynamic SQLite3 Database (`std/db`)
- **Dynamic SQLite3 loader** (`runtime/newpy_rt.c`): Dynamically loads `sqlite3.dll` (or Windows' built-in `winsqlite3.dll`, or `libsqlite3.so`/`libsqlite3.dylib` on POSIX, or a custom `lib_path`) with zero static SQLite dependency.
- **`std/db`**: `db.open(path, lib_path)`, `Connection` (`execute`, `query`, `query_one`, `begin`, `commit`, `rollback`, `last_insert_id`, `changes`, `is_open`, `close`), parameterized `enum Value` (`Null`, `Int`, `Float`, `Str`, `Bytes`), `Row` (`get`, `at`, `is_null`, `get_int`, `get_float`, `get_str`, `get_bytes`, `as_dict`), and `DbError` exceptions.

### Milestone 15: Everyday Language Ergonomics
- **Raw strings**: `r"..."` and `r'...'` literals (ideal for Windows paths and regexes).
- **Keyword arguments**: Named arguments (`func(a, b=2)`, class/struct constructors, and methods) with default-gap filling and compile-time checks for unknown/duplicate/out-of-order arguments.
- **List & Dict comprehensions**: `[expr for x in iter if cond]` and `{k: v for x in iter if cond}` supporting `range(...)`, `list`, `dict`, `str`, `bytes`, nesting, and tuple unpacking.
- **Compound optional narrowing**: `if a != None and b != None` narrows all checked optional variables in the `if` branch.

### Milestone 16: Practical Desktop Stdlib Pack (`std/datetime`, `std/encoding`, `std/cli`)
- **`std/datetime`**: `DateTime`, `now()`, `utcnow()`, `of(...)`, `from_timestamp(...)`, `parse_iso(...)`, `.iso()`, `.format(...)`, `.add_seconds()`, `.add_days()`, `.diff_seconds()`.
- **`std/encoding`**: RFC 4648 Base64 (`base64_encode`, `base64_decode`, `base64_encode_str`, `base64_decode_str`), FIPS 180-4 SHA-256 (`sha256_bytes`, `sha256_hex`, `sha256_str`), RFC 2104 HMAC-SHA256 (`hmac_sha256_bytes`, `hmac_sha256_hex`), and OS-entropy `uuid4()`.
- **`std/cli`**: Pure-NewPy `CliParser` / `CliResult` supporting `--flag`, `-f`, `--opt=val`, `--opt val`, `-o val`, `--` end-of-options, defaults, `.usage()`, and `CliError`.

### Milestone 17: Concurrency (`std/thread`)
- **Thread-safe GC & runtime**: Mutex-protected GC heap allocation (`CRITICAL_SECTION` / `pthread_mutex_t`) with deferred auto-collection while worker threads are active.
- **`std/thread`**: OS threads (`spawn(fn_ptr(worker), arg)`, `Thread.join()`, `current_id()`, `cpu_count()`, `sleep_ms()`), `Mutex`, and unbounded thread-safe `IntChannel` / `StrChannel` (`send`, `recv`, `len`, `close`, `is_closed`, `free`, `ChannelError`).

### Milestone 18: Native Desktop GUI (`std/webview`, `std/ui`) & Multiline Strings
- **Zero-dependency Edge WebView2 runtime** (`runtime/newpy_webview.c`): Minimal COM ABI bindings that dynamically load `WebView2Loader.dll` or Windows' pre-installed `EmbeddedBrowserWebView.dll` with zero external SDK or DLL bundling.
- **`std/webview`**: `Window` (`set_title`, `set_size`, `set_html`, `navigate`, `eval_js`, `bind(name, fn_ptr(handler))`, `close`, `run`), `is_available()`, and native OS dialogs (`alert`, `confirm`, `open_file_dialog`, `save_file_dialog`).
- **`std/ui`**: Pure-NewPy desktop widget layer (`heading`, `label`, `button`, `input`, `textarea`, `checkbox`, `select`, `slider`, `progress`, `badge`, `divider`, `card`, `row`/`col`, collapsible `TreeView`, sortable `Table`).
- **Multiline strings**: Triple-quoted `"""..."""`, `'''...'''`, raw `r"""..."""`, and f-string `f"""..."""`.

### Milestone 19: VS Code Extension & LSP (`editors/vscode/` + `newpyc --check --json`)
- **`newpyc --check --json`**: Fast typecheck-only mode emitting machine-readable JSON diagnostics without LLVM/linker overhead.
- **Zero-dependency VS Code extension** (`editors/vscode/`): TextMate grammar, language configuration, live diagnostics on open/save, hover signatures, completions, go-to-definition, "NewPy: Run Current File" command, plus standalone stdio LSP server (`lsp/server.js`).

### Milestone 20: Project & Test Tooling (`newpy.toml` + `newpyc init / build / run / test`)
- **`newpyc init [name]`**: Scaffolds `newpy.toml`, `src/main.np`, and `tests/basic_test.np`.
- **`newpyc build` / `newpyc run` / `newpyc test`**: Reads `newpy.toml`, compiles to `target/<name>.exe`, and discovers/runs `tests/*_test.np` with pass/fail summary.

### Milestone 21: Generics (`def id[T]`, `class Box[T]`, `enum Result[T, E]`)
- **Monomorphized generics**: Explicit `[T, U, ...]` type parameter lists on functions, classes, and enums with constructor type inference (`Box(10)`) and concrete type annotations (`Box[int]`, `Pair[str, int]`).

### Milestone 22: Pure Native Win32 GUI (`std/gui`)
- **Zero-WebView2 Win32 GUI** (`runtime/newpy_gui.c`, `runtime/newpy_htmllite.c`, `runtime/newpy_canvas.c`, `std/gui.np`):
  - **Controls & Chrome**: ComCtl32 v6 visual-styles manifest, Per-Monitor HiDPI v2, `Window`, `label`, `button`, `input`, `textarea`, `select`, `checkbox`, `slider`, `progress`, ListView `table`, `treeview`, native `Menu` bar, `Toolbar`, `StatusBar`, `ImageList`, Windows stock/file icons, and OS dialogs.
  - **Containers & Docking**: `Panel`, `GroupBox`, draggable `Splitter`, `Tabs` (`WC_TABCONTROLW`), `DockHost` (Left/Right/Top/Bottom/Center panes, draggable resize grips, tear-off floating tool windows, drag-and-drop translucent docking guides), and Visual Studio-style `PropertyGrid`.
  - **Rich & Custom Rendering**: `HtmlLite` (native GDI + GDI+ subset HTML renderer with inline CSS, tables, lists, links, and local PNG/JPG/BMP/GIF images), `Canvas` (anti-aliased GDI+ 2D graphics with affine transform stack, shapes, curves, fonts, and mouse/wheel/key events), plus `register_class`, `create_control`, `SendMessage`/`PostMessage`, `WM_COMMAND`/`WM_NOTIFY` routing, and `SetWindowSubclass`.

### Milestone 23: Language Polish
- **Ternary expressions**: `a if cond else b` with short-circuit evaluation and optional lifting.
- **Null-coalescing (`??`)**: `opt ?? fallback` with short-circuit evaluation.
- **Short-circuit optional narrowing inside `and`**: `if s != None and len(s.strip()) > 0` narrows `s` on the RHS of `and`.
- **Sequence built-ins**: `sum(xs)`, `any(xs)`, `all(xs)`, `reversed(xs)`, `enumerate(xs)`, and `zip(a, b)`.

### Milestone 24: Subprocess Execution (`std/subprocess`)
- **Native Win32 `CreateProcessW` + concurrent pipe capture** (`runtime/newpy_subprocess.c`, `std/subprocess.np`): `subprocess.run(args, cwd, input_text)` -> `CompletedProcess(returncode, stdout, stderr)`, `subprocess.shell(...)`, and background `subprocess.Popen` (`pid`, `poll`, `wait`, `kill`).

### Milestone 25: HTML/XML Parser & CSS Selectors (`std/soup`)
- **BeautifulSoup4-style DOM & CSS engine** (`std/soup.np`): `soup.parse(html)`, `Element` (`tag`, `attrs`, `children`, `attr`, `has_class`, `text`, `find`, `find_all`, `find_by_id`, `find_by_class`, `select`, `select_one` supporting `tag`, `#id`, `.class`, `[attr=val]`, `A B`, `A > B`, `A, B`).

### Milestone 26: Dynamic CPython Bridge (`std/py`)
- **Zero-static-dependency CPython loader** (`runtime/newpy_py.c`, `std/py.np`): Dynamically loads installed `python3xx.dll` / `libpython3.so` using Stable ABI exports (`py.is_available`, `py.init`, `py.exec`, `py.eval`, `py.import_module`, `PyObj` attribute access, calls, conversions, and `PyError` exception forwarding).

### Milestone 27–28: Code Editor, ZIP, TUI, PDF & GUI Subsystem
- **`std/scintilla` & `std/gui` polish**: Native code editor / Scintilla control, tabbed `DockHost` groups, `HtmlLite` & `Canvas` export polish, and `--windows` / `/SUBSYSTEM:WINDOWS` GUI executables.
- **`std/zip`, `std/tui`, `std/pdf`**: Zero-dependency native PKZIP + DEFLATE (`std/zip`), diff-rendered terminal UI (`std/tui`), and dynamic PDFium wrapper (`std/pdf`).

### Milestone 29: `defer`, `with`, `trait`, `set[T]` & Cross-Module Generics
- **Deterministic resource management & traits**: `defer`, `with` context managers, `trait` bounds, `set[T]` collection type, `for k, v in dict`, and cross-module generic class imports (`from mod import GenericClass`).

### Milestone 30: Developer Experience, Diagnostics & Stdlib Polish (Phases 1–4)
- **CLI & Project Workflow (`src/main.cpp`)**: `newpyc fmt [paths...] [--check]`, `newpyc repl`, `newpyc doc [module] [--markdown]`, `newpyc clean`, `newpyc -e "<code>"`, `newpyc run <file.np>` (temp-dir output), safe `newpyc init`, portable `-O0` `newpyc test [filter] [--fail-fast]`, and richer `newpy.toml` (`include_dirs`, `link_dirs`, `link_libs`, `flags`, `debug`, `[dependencies]`).
- **Diagnostics (`src/common.hpp`, `src/parser.cpp`, `src/typechecker.cpp`)**: Multi-error collection in parser & typechecker (CLI + `--check --json`), `(did you mean '...'?)` typo suggestions for variables/fields/methods, and `--warn` / `--deny-warnings` unused-local diagnostics.
- **Language & Stdlib Polish (`std/fs.np`, `std/thread.np`, `std/err.np`, `runtime/newpy_rt.c`)**: `match` guards (`case x if cond`), f-string format specifiers (`f"{pi:.2f}"`, `f"{n:04x}"`, `f"{name:>5}"`), explicit generic call syntax (`Channel[str]()`), `fs.walk`/`walk_files`/`glob`/`remove_all`/`temp_dir`/`temp_file`/`must_*`, generic `thread.Channel[T]` + closure-friendly `thread.spawn_fn`, structured `std/err`, Windows installer (`scripts/install.ps1`), and GitHub Actions CI (`.github/workflows/ci.yml`).

### Milestone 31: Bitwise Operators, `std/image`, Native DAP/LSP & Mini-IDE Polish
- **Language & CLI (`src/`)**: Native bitwise operators (`&`, `|`, `^`, `~`, `<<`, `>>`), `match` OR-patterns (`case 1 | 2 | 3`, `case Color.Red | Color.Yellow`) integer range patterns (`case 90..=100`, `case 0..10`, `case -10..=-1`), `match` as an expression (`case pat => value`), `if let` / `while let` optional unwrapping sugar, optional target folder argument on `newpyc build / run / clean / test [folder]`, Windows `GetModuleFileNameA` self-executable resolution, and modular codegen split (`codegen.cpp`, `codegen_stmt.cpp`, `codegen_expr.cpp`, `codegen_builtins.cpp`).
- **Runtime & Thread Safety (`runtime/`)**: Cooperative multi-threaded GC stack registration & thread-local exception/trace state, plus modular runtime split (`newpy_rt.c`, `newpy_net.c`, `newpy_re.c`, `newpy_db.c`, `newpy_crypto.c`, `newpy_image.c`).
- **Native Image Library (`std/image`, `runtime/newpy_image.c`)**: Pillow-inspired 32-bit RGBA engine with SIMD-accelerated Windows WIC I/O (PNG, JPEG, BMP, GIF, TIFF, ICO, WebP), in-memory `from_bytes`/`to_bytes`, `resize` (`NEAREST`/`BILINEAR`/`BICUBIC`), `thumbnail`, `crop`, `rotate`/`rotate_90`, `flip_h`/`flip_v`, alpha-blended `paste`, filters (`grayscale`, `invert`, `brightness`, `contrast`, `blur`, `sharpen`), 2D primitives + GDI `draw_text`, and `to_hbitmap()` GUI bridge.
- **Native LSP & DAP (`src/lsp.cpp`, `src/dap.cpp`, `editors/vscode/`)**: Unified VS Code extension on native `newpyc lsp`, plus native Win32 DAP debugger with CodeView local/global/class/list/dict inspection, debuggee stdout/stderr streaming, and dotted/indexed `evaluate`.
- **Mini-IDE (`mini_ide/`)**: Full Windows 11 chrome theming across all 5 palettes (`dark`, `light`, `monokai`, `dracula`, `nord`) with DWM dark title bar, themed top menu bar + owner-drawn dropdown menus, 16×16 procedural ARGB action icons on menus & toolbar, custom slim editor scrollbars, themed table headers & gridlines, 4-part live status bar, context menus, Find in Files (`Ctrl+Shift+H`), Quick Open (`Ctrl+P`), Go to Line (`Ctrl+G`), Go to Symbol (`Ctrl+Shift+O`), built-in Image Preview tabs, Call Hierarchy (`Shift+Alt+H`), Welcome Page, `Input.on_submit`/`on_key`, and an integrated `Terminal` pane (`Ctrl+\``) with live streaming output, persistent `cd`/`cls`, persistent Up/Down command history, automatic workspace `cwd` sync, and Run Active File in Terminal.

---

## Build & Test Quick Reference

From a Visual Studio x64 Developer Command Prompt (or after `vcvars64.bat`):

```powershell
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl
cmake --build build
pwsh -File tests\run_tests.ps1
```

Run the full end-to-end suite with `pwsh -File tests\run_tests.ps1` (supports `-Filter <pattern>`).

---

## Recent Milestones (M32–M89)

| Milestone | Target Version | Focus | Status |
| :--- | :--- | :--- | :--- |
| **M32** | `newpyc 0.8.1` / `vscode 0.3.2` | Sync & Quick Wins (VS Code grammar, `-Filter` test runner, docs sync) | `[x]` Completed |
| **M33** | `newpyc 0.8.2` | Compiler & Runtime Modularization (`typechecker*.cpp`, `newpy_gui_*.c`, `newpy_codeedit_lex.c`) | `[x]` Completed |
| **M34** | `mini_ide 0.4.1` | `mini_ide` Architecture Refactor (`main.np` split) & Headless Unit Tests | `[x]` Completed |
| **M35** | `newpyc 0.9.0` | Language Ergonomics (Optional chaining `?.`, unreachable-arm warnings, LSP codeAction/rename) | `[x]` Completed |
| **M36** | `mini_ide 0.5.0` | `mini_ide` Daily-Driver Upgrades (Git branch/badges, LSP Rename `F2` & Quick Fix `Ctrl+.`) | `[x]` Completed |
| **M37** | `newpyc 0.10.0` | Stability, Stress Suite (`test_stress_0_10.np`) & Release Hardening | `[x]` Completed |
| **M38** | `mini_ide 0.6.0` | Git Actions (Diff, Stage/Unstage, Commit) & Terminal/Output Error Link Jump (`F8`) | `[x]` Completed |
| **M39** | `newpyc 0.11.0` | `match` Tuple Destructuring, `const` Bindings & VS Code Rename/CodeAction Parity | `[x]` Completed |
| **M40** | `mini_ide 0.6.1` | Debugger Watch Panel & Split-Editor View | `[x]` Completed |
| **M41** | `newpyc 0.12.0` | Compiler Diagnostics (Unused-import warnings + LSP quick fix), `--time` profiling & Incremental build polish | `[x]` Completed |
| **M42** | `newpyc 0.13.0` | `Result[T, E]` in `std/err`, Postfix `?` Propagation (`T?` & Result-like enums with `defer`) & Contextual `type Name[T] = Target` Aliases | `[x]` Completed |
| **M43** | `newpyc 0.14.0` | Contextual `impl` Blocks (`struct`/`enum`/generic `enum`), `Result[T, E]` Methods (`is_ok`/`is_err`/`unwrap`/`unwrap_or`), Direct `Result[T, E].Ok(...)` Construction & `if let`/`while let` Enum Patterns | `[x]` Completed |
| **M44** | `newpyc 0.14.1` / `vscode 0.4.0` | LSP Parity (`struct`/`enum`/`trait`/`type`/`const`/`impl` symbols & member completions), `workspace/symbol` (`Ctrl+T`) & VS Code Grammar/Indent Updates | `[x]` Completed |
| **M45** | `newpyc 0.15.0` / `mini_ide 0.7.0` | `Result` `.expect()`/`.unwrap_err()`/`.map()`, `fs.try_*` & `json.try_parse`, `impl` `__str__`/`__eq__` Parity & Mini-IDE Workspace Symbols (`Ctrl+Shift+T`) + Check Workspace Problems (`Ctrl+Shift+M`) | `[x]` Completed |
| **M46** | `newpyc 0.15.1` | Dynamic `std/gui` Layout Managers (`VBox`, `HBox`, `GridLayout`, `LayoutRect`, Spacers, Nesting & Cell Spans) + Demo (`examples/layout_managers_demo.np`) | `[x]` Completed |
| **M47** | `newpyc 0.15.2` | Live `Window.on_resize` + `set_vbox`/`set_hbox`/`set_grid` Auto-Reflow, Zero-Warning GCC Build & Expanded Linux CI (`examples/*.np` + `mini_ide/tests/*`) | `[x]` Completed |
| **M48** | `newpyc 0.16.0` | AST-Backed LSP (`Lexer`+`Parser` in `src/lsp.cpp` with Graceful Fallback, Exact Method Kinds, Canonical Signatures & Type-Alias Member Completion) | `[x]` Completed |
| **M49** | `mini_ide 0.7.1` | Mini-IDE Dialogs Refactor (`mini_ide/src/dialogs.np` + Migrated 6 Modal Dialogs to `std/gui` `VBox`/`HBox` Layouts & Headless Dialog Layout Unit Tests) | `[x]` Completed |
| **M50** | `newpyc 0.16.1` | `std/gui` Layout Polish (`justify`: `start`/`center`/`end`/`space-between`/`space-around`/`space-evenly`, Min/Max Flex Clamping & Redistribution, Margins, `align_items`, Grid Cell Alignment & Collapsible `set_visible`) | `[x]` Completed |
| **M51** | `newpyc 0.16.2` | Usability Quick Wins (Fix `docs/QUICKSTART.md` snippets, upgrade `newpyc doc` for `impl`/enum variants/`const`/`type` & regenerate `docs/STDLIB.md`, fix `newpyc fmt` for `impl`/`trait`/`=>`, auto-print bare expressions in `newpyc repl`) | `[x]` Completed |
| **M52** | `newpyc 0.17.0` / `mini_ide 0.8.0` / `vscode 0.4.1` | LSP Daily-Driver Polish (`textDocument/references`, `textDocument/formatting`, toggleable `textDocument/inlayHint` in `src/lsp.cpp` + Mini-IDE & VS Code wiring) | `[x]` Completed |
| **M53** | `newpyc 0.18.0` | Language & Stdlib Ergonomics (64-slot closure-backed `std/gui` callbacks, `Result` `map_err`/`and_then`/`or_else`/`ok`/`err`/`unwrap_or_else`, `try_*` stdlib coverage, and `str`/`list`/`dict` helpers) | `[x]` Completed |
| **M54** | `newpyc 0.19.0` | Line-Accurate Runtime Tracebacks (`np_trace_set_line` + `<module>` frame on `-O0`/`-g`/`--trace-lines`, zero per-line overhead in `-O2`/`-O3`, and `--no-trace` release flag) | `[x]` Completed |
| **M55** | `newpyc 0.20.0` | Developer Experience CLI (`newpyc doctor`, `newpyc check [file\|folder]`, `newpyc run --watch <file.np>`) & Docs Sync | `[x]` Completed |
| **M56** | `newpyc 0.20.1` / `mini_ide 0.8.1` | Live Inline Inlay Hint Pills in `CodeEditor` (`runtime/newpy_codeedit.c` + `std/gui.np` + Mini-IDE `show_inlay_hints` wiring) & Modern `VBox`/`button_fn` `QUICKSTART.md` | `[x]` Completed |
| **M57** | `newpyc 0.20.3` / `mini_ide 0.8.2` / `vscode 0.4.2` | Compiler & Runtime Hardening (Fix indirect-call `used_vars`, suppress stdlib `--warn` noise, exact unused-local locations, `NP_NORETURN` + zero GCC `-Werror` warnings, `newpy.toml` `[dependencies]` append fix, VS Code `image` module) | `[x]` Completed |
| **M58** | `newpyc 0.21.0` | Unlimited C-Dispatched `std/gui` Closure Callbacks (chunked 4K token pool replacing 64-slot trampolines + `on_close_fn` return fix) & Scope-Aware LSP (`rename`/`references`, `prepareRename`, `didClose`) | `[x]` Completed |
| **M59** | `newpyc 0.22.0` | Method-Level Generics (`GenericOrigin` tracking + `bind_type_params_from_actual`) & Polymorphic `Result[T, E]` Combinators (`map[U]`, `map_err[F]`, `and_then[U]`, `or_else[F]`) | `[x]` Completed |
| **M60** | `newpyc 0.23.0` / `mini_ide 0.8.3` / `vscode 0.5.0` | Ecosystem & Usability Polish (Explicit method type args `obj.m[T]()`, `std/gui` owner-recycled closure pools + cancelable `on_close_confirm_fn` + unlimited resize + `on_drop_files_fn`, `newpyc doc` class/struct fields + `docs/LANGUAGE.md` + Help Viewer refresh, expanded `try_*` stdlib coverage, VS Code Outline/CallHierarchy/`prepareRename`/`didClose` & Mini-IDE `didClose`/`prepareRename`, C11 string hardening) | `[x]` Completed |
| **M61** | `newpyc 0.24.0` | Automatic Native Handle Finalizers (`NpAllocHeader` finalizer hooks in `runtime/newpy_rt.c`, `sys.gc_finalized_count()`, automatic GC/exit cleanup & safe double-close for `std/image`, `std/db`, `std/net`, `std/pdf`, and `std/zip`) | `[x]` Completed |
| **M62** | `newpyc 0.25.0` / `vscode 0.6.0` | Everyday Language & LSP Polish (Short-circuit `or`-chain optional narrowing `x == None or x.foo()`, `Result.inspect()`/`inspect_err()`, scope-aware LSP `textDocument/documentHighlight` & `textDocument/foldingRange` + VS Code wiring) | `[x]` Completed |
| **M63** | `newpyc 0.26.0` | Project & Dependency CLI (`newpyc new <name> [--cli\|--gui\|--lib]`, `newpyc add`/`remove`/`deps`, `newpyc install [--dir]`, `build --release` with `--no-trace`, `kind = "lib"` shared builds, and `test --list`) | `[x]` Completed |
| **M64** | `mini_ide 0.9.0` | Mini-IDE Modularization & M60–M63 Dogfooding (Extracted `outline.np` with `impl`/`type`/`const` symbols, `tabs.np`, `project_wizard.np`, template-based New Project wizard dialog via `newpyc new` + `button_fn`, adopted `on_close_confirm_fn`, `on_drop_files_fn`, `or`-chain narrowing, and headless `m64_modules_test.np`) | `[x]` Completed |
| **M65** | `newpyc 0.27.0` | Git Dependencies & Parallel Test Runner (`newpyc add <name> --git <url> [--tag <ref>]`, `.newpy/deps/` cache + `deps --fetch`, `clean --all`, and multi-threaded `newpyc test --parallel` / `-j N`) | `[x]` Completed |
| **M65.1** | `newpyc 0.27.1` | Runtime, CLI & LSP Hardening (Deferred GC finalizers fixing POSIX self-deadlock + locked shutdown/counter, WinHTTP C4996 cleanup, quote-aware TOML inline-table parser, git dep checkout/error/name hardening + Windows `PATH` lookup, isolated/captured `test --parallel`, and LSP `foldingRange` `trait`/multiline-string fix) | `[x]` Completed |
| **M66** | `newpyc 0.28.0` | Stdlib Usability Polish (`impl Json` & `impl Toml` ergonomic methods, `with` context managers via `thread.Mutex.guard()`/`with_lock()`, `tui.session()`, `py.PyObj.__exit__`, `ffi.Buffer.as_bytes()`, `Color.__str__`/`__eq__`, `DateTime.__eq__`, and uniform `Result` `try_*` coverage across `net`, `image`, `pdf`, `datetime`, `encoding`, and `py`) | `[x]` Completed |
| **M67** | `newpyc 0.29.0` | Closure Callbacks & CPython GC Finalization (`py.PyObj` automatic GC finalizers + `to_list`/`to_str_list`/`keys`/`to_dict`, closure-backed `webview.Window.bind_fn`/`bind_void_fn`, `ui.App.button_fn`/`slider_fn`, and `scintilla.ScintillaEditor.on_change_fn`/`on_cursor_fn`/`on_gutter_click_fn`) | `[x]` Completed |
| **M68** | `newpyc 0.30.0` | Everyday Stdlib Ergonomics (`path.abspath`/`split_ext`/`with_ext`/`expand_user`/`relpath`, `os.getenv_or`/`temp_dir`, `math.lerp`/`gcd`/`lcm`, `csv.stringify_dicts`/`dump_dicts`, `cli.CliResult.try_get_int`/`try_get_float`, `random.sample`/`rand_hex`, `re.sub_fn` + `Match.__str__`, `http.try_download` + `Url.__str__`, and `soup.parse_file`/`try_parse` + `Element.__str__`) | `[x]` Completed |
| **M69** | `newpyc 0.31.0` / `mini_ide 0.9.1` / `vscode 0.7.0` | DAP Daily-Driver Upgrade & VS Code `F5` Debugging (Auto-compile `.np` on `launch`, JSON `args` array, `stopOnEntry`, expandable `variablesReference` trees for classes/lists/dicts in `variables` & `evaluate`, VS Code `"newpy"` debugger integration, and Mini-IDE expandable variable drill-down + `Stop on Entry` toggle) | `[x]` Completed |
| **M70** | `newpyc 0.32.0` | Async DAP Control & Smart Breakpoints (Non-blocking stdin queue for `pause` / `DebugBreakProcess` / live `setBreakpoints` / `terminate` while running, conditional & hit-count breakpoints, DAP logpoints, and `setExceptionBreakpoints` break-on-`raise` via `np_throw`/`np_throwf`) | `[x]` Completed |
| **M71** | `newpyc 0.33.0` | `std/tui` Hardening & Usability Polish (GC-finalized `TuiBuf` + `Screen.close()`/`__exit__`, `Screen.table()` scrolling, `Rect.centered()`/`pad()`/`__str__`/`__eq__`, `Event.__str__`, `Screen.wrap_text()`/`modal()`, UTF-8 `edit_line()`, `session(mouse_mode=2)`, Windows `GetTickCount64()`, and POSIX UTF-8 + full nav/F-key/hover parity) | `[x]` Completed |
| **M72** | `newpyc 0.34.0` | `std/tui` Flex Layouts, Hit-Testing, Themes & `run_app` (`Rect.split_cols()`/`split_rows()` with `-k` flex weights, `tabs_hit`/`list_hit`/`table_hit`, custom `col_widths` in `Screen.table()`, auto-tailing `Screen.log_view()`, `Style`/`put_styled`/`Theme` presets `theme_dark`/`theme_light`/`theme_nord`, and `tui.run_app()` event-loop helper) | `[x]` Completed |
| **M73** | `newpyc 0.35.0` | `std/webview` Hardening & Ergonomics (COM `QueryInterface` `AddRef` fix, GC-finalized `NpWebViewWindow` + binding/pending cleanup, persistent/deduped post-ready bindings, control-char JS escaping, `center()`/`set_min_size()`/`set_dark_titlebar()`/`set_fullscreen()`/`load_file()`/`init_js()`, `window.newpy` event bus + `emit()`/`emit_json()`, `bind_json_fn()`, cancelable `on_close_fn()`, window-owned dialogs, and `try_new()`) | `[x]` Completed |
| **M74** | `newpyc 0.36.0` | Core Stdlib Ergonomics Polish (`math` stats/tolerances/combinatorics `is_finite`/`is_close`/`sign`/`remap`/`factorial`/`comb`/`mean`/`median`/`stdev`, `time` `Deadline`/`after_ms`/`measure_ms`/`format_duration`/`Stopwatch.lap_ms`/`__str__`, `path` `split`/`parent`/`to_posix`/`with_name`/`parts`/`common_prefix`, `datetime` `add_minutes`/`add_hours`/`date_str`/`time_str`/`weekday_name`/`is_weekend`/`compare`/`is_before`/`is_after`/`to_utc`/`to_local`/`is_leap_year`/`days_in_month`, `os` `has_env`/`require_env`/`getenv_int`/`getenv_bool`/`is_*`/`try_capture`, and `sys` `VERSION`/`version`/`is_*`/`prog_name`/`cli_args`/`gc_live_objects`/`gc_live_bytes`) | `[x]` Completed |
| **M75** | `newpyc 0.37.0` | Batch A Stdlib Polish (`io` `read_lines`/`prompt_default`/`prompt_int`/`prompt_float`/`confirm`/`is_tty`, `random` `randrange`/`gauss`/`choices`/`weighted_choice`/`rand_bytes`/`rand_str`, `encoding` `hex_decode`/`base64url_*`/`sha256_file`/`hmac_sha256_str`/`constant_time_eq`, `zip` `with` `__exit__` on `ZipWriter`/`ZipReader` + `ZipInfo.__str__`/`extract`/`try_read_*`/`try_create`/`try_zip_dir`/`try_unzip`, and `subprocess` `CompletedProcess.lines`/`__str__`/`shell_output`/`which`/`Popen.read_all`/`try_shell`/`try_check_output`) | `[x]` Completed |
| **M76** | `newpyc 0.38.0` | Batch B Stdlib Polish (`thread` `WaitGroup`, `Shared[T]`, `Channel.drain`, `spawn_all`, `join_all`; `ffi` `Library` RAII `with` wrapper + `open_library`/`try_open_library`/`try_dlopen`/`try_dlsym` and `Buffer.zero`/`slice`/`copy_from`/`__str__`; `pdf` `with` `__exit__` on `Document`/`Page`, `__str__` on `Bookmark`/`TextRect`/`SearchMatch`/`Page`/`Document`, and `Document.title`/`author`/`page_texts`) | `[x]` Completed |
| **M77** | `newpyc 0.39.0` | Batch C Stdlib Polish (`ui` closure callbacks `input_fn`/`checkbox_fn`/`select_fn`/`table_fn`/`treeview_fn`, `set_theme("dark"\|"light")`, `toast()`, M73 `webview` window/dialog passthroughs, `TreeNode.__str__`, and `try_app()`; `scintilla` `try_create()`, `length`/`get_line`/`find_text`, `is_read_only`/`is_modified`/`set_save_point`/`clear_undo_buffer`, `set_line_numbers`/`set_whitespace_visible`/`set_eol_visible`, `zoom`/`goto_pos`/`cursor_pos`, `selection_range`/`set_selection`/`selected_text`/`replace_selection`, and `__str__`) — completing the 32-module 8.5+ usability sweep | `[x]` Completed |
| **M78** | `newpyc 0.40.0` | Qualified Generic Instantiation & Generic `__init__` Params (Module-qualified generic class instantiation with explicit `mod.Class[T](...)` or inferred `mod.Class(...)` type args, qualified generic function explicit type args `mod.fn[T](...)`, and binding class type parameters `T` when resolving generic class `__init__` parameter annotations and defaults — dogfooded in `std/thread.Shared[T].__init__(self, initial: T)`) | `[x]` Completed |
| **M79** | `newpyc 0.41.0` | Operator & Indexing Dunders (`__sub__`, `__mul__`, `__truediv__`, `__floordiv__`, `__mod__`, unary `__neg__`, comparison `__lt__`/`__le__`/`__gt__`/`__ge__`, and `__getitem__`/`__setitem__` including augmented `obj[i] += val` — dogfooded with `<`/`<=`/`>`/`>=` on `std/datetime.DateTime`) | `[x]` Completed |
| **M80** | `newpyc 0.42.0` | `std/ndarray` — NumPy-style N-D Numeric Arrays (`runtime/newpy_ndarray.c` + `std/ndarray.np`: GC-finalized zero-copy `reshape`/`transpose`/`row`/`slice` views, `f64`/`f32`/`u8` dtypes, broadcasting + M79 operator/index dunders, ufuncs, global & axis reductions, `dot`/`matmul`/`det`/`solve`/`inv` with optional dynamic OpenBLAS acceleration, plus `examples/ndarray_demo.np` & `examples/ndarray_linear_regression.np`) | `[x]` Completed |
| **M82** | `newpyc 0.43.0` | `std/com` — Windows `IDispatch` / `IEnumVARIANT` COM Automation (`runtime/newpy_com.c` + `std/com.np`: GC-finalized `ComObject` with `with` `__exit__`, `ComVal` enum, `create`/`get_object`/`try_create`/`try_get_object`, `get`/`get_*`/`set`/`call`/`call_obj`/`items`, `wmi_query`, `ole32.lib`/`oleaut32.lib` linking, POSIX stubs, plus `examples/com_office_wmi_demo.np`) | `[x]` Completed |
| **M83** | `newpyc 0.44.0` | `std/com` Usability Polish (`impl ComVal` methods + `__str__`, short arg builders `b`/`i`/`f`/`s`/`o`, typed setters `set_str`/`set_int`/`set_float`/`set_bool`/`set_obj`, dotted `get_path`/`obj_path` with intermediate handle cleanup, `try_get`/`try_call`, `get_active`/`try_get_active`, bulk 2D `SAFEARRAY` `get_grid`/`set_grid`, and one-liner `wmi_rows`) | `[x]` Completed |
| **M84** | `newpyc 0.46.2` | Self-Contained Portable Windows Toolchain (`src/toolchain.cpp` auto-detects bundled `<exe_dir>\toolchain\` MinGW-UCRT + `clang`/`llc` + `ld.lld` + `libnewpy_rt.a` with zero MSVC/LLVM prerequisites and seamless MSVC fallback, `newpyc doctor` portable status, `scripts/package_portable.ps1` with clean-PATH smoke test, `install.cmd`, upgraded `install.ps1`, and `uninstall.ps1`; plus `-Os`/`-Oz` size optimization with `/OPT:REF /OPT:ICF` and `--gc-sections -s` dead-stripping, MSVC `/Gy` on `newpy_rt`, auto-bundled `mini_ide.exe` + `SHA256SUMS.txt`, and `docs/TEAM_ONBOARDING.md`) | `[x]` Completed |
| **M85** | `newpyc 0.47.0` | Multi-Index & Reverse Operator Dunders (`obj[r, c]`, `obj[r, c] = v`, `obj[r, c] += v` via tuple-key `__getitem__`/`__setitem__` or 2D `__getitem2__`/`__setitem2__`; reverse operators `__radd__`/`__rsub__`/`__rmul__`/`__rtruediv__`/`__rfloordiv__`/`__rmod__`; dogfooded in `std/ndarray` with `A[r, c]`, `2.0 * a`, `seed`, `allclose`, `hstack`, `vstack`, `try_solve`, `try_inv`, and updated `examples/ndarray_linear_regression.np`), plus automated tag-driven GitHub Releases (`.github/workflows/release.yml` + `scripts/package_linux.sh` building Win64 portable zip, Linux tarball, VS Code `.vsix`, and combined `SHA256SUMS.txt`) | `[x]` Completed |
| **M86** | `newpyc 0.48.0` | External Library Interop (`std/ffi.Handle` GC-finalized + `with` RAII native resource wrapper with `managed_alloc`/`handle`/`free_fn_ptr`/`release`/`close`, plus `newpy.toml` `[native]` section for platform-scoped `libs`/`lib_dirs`/`dlls` auto-linking and automatic runtime DLL/SO staging into `target/`, `target/tests/`, and `install`) | `[x]` Completed |
| **M87** | `mini_ide 0.10.0` | Mini-IDE Plugin System (Phase 1: `mini_ide/src/plugins.np` declarative `plugin.toml` discovery, oneshot JSON stdin/stdout protocol with timeout, Plugins menu + searchable Command Picker, `HtmlLite` plugin report viewer, `on_save` glob hooks, 2 built-in NewPy plugins `todo_scanner` + `text_tools`, and `plugins_test.np`) | `[x]` Completed |
| **M88** | `mini_ide 0.11.0` | Mini-IDE Plugin System (Phase 2: persistent NDJSON `mode = "daemon"` plugins with lazy start & auto-restart, `set_diagnostics` action populating Problems panel + editor squiggles, interactive **Plugins → Manage Plugins...** dialog with persistent `disabled_plugins` in `config.np`, and built-in `style_linter` daemon plugin) | `[x]` Completed |
| **M89** | `newpyc 0.48.1–0.48.28` | Stdlib Production Hardening & Feature Wave (`runtime/newpy_tls.c` + `std/net`: zero-dep dynamic Schannel/OpenSSL `TlsStream` with `tls_upgrade`/`tls_connect`/`try_tls_*`, `BufferedStream`, `Poller`, non-blocking/try I/O, reverse DNS & IP helpers; `std/http`: reusable `Client` sessions with proxy/redirect/TLS/retry/multipart `FormFile` + built-in `Server`/`Route`/`ServerRequest`/`ServerResponse`, chunked decoding (overflow & trailer bounds), smuggling-safe `read_request` & symlink-checked `static_file_response`; `std/gui`: `ScrollPanel`/`ListBox`/`SpinBox`/`RadioButton`/`Hyperlink`/`DatePicker`/`TrayIcon`, `set_theme`, `is_system_dark_mode`, `win.dp`, string `bind_shortcut`, `set_timeout_fn`, `Table`/`TreeView` sorting & editing, `prompt_text`/`prompt_choice`; `std/subprocess`: `CompletedBytes`, custom env maps, `merge_stderr`, separate stderr streaming, `kill_tree` & multi-stage pipelines; `std/db`: reusable prepared `Statement`, `open_readonly`/`open_uri`, `backup_to`, `busy_timeout`, `in_transaction` & `total_changes`; `std/fs`: streaming `File` with seek/tell/truncate/sync/locking, `Stat`/`lstat`, `DirEntry`/`read_dir`, `DiskUsage`, `TempDir`/`TempFile`, `copy_dir`, `hard_link`, `set_times` & full `try_*` coverage; `std/json`: lone low-surrogate rejection, `max_depth` nesting guard, non-finite float rejection, `-0`/int64-overflow float promotion & `JsonError:` prefix; `std/io`: `try_read_line`, binary `read_bytes`/`write_bytes`/`ewrite_bytes` (Windows `_O_BINARY` pipe safety), `stdin_is_tty`/`stdout_is_tty`/`stderr_is_tty`, `prompt_*_strict`/`confirm_strict` & single-blank-line `read_lines` fix; `std/err`: standard error kind constants, `Result` combinators (`is_ok_and`/`is_err_and`/`expect_err`/`map_or`/`map_or_else`/`and_val`/`or_val`/`filter_or*`/`context`/`with_context`/`to_error`), `Error` cause chaining (`wrap`/`with_context`/`root_cause`/`chain`/`has_kind`/`full_message`/`format_chain`/`__eq__`), URL/drive-safe `parse`/`parse_chain`, `ensure`/`raise_kind`/`wrap_msg`, `ok`/`fail`/`from_opt*`/`try_call*`/`collect`/`partition`/`ok_values`/`err_values`, and `ErrorList` accumulator; plus `scripts/package_portable.ps1` `newpy_tls.c` bundling, `inline multi-statement `fn(...) ... end` inside calls/collections (`src/parser.cpp` + `newpyc fmt`), `newpyc-lsp 0.48.28`` & regenerated `docs/STDLIB.md`) | `[x]` Completed |

### Usability Audit Notes (M51–M53)
- **M51 (Docs, `doc`, `fmt` & `repl`)** — *Completed in `newpyc 0.16.2`*:
  - Fixed broken `docs/QUICKSTART.md` snippets (`cli.CliParser()`, `p.option()` argument order, `conn.execute(...)`, `win.center_on_screen()`, `win.set_tooltip(btn.hwnd(), ...)`).
  - Updated `print_module_doc()` in `src/main.cpp` to emit `impl` methods, `enum` variants, `const`, and `type` aliases, and regenerated `docs/STDLIB.md` (1,571 lines across all 32 modules).
  - Fixed `format_newpy_source()` in `src/main.cpp` with a block-kind stack for `impl` blocks, single-line `case pat => value` arms, nested blocks inside `case`, and bodyless `trait` method declarations.
  - Upgraded `newpyc repl` to auto-print bare non-void expressions (verified in-process before running) and persist `impl`/`const`/`type` declarations across REPL turns.
- **M52 (LSP Daily-Driver Polish)** — *Completed in `newpyc 0.17.0` / `mini_ide 0.8.0` / `vscode 0.4.1`*:
  - Implement `textDocument/references` (Find All References), `textDocument/formatting` (wrapping `format_newpy_source`), and `textDocument/inlayHint` (inferred local & return types) in `src/lsp.cpp`, and expose them in `mini_ide` and `editors/vscode/`.
- **M53 (Ergonomics & Stdlib Cohesion)** — *Completed in `newpyc 0.18.0`*:
  - Add closure-backed callback support in `std/gui` / `runtime/newpy_gui.c` so GUI handlers don't require raw `fn_ptr(...)` + `global` state.
  - Unify error-handling ergonomics: expand `Result[T, E]` (`map[U]`, `map_err`, `and_then`, `ok() -> T?`) and add consistent `try_*` helpers across core modules (`toml`, `db`, `http`, `fs`).
  - Fill everyday collection method gaps (`list.index`, `list.insert`, `dict.update`, `dict.setdefault`, `str.removeprefix`, `str.removesuffix`, `str.isalnum`, `str.isspace`).
