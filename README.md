# NewPy

A statically typed, type-inferred programming language implemented in **C++20** with Python-like syntax using `end`-delimited blocks (no colons on blocks, no significant indentation), compiling to **LLVM IR** (`.ll`) and linking native Windows x64 `.exe` executables via **MSVC (`link.exe`)**.

## Language Highlights

- **Python-like syntax, free-form formatting**: No `:` on block headers and no indentation sensitivity — blocks (`if`/`elif`/`else`, `while`, `for`, `def`, `class`) are closed with `end`.
- **f-strings & Membership Operators**: `f"Hello {name}, 2+2={2 + 2}"` (with `{{`/`}}` literal brace escaping) and `in` / `not in` on strings, lists, and dictionaries.
- **Slicing, Tuples & Unpacking**: Pythonic `xs[start:stop:step]` / `s[::-1]`, statically typed tuples (`(a, b)`, `(x,)`, `tuple[int, str]`), multiple return values (`return q, r`), tuple unpacking (`a, b = b, a`), `enumerate()`, `zip()`, and `dict.items()`.
- **String & List Methods**: `strip`, `split`, `join`, `replace`, `upper`, `lower`, `startswith`, `endswith`, `find`, plus `reverse`, `clear`, `copy`, `extend`, and list `+` concatenation.
- **Multi-File `import` System & File I/O**: `import mod [as alias]` and `from pkg.mod import sym [as alias]` with per-module symbol isolation, plus built-ins `args()`, `input([prompt])`, `read_file()`, `write_file()`, `file_exists()`, and `exit([code])`.
- **Class Dunder Methods & Return-Path Checks**: `__init__`, `__str__`, `__eq__`, and `__add__` operator overloading, plus compile-time verification that all control-flow paths in non-void functions return a value.
- **Static typing with type inference**:
  - Local/global variable types inferred from initializers (`x = 42`, `pi = 3.14`, `nums = [1, 2, 3]`, `scores = {"alice": 10}`).
  - Optional explicit annotations (`x: int = 42`, `xs: list[int] = []`, `d: dict[str, int] = {}`, `def fib(n: int) -> int`).
  - Unification-based inference for empty collections (`xs = []` followed by `xs.append(10)` infers `list[int]`; `counts = {}` followed by `counts["a"] = 1` infers `dict[str, int]`).
  - Polymorphic monomorphization for unannotated functions (`def add(a, b) return a + b end` works statically for `int`, `float`, and `str`, including unannotated recursive functions like `def fib(n)`).
  - Strict compile-time type checks with Rust/Clang-style source diagnostics (`--> file:line:col` + `^` caret).
- **Classes & Methods**: Fields with annotations or inferred defaults, automatic positional constructors, methods with `self`, and object mutation.
- **C / MSVC Interop**: Declare external C/Win32 functions directly with `extern def puts(s: str) -> int`.
- **LLVM IR -> MSVC `.exe` Pipeline**:
  1. `newpyc` lexes, parses, type-checks/monomorphizes, and emits clean LLVM 18 IR (`.ll`) targeting `x86_64-pc-windows-msvc`.
  2. `clang -c -O2 --target=x86_64-pc-windows-msvc` lowers `.ll` to a native x64 COFF `.obj`.
  3. MSVC `link.exe` links the `.obj` with `newpy_rt.lib` and the MSVC/Windows SDK CRT libraries into a standalone Windows `.exe`.

## Example

```ruby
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
```

## Building the Compiler (MSVC + CMake)

From a Visual Studio x64 Developer Command Prompt (or after calling `vcvars64.bat`):

```powershell
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl
cmake --build build
```

This builds `build\newpyc.exe` and `build\newpy_rt.lib`.

## Usage

```powershell
# Compile to native Windows .exe and run immediately
.\build\newpyc.exe examples\type_inference.np -o build\type_inference.exe --run

# Emit LLVM IR (.ll) only
.\build\newpyc.exe examples\hello.np --emit-ll -o build\hello.ll

# Keep the generated .ll alongside the .exe and show the exact clang/MSVC link.exe commands
.\build\newpyc.exe examples\classes.np -o build\classes.exe --keep-ll -v --run
```

## Running Tests

```powershell
pwsh -File tests\run_tests.ps1
```
