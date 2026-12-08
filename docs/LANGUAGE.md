# NewPy Language Reference

NewPy (`.np`) is a statically typed, type-inferred programming language with Python-like syntax and `end`-delimited blocks. It compiles via **LLVM IR** to native executables and shared libraries.

## 1. Lexical Structure & Blocks

- **Blocks are delimited with `end`** (no colons on block headers and no significant indentation): `if`/`elif`/`else`, `while`, `for`, `def`, `class`, `struct`, `enum`, `trait`, `impl`, `match`, `try`/`catch`, `with`, `extern`.
- **Comments**: `# single-line comment`.
- **Colons (`:`)** are used only for type annotations (`x: int = 1`), dict literals (`{"a": 1}`), slicing (`xs[1:3]`), and f-string format specifiers (`f"{x:.2f}"`).
- **Strings**: `"..."`, `'...'`, raw `r"..."`, multiline `"""..."""` / `'''...'''`, f-strings `f"hello {name}"` (escape literal braces with `{{`/`}}`), and byte literals `b"\x00\xff"`.

## 2. Types & Inference

| Category | Types |
| :--- | :--- |
| Primitives | `int` (64-bit signed), `float` (64-bit IEEE), `bool`, `str`, `bytes`, `void` |
| Collections | `list[T]`, `dict[K, V]`, `set[T]`, `tuple[T0, T1, ...]` |
| Optionals | `T?` (`None` or `T`; implicit `T -> T?` lifting) |
| Callables | `(T0, T1) -> R` (closures and first-class functions) |
| User Types | `class`, `struct` (C ABI layout), `enum` (tagged sum types), `trait`, `type Alias[T] = Target` |
| FFI Boundary | `i8`, `u8`, `i16`, `u16`, `i32`, `u32`, `i64`, `u64`, `f32`, `f64`, `ptr` (`null_ptr()`), `T[N]` |

- **Bindings**: `x = 42` (mutable, inferred), `x: int = 42` (annotated), `const MAX = 100` (compile-time immutable binding).
- **Empty collection inference**: `xs = []` followed by `xs.append(1)` infers `list[int]`; `m = {}` followed by `m["k"] = 1` infers `dict[str, int]`.

## 3. Operators & Precedence

From highest to lowest:
1. Member/index/slice/call/optional-chaining/postfix propagation: `.`, `?.`, `[]`, `()`, `?`
2. Exponentiation: `**`
3. Unary: `-`, `+`, `~`, `not`
4. Multiplicative: `*`, `/`, `//`, `%`
5. Additive: `+`, `-`
6. Bitwise shifts: `<<`, `>>`
7. Bitwise AND / XOR / OR: `&`, `^`, `|`
8. Comparisons & membership: `==`, `!=`, `<`, `<=`, `>`, `>=`, `in`, `not in`, `is None`, `is not None`
9. Logical AND / OR: `and`, `or` (short-circuiting)
10. Null coalescing & ternary: `??`, `a if cond else b`

## 4. Control Flow, Optionals & Pattern Matching

- **Flow-sensitive optional narrowing**:
  - `if x != None` / `if x is not None` narrows `x: T?` to `T` in the `if` branch.
  - Compound guards narrow left-to-right across both `and` (`if s != None and len(s) > 0`) and `or` (`if s == None or len(s) == 0`).
  - Early-return guards (`if x == None return end`) narrow `x` for the remainder of the scope.
- **Optional sugar**: `if let v = opt ... end`, `while let v = next() ... end`, `opt ?? fallback`, `obj?.field`, `obj?.method()`.
- **Exhaustive `match`**:
  - Supports unit/payload enum variants, tuple destructuring, literals, OR-patterns (`case 1 | 2`), integer ranges (`case 0..10`, `case 90..=100`), `if` guards (`case x if x > 0`), and `_` wildcards.
  - Works as both a statement (`case pat ...`) and an expression (`case pat => value`).

## 5. Functions, Closures & Generics

- **Functions**: `def add(a: int, b: int = 1) -> int ... end`. Supports default parameters, keyword arguments (`add(b=5, a=2)`), and monomorphized unannotated parameters (`def add(a, b) return a + b end`).
- **Lambdas & closures**: `fn(x: int) => x * 2`, multi-line `fn(x: int) -> int ... end`, `lambda x => x + 1`. Captures outer variables by value (with mutable heap cell support for shared mutation).
- **Generics & method-level generics**:
  - `def id[T](x: T) -> T`, `class Box[T]` (including typed `def __init__(self, x: T)`), `enum Result[T, E]`, and module-qualified instantiation (`mod.Class[T](...)`, inferred `mod.Class(...)`, `mod.fn[T](...)`, `mod.Enum[T].Variant(...)`).
  - Methods on classes, structs, and `impl` blocks can declare their own type parameters (`def map[U](self, f: (T) -> U) -> Result[U, E]`) and can be called with inferred or explicit type arguments (`r.map[str](...)`).

## 6. `class`, `struct`, `enum`, `impl`, `trait`

- **`class`**: GC-managed reference type with fields, automatic positional constructor, methods (`self`), and dunders (`__init__`, `__str__`, `__eq__`, `__lt__`/`__le__`/`__gt__`/`__ge__`, `__add__`/`__sub__`/`__mul__`/`__truediv__`/`__floordiv__`/`__mod__`/`__neg__`, `__radd__`/`__rsub__`/`__rmul__`/`__rtruediv__`/`__rfloordiv__`/`__rmod__`, `__getitem__`/`__setitem__`, `__getitem2__`/`__setitem2__` for `obj[r, c]`, `__enter__`/`__exit__`).
- **`struct`**: C-ABI value layout with exact alignment/padding, fixed arrays `T[N]`, `sizeof()`, `addr_of()`, `.from_ptr(p)`, `.write_to(p)`, `.copy()`.
- **`impl`**: Attach methods (including `__str__` and `__eq__`) to any `struct` or `enum` (including generic enums like `impl Result[T, E]`).
- **`trait`**: Declare structural method contracts enforced on generic bounds (`def show[T: Printable](x: T)`).

## 7. Error Handling & Resource Management

- **Exceptions**: `try ... catch [e] ... end` and `raise "message"` catch both user exceptions and runtime errors (`IOError`, `IndexError`, `KeyError`, `ZeroDivisionError`, `ValueError`, `AssertionError`).
- **`Result[T, E]` & `?` propagation**: `from err import Result` provides `Ok(v)` / `Err(e)` with `is_ok`, `is_err`, `unwrap`, `unwrap_or`, `unwrap_or_else`, `expect`, `unwrap_err`, `ok`, `err`, `map[U]`, `map_err[F]`, `and_then[U]`, `or_else[F]`, `inspect`, and `inspect_err`. Suffix `?` unwraps `T?` or `Result[T, E]` and returns early on `None`/`Err` (running active `defer` blocks).
- **`defer` & `with`**: `defer expr` runs in LIFO order on scope exit (including early returns and `?` propagation). `with expr as name ... end` invokes `__enter__` / `__exit__`.

## 8. C / DLL FFI & Shared Libraries

- **Imports**: `extern "kernel32.dll" ... end` (dynamic `LoadLibraryA`/`dlopen`) or `extern "kernel32.lib" ... end` (import library linking), with calling conventions (`"C"`, `"stdcall"`, `"winapi"`, `"win64"`, `"sysv64"`, `"fastcall"`, `"vectorcall"`) and `as symbol` aliases.
- **Callbacks**: `fn_ptr(func[, cc])` produces a C-callable function pointer.
- **Windows COM Automation (`std/com`)**: Late-bound `IDispatch` / `IEnumVARIANT` scripting for Office and WMI via `ComObject` (`with` `__exit__`, `get_path`, `get_grid`/`set_grid`), `impl ComVal`, `get_active`, and `wmi_rows` (rather than a VB6 dynamic `Object` type).
- **Exports**: `export ["cc"] def name(...) [as alias]` compiled with `newpyc --shared [--emit-stub]` builds a native `.dll`/`.so` with automatic one-time runtime/GC initialization.

## 9. Memory Management & Concurrency

- **Conservative GC & Native Handle Finalizers**: All heap values (`str`, `bytes`, `list`, `dict`, `set`, `tuple`, `class`, `enum`, optionals, closures) are managed by a mark-and-sweep collector (`gc_collect()`, `gc_stats()`, `sys.gc_finalized_count()`). Native OS handles in `std/image`, `std/db`, `std/net`, `std/pdf`, and `std/zip` register GC finalizers so unclosed handles release automatically on collection or exit, while explicit `.close()` / `with` remains deterministic and double-close safe.
- **Threads (`std/thread`)**: Cooperative multi-threaded GC with thread-local exception/trace frames, `spawn_fn` / `spawn`, `Mutex`, and generic `Channel[T]`.
