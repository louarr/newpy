$ErrorActionPreference = "Stop"

$Root = Split-Path -Parent $PSScriptRoot
$Compiler = Join-Path $Root "build\newpyc.exe"
$TmpDir = Join-Path $Root "build\test_out"

if (-not (Test-Path $Compiler)) {
    throw "Compiler not found at $Compiler. Build the project first."
}

New-Item -ItemType Directory -Force -Path $TmpDir | Out-Null

$Passed = 0
$Failed = 0

function Assert-Eq($actual, $expected, $name) {
    $a = ($actual -join "`n").Trim()
    $e = ($expected -join "`n").Trim()
    if ($a -eq $e) {
        Write-Host "[PASS] $name" -ForegroundColor Green
        $script:Passed++
    } else {
        Write-Host "[FAIL] $name" -ForegroundColor Red
        Write-Host "  Expected:`n$e"
        Write-Host "  Actual:`n$a"
        $script:Failed++
    }
}

function Run-NewPyFile($npFile, $name, $expectedLines, $expectedExit = 0) {
    $base = [System.IO.Path]::GetFileNameWithoutExtension($npFile)
    $exe = Join-Path $TmpDir "$base.exe"
    $ll = Join-Path $TmpDir "$base.ll"
    & $Compiler $npFile -o $exe --keep-ll
    if ($LASTEXITCODE -ne 0) {
        Write-Host "[FAIL] $name (compilation failed with exit $LASTEXITCODE)" -ForegroundColor Red
        $script:Failed++
        return
    }
    if (-not (Test-Path $ll)) {
        Write-Host "[FAIL] $name (missing .ll output)" -ForegroundColor Red
        $script:Failed++
        return
    }
    $out = & $exe
    $ec = $LASTEXITCODE
    if ($ec -ne $expectedExit) {
        Write-Host "[FAIL] $name (expected exit $expectedExit, got $ec)" -ForegroundColor Red
        $script:Failed++
        return
    }
    if ($null -ne $expectedLines) {
        Assert-Eq $out $expectedLines $name
    } else {
        Write-Host "[PASS] $name" -ForegroundColor Green
        $script:Passed++
    }
}

function Run-Inline($name, $code, $expectedLines, $expectedExit = 0) {
    $file = Join-Path $TmpDir "$name.np"
    Set-Content -Path $file -Value $code -Encoding UTF8
    Run-NewPyFile $file $name $expectedLines $expectedExit
}

function Expect-CompileError($name, $code, $expectedSubstring) {
    $file = Join-Path $TmpDir "err_$name.np"
    $exe = Join-Path $TmpDir "err_$name.exe"
    Set-Content -Path $file -Value $code -Encoding UTF8
    $errOut = & $Compiler $file -o $exe 2>&1 | Out-String
    $ec = $LASTEXITCODE
    if ($ec -eq 0) {
        Write-Host "[FAIL] $name (expected compile error, but succeeded!)" -ForegroundColor Red
        $script:Failed++
    } elseif ($errOut -like "*$expectedSubstring*") {
        Write-Host "[PASS] $name (rejected as expected)" -ForegroundColor Green
        $script:Passed++
    } else {
        Write-Host "[FAIL] $name (compile error message mismatch)" -ForegroundColor Red
        Write-Host "  Expected substring: $expectedSubstring"
        Write-Host "  Actual output: $errOut"
        $script:Failed++
    }
}

Write-Host "=== Running NewPy End-to-End Test Suite ===" -ForegroundColor Cyan

# 1. Example programs
Run-NewPyFile (Join-Path $Root "examples\hello.np") "example: hello.np" @(
    "Hello from NewPy v1!",
    "Compiled via LLVM IR -> MSVC link.exe -> native Windows .exe!"
)

Run-NewPyFile (Join-Path $Root "examples\type_inference.np") "example: type_inference.np" @(
    "add(int, int)     = 42",
    "add(float, float) = 4.25",
    "add(str, str)     = Static Inference!",
    "fib(12)           = 144",
    "clamp(15.5, 0.0, 10.0) = 10.0",
    "squares           = [1, 4, 9, 16, 25]"
)

Run-NewPyFile (Join-Path $Root "examples\classes.np") "example: classes.np" @(
    "a = A 3.0 4.0 len = 5.0",
    "b = vec 1.0 2.0",
    "c = A+vec 4.0 6.0",
    "a scaled by 2.0 = 6.0 8.0 len = 10.0"
)

Run-NewPyFile (Join-Path $Root "examples\primes.np") "example: primes.np" @(
    "Primes up to 50 (15 found):",
    "[2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37, 41, 43, 47]"
)

Run-NewPyFile (Join-Path $Root "examples\extern_and_loops.np") "example: extern_and_loops.np" @(
    "Hello directly from MSVC UCRT puts()!",
    "Countdown: [5, 4, 3, 2, 1]",
    "Spelled: N-e-w-P-y-"
)

Run-NewPyFile (Join-Path $Root "examples\fstrings_and_dicts.np") "example: fstrings_and_dicts.np" @(
    "Welcome to NewPy (2026)! 6 * 7 = 42",
    "Escaped braces look like {this} and work with expressions: 15",
    "Word counts (len=3): {apple: 3, banana: 2, cherry: 1}",
    "Keys: [apple, banana, cherry]",
    "Values: [3, 2, 1]",
    "Lookup missing with get(): 0",
    "Popped cherry (1); cherry still in counts? False",
    "  1^2 = 1",
    "  2^2 = 4",
    "  3^2 = 9"
)

Run-NewPyFile (Join-Path $Root "examples\slices_and_tuples.np") "example: slices_and_tuples.np" @(
    "divmod(17, 5) -> q=3, r=2",
    "swapped: a=20, b=10",
    "nums[1:4]  = [20, 30, 40]",
    "nums[::-1] = [60, 50, 40, 30, 20, 10]",
    "nums[-3:]  = [40, 50, 60]",
    "greeting[7:-1] = NewPy",
    "greeting[::2]  = Hlo eP!",
    "split parts: [alice, bob, charlie]",
    "joined:      ALICE | BOB | CHARLIE",
    "starts/ends: True True 7",
    "combined:    [60, 50, 99, 100, 101]",
    "  #0: alice",
    "  #1: bob",
    "  #2: charlie",
    "  alice scored 95",
    "  bob scored 88",
    "  charlie scored 92",
    "  alice -> 30",
    "  bob -> 25"
)

# Multi-file example with CLI argument for temp output path
$ModIoFile = Join-Path $Root "examples\modules_and_io.np"
$ModIoExe = Join-Path $TmpDir "modules_and_io.exe"
$ModIoOutTxt = Join-Path $TmpDir "demo_vec_out.txt"
& $Compiler $ModIoFile -o $ModIoExe --keep-ll
if ($LASTEXITCODE -ne 0) {
    Write-Host "[FAIL] example: modules_and_io.np (compile failed)" -ForegroundColor Red
    $Failed++
} else {
    $modOut = & $ModIoExe $ModIoOutTxt
    if ($LASTEXITCODE -ne 0) {
        Write-Host "[FAIL] example: modules_and_io.np (exit $LASTEXITCODE)" -ForegroundColor Red
        $Failed++
    } else {
        Assert-Eq $modOut @(
            "PI=3.14159, v1=Vec2(3.0, 4.0), v2=Vec2(2.0, 4.0), v1+v2=Vec2(5.0, 8.0)",
            "mag(v1) = 5.0",
            "v1 == Vec2(3.0, 4.0): True",
            "v1 == v2: False",
            "exists: True",
            "file content: Vec2(5.0, 8.0)"
        ) "example: modules_and_io.np"
    }
}

# 2. Emit-LL standalone mode check
$emitLlPath = Join-Path $TmpDir "standalone.ll"
& $Compiler (Join-Path $Root "examples\hello.np") --emit-ll -o $emitLlPath
$llContent = Get-Content $emitLlPath -Raw
if ($LASTEXITCODE -eq 0 -and $llContent -match 'target triple = "x86_64-pc-windows-msvc"' -and $llContent -match 'define i32 @main\(') {
    Write-Host "[PASS] emit-ll standalone mode" -ForegroundColor Green
    $Passed++
} else {
    Write-Host "[FAIL] emit-ll standalone mode" -ForegroundColor Red
    $Failed++
}

# 3. Feature & edge-case tests
Run-Inline "no_indent_semicolons" @"
x = 7; y = 0
if x > 5; y = 100; else; y = 200; end
print(y)
"@ @("100")

Run-Inline "short_circuit_and_math" @"
# Short-circuiting prevents division by zero!
a = False and (1 // 0 == 0)
b = True or (1 // 0 == 0)
print(a, b)
print(-7 // 2, -7 % 2, 5 / 2, 2 ** 10)
print("ab" * 3, abs(-42), min(3, 9), max(2.5, 1))
"@ @(
    "False True",
    "-4 1 2.5 1024",
    "ababab 42 3 2.5"
)

Run-Inline "nested_lists_and_pop" @"
grid = [[1, 2], [3, 4]]
grid[1].append(5)
v = grid[1].pop()
print(grid, v, len(grid[0]))
"@ @(
    "[[1, 2], [3, 4]] 5 2"
)

Run-Inline "auto_main_exit_code" @"
def main() -> int
    print("running main")
    return 7
end
"@ @("running main") 7

Run-Inline "polymorphic_list_helper" @"
def first_elem(xs)
    return xs[0]
end
print(first_elem([10, 20]), first_elem(["hi", "yo"]), first_elem([1.5, 2.5]))
"@ @("10 hi 1.5")

Run-Inline "global_access_from_func" @"
counter = 10
def bump(n: int)
    counter += n
end
bump(5)
bump(27)
print(counter)
"@ @("42")

Run-Inline "fstrings_advanced" @"
class Box
    v: int
end
b = Box(99)
d = {"a": 10, "b": 20}
xs = [1, 2, 3]
print(f"empty=''")
print(f"nested={d['a'] + d['b']}, list={xs}, box={b}, dict={len({'k': 1})}, braces={{ok}}")
"@ @(
    "empty=''",
    "nested=30, list=[1, 2, 3], box=<Box object>, dict=1, braces={ok}"
)

Run-Inline "dicts_types_and_membership" @"
# Int keys & float keys (including -0.0 == 0.0)
im = {}
im[1] = "one"
im[2] = "two"
im[1] = "ONE"
print(im, im.len(), 2 in im, 9 not in im)

fm = {-0.0: 42, 1.5: 99}
print(fm[0.0], fm.get(2.5, -1), fm.pop(1.5), len(fm))

# Polymorphic function taking inferred dict
def count_keys(m)
    return len(m)
end
print(count_keys(im), count_keys(fm))

# List and str membership
names = ["alice", "bob", "charlie"]
print("bob" in names, "dave" in names, "dave" not in names)
print("py" in "newpy", "rust" not in "newpy")
"@ @(
    "{1: ONE, 2: two} 2 True True",
    "42 -1 99 1",
    "2 1",
    "True False True",
    "True True"
)

Run-Inline "slicing_and_methods_edge_cases" @"
# Slicing edge cases
s = "abcdef"
print(s[10:20], s[4:1], s[-100:2], s[::-2], s[1:-1:2])
xs = [1, 2, 3, 4]
print(xs[:], xs[1:1], xs[-2:10])

# Whitespace split, replace, lower, find
ws = "  foo   bar\tbaz  "
print(ws.split(), ws.strip().lower(), "abc".replace("", "-"), "hello".find("xyz"))

# Self-extend & clear
ys = [1, 2]
ys.extend(ys)
print(ys, len(ys))
ys.clear()
print(ys, len(ys))
"@ @(
    "ab fdb bd",
    "[1, 2, 3, 4] [] [3, 4]",
    "[foo, bar, baz] foo   bar`tbaz -a-b-c- -1",
    "[1, 2, 1, 2] 4",
    "[] 0"
)

Run-Inline "tuples_advanced" @"
single = (42,)
nested = ((1, "a"), (2, "b"))
print(single, len(single), single[0], nested[1][1], nested[-1][-2])
print((1, "x") == (1, "x"), (1, "x") != (2, "x"))
print((1, 2) in [(0, 0), (1, 2)], (9, 9) not in [(0, 0), (1, 2)])

# Unpack into list/class targets and polymorphic return
class Pair
    a: int
    b: int
end

def swap_pair(x, y)
    return y, x
end

p = Pair(1, 2)
arr = [10, 20]
arr[0], arr[1] = arr[1], arr[0]
p.a, p.b = swap_pair(p.a, p.b)
print(arr, p.a, p.b, f"tup={single}")
"@ @(
    "(42,) 1 42 b 2",
    "True True",
    "True True",
    "[20, 10] 2 1 tup=(42,)"
)

# Multi-file import isolation, aliases, nested package import, and dunders
$PkgDir = Join-Path $TmpDir "mypkg"
New-Item -ItemType Directory -Force -Path $PkgDir | Out-Null
Set-Content -Path (Join-Path $PkgDir "mod_a.np") -Value @"
def secret() -> str
    return "from_a"
end

class Box
    v: int
    def __init__(self, v: int)
        self.v = v
    end
    def __str__(self) -> str
        return f"Box({self.v})"
    end
    def __eq__(self, other: Box) -> bool
        return self.v == other.v
    end
    def __add__(self, other: Box) -> Box
        return Box(self.v + other.v)
    end
end
"@ -Encoding UTF8

Set-Content -Path (Join-Path $TmpDir "mod_b.np") -Value @"
import mypkg.mod_a as ma

def secret() -> str
    return "from_b"
end

def make_sum(x: int, y: int) -> ma.Box
    return ma.Box(x) + ma.Box(y)
end
"@ -Encoding UTF8

Run-Inline "multifile_isolation_and_dunders" @"
import mod_b as mb
from mypkg.mod_a import Box as B, secret as sec_a

def secret() -> str
    return "from_entry"
end

b1 = B(10)
b2 = B(32)
b3 = mb.make_sum(10, 32)
print(secret(), mb.secret(), sec_a())
print(b1 + b2, (b1 + b2) == b3, (b1, b2) == (B(10), B(32)), file_exists("nonexistent_file_xyz.txt"))
"@ @(
    "from_entry from_b from_a",
    "Box(42) True True False"
)

Run-Inline "definite_return_all_paths_ok" @"
def classify(n: int) -> str
    if n < 0
        return "neg"
    elif n == 0
        return "zero"
    else
        return "pos"
    end
end
print(classify(-3), classify(0), classify(9))
"@ @("neg zero pos")

# 4. Negative static type-checking & syntax tests
Expect-CompileError "var_type_mutation" @"
x = 42
x = "hello"
"@ "type mismatch"

Expect-CompileError "arg_type_mismatch" @"
def sq(n: int) -> int
    return n * n
end
print(sq("oops"))
"@ "type mismatch"

Expect-CompileError "non_bool_if_cond" @"
if 123
    print("bad")
end
"@ "type mismatch"

Expect-CompileError "heterogeneous_list" @"
xs = [1, "two"]
"@ "type mismatch"

Expect-CompileError "unresolved_empty_list" @"
xs = []
print(len(xs))
"@ "cannot infer"

Expect-CompileError "python_colon_rejected" @"
if True:
    print("no colons")
end
"@ "do not use ':'"

Expect-CompileError "missing_end_rejected" @"
if True
    print("unclosed")
"@ "expected 'end'"

Expect-CompileError "return_type_mismatch" @"
def f() -> int
    return "wrong"
end
"@ "type mismatch"

Expect-CompileError "unhashable_dict_key" @"
d = {[1, 2]: "bad"}
"@ "unhashable dict key"

Expect-CompileError "dict_val_type_mismatch" @"
d = {"a": 1}
d["b"] = "oops"
"@ "type mismatch"

Expect-CompileError "unresolved_empty_dict" @"
d = {}
print(len(d))
"@ "cannot infer"

Expect-CompileError "fstring_empty_expr" @"
s = f"bad {}"
"@ "empty expression"

Expect-CompileError "fstring_lone_rbrace" @"
s = f"bad }"
"@ "single '}' is not allowed"

Expect-CompileError "tuple_nonconst_index" @"
t = (1, "a")
i = 0
print(t[i])
"@ "compile-time integer constant"

Expect-CompileError "tuple_oob_index" @"
t = (1, "a")
print(t[5])
"@ "out of range"

Expect-CompileError "tuple_unpack_arity_mismatch" @"
a, b = (1, 2, 3)
"@ "cannot unpack tuple of size 3 into 2"

Expect-CompileError "list_concat_type_mismatch" @"
xs = [1, 2] + ["a"]
"@ "type mismatch"

Expect-CompileError "missing_return_path" @"
def f(x: int) -> int
    if x > 0
        return 1
    end
end
"@ "not all code paths"

Expect-CompileError "missing_imported_symbol" @"
from mod_b import does_not_exist
"@ "cannot import name 'does_not_exist'"

# Circular import detection
Set-Content -Path (Join-Path $TmpDir "circ_a.np") -Value "import circ_b`nx = 1" -Encoding UTF8
Set-Content -Path (Join-Path $TmpDir "circ_b.np") -Value "import circ_a`ny = 2" -Encoding UTF8
$circErr = & $Compiler (Join-Path $TmpDir "circ_a.np") -o (Join-Path $TmpDir "circ_a.exe") 2>&1 | Out-String
if ($LASTEXITCODE -ne 0 -and $circErr -like "*circular import*") {
    Write-Host "[PASS] circular_import_rejected (rejected as expected)" -ForegroundColor Green
    $Passed++
} else {
    Write-Host "[FAIL] circular_import_rejected" -ForegroundColor Red
    Write-Host "  Actual output: $circErr"
    $Failed++
}

# 5. Rust-style diagnostic formatting check
$diagFile = Join-Path $TmpDir "err_diag_format.np"
$diagExe = Join-Path $TmpDir "err_diag_format.exe"
Set-Content -Path $diagFile -Value "x = 1`ny = x + `"oops`"" -Encoding UTF8
$diagOut = & $Compiler $diagFile -o $diagExe 2>&1 | Out-String
if ($LASTEXITCODE -ne 0 -and $diagOut -match '-->' -and $diagOut -match '\^' -and $diagOut -match 'y = x \+ "oops"') {
    Write-Host "[PASS] rust_style_diagnostic_format" -ForegroundColor Green
    $Passed++
} else {
    Write-Host "[FAIL] rust_style_diagnostic_format" -ForegroundColor Red
    Write-Host "  Actual output:`n$diagOut"
    $Failed++
}

Write-Host ""
Write-Host "=== Summary: $Passed passed, $Failed failed ===" -ForegroundColor Cyan
if ($Failed -gt 0) {
    exit 1
}
