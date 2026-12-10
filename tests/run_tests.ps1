param(
    [string]$Filter = ""
)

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
$Skipped = 0

function Test-MatchesFilter($name) {
    if ([string]::IsNullOrWhiteSpace($Filter)) { return $true }
    if ($name -like "*$Filter*") { return $true }
    $script:Skipped++
    return $false
}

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
    if (-not (Test-MatchesFilter $name)) { return }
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
    if (-not (Test-MatchesFilter $name)) { return }
    $safeName = ($name -replace '[^A-Za-z0-9_.-]', '_')
    $file = Join-Path $TmpDir "$safeName.np"
    Set-Content -LiteralPath $file -Value $code -Encoding UTF8
    Run-NewPyFile $file $name $expectedLines $expectedExit
}

function Expect-CompileError($name, $code, $expectedSubstring) {
    if (-not (Test-MatchesFilter $name)) { return }
    $safeName = ($name -replace '[^A-Za-z0-9_.-]', '_')
    $file = Join-Path $TmpDir "err_$safeName.np"
    $exe = Join-Path $TmpDir "err_$safeName.exe"
    Set-Content -LiteralPath $file -Value $code -Encoding UTF8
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

if (-not [string]::IsNullOrWhiteSpace($Filter)) {
    Write-Host "=== Running NewPy End-to-End Test Suite (filter: $Filter) ===" -ForegroundColor Cyan
} else {
    Write-Host "=== Running NewPy End-to-End Test Suite ===" -ForegroundColor Cyan
}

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

Run-NewPyFile (Join-Path $Root "examples\optionals_and_enums.np") "example: optionals_and_enums.np" @(
    "found: 8 is None? False is not None? True",
    "missing: None str: None double_or_zero: 16 0",
    "narrowed found + 10 = 18",
    "opt_nums: [10, None, 30] formatted: value=8 <missing>",
    "color: Color.Green -> green eq: True False",
    "shapes: Shape.Circle(2.0) Shape.Rect(3.0, 4.0) Shape.Point",
    "areas: 12.56 12.0 0.0",
    "shape eq: True False",
    "rect width = 3.0"
)

Run-NewPyFile (Join-Path $Root "examples\functions_and_closures.np") "example: functions_and_closures.np" @(
    "square via value: 36 apply_twice: 81",
    "clamp_nonneg: 0 4 inc: 42",
    "closures: 15 30",
    "positives: [5, 8, 1, 3]",
    "sq_pos: [25, 64, 1, 9]",
    "sorted_pos: [1, 3, 5, 8] original unchanged: [5, 8, 1, 3]",
    "by_len: [fig, pear, kiwi, apple]",
    "alpha_in_place: [apple, fig, kiwi, pear]"
)

Run-NewPyFile (Join-Path $Root "examples\memory_and_debug.np") "example: memory_and_debug.np" @(
    "trash_sum: 6000",
    "kept: persistent 777",
    "freed > 0? True objs reduced? True bytes reduced? True"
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

# Milestone 4 positive tests: Optionals, narrowing, enums, exhaustive match, cross-module enums
Run-Inline "optionals_lifting_and_equality" @"
class Slot
    val: int? = None
end

def add_one(v: int?) -> int
    if v is not None
        return v + 1
    else
        return 0
    end
end

a: int? = 41
b: int? = None
d = {"k": 10, "empty": None}
s1 = Slot()
s2 = Slot(99)
print(None)
print(add_one(41), add_one(None), add_one(a), add_one(b))
print(a == 41, a == None, b == None, b is None, d["k"], d["empty"], s1.val, s2.val)
"@ @(
    "None",
    "42 0 42 0",
    "True False True True 10 None None 99"
)

Run-Inline "optional_elif_narrowing" @"
def sum_two(x: int?, y: int?) -> int
    if x == None
        return -1
    elif y == None
        return x * 10
    else
        return x + y
    end
end
print(sum_two(None, 5), sum_two(3, None), sum_two(3, 4))
"@ @("-1 30 7")

Run-Inline "match_literals_and_optionals" @"
def check_int(n: int) -> str
    match n
        case -1
            return "neg_one"
        case 0
            return "zero"
        case v
            return f"other:{v}"
    end
end

def check_bool(b: bool) -> str
    match b
        case True
            return "T"
        case False
            return "F"
    end
end

def check_str(s: str) -> int
    match s
        case "hi"
            return 1
        case _
            return 2
    end
end

opt_s: str? = "ok"
opt_none: str? = None
match opt_s
    case None
        print("none")
    case s
        print(s.upper())
end
match opt_none
    case "ok"
        print("lit_ok")
    case None
        print("was_none")
    case _
        print("other")
end
print(check_int(-1), check_int(0), check_int(7), check_bool(True), check_bool(False), check_str("hi"), check_str("bye"))
"@ @(
    "OK",
    "was_none",
    "neg_one zero other:7 T F 1 2"
)

Set-Content -Path (Join-Path $TmpDir "enum_mod.np") -Value @"
enum Status
    Ok(int)
    Err(str)
    Pending
end
"@ -Encoding UTF8

Run-Inline "cross_module_enums" @"
import enum_mod as em
from enum_mod import Status

def eval_status(s: em.Status?) -> str
    match s
        case None
            return "none"
        case em.Status.Ok(code)
            return f"ok:{code}"
        case Status.Err(msg)
            return f"err:{msg}"
        case Status.Pending
            return "pending"
    end
end

print(eval_status(None), eval_status(em.Status.Ok(200)), eval_status(Status.Err("fail")), eval_status(Status.Pending))
"@ @("none ok:200 err:fail pending")

# Milestone 5 positive tests: First-class functions, lambdas, closures, map/filter/sort
Set-Content -Path (Join-Path $TmpDir "fn_mod.np") -Value @"
def triple(n: int) -> int
    return n * 3
end

def mul(a, b)
    return a * b
end
"@ -Encoding UTF8

Run-Inline "first_class_named_and_module_funcs" @"
import fn_mod as fm
from fn_mod import triple

def apply_poly(f, x)
    return f(x)
end

def double(n: int) -> int
    return n * 2
end

def triple_poly(x)
    return x * 3
end

f1: (int) -> int = triple
f2: (int) -> int = fm.triple
f3: (int, int) -> int = fm.mul
print(f1(4), f2(5), f3(6, 7), apply_poly(double, 21), apply_poly(fn(s: str) -> str => s + "!", "NewPy"))
print(str(f1), (fn(x: int) => x + 10)(32), map(triple_poly, [1, 2, 3]))
"@ @(
    "12 15 42 42 NewPy!",
    "<function> 42 [3, 6, 9]"
)

Run-Inline "nested_closures_narrowed_and_heap_capture" @"
def make_add3(a: int) -> (int) -> (int) -> int
    return fn(b: int) -> (int) -> int => fn(c: int) -> int => a + b + c
end

def capture_narrowed(opt: int?) -> () -> int
    if opt != None
        return fn() -> int => opt * 2
    end
    return fn() -> int => 0
end

# Shared mutable heap list capture
log = [10]
append_val = fn(x: int) -> void
    log.append(x)
end
append_val(20)
append_val(30)

add_1_2 = make_add3(1)(2)
g1 = capture_narrowed(7)
g2 = capture_narrowed(None)
print(add_1_2(3), make_add3(10)(20)(30), g1(), g2(), log)
"@ @(
    "6 60 14 0 [10, 20, 30]"
)

Run-Inline "class_field_and_optional_funcs" @"
class Handler
    cb: (int) -> int
end

h = Handler(fn(x) => x * x)
maybe_fn: ((int) -> int)? = None
print(h.cb(9), maybe_fn)
maybe_fn = fn(x) => x + 100
if maybe_fn != None
    print(maybe_fn(23))
end
ops: list[(int) -> int] = [fn(x) => x + 1, fn(x) => x * 2]
print(ops[0](10), ops[1](10))
"@ @(
    "81 None",
    "123",
    "11 20"
)

Run-Inline "hof_map_filter_sort_stability" @"
class Item
    name: str
    score: int
end

items = [Item("a", 2), Item("b", 1), Item("c", 2), Item("d", 1)]
sorted_items = sort(items, fn(it) => it.score)
names = map(fn(it) => f"{it.name}:{it.score}", sorted_items)
high_names = map(fn(it) => it.name, filter(fn(it) => it.score >= 2, items))
floats = [2.5, -1.0, 0.5]
floats.sort()
bools = sort([True, False, True, False])
print(names)
print(high_names)
print(floats, bools)
"@ @(
    "[b:1, d:1, a:2, c:2]",
    "[a, c]",
    "[-1.0, 0.5, 2.5] [False, False, True, True]"
)

# Milestone 6 positive tests: Conservative GC, debug info (.pdb / !dbg), cross-target IR
Run-Inline "gc_stress_and_global_roots" @"
class Box
    tag: str
    items: list[int]
end

global_box = Box("root", [10, 20, 30])
global_fn = fn(x: int) -> int => x + 7

def make_garbage(n: int) -> int
    s = 0
    for i in range(n)
        tmp_str = f"temp-{i}"
        tmp_dict = {tmp_str: i}
        tmp_clos = fn(k: int) -> int => k + tmp_dict[tmp_str]
        s += tmp_clos(1)
    end
    return s
end

total = make_garbage(1500)
objs_b, bytes_b = gc_stats()
freed = gc_collect()
objs_a, bytes_a = gc_stats()
print(total, freed > 0, objs_a < objs_b, bytes_a < bytes_b)
print(global_box.tag, global_box.items, global_fn(35))
"@ @(
    "1125750 True True True",
    "root [10, 20, 30] 42"
)

# Debug info (-g) + MSVC PDB generation & execution check
$dbgNp = Join-Path $TmpDir "dbg_test.np"
$dbgExe = Join-Path $TmpDir "dbg_test.exe"
$dbgLl = Join-Path $TmpDir "dbg_test.ll"
$dbgPdb = Join-Path $TmpDir "dbg_test.pdb"
if (Test-Path $dbgPdb) { Remove-Item $dbgPdb -Force }
Set-Content -Path $dbgNp -Value @"
def add_vals(a: int, b: int) -> int
    return a + b
end
print("dbg:", add_vals(19, 23))
"@ -Encoding UTF8
& $Compiler $dbgNp -g --keep-ll -o $dbgExe
if ($LASTEXITCODE -ne 0) {
    Write-Host "[FAIL] debug_info_and_pdb (compile failed)" -ForegroundColor Red
    $Failed++
} else {
    $llTxt = Get-Content -Path $dbgLl -Raw
    $dbgOut = & $dbgExe
    if ($LASTEXITCODE -ne 0) {
        Write-Host "[FAIL] debug_info_and_pdb (runtime failed)" -ForegroundColor Red
        $Failed++
    } elseif (-not (Test-Path $dbgPdb)) {
        Write-Host "[FAIL] debug_info_and_pdb (.pdb not generated)" -ForegroundColor Red
        $Failed++
    } elseif ($llTxt -notmatch '!DICompileUnit' -or $llTxt -notmatch '!DISubprogram' -or $llTxt -notmatch '!DILocation' -or $llTxt -notmatch '"CodeView"') {
        Write-Host "[FAIL] debug_info_and_pdb (missing expected !dbg metadata in .ll)" -ForegroundColor Red
        $Failed++
    } else {
        Assert-Eq $dbgOut @("dbg: 42") "debug_info_and_pdb"
    }
}

# Multi-file debug info (-g) check
$dbgModExe = Join-Path $TmpDir "dbg_mod.exe"
$dbgModLl = Join-Path $TmpDir "dbg_mod.ll"
$dbgModPdb = Join-Path $TmpDir "dbg_mod.pdb"
$dbgModOutTxt = Join-Path $TmpDir "dbg_mod_out.txt"
if (Test-Path $dbgModPdb) { Remove-Item $dbgModPdb -Force }
& $Compiler $ModIoFile -g --keep-ll -o $dbgModExe
if ($LASTEXITCODE -ne 0 -or -not (Test-Path $dbgModPdb)) {
    Write-Host "[FAIL] multifile_debug_pdb (compile/pdb failed)" -ForegroundColor Red
    $Failed++
} else {
    $mDbgOut = & $dbgModExe $dbgModOutTxt
    if ($LASTEXITCODE -ne 0) {
        Write-Host "[FAIL] multifile_debug_pdb (runtime failed)" -ForegroundColor Red
        $Failed++
    } else {
        Write-Host "[PASS] multifile_debug_pdb" -ForegroundColor Green
        $Passed++
    }
}

# Cross-platform --target --emit-ll checks
$linuxLl = Join-Path $TmpDir "cross_linux.ll"
& $Compiler $dbgNp --emit-ll -g --target x86_64-unknown-linux-gnu -o $linuxLl
if ($LASTEXITCODE -ne 0 -or -not (Test-Path $linuxLl)) {
    Write-Host "[FAIL] cross_target_linux_ll" -ForegroundColor Red
    $Failed++
} else {
    $linuxTxt = Get-Content -Path $linuxLl -Raw
    if ($linuxTxt -match 'target triple = "x86_64-unknown-linux-gnu"' -and $linuxTxt -match '"Dwarf Version"' -and $linuxTxt -notmatch '"CodeView"') {
        Write-Host "[PASS] cross_target_linux_ll" -ForegroundColor Green
        $Passed++
    } else {
        Write-Host "[FAIL] cross_target_linux_ll (unexpected triple/flags)" -ForegroundColor Red
        $Failed++
    }
}

$macLl = Join-Path $TmpDir "cross_darwin.ll"
& $Compiler $dbgNp --emit-ll --target arm64-apple-darwin -o $macLl
if ($LASTEXITCODE -ne 0 -or -not (Test-Path $macLl)) {
    Write-Host "[FAIL] cross_target_darwin_ll" -ForegroundColor Red
    $Failed++
} else {
    $macTxt = Get-Content -Path $macLl -Raw
    if ($macTxt -match 'target triple = "arm64-apple-darwin"') {
        Write-Host "[PASS] cross_target_darwin_ll" -ForegroundColor Green
        $Passed++
    } else {
        Write-Host "[FAIL] cross_target_darwin_ll (unexpected triple)" -ForegroundColor Red
        $Failed++
    }
}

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

Expect-CompileError "optional_arithmetic_without_narrowing" @"
x: int? = 5
y = x + 1
"@ "cannot apply '+' to 'int?' and 'int'"

Expect-CompileError "optional_narrowing_invalidated_on_assign" @"
x: int? = 5
if x != None
    x = None
    y = x + 1
end
"@ "cannot apply '+' to 'int?' and 'int'"

Expect-CompileError "unannotated_none_rejected" @"
x = None
"@ "cannot infer concrete type"

Expect-CompileError "non_exhaustive_enum_match" @"
enum Color
    Red
    Green
    Blue
end
c = Color.Red
match c
    case Color.Red
        print(1)
    case Color.Blue
        print(2)
end
"@ "missing case(s): Color.Green"

Expect-CompileError "non_exhaustive_optional_match" @"
x: int? = 1
match x
    case v
        print(v)
end
"@ "missing 'case None'"

Expect-CompileError "non_exhaustive_int_match" @"
match 10
    case 10
        print("ten")
end
"@ "add a wildcard 'case _'"

Expect-CompileError "enum_constructor_arity_mismatch" @"
enum Box
    Pair(int, int)
end
p = Box.Pair(1)
"@ "expects 2 argument(s), got 1"

Expect-CompileError "enum_pattern_arity_mismatch" @"
enum Box
    Pair(int, int)
end
p = Box.Pair(1, 2)
match p
    case Box.Pair(a)
        print(a)
end
"@ "has 2 payload field(s), got 1 binding(s)"

Expect-CompileError "enum_colon_rejected" @"
enum Color:
    Red
end
"@ "do not use ':'"

Expect-CompileError "match_colon_rejected" @"
match 1:
    case _
        print(1)
end
"@ "do not use ':'"

Expect-CompileError "unannotated_lambda_rejected" @"
f = fn(x) => x + 1
"@ "cannot infer type of lambda parameter"

Expect-CompileError "lambda_colon_rejected" @"
f = lambda x: x + 1
"@ "expected '=>'"

Expect-CompileError "capture_mutation_rejected" @"
def outer() -> int
    x = 10
    f = fn() -> int
        x += 1
        return x
    end
    return f()
end
"@ "cannot mutate captured variable"

Expect-CompileError "capture_reassign_after_read_rejected" @"
def outer() -> int
    x = 10
    f = fn() -> int
        y = x
        x = 20
        return y + x
    end
    return f()
end
"@ "cannot reassign captured variable"

Expect-CompileError "indirect_call_arity_mismatch" @"
f = fn(a: int, b: int) -> int => a + b
print(f(1))
"@ "expects 2 argument(s), got 1"

Expect-CompileError "non_callable_rejected" @"
x = 42
print(x(1))
"@ "non-function type 'int'"

Expect-CompileError "filter_non_bool_rejected" @"
res = filter(fn(x) => x + 1, [1, 2, 3])
"@ "expected 'bool', got 'int'"

Expect-CompileError "filter_named_non_bool_rejected" @"
def add_one(x: int) -> int
    return x + 1
end
res = filter(add_one, [1, 2, 3])
"@ "predicate passed to 'filter()' must return 'bool'"

Expect-CompileError "sort_class_without_key_rejected" @"
class Box
    v: int
end
xs = sort([Box(1), Box(2)])
"@ "without a key function"

Expect-CompileError "poly_func_value_without_context_rejected" @"
def id(x)
    return x
end
f = id
"@ "cannot infer concrete type for unannotated function"

Expect-CompileError "gc_stats_arity_rejected" @"
s = gc_stats(1)
"@ "takes 0 arguments"

# =========================================================================
# Milestone 7: DLL Interop, Calling Conventions, FFI Types & Export Shared Lib
# =========================================================================

# Build examples/dll_plugin.np as DLL + import .lib, then compile & run examples/dll_host.np
$pluginDll = Join-Path $TmpDir "dll_plugin.dll"
$pluginLib = Join-Path $TmpDir "dll_plugin.lib"
$hostExe   = Join-Path $TmpDir "dll_host.exe"
& $Compiler (Join-Path $Root "examples\dll_plugin.np") --shared -o $pluginDll
if ($LASTEXITCODE -eq 0 -and (Test-Path $pluginDll) -and (Test-Path $pluginLib)) {
    Write-Host "[PASS] dll_plugin_shared_build" -ForegroundColor Green
    $Passed++
} else {
    Write-Host "[FAIL] dll_plugin_shared_build" -ForegroundColor Red
    $Failed++
}

& $Compiler (Join-Path $Root "examples\dll_host.np") -o $hostExe -L $TmpDir
if ($LASTEXITCODE -eq 0) {
    $hostOut = (& $hostExe) -join "`n"
    if ($LASTEXITCODE -eq 0 -and $hostOut -like "*scaled: 50 sum1: 142 dot: 39.0 msg: Hello from NewPy DLL, NewPy!*") {
        Write-Host "[PASS] example: dll_host.np (DLL + import-lib + dynamic + winapi/stdcall/vectorcall)" -ForegroundColor Green
        $Passed++
    } else {
        Write-Host "[FAIL] example: dll_host.np (unexpected output: $hostOut)" -ForegroundColor Red
        $Failed++
    }
} else {
    Write-Host "[FAIL] example: dll_host.np (compilation failed)" -ForegroundColor Red
    $Failed++
}

# Comprehensive FFI width marshaling (i8..u64, f32, bool, str, ptr) + calling conventions round-trip
$ffiPluginNp  = Join-Path $TmpDir "ffi_plugin.np"
$ffiPluginDll = Join-Path $TmpDir "ffi_plugin.dll"
$ffiPluginLib = Join-Path $TmpDir "ffi_plugin.lib"
Set-Content -Path $ffiPluginNp -Value @"
init_tag = "READY"

export def echo_i8(x: i8) -> i8
    return x
end

export def echo_u8(x: u8) -> u8
    return x
end

export def echo_i16(x: i16) -> i16
    return x
end

export def echo_u16(x: u16) -> u16
    return x
end

export def echo_u32(x: u32) -> u32
    return x
end

export "fastcall" def fast_add(a: i32, b: i32) -> i32
    return a + b
end

export "win64" def w64_sub(a: i64, b: i64) -> i64 as custom_sub
    return a - b
end

export "vectorcall" def vcall_sum4(a: i32, b: i32, c: f32, d: f32) -> f64
    return a + b + c + d
end

export def get_flag(ok: bool) -> bool
    return not ok
end

export def get_tag() -> str
    return init_tag
end

export def check_null(p: ptr) -> bool
    return p == None
end
"@ -Encoding UTF8

& $Compiler $ffiPluginNp --shared -o $ffiPluginDll
if ($LASTEXITCODE -eq 0 -and (Test-Path $ffiPluginDll) -and (Test-Path $ffiPluginLib)) {
    Write-Host "[PASS] ffi_plugin_shared_build" -ForegroundColor Green
    $Passed++
} else {
    Write-Host "[FAIL] ffi_plugin_shared_build" -ForegroundColor Red
    $Failed++
}

Run-Inline "ffi_widths_and_calling_conventions" @"
extern "ffi_plugin.dll"
    def echo_i8(x: i8) -> i8
    def echo_u8(x: u8) -> u8
    def echo_i16(x: i16) -> i16
    def echo_u16(x: u16) -> u16
    def echo_u32(x: u32) -> u32
    def get_flag(ok: bool) -> bool
    def get_tag() -> str
    def check_null(p: ptr) -> bool
end

extern "ffi_plugin.lib" "fastcall" def fast_add(a: i32, b: i32) -> i32
extern "ffi_plugin.dll" "win64" def wsub(a: i64, b: i64) -> i64 as custom_sub
extern "ffi_plugin.dll" "vectorcall" def vcall_sum4(a: i32, b: i32, c: f32, d: f32) -> f64

print(echo_i8(-5), echo_u8(250), echo_i16(-1234), echo_u16(65000))
print(echo_u32(3000000000), fast_add(19, 23), wsub(100, 37))
print(vcall_sum4(2, 3, 1.5, 2.5), get_flag(False), get_tag())
p: ptr = None
q: ptr = null_ptr()
print(check_null(p), check_null(q))
"@ @(
    "-5 250 -1234 65000",
    "3000000000 42 63",
    "9.0 True READY",
    "True True"
)

# LLVM IR verification for dllimport, dllexport, calling conventions, and dynamic np_dll_sym
$llCheckSrc = Join-Path $TmpDir "ir_check_m7.np"
$llCheckOut = Join-Path $TmpDir "ir_check_m7.ll"
Set-Content -Path $llCheckSrc -Value @"
extern "kernel32.lib" "stdcall" def GetCurrentProcessId() -> u32
extern "kernel32.dll" "winapi" def GetTickCount() -> u32
extern "sysv64" def sysv_helper(a: i32) -> i32

export "vectorcall" def exported_vc(a: i32, b: f32) -> f64
    return a + b
end
"@ -Encoding UTF8
& $Compiler $llCheckSrc --emit-ll -o $llCheckOut
$irText = if (Test-Path $llCheckOut) { Get-Content -Raw $llCheckOut } else { "" }
if ($LASTEXITCODE -eq 0 -and
    $irText -like "*declare dllimport win64cc i32 @GetCurrentProcessId()*" -and
    $irText -like "*declare x86_64_sysvcc i32 @sysv_helper(i32)*" -and
    $irText -like "*@np_dll_sym*" -and
    $irText -like "*define dllexport x86_vectorcallcc double @exported_vc(i32 %arg0, float %arg1)*") {
    Write-Host "[PASS] llvm_ir_dll_and_calling_conventions" -ForegroundColor Green
    $Passed++
} else {
    Write-Host "[FAIL] llvm_ir_dll_and_calling_conventions" -ForegroundColor Red
    $Failed++
}

# Milestone 7 negative tests
Expect-CompileError "unknown_calling_conv_rejected" @"
export "weirdcall" def foo() -> void
end
"@ "unknown calling convention"

Expect-CompileError "invalid_ffi_type_rejected" @"
extern "msvcrt.lib" def foo(xs: list[int]) -> void
"@ "FFI boundary type"

Expect-CompileError "extern_block_colon_rejected" @"
extern "kernel32.dll":
    def GetTickCount() -> u32
end
"@ "do not use ':'"

Expect-CompileError "export_missing_annot_rejected" @"
export def bad(x) -> int
    return 1
end
"@ "must have an explicit type annotation"

Expect-CompileError "duplicate_export_symbol_rejected" @"
export def a() -> int
    return 1
end
export def b() -> int as a
    return 2
end
"@ "duplicate exported symbol"

$sharedRunErr = & $Compiler (Join-Path $Root "examples\dll_plugin.np") --shared -r 2>&1 | Out-String
if ($LASTEXITCODE -ne 0 -and $sharedRunErr -like "*cannot use '--run' when building a shared library*") {
    Write-Host "[PASS] cli_shared_with_run_rejected (rejected as expected)" -ForegroundColor Green
    $Passed++
} else {
    Write-Host "[FAIL] cli_shared_with_run_rejected" -ForegroundColor Red
    $Failed++
}

# =========================================================================
# Milestone 8: Built-in Standard Library (std) & Native Module Ecosystem
# =========================================================================

Run-NewPyFile (Join-Path $Root "examples\stdlib_showcase.np") "example: stdlib_showcase.np" @(
    'stdlib ok: plat=windows sep=\ hypot=5.0'
)

$TmpForward = $TmpDir -replace '\\', '/'

Run-Inline "stdlib_math_sys_os_path_time_random" @"
import math
import sys
import os
import path
import io
import time
import random

# math trig, rounding, powers, clamp
assert(math.fabs(-3.5) == 3.5)
assert(math.floor(3.9) == 3.0 and math.ceil(3.1) == 4.0)
assert(math.round(2.6) == 3.0 and math.trunc(-2.9) == -2.0)
assert(math.pow(2.0, 10.0) == 1024.0)
assert(math.fabs(math.sin(math.radians(30.0)) - 0.5) < 0.0001)
assert(math.fabs(math.degrees(math.atan2(1.0, 1.0)) - 45.0) < 0.0001)
assert(math.clamp(5, 1, 10) == 5 and math.clamp(-3, 0, 10) == 0)

# sys + gc forwarding
st = sys.gc_stats()
assert(st[0] >= 0 and len(sys.args()) >= 1)
assert(sys.arch() == "x86_64" or sys.arch() == "aarch64")

# os
assert(os.getcwd() != "")
assert(os.setenv("NEWPY_M8_ENV", "hello_env"))
assert(os.getenv("NEWPY_M8_ENV") == "hello_env")
assert(os.getenv("NEWPY_DEFINITELY_UNSET_999") == None)

# path
assert(path.is_abs("C:\\Windows\\System32") and path.is_abs("/usr/bin") and not path.is_abs("foo/bar.np"))
assert(path.dirname("a/b/c.txt") == "a/b")
assert(path.basename("a/b/c.txt/") == "c.txt")
assert(path.ext(".gitignore") == "" and path.stem(".gitignore") == ".gitignore")
assert(path.ext("archive.tar.gz") == ".gz" and path.stem("archive.tar.gz") == "archive.tar")

# random determinism
random.seed(777)
a1 = random.randint(10, 99)
a2 = random.randint(10, 99)
random.seed(777)
assert(random.randint(10, 99) == a1 and random.randint(10, 99) == a2)

# time
assert(time.now_ms() > 1700000000000)

io.writeln("m8_core_ok")
"@ @(
    "m8_core_ok"
)

Run-Inline "stdlib_fs_operations" @"
import fs
import path

base = "$TmpForward/fs_suite_tmp"
sub = path.join(base, "nested/sub")
assert(fs.mkdir_all(sub))
assert(fs.is_dir(sub) and fs.exists(sub) and not fs.is_file(sub))

f1 = path.join(sub, "alpha.txt")
f2 = path.join(sub, "beta.txt")
f3 = path.join(sub, "gamma.txt")
fs.write_text(f1, "one\n")
fs.append_text(f1, "two\r\nthree")
assert(fs.file_size(f1) > 0)
assert(fs.copy_file(f1, f2))
assert(fs.rename(f2, f3))
assert(not fs.exists(f2) and fs.is_file(f3))

ls = fs.listdir(sub)
assert(len(ls) == 2 and ls[0] == "alpha.txt" and ls[1] == "gamma.txt")
lines = fs.read_lines(f3)
assert(len(lines) == 3 and lines[0] == "one" and lines[1] == "two" and lines[2] == "three")

assert(fs.remove(f1) and fs.remove(f3))
assert(fs.rmdir(sub) and fs.rmdir(path.join(base, "nested")) and fs.rmdir(base))
print("fs_ok")
"@ @(
    "fs_ok"
)

# External native module package workflow: --shared --emit-stub -> -I pkg_dir + auto DLL staging
$PkgRoot = Join-Path $TmpDir "ext_pkgs"
$PkgDir = Join-Path $PkgRoot "nativecalc"
New-Item -ItemType Directory -Force -Path $PkgDir | Out-Null
$NativeSrc = Join-Path $TmpDir "nativecalc_src.np"
$NativeDll = Join-Path $PkgDir "nativecalc.dll"
$NativeStub = Join-Path $PkgDir "init.np"
Set-Content -Path $NativeSrc -Value @"
offset = 10

export def compute(x: i32, y: i32) -> i32
    return x * 2 + y + offset
end

export "stdcall" def tag() -> str
    return "native_pkg_v1"
end
"@ -Encoding UTF8

& $Compiler $NativeSrc --shared -o $NativeDll "--emit-stub=$NativeStub"
if ($LASTEXITCODE -eq 0 -and (Test-Path $NativeDll) -and (Test-Path $NativeStub)) {
    Write-Host "[PASS] emit_stub_shared_package" -ForegroundColor Green
    $Passed++
} else {
    Write-Host "[FAIL] emit_stub_shared_package" -ForegroundColor Red
    $Failed++
}

$ConsumerDir = Join-Path $TmpDir "consumer_app"
New-Item -ItemType Directory -Force -Path $ConsumerDir | Out-Null
$ConsumerSrc = Join-Path $ConsumerDir "app.np"
$ConsumerExe = Join-Path $ConsumerDir "app.exe"
Set-Content -Path $ConsumerSrc -Value @"
import nativecalc

def main() -> int
    print(nativecalc.compute(5, 7), nativecalc.tag())
    return 0
end
"@ -Encoding UTF8

& $Compiler $ConsumerSrc -I $PkgRoot -o $ConsumerExe
$StagedDll = Join-Path $ConsumerDir "nativecalc.dll"
if ($LASTEXITCODE -eq 0 -and (Test-Path $StagedDll)) {
    $appOut = (& $ConsumerExe) -join "`n"
    if ($LASTEXITCODE -eq 0 -and $appOut.Trim() -eq "27 native_pkg_v1") {
        Write-Host "[PASS] external_native_package_import_and_dll_staging" -ForegroundColor Green
        $Passed++
    } else {
        Write-Host "[FAIL] external_native_package_import_and_dll_staging (output: $appOut)" -ForegroundColor Red
        $Failed++
    }
} else {
    Write-Host "[FAIL] external_native_package_import_and_dll_staging (compile or DLL staging failed)" -ForegroundColor Red
    $Failed++
}

# NEWPY_PATH environment variable module resolution check
$EnvModDir = Join-Path $TmpDir "env_mod_repo"
New-Item -ItemType Directory -Force -Path $EnvModDir | Out-Null
Set-Content -Path (Join-Path $EnvModDir "envhelper.np") -Value @"
GREETING = "from_newpy_path"
def twice(n: int) -> int
    return n * 2
end
"@ -Encoding UTF8

$prevNewpyPath = $env:NEWPY_PATH
$env:NEWPY_PATH = $EnvModDir
try {
    Run-Inline "newpy_path_resolution" @"
import envhelper
print(envhelper.GREETING, envhelper.twice(21))
"@ @(
        "from_newpy_path 42"
    )
} finally {
    $env:NEWPY_PATH = $prevNewpyPath
}

# Negative test: --emit-stub without --shared
$stubErr = & $Compiler (Join-Path $Root "examples\hello.np") --emit-stub -o (Join-Path $TmpDir "bad_stub.exe") 2>&1 | Out-String
if ($LASTEXITCODE -ne 0 -and $stubErr -like "*'--emit-stub' requires '--shared'*") {
    Write-Host "[PASS] emit_stub_without_shared_rejected (rejected as expected)" -ForegroundColor Green
    $Passed++
} else {
    Write-Host "[FAIL] emit_stub_without_shared_rejected" -ForegroundColor Red
    $Failed++
}

# =========================================================================
# Milestone 9: try/catch/raise, bytes, Deep Equality, Defaults, chr/ord
# =========================================================================

Run-NewPyFile (Join-Path $Root "examples\bytes_and_try.np") "example: bytes_and_try.np" @(
    'bytes_and_try ok: b"NP\x00\x01\xff" [INFO] ready'
)

Run-Inline "try_catch_semantics_and_control_flow" @"
def divide_checked(a: int, b: int) -> int
    try
        if b < 0
            raise "negative divisor"
        end
        return a // b
    catch err
        if err == "negative divisor"
            return -1
        end
        return -999
    end
end

# Nested try/catch + break/continue inside try
acc = 0
for i in range(5)
    try
        if i == 1
            continue
        end
        if i == 3
            try
                raise "inner"
            catch inner_e
                assert(inner_e == "inner")
            end
        end
        if i == 4
            break
        end
        acc += i
    catch
        acc += 100
    end
end

# Catch runtime IndexError, KeyError, ZeroDivisionError
hits = []
xs = [10, 20]
try
    v = xs[99]
    hits.append("nope")
catch e1
    assert("IndexError" in e1)
    hits.append("idx")
end

d = {"a": 1}
try
    v2 = d["missing"]
    hits.append("nope")
catch e2
    assert("KeyError" in e2)
    hits.append("key")
end

assert(divide_checked(10, 2) == 5)
assert(divide_checked(10, 0) == -999)
assert(divide_checked(10, -3) == -1)
assert(acc == 5)
assert(hits == ["idx", "key"])
print("try_ok")
"@ @(
    "try_ok"
)

Run-Inline "bytes_operations_and_binary_io" @"
import fs

raw = b"ABC\x00\xff"
assert(len(raw) == 5 and raw.len() == 5)
assert(raw[0] == 65 and raw[3] == 0 and raw[-1] == 255)
assert(0 in raw and 255 in raw and 99 not in raw)
assert(b"BC\x00" in raw and b"\xff\x00" not in raw)

# Slicing, reverse, concat, iteration
sub = raw[1:4]
assert(sub == b"BC\x00")
rev = raw[::-1]
assert(rev == b"\xff\x00CBA")
combined = b"X" + sub
assert(combined == b"XBC\x00" and combined != b"XBC")

sum_bytes = 0
for b in b"\x01\x02\x03\x04"
    sum_bytes += b
end
assert(sum_bytes == 10)

# Constructors, mutation, extend, hex
empty_b = bytes()
zero4 = bytes(4)
assert(len(empty_b) == 0 and len(zero4) == 4 and zero4[2] == 0)
zero4[1] = 10
zero4[1] += 5
zero4.append(254)
assert(zero4 == b"\x00\x0f\x00\x00\xfe")

from_list = bytes([72, 105])
from_list.extend(b"!")
assert(from_list.to_str() == "Hi!")
assert(from_list.to_hex() == "486921")
assert(bytes_from_hex("486921") == b"Hi!")

# Out-of-range byte assignment caught cleanly
caught_val = False
try
    zero4[0] = 300
catch ve
    assert("ValueError" in ve)
    caught_val = True
end
assert(caught_val)

# Binary roundtrip via fs
bfile = "$TmpForward/m9_bin.dat"
fs.write_bytes(bfile, raw)
read_back = fs.read_bytes(bfile)
assert(read_back == raw)
assert(fs.remove(bfile))
print("bytes_ok")
"@ @(
    "bytes_ok"
)

Run-Inline "deep_equality_defaults_and_chr_ord" @"
import os

# Nested deep list & dict equality
a = [[1, 2], [3, 4]]
b = [[1, 2], [3, 4]]
c = [[1, 2], [3, 5]]
assert(a == b and a != c)

d1 = {"x": [1, 2], "y": [3]}
d2 = {"y": [3], "x": [1, 2]}
d3 = {"x": [1, 2], "y": [9]}
assert(d1 == d2 and d1 != d3)

# Default parameters in functions & class __init__ / methods
def greet(name: str, prefix: str = "Hi", punct: str = "!") -> str
    return f"{prefix}, {name}{punct}"
end

class Config
    host: str
    port: int
    def __init__(self, host: str = "127.0.0.1", port: int = 8080)
        self.host = host
        self.port = port
    end
    def url(self, scheme: str = "http") -> str
        return f"{scheme}://{self.host}:{self.port}"
    end
end

cfg1 = Config()
cfg2 = Config("localhost", 9000)
assert(greet("Ada") == "Hi, Ada!")
assert(greet("Ada", "Hello", ".") == "Hello, Ada.")
assert(cfg1.url() == "http://127.0.0.1:8080")
assert(cfg2.url("https") == "https://localhost:9000")

# chr / ord (ASCII + UTF-8) + os.capture
assert(chr(90) == "Z" and ord("Z") == 90)
assert(ord(chr(0x1F680)) == 0x1F680)
rc, out = os.capture("echo m9_ok")
assert(rc == 0 and "m9_ok" in out)
print("m9_extras_ok")
"@ @(
    "m9_extras_ok"
)

Expect-CompileError "try_colon_rejected" @"
try:
    x = 1
catch err
    print(err)
end
"@ "do not use ':'"

Expect-CompileError "raise_non_str_rejected" @"
raise 123
"@ "expected 'str', got 'int'"

Expect-CompileError "non_default_after_default_rejected" @"
def f(a: int = 1, b: int) -> int
    return a + b
end
"@ "follows default parameter"

Expect-CompileError "invalid_bytes_hex_escape_rejected" @"
x = b"\xZZ"
"@ "invalid hex digit"

# =========================================================================
# Milestone 10: Recursive Enums + Structured Data (json, toml, csv)
# =========================================================================

Run-NewPyFile (Join-Path $Root "examples\data_formats.np") "example: data_formats.np" @(
    "data_formats ok: NewPy 127.0.0.1 2"
)

Run-Inline "recursive_enum_str_and_eq" @"
enum Expr
    Num(int)
    Add(Expr, Expr)
    Neg(Expr)
end

e1 = Expr.Add(Expr.Num(10), Expr.Neg(Expr.Num(3)))
e2 = Expr.Add(Expr.Num(10), Expr.Neg(Expr.Num(3)))
e3 = Expr.Add(Expr.Num(10), Expr.Neg(Expr.Num(4)))
assert(e1 == e2 and e1 != e3)
print(str(e1))
"@ @(
    "Expr.Add(Expr.Num(10), Expr.Neg(Expr.Num(3)))"
)

Run-Inline "stdlib_json_full" @"
import json

raw = '{"n": null, "b": false, "i": -42, "f": 1.5e2, "s": "hi\\n\\"u\\u3042\\uD83D\\uDE80", "a": [1, true, {}]}'
v = json.parse(raw)
assert(json.get_int(v, "i") == -42)
assert(json.get_float(v, "f") == 150.0)
assert(not json.get_bool(v, "b", True))
nopt = json.get(v, "n")
assert(nopt != None)
if nopt != None
    assert(json.is_null(nopt))
end
s_got = json.get_str(v, "s")
assert("hi\n\"u" in s_got and chr(0x3042) in s_got and chr(0x1F680) in s_got)

arr = json.get(v, "a")
assert(arr != None)
if arr != None
    first = json.at(arr, 0)
    assert(first != None)
    if first != None
        assert(json.as_float(first) == 1.0)
    end
end

compact = json.stringify(v)
pretty = json.stringify(v, 2)
assert(json.parse(compact) == v)
assert(json.parse(pretty) == v)
assert("\n" in pretty)

jpath = "$TmpForward/m10_test.json"
json.dump(jpath, v)
assert(json.load(jpath) == v)

bad_cases = ["", "[1, 2,]", "01", "{\"a\": 1} extra", "\"unterminated"]
caught = 0
for bad in bad_cases
    try
        ignored = json.parse(bad)
    catch err
        assert("JsonError" in err)
        caught += 1
    end
end
assert(caught == len(bad_cases))
print("json_ok")
"@ @(
    "json_ok"
)

Run-Inline "stdlib_json_hardening" @"
import json
import err

# 1. Lone low surrogate rejected with JsonError kind
caught_low = ""
try
    v_low = json.parse("\"\\uDC00\"")
catch e
    caught_low = e
end
assert(err.is_kind(caught_low, "JsonError"))

# 2. Nesting depth limit
deep = "[" * 16 + "0" + "]" * 16
assert(json.try_parse(deep, 8).is_err())
assert(json.try_parse(deep, 32).is_ok())

# 3. Non-finite floats rejected in stringify
nan_val = 0.0 / 0.0
inf_val = 1.0 / 0.0
caught_nan = False
try
    s_nan = json.stringify(json.Json.Float(nan_val))
catch e
    caught_nan = err.is_kind(e, "JsonError")
end
assert(caught_nan)

caught_inf = False
try
    s_inf = json.stringify(json.Json.Float(inf_val))
catch e
    caught_inf = err.is_kind(e, "JsonError")
end
assert(caught_inf)

# 4. Big integer promotes to Float instead of clamping to INT64_MAX; -0 preserves Float
big_v = json.parse("99999999999999999999")
assert(json.as_int(big_v) == None)
assert(json.as_float(big_v) != None)

neg_zero = json.parse("-0")
assert(json.as_int(neg_zero) == None)
assert(json.as_float(neg_zero) == 0.0)

max_i64 = json.parse("9223372036854775807")
assert(json.as_int(max_i64) == 9223372036854775807)
print("json_hardening_ok")
"@ @(
    "json_hardening_ok"
)

Run-Inline "stdlib_toml_full" @"
import toml

doc = toml.parse("\n".join([
    '# config',
    'name = "newpy"',
    'hex_val = 0xff_00',
    'bin_val = 0b1010_0101',
    'oct_val = 0o755',
    "lit = 'C:\\path\\to\\file'",
    'inline = { x = 1, y = 2.5 }',
    'nums = [',
    '  1, # first',
    '  2,',
    ']',
    '',
    '[db.primary]',
    'enabled = true',
    'port = 5432',
    '',
    '[[plugins]]',
    'name = "alpha"',
    '[[plugins]]',
    'name = "beta"',
]))

assert(toml.get_str(doc, "name") == "newpy")
assert(toml.get_int(doc, "hex_val") == 0xff00)
assert(toml.get_int(doc, "bin_val") == 0b10100101)
assert(toml.get_int(doc, "oct_val") == 493)
assert(toml.get_str(doc, "lit") == "C:\\path\\to\\file")
assert(toml.get_int(doc, "inline.x") == 1)
assert(toml.get_float(doc, "inline.y") == 2.5)
assert(toml.get_bool(doc, "db.primary.enabled"))
assert(toml.get_int(doc, "db.primary.port") == 5432)
assert(toml.get_int(doc, "db.missing", 99) == 99)

plugs = toml.get(doc, "plugins")
assert(plugs != None)
if plugs != None
    parr = toml.as_array(plugs)
    assert(parr != None)
    if parr != None
        assert(len(parr) == 2 and toml.get_str(parr[1], "name") == "beta")
    end
end

# Round-trip simple document via stringify/dump/load
simple = toml.parse("title = \"ok\"\n[net]\nport = 8080\n")
tpath = "$TmpForward/m10_test.toml"
toml.dump(tpath, simple)
assert(toml.load(tpath) == simple)

caught_toml = False
try
    ignored = toml.parse("[unclosed")
catch err
    assert("TomlError" in err)
    caught_toml = True
end
assert(caught_toml)
print("toml_ok")
"@ @(
    "toml_ok"
)

Run-Inline "stdlib_csv_full" @"
import csv

src = "id,label,desc\r\n1,a,\"hello, world\"\r\n2,b,\"line1\nline2\"\r\n3,c,\"quote \"\"x\"\"\"\r\n"
rows = csv.parse(src)
assert(len(rows) == 4)
assert(rows[1][2] == "hello, world")
assert(rows[2][2] == "line1\nline2")
assert(rows[3][2] == "quote \"x\"")

dicts = csv.parse_dicts(src)
assert(len(dicts) == 3 and dicts[0]["id"] == "1" and dicts[2]["desc"] == "quote \"x\"")

cpath = "$TmpForward/m10_test.csv"
csv.dump(cpath, rows, ";")
assert(csv.load(cpath, ";") == rows)

caught_csv = False
try
    ignored = csv.parse("a,\"unclosed")
catch err
    assert("CsvError" in err)
    caught_csv = True
end
assert(caught_csv)
print("csv_ok")
"@ @(
    "csv_ok"
)

# =========================================================================
# Milestone 11: Networking (std/net & std/http)
# =========================================================================

Run-NewPyFile (Join-Path $Root "examples\net_and_http.np") "example: net_and_http.np" @(
    "net_and_http ok: hello-udp q=newpy%20lang&v=1%2B2"
)

Run-Inline "stdlib_net_tcp_udp_dns" @"
import net

# DNS resolution
addrs = net.resolve("localhost")
assert(len(addrs) >= 1)
assert(net.resolve("127.0.0.1") == ["127.0.0.1"])

caught_dns = False
try
    ignored = net.resolve("")
catch err
    assert("NetError" in err)
    caught_dns = True
end
assert(caught_dns)

# TCP loopback: lines, binary bytes with NUL, nodelay, peer/local info, shutdown_write
srv = net.tcp_listen("127.0.0.1", 0)
assert(srv.is_open() and srv.local_addr() == "127.0.0.1" and srv.local_port() > 0)

cli = net.tcp_connect("127.0.0.1", srv.local_port(), 5000)
cli.set_nodelay(True)
srv_conn = srv.accept()

assert(cli.peer_port() == srv.local_port())
assert(srv_conn.peer_addr() == "127.0.0.1" and srv_conn.peer_port() == cli.local_port())

cli.send_all(b"line1\nline2\n\x00\xff")
cli.shutdown_write()

assert(srv_conn.recv_line() == "line1\n")
assert(srv_conn.recv_line() == "line2\n")
assert(srv_conn.recv_all() == b"\x00\xff")
assert(srv_conn.recv_line() == "")

# Timeout exception check
srv_conn.set_timeout(80)
caught_tmo = False
try
    b_tmo = srv_conn.recv(16)
    # Wait: cli did shutdown_write(), so reuse a second silent stream for timeout
catch err
    caught_tmo = True
end
srv_conn.close()
cli.close()

cli2 = net.tcp_connect("127.0.0.1", srv.local_port(), 5000)
srv_conn2 = srv.accept()
srv_conn2.set_timeout(80)
caught_tmo = False
try
    ignored_b = srv_conn2.recv(16)
catch err
    assert("NetError" in err)
    caught_tmo = True
end
assert(caught_tmo)

srv_conn2.close()
cli2.close()
assert(not cli2.is_open())
srv.close()

# Closed-socket op raises NetError
caught_closed = False
try
    srv.accept()
catch err
    assert("NetError" in err)
    caught_closed = True
end
assert(caught_closed)

# UDP loopback: binary payload + timeout
u_rx = net.udp_bind("127.0.0.1", 0)
u_tx = net.udp_open()
sent_n = u_tx.send_to(b"udp\x00\xff", "127.0.0.1", u_rx.local_port())
assert(sent_n == 5)
payload, rhost, rport = u_rx.recv_from(1024)
assert(payload == b"udp\x00\xff" and rhost == "127.0.0.1" and rport == u_tx.local_port())

u_rx.set_timeout(80)
caught_udp_tmo = False
try
    ignored_u = u_rx.recv_from(64)
catch err
    assert("NetError" in err)
    caught_udp_tmo = True
end
assert(caught_udp_tmo)

u_tx.close()
u_rx.close()
print("net_ok")
"@ @(
    "net_ok"
)

# HTTP loopback server + WinHTTP/POSIX client integration test
$httpSrvSrc = Join-Path $TmpDir "http_test_srv.np"
$httpSrvExe = Join-Path $TmpDir "http_test_srv.exe"
$httpCliSrc = Join-Path $TmpDir "http_test_cli.np"
$httpCliExe = Join-Path $TmpDir "http_test_cli.exe"
$httpPortFile = Join-Path $TmpDir "http_test_port.txt"
$httpPortTmp = Join-Path $TmpDir "http_test_port.tmp"

Set-Content -Path $httpSrvSrc -Encoding UTF8 -Value @"
import net
import fs
import json

def send_http_bytes(conn: net.TcpStream, status_line: str, extra_hdrs: str, body: bytes) -> void
    hdr = f"HTTP/1.1 {status_line}\r\nContent-Length: {len(body)}\r\nConnection: close\r\n"
    if extra_hdrs != ""
        hdr += extra_hdrs
    end
    hdr += "\r\n"
    conn.send_str(hdr)
    if len(body) > 0
        conn.send_all(body)
    end
end

def main() -> int
    a = args()
    if len(a) < 3
        return 2
    end
    tmp_path = a[1]
    port_path = a[2]

    srv = net.tcp_listen("127.0.0.1", 0)
    fs.write_file(tmp_path, str(srv.local_port()))
    fs.rename(tmp_path, port_path)

    while True
        conn = srv.accept()
        conn.set_timeout(5000)
        req_line = conn.recv_line()
        if req_line == ""
            conn.close()
            continue
        end
        parts = req_line.strip().split(" ")
        target = "/"
        if len(parts) >= 2
            target = parts[1]
        end

        hdrs: dict[str, str] = {}
        while True
            hline = conn.recv_line()
            if hline == "" or hline == "\r\n" or hline == "\n"
                break
            end
            ci = hline.find(":")
            if ci > 0
                k = hline[:ci].strip().lower()
                v = hline[ci + 1:].strip()
                hdrs[k] = v
            end
        end

        body = bytes(0)
        if "content-length" in hdrs
            need = int(hdrs["content-length"])
            while len(body) < need
                chunk = conn.recv(need - len(body))
                if len(chunk) == 0
                    break
                end
                body.extend(chunk)
            end
        end

        if target == "/hello?name=NewPy"
            send_http_bytes(conn, "200 OK", "Content-Type: text/plain\r\n", bytes("Hello, NewPy!"))
            conn.close()
        elif target == "/data.json"
            send_http_bytes(conn, "200 OK", "Content-Type: application/json\r\n", bytes("{\"items\":[1,2,3]}"))
            conn.close()
        elif target == "/echo-json"
            parsed = json.parse(body.to_str())
            custom = ""
            if "x-custom" in hdrs
                custom = hdrs["x-custom"]
            end
            resp_obj = json.Json.Object({
                "ok": json.Json.Bool(True),
                "header": json.Json.Str(custom),
                "echo": parsed,
            })
            send_http_bytes(conn, "200 OK", f"Content-Type: application/json\r\nX-Echo: {custom}\r\n", bytes(json.stringify(resp_obj)))
            conn.close()
        elif target == "/binary"
            send_http_bytes(conn, "200 OK", "Content-Type: application/octet-stream\r\n", b"\x00\x01\x02\xff\xfehello")
            conn.close()
        elif target == "/missing"
            send_http_bytes(conn, "404 Not Found", "Content-Type: text/plain\r\n", bytes("not found"))
            conn.close()
        elif target == "/quit"
            send_http_bytes(conn, "200 OK", "Content-Type: text/plain\r\n", bytes("bye"))
            conn.close()
            srv.close()
            break
        else
            send_http_bytes(conn, "400 Bad Request", "Content-Type: text/plain\r\n", bytes("bad"))
            conn.close()
        end
    end
    return 0
end
"@

Set-Content -Path $httpCliSrc -Encoding UTF8 -Value @"
import http
import json

def main() -> int
    a = args()
    if len(a) < 2
        return 2
    end
    port = int(a[1])

    q = http.build_query({"name": "NewPy"})
    r1 = http.get(f"http://127.0.0.1:{port}/hello?{q}")
    assert(r1.status == 200 and r1.ok and r1.text() == "Hello, NewPy!")

    jdata = http.get_json(f"http://127.0.0.1:{port}/data.json")
    arr = json.get(jdata, "items")
    assert(arr != None)

    payload = json.Json.Object({"lang": json.Json.Str("NewPy"), "ver": json.Json.Int(11)})
    r2 = http.post_json(f"http://127.0.0.1:{port}/echo-json", payload, {"X-Custom": "winhttp-ok"})
    assert(r2.status == 200 and r2.ok)
    assert(r2.header("X-Echo") == "winhttp-ok")
    j2 = r2.json()
    assert(json.get_bool(j2, "ok"))
    assert(json.get_str(j2, "header") == "winhttp-ok")
    assert(json.get(j2, "echo") == payload)

    r3 = http.get(f"http://127.0.0.1:{port}/binary")
    assert(r3.status == 200 and r3.content == b"\x00\x01\x02\xff\xfehello")

    r4 = http.get(f"http://127.0.0.1:{port}/missing")
    assert(r4.status == 404 and not r4.ok and r4.body == "not found")

    assert(http.url_encode("a b+c/d") == "a%20b%2Bc%2Fd")

    caught_bad = False
    try
        ignored = http.get("://bad")
    catch err
        assert("HttpError" in err)
        caught_bad = True
    end
    assert(caught_bad)

    rq = http.get(f"http://127.0.0.1:{port}/quit")
    assert(rq.status == 200 and rq.body == "bye")
    print("http_ok")
    return 0
end
"@

& $Compiler $httpSrvSrc -o $httpSrvExe
$srvCompileExit = $LASTEXITCODE
& $Compiler $httpCliSrc -o $httpCliExe
$cliCompileExit = $LASTEXITCODE

if ($srvCompileExit -ne 0 -or $cliCompileExit -ne 0) {
    Write-Host "[FAIL] stdlib_http_client_and_json (compilation failed: srv=$srvCompileExit cli=$cliCompileExit)" -ForegroundColor Red
    $Failed++
} else {
    if (Test-Path $httpPortFile) { Remove-Item -Force $httpPortFile }
    if (Test-Path $httpPortTmp) { Remove-Item -Force $httpPortTmp }
    $srvProc = $null
    try {
        $srvProc = Start-Process -FilePath $httpSrvExe -ArgumentList @($httpPortTmp, $httpPortFile) -PassThru -WindowStyle Hidden
        $deadline = (Get-Date).AddSeconds(10)
        while (-not (Test-Path $httpPortFile) -and (Get-Date) -lt $deadline) {
            Start-Sleep -Milliseconds 30
        }
        if (-not (Test-Path $httpPortFile)) {
            Write-Host "[FAIL] stdlib_http_client_and_json (server did not write port file)" -ForegroundColor Red
            $Failed++
        } else {
            $boundPort = (Get-Content -Path $httpPortFile -Raw).Trim()
            $cliOut = & $httpCliExe $boundPort
            $cliEc = $LASTEXITCODE
            if ($cliEc -ne 0) {
                Write-Host "[FAIL] stdlib_http_client_and_json (client exited with $cliEc)" -ForegroundColor Red
                $Failed++
            } else {
                Assert-Eq $cliOut @("http_ok") "stdlib_http_client_and_json"
            }
        }
    } finally {
        if ($srvProc -and -not $srvProc.HasExited) {
            Stop-Process -Id $srvProc.Id -Force -ErrorAction SilentlyContinue
        }
    }
}

# =========================================================================
# Milestone 12: Extern FFI Structs, Fixed Arrays, Buffers & C Callbacks
# =========================================================================

Run-NewPyFile (Join-Path $Root "examples\ffi_structs_and_callbacks.np") "example: ffi_structs_and_callbacks.np" @(
    "ffi_structs_and_callbacks ok: [42, 17, 10, -5]"
)

Run-Inline "ffi_struct_layout_and_msvc_c_abi" @"
import ffi

struct AbiPoint
    x: i32
    y: i32
end

struct AbiRect
    l: i32
    t: i32
    r: i32
    b: i32
end

struct AbiVec3
    x: f32
    y: f32
    z: f32
end

struct AbiMixed
    a: u8
    b: i32
    c: u8
    d: i64
end

struct Packet
    hdr: AbiPoint
    tag: u8[8]
    scores: i32[3]
end

struct WithDefaults
    a: i32 = 7
    ok: bool = True
    label: str = "init"
end

extern
    def np_abi_add_point(a: AbiPoint, b: AbiPoint) -> AbiPoint
    def np_abi_expand_rect(r: AbiRect, pad: i32) -> AbiRect
    def np_abi_scale_vec3(v: AbiVec3, s: f32) -> AbiVec3
    def np_abi_check_mixed(m: ptr) -> i64
    def np_abi_invoke_point_cb(p: AbiPoint, cb: ptr) -> i32
end

def cb_transform_point(p: AbiPoint) -> AbiPoint
    return AbiPoint(p.x * 2 + 1, p.y - 3)
end

# 1. Exact MSVC struct sizes & padding
assert(sizeof(AbiPoint) == 8)
assert(sizeof(AbiRect) == 16)
assert(sizeof(AbiVec3) == 12)
assert(sizeof(AbiMixed) == 24)
assert(sizeof(Packet) == 28)

# 2. 8-byte struct pass/return by value against real MSVC C function
p1 = AbiPoint(10, 20)
p2 = AbiPoint(5, -3)
psum = np_abi_add_point(p1, p2)
assert(psum.x == 15 and psum.y == 17 and psum == AbiPoint(15, 17))
assert(str(psum) == "AbiPoint(x=15, y=17)")

# 3. 16-byte struct param + sret return against MSVC C function
r0 = AbiRect(10, 20, 100, 200)
r1 = np_abi_expand_rect(r0, 5)
assert(r1 == AbiRect(5, 15, 105, 205))
assert(r0 == AbiRect(10, 20, 100, 200))

# 4. 12-byte float struct param + sret return against MSVC C function
v0 = AbiVec3(1.5, -2.0, 4.0)
v1 = np_abi_scale_vec3(v0, 2.0)
assert(v1.x == 3.0 and v1.y == -4.0 and v1.z == 8.0)

# 5. Pointer mutation & C alignment offsets
mx = AbiMixed(3, -10, 5, 42)
chk = np_abi_check_mixed(addr_of(mx))
assert(chk == 3 + (-10) * 10 + 5 * 100 + 42 * 1000)
assert(mx.a == 9 and mx.b == -42 and mx.c == 77 and mx.d == 123456789)

# 6. C callback receiving and returning 8-byte struct by value
cb_res = np_abi_invoke_point_cb(AbiPoint(4, 10), fn_ptr(cb_transform_point))
assert(cb_res == 907)

# 7. Nested structs, fixed arrays, negative index, OOB catch, copy/write_to/from_ptr, defaults
pkt = Packet(AbiPoint(1, 2), b"ABC")
pkt.scores[0] = 11
pkt.scores[1] = 22
pkt.scores[-1] = 33
assert(pkt.hdr == AbiPoint(1, 2) and pkt.tag[0] == 65 and pkt.tag[2] == 67 and pkt.tag[3] == 0)
assert(len(pkt.scores) == 3 and pkt.scores[2] == 33)
pkt.hdr.x += 9
assert(pkt.hdr.x == 10)

caught_oob = False
try
    bad = pkt.scores[9]
catch err
    assert("IndexError" in err)
    caught_oob = True
end
assert(caught_oob)

raw_buf = ffi.buffer(sizeof(Packet))
pkt.write_to(raw_buf.ptr())
pkt_clone = Packet.from_ptr(raw_buf.ptr())
assert(pkt_clone == pkt and pkt.copy() == pkt)

wd = WithDefaults()
assert(wd.a == 7 and wd.ok and wd.label == "init")
wd2 = WithDefaults(99, False, "custom")
assert(wd2.a == 99 and not wd2.ok and wd2.label == "custom")

print("ffi_struct_abi_ok")
"@ @(
    "ffi_struct_abi_ok"
)

Run-Inline "ffi_buffers_and_qsort_callback" @"
import ffi

extern def qsort(base: ptr, num: u64, width: u64, cmp: ptr) -> void

def cmp_i64_asc(a: ptr, b: ptr) -> i32
    va = ffi.read_i64(a)
    vb = ffi.read_i64(b)
    if va < vb
        return -1
    end
    if va > vb
        return 1
    end
    return 0
end

# 1. Buffer all widths + C strings
b = ffi.buffer(64)
b.write_i8(-12, 0)
b.write_u8(250, 1)
b.write_i16(-3200, 2)
b.write_u16(60000, 4)
b.write_i32(-123456, 8)
b.write_u32(4000000000, 12)
b.write_i64(-9000000000000, 16)
b.write_f32(1.5, 24)
b.write_f64(3.125, 32)
b.write_cstr("NewPy!", 40)

assert(b.read_i8(0) == -12 and b.read_u8(1) == 250)
assert(b.read_i16(2) == -3200 and b.read_u16(4) == 60000)
assert(b.read_i32(8) == -123456 and b.read_u32(12) == 4000000000)
assert(b.read_i64(16) == -9000000000000)
assert(b.read_f32(24) == 1.5 and b.read_f64(32) == 3.125)
assert(b.read_cstr(40) == "NewPy!")

# 2. Manual alloc / realloc / copy / ptr_add / ptr_diff / read_bytes / free
raw = ffi.alloc(16)
ffi.write_cstr(raw, "hello", 16)
raw = ffi.realloc(raw, 32)
p2 = ffi.ptr_add(raw, 5)
assert(ffi.ptr_diff(p2, raw) == 5)
ffi.write_bytes(p2, b" world\x00")
assert(ffi.read_cstr(raw) == "hello world")
chunk = ffi.read_bytes(raw, 5)
assert(chunk == b"hello")
ffi.free(raw)

# 3. out_ptr + cstr_ptr
op = ffi.out_ptr()
cs = "ptr-check"
op.write_ptr(ffi.cstr_ptr(cs))
assert(ffi.read_cstr(op.read_ptr()) == "ptr-check")

# 4. Non-fatal dlopen + dlsym
k32 = ffi.dlopen("kernel32.dll")
assert(k32 != None)
assert(ffi.dlsym(k32, "GetTickCount64") != None)
ffi.dlclose(k32)
assert(ffi.dlopen("does_not_exist_99999.dll") == None)

# 5. qsort i64 array via fn_ptr callback
arr = ffi.buffer(5 * sizeof(i64))
vals = [50, -10, 999, 0, 7]
for i in range(len(vals))
    arr.write_i64(vals[i], i * 8)
end
qsort(arr.ptr(), 5, sizeof(i64), fn_ptr(cmp_i64_asc))
assert(arr.read_i64(0) == -10 and arr.read_i64(8) == 0 and arr.read_i64(32) == 999)

print("ffi_buffers_ok")
"@ @(
    "ffi_buffers_ok"
)

# Shared DLL + --emit-stub with FFI Structs (both 8B value & >8B sret)
$stubStDir = Join-Path $TmpDir "stub_struct_pkg"
$stubHostDir = Join-Path $TmpDir "stub_struct_host"
New-Item -ItemType Directory -Force -Path $stubStDir | Out-Null
New-Item -ItemType Directory -Force -Path $stubHostDir | Out-Null

$stubDllSrc = Join-Path $stubStDir "geom_src.np"
$stubDllOut = Join-Path $stubStDir "geom_mod.dll"
$stubHostSrc = Join-Path $stubHostDir "host.np"
$stubHostExe = Join-Path $stubHostDir "host.exe"

Set-Content -Path $stubDllSrc -Encoding UTF8 -Value @"
struct Box2
    w: i32
    h: i32
end

struct Big4
    a: i64
    b: i64
    c: i32
    d: i32
end

export def box_area(b: Box2) -> i32
    return b.w * b.h
end

export def make_big4(base: i32) -> Big4
    return Big4(base, base * 2, base + 3, base + 4)
end
"@

& $Compiler $stubDllSrc --shared --emit-stub -o $stubDllOut | Out-Null
$stubEc = $LASTEXITCODE
Set-Content -Path $stubHostSrc -Encoding UTF8 -Value @"
import geom_mod

b = geom_mod.Box2(6, 7)
assert(geom_mod.box_area(b) == 42)
big = geom_mod.make_big4(10)
assert(big.a == 10 and big.b == 20 and big.c == 13 and big.d == 14)
print("stub_struct_ok")
"@

if ($stubEc -ne 0 -or -not (Test-Path (Join-Path $stubStDir "geom_mod.np"))) {
    Write-Host "[FAIL] ffi_struct_shared_dll_and_stub (DLL/stub compile failed)" -ForegroundColor Red
    $Failed++
} else {
    & $Compiler $stubHostSrc -I $stubStDir -o $stubHostExe
    if ($LASTEXITCODE -ne 0) {
        Write-Host "[FAIL] ffi_struct_shared_dll_and_stub (host compile failed)" -ForegroundColor Red
        $Failed++
    } else {
        $hostOut = & $stubHostExe
        if ($LASTEXITCODE -ne 0) {
            Write-Host "[FAIL] ffi_struct_shared_dll_and_stub (host exit $LASTEXITCODE)" -ForegroundColor Red
            $Failed++
        } else {
            Assert-Eq $hostOut @("stub_struct_ok") "ffi_struct_shared_dll_and_stub"
        }
    }
}

Expect-CompileError "struct_colon_rejected" @"
struct Bad:
    x: i32
end
"@ "do not use ':'"

Expect-CompileError "recursive_struct_rejected" @"
struct Node
    val: i32
    next: Node
end
"@ "recursive struct 'Node' has infinite size"

Expect-CompileError "fn_ptr_unannotated_rejected" @"
def f(x)
    return x
end
p = fn_ptr(f)
"@ "explicit type annotations"

# =========================================================================
# Milestone 13: Regular Expressions (std/re)
# =========================================================================

Run-NewPyFile (Join-Path $Root "examples\regex_demo.np") "example: regex_demo.np" @(
    "regex_demo ok: 10:x 20:y"
)

Run-Inline "stdlib_re_full" @"
import re

# 1. Anchored match_start / full_match vs search + span/groups
m1 = re.match_start("foo", "foobar")
assert(m1 != None)
if m1 != None
    assert(m1.group(0) == "foo" and m1.span() == (0, 3))
end
assert(re.match_start("bar", "foobar") == None)
assert(re.full_match("\\d+", "12345") != None)
assert(re.full_match("\\d+", "123a") == None)

m2 = re.search("(\\w+):(\\d{2,4})", "id=ab:1234;")
assert(m2 != None)
if m2 != None
    assert(m2.group(0) == "ab:1234" and m2.groups() == ["ab", "1234"])
    assert(m2.start(1) == 3 and m2.stop(1) == 5)
end

# 2. Character classes, negation, shorthands, word boundaries
assert(re.search("[^0-9]+", "123abc456") != None)
mw = re.search("\\bcat\\b", "scatter cat dog")
assert(mw != None)
if mw != None
    assert(mw.start() == 8 and mw.stop() == 11)
end
assert(re.search("\\bcat\\b", "scatter") == None)

# 3. Greedy vs lazy quantifiers + alternation + non-capturing groups
mg = re.search("<.*>", "<a><b>")
ml = re.search("<.*?>", "<a><b>")
assert(mg != None and ml != None)
if mg != None
    assert(mg.group(0) == "<a><b>")
end
if ml != None
    assert(ml.group(0) == "<a>")
end

ma = re.search("(?:http|https)://([a-z.]+)", "url=https://example.org/x")
assert(ma != None)
if ma != None
    assert(ma.groups() == ["example.org"])
end

# 4. Flags: IGNORECASE, MULTILINE, DOTALL
assert(re.search("hello", "HeLLo", re.IGNORECASE) != None)
assert(re.search("a.b", "a\nb") == None)
assert(re.search("a.b", "a\nb", re.DOTALL) != None)
ml_hits = re.find_all("^\\w+", "one\ntwo\nthree", re.MULTILINE)
assert(len(ml_hits) == 3 and ml_hits[1].group(0) == "two")

# 5. sub (with count & backrefs), split (with maxsplit), escape, zero-length guard
assert(re.sub("\\d+", "#", "a1 b22 c333", 2) == "a# b# c333")
assert(re.split(":+", "a:b::c:::d", 2) == ["a", "b", "c:::d"])
esc = re.escape("a.b+c(d)?")
assert(re.search(esc, "x a.b+c(d)? y") != None)
zl = re.find_all("a*", "bb")
assert(len(zl) == 3)

# 6. Invalid patterns raise RegexError
bad_pats = ["(unclosed", "[z-a]", "*bad", "trailing\\"]
caught = 0
for p in bad_pats
    try
        ignored = re.compile(p)
    catch err
        assert("RegexError" in err)
        caught += 1
    end
end
assert(caught == len(bad_pats))

print("re_ok")
"@ @(
    "re_ok"
)

# =========================================================================
# Milestone 14: Dynamic SQLite3 Database (std/db)
# =========================================================================

Run-NewPyFile (Join-Path $Root "examples\sqlite_demo.np") "example: sqlite_demo.np" @(
    "sqlite_demo ok: Ada Grace"
)

Run-Inline "stdlib_db_sqlite_full" @"
import db
import fs

db_path = "$TmpForward/m14_test.sqlite"
if fs.exists(db_path)
    fs.remove(db_path)
end

# 1. File-backed persistence across close & reopen
c1 = db.open(db_path)
assert(c1.is_open())
c1.execute("CREATE TABLE items (id INTEGER PRIMARY KEY, name TEXT, qty INTEGER, price REAL, data BLOB, opt TEXT);")
c1.execute(
    "INSERT INTO items (name, qty, price, data, opt) VALUES (?, ?, ?, ?, ?);",
    [db.Str("widget"), db.Int(5), db.Float(12.25), db.Bytes(b"\x00\x01\xfe\xff"), db.Null()]
)
assert(c1.last_insert_id() == 1 and c1.changes() == 1)
c1.close()
assert(not c1.is_open())

c2 = db.open(db_path)
r = c2.query_one("SELECT id, name, qty, price, data, opt FROM items WHERE name = ?;", [db.Str("widget")])
assert(r != None)
if r != None
    assert(r.get_int("id") == 1 and r.get_int("qty") == 5)
    assert(r.get_float("price") == 12.25)
    assert(r.get_bytes("data") == b"\x00\x01\xfe\xff")
    assert(r.is_null("opt"))
    d = r.as_dict()
    assert(d["name"] == db.Str("widget") and d["qty"] == db.Int(5))
end
assert(c2.query_one("SELECT * FROM items WHERE name = ?;", [db.Str("missing")]) == None)

# 2. Invalid SQL raises DbError cleanly
caught_sql = False
try
    c2.execute("SELECT * FROM no_such_table;")
catch err
    assert("DbError" in err)
    caught_sql = True
end
assert(caught_sql)
c2.close()

# 3. Missing custom SQLite library raises DbError
caught_lib = False
try
    bad = db.open(":memory:", "nonexistent_sqlite_99999.dll")
catch err
    assert("DbError" in err)
    caught_lib = True
end
assert(caught_lib)

fs.remove(db_path)
print("db_ok")
"@ @(
    "db_ok"
)

Run-Inline "stdlib_db_hardening_and_batches" @"
import db
import fs

db_path = "$TmpForward/db_harden_main.sqlite"
bk_path = "$TmpForward/db_harden_backup.sqlite"
for p in [db_path, bk_path, db_path + "-wal", db_path + "-shm"]
    if fs.exists(p)
        fs.remove(p)
    end
end

with db.open(db_path) as conn
    assert(len(conn.sqlite_version()) > 0)
    conn.set_busy_timeout(2000)
    _wal = conn.enable_wal()
    conn.enable_foreign_keys(True)

    # 1. Hardening: empty/comment SQL, multi-statement rejection with params, exec_script, drain execute
    assert(conn.execute("", []) == 0)
    assert(len(conn.query("-- comment only")) == 0)
    assert(conn.try_execute("SELECT 1; SELECT 2;", []).is_err())
    _ = conn.execute("SELECT 1 UNION ALL SELECT 2", [])

    conn.exec_script("""
        CREATE TABLE parents (id INTEGER PRIMARY KEY, name TEXT NOT NULL);
        CREATE TABLE children (
            id INTEGER PRIMARY KEY,
            parent_id INTEGER NOT NULL REFERENCES parents(id),
            label TEXT,
            active INTEGER,
            score REAL,
            raw BLOB
        );
    """)

    # 2. Schema introspection
    assert(conn.table_exists("parents") and conn.table_exists("children"))
    assert(not conn.table_exists("missing_tbl"))
    tbls = conn.tables()
    assert("parents" in tbls and "children" in tbls)
    cols = conn.columns("children")
    assert("parent_id" in cols and "raw" in cols)

    # 3. FK enforcement
    assert(conn.try_execute("INSERT INTO children (parent_id, label) VALUES (?, ?)", [db.Int(999), db.Str("orphan")]).is_err())

    # 4. execute_many + Statement reuse + next_row streaming
    n_ins = conn.execute_many(
        "INSERT INTO parents (name) VALUES (?)",
        [[db.Str("p1")], [db.Str("p2")], [db.Str("p3")]]
    )
    assert(n_ins == 3)
    assert(conn.total_changes() >= 3)

    with conn.prepare("INSERT INTO children (parent_id, label, active, score, raw) VALUES (:pid, @lbl, `$act, ?, ?)") as st
        assert(st.param_count() == 5)
        _n1 = st.bind_named({"pid": db.Int(1), "lbl": db.Str("c1"), "act": db.Bool(True)}).bind_at(4, db.Float(9.5)).bind_at(5, db.Bytes(b"\x00\xab")).execute()
        _n2 = st.reset().bind_named({":pid": db.Int(2), "@lbl": db.Str("c2"), "`$act": db.Bool(False)}).bind_at(4, db.Null()).bind_at(5, db.Null()).execute()
    end

    # 5. Named queries, Row helpers, scalar_*
    r1 = conn.query_one_named("SELECT * FROM children WHERE label = :lbl", {"lbl": db.Str("c1")})
    assert(r1 != None)
    if r1 != None
        assert(r1.has("label") and not r1.has("nope") and r1.len() == 6)
        assert(r1.get_bool("active") == True)
        assert(r1.get_bytes("raw") == b"\x00\xab")
        assert(r1.get_opt_int("parent_id") == 1)
        assert("label=" in str(r1))
    end
    r2 = conn.query_one("SELECT * FROM children WHERE label = ?", [db.Str("c2")])
    assert(r2 != None)
    if r2 != None
        assert(r2.get_opt_float("score") == None)
        assert(r2.get_bytes("raw", b"def") == b"def")
    end

    assert(conn.scalar_float("SELECT score FROM children WHERE label = ?", [db.Str("c1")]) == 9.5)
    assert(conn.scalar_bool("SELECT active FROM children WHERE label = ?", [db.Str("c1")]) == True)
    assert(conn.scalar_bytes("SELECT raw FROM children WHERE label = ?", [db.Str("c1")]) == b"\x00\xab")

    # Stream rows with Statement.next_row()
    with conn.prepare("SELECT label FROM children ORDER BY id") as qst
        s1 = qst.next_row()
        s2 = qst.next_row()
        s3 = qst.next_row()
        assert(s1 != None and s1.get_str("label") == "c1")
        assert(s2 != None and s2.get_str("label") == "c2")
        assert(s3 == None)
    end

    # 6. Nested transaction (inner savepoint rolls back, outer commits)
    assert(not conn.in_transaction())
    outer_tx = fn() -> void
        assert(conn.in_transaction())
        conn.execute("INSERT INTO parents (name) VALUES (?)", [db.Str("outer_keep")])
        try
            inner_tx = fn() -> void
                conn.execute("INSERT INTO parents (name) VALUES (?)", [db.Str("inner_drop")])
                raise "inner_boom"
            end
            conn.transaction(inner_tx)
        catch _e
            _ = 0
        end
    end
    conn.transaction(outer_tx)
    assert(not conn.in_transaction())
    assert(conn.scalar_int("SELECT COUNT(*) FROM parents WHERE name = ?", [db.Str("outer_keep")]) == 1)
    assert(conn.scalar_int("SELECT COUNT(*) FROM parents WHERE name = ?", [db.Str("inner_drop")]) == 0)

    # 7. Online backup
    conn.backup_to(bk_path)
end

# 8. open_readonly & open_uri on backup
with db.open_readonly(bk_path) as ro
    assert(ro.scalar_int("SELECT COUNT(*) FROM parents") == 4)
    assert(ro.try_execute("INSERT INTO parents (name) VALUES (?)", [db.Str("nope")]).is_err())
end

with db.open_uri(f"file:{bk_path}?mode=ro", readonly=True) as uconn
    assert(uconn.scalar_int("SELECT COUNT(*) FROM children") == 2)
end

for p in [db_path, bk_path, db_path + "-wal", db_path + "-shm"]
    if fs.exists(p)
        fs.remove(p)
    end
end
print("db_batches_ok")
"@ @(
    "db_batches_ok"
)

# Milestone 15: Everyday Language Ergonomics
Run-NewPyFile (Join-Path $Root "examples\ergonomics_demo.np") "example: ergonomics_demo.np" @(
    "raw: C:\Users\newpy\docs\readme.txt \d+\.\d+",
    "fn: https://example.com:443",
    "fn default: https://local:80",
    "method: HI, NEWPY!!!",
    "struct: localhost 9000 True",
    "squares: [1, 4, 9, 16, 25]",
    "evens: [0, 2, 4, 6, 8]",
    "sums: [22, 33]",
    "sq_map[3]: 9 long_lens: 5 2",
    "opts: 42 -1 -1"
)

Run-Inline "milestone15_ergonomics" @"
# Raw strings
p1 = r"a\nb\tc\d"
p2 = r'x\y\z'
assert(len(p1) == 9 and p1[1] == "\\" and p1[2] == "n")
assert(p2 == "x\\y\\z")

# Keyword arguments with defaults and gaps
def fmt(a: str, b: int = 10, c: str = "end") -> str
    return f"{a}-{b}-{c}"
end
assert(fmt("x") == "x-10-end")
assert(fmt(c="z", a="x") == "x-10-z")
assert(fmt("x", c="z") == "x-10-z")
assert(fmt(b=20, a="x", c="y") == "x-20-y")

# Nested comprehensions, str/dict/bytes iteration
grid = [[r * 10 + c for c in range(3)] for r in range(2)]
assert(grid[0] == [0, 1, 2] and grid[1] == [10, 11, 12])
chars = [ch.upper() for ch in "abc" if ch != "b"]
assert(chars == ["A", "C"])
bvals = [b + 1 for b in b"AB"]
assert(bvals == [66, 67])
dsrc = {"a": 1, "b": 2, "c": 3}
dkeys = [k for k in dsrc if k != "b"]
assert(len(dkeys) == 2 and "a" in dkeys and "c" in dkeys)
drev = {v: k for k, v in [("x", 10), ("y", 20)] if v > 10}
assert(len(drev) == 1 and drev[20] == "y")

# Compound optional narrowing (3-way)
def sum3(a: int?, b: int?, c: int?) -> int
    if a != None and b != None and c != None
        return a + b + c
    end
    return 0
end
assert(sum3(1, 2, 3) == 6 and sum3(1, None, 3) == 0)

print("m15_ok")
"@ @(
    "m15_ok"
)

Expect-CompileError "kwarg_positional_after_keyword" @"
def f(a: int, b: int) -> int
    return a + b
end
x = f(a=1, 2)
"@ "positional argument follows keyword argument"

Expect-CompileError "kwarg_unknown_name" @"
def f(a: int, b: int) -> int
    return a + b
end
x = f(a=1, c=2)
"@ "unexpected keyword argument"

# Milestone 16: Practical Desktop Stdlib Pack (datetime, encoding, cli)
Run-NewPyFile (Join-Path $Root "examples\desktop_pack_demo.np") "example: desktop_pack_demo.np" @(
    "epoch: 1970-01-01T00:00:00Z next: 2026-12-02T09:30:00Z diff: 86400",
    "fmt: 2026/12/01 09:30",
    "b64: SGVsbG8sIE5ld1B5IQ== dec: Hello, NewPy!",
    "sha256(abc): ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
    "hmac: f7bc83f430538424b13298e6aa6fb143ef4d59a14946175997479dbc2d1a3cd8",
    "uuid4 len: 36 v4: 4",
    "cli: True 0.0.0.0 9090 [serve, --literal]"
)

Run-Inline "milestone16_desktop_pack" @"
import datetime
import encoding
import cli

# datetime
dt = datetime.of(2025, 1, 15, 12, 0, 0, utc=True)
assert(dt.iso() == "2025-01-15T12:00:00Z")
assert(dt.add_seconds(3600).hour == 13)
now_u = datetime.utcnow()
assert(now_u.year >= 2024)

# encoding
assert(encoding.base64_encode_str("") == "")
assert(encoding.base64_decode_str("Zm9vYmFy") == "foobar")
assert(encoding.sha256_str("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855")
u1 = encoding.uuid4()
u2 = encoding.uuid4()
assert(len(u1) == 36 and u1 != u2 and u1[8] == "-" and u1[14] == "4")

caught_b64 = False
try
    bad = encoding.base64_decode("!!!")
catch err
    assert("ValueError" in err)
    caught_b64 = True
end
assert(caught_b64)

# cli
cp = cli.CliParser()
cp.flag("debug", short="d", help="Debug mode")
cp.option("out", short="o", default_val="a.out", help="Output file")
r = cp.parse(["-d", "-o", "app.exe", "main.np"])
assert(r.has("debug") and r.get("out") == "app.exe" and r.positionals == ["main.np"])
assert("--debug" in cp.usage("mytool"))

caught_cli = False
try
    bad_r = cp.parse(["--unknown"])
catch err
    assert("CliError" in err)
    caught_cli = True
end
assert(caught_cli)

print("m16_ok")
"@ @(
    "m16_ok"
)

# Milestone 17: Concurrency (std/thread)
Run-NewPyFile (Join-Path $Root "examples\concurrency_demo.np") "example: concurrency_demo.np" @(
    "sums: 5050 20100",
    "mutex counter: 10000",
    "chan: [10, 20, 30] [msg-1, msg-2, msg-3]"
)

Run-Inline "milestone17_concurrency" @"
import thread

def tid_worker(x: int) -> int
    thread.sleep_ms(5)
    return thread.current_id() + x
end

assert(thread.cpu_count() >= 1)
main_tid = thread.current_id()
t = thread.spawn(fn_ptr(tid_worker), 0)
worker_tid = t.join()
assert(worker_tid != main_tid)

# Channel close error handling
ch = thread.IntChannel()
ch.send(7)
ch.close()
assert(ch.is_closed())
assert(ch.recv() == 7)

caught_recv = False
try
    ignored = ch.recv()
catch err
    assert("ChannelError" in err)
    caught_recv = True
end
assert(caught_recv)

caught_send = False
try
    ch.send(8)
catch err
    assert("ChannelError" in err)
    caught_send = True
end
assert(caught_send)
ch.free()

print("m17_ok")
"@ @(
    "m17_ok"
)

# Milestone 18: Native Desktop GUI (std/webview — Edge WebView2)
Run-Inline "milestone18_webview_bridge" @"
import webview

assert(webview.is_available())

got_args: list[str] = []
win_ref: webview.Window? = None

def on_ping(arg: str) -> str
    got_args.append(arg)
    if win_ref != None
        win_ref.close()
    end
    return "pong:" + arg
end

w = webview.Window("NewPy WebView2 Test", width=320, height=200)
win_ref = w
w.bind("ping", fn_ptr(on_ping))
w.set_html("<!doctype html><html><body><script>window.addEventListener('DOMContentLoaded', async () => { await window.ping('hello-from-js'); });</script></body></html>")
w.run()

assert(got_args == ["hello-from-js"])
print("m18_webview_ok")
"@ @(
    "m18_webview_ok"
)

Run-Inline "multiline_strings" @"
s1 = """line1
"quoted"
line3"""
assert(s1 == "line1\n\"quoted\"\nline3")

s2 = '''a
'b'
c'''
assert(s2 == "a\n'b'\nc")

r1 = r"""C:\Users\newpy
\d+\s+"""
assert(r1 == "C:\\Users\\newpy\n\\d+\\s+")

who = "NewPy"
f1 = f"""hello {who}
sum={2 + 3}"""
assert(f1 == "hello NewPy\nsum=5")

print("multiline_ok")
"@ @(
    "multiline_ok"
)

# Milestone 19: --check --json diagnostic mode (for VS Code / LSP)
$chkOk = & $Compiler --check --json (Join-Path $Root "examples\hello.np") 2>&1 | Out-String
if ($LASTEXITCODE -eq 0 -and $chkOk.Trim() -eq "[]") {
    Write-Host "[PASS] milestone19_check_json_ok" -ForegroundColor Green
    $Passed++
} else {
    Write-Host "[FAIL] milestone19_check_json_ok" -ForegroundColor Red
    $Failed++
}

# Milestone 20: Project & Test Tooling (init / build / run / test)
$projDir = Join-Path $TmpDir "m20_proj"
if (Test-Path $projDir) { Remove-Item -Recurse -Force $projDir }
& $Compiler init $projDir | Out-Null
Push-Location $projDir
$projBuild = & $Compiler build 2>&1 | Out-String
$bRc = $LASTEXITCODE
$projTest = & $Compiler test 2>&1 | Out-String
$tRc = $LASTEXITCODE
Pop-Location
if ($bRc -eq 0 -and $tRc -eq 0 -and $projTest -like "*1 passed, 0 failed*") {
    Write-Host "[PASS] milestone20_project_init_build_test" -ForegroundColor Green
    $Passed++
} else {
    Write-Host "[FAIL] milestone20_project_init_build_test" -ForegroundColor Red
    Write-Host "  build($bRc): $projBuild`n  test($tRc): $projTest"
    $Failed++
}

# Milestone 21: Generics
Run-NewPyFile (Join-Path $Root "examples\generics_demo.np") "example: generics_demo.np" @(
    "id: 42 newpy",
    "pair: age 99",
    "boxes: 25 hello",
    "kv: score=100"
)

# Milestone 23: Language Polish (ternary, ??, short-circuit narrowing, sequence builtins)
Run-Inline "milestone23_language_polish" @"
# 1. Ternary conditional expression
def proto(secure: bool) -> str
    return "https" if secure else "http"
end
assert(proto(True) == "https" and proto(False) == "http")
v = 10 if 2 > 1 else 20
assert(v == 10)

# 2. Null-coalescing operator ??
a: str? = None
b: str? = "custom"
assert((a ?? "default") == "default")
assert((b ?? "default") == "custom")
n1: int? = None
n2: int? = 42
assert((n1 ?? 7) == 7 and (n2 ?? 7) == 42)

# 3. Short-circuit optional narrowing inside 'and'
def is_nonempty(s: str?) -> bool
    if s != None and len(s.strip()) > 0
        return True
    end
    return False
end
assert(is_nonempty("hi") and not is_nonempty("   ") and not is_nonempty(None))

# 4. Sequence built-ins: sum, any, all, reversed, enumerate, zip
assert(sum([1, 2, 3, 4]) == 10)
assert(sum([1.5, 2.5]) == 4.0)
assert(any([False, True, False]) and not any([False, False]))
assert(all([True, True]) and not all([True, False]))
assert(reversed([1, 2, 3]) == [3, 2, 1])

enum_out: list[str] = []
for i, w in enumerate(["a", "b", "c"])
    enum_out.append(f"{i}:{w}")
end
assert(enum_out == ["0:a", "1:b", "2:c"])

zip_out: list[str] = []
for k, val in zip(["x", "y"], [10, 20, 30])
    zip_out.append(f"{k}={val}")
end
assert(zip_out == ["x=10", "y=20"])

print("m23_polish_ok")
"@ @(
    "m23_polish_ok"
)

# Milestones 24-26: std/subprocess, std/soup, std/py
Run-NewPyFile (Join-Path $Root "examples\subprocess_soup_py_demo.np") "example: subprocess_soup_py_demo.np" @(
    "subproc: 0 Hello from subprocess!",
    "soup h1: NewPy Soup",
    "soup links: [Alpha & Co=https://example.com/a, Beta=https://example.com/b]",
    "py bridge: 720 NewPy 26"
)

Run-Inline "milestone24_25_26_subproc_soup_py" @"
import subprocess
import soup
import py

# 1. std/subprocess: run, shell, stderr, Popen
r1 = subprocess.shell("echo out_msg & echo err_msg 1>&2")
assert(r1.ok() and "out_msg" in r1.stdout and "err_msg" in r1.stderr)
r2 = subprocess.shell("exit /b 7")
assert(r2.returncode == 7 and not r2.ok())
p = subprocess.Popen(["cmd.exe", "/c", "exit /b 0"])
assert(p.pid() > 0 and p.wait() == 0)

# 2. std/soup: DOM, attributes, CSS selectors
doc = soup.parse("<div id='root' class='box primary'><ul class='list'><li data-k='1'>One</li><li data-k='2'>Two</li></ul><p class='note'>Hi &lt;b&gt;</p></div>")
root = doc.find_by_id("root")
assert(root != None and root.has_class("primary") and not root.has_class("missing"))
lis = doc.select("ul.list > li[data-k]")
assert(len(lis) == 2 and lis[0].text() == "One" and lis[1].attr("data-k") == "2")
li2 = doc.select_one("li[data-k='2']")
assert(li2 != None and li2.text() == "Two")
note = doc.select_one("p.note")
assert(note != None and note.text() == "Hi <b>")
multi = doc.select("li[data-k='1'], p.note")
assert(len(multi) == 2)

# 3. std/py: dynamic CPython bridge
assert(py.is_available())
py.exec("np_test_val = [10, 20, 30]")
lst = py.eval("np_test_val")
assert(lst.len() == 3 and lst.item(1).to_int() == 20)
caught_py = False
try
    bad = py.import_module("nonexistent_module_xyz_999")
catch err
    assert("PyError" in err)
    caught_py = True
end
assert(caught_py)

print("m24_25_26_ok")
"@ @(
    "m24_25_26_ok"
)

# Milestone 27: Native gui.CodeEditor & optional std/scintilla engine
Run-Inline "m27_code_editor_and_scintilla" @"
import gui
import scintilla

win = gui.Window("CodeEditor Test", width=640, height=420)
ed = win.code_editor(x=0, y=0, w=620, h=380)
ed.set_language("newpy")
ed.set_theme("dark")
ed.set_font("Consolas", 11)
ed.set_tab_size(4)
ed.set_text("def add(a: int, b: int) -> int\n    return a + b\nend")

assert(ed.line_count() == 3)
assert(ed.get_line(1) == "def add(a: int, b: int) -> int")
assert(ed.get_line(2) == "    return a + b")

# Goto + insert + undo + redo
ed.goto_line(3, 4)
assert(ed.cursor_line() == 3 and ed.cursor_col() == 4)
ed.insert_text("\n# trailing")
assert(ed.line_count() == 4)
ed.undo()
assert(ed.line_count() == 3)
ed.redo()
assert(ed.line_count() == 4)

# Selection & search
found_ln = ed.find("return")
assert(found_ln == 2)
assert(ed.selected_text() == "return")
ed.clear_search()

# Markers & diagnostics
ed.set_marker(2, 1)
assert(ed.get_marker(2) == 1)
ed.clear_markers()
assert(ed.get_marker(2) == 0)
ed.add_diagnostic(2, 5, 11, 1, "test error")
ed.clear_diagnostics()

# Themes, custom keywords & languages
ed.set_theme("light")
ed.set_theme("monokai")
ed.set_theme("dracula")
ed.set_theme("nord")
ed.set_color("keyword", 0xFF79C6)
ed.set_language("python")
ed.set_language("c")
ed.set_language("js")
ed.set_language("json")
ed.set_language("sql")
ed.set_language("html")
ed.set_custom_keywords(["fn", "let"], ["i64", "str"], "//")
ed.set_read_only(True)
ed.set_show_line_numbers(False)

# Optional std/scintilla API availability check (zero-crash if DLL absent)
sci_avail = scintilla.is_available()
sci_path = scintilla.dll_path()
if sci_avail
    sci = scintilla.create(win.handle, 0, 0, 200, 100)
    assert(sci.is_valid())
    sci.set_language("newpy")
    sci.set_theme("dark")
    sci.set_text("x = 1\ny = 2")
    assert(sci.line_count() == 2)
end

win.close()
print("m27_ok")
"@ @(
    "m27_ok"
)

# Compile-check the Mini-IDE showcase example
$CodeEdDemo = Join-Path $Root "examples\native_code_editor_demo.np"
$CodeEdExe  = Join-Path $TmpDir "native_code_editor_demo.exe"
& $Compiler $CodeEdDemo -o $CodeEdExe
if ($LASTEXITCODE -eq 0 -and (Test-Path $CodeEdExe)) {
    Write-Host "[PASS] example: native_code_editor_demo.np (compiles cleanly)" -ForegroundColor Green
    $Passed++
} else {
    Write-Host "[FAIL] example: native_code_editor_demo.np (compile failed)" -ForegroundColor Red
    $Failed++
}

# Tabbed DockHost groups end-to-end test
Run-Inline "dockhost_tabbed_groups" @"
import gui

win = gui.Window("Tabbed DockHost Test", width=800, height=540)
dock = win.dock_host(0, 0, 800, 540)

# Two panes on left -> tabbed group
p0 = dock.add_pane("Explorer", side="left", size=200)
p1 = dock.add_tab_pane(0, "Outline")
assert(dock.pane_count() == 2)
assert(dock.active_pane("left") == 0)

# Switch active tab on left
dock.select_pane(1)
assert(dock.active_pane("left") == 1)

# Right pane + tabify it into left
p2 = dock.add_pane("Properties", side="right", size=220)
assert(dock.active_pane("right") == 2)
dock.tabify(2, 0)
assert(dock.active_pane("left") == 2)
assert(dock.active_pane("right") == -1)

# Center document tabs
c0 = dock.add_pane("main.np", side="center")
c1 = dock.add_pane("app.np", side="center")
assert(dock.active_pane("center") == 3)
dock.select_pane(4)
assert(dock.active_pane("center") == 4)

# Float and re-dock to bottom
dock.float_pane(1)
dock.dock_pane(1, "bottom")
assert(dock.active_pane("bottom") == 1)

# Close active tab in bottom -> zone becomes empty
dock.close_pane(1)
assert(dock.active_pane("bottom") == -1)
dock.show_pane(1)
assert(dock.active_pane("bottom") == 1)

win.close()
print("dockhost_tabs_ok")
"@ @(
    "dockhost_tabs_ok"
)

# Compile-check upgraded tabbed DockHost showcase example
$DockDemo = Join-Path $Root "examples\native_dock_demo.np"
$DockExe  = Join-Path $TmpDir "native_dock_demo.exe"
& $Compiler $DockDemo -o $DockExe
if ($LASTEXITCODE -eq 0 -and (Test-Path $DockExe)) {
    Write-Host "[PASS] example: native_dock_demo.np (compiles cleanly)" -ForegroundColor Green
    $Passed++
} else {
    Write-Host "[FAIL] example: native_dock_demo.np (compile failed)" -ForegroundColor Red
    $Failed++
}

# Compile-check Help Viewer application + test tree.clear()
$HelpDemo = Join-Path $Root "examples\help_viewer.np"
$HelpExe  = Join-Path $TmpDir "help_viewer.exe"
& $Compiler $HelpDemo -o $HelpExe
if ($LASTEXITCODE -eq 0 -and (Test-Path $HelpExe)) {
    Write-Host "[PASS] example: help_viewer.np (compiles cleanly)" -ForegroundColor Green
    $Passed++
} else {
    Write-Host "[FAIL] example: help_viewer.np (compile failed)" -ForegroundColor Red
    $Failed++
}

# Milestone 28: Windows GUI Subsystem (--windows / /SUBSYSTEM:WINDOWS), std/zip, and std/tui
$WinSubSrc = Join-Path $TmpDir "win_sub_test.np"
$WinSubExe = Join-Path $TmpDir "win_sub_test.exe"
$WinSubOut = Join-Path $TmpDir "win_sub_out.txt"
Set-Content -Path $WinSubSrc -Value @"
import fs
import sys
argv = sys.args()
tag = argv[1] if len(argv) >= 2 else "noarg"
fs.write_text("$($WinSubOut -replace '\\', '\\\\')", "gui_subsystem_ok:" + tag)
"@ -Encoding UTF8
& $Compiler $WinSubSrc --windows -o $WinSubExe
if ($LASTEXITCODE -ne 0 -or -not (Test-Path $WinSubExe)) {
    Write-Host "[FAIL] windows_subsystem_build (compile failed)" -ForegroundColor Red
    $Failed++
} else {
    # Inspect PE Optional Header Subsystem field (offset: e_lfanew + 4(PE) + 20(COFF) + 68(Subsystem))
    $peBytes = [System.IO.File]::ReadAllBytes($WinSubExe)
    $peOff = [BitConverter]::ToInt32($peBytes, 0x3C)
    $subsys = [BitConverter]::ToUInt16($peBytes, $peOff + 4 + 20 + 68)
    if (Test-Path $WinSubOut) { Remove-Item -Force $WinSubOut }
    $proc = Start-Process -FilePath $WinSubExe -ArgumentList "arg42" -Wait -PassThru
    $runCode = $proc.ExitCode
    $written = if (Test-Path $WinSubOut) { (Get-Content $WinSubOut -Raw).Trim() } else { "" }
    if ($subsys -eq 2 -and $runCode -eq 0 -and $written -eq "gui_subsystem_ok:arg42") {
        Write-Host "[PASS] windows_subsystem_pe_and_exec (Subsystem=2 WINDOWS_GUI)" -ForegroundColor Green
        $Passed++
    } else {
        Write-Host "[FAIL] windows_subsystem_pe_and_exec (subsys=$subsys rc=$runCode out='$written')" -ForegroundColor Red
        $Failed++
    }
}

# Reject --windows combined with --shared
$WinBadOut = & $Compiler $WinSubSrc --windows --shared -o (Join-Path $TmpDir "bad_win.dll") 2>&1 | Out-String
if ($LASTEXITCODE -ne 0 -and $WinBadOut -like "*cannot combine '--windows' with '--shared'*") {
    Write-Host "[PASS] windows_with_shared_rejected (rejected as expected)" -ForegroundColor Green
    $Passed++
} else {
    Write-Host "[FAIL] windows_with_shared_rejected" -ForegroundColor Red
    $Failed++
}

# std/zip full test (CRC-32, DEFLATE, STORE, zip_dir, unzip)
Run-Inline "stdlib_zip_full" @"
import zip
import fs

# Standard IEEE 802.3 CRC-32 test vector: crc32(b"123456789") == 0xCBF43926 (3421780262)
assert(zip.crc32(bytes("123456789")) == 3421780262)

zpath = "build\\test_out\\m28_test.zip"
zw = zip.create(zpath)
big = "The quick brown fox jumps over the lazy dog! 1234567890\n" * 40
zw.add_text("big.txt", big, compress=True)
zw.add_text("sub/note.txt", "nested entry", compress=True)
zw.add_bytes("raw.bin", bytes([10, 20, 30, 0, 255, 128]), compress=False)
zw.close()

zr = zip.open(zpath)
assert(zr.count() == 3)
assert(zr.has("big.txt") and zr.has("sub/note.txt") and not zr.has("missing.txt"))
inf = zr.info("big.txt")
assert(inf.method == 8 and inf.compressed_size < inf.size)
assert(zr.read_text("big.txt") == big)
assert(zr.read_text("sub/note.txt") == "nested entry")
rb = zr.read_bytes("raw.bin")
assert(len(rb) == 6 and rb[0] == 10 and rb[4] == 255)
zr.close()

# Test zip_dir & unzip round-trip on examples/help_docs
dir_zip = "build\\test_out\\m28_docs.zip"
out_dir = "build\\test_out\\m28_unzipped"
zip.zip_dir("examples\\help_docs", dir_zip)
zip.unzip(dir_zip, out_dir)
assert(fs.is_file(out_dir + "\\index.html"))
assert(fs.is_file(out_dir + "\\05_markdown_guide.md"))
assert("NewPy Developer Handbook" in fs.read_text(out_dir + "\\index.html"))

print("zip_ok")
"@ @(
    "zip_ok"
)

# Cross-verify our generated zip with PowerShell Expand-Archive AND read a PowerShell-created zip (dynamic Huffman)!
$PsExpandDir = Join-Path $TmpDir "m28_ps_expand"
if (Test-Path $PsExpandDir) { Remove-Item -Recurse -Force $PsExpandDir }
Expand-Archive -Path (Join-Path $TmpDir "m28_docs.zip") -DestinationPath $PsExpandDir -Force
$PsMadeZip = Join-Path $TmpDir "m28_ps_made.zip"
if (Test-Path $PsMadeZip) { Remove-Item -Force $PsMadeZip }
Compress-Archive -Path (Join-Path $Root "examples\help_docs\*") -DestinationPath $PsMadeZip -Force
if (Test-Path (Join-Path $PsExpandDir "index.html")) {
    Run-Inline "stdlib_zip_powershell_interop" @"
import zip
zr = zip.open("build\\test_out\\m28_ps_made.zip")
assert(zr.has("index.html") and zr.has("03_gui.html"))
assert("Native Win32 GUI" in zr.read_text("03_gui.html"))
zr.close()
print("zip_interop_ok")
"@ @(
        "zip_interop_ok"
    )
} else {
    Write-Host "[FAIL] stdlib_zip_powershell_interop (Expand-Archive failed)" -ForegroundColor Red
    $Failed++
}

# std/tui headless Screen, diff-rendering, Unicode, Rect, Event & widgets test
Run-Inline "stdlib_tui_screen_and_widgets" @"
import tui

scr = tui.Screen(64, 18)
scr.box(0, 0, 64, 18, "NewPy TUI", tui.CYAN, "", double_border=True)
scr.tabs(1, 1, 62, ["Overview", "Metrics", "Logs"], 1)
scr.progress_bar(2, 3, 40, 50, tui.BRIGHT_GREEN, "", "OK")
scr.sparkline(2, 4, 10, [10, 30, 60, 90, 40, 80], tui.BRIGHT_CYAN)
scr.list_view(2, 5, 24, 6, ["Alpha", "Beta", "Gamma"], 1, "Items")
scr.table(28, 5, 34, 8, ["Key", "Val"], [["A", "1"], ["B", "2"]], 0, "Data")
scr.text_input(2, 12, 24, "hello", 5, True, "type...")
scr.status_bar(17, "Ready", "v2")

# Clipping test
scr.clip(2, 14, 5, 1)
scr.put(2, 14, "ABCDEFGHIJ", tui.WHITE)
scr.reset_clip()

txt = scr.to_plain_text()
assert("NewPy TUI" in txt)
assert("50% OK" in txt)
assert("> Beta" in txt)
assert("Data" in txt)
assert("Ready" in txt)
assert("ABCDE" in txt and not ("ABCDEF" in txt))

# Minimal diff-rendering verification: 2nd identical frame emits far fewer bytes than 1st!
frame1 = scr.render_to_string()
frame2 = scr.render_to_string()
assert(len(frame1) > 200 and len(frame2) < len(frame1) // 4)

# Unicode width & Rect hit-testing
assert(tui.str_width("abc") == 3)
assert(tui.str_width("日本語") == 6)
r = tui.Rect(10, 5, 20, 10)
assert(r.contains(10, 5) and r.contains(29, 14) and not r.contains(30, 14))
l, ri = r.split_h(8)
assert(l.w == 8 and ri.x == 18 and ri.w == 12)

# Event helpers & TrueColor
ev = tui.Event("mouse", "", "down", "left", 15, 8)
assert(ev.is_mouse("down") and ev.is_click("left") and r.contains(ev.x, ev.y))
assert(tui.fg_rgb(10, 20, 30) == "38;2;10;20;30")
assert(tui.bg_rgb(1, 2, 3) == "48;2;1;2;3")
w, h = tui.size()
assert(w > 0 and h > 0)
print("tui_ok")
"@ @(
    "tui_ok"
)

# Compile-check zip_demo.np and tui_dashboard_demo.np
Run-NewPyFile (Join-Path $Root "examples\zip_demo.np") "example: zip_demo.np" $null

$TuiDemo = Join-Path $Root "examples\tui_dashboard_demo.np"
$TuiExe  = Join-Path $TmpDir "tui_dashboard_demo.exe"
& $Compiler $TuiDemo -o $TuiExe
if ($LASTEXITCODE -eq 0 -and (Test-Path $TuiExe)) {
    Write-Host "[PASS] example: tui_dashboard_demo.np (compiles cleanly)" -ForegroundColor Green
    $Passed++
} else {
    Write-Host "[FAIL] example: tui_dashboard_demo.np (compile failed)" -ForegroundColor Red
    $Failed++
}

# Polished Canvas API & BMP export test
Run-Inline "canvas_polished_api_and_export" @"
import gui
import fs

win = gui.Window("Canvas Polish Test", width=400, height=300)
cv = win.canvas(0, 0, 400, 300)
win.fill(cv.hwnd())

def draw(w: int, h: int) -> void
    cv.clear(gui.rgb(15, 23, 42))
    cv.set_antialias(True)
    cv.set_dash("dash")
    cv.set_line_cap("round")
    cv.set_line_join("round")
    cv.set_linear_gradient(0.0, 0.0, 200.0, 120.0, gui.rgb(14, 165, 233), gui.rgb(99, 102, 241))
    cv.round_rect(10.0, 10.0, 180.0, 90.0, 12.0, True, True)
    cv.arc(210.0, 10.0, 100.0, 100.0, 0.0, 180.0)
    cv.pie(210.0, 120.0, 100.0, 100.0, -90.0, 120.0, True, True)
    cv.closed_curve([(20.0, 140.0), (100.0, 130.0), (120.0, 220.0), (30.0, 230.0)], 0.5, True, True)
    cv.clip_rect(0.0, 0.0, 400.0, 300.0)
    cv.text_aligned("Hello Canvas", 10.0, 10.0, 180.0, 90.0, gui.rgb(255, 255, 255), "center", "middle")
    cv.reset_clip()
end

cv.on_paint(fn_ptr(draw))
cv.set_font("Segoe UI", 14.0, bold=True)
tw, th = cv.measure_text("Hello Canvas")
assert(tw > 20.0 and th > 8.0)

bmp_path = "build\\test_out\\canvas_test_snap.bmp"
ok = cv.save_bmp(bmp_path)
assert(ok and fs.is_file(bmp_path) and fs.file_size(bmp_path) > 1000)

win.close()
print("canvas_polish_ok")
"@ @(
    "canvas_polish_ok"
)

$CanvasDemo = Join-Path $Root "examples\native_canvas_demo.np"
$CanvasExe  = Join-Path $TmpDir "native_canvas_demo.exe"
& $Compiler $CanvasDemo -o $CanvasExe
if ($LASTEXITCODE -eq 0 -and (Test-Path $CanvasExe)) {
    Write-Host "[PASS] example: native_canvas_demo.np (compiles cleanly)" -ForegroundColor Green
    $Passed++
} else {
    Write-Host "[FAIL] example: native_canvas_demo.np (compile failed)" -ForegroundColor Red
    $Failed++
}

$GuiDemo = Join-Path $Root "examples\gui_controls_demo.np"
$GuiDemoExe = Join-Path $TmpDir "gui_controls_demo.exe"
& $Compiler $GuiDemo -o $GuiDemoExe
if ($LASTEXITCODE -eq 0 -and (Test-Path $GuiDemoExe)) {
    Write-Host "[PASS] example: gui_controls_demo.np (compiles cleanly)" -ForegroundColor Green
    $Passed++
} else {
    Write-Host "[FAIL] example: gui_controls_demo.np (compile failed)" -ForegroundColor Red
    $Failed++
}
$WvShowcase = Join-Path $Root "examples\webview_showcase.np"
& $Compiler $WvShowcase --check 2>&1 | Out-Null
if ($LASTEXITCODE -eq 0) {
    $Passed++
    Write-Host "[PASS] example: webview_showcase.np (compiles cleanly)" -ForegroundColor Green
} else {
    Write-Host "[FAIL] example: webview_showcase.np (compile failed)" -ForegroundColor Red
    $Failed++
}
$McpDemo = Join-Path $Root "examples\mcp_server_demo.np"
& $Compiler $McpDemo --check 2>&1 | Out-Null
if ($LASTEXITCODE -eq 0) {
    $Passed++
    Write-Host "[PASS] example: mcp_server_demo.np (compiles cleanly)" -ForegroundColor Green
} else {
    Write-Host "[FAIL] example: mcp_server_demo.np (compile failed)" -ForegroundColor Red
    $Failed++
}

# Polished std/net end-to-end test
Run-Inline "stdlib_net_polished" @"
import net

# 1. Hostname, IPv4/IPv6 checks, host:port join/split
assert(len(net.hostname()) > 0)
assert(net.is_ipv4("127.0.0.1") and not net.is_ipv4("::1") and not net.is_ipv4("not-an-ip"))
assert(net.is_ipv6("::1") and net.is_ipv6("2001:db8::1") and not net.is_ipv6("127.0.0.1"))
assert(net.join_host_port("127.0.0.1", 8080) == "127.0.0.1:8080")
assert(net.join_host_port("::1", 8080) == "[::1]:8080")
h1, p1 = net.split_host_port("127.0.0.1:8080")
h2, p2 = net.split_host_port("[::1]:9000")
assert(h1 == "127.0.0.1" and p1 == 8080)
assert(h2 == "::1" and p2 == 9000)
assert(len(net.resolve_one("localhost")) > 0)

# 2. accept_timeout (None on timeout, TcpStream on connect) + peek + recv_exact + recv_until + poll
srv = net.tcp_listen("127.0.0.1", 0)
port = srv.local_port()
nobody = srv.accept_timeout(20)
assert(nobody == None)

cli = net.tcp_connect("127.0.0.1", port)
cli.set_keepalive(True)
cli.set_nodelay(True)
conn_opt = srv.accept_timeout(500)
assert(conn_opt != None)
if conn_opt != None
    cli.send_str("HEAD / HTTP/1.1\r\n\r\nBODY1234")
    assert(conn_opt.wait_readable(500))
    ready = net.poll_readable([conn_opt.fd(), srv.fd()], 100)
    assert(len(ready) == 1 and ready[0] == conn_opt.fd())

    # Peek does not consume bytes
    pk = conn_opt.peek(4)
    assert(pk.to_str() == "HEAD")
    hdr = conn_opt.recv_until(b"\r\n\r\n")
    assert(hdr.to_str() == "HEAD / HTTP/1.1\r\n\r\n")
    body = conn_opt.recv_exact(8)
    assert(body.to_str() == "BODY1234")

    # recv_exact raises NetError on unexpected EOF
    cli.close()
    caught_eof = False
    try
        ignored = conn_opt.recv_exact(4)
    catch err
        assert("NetError" in err)
        caught_eof = True
    end
    assert(caught_eof)
    conn_opt.close()
end
srv.close()

# 3. UDP broadcast option, wait_readable, recv_str_from
u1 = net.udp_bind("127.0.0.1", 0)
u2 = net.udp_open()
u2.set_broadcast(True)
u2.send_str_to("net-polish-udp", "127.0.0.1", u1.local_port())
assert(u1.wait_readable(500))
msg, rhost, rport = u1.recv_str_from()
assert(msg == "net-polish-udp" and rport > 0)
u1.close()
u2.close()

print("net_polish_ok")
"@ @(
    "net_polish_ok"
)

Run-Inline "stdlib_net_hardening" @"
import net
import time

# 1. Real multi-fd poll_readable (ready fd is second, must not stall on first idle fd) & poll_writable
srv_idle = net.tcp_listen("127.0.0.1", 0)
srv_act = net.tcp_listen("127.0.0.1", 0)
cli = net.tcp_connect("127.0.0.1", srv_act.local_port())
t0 = time.monotonic_ms()
ready = net.poll_readable([srv_idle.fd(), srv_act.fd()], 2000)
elapsed = time.monotonic_ms() - t0
assert(len(ready) == 1 and ready[0] == srv_act.fd())
assert(elapsed < 1000)
wready = net.poll_writable([cli.fd()], 500)
assert(len(wready) == 1 and wready[0] == cli.fd())

srv_conn = srv_act.accept()
assert(len(cli.local_endpoint()) > 0 and len(cli.peer_endpoint()) > 0)

# 2. Chunked recv_until with >4KB payload + trailing bytes preserved
big = ("A" * 6000) + "\r\n\r\nTAIL"
cli.send_str(big)
hdr = srv_conn.recv_until(b"\r\n\r\n")
assert(len(hdr) == 6004)
tail = srv_conn.recv_exact(4)
assert(tail.to_str() == "TAIL")

# 3. Non-blocking try_recv (None when idle, data when sent, b"" on EOF) & try_send & timeouts
srv_conn.set_nonblocking(True)
assert(srv_conn.try_recv(64) == None)
sent_n = cli.try_send(b"ping")
assert(sent_n != None and sent_n == 4)
assert(srv_conn.wait_readable(500))
got = srv_conn.try_recv(64)
assert(got != None and got.to_str() == "ping")
cli.shutdown()
assert(srv_conn.wait_readable(500))
eof_b = srv_conn.try_recv(64)
assert(eof_b != None and len(eof_b) == 0)

cli.close()
srv_conn.close()
srv_act.close()
srv_idle.close()

# 4. split_host_port & join_host_port validation + is_ip
assert(net.is_ip("127.0.0.1") and net.is_ip("::1") and not net.is_ip("bad-ip"))
bad_addrs = ["2001:db8::1", "host:99999", "host:-1", "host:abc", "host:", "noport"]
for bad in bad_addrs
    caught = False
    try
        _h, _p = net.split_host_port(bad)
    catch e
        assert("NetError" in e)
        caught = True
    end
    assert(caught)
end

# 5. udp_open_v6
u6 = net.udp_open_v6()
assert(u6.is_open())
u6.close()

print("net_hardening_ok")
"@ @(
    "net_hardening_ok"
)

Run-Inline "stdlib_net_batch1" @"
import net

# 1. TcpListener.try_accept (non-blocking)
srv = net.tcp_listen("127.0.0.1", 0)
srv.set_nonblocking(True)
assert(srv.try_accept() == None)
cli = net.tcp_connect("127.0.0.1", srv.local_port())
assert(srv.wait_readable(1000))
conn = srv.try_accept()
assert(conn != None)
if conn != None
    cli.send_str("hello")
    assert(conn.wait_readable(1000))
    assert(conn.bytes_available() >= 5)
    assert(conn.recv_str(5) == "hello")
    conn.set_recv_buffer_size(65536)
    conn.set_send_buffer_size(65536)
    conn.set_ttl(64)
    conn.set_linger(True, 0)
    conn.close()
end
cli.close()
srv.close()

# 2. Connected UDP + try_recv_from + tuning
u_srv = net.udp_bind("127.0.0.1", 0)
u_srv.set_nonblocking(True)
assert(u_srv.try_recv_from(64) == None)

u_cli = net.udp_open()
u_cli.connect("127.0.0.1", u_srv.local_port())
assert(u_cli.peer_addr() == "127.0.0.1")
assert(u_cli.peer_port() == u_srv.local_port())
assert(len(u_cli.peer_endpoint()) > 0)
u_cli.send_str("ping")
assert(u_srv.wait_readable(1000))
pkt = u_srv.try_recv_from(64)
assert(pkt != None)
if pkt != None
    data, host, port = pkt
    assert(data.to_str() == "ping")
    u_srv.send_str_to("pong", host, port)
end
u_cli.set_nonblocking(True)
assert(u_cli.wait_readable(1000))
assert(u_cli.bytes_available() >= 4)
assert(u_cli.recv_str(64) == "pong")
assert(u_cli.try_recv(64) == None)
u_cli.set_ttl(64)
u_cli.set_recv_buffer_size(32768)
u_cli.set_send_buffer_size(32768)
u_cli.close()
u_srv.close()

# 3. DNS & IP helpers
v4s = net.resolve_v4("localhost")
assert(len(v4s) >= 1)
assert(net.is_loopback("127.0.0.1"))
assert(net.is_loopback("::1"))
assert(not net.is_loopback("8.8.8.8"))
assert(net.is_private("10.0.0.1"))
assert(net.is_private("172.16.5.4"))
assert(net.is_private("192.168.1.1"))
assert(net.is_private("fc00::1"))
assert(not net.is_private("8.8.8.8"))
rdns = net.try_reverse_dns("127.0.0.1")
assert(rdns.is_ok() or rdns.is_err())

print("net_batch1_ok")
"@ @(
    "net_batch1_ok"
)

Run-Inline "stdlib_net_batch2" @"
import net
import thread

# 1. Stateful Poller
p = net.poller()
srv = net.tcp_listen("127.0.0.1", 0)
p.add(srv.fd(), read=True, write=False)
assert(p.count() == 1)
assert(len(p.wait(20)) == 0)

cli = net.tcp_connect("127.0.0.1", srv.local_port())
evs = p.wait(1000)
assert(len(evs) == 1 and evs[0].fd == srv.fd() and evs[0].readable)

conn = srv.accept()
p.add(conn.fd(), read=True, write=False)
assert(p.count() == 2)
cli.send_str("hi")
evs2 = p.wait(1000)
found_conn = False
for ev in evs2
    if ev.fd == conn.fd() and ev.readable
        found_conn = True
    end
end
assert(found_conn)
assert(conn.recv_str(2) == "hi")

p.modify(conn.fd(), read=True, write=True)
evs3 = p.wait(1000)
found_wr = False
for ev in evs3
    if ev.fd == conn.fd() and ev.writable
        found_wr = True
    end
end
assert(found_wr)

cli.close()
p.modify(conn.fd(), read=True, write=False)
evs4 = p.wait(1000)
found_eof = False
for ev in evs4
    if ev.fd == conn.fd() and (ev.readable or ev.closed)
        found_eof = True
    end
end
assert(found_eof)

assert(p.remove(conn.fd()))
assert(not p.remove(conn.fd()))
assert(p.count() == 1)
conn.close()
srv.close()
p.close()

# 2. BufferedStream & length-prefixed framing
srv2 = net.tcp_listen("127.0.0.1", 0)
cli2 = net.tcp_connect("127.0.0.1", srv2.local_port())
sconn = srv2.accept()
bs = net.buffered(sconn, 64)

cli2.send_str("line1\nline2\r\nEXACT1234")
assert(bs.read_line() == "line1\n")
assert(bs.buffered() > 0)
assert(bs.read_until(b"\r\n").to_str() == "line2\r\n")
assert(bs.read_exact(5).to_str() == "EXACT")
assert(bs.read(4).to_str() == "1234")

# Empty frame, large frame, and clean EOF
cli2.send_frame(b"")
f0 = bs.recv_frame()
assert(f0 != None and len(f0) == 0)

big = bytes("X" * 3000)
cli2.send_frame(big)
f1 = bs.recv_frame()
assert(f1 != None and len(f1) == 3000)

cli2.close()
assert(bs.recv_frame() == None)
bs.close()
srv2.close()

# 3. UDP multicast membership & options
us = net.udp_bind("0.0.0.0", 0)
us.set_multicast_ttl(1)
us.set_multicast_loop(True)
us.join_multicast("239.255.42.99", "127.0.0.1")
us.leave_multicast("239.255.42.99", "127.0.0.1")
us.close()

# 4. TcpListener.serve (max_connections=2)
srv3 = net.tcp_listen("127.0.0.1", 0)
p3 = srv3.local_port()
f3 = fn() -> void
    for _i in range(2)
        c = net.tcp_connect("127.0.0.1", p3)
        c.send_frame(b"ping")
        resp = c.recv_frame()
        assert(resp != None and resp.to_str() == "pong")
        c.close()
    end
end
t3 = thread.spawn_fn(f3)
h3 = fn(c: net.TcpStream) -> void
    msg = c.recv_frame()
    assert(msg != None and msg.to_str() == "ping")
    c.send_frame(b"pong")
end
srv3.serve(h3, max_connections=2)
_ = t3.join()
srv3.close()

# 5. TcpListener.serve_threaded (max_connections=2)
srv4 = net.tcp_listen("127.0.0.1", 0)
p4 = srv4.local_port()
f4 = fn() -> void
    for _i in range(2)
        c = net.tcp_connect("127.0.0.1", p4)
        c.send_frame(b"hello")
        resp = c.recv_frame()
        assert(resp != None and resp.to_str() == "hello")
        c.close()
    end
end
t4 = thread.spawn_fn(f4)
h4 = fn(c: net.TcpStream) -> void
    msg = c.recv_frame()
    if msg != None
        c.send_frame(msg)
    end
end
srv4.serve_threaded(h4, max_connections=2)
_ = t4.join()
srv4.close()

print("net_batch2_ok")
"@ @(
    "net_batch2_ok"
)

Run-Inline "stdlib_net_batch3" @"
import net
import thread

# 1. try_tls_connect to unused port returns Err
unused_srv = net.tcp_listen("127.0.0.1", 0)
unused_port = unused_srv.local_port()
unused_srv.close()
r_fail = net.try_tls_connect("127.0.0.1", unused_port, timeout_ms=500)
assert(r_fail.is_err())

# 2. tls_upgrade on plaintext server returning garbage throws TlsError and closes original TcpStream
plain_srv = net.tcp_listen("127.0.0.1", 0)
plain_port = plain_srv.local_port()
f_plain = fn() -> void
    c = plain_srv.accept()
    c.send_str("NOT TLS\r\n")
    c.close()
end
t_plain = thread.spawn_fn(f_plain)
raw = net.tcp_connect("127.0.0.1", plain_port, timeout_ms=2000)
raw.set_timeout(2000)
caught_tls = False
try
    _ts = net.tls_upgrade(raw, "localhost", verify=False)
catch e
    caught_tls = True
end
assert(caught_tls)
assert(not raw.is_open())
_ = t_plain.join()
plain_srv.close()

# 3. tls_upgrade on already-closed TcpStream throws NetError
caught_closed = False
try
    _ts2 = net.tls_upgrade(raw, "localhost", verify=False)
catch e
    caught_closed = True
end
assert(caught_closed)

print("net_batch3_ok")
"@ @(
    "net_batch3_ok"
)

# Offline localhost TLS echo server E2E test using .NET SslStream + self-signed cert
if ($Filter -eq "" -or "stdlib_net_tls_e2e" -like "*$Filter*") {
$tlsPortFile = Join-Path $TmpDir "tls_e2e_port.txt"
if (Test-Path $tlsPortFile) { Remove-Item $tlsPortFile -Force }
if (Test-Path "$tlsPortFile.tmp") { Remove-Item "$tlsPortFile.tmp" -Force }
$tlsJob = Start-Job -ScriptBlock {
    param($PortFile)
    $ErrorActionPreference = "Stop"
    $rsa = [System.Security.Cryptography.RSA]::Create(2048)
    $req = [System.Security.Cryptography.X509Certificates.CertificateRequest]::new(
        "CN=localhost", $rsa,
        [System.Security.Cryptography.HashAlgorithmName]::SHA256,
        [System.Security.Cryptography.RSASignaturePadding]::Pkcs1
    )
    $cert0 = $req.CreateSelfSigned([DateTimeOffset]::UtcNow.AddDays(-1), [DateTimeOffset]::UtcNow.AddDays(1))
    $pfx = $cert0.Export([System.Security.Cryptography.X509Certificates.X509ContentType]::Pfx, "")
    $cert = [System.Security.Cryptography.X509Certificates.X509Certificate2]::new($pfx, "", "Exportable,UserKeySet")

    $listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
    $listener.Start()
    $port = ([System.Net.IPEndPoint]$listener.LocalEndpoint).Port
    [System.IO.File]::WriteAllText("$PortFile.tmp", "$port")
    [System.IO.File]::Move("$PortFile.tmp", $PortFile, $true)

    $deadline = [DateTime]::UtcNow.AddSeconds(25)
    # Handle 3 connections: (1) tls_connect verify=False, (2) tls_upgrade verify=False, (3) try_tls_connect verify=True (rejected)
    for ($i = 0; $i -lt 3; $i++) {
        while (-not $listener.Pending() -and [DateTime]::UtcNow -lt $deadline) {
            Start-Sleep -Milliseconds 20
        }
        if (-not $listener.Pending()) { break }
        $client = $listener.AcceptTcpClient()
        try {
            $ssl = [System.Net.Security.SslStream]::new($client.GetStream(), $false)
            $ssl.AuthenticateAsServer($cert, $false, [System.Security.Authentication.SslProtocols]::Tls12, $false)
            if ($i -eq 0) {
                $buf = New-Object byte[] 4096
                $n = $ssl.Read($buf, 0, $buf.Length)
                if ($n -gt 0) { $ssl.Write($buf, 0, $n); $ssl.Flush() }
                $n2 = $ssl.Read($buf, 0, $buf.Length)
                if ($n2 -gt 0) { $ssl.Write($buf, 0, $n2); $ssl.Flush() }
            } elseif ($i -eq 1) {
                $buf = New-Object byte[] 4096
                $n = $ssl.Read($buf, 0, $buf.Length)
                if ($n -gt 0) { $ssl.Write($buf, 0, $n); $ssl.Flush() }
            }
            $ssl.Dispose()
        } catch {
            # Expected on connection 3 when client rejects untrusted self-signed cert
        } finally {
            $client.Close()
        }
    }
    $listener.Stop()
    $cert.Dispose()
    $cert0.Dispose()
    $rsa.Dispose()
} -ArgumentList $tlsPortFile

$waitDeadline = [DateTime]::UtcNow.AddSeconds(20)
$tlsPort = 0
while ([DateTime]::UtcNow -lt $waitDeadline) {
    if (Test-Path $tlsPortFile) {
        try {
            $rawPort = ([System.IO.File]::ReadAllText($tlsPortFile)).Trim()
            if ($rawPort -match '^\d+$') {
                $tlsPort = [int]$rawPort
                break
            }
        } catch {}
    }
    Start-Sleep -Milliseconds 50
}
if ($tlsPort -gt 0) {
    Run-Inline "stdlib_net_tls_e2e" @"
import net

# 1. tls_connect with verify=False against self-signed localhost server
ts = net.tls_connect("127.0.0.1", $tlsPort, timeout_ms=5000, verify=False)
assert(ts.is_open())
assert(ts.protocol_version().startswith("TLS"))
ts.send_str("hello-tls\n")
pk = ts.peek(5)
assert(pk.to_str() == "hello")
assert(ts.recv_line() == "hello-tls\n")
ts.send_frame(b"framed-tls")
fr = ts.recv_frame()
assert(fr != None and fr.to_str() == "framed-tls")
ts.shutdown()
ts.close()
assert(not ts.is_open())

# 2. tls_upgrade on existing TcpStream
raw = net.tcp_connect("127.0.0.1", $tlsPort, timeout_ms=5000)
ts2 = net.tls_upgrade(raw, "localhost", verify=False)
assert(not raw.is_open())
assert(ts2.is_open())
ts2.send_str("upgraded\n")
assert(ts2.recv_line() == "upgraded\n")
ts2.close()

# 3. try_tls_connect with verify=True rejects untrusted self-signed cert
r_untrusted = net.try_tls_connect("127.0.0.1", $tlsPort, timeout_ms=5000, verify=True)
assert(r_untrusted.is_err())

print("net_tls_e2e_ok")
"@ @(
        "net_tls_e2e_ok"
    )
} else {
    $jobErr = Receive-Job $tlsJob -ErrorAction SilentlyContinue
    Write-Host "[FAIL] stdlib_net_tls_e2e (TLS test server failed to start: $jobErr)" -ForegroundColor Red
    $Failed++
}
Wait-Job $tlsJob -Timeout 5 | Out-Null
Stop-Job $tlsJob -ErrorAction SilentlyContinue
Remove-Job $tlsJob -Force -ErrorAction SilentlyContinue
}

# HtmlLite polish: embedded <style> CSS, <sup>/<sub>, anchors, scroll helpers, and demo build
Run-Inline "htmllite_polish" @"
import gui

win = gui.Window("HtmlLite Test", width=400, height=300)
hl = win.html_lite(0, 0, 400, 300)
hl.set_bg(250, 250, 252)
hl.set_css("p { color: #1e293b; } .note { color: #2563eb; }")
hl.set_html("""<style>
  #sec1 { color: #dc2626; }
  .box p { font-weight: bold; }
</style>
<body>
  <h2 id="sec1">Title</h2>
  <div class="box"><p class="note">E = mc<sup>2</sup> and H<sub>2</sub>O &mdash; <s>old</s> <mark>new</mark></p></div>
</body>""")
hl.scroll_to_y(0)
hl.scroll_to_anchor("sec1")
hl.scroll_to_top()
assert(hl.scroll_y() == 0)
assert(hl.content_height() >= 0)
print("htmllite_polish_ok")
"@ @(
    "htmllite_polish_ok"
)

# Polished std/http end-to-end test (URL/query, auth, Client, ServerRequest/ServerResponse)
Run-Inline "stdlib_http_polished" @"
import http
import net
import json
import fs
import thread

# 1. URL & query parsing/building
u = http.parse_url("https://api.example.com:8443/v1/items?q=hello+world&tag=a%26b#top")
assert(u.scheme == "https" and u.host == "api.example.com" and u.port == 8443)
assert(u.path == "/v1/items" and u.fragment == "top")
qp = u.query_params()
assert(qp["q"] == "hello world" and qp["tag"] == "a&b")
assert(http.url_decode("foo%20bar+baz") == "foo bar baz")
assert(http.append_query("http://x/p", {"a": "1"}) == "http://x/p?a=1")
assert(http.append_query("http://x/p?k=0", {"a": "1"}) == "http://x/p?k=0&a=1")
assert(http.status_text(200) == "OK" and http.status_text(404) == "Not Found")
assert(http.basic_auth_header("user", "pass") == "Basic dXNlcjpwYXNz")
assert(http.bearer_auth_header("tok123") == "Bearer tok123")

# 2. Localhost HTTP/1.1 server + http.Client end-to-end
srv = net.tcp_listen("127.0.0.1", 0)
port = srv.local_port()

def serve_five() -> void
    for i in range(5)
        conn = srv.accept()
        req = http.read_request(conn)
        if req.path == "/echo"
            out = json.Json.Object({
                "method": json.Json.Str(req.method),
                "auth": json.Json.Str(req.header("authorization")),
                "q": json.Json.Str(req.query_params()["name"]),
                "body": json.Json.Str(req.body)
            })
            resp = http.json_response(out)
            resp.set_header("Set-Cookie", "sid=abc123; Path=/; HttpOnly")
            http.write_response(conn, resp)
        elif req.path == "/whoami"
            http.write_response(conn, http.text_response(req.header("cookie")))
        elif req.path == "/upload"
            ct = req.header("content-type")
            ok_mp = ct.startswith("multipart/form-data; boundary=") and req.body.find("name=\"title\"") >= 0 and req.body.find("demo") >= 0 and req.body.find("filename=\"hello.txt\"") >= 0 and req.body.find("file-bytes") >= 0
            if ok_mp
                http.write_response(conn, http.text_response("upload_ok"))
            else
                http.write_response(conn, http.text_response("upload_bad", 400))
            end
        elif req.path == "/file"
            http.write_response(conn, http.text_response("hello-download"))
        else
            http.write_response(conn, http.text_response("nope", 404))
        end
        conn.close()
    end
    srv.close()
end

t = thread.spawn(fn_ptr(serve_five))
cli = http.client(f"http://127.0.0.1:{port}")
cli.set_bearer("secret-tok")

r1 = cli.post_form("/echo?name=NewPy", {"k": "v"})
assert(r1.ok and r1.status == 200 and r1.reason() == "OK")
j1 = r1.json()
assert(json.get_str(j1, "method") == "POST")
assert(json.get_str(j1, "auth") == "Bearer secret-tok")
assert(json.get_str(j1, "q") == "NewPy")
assert(json.get_str(j1, "body") == "k=v")
assert(cli.get_cookie("sid") == "abc123")

# Cookie persistence across requests
r_ck = cli.get("/whoami")
assert(r_ck.ok and r_ck.body.find("sid=abc123") >= 0)

# Multipart/form-data file upload
f1 = http.form_file("file", "hello.txt", b"file-bytes", "text/plain")
r_up = cli.post_multipart("/upload", {"title": "demo"}, [f1])
assert(r_up.ok and r_up.body == "upload_ok")

dl_path = "build/test_out/http_dl_test.txt"
r2 = cli.download("/file", dl_path)
assert(r2.ok and fs.read_text(dl_path) == "hello-download")
fs.remove(dl_path)

r3 = cli.get("/missing")
assert(not r3.ok and r3.is_client_error() and r3.status == 404)
raised = False
try
    r3.raise_for_status()
catch err
    raised = True
end
assert(raised)

t.join()
print("http_polish_ok")
"@ @(
    "http_polish_ok"
)

# Hardening tests for std/http (CRLF injection, case-insensitive headers, URL/IPv6/userinfo, multipart boundary, cookies, chunked/large server, try_*)
Run-Inline "stdlib_http_hardening_and_fixes" @"
import http
import net
import json
import thread

# 1. CRLF header injection rejection
bad_req = http.try_request("GET", "http://127.0.0.1:1/", "", {"X-Test": "ok\r\nEvil: 1"})
assert(bad_req.is_err())

sr_bad = http.text_response("ok")
threw_sr = False
try
    sr_bad.set_header("X-Bad\r\n", "v")
catch _e
    threw_sr = True
end
assert(threw_sr)

# 2. Case-insensitive ServerResponse.set_header
sr_ci = http.text_response("ok")
sr_ci.set_header("content-type", "text/html")
wire_ci = sr_ci.to_bytes().to_str()
assert("content-type: text/html" in wire_ci)
assert("Content-Type:" not in wire_ci)

# 3. URL parsing (userinfo, IPv6 round-trip, invalid port, append_query with #fragment)
u_ui = http.parse_url("http://alice:s3cr3t@example.com:8080/a/b?x=1#frag")
assert(u_ui.host == "example.com" and u_ui.port == 8080 and u_ui.path == "/a/b" and u_ui.fragment == "frag")
u_v6 = http.parse_url("http://[::1]:9090/v1")
assert(u_v6.host == "::1" and u_v6.port == 9090 and str(u_v6) == "http://[::1]:9090/v1")
threw_port = False
try
    _ = http.parse_url("http://example.com:abc/x")
catch _e
    threw_port = True
end
assert(threw_port)
assert(http.append_query("http://x/p#top", {"a": "1"}) == "http://x/p?a=1#top")
assert(http.append_query("http://x/p?k=0&", {"a": "1"}) == "http://x/p?k=0&a=1")

# 4. Multipart boundary collision avoidance & filename escaping
f_col = http.form_file("f", "a\"b.txt", b"hello ----NewPyFormBoundary7MA4YWxkTrZu0gW world")
mp_body, mp_ct = http.build_multipart({"k": "v"}, [f_col])
assert(not mp_ct.endswith("----NewPyFormBoundary7MA4YWxkTrZu0gW"))
assert("filename=\"a\\\"b.txt\"" in mp_body.to_str())

# 5. Localhost server: fragment stripping, cookie Max-Age=0 deletion, get_json 404, large response, chunked & EOF read_request
srv = net.tcp_listen("127.0.0.1", 0)
port = srv.local_port()

def serve_hardening() -> void
    # Req 1: fragment stripped on wire + set cookie
    c1 = srv.accept()
    r1 = http.read_request(c1)
    assert(not ("#" in r1.raw_path))
    resp1 = http.text_response("ok1")
    resp1.set_header("Set-Cookie", "sid=xyz; Path=/")
    http.write_response(c1, resp1)
    c1.close()

    # Req 2: cookie sent, deleted via Max-Age=0
    c2 = srv.accept()
    r2 = http.read_request(c2)
    assert("sid=xyz" in r2.header("cookie"))
    resp2 = http.text_response("ok2")
    resp2.set_header("Set-Cookie", "sid=; Max-Age=0")
    http.write_response(c2, resp2)
    c2.close()

    # Req 3: cookie deleted -> no cookie header
    c3 = srv.accept()
    r3 = http.read_request(c3)
    assert(r3.header("cookie") == "")
    http.write_response(c3, http.text_response("<html>404</html>", 404))
    c3.close()

    # Req 4: large 200KB response (tests write_response send_all)
    c4 = srv.accept()
    _r4 = http.read_request(c4)
    big = "A" * 200000
    http.write_response(c4, http.text_response(big))
    c4.close()

    # Req 5: chunked request body
    c5 = srv.accept()
    r5 = http.read_request(c5)
    assert(r5.body == "hello world")
    http.write_response(c5, http.text_response("chunk_ok"))
    c5.close()

    # Req 6: immediate EOF -> try_read_request returns Err
    c6 = srv.accept()
    tr6 = http.try_read_request(c6)
    assert(tr6.is_err())
    c6.close()

    srv.close()
end

t = thread.spawn(fn_ptr(serve_hardening))
cli = http.client(f"http://127.0.0.1:{port}")

res1 = cli.get("/path?a=1#frag")
assert(res1.ok and cli.get_cookie("sid") == "xyz")

res2 = cli.get("/del")
assert(res2.ok and cli.get_cookie("sid") == "")

# get_json should fail on 404
gj_err = cli.try_get_json("/missing")
assert(gj_err.is_err())

res4 = cli.get("/big")
assert(res4.ok and len(res4.body) == 200000)

# Raw chunked request
s5 = net.tcp_connect("127.0.0.1", port)
s5.send_str("POST /chunk HTTP/1.1\r\nHost: 127.0.0.1\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n6\r\n world\r\n0\r\n\r\n")
raw5 = s5.recv_all().to_str()
assert("chunk_ok" in raw5)
s5.close()

# Immediate EOF
s6 = net.tcp_connect("127.0.0.1", port)
s6.close()

t.join()
print("http_hardening_ok")
"@ @(
    "http_hardening_ok"
)

# Batch 1 tests for std/http (persistent session + with, params, parse_query_multi, Response.url/try_json, redirects, retry)
Run-Inline "stdlib_http_batch1_session_options_and_retry" @"
import http
import net
import json
import thread

# 1. parse_query_multi
qm = http.parse_query_multi("?tag=a&tag=b&k=1")
assert(len(qm["tag"]) == 2 and qm["tag"][0] == "a" and qm["tag"][1] == "b" and qm["k"][0] == "1")

# 2. Localhost server for params, redirects, retry, and persistent session
srv = net.tcp_listen("127.0.0.1", 0)
port = srv.local_port()

def serve_batch1() -> void
    # Req 1: params query
    c1 = srv.accept()
    r1 = http.read_request(c1)
    qp1 = r1.query_params()
    assert(qp1["page"] == "2" and qp1["q"] == "a b")
    http.write_response(c1, http.json_response(json.Json.Object({"ok": json.Json.Bool(True)})))
    c1.close()

    # Req 2: redirect /old -> /new
    c2 = srv.accept()
    _r2 = http.read_request(c2)
    http.write_response(c2, http.redirect_response("/new", 302))
    c2.close()

    # Req 3: /new target
    c3 = srv.accept()
    _r3 = http.read_request(c3)
    http.write_response(c3, http.text_response("landed_new"))
    c3.close()

    # Req 4: redirect disabled -> only 1 request hits /old
    c4 = srv.accept()
    _r4 = http.read_request(c4)
    http.write_response(c4, http.redirect_response("/new", 302))
    c4.close()

    # Req 5 & 6: retry 503 -> 200
    c5 = srv.accept()
    _r5 = http.read_request(c5)
    http.write_response(c5, http.text_response("busy", 503))
    c5.close()

    c6 = srv.accept()
    _r6 = http.read_request(c6)
    http.write_response(c6, http.text_response("recovered"))
    c6.close()

    srv.close()
end

t = thread.spawn(fn_ptr(serve_batch1))

with http.client(f"http://127.0.0.1:{port}") as cli
    # params + Response.try_json
    r1 = cli.get("/items", params={"page": "2", "q": "a b"})
    assert(r1.ok)
    tj1 = r1.try_json()
    assert(tj1.is_ok() and json.get_bool(tj1.unwrap(), "ok", False))

    # Redirect followed + Response.url
    r2 = cli.get("/old")
    assert(r2.ok and r2.body == "landed_new" and r2.url.endswith("/new"))

    # Redirect disabled
    cli.set_follow_redirects(False)
    r4 = cli.get("/old")
    assert(r4.status == 302 and r4.header("location") == "/new")
    tj_bad = r4.try_json()
    assert(tj_bad.is_err())

    # Retry on 503
    cli.set_retry(2, 20)
    r5 = cli.get("/flaky")
    assert(r5.ok and r5.body == "recovered")

    # Double close safety
    cli.close()
end

t.join()
print("http_batch1_ok")
"@ @(
    "http_batch1_ok"
)

# Batch 2 tests for std/http (Server router, path params, multi Set-Cookie, static_dir + traversal guard, 404/405/500)
Run-Inline "stdlib_http_batch2_server_router_and_static" @"
import http
import net
import json
import fs
import os
import path
import thread

# 1. mime_type_for
assert(http.mime_type_for("index.html").startswith("text/html"))
assert(http.mime_type_for("data.json").startswith("application/json"))
assert(http.mime_type_for("pic.png") == "image/png")
assert(http.mime_type_for("app.js").startswith("application/javascript"))
assert(http.mime_type_for("blob.bin") == "application/octet-stream")

# 2. Temp static dir
tmp_dir = path.join(os.temp_dir(), "newpy_http_batch2_static")
fs.mkdir_all(tmp_dir)
fs.write_text(path.join(tmp_dir, "hello.txt"), "static-hello-ok")

app = http.server("127.0.0.1", 0)

def handle_user(req: http.ServerRequest) -> http.ServerResponse
    uid = req.param("id")
    ks = req.query_params_multi()["k"]
    return http.json_response(json.Json.Object({
        "id": json.Json.Str(uid),
        "k_count": json.Json.Int(len(ks))
    }))
end

def handle_echo(req: http.ServerRequest) -> http.ServerResponse
    return http.json_response(req.json())
end

def handle_cookies(req: http.ServerRequest) -> http.ServerResponse
    cks = req.cookies()
    if "a" in cks and "b" in cks
        return http.text_response(f"{cks['a']}:{cks['b']}")
    end
    resp = http.text_response("cookies_set")
    resp.set_cookie("a", "1")
    resp.set_cookie("b", "2")
    return resp
end

def handle_boom(_req: http.ServerRequest) -> http.ServerResponse
    raise "boom!"
    return http.text_response("unreachable")
end

app.get("/users/:id", handle_user)
app.post("/echo", handle_echo)
app.get("/cookies", handle_cookies)
app.get("/boom", handle_boom)
app.static_dir("/assets", tmp_dir)

port = app.listen()

def run_srv() -> void
    app.serve_n(9)
    app.close()
end

t = thread.spawn(fn_ptr(run_srv))

with http.client(f"http://127.0.0.1:{port}") as cli
    # 1. Path param + multi query
    r1 = cli.get("/users/42?k=1&k=2")
    assert(r1.ok and json.get_str(r1.json(), "id") == "42" and json.get_int(r1.json(), "k_count") == 2)

    # 2. 405 Method Not Allowed
    r2 = cli.post("/users/42", "")
    assert(r2.status == 405)

    # 3. 404 Not Found
    r3 = cli.get("/missing")
    assert(r3.status == 404)

    # 4. POST JSON echo
    r4 = cli.post_json("/echo", json.Json.Object({"msg": json.Json.Str("hi")}))
    assert(r4.ok and json.get_str(r4.json(), "msg") == "hi")

    # 5 & 6. Multi Set-Cookie + ServerRequest.cookies()
    r5 = cli.get("/cookies")
    assert(r5.ok and r5.body == "cookies_set")
    r6 = cli.get("/cookies")
    assert(r6.ok and r6.body == "1:2")

    # 7. Static file serving
    r7 = cli.get("/assets/hello.txt")
    assert(r7.ok and r7.body == "static-hello-ok" and r7.content_type().startswith("text/plain"))

    # 8. Path traversal guard (raw TCP so WinHTTP doesn't normalize ..)
    s8 = net.tcp_connect("127.0.0.1", port)
    s8.send_str("GET /assets/../secret.txt HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n")
    raw8 = s8.recv_all().to_str()
    assert("403 Forbidden" in raw8)
    s8.close()

    # 9. Handler exception -> 500 Internal Server Error
    r9 = cli.get("/boom")
    assert(r9.status == 500)
end

t.join()
fs.remove_all(tmp_dir)
print("http_batch2_ok")
"@ @(
    "http_batch2_ok"
)

Run-Inline "stdlib_http_security_hardening" @"
import http
import net
import fs
import os
import path
import thread

tmp_dir = path.join(os.temp_dir(), "newpy_http_sec_hardening")
outside_dir = path.join(os.temp_dir(), "newpy_http_sec_outside")
fs.mkdir_all(tmp_dir)
fs.mkdir_all(outside_dir)
fs.write_text(path.join(tmp_dir, "ok.txt"), "safe")
secret_file = path.join(outside_dir, "secret.txt")
fs.write_text(secret_file, "top-secret")
link_path = path.join(tmp_dir, "escape.txt")
made_link = fs.symlink(secret_file, link_path)

app = http.server("127.0.0.1", 0)
app.static_dir("/files", tmp_dir)
port = app.listen()

def serve_sec() -> void
    app.serve_n(4)
    app.close()
end

t = thread.spawn(fn_ptr(serve_sec))

# 1. Ambiguous Transfer-Encoding + Content-Length -> 400
s1 = net.tcp_connect("127.0.0.1", port)
s1.send_str("POST /files/ok.txt HTTP/1.1\r\nHost: 127.0.0.1\r\nTransfer-Encoding: chunked\r\nContent-Length: 5\r\n\r\n0\r\n\r\n")
r1 = s1.recv_all().to_str()
assert("400 Bad Request" in r1)
s1.close()

# 2. Unsupported Transfer-Encoding -> 400
s2 = net.tcp_connect("127.0.0.1", port)
s2.send_str("POST /files/ok.txt HTTP/1.1\r\nHost: 127.0.0.1\r\nTransfer-Encoding: gzip, chunked\r\n\r\n0\r\n\r\n")
r2 = s2.recv_all().to_str()
assert("400 Bad Request" in r2)
s2.close()

# 3. Overflowing hex chunk size -> 400
s3 = net.tcp_connect("127.0.0.1", port)
s3.send_str("POST /files/ok.txt HTTP/1.1\r\nHost: 127.0.0.1\r\nTransfer-Encoding: chunked\r\n\r\nFFFFFFFFFFFFFFFF\r\n")
r3 = s3.recv_all().to_str()
assert("400 Bad Request" in r3)
s3.close()

# 4. Symlink escape blocked (or normal static file check if symlink privilege unavailable)
s4 = net.tcp_connect("127.0.0.1", port)
if made_link
    s4.send_str("GET /files/escape.txt HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n")
    r4 = s4.recv_all().to_str()
    assert("403 Forbidden" in r4)
else
    s4.send_str("GET /files/ok.txt HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n")
    r4 = s4.recv_all().to_str()
    assert("200 OK" in r4 and "safe" in r4)
end
s4.close()

t.join()
fs.remove_all(tmp_dir)
fs.remove_all(outside_dir)
print("http_sec_ok")
"@ @(
    "http_sec_ok"
)

Run-Inline "stdlib_io_hardening_and_binary" @"
import io

# 1. Single blank line & CRLF line splitting
assert(len(io._split_lines_text("")) == 0)
single_blank = io._split_lines_text("\n")
assert(len(single_blank) == 1 and single_blank[0] == "")
two_lines = io._split_lines_text("a\r\nb\n")
assert(len(two_lines) == 2 and two_lines[0] == "a" and two_lines[1] == "b")

# 2. Per-stream TTY queries
_in_tty = io.stdin_is_tty()
_out_tty = io.stdout_is_tty()
_err_tty = io.stderr_is_tty()
assert(io.is_tty() == _out_tty)

# 3. Binary stdout/stderr helpers
io.write_bytes(b"")
io.ewrite_bytes(b"")
io.flush()
io.eflush()
print("io_hardening_ok")
"@ @(
    "io_hardening_ok"
)

# std/pdf dynamic PDFium wrapper API test
Run-Inline "stdlib_pdf_api" @"
import pdf

assert(not pdf.load_library("definitely_missing_pdfium_12345.dll"))
avail = pdf.is_available()
caught = False
try
    d = pdf.open("nonexistent_sample.pdf")
    d.close()
catch err
    caught = True
end
assert(caught)
print("pdf_api_ok")
"@ @(
    "pdf_api_ok"
)

# Language polish: defer, with, global, early-return narrowing (or/continue), str.rfind, dict.clear, list.extend/clear
Run-Inline "language_defer_with_global_narrow_collections" @"
# 1. str.rfind, list.extend, list.clear, dict.clear
assert("a/b/c/d.txt".rfind("/") == 5)
assert("hello".rfind("z") == -1)
assert("abc".rfind("") == 3)

nums = [1, 2]
nums.extend([3, 4, 5])
assert(len(nums) == 5 and nums[4] == 5)
nums.clear()
assert(len(nums) == 0)

d = {"a": 1, "b": 2}
d.clear()
assert(len(d) == 0)

# 2. global keyword
counter = 0
label = "init"
def bump(n: int, tag: str) -> void
    global counter, label
    counter = counter + n
    label = tag
end
bump(5, "updated")
bump(3, "final")
assert(counter == 8 and label == "final")

# 3. Optional narrowing after early return (including compound 'or' and loop 'continue')
def double_if_valid(x: int?, flag: bool) -> int
    if x == None or not flag
        return -1
    end
    return x * 2
end
assert(double_if_valid(None, True) == -1)
assert(double_if_valid(10, False) == -1)
assert(double_if_valid(21, True) == 42)

items: list[int?] = [10, None, 20, None, 30]
total = 0
for it in items
    if it == None
        continue
    end
    total += it
end
assert(total == 60)

# 4. defer (LIFO order, runs before return and implicit exit)
log: list[str] = []
def test_defer() -> int
    defer log.append("first")
    defer log.append("second")
    log.append("body")
    return 99
end
rv = test_defer()
assert(rv == 99)
assert(len(log) == 3 and log[0] == "body" and log[1] == "second" and log[2] == "first")

# 5. with statement (calls close() automatically, including on early return)
class Resource
    name: str
    closed: bool

    def close(self) -> void
        self.closed = True
        log.append("closed:" + self.name)
    end
end

r1 = Resource("r1", False)
with r1 as res
    assert(not res.closed)
    log.append("use:" + res.name)
end
assert(r1.closed)

r2 = Resource("r2", False)
def use_early(r: Resource) -> int
    with r as res
        log.append("early:" + res.name)
        return 7
    end
    return 0
end
assert(use_early(r2) == 7)
assert(r2.closed)

print("lang_polish_ok")
"@ @(
    "lang_polish_ok"
)

# set[T] built-in type + for k, v in dict unpacking
Run-Inline "set_type_and_for_kv_dict" @"
# 1. for k, v in dict
scores = {"alice": 10, "bob": 20, "carol": 30}
sum_v = 0
names: list[str] = []
for k, v in scores
    names.append(k)
    sum_v += v
end
assert(len(names) == 3 and sum_v == 60)

# 2. set[T] construction, membership, iteration, add/remove/discard/clear/to_list
s: set[int] = set()
s.add(10)
s.add(20)
s.add(10)
assert(len(s) == 2)
assert(10 in s and 20 in s and 99 not in s)
s.discard(99)
s.remove(10)
assert(len(s) == 1 and 10 not in s)

s2 = set([1, 2, 2, 3, 4])
assert(len(s2) == 4)
total = 0
for x in s2
    total += x
end
assert(total == 10)
assert(len(s2.to_list()) == 4)

# 3. set algebra: union, intersection, difference
a = set(["x", "y", "z"])
b = set(["y", "z", "w"])
u = a.union(b)
inter = a.intersection(b)
diff = a.difference(b)
assert(len(u) == 4 and "w" in u and "x" in u)
assert(len(inter) == 2 and "y" in inter and "z" in inter)
assert(len(diff) == 1 and "x" in diff)

u.clear()
assert(len(u) == 0)
print("set_and_kv_ok")
"@ @(
    "set_and_kv_ok"
)

# Traits & generic constraints + with block on stdlib resources (net, db, zip)
Run-Inline "traits_and_with_stdlib_resources" @"
import net
import db
import zip
import fs

# 1. Traits & generic bounds (single & multiple bounds, generic function + generic class)
trait Printable
    def to_str(self) -> str
end

trait Named
    def label(self) -> str
end

class Item
    title: str
    val: int

    def to_str(self) -> str
        return f"{self.title}={self.val}"
    end

    def label(self) -> str
        return self.title
    end
end

def format_item[T: Printable + Named](x: T) -> str
    return x.label() + ":" + x.to_str()
end

class Wrapper[T: Printable]
    inner: T

    def describe(self) -> str
        return "[" + self.inner.to_str() + "]"
    end
end

it = Item("score", 42)
assert(format_item(it) == "score:score=42")
w: Wrapper[Item] = Wrapper(it)
assert(w.describe() == "[score=42]")

# 2. with block on std/net, std/db, std/zip
with net.tcp_listen("127.0.0.1", 0) as srv
    port = srv.local_port()
    with net.tcp_connect("127.0.0.1", port) as cli
        with srv.accept() as conn
            cli.send_str("ping")
            assert(conn.recv_str(16) == "ping")
        end
    end
end

with db.open(":memory:") as dconn
    dconn.execute("CREATE TABLE t (x INTEGER)")
    dconn.execute("INSERT INTO t VALUES (7)")
    rows = dconn.query("SELECT x FROM t")
    assert(len(rows) == 1)
end

zpath = "build/test_out/with_zip_test.zip"
with zip.create(zpath) as zw
    zw.add_text("hello.txt", "from-with")
end
with zip.open(zpath) as zr
    assert(zr.read_text("hello.txt") == "from-with")
end
fs.remove(zpath)

print("traits_and_with_ok")
"@ @(
    "traits_and_with_ok"
)

Expect-CompileError "trait_bound_unsatisfied_rejected" @"
trait Printable
    def to_str(self) -> str
end

class Plain
    x: int
end

def show[T: Printable](v: T) -> str
    return v.to_str()
end

p = Plain(1)
print(show(p))
"@ "does not satisfy trait 'Printable'"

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

# 6. CLI usability: `newpyc doc`, `newpyc -e`, `std/fs` walk/remove_all/temp_dir, and typo suggestions
$docListOut = & $Compiler doc 2>&1 | Out-String
$docFsOut   = & $Compiler doc fs 2>&1 | Out-String
if ($LASTEXITCODE -eq 0 -and $docListOut -match "Available NewPy standard library modules" -and $docFsOut -match "def walk\(") {
    Write-Host "[PASS] cli_doc_subcommand" -ForegroundColor Green
    $Passed++
} else {
    Write-Host "[FAIL] cli_doc_subcommand" -ForegroundColor Red
    $Failed++
}

$evalOut = (& $Compiler -e "print(6 * 7)" 2>&1 | Out-String).Trim()
if ($LASTEXITCODE -eq 0 -and $evalOut -eq "42") {
    Write-Host "[PASS] cli_eval_flag" -ForegroundColor Green
    $Passed++
} else {
    Write-Host "[FAIL] cli_eval_flag (got: '$evalOut')" -ForegroundColor Red
    $Failed++
}

Run-Inline "stdlib_fs_walk_remove_all_temp_dir" @"
import fs
import path

td = fs.temp_dir()
assert(len(td) > 0)
root = path.join(td, "newpy_fs_walk_test_dir")
fs.remove_all(root)
assert(not fs.exists(root))

sub = path.join(root, "sub")
assert(fs.mkdir_all(sub))
fs.write_text(path.join(root, "a.txt"), "hello")
fs.write_text(path.join(sub, "b.txt"), "world")

all_items = fs.walk(root)
files_only = fs.walk_files(root)
assert(len(all_items) == 3)
assert(len(files_only) == 2)

assert(fs.remove_all(root))
assert(not fs.exists(root))
print("fs_walk_ok")
"@ @(
    "fs_walk_ok"
)

Expect-CompileError "typo_suggestion_did_you_mean" @"
counter = 10
print(countr)
"@ "did you mean 'counter'?"

# Multi-error reporting (CLI + --check --json)
$multiFile = Join-Path $TmpDir "multi_err.np"
Set-Content -Path $multiFile -Value "a: int = `"bad`"`nb: str = 123" -Encoding UTF8
$multiOut = & $Compiler --check --json $multiFile 2>&1 | Out-String
if ($LASTEXITCODE -ne 0 -and $multiOut -match '"line":1' -and $multiOut -match '"line":2') {
    Write-Host "[PASS] multi_error_collection_json" -ForegroundColor Green
    $Passed++
} else {
    Write-Host "[FAIL] multi_error_collection_json (got: $multiOut)" -ForegroundColor Red
    $Failed++
}

# Generic Channel[T] + closure-friendly thread.spawn_fn
Run-Inline "stdlib_thread_generic_channel_and_spawn_fn" @"
from thread import Channel, spawn_fn

ch = Channel[str]()
worker = fn() -> void
    ch.send("hello")
    ch.send("world")
    ch.close()
end
t = spawn_fn(worker)
t.join()

v1 = ch.recv()
v2 = ch.recv()
v3 = ch.recv()
assert(v1 == "hello")
assert(v2 == "world")
assert(v3 == None)
print("generic_chan_spawn_fn_ok")
"@ @(
    "generic_chan_spawn_fn_ok"
)

# Phase 1: `newpyc fmt` and `newpyc repl`
$fmtFile = Join-Path $TmpDir "fmt_test.np"
Set-Content -Path $fmtFile -Value "def add(a: int, b: int) -> int`nreturn a + b`nend`n" -Encoding UTF8
& $Compiler fmt --check $fmtFile *> $null
$fmtCheckBefore = $LASTEXITCODE
& $Compiler fmt $fmtFile *> $null
& $Compiler fmt --check $fmtFile *> $null
$fmtCheckAfter = $LASTEXITCODE
$fmtContent = Get-Content -Path $fmtFile -Raw
if ($fmtCheckBefore -ne 0 -and $fmtCheckAfter -eq 0 -and $fmtContent -match "    return a \+ b") {
    Write-Host "[PASS] cli_fmt_and_check" -ForegroundColor Green
    $Passed++
} else {
    Write-Host "[FAIL] cli_fmt_and_check" -ForegroundColor Red
    $Failed++
}

$replInput = "x = 21`nprint(x * 2)`n:quit`n"
$replOut = ($replInput | & $Compiler repl 2>&1 | Out-String)
if ($LASTEXITCODE -eq 0 -and $replOut -match "42") {
    Write-Host "[PASS] cli_repl_session" -ForegroundColor Green
    $Passed++
} else {
    Write-Host "[FAIL] cli_repl_session (got: $replOut)" -ForegroundColor Red
    $Failed++
}

# Phase 2: Method typo suggestions, --warn / --deny-warnings, and std/err
Expect-CompileError "method_typo_suggestion" @"
xs = [1, 2, 3]
xs.apend(4)
"@ "did you mean 'append'?"

$warnFile = Join-Path $TmpDir "warn_unused.np"
Set-Content -Path $warnFile -Value "def foo() -> int`n    unused_var = 99`n    return 1`nend`nprint(foo())`n" -Encoding UTF8
$warnOut = & $Compiler --check --deny-warnings $warnFile 2>&1 | Out-String
if ($LASTEXITCODE -ne 0 -and $warnOut -match "unused local variable 'unused_var'") {
    Write-Host "[PASS] compiler_warn_and_deny_warnings" -ForegroundColor Green
    $Passed++
} else {
    Write-Host "[FAIL] compiler_warn_and_deny_warnings (got: $warnOut)" -ForegroundColor Red
    $Failed++
}

Run-Inline "stdlib_err_structured" @"
import err

caught = ""
try
    raise err.format("IOError", "file not found")
catch e
    parsed = err.parse(e)
    assert(parsed.is_kind("IOError"))
    assert(parsed.message == "file not found")
    assert(err.is_kind(e, "IOError"))
    caught = str(parsed)
end
assert(caught == "IOError: file not found")
print("std_err_ok")
"@ @(
    "std_err_ok"
)

Run-Inline "stdlib_err_hardening_and_combinators" @"
import err
from err import Result, Error, ErrorList

# 1. Constants & hardened parse()
assert(err.IO_ERROR == "IOError")
assert(err.TLS_ERROR == "TlsError")
assert(err.parse("IOError: file not found").is_kind(err.IO_ERROR))
assert(err.parse("http://example.com failed").kind == "Error")
assert(err.parse("C:\\missing\\file.txt").kind == "Error")
assert(err.parse("   : bad").kind == "Error")
assert(err.kind_of("DbError: locked") == "DbError")
assert(err.message_of("DbError: locked") == "locked")

# 2. Error cause chaining & parse_chain()
root_e = Error(err.IO_ERROR, "disk full")
mid_e = root_e.wrap(err.DB_ERROR, "commit failed")
top_e = mid_e.with_context("save user")
assert(top_e.has_cause() and not root_e.has_cause())
assert(top_e.depth() == 3)
assert(top_e.root_cause() == root_e)
assert(len(top_e.chain()) == 3)
assert(top_e.has_kind(err.IO_ERROR) and top_e.has_kind(err.DB_ERROR) and not top_e.has_kind(err.HTTP_ERROR))
assert(top_e.full_message() == "save user: DbError: commit failed: IOError: disk full")
parsed_c = err.parse_chain(top_e.format_chain())
assert(parsed_c.depth() == 3 and parsed_c.has_kind(err.IO_ERROR))

# 3. ensure & wrap_msg
err.ensure(True, err.VALUE_ERROR, "ok")
caught = ""
try
    err.ensure(False, err.VALUE_ERROR, "bad port")
catch ex
    caught = ex
end
assert(err.is_kind(caught, err.VALUE_ERROR))
assert(err.wrap_msg("init", "IOError: missing") == "init: IOError: missing")

# 4. Result combinators
r_ok: Result[int, str] = err.ok_str(21)
r_bad: Result[int, str] = err.err_str[int]("IOError: boom")
assert(r_ok.is_ok_and(fn(x: int) => x > 10))
assert(not r_ok.is_ok_and(fn(x: int) => x > 50))
assert(r_bad.is_err_and(fn(s: str) => err.is_kind(s, err.IO_ERROR)))
assert(r_bad.expect_err("expected err") == "IOError: boom")
assert(r_ok.map_or(0, fn(x: int) => x * 2) == 42)
assert(r_bad.map_or(99, fn(x: int) => x * 2) == 99)
assert(r_bad.map_or_else(fn(e: str) => len(e), fn(x: int) => x) == 13)
assert(r_ok.and_val(err.ok_str("hi")).unwrap() == "hi")
assert(r_bad.or_val(err.ok_str(7)).unwrap() == 7)
assert(r_ok.filter_or(fn(x: int) => x > 100, "too small").is_err())
assert(r_ok.filter_or_else(fn(x: int) => x > 100, fn(x: int) => f"bad:{x}").unwrap_err() == "bad:21")
assert(r_bad.context("load cfg").unwrap_err() == "load cfg: IOError: boom")
assert(r_bad.with_context(fn() -> str => "lazy ctx").unwrap_err() == "lazy ctx: IOError: boom")
assert(r_bad.to_error().unwrap_err().is_kind(err.IO_ERROR))

# 5. Constructors, Option bridges, try_call & collection combinators
assert(err.ok[int, int](5).unwrap() == 5)
assert(err.fail[int, int](404).unwrap_err() == 404)
opt_some: int? = 10
opt_none: int? = None
assert(err.from_opt(opt_some, "missing").unwrap() == 10)
assert(err.from_opt(opt_none, "missing").unwrap_err() == "missing")
assert(err.from_opt_else(opt_none, fn() -> str => "lazy").unwrap_err() == "lazy")
assert(err.try_call(fn() -> int => 123).unwrap() == 123)
assert(err.try_call_err(fn() -> int
    err.raise_kind(err.PARSE_ERROR, "bad token")
    return 0
end).unwrap_err().is_kind(err.PARSE_ERROR))

all_ok = [err.ok_str(1), err.ok_str(2), err.ok_str(3)]
mixed = [err.ok_str(1), err.err_str[int]("e1"), err.ok_str(3), err.err_str[int]("e2")]
assert(len(err.collect(all_ok).unwrap()) == 3)
assert(err.collect(mixed).unwrap_err() == "e1")
oks, errs = err.partition(mixed)
assert(len(oks) == 2 and len(errs) == 2)
assert(len(err.ok_values(mixed)) == 2 and len(err.err_values(mixed)) == 2)

# 6. ErrorList accumulator
el = err.error_list()
assert(el.is_empty() and not el.has_errors())
assert(el.to_result(42).unwrap() == 42)
el.add_msg(err.VALUE_ERROR, "port out of range")
el.add_raw("IOError: missing cert")
assert(el.len() == 2 and el.has_errors() and el.has_kind(err.IO_ERROR))
assert(len(el.messages()) == 2)
assert(el.to_result(42).is_err())
assert(el.to_error().is_kind("MultiError"))
print("err_hardening_ok")
"@ @(
    "err_hardening_ok"
)

Run-Inline "inline_block_fn_in_call_args" @"
def call_int(f: () -> int) -> int
    return f()
end

def apply_more(f: (int) -> int, x: int) -> int
    return f(x) + 1
end

def run_void(f: () -> void) -> int
    f()
    return 99
end

# Multi-statement fn() ... end inside call args
v1 = call_int(fn() -> int
    x = 10
    if x > 5
        x += 32
    end
    return x
end)
assert(v1 == 42)

# Followed by trailing arguments
v2 = apply_more(fn(n: int) -> int
    t = n * 3
    return t - 1
end, 7)
assert(v2 == 21)

# Bare return inside void inline fn() ... end
v3 = run_void(fn() -> void
    flag = True
    if flag
        return
    end
    assert(False)
end)
assert(v3 == 99)

# Nested inline fn() ... end + tuple unpacking on a new line after a literal
v4 = call_int(fn() -> int
    inner = call_int(fn() -> int
        a = 1
        (b, c) = (4, 5)
        return a + b + c
    end)
    return inner * 2
end)
assert(v4 == 20)

# Inside list literal
fns = [fn() -> int
    k = 6
    return k * 7
end]
assert(fns[0]() == 42)
print("inline_block_fn_ok")
"@ @(
    "inline_block_fn_ok"
)

# Phase 3: fs.glob, fs.temp_file, fs.must_*, and `newpyc doc --markdown`
Run-Inline "stdlib_fs_glob_temp_and_must" @"
import fs
import path

tf = fs.temp_file("newpy_p3_")
assert(len(tf) > 0)
fs.write_text(tf, "ok")
assert(fs.exists(tf))
fs.must_remove(tf)
assert(not fs.exists(tf))

raised = False
try
    fs.must_remove(tf)
catch e
    raised = e.startswith("IOError:")
end
assert(raised)

root = path.join(fs.temp_dir(), "newpy_glob_test_dir")
fs.remove_all(root)
fs.mkdir_all(path.join(root, "sub"))
fs.write_text(path.join(root, "a.np"), "1")
fs.write_text(path.join(root, "b.txt"), "2")
fs.write_text(path.join(path.join(root, "sub"), "c.np"), "3")

np_files = fs.glob(root, "*.np")
assert(len(np_files) == 2)
fs.remove_all(root)
print("fs_phase3_ok")
"@ @(
    "fs_phase3_ok"
)

$docMdOut = & $Compiler doc fs --markdown 2>&1 | Out-String
if ($LASTEXITCODE -eq 0 -and $docMdOut -match '## `std/fs`' -and $docMdOut -match 'def glob\(') {
    Write-Host "[PASS] cli_doc_markdown" -ForegroundColor Green
    $Passed++
} else {
    Write-Host "[FAIL] cli_doc_markdown" -ForegroundColor Red
    $Failed++
}

Run-Inline "stdlib_fs_hardening_and_batches" @"
import fs

td = fs.create_temp_dir("np_fs_test_")
assert(fs.is_dir(td))

# UTF-8 path + atomic writes + touch + write_lines + append_bytes
u8_file = td + "/café_テスト.txt"
fs.write_text_atomic(u8_file, "hello")
assert(fs.read_text(u8_file) == "hello")
fs.write_text_atomic(u8_file, "world")
assert(fs.read_text(u8_file) == "world")

lines_file = td + "/lines.txt"
fs.write_lines(lines_file, ["a", "b", "c"])
assert(fs.read_lines(lines_file) == ["a", "b", "c"])

bin_file = td + "/data.bin"
fs.write_bytes_atomic(bin_file, b"AB")
fs.append_bytes(bin_file, b"CD")
assert(fs.read_bytes(bin_file) == b"ABCD")

# Same-file copy_file guard
assert(fs.copy_file(bin_file, bin_file))
assert(fs.read_bytes(bin_file) == b"ABCD")

# File stream Batch 1
with fs.open(td + "/stream.txt", "wb+") as f
    assert(f.is_open())
    f.write_line("line1")
    f.write_line("line2")
    assert(f.size() > 0)
    f.seek(0, 0)
    assert(f.tell() == 0)
    assert(f.read_lines() == ["line1", "line2"])
    f.seek(0, 0)
    assert(f.read(5) == "line1")
    f.truncate(5)
    assert(f.size() == 5)
end

res_open = fs.try_open(td + "/missing_no_such_file.txt", "r")
assert(res_open.is_err())

# Stat + readonly + realpath + read_dir + copy_dir + move + glob (** and [abc])
st = fs.stat(u8_file)
assert(st.is_file and not st.is_dir and st.size == 5 and st.mtime_ms > 0)
assert(fs.mtime_ms(u8_file) == st.mtime_ms)
assert(fs.try_stat(td + "/nope").is_err())

assert(fs.set_readonly(u8_file, True))
assert(fs.stat(u8_file).readonly)
assert(fs.set_readonly(u8_file, False))
assert(not fs.stat(u8_file).readonly)

sub = td + "/sub/nested"
assert(fs.mkdir_all(sub))
fs.touch(sub + "/a1.np")
fs.touch(sub + "/b2.np")
fs.touch(sub + "/c3.txt")
assert(len(fs.glob(td, "**/*.np")) == 2)
assert(len(fs.glob(td, "**/?[12].np")) == 2)
assert(len(fs.glob(td, "**/[!a]2.np")) == 1)

entries = fs.read_dir(td)
assert(len(entries) >= 5)

cp_dir = td + "/sub_copy"
assert(fs.copy_dir(td + "/sub", cp_dir))
assert(fs.is_file(cp_dir + "/nested/a1.np"))
mv_dir = td + "/sub_moved"
assert(fs.move(cp_dir, mv_dir))
assert(not fs.exists(cp_dir))
assert(fs.is_file(mv_dir + "/nested/a1.np"))

assert(len(fs.realpath(u8_file)) > 0)
tf = fs.create_temp_file("np_t_", ".dat")
assert(fs.is_file(tf))
assert(fs.remove(tf))
assert(fs.remove_all(td))
print("fs_batches_ok")
"@ @(
    "fs_batches_ok"
)

Run-Inline "stdlib_fs_batch3" @"
import fs

# RAII TempDir & TempFile
kept_dir = ""
auto_dir = ""
with fs.TempDir("np_b3_") as td
    auto_dir = td.path()
    assert(fs.is_dir(auto_dir))
    assert(fs.is_empty_dir(auto_dir))
    f1 = auto_dir + "/a.bin"
    fs.write_bytes(f1, b"0123456789")
    assert(not fs.is_empty_dir(auto_dir))
    assert(fs.dir_size(auto_dir) == 10)
    assert(fs.read_bytes_range(f1, 3, 4) == b"3456")

    # same_file & hard_link
    assert(fs.same_file(f1, f1))
    hl = auto_dir + "/a_hl.bin"
    assert(fs.hard_link(f1, hl))
    assert(fs.same_file(f1, hl))
    assert(not fs.same_file(f1, auto_dir))

    # set_times & touch
    assert(fs.set_times(f1, 1700000000000, 1700000000000))
    assert(fs.mtime_ms(f1) == 1700000000000)
    fs.touch(f1)
    assert(fs.mtime_ms(f1) > 1700000000000)

    # copy_dir self-containment guard
    assert(not fs.copy_dir(auto_dir, auto_dir + "/nested_self"))

    # ensure_parent_dir, must_mkdir_all, must_move, must_remove_all
    deep = auto_dir + "/p1/p2/file.txt"
    assert(fs.ensure_parent_dir(deep))
    fs.write_text(deep, "hi")
    fs.must_mkdir_all(auto_dir + "/m1/m2")
    fs.must_move(deep, auto_dir + "/m1/m2/file.txt")
    assert(fs.read_text(auto_dir + "/m1/m2/file.txt") == "hi")
    fs.must_remove_all(auto_dir + "/p1")
    assert(not fs.exists(auto_dir + "/p1"))

    # File.read_all_bytes, sync, try_lock, unlock
    with fs.open(f1, "rb+") as fh
        assert(fh.try_lock(True))
        fh.seek(2, 0)
        assert(fh.read_all_bytes() == b"23456789")
        fh.sync()
        assert(fh.unlock())
    end

    # disk_usage
    du = fs.disk_usage(auto_dir)
    assert(du.total > 0 and du.free >= 0 and du.used >= 0)

    # Result wrappers
    assert(fs.try_read_lines(auto_dir + "/missing.txt").is_err())
    assert(fs.try_listdir(f1).is_err())
    assert(fs.try_mkdir_all(auto_dir + "/rdir").is_ok())
    assert(fs.try_copy_file(f1, auto_dir + "/rdir/c.bin").is_ok())
    assert(fs.try_move(auto_dir + "/rdir/c.bin", auto_dir + "/rdir/m.bin").is_ok())
    assert(fs.try_remove(auto_dir + "/rdir/m.bin").is_ok())
end
assert(not fs.exists(auto_dir))

with fs.TempDir("np_keep_") as kd
    kept_dir = kd.path()
    kd.keep()
end
assert(fs.is_dir(kept_dir))
assert(fs.remove_all(kept_dir))

auto_tf = ""
with fs.TempFile("np_tf_", ".txt") as tf
    auto_tf = tf.path()
    assert(fs.is_file(auto_tf))
end
assert(not fs.exists(auto_tf))

print("fs_batch3_ok")
"@ @(
    "fs_batch3_ok"
)

# Item 2: Match guards (`case x if cond`)
Run-Inline "match_guards" @"
def classify(n: int) -> str
    match n
        case x if x < 0
            return "neg"
        case 0
            return "zero"
        case x if x % 2 == 0
            return "even"
        case _
            return "odd"
    end
end

assert(classify(-5) == "neg")
assert(classify(0) == "zero")
assert(classify(4) == "even")
assert(classify(7) == "odd")
print("match_guards_ok")
"@ @(
    "match_guards_ok"
)

# f-string format specifiers
Run-Inline "fstring_format_specifiers" @"
pi = 3.14159
n = 42
name = "hi"
assert(f"{pi:.2f}" == "3.14")
assert(f"{n:04x}" == "002a")
assert(f"{n:04X}" == "002A")
assert(f"{n:b}" == "101010")
assert(f"{name:>5}" == "   hi")
assert(f"{name:<5}" == "hi   ")
assert(f"{name:^6}" == "  hi  ")
print("fstring_fmt_ok")
"@ @(
    "fstring_fmt_ok"
)

# HtmlLite Phase 1-4: named entities (&minus;, &le;, &alpha;), zoom, find, plain_text
Run-Inline "htmllite_entities_zoom_find_and_text" @"
import gui

win = gui.Window("HtmlLite Test", 400, 300)
hl = win.html_lite(0, 0, 400, 300)
hl.set_html("<p>2<sup>k</sup> &minus; 1 &le; &alpha; and <mark>NewPy</mark> <kbd>Ctrl+C</kbd></p><p>NewPy rocks</p>")

txt = hl.plain_text()
assert("&minus;" not in txt)
assert("&le;" not in txt)
assert("&alpha;" not in txt)
assert("NewPy" in txt)

hl.set_zoom(1.5)
assert(hl.get_zoom() > 1.49 and hl.get_zoom() < 1.51)

cnt = hl.find("newpy")
assert(cnt == 2)
assert(hl.find_next() == 1)
assert(hl.find_next() == 0)
hl.clear_find()

win.close()
print("htmllite_p4_ok")
"@ @(
    "htmllite_p4_ok"
)

# Stdlib quick wins: random, time, sys, os, path
Run-Inline "stdlib_quick_wins" @"
import random
import time
import sys
import os
import path

random.seed(42)
u = random.uniform(1.0, 2.0)
assert(u >= 1.0 and u <= 2.0)
b = random.randbool()
assert(b == True or b == False)
xs = [10, 20, 30, 40]
c = random.choice(xs)
assert(c in xs)
random.shuffle(xs)
assert(len(xs) == 4 and 10 in xs and 40 in xs)

sw = time.Stopwatch()
time.sleep(0.01)
assert(sw.elapsed_ms() >= 0)
assert(time.now_s() > 1000000.0)

assert(len(sys.exe_path()) > 0)
assert(len(os.home_dir()) > 0)
p = path.join_all(["a", "b", "c.txt"])
assert(p.endswith("c.txt"))
print("stdlib_quick_wins_ok")
"@ @(
    "stdlib_quick_wins_ok"
)

# Polish: std/cli (subcommands, bundled flags, get_float) and std/db (with, scalar_*, transaction)
Run-Inline "stdlib_cli_and_db_polish" @"
import cli
import db

p = cli.CliParser()
p.flag("verbose", short="v", help="Verbose output")
p.flag("force", short="f", help="Force overwrite")
p.option("rate", short="r", default_val="1.5", help="Sample rate")
res = p.parse(["-vf", "--rate=2.25", "deploy", "prod", "us-east"])
assert(res.has("verbose") and res.has("force"))
assert(res.get_float("rate") > 2.24 and res.get_float("rate") < 2.26)
assert(res.command() == "deploy")
assert(len(res.sub_args()) == 2 and res.sub_args()[0] == "prod")

with db.open(":memory:") as conn
    conn.execute("CREATE TABLE items (id INTEGER PRIMARY KEY, name TEXT)")
    ok_tx = fn() -> void
        conn.execute("INSERT INTO items (name) VALUES (?)", [db.Value.Str("alpha")])
        conn.execute("INSERT INTO items (name) VALUES (?)", [db.Value.Str("beta")])
    end
    conn.transaction(ok_tx)
    assert(conn.scalar_int("SELECT COUNT(*) FROM items") == 2)
    assert(conn.scalar_str("SELECT name FROM items WHERE id = 1") == "alpha")

    rolled_back = False
    try
        bad_tx = fn() -> void
            conn.execute("INSERT INTO items (name) VALUES (?)", [db.Value.Str("gamma")])
            raise "boom"
        end
        conn.transaction(bad_tx)
    catch e
        rolled_back = True
    end
    assert(rolled_back)
    assert(conn.scalar_int("SELECT COUNT(*) FROM items") == 2)
end
print("cli_db_polish_ok")
"@ @(
    "cli_db_polish_ok"
)

# Polish: std/subprocess (output, check, check_output, cross-platform shell)
Run-Inline "stdlib_subprocess_polish" @"
import subprocess

res = subprocess.shell("echo hello_subproc").check()
assert(res.output() == "hello_subproc")

out = subprocess.check_output(["cmd.exe", "/c", "echo", "ok_out"])
assert(out.strip() == "ok_out")

failed = False
try
    subprocess.shell("exit 3").check()
catch e
    failed = e.startswith("SubprocessError:")
end
assert(failed)

timed_out = False
try
    subprocess.run(["ping", "-n", "5", "127.0.0.1"], timeout_ms=150)
catch e
    timed_out = e.startswith("TimeoutError:")
end
assert(timed_out)
print("subproc_polish_ok")
"@ @(
    "subproc_polish_ok"
)

Run-Inline "stdlib_subprocess_hardening" @"
import subprocess

# 1. Exact Windows CommandLineToArgvW argument round-trip
r_args = subprocess.run([
    "python", "-c",
    "import sys; print('\\n'.join('ARG:' + a for a in sys.argv[1:]))",
    "hello world", "a\"b", "C:\\dir\\", "x\\\"y", ""
], timeout_ms=10000).check()
lines = r_args.lines()
assert(len(lines) == 5)
assert(lines[0] == "ARG:hello world")
assert(lines[1] == "ARG:a\"b")
assert(lines[2] == "ARG:C:\\dir\\")
assert(lines[3] == "ARG:x\\\"y")
assert(lines[4] == "ARG:")

# 2. Large input_text (>20 KB, exceeding 4 KB pipe buffer) without deadlock
big_in = ("hello_line\n" * 2000)
r_big = subprocess.run(["findstr", "/n", "hello_line"], input_text=big_in, timeout_ms=5000).check()
assert(len(r_big.lines()) == 2000)

# 3. Popen exit code cached across repeated poll()/wait()
p_code = subprocess.popen_shell("exit /b 7")
assert(p_code.wait(3000) == 7)
assert(p_code.poll() == 7)
assert(p_code.wait(0) == 7)

# 4. Popen.close_stdin() sends EOF cleanly
p_in = subprocess.Popen(["findstr", ".*"])
_w = p_in.write("alpha\nbeta\n")
p_in.close_stdin()
out_in = p_in.read_all(3000).replace("\r\n", "\n")
assert(out_in == "alpha\nbeta\n")

# 5. Popen context manager cleans up already-exited process
with subprocess.popen_shell("echo ctx_done") as p_ctx
    assert(p_ctx.wait(3000) == 0)
end

# 6. Non-existent executable returns Err with SubprocessError
r_missing = subprocess.try_run(["__definitely_missing_newpy_exe__"])
assert(r_missing.is_err())

print("subproc_hardening_ok")
"@ @(
    "subproc_hardening_ok"
)

Run-Inline "stdlib_subprocess_batch1" @"
import subprocess
import os

# 1. env override without mutating parent
r_env = subprocess.shell("echo %NEWPY_TEST_VAR%", env={"NEWPY_TEST_VAR": "hello_env"}).check()
assert(r_env.output() == "hello_env")
assert(os.getenv("NEWPY_TEST_VAR") == None)

# 2. clear_env=True with minimal env
sysroot = os.getenv_or("SYSTEMROOT", "C:\\Windows")
r_clr = subprocess.run([
    "cmd.exe", "/c", "echo %ONLY_THIS%:%USERNAME%"
], env={"SYSTEMROOT": sysroot, "ONLY_THIS": "yes"}, clear_env=True).check()
assert(r_clr.output() == "yes:%USERNAME%")

# 3. Popen merge_stderr=False + communicate()
p_sep = subprocess.popen_shell("echo to_out& echo to_err 1>&2", merge_stderr=False)
res_sep = p_sep.communicate(timeout_ms=5000).check()
assert("to_out" in res_sep.stdout and not ("to_err" in res_sep.stdout))
assert("to_err" in res_sep.stderr and not ("to_out" in res_sep.stderr))

# 4. Popen.communicate(input_text=...) with 20 KB input
big_in = ("hello_line\n" * 2000)
p_big = subprocess.Popen(["findstr", "/n", "hello_line"], merge_stderr=False)
res_big = p_big.communicate(input_text=big_in, timeout_ms=5000).check()
assert(len(res_big.lines()) == 2000)

# 5. Popen.read_line()
p_lines = subprocess.popen_shell("echo L1& echo L2& echo L3")
l1 = p_lines.read_line(3000)
l2 = p_lines.read_line(3000)
l3 = p_lines.read_line(3000)
l4 = p_lines.read_line(3000)
assert(l1 != None and l1.strip() == "L1")
assert(l2 != None and l2.strip() == "L2")
assert(l3 != None and l3.strip() == "L3")
assert(l4 == None)
_ = p_lines.wait(3000)

# 6. Popen.is_running() and Popen.terminate()
p_term = subprocess.Popen(["ping", "-n", "10", "127.0.0.1"])
assert(p_term.is_running())
p_term.terminate()
_ = p_term.wait(3000)
assert(not p_term.is_running())

print("subproc_batch1_ok")
"@ @(
    "subproc_batch1_ok"
)

Run-Inline "stdlib_subprocess_batch2" @"
import subprocess

# 1. NUL-safe run_bytes
payload = b"\x00\x01\x02\x00XYZ\xff"
rb = subprocess.run_bytes([
    "python", "-c",
    "import sys; d = sys.stdin.buffer.read(); sys.stdout.buffer.write(d)"
], input_bytes=payload, timeout_ms=5000).check()
assert(len(rb.stdout) == len(payload))
assert(rb.stdout == payload)
assert(subprocess.try_run_bytes(["__missing_bin_newpy__"]).is_err())

# 2. Popen binary I/O (write_bytes, read_bytes_available, read_stderr_bytes_available)
pb = subprocess.Popen([
    "python", "-c",
    "import sys; d = sys.stdin.buffer.read(); sys.stdout.buffer.write(d); sys.stderr.buffer.write(b'E\\x00R')"
], merge_stderr=False)
_wb = pb.write_bytes(payload)
pb.close_stdin()
_ = pb.wait(5000)
# Wait briefly or drain: since wait() closes handles, read before wait!
pb2 = subprocess.Popen([
    "python", "-c",
    "import sys; d = sys.stdin.buffer.read(); sys.stdout.buffer.write(d); sys.stderr.buffer.write(b'E\\x00R')"
], merge_stderr=False)
_wb2 = pb2.write_bytes(payload)
pb2.close_stdin()
got_out = bytes(0)
got_err = bytes(0)
while True
    co = pb2.read_bytes_available()
    ce = pb2.read_stderr_bytes_available()
    if len(co) > 0
        got_out.extend(co)
    end
    if len(ce) > 0
        got_err.extend(ce)
    end
    if len(co) == 0 and len(ce) == 0 and not pb2.is_running()
        got_out.extend(pb2.read_bytes_available())
        got_err.extend(pb2.read_stderr_bytes_available())
        break
    end
end
_ = pb2.wait(3000)
assert(got_out == payload)
assert(got_err == b"E\x00R")

# 3. call and call_shell
assert(subprocess.call(["cmd.exe", "/c", "exit", "/b", "0"]) == 0)
assert(subprocess.call(["cmd.exe", "/c", "exit", "/b", "5"]) == 5)
assert(subprocess.call_shell("exit /b 3") == 3)
call_to = False
try
    _ = subprocess.call(["python", "-c", "import time; time.sleep(5)"], timeout_ms=150)
catch e
    call_to = e.startswith("TimeoutError:")
end
assert(call_to)

# 4. run_streaming and shell_streaming
out_lines: list[str] = []
err_lines: list[str] = []
on_o = fn(line: str) -> void
    out_lines.append(line)
end
on_e = fn(line: str) -> void
    err_lines.append(line)
end
sc = subprocess.shell_streaming("echo S1& echo S2& echo E1 1>&2", on_o, on_e, timeout_ms=5000)
assert(sc == 0)
assert(len(out_lines) == 2 and out_lines[0].strip() == "S1" and out_lines[1].strip() == "S2")
assert(len(err_lines) == 1 and err_lines[0].strip() == "E1")

out_lines2: list[str] = []
on_o2 = fn(line: str) -> void
    out_lines2.append(line)
end
rc2 = subprocess.run_streaming(["cmd.exe", "/c", "echo", "R1"], on_o2, timeout_ms=5000)
assert(rc2 == 0 and len(out_lines2) == 1 and out_lines2[0].strip() == "R1")

print("subproc_batch2_ok")
"@ @(
    "subproc_batch2_ok"
)

Run-Inline "stdlib_subprocess_batch3" @"
import subprocess

# 1. quote_arg, join_args, which_all
assert(subprocess.quote_arg("plain") == "plain")
assert(subprocess.quote_arg("a b") == "\"a b\"")
assert(subprocess.quote_arg("") == "\"\"")
assert(subprocess.join_args(["git", "commit", "-m", "hello world"]) == "git commit -m \"hello world\"")
cmds = subprocess.which_all("cmd")
assert(len(cmds) >= 1)

# 2. Shell-free 3-stage OS pipeline
pres = subprocess.pipeline([
    ["python", "-c", "print('banana\\napple\\ncherry')"],
    ["python", "-c", "import sys; print('\\n'.join(sorted(l.strip() for l in sys.stdin if l.strip())))"],
    ["python", "-c", "import sys; print(sys.stdin.read().upper(), end='')"]
], timeout_ms=5000).check()
assert(pres.lines() == ["APPLE", "BANANA", "CHERRY"])

# pipeline with input_text and try_pipeline error on empty
pres2 = subprocess.pipeline([
    ["python", "-c", "import sys; print(sys.stdin.read().strip()[::-1])"],
    ["python", "-c", "import sys; print('REV:' + sys.stdin.read().strip())"]
], input_text="hello", timeout_ms=5000).check()
assert(pres2.output() == "REV:olleh")
assert(subprocess.try_pipeline([]).is_err())

# 3. Popen.kill_tree() terminates child + grandchild
ptree = subprocess.popen_shell("python -c \"import time; time.sleep(10)\"")
assert(ptree.is_running())
ptree.kill_tree()
assert(not ptree.is_running())

# 4. Fluent Command builder
out = subprocess.command("python").arg("-c").arg("import os, sys; print(os.environ['CMD_K'] + ':' + sys.stdin.read().strip())").env("CMD_K", "ok").input("val").timeout(5000).output()
assert(out == "ok:val")

out2 = subprocess.command("cmd.exe").args(["/c", "echo", "fluent_ok"]).output()
assert(out2 == "fluent_ok")
assert(subprocess.command("cmd.exe").args(["/c", "exit", "/b", "4"]).call() == 4)

p_sp = subprocess.command("cmd.exe").args(["/c", "echo", "spawned"]).spawn()
assert(p_sp.read_all(3000).strip() == "spawned")

slines: list[str] = []
on_sl = fn(line: str) -> void
    slines.append(line)
end
sc = subprocess.command("cmd.exe").args(["/c", "echo", "stream_cmd"]).run_streaming(on_sl)
assert(sc == 0 and len(slines) == 1 and slines[0].strip() == "stream_cmd")

print("subproc_batch3_ok")
"@ @(
    "subproc_batch3_ok"
)

# Polish: std/soup Phase 1 (full entity decoding, unescape/escape, inner_html/outer_html)
Run-Inline "stdlib_soup_phase1_entities_and_html" @"
import soup

assert(soup.unescape("2 &minus; 1 &le; &alpha; &#65; &#x42;") == f"2 {chr(0x2212)} 1 {chr(0x2264)} {chr(0x03B1)} A B")
assert(soup.escape("<a> & \"b\"") == "&lt;a&gt; &amp; &quot;b&quot;")

doc = soup.parse("<div id=\"box\"><p>2 &minus; 1 &mdash; ok</p><br></div>")
box = doc.find_by_id("box")
assert(box != None)
if box != None
    assert("&minus;" not in box.text())
    assert(chr(0x2212) in box.text())
    assert(chr(0x2014) in box.text())
    assert(box.inner_html().startswith("<p>"))
    assert(box.outer_html().startswith("<div id=\"box\">"))
end
print("soup_p1_ok")
"@ @(
    "soup_p1_ok"
)

# Polish: std/soup Phases 2 & 3 (attr operators, stripped_text, links, images, table_rows, script/style skip)
Run-Inline "stdlib_soup_phase2_3_selectors_and_scraping" @"
import soup

html = """
<html><body>
<style>body { color: red; }</style>
<script>var x = 1;</script>
<div class="card featured">
  <a href="https://example.com/docs/intro.html">Intro</a>
  <a href="http://other.org/about">About</a>
  <img src="logo.png" alt="Logo">
  <p>  Hello   world  </p>
</div>
<table>
  <tr><th>Name</th><th>Val</th></tr>
  <tr><td>A</td><td>1</td></tr>
</table>
</body></html>
"""
doc = soup.parse(html)
assert("color: red" not in doc.text())
assert("var x = 1" not in doc.text())
assert(len(doc.select("a[href^=\"https://\"]")) == 1)
assert(len(doc.select("a[href$=\".html\"]")) == 1)
assert(len(doc.select("a[href*=\"other.org\"]")) == 1)
assert(len(doc.select("div[class~=\"featured\"]")) == 1)
assert(len(doc.links()) == 2)
assert(doc.images()[0] == "logo.png")
rows = doc.table_rows()
assert(len(rows) == 2 and rows[0][0] == "Name" and rows[1][1] == "1")
p = doc.find("p")
assert(p != None)
if p != None
    assert(p.stripped_text() == "Hello world")
end
print("soup_p2_3_ok")
"@ @(
    "soup_p2_3_ok"
)

# Polish: std/soup fixes (script/style in DOM, literal <, XML/CDATA, deduplication, quoted selectors, sibling/pseudo, try_parse_file)
Run-Inline "stdlib_soup_fixes_and_xml_selectors" @"
import soup
import fs
import os
import path

# 1. <script>/<style> kept in DOM, excluded from .text(), raw inner_html, self-closing, tag boundary
h1 = "<html><head><style>body{color:red}</style><script src=\"a.js\" /><script>if (a < b && \"</scripting>\" != x) { y = 1; }</script></head><body><p>Hello</p></body></html>"
d1 = soup.parse(h1)
assert("color:red" not in d1.text())
assert("if (a < b" not in d1.text())
assert("Hello" in d1.text())
scripts = d1.find_all("script")
assert(len(scripts) == 2)
assert(len(d1.select("script[src]")) == 1)
assert(scripts[1].text() == "")
assert("a < b" in scripts[1].inner_html())
assert("</scripting>" in scripts[1].inner_html())
assert("<script>if (a < b" in scripts[1].outer_html())

# 2. Literal '<', XML PI, CDATA, unquoted attr before /> and unquoted URL
h2 = "<?xml version=\"1.0\"?><root><p>a < b and price < 10 and <> ok</p><data><![CDATA[1 < 2 && 3 > 2]]></data><div data-x=1/><a href=https://example.com/foo>link</a></root>"
d2 = soup.parse(h2)
assert(d2.find("?xml") == None)
p2 = d2.find("p")
assert(p2 != None)
if let pn = p2
    assert("a < b and price < 10 and <> ok" in pn.text())
end
cd = d2.find("data")
assert(cd != None)
if let cdn = cd
    assert(cdn.text() == "1 < 2 && 3 > 2")
end
dv = d2.find("div")
assert(dv != None)
if let dvn = dv
    assert(dvn.attr("data-x") == "1")
end
lnk = d2.find("a")
assert(lnk != None)
if let lnkn = lnk
    assert(lnkn.attr("href") == "https://example.com/foo")
end

# 3. Selector deduplication, quoted attr values, combinators, pseudo-classes, siblings
h3 = "<div class=\"a\n\t  b\"><div><p id=\"x.y\" title=\"a, b > c [1]\">First</p><span class=\"s\">Second</span><span class=\"s\">Third</span></div></div>"
d3 = soup.parse(h3)
assert(len(d3.select("div p")) == 1)
assert(len(d3.select("p, #x.y")) == 1)
assert(len(d3.select("p[title=\"a, b > c [1]\"]")) == 1)
assert(len(d3.select("div.a.b")) == 1)
if let d3_div = d3.find("div")
    assert(not d3_div.has_class(""))
else
    assert(False)
end
assert(len(d3.select("p[title^=\"\"]")) == 0)
assert(len(d3.select("#")) == 0)
assert(len(d3.select("div >")) == 0)
assert(d3.find_by_id("") == None)
assert(d3.find_by_id("x.y") != None)
assert(len(d3.select("p + span")) == 1)
assert(len(d3.select("p ~ span")) == 2)
if let s_last = d3.select_one("span:last-child")
    assert(s_last.text() == "Third")
else
    assert(False)
end
if let p_first = d3.select_one("p:first-child")
    assert(p_first.text() == "First")
else
    assert(False)
end
if let s_2 = d3.select_one("span:nth-child(2)")
    assert(s_2.text() == "Second")
else
    assert(False)
end
if let p_node = d3.find("p")
    assert(p_node.prev_sibling() == None)
    if let ns = p_node.next_sibling()
        assert(ns.text() == "Second")
    else
        assert(False)
    end
    if let par = p_node.parent
        assert(par.tag == "div")
    else
        assert(False)
    end
else
    assert(False)
end

# 4. Nested tables, surrogate & Latin-1 entities, try_parse_file
ht = "<table><tr><th>Outer</th></tr><tr><td><table><tr><td>Inner</td></tr></table></td></tr></table>"
dt = soup.parse(ht)
trows = dt.table_rows()
assert(len(trows) == 2 and trows[0][0] == "Outer")

assert(soup.unescape("&#xD800;") == chr(0xFFFD))
assert(soup.unescape("&eacute;&uuml;&ntilde;") == f"{chr(0x00E9)}{chr(0x00FC)}{chr(0x00F1)}")

tmp_html = path.join(os.temp_dir(), "newpy_soup_try_parse_test.html")
fs.write_text(tmp_html, "<p>FileOK</p>")
ok_res = soup.try_parse_file(tmp_html)
assert(ok_res.is_ok())
if let p_ok = ok_res.unwrap().find("p")
    assert(p_ok.text() == "FileOK")
else
    assert(False)
end
fs.remove(tmp_html)
err_res = soup.try_parse_file(tmp_html + ".missing")
assert(err_res.is_err())

print("soup_fixes_ok")
"@ @(
    "soup_fixes_ok"
)

# std/gui Phase 1: clipboard, timers, center/min_size/dark_titlebar/on_close
Run-Inline "stdlib_gui_phase1_primitives" @"
import gui

def on_tick(tid: int) -> void
    pass
end

def allow_close() -> int
    return 1
end

gui.clipboard_set("newpy_clip_123")
assert(gui.clipboard_get() == "newpy_clip_123")

win = gui.Window("GUI Phase 1", 400, 300)
win.center_on_screen()
win.set_min_size(300, 200)
win.set_dark_titlebar(True)
win.on_close(fn_ptr(allow_close))
tid = win.set_timer(500, fn_ptr(on_tick))
assert(tid > 0)
win.kill_timer(tid)
win.close()
print("gui_p1_ok")
"@ @(
    "gui_p1_ok"
)

# std/gui Phase 2: Button object, set_enabled/set_visible/set_bounds/focus, placeholder, tooltip
Run-Inline "stdlib_gui_phase2_controls" @"
import gui

win = gui.Window("GUI Phase 2", 400, 300)
btn = win.button("Click", 10, 10, 100, 28)
btn.set_text("Updated")
assert(btn.text() == "Updated")
btn.set_enabled(False)
btn.set_enabled(True)
btn.set_visible(False)
btn.set_visible(True)
btn.set_bounds(12, 12, 120, 30)
win.set_tooltip(btn.hwnd(), "Click this button")

inp = win.input("", 10, 50, 200, 26)
inp.set_placeholder("Search...")
inp.set_value("hello")
assert(inp.value() == "hello")
inp.focus()

win.close()
print("gui_p2_ok")
"@ @(
    "gui_p2_ok"
)

# std/gui Phase 3 & 4: drag-and-drop, keyboard shortcuts, popup context menu
Run-Inline "stdlib_gui_phase3_4_desktop" @"
import gui

def on_drop(files: str) -> void
    pass
end

def on_save(vk: int) -> void
    pass
end

def on_ctx(cid: int) -> void
    pass
end

win = gui.Window("GUI Phase 3-4", 400, 300)
win.on_drop_files(fn_ptr(on_drop))
win.add_shortcut(83, fn_ptr(on_save), ctrl=True)
pm = win.popup_menu()
pm.item("Copy", fn_ptr(on_ctx))
pm.separator()
pm.item("Paste", fn_ptr(on_ctx))
win.close()
print("gui_p3_4_ok")
"@ @(
    "gui_p3_4_ok"
)

# Phase 4: string methods (lstrip, rstrip, count, isdigit, isalpha, splitlines) & explicit generic func calls
Run-Inline "phase4_str_methods_and_generic_func_calls" @"
def id_val[T](x: T) -> T
    return x
end

assert(id_val[str]("hello") == "hello")
assert(id_val[int](42) == 42)

assert("  hi  ".lstrip() == "hi  ")
assert("  hi  ".rstrip() == "  hi")
assert("banana".count("na") == 2)
assert("12345".isdigit())
assert(not "12a45".isdigit())
assert("Hello".isalpha())
assert(not "Hello1".isalpha())

lines = "a\nb\r\nc".splitlines()
assert(len(lines) == 3 and lines[0] == "a" and lines[1] == "b" and lines[2] == "c")
print("phase4_ok")
"@ @(
    "phase4_ok"
)

# Phase 1: assert(cond, msg) and caught exception trace restoration
Run-Inline "phase1_assert_message" @"
caught = ""
try
    assert(False, "must be positive")
catch e
    caught = e
end
assert("AssertionError" in caught and "must be positive" in caught)
print("phase1_assert_ok")
"@ @(
    "phase1_assert_ok"
)

# Phase 1: unhandled exception prints Python-style call stack traceback
$TraceSrc = Join-Path $TmpDir "phase1_trace.np"
$TraceExe = Join-Path $TmpDir "phase1_trace.exe"
Set-Content -Path $TraceSrc -Value @"
def inner()
    raise "boom_from_inner"
end

def outer()
    inner()
end

outer()
"@ -Encoding UTF8
& $Compiler $TraceSrc -o $TraceExe
if ($LASTEXITCODE -ne 0 -or -not (Test-Path $TraceExe)) {
    Write-Host "[FAIL] phase1_unhandled_stack_trace (compile failed)" -ForegroundColor Red
    $Failed++
} else {
    $traceOut = & $TraceExe 2>&1 | Out-String
    $traceRc = $LASTEXITCODE
    if ($traceRc -ne 0 -and $traceOut -like "*Traceback (most recent call last):*" -and $traceOut -like "*in outer*" -and $traceOut -like "*in inner*" -and $traceOut -like "*boom_from_inner*") {
        Write-Host "[PASS] phase1_unhandled_stack_trace" -ForegroundColor Green
        $Passed++
    } else {
        Write-Host "[FAIL] phase1_unhandled_stack_trace (rc=$traceRc out='$traceOut')" -ForegroundColor Red
        $Failed++
    }
}

# Phase 2: streaming fs.File, first-class cli subcommands, and closure-friendly gui helpers
Run-Inline "phase2_fs_cli_gui_powerups" @"
import fs
import cli
import gui

# 1. Streaming fs.File with context manager
p = "build\\test_out\\phase2_stream.txt"
with fs.open(p, "w") as wf
    wf.write("alpha\n")
    wf.write("beta\r\n")
    wf.write("gamma")
    wf.flush()
end

got: list[str] = []
with fs.open(p, "r") as rf
    while True
        line = rf.read_line()
        if line == None
            break
        end
        got.append(line)
    end
end
assert(len(got) == 3 and got[0] == "alpha" and got[1] == "beta" and got[2] == "gamma")

# 2. First-class cli subcommands
root_p = cli.CliParser()
root_p.flag("verbose", "v", "Verbose output")
build_p = cli.CliParser()
build_p.flag("release", "r", "Release mode")
build_p.option("out", "o", "app.exe", "Output path")
root_p.subcommand("build", build_p, "Build the project")

res = root_p.parse(["-v", "build", "--release", "-o", "out.exe", "main.np"])
assert(res.has("verbose"))
assert(res.sub_name == "build")
sr = res.sub_result
assert(sr != None)
if sr != None
    assert(sr.has("release"))
    assert(sr.get("out") == "out.exe")
    assert(sr.get_positional(0) == "main.np")
end
u = root_p.usage("tool")
assert("Commands:" in u and "build" in u)

# 3. Closure-friendly gui helpers
win = gui.Window("Phase 2 GUI", 320, 200)
btn = win.button_fn("Go", 10, 10, 80, 28, fn() -> void
    print("clicked")
end)
tid = win.set_timer_fn(500, fn() -> void
    print("tick")
end)
assert(tid > 0)
win.kill_timer(tid)
pm = win.popup_menu()
pm.item_fn("Action", fn() -> void
    print("menu")
end)
win.close()
print("phase2_ok")
"@ @(
    "phase2_ok"
)

# Custom modal & modeless dialogs in std/gui
Run-Inline "stdlib_gui_modal_and_modeless_dialogs" @"
import gui

win = gui.Window("Main App", 400, 300)

# Modeless dialog
find_dlg = win.dialog("Find", 280, 110, resizable=True)
find_dlg.label("Search:", 12, 14, 60, 22)
find_dlg.input("", 76, 12, 180, 24)
find_dlg.show()
find_dlg.close()

# Modal dialog with controls updated before end_modal(42), readable after show_modal()
modal_dlg = win.dialog("Settings", 360, 240)
modal_dlg.label("Modal test", 16, 16, 200, 24)
in_name = modal_dlg.input("Ada", 16, 44, 160, 24)
ta = modal_dlg.textarea("init", 16, 74, 160, 48)
sel = modal_dlg.select(["Python", "Rust", "NewPy"], 16, 128, 160, 24)
cb = modal_dlg.checkbox("Enable", 190, 44, 120, 24, False)
sl = modal_dlg.slider(190, 76, 120, 24, 0, 100, 10)
sp = modal_dlg.spinbox(190, 108, 80, 24, 0, 20, 1)
modal_dlg.set_timer_fn(30, fn() -> void
    in_name.set_value("Grace Hopper")
    ta.set_value("line1\r\nline2")
    sel.set_selected_index(1)
    cb.set_checked(True)
    sl.set_value(80)
    sp.set_value(7)
    modal_dlg.end_modal(42)
end)
rc = modal_dlg.show_modal()
assert(rc == 42)
assert(not modal_dlg.is_alive())
assert(in_name.value() == "Grace Hopper")
assert(ta.value() == "line1\r\nline2")
assert(sel.value() == "Rust")
assert(cb.is_checked())
assert(sl.value() == 80)
assert(sp.value() == 7)

# Sequential modal dialog: deferred destroy of modal #1 must not break modal #2
modal_dlg2 = win.dialog("Second Modal", 300, 140)
in2 = modal_dlg2.input("before", 16, 16, 180, 24)
modal_dlg2.set_timer_fn(30, fn() -> void
    in2.set_value("after")
    modal_dlg2.end_modal(1)
end)
rc2 = modal_dlg2.show_modal()
assert(rc2 == 1)
assert(in2.value() == "after")

win.close()
print("gui_dialogs_ok")
"@ @(
    "gui_dialogs_ok"
)

Run-Inline "stdlib_gui_hardening_and_parity" @"
import gui

win = gui.Window("Hardening Test", 420, 320)
assert(win.dpi_scale() > 0.0)

# rgba channel clamping
c1 = gui.rgba(-10, 300, 128, 999)
c2 = gui.rgba(0, 255, 128, 255)
assert(c1 == c2)

# Table with '|' in column/cell text (\x1f packing)
tbl = win.table(["A|B", "C|D"], 10, 10, 380, 120)
tbl.add_row(["1|2", "3|4"])
assert(tbl.row_count() == 1)
tbl.select_row(0)
tbl.set_cell(0, 1, "updated|val")
assert(tbl.selected_row() == 0)

# Select with '|' in options
sel = win.select(["x|1", "y|2"], 10, 135, 160, 26)
assert(sel.selected_index() == 0)
sel.set_selected_index(1)
assert(sel.selected_index() == 1)
sel.set_options(["a|b", "c|d"])
assert(sel.selected_index() == 0)

# Slider & Checkbox parity
cb = win.checkbox("Check", 10, 170, 100, 24, False)
cb.set_text("Updated")
assert(cb.text() == "Updated")
cb.set_checked(True)
assert(cb.is_checked())

sl = win.slider(10, 200, 150, 24, 0, 100, 25)
assert(sl.value() == 25)
sl.set_value(75)
assert(sl.value() == 75)

# Timer set + kill
tid = win.set_timer_fn(500, fn() -> void
    assert(True)
end)
assert(tid > 0)
win.kill_timer(tid)

# Layout: remainder distribution, explicit cross-axis width, nested tag visibility, GridLayout.add_grid
dist = gui._layout_distribute(100, [0, 0, 0], [1, 1, 1], [0, 0, 0], [0, 0, 0])
assert(dist[0] == 34 and dist[1] == 33 and dist[2] == 33)

vb = gui.VBox()
vb.add(cb.hwnd(), height=24, width=90, tag="c")
sub_hb = gui.HBox()
sub_hb.add(sl.hwnd(), width=100, tag="s")
vb.add_hbox(sub_hb, height=30, tag="grp")
vb.apply(0, 0, 300, 200, False)
if let rc = vb.rect_of("c")
    assert(rc.w == 90)
end
vb.set_visible("grp", False)
vb.apply(0, 0, 300, 200, False)
if let rs = vb.rect_of("s")
    assert(rs.w == 0 and rs.h == 0)
end

outer_g = gui.GridLayout(1, 1)
outer_g.set_padding(0, 0, 0, 0)
inner_g = gui.GridLayout(1, 1)
outer_g.add_grid(inner_g, 0, 0, tag="ig")
outer_g.apply(0, 0, 100, 100, False)
if let rig = outer_g.rect_of("ig")
    assert(rig.w == 100 and rig.h == 100)
end

win.close()
print("gui_hardening_ok")
"@ @(
    "gui_hardening_ok"
)

Run-Inline "stdlib_gui_batch1_closures_and_events" @"
import gui

win = gui.Window("Batch 1 Test", 480, 360)
dlg = win.dialog("Modal Batch 1", 320, 220)

# One-shot timeout inside modal dialog + second timeout to end modal
timeout_count = 0
dlg.set_timeout_fn(15, fn() -> void
    timeout_count += 1
end)
dlg.set_timeout_fn(50, fn() -> void
    dlg.end_modal(7)
end)

# Wire *_fn handlers on dialog-owned controls
tb = dlg.toolbar()
tb.add_button_fn("Run", -1, fn() -> void => assert(True))

cb = dlg.checkbox("Check", 10, 40, 100, 24, False)
cb.on_change_fn(fn() -> void => assert(True))

inp = dlg.input("hello", 10, 70, 140, 24)
inp.on_change_fn(fn() -> void => assert(True))
inp.on_key_fn(fn(vk: int) -> void => assert(vk >= 0))

tabs = dlg.tabs(["A", "B"], 10, 100, 140, 60)
tabs.on_change_fn(fn(idx: int) -> void => assert(idx >= 0))

tbl = dlg.table(["Col"], 160, 40, 140, 60)
tbl.on_select_fn(fn(row: int) -> void => assert(row >= 0))
tbl.add_context_item_fn("Inspect", fn(row: int) -> void => assert(row >= 0))

tv = dlg.treeview(160, 105, 140, 55)
tv.on_select_fn(fn(txt: str) -> void => assert(len(txt) >= 0))
tv.add_context_item_fn("Open", fn(txt: str) -> void => assert(len(txt) >= 0))

pg = dlg.propgrid(10, 165, 140, 40)
pg.on_change_str_fn(fn(msg: str) -> void => assert(len(msg) >= 0))

ed = dlg.code_editor(160, 165, 140, 40)
ed.on_cursor_fn(fn(ln: int, col: int) -> void => assert(ln >= 0 and col >= 0))
ed.on_gutter_click_fn(fn(ln: int) -> void => assert(ln >= 0))
ed.on_save_fn(fn() -> void => assert(True))
ed.on_hover_fn(fn(ln: int, col: int) -> void => assert(ln >= 0 and col >= 0))
ed.add_context_item_fn("Fmt", fn() -> void => assert(True))

hl = dlg.html_lite(10, 165, 10, 10)
hl.on_link_fn(fn(href: str) -> void => assert(len(href) >= 0))
hl.on_hover_link_fn(fn(href: str) -> void => assert(len(href) >= 0))

cv = dlg.canvas(20, 165, 20, 20)
cv.on_paint_fn(fn(w: int, h: int) -> void => assert(w >= 0 and h >= 0))
cv.on_mouse_down_fn(fn(x: int, y: int, b: int) -> void => assert(b >= 0))
cv.on_key_down_fn(fn(vk: int) -> void => assert(vk >= 0))
cv.on_resize_fn(fn(w: int, h: int) -> void => assert(w >= 0 and h >= 0))

rc = dlg.show_modal()
assert(rc == 7)
assert(timeout_count == 1)
assert(len(gui._gui_int_free) > 0)
assert(len(gui._gui_int2_free) > 0)
assert(len(gui._gui_int3_free) > 0)

win.close()
print("gui_batch1_ok")
"@ @(
    "gui_batch1_ok"
)

Run-Inline "stdlib_gui_batch2_and_3" @"
import gui
import thread

win = gui.Window("Batch 2 & 3 Test", 480, 360)
assert(win.dp(100) >= 100)

# String shortcut parsing
assert(win.bind_shortcut("Ctrl+Shift+P", fn() -> void => assert(True)))
assert(not win.bind_shortcut("Ctrl+NotAKey", fn() -> void => assert(True)))

# Menu item IDs & state
pm = win.popup_menu()
id1 = pm.item_fn("Open", fn() -> void => assert(True))
assert(id1 > 0)
assert(pm.is_enabled(id1))
pm.set_enabled(id1, False)
assert(not pm.is_enabled(id1))
assert(not pm.is_checked(id1))
pm.set_checked(id1, True)
assert(pm.is_checked(id1))
pm.set_text(id1, "Open File...")

# Panel layouts & client rect
p = win.panel(10, 10, 200, 120)
assert(p.client_width() > 0 and p.client_height() > 0)
p_lbl = p.label("Inside", 0, 0, 80, 24)
p_vb = gui.VBox()
p_vb.set_padding(0, 0, 0, 0)
p_vb.add(p_lbl.hwnd(), height=24, margin_l=4, margin_t=2, margin_r=6, margin_b=8, tag="pl")
p.set_vbox(p_vb)
if let r = p_vb.rect_of("pl")
    assert(r.x == 4 and r.y == 2)
end

# ScrollPanel
sp = win.scroll_panel(10, 140, 200, 100, 500)
sp_c = sp.content()
sp_c.label("Scrolled", 10, 300, 100, 24)
sp.set_content_height(800)
sp.scroll_to(120)
assert(sp.scroll_y() == 120)

# Cross-thread post_fn into modal dialog
dlg = win.dialog("Post Test", 260, 120)
posted = 0
worker = fn() -> void
    cb_post = fn() -> void
        posted += 1
        dlg.end_modal(99)
    end
    dlg.post_fn(cb_post)
end
t = thread.spawn_fn(worker)
rc = dlg.show_modal()
t.join()
assert(rc == 99 and posted == 1)

# Typecheck reference to prompt_text and prompt_choice
pt_fn = gui.prompt_text
pc_fn = gui.prompt_choice

win.close()
print("gui_batch2_3_ok")
"@ @(
    "gui_batch2_3_ok"
)

Run-Inline "stdlib_gui_batch4_controls_and_theming" @"
import gui

_dm = gui.is_system_dark_mode()

win = gui.Window("Batch 4 Test", 560, 420)

# Table upgrades: get_cell, sort_by_column, set_sortable, remove_row, on_double_click_fn
tbl = win.table(["Name", "Score"], 10, 10, 250, 100)
tbl.add_row(["Zed", "10"])
tbl.add_row(["Alpha", "20"])
tbl.set_sortable(True)
tbl.sort_by_column(0, True)
assert(tbl.get_cell(0, 0) == "Alpha")
tbl.remove_row(1)
assert(tbl.row_count() == 1)
tbl.on_double_click_fn(fn(r: int) -> void => assert(r >= 0))

# TreeView upgrades: item_text, set_item_text, collapse, remove_item, on_double_click_fn
tv = win.treeview(270, 10, 250, 100)
r1 = tv.add_root("Root")
c1 = tv.add_child(r1, "Child")
tv.expand(r1)
assert(tv.item_text(c1) == "Child")
tv.set_item_text(c1, "Renamed")
assert(tv.item_text(c1) == "Renamed")
tv.collapse(r1)
tv.remove_item(c1)
tv.on_double_click_fn(fn(s: str) -> void => assert(len(s) >= 0))

# Tabs upgrades: tab_count, selected_index, select_tab, add_tab, set_tab_title, remove_tab
tabs = win.tabs(["One", "Two"], 10, 120, 250, 80)
assert(tabs.tab_count() == 2)
assert(tabs.selected_index() == 0)
tabs.select_tab(1)
assert(tabs.selected_index() == 1)
p3 = tabs.add_tab("Three")
assert(tabs.tab_count() == 3)
tabs.set_tab_title(2, "3rd")
tabs.remove_tab(2)
assert(tabs.tab_count() == 2)

# ListBox
lb = win.listbox(270, 120, 250, 80)
lb.add_item("First")
lb.add_item("Second")
assert(lb.count() == 2)
assert(lb.item_text(1) == "Second")
lb.set_selected_index(1)
assert(lb.selected_index() == 1)
assert(lb.selected_text() == "Second")
lb.on_select_fn(fn(i: int) -> void => assert(i >= 0))
lb.on_double_click_fn(fn(i: int) -> void => assert(i >= 0))
lb.remove_item(0)
assert(lb.count() == 1)
lb.clear()
assert(lb.count() == 0)

# SpinBox, RadioButton, Separator, Hyperlink, DatePicker, set_font
sb = win.spinbox(10, 210, 100, 26, 0, 100, 15)
assert(sb.value() == 15)
sb.set_value(42)
assert(sb.value() == 42)
sb.set_range(0, 200)
sb.on_change_fn(fn() -> void => assert(True))

rb1 = win.radio("Opt A", 120, 210, 80, 24, True, True)
rb2 = win.radio("Opt B", 210, 210, 80, 24, False, False)
assert(rb1.is_selected())
rb2.set_selected(True)
assert(rb2.is_selected())
rb1.set_text("Opt A2")
assert(rb1.text() == "Opt A2")
rb1.on_change_fn(fn() -> void => assert(True))

sep = win.separator(10, 244, 510, 2, False)
gui.set_font(rb1.hwnd(), "Segoe UI", 10, True, False)

hl = win.hyperlink("<a>Click</a>", 10, 254, 120, 24)
hl.on_click_fn(fn(u: str) -> void => assert(len(u) >= 0))

dp = win.datepicker(140, 254, 140, 26)
dp.set_value(2026, 5, 15)
assert(dp.value() == "2026-05-15")
dp.on_change_fn(fn(d: str) -> void => assert(len(d) >= 0))

# TrayIcon
ti = win.tray_icon("NewPy Tray")
ti.set_tooltip("Updated Tray")
ti.on_click_fn(fn() -> void => assert(True))
tm = win.popup_menu()
tm.item_fn("Exit", fn() -> void => assert(True))
ti.set_menu(tm)
ti.remove()

win.close()
print("gui_batch4_ok")
"@ @(
    "gui_batch4_ok"
)

# --- DAP Debugger End-to-End ---
Write-Host "Running dap_e2e..." -NoNewline
$dapSrc = Join-Path $TmpDir "dap_e2e.np"
$dapExe = Join-Path $TmpDir "dap_e2e.exe"
@"
def add_one(x: int) -> int
    res: int = x + 1
    return res
end

def main() -> int
    total: int = 0
    for i in range(2)
        total = total + add_one(i)
    end
    return total
end
"@ | Set-Content -Path $dapSrc -Encoding UTF8

& $Compiler -g $dapSrc -o $dapExe 2>&1 | Out-Null
if ($LASTEXITCODE -ne 0 -or -not (Test-Path $dapExe)) {
    Write-Host " FAIL (compile failed)" -ForegroundColor Red
    $Failed++
} else {
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $Compiler
    $psi.Arguments = "dap"
    $psi.UseShellExecute = $false
    $psi.RedirectStandardInput = $true
    $psi.RedirectStandardOutput = $true
    $psi.CreateNoWindow = $true
    $proc = [System.Diagnostics.Process]::Start($psi)

    function Send-Dap($p, $seq, $cmd, $argsJson) {
        $body = "{`"seq`":$seq,`"type`":`"request`",`"command`":`"$cmd`",`"arguments`":$argsJson}"
        $frame = "Content-Length: $($body.Length)`r`n`r`n$body"
        $p.StandardInput.Write($frame)
        $p.StandardInput.Flush()
    }

    $escExe = $dapExe.Replace("\", "\\")
    $escSrc = $dapSrc.Replace("\", "\\")
    Send-Dap $proc 1 "initialize" "{}"
    Send-Dap $proc 2 "launch" "{`"program`":`"$escExe`"}"
    Send-Dap $proc 3 "setBreakpoints" "{`"source`":{`"path`":`"$escSrc`"},`"breakpoints`":[{`"line`":2}]}"
    Send-Dap $proc 4 "configurationDone" "{}"
    Start-Sleep -Milliseconds 300
    Send-Dap $proc 5 "threads" "{}"
    Send-Dap $proc 6 "stackTrace" "{`"threadId`":1}"
    Send-Dap $proc 7 "scopes" "{`"frameId`":1}"
    Send-Dap $proc 8 "variables" "{`"variablesReference`":2}"
    Send-Dap $proc 9 "variables" "{`"variablesReference`":3}"
    Send-Dap $proc 10 "continue" "{`"threadId`":1}"
    Start-Sleep -Milliseconds 300
    Send-Dap $proc 11 "disconnect" "{}"
    $proc.StandardInput.Close()
    $out = $proc.StandardOutput.ReadToEnd()
    $proc.WaitForExit(5000) | Out-Null
    if (-not $proc.HasExited) { $proc.Kill() }

    $bpHits = ([regex]::Matches($out, '"reason":"breakpoint"')).Count
    $ok = ($out -match '"event":"initialized"') -and
          ($out -match '"verified":true') -and
          ($bpHits -ge 2) -and
          ($out -match '"Main Thread"') -and
          ($out -match 'add_one') -and
          ($out -match '"name":"Locals"') -and
          ($out -match '"name":"Registers"') -and
          ($out -match '"name":"RIP"')
    if ($ok) {
        Write-Host " PASS" -ForegroundColor Green
        $Passed++
    } else {
        Write-Host " FAIL (unexpected DAP output: bpHits=$bpHits)" -ForegroundColor Red
        $Failed++
    }
}

Write-Host ""

# Bitwise operator unit tests (examples/test_bitwise.np)
if (Test-MatchesFilter "examples/test_bitwise.np") {
    Write-Host -NoNewline "Test: examples/test_bitwise.np ..."
    & $Compiler (Join-Path $Root "examples\test_bitwise.np") -O0 -o (Join-Path $TmpDir "test_bitwise.exe") --run | Out-Null
    if ($LASTEXITCODE -eq 0) {
        Write-Host " PASS" -ForegroundColor Green
        $Passed++
    } else {
        Write-Host " FAIL (exit $LASTEXITCODE)" -ForegroundColor Red
        $Failed++
    }
}

# Image stdlib unit tests (examples/test_image.np)
if (Test-MatchesFilter "examples/test_image.np") {
    Write-Host -NoNewline "Test: examples/test_image.np ..."
    & $Compiler (Join-Path $Root "examples\test_image.np") -O0 -o (Join-Path $TmpDir "test_image.exe") --run | Out-Null
    if ($LASTEXITCODE -eq 0) {
        Write-Host " PASS" -ForegroundColor Green
        $Passed++
    } else {
        Write-Host " FAIL (exit $LASTEXITCODE)" -ForegroundColor Red
        $Failed++
    }
    Remove-Item -Force -ErrorAction SilentlyContinue "test_image_out.png","test_image_out.jpg","test_image_out.bmp"
}

# Match polish unit tests (examples/test_match_polish.np)
if (Test-MatchesFilter "examples/test_match_polish.np") {
    Write-Host -NoNewline "Test: examples/test_match_polish.np ..."
    & $Compiler (Join-Path $Root "examples\test_match_polish.np") -O0 -o (Join-Path $TmpDir "test_match_polish.exe") --run | Out-Null
    if ($LASTEXITCODE -eq 0) {
        Write-Host " PASS" -ForegroundColor Green
        $Passed++
    } else {
        Write-Host " FAIL (exit $LASTEXITCODE)" -ForegroundColor Red
        $Failed++
    }
}

# M35: Optional chaining (?.) & unreachable match arm warnings
Run-Inline "m35_optional_chaining" @"
class Profile
    bio: str?
    def tag(self) -> str
        return self.bio ?? "none"
    end
end

class User
    name: str
    profile: Profile?
    def greet(self) -> str
        return f"Hi {self.name}"
    end
end

u1: User? = User("Ada", Profile("compiler dev"))
u2: User? = User("Bob", None)
u3: User? = None

assert((u1?.name ?? "anon") == "Ada")
assert((u3?.name ?? "anon") == "anon")
assert((u1?.profile?.bio ?? "empty") == "compiler dev")
assert((u2?.profile?.bio ?? "empty") == "empty")
assert((u3?.profile?.bio ?? "empty") == "empty")
assert((u1?.greet() ?? "none") == "Hi Ada")
assert((u3?.greet() ?? "none") == "none")
assert((u1?.profile?.tag() ?? "x") == "compiler dev")
assert((u2?.profile?.tag() ?? "x") == "x")

s1: str? = "hello"
s2: str? = None
assert((s1?.upper() ?? "NONE") == "HELLO")
assert((s2?.upper() ?? "NONE") == "NONE")
print("m35_opt_chain_ok")
"@ @(
    "m35_opt_chain_ok"
)

if (Test-MatchesFilter "m35_unreachable_match_warning") {
    $umFile = Join-Path $TmpDir "m35_unreach.np"
    Set-Content -Path $umFile -Value "def f(x: int) -> int`n    match x`n        case _`n            return 1`n        case 2`n            return 2`n    end`nend`nprint(f(1))`n" -Encoding UTF8
    $umOut = & $Compiler --check --deny-warnings $umFile 2>&1 | Out-String
    if ($LASTEXITCODE -ne 0 -and $umOut -match "unreachable match arm") {
        Write-Host "[PASS] m35_unreachable_match_warning" -ForegroundColor Green
        $Passed++
    } else {
        Write-Host "[FAIL] m35_unreachable_match_warning (got: $umOut)" -ForegroundColor Red
        $Failed++
    }
}

# M37: 0.10.0 Stress Suite (examples/test_stress_0_10.np)
if (Test-MatchesFilter "examples/test_stress_0_10.np") {
    Write-Host -NoNewline "Test: examples/test_stress_0_10.np ..."
    & $Compiler (Join-Path $Root "examples\test_stress_0_10.np") -O0 -o (Join-Path $TmpDir "test_stress_0_10.exe") --run | Out-Null
    if ($LASTEXITCODE -eq 0) {
        Write-Host " PASS" -ForegroundColor Green
        $Passed++
    } else {
        Write-Host " FAIL (exit $LASTEXITCODE)" -ForegroundColor Red
        $Failed++
    }
}

# M39: match tuple destructuring & const bindings
Run-Inline "m39_match_tuple_and_const" @"
const MAX_LIMIT = 100
const LABEL: str = "NewPy"

def describe_pair(p: tuple[int, str]) -> str
    return match p
        case (0, s) => f"zero:{s}"
        case (1..=10, "ok") => "small_ok"
        case (n, _) => f"other:{n}"
    end
end

def check_stmt(t: tuple[int, int]) -> int
    match t
        case (0, 0)
            return 0
        case (x, 0)
            return x
        case (0, y)
            return y
        case (x, y)
            return x + y
    end
end

assert(MAX_LIMIT == 100 and LABEL == "NewPy")
assert(describe_pair((0, "hi")) == "zero:hi")
assert(describe_pair((5, "ok")) == "small_ok")
assert(describe_pair((42, "no")) == "other:42")
assert(check_stmt((0, 0)) == 0 and check_stmt((7, 0)) == 7 and check_stmt((3, 4)) == 7)
print("m39_ok")
"@ @(
    "m39_ok"
)

Expect-CompileError "m39_const_reassign_rejected" @"
const X = 10
X = 20
"@ "cannot reassign const variable"

Expect-CompileError "m39_const_aug_rejected" @"
const X = 10
X += 1
"@ "cannot mutate const variable"

# M41: Unused-import warnings & --time phase profiling
if (Test-MatchesFilter "m41_unused_import_warning") {
    $uiFile = Join-Path $TmpDir "m41_unused_imp.np"
    Set-Content -Path $uiFile -Value "import math`nimport json`nprint(math.floor(3.7))`n" -Encoding UTF8
    $uiOut = & $Compiler --check --deny-warnings $uiFile 2>&1 | Out-String
    if ($LASTEXITCODE -ne 0 -and $uiOut -match "unused import 'json'" -and -not ($uiOut -match "unused import 'math'")) {
        Write-Host "[PASS] m41_unused_import_warning" -ForegroundColor Green
        $Passed++
    } else {
        Write-Host "[FAIL] m41_unused_import_warning (got: $uiOut)" -ForegroundColor Red
        $Failed++
    }
}

if (Test-MatchesFilter "m41_compile_timing") {
    $tmFile = Join-Path $TmpDir "m41_time.np"
    Set-Content -Path $tmFile -Value "print(1 + 2)`n" -Encoding UTF8
    $tmOut = & $Compiler --check --time $tmFile 2>&1 | Out-String
    if ($LASTEXITCODE -eq 0 -and $tmOut -match "\[time\] parse=.*typecheck=.*total=") {
        Write-Host "[PASS] m41_compile_timing" -ForegroundColor Green
        $Passed++
    } else {
        Write-Host "[FAIL] m41_compile_timing (got: $tmOut)" -ForegroundColor Red
        $Failed++
    }
}

# M42: Result[T, E] in std/err, postfix ? propagation & contextual type aliases
Run-Inline "m42_result_try_and_type_aliases" @"
import err
from err import Result

type IntResult = Result[int, str]
type StrResult = err.Result[str, str]
type MyRes[T] = Result[T, str]
type Pair[T] = tuple[T, T]

# Contextual 'type' remains a valid identifier
type = "contextual_ok"
assert(type == "contextual_ok")

enum CustomRes
    Ok(int)
    Err(str)
end

defer_log: list[str] = []

def parse_pos(x: int) -> IntResult
    if x < 0
        return IntResult.Err("negative")
    end
    return IntResult.Ok(x * 2)
end

def format_pos(x: int) -> StrResult
    v = parse_pos(x)?
    return StrResult.Ok(f"val={v}")
end

def sum_two(a: int, b: int) -> MyRes[int]
    x = parse_pos(a)?
    y = parse_pos(b)?
    return IntResult.Ok(x + y)
end

def with_defer_res(x: int) -> IntResult
    defer defer_log.append("res_cleanup")
    v = parse_pos(x)?
    return IntResult.Ok(v + 1)
end

def maybe_half(x: int) -> int?
    if x < 0
        return None
    end
    return x // 2
end

def opt_to_str(x: int) -> str?
    defer defer_log.append("opt_cleanup")
    h = maybe_half(x)?
    return f"half={h}"
end

def custom_step(x: int) -> CustomRes
    if x == 0
        return CustomRes.Err("zero")
    end
    return CustomRes.Ok(x + 10)
end

def custom_to_str(x: int) -> StrResult
    v = custom_step(x)?
    return StrResult.Ok(f"c={v}")
end

def describe_int(r: IntResult) -> str
    return match r
        case IntResult.Ok(v) => f"ok:{v}"
        case IntResult.Err(e) => f"err:{e}"
    end
end

def describe_str(r: StrResult) -> str
    match r
        case StrResult.Ok(s)
            return f"ok:{s}"
        case StrResult.Err(e)
            return f"err:{e}"
    end
end

def make_pair(a: int) -> Pair[int]
    return (a, a + 1)
end

assert(describe_str(format_pos(5)) == "ok:val=10")
assert(describe_str(format_pos(-2)) == "err:negative")
assert(describe_int(sum_two(3, 4)) == "ok:14")
assert(describe_int(sum_two(3, -1)) == "err:negative")

assert(describe_int(with_defer_res(-5)) == "err:negative")
assert(describe_int(with_defer_res(4)) == "ok:9")
assert((opt_to_str(10) ?? "none") == "half=5")
assert((opt_to_str(-1) ?? "none") == "none")
assert(len(defer_log) == 4)
assert(defer_log[0] == "res_cleanup" and defer_log[1] == "res_cleanup")
assert(defer_log[2] == "opt_cleanup" and defer_log[3] == "opt_cleanup")

assert(describe_str(custom_to_str(5)) == "ok:c=15")
assert(describe_str(custom_to_str(0)) == "err:zero")

p = make_pair(7)
assert(p[0] == 7 and p[1] == 8)
print("m42_ok")
"@ @(
    "m42_ok"
)

Expect-CompileError "m42_try_outside_fn_rejected" @"
x: int? = None
y = x?
"@ "only be used inside a function"

Expect-CompileError "m42_try_non_opt_non_result_rejected" @"
def f(x: int) -> int?
    return x?
end
"@ "can only be applied to optional types"

Expect-CompileError "m42_try_opt_wrong_return_rejected" @"
def f(x: int?) -> int
    return x?
end
"@ "requires enclosing function to return an optional type"

Expect-CompileError "m42_try_result_err_mismatch_rejected" @"
from err import Result
type R1 = Result[int, str]
type R2 = Result[int, int]
def f(r: R1) -> R2
    v = r?
    return R2.Ok(v)
end
"@ "error type mismatch"

Expect-CompileError "m42_cyclic_type_alias_rejected" @"
type A = B
type B = A
x: A = 1
"@ "cyclic type alias"

# M43: Contextual impl blocks (struct/enum/generic enum), Result[T, E] methods, direct generic enum construction & if/while let enum patterns
Run-Inline "m43_impl_blocks_and_result_ergonomics" @"
import err
from err import Result

# Contextual 'impl' remains a valid identifier
impl = 123
assert(impl == 123)

struct Vec2
    x: i64
    y: i64
end

impl Vec2
    def manhattan(self) -> int
        return self.x + self.y
    end

    def scale(self, k: int) -> Vec2
        return Vec2(self.x * k, self.y * k)
    end
end

enum Shape
    Circle(int)
    Rect(int, int)
end

impl Shape
    def area_approx(self) -> int
        return match self
            case Shape.Circle(r) => 3 * r * r
            case Shape.Rect(w, h) => w * h
        end
    end
end

def parse_num(n: int) -> Result[int, str]
    if n < 0
        return err.Result[int, str].Err("neg")
    end
    return Result[int, str].Ok(n * 10)
end

class Item
    val: int
    def get(self) -> int
        return self.val
    end
end

enum Maybe[T]
    Some(T)
    Nothing
end

impl Maybe[T]
    def is_some(self) -> bool
        return match self
            case Maybe.Some(_) => True
            case Maybe.Nothing => False
        end
    end
end

items: list[Item] = [Item(5), Item(9)]
idx = 1
assert(items[idx].get() == 9)

m1 = Maybe[Item].Some(Item(42))
m2 = Maybe[int].Nothing
assert(m1.is_some())
assert(not m2.is_some())

ok_r = parse_num(3)
err_r = parse_num(-1)
assert(ok_r.is_ok() and not ok_r.is_err())
assert(err_r.is_err() and not err_r.is_ok())
assert(ok_r.unwrap() == 30)
assert(ok_r.unwrap_or(99) == 30)
assert(err_r.unwrap_or(99) == 99)

caught = ""
try
    _ = err_r.unwrap()
catch e
    caught = e
end
assert(caught == "called unwrap() on Err(neg)")

got = 0
if let Result.Ok(v) = parse_num(4)
    got = v
else
    got = -1
end
assert(got == 40)

err_msg = ""
if let err.Result.Err(e) = parse_num(-2)
    err_msg = e
end
assert(err_msg == "neg")

step = 3
def next_res(k: int) -> Result[int, str]
    if k <= 0
        return Result[int, str].Err("done")
    end
    return Result[int, str].Ok(k)
end

total = 0
while let Result.Ok(v) = next_res(step)
    total += v
    step -= 1
end
assert(total == 6)

v = Vec2(3, 4)
assert(v.manhattan() == 7)
v2 = v.scale(2)
assert(v2.manhattan() == 14)

sh = Shape.Rect(4, 5)
assert(sh.area_approx() == 20)
print("m43_ok")
"@ @(
    "m43_ok"
)

Expect-CompileError "m43_impl_unknown_type_rejected" @"
impl Ghost
    def f(self) -> int
        return 1
    end
end
"@ "unknown struct, enum, or class"

Expect-CompileError "m43_impl_duplicate_method_rejected" @"
struct P
    x: i64
end
impl P
    def f(self) -> int
        return 1
    end
    def f(self) -> int
        return 2
    end
end
"@ "duplicate method"

Expect-CompileError "m43_impl_bad_type_params_rejected" @"
enum Box[T, U]
    A(T)
    B(U)
end
impl Box[T]
    def f(self) -> int
        return 1
    end
end
"@ "expects 2 type parameter"

# M44: LSP symbols (struct/enum/trait/type/const/impl) & workspace/symbol
if (Test-MatchesFilter "m44_lsp_symbols_and_workspace") {
    $wsDir = Join-Path $TmpDir "m44_lsp_ws"
    New-Item -ItemType Directory -Force -Path $wsDir | Out-Null
    $f1 = Join-Path $wsDir "alpha.np"
    $f2 = Join-Path $wsDir "beta.np"
    Set-Content -Path $f1 -Value "const MAX_N = 100`ntype IntRes = Result[int, str]`nstruct Vec2`n    x: i64`nend`nimpl Vec2`n    def norm(self) -> int`n        return self.x`n    end`nend`nenum Color`n    Red`nend`ntrait Showable`n    def show(self) -> str`nend`n" -Encoding UTF8
    Set-Content -Path $f2 -Value "def helper_calc(a: int) -> int`n    return a * 2`nend`n" -Encoding UTF8

    $rootUri = "file:///" + ($wsDir -replace "\\", "/")
    $uri1 = "file:///" + ($f1 -replace "\\", "/")
    $src1 = [System.IO.File]::ReadAllText($f1)
    function Make-LspFrame([string]$json) {
        $bytes = [System.Text.Encoding]::UTF8.GetByteCount($json)
        return "Content-Length: $bytes`r`n`r`n$json"
    }
    $m1 = @{ jsonrpc="2.0"; id=1; method="initialize"; params=@{ rootUri=$rootUri } } | ConvertTo-Json -Compress -Depth 5
    $m2 = @{ jsonrpc="2.0"; method="textDocument/didOpen"; params=@{ textDocument=@{ uri=$uri1; languageId="newpy"; version=1; text=$src1 } } } | ConvertTo-Json -Compress -Depth 5
    $m3 = @{ jsonrpc="2.0"; id=2; method="textDocument/documentSymbol"; params=@{ textDocument=@{ uri=$uri1 } } } | ConvertTo-Json -Compress -Depth 5
    $m4 = @{ jsonrpc="2.0"; id=3; method="workspace/symbol"; params=@{ query="helper" } } | ConvertTo-Json -Compress -Depth 5
    $m5 = @{ jsonrpc="2.0"; id=4; method="shutdown"; params=$null } | ConvertTo-Json -Compress -Depth 5
    $m6 = @{ jsonrpc="2.0"; method="exit"; params=$null } | ConvertTo-Json -Compress -Depth 5
    $payload = (Make-LspFrame $m1) + (Make-LspFrame $m2) + (Make-LspFrame $m3) + (Make-LspFrame $m4) + (Make-LspFrame $m5) + (Make-LspFrame $m6)

    $lspOut = $payload | & $Compiler lsp 2>$null | Out-String
    if ($LASTEXITCODE -eq 0 -and $lspOut -match '"workspaceSymbolProvider":true' -and $lspOut -match '"name":"IntRes"' -and $lspOut -match '"name":"Vec2"' -and $lspOut -match '"name":"MAX_N"' -and $lspOut -match '"name":"helper_calc"') {
        Write-Host "[PASS] m44_lsp_symbols_and_workspace" -ForegroundColor Green
        $Passed++
    } else {
        Write-Host "[FAIL] m44_lsp_symbols_and_workspace (got: $lspOut)" -ForegroundColor Red
        $Failed++
    }
}

# M45: Result.expect/unwrap_err/map, std/fs + std/json try_* with ?, and struct/enum impl __str__/__eq__
Run-Inline "m45_result_stdlib_and_impl_dunders" @"
import fs
import json
from err import Result

struct Pt
    x: i64
    y: i64
end

impl Pt
    def __str__(self) -> str
        return f"Pt({self.x},{self.y})"
    end

    def __eq__(self, other: Pt) -> bool
        return (self.x + self.y) == (other.x + other.y)
    end
end

enum Tag
    Num(int)
    Text(str)
end

impl Tag
    def __str__(self) -> str
        return match self
            case Tag.Num(n) => f"#{n}"
            case Tag.Text(s) => f"'{s}'"
        end
    end

    def __eq__(self, other: Tag) -> bool
        return f"{self}" == f"{other}"
    end
end

r_ok = Result[int, str].Ok(21)
r_mapped = r_ok.map(fn(v: int) -> int => v * 2)
assert(r_mapped.expect("should be ok") == 42)

r_err = Result[int, str].Err("oops")
r_err_mapped = r_err.map(fn(v: int) -> int => v * 2)
assert(r_err_mapped.unwrap_err() == "oops")

def load_port(cfg_path: str) -> Result[int, str]
    raw = fs.try_read_text(cfg_path)?
    doc = json.try_parse(raw)?
    return Result[int, str].Ok(json.get_int(doc, "port", 8080))
end

p1 = Pt(2, 3)
p2 = Pt(1, 4)
assert(f"{p1}" == "Pt(2,3)")
assert(p1 == p2)

t1 = Tag.Num(7)
t2 = Tag.Num(7)
assert(f"{t1}" == "#7")
assert(t1 == t2)

missing = load_port("nonexistent_m45_file.json")
assert(missing.is_err())
bad_json = json.try_parse("{bad json")
assert(bad_json.is_err())
good_json = json.try_parse("{\"port\": 9000}")
assert(good_json.is_ok())
assert(json.get_int(good_json.expect("valid json"), "port", 0) == 9000)
print("m45_ok")
"@ @(
    "m45_ok"
)

# M46: std/gui dynamic layout managers (VBox, HBox, GridLayout, LayoutRect)
Run-Inline "m46_gui_layout_managers" @"
import gui

# Nested VBox + GridLayout + HBox with spacer, fixed sizes, weights, alignment, and spans
form = gui.GridLayout(3, 2, padding=0, hgap=10, vgap=8)
form.set_col_fixed(0, 80).set_col_weight(1, 1)
form.set_row_fixed(0, 28).set_row_fixed(1, 28).set_row_weight(2, 1)
form.add(null_ptr(), 0, 0, tag="lbl_host")
form.add(null_ptr(), 0, 1, tag="in_host")
form.add(null_ptr(), 1, 0, tag="lbl_port")
form.add(null_ptr(), 1, 1, tag="in_port")
form.add(null_ptr(), 2, 0, row_span=1, col_span=2, tag="notes")

bar = gui.HBox(padding=0, gap=8)
bar.add_spacer(weight=1)
bar.add(null_ptr(), width=90, height=30, align="center", tag="btn_ok")
bar.add(null_ptr(), width=90, height=30, align="center", tag="btn_cancel")

root = gui.VBox(padding=10, gap=10)
root.add(null_ptr(), height=24, tag="header")
root.add_grid(form, weight=1)
root.add_hbox(bar, height=30)

# Solve headlessly for 500x300 container
root.apply(0, 0, 500, 300, apply_bounds=False)

if let r_hdr = root.rect_of("header")
    assert(r_hdr == gui.LayoutRect(10, 10, 480, 24))
else
    assert(False)
end

if let r_lbl = root.rect_of("lbl_host")
    assert(r_lbl == gui.LayoutRect(10, 44, 80, 28))
else
    assert(False)
end

if let r_in = root.rect_of("in_host")
    assert(r_in == gui.LayoutRect(100, 44, 390, 28))
else
    assert(False)
end

# col_span=2 spans full 480px width (80 + 10 + 390)
if let r_notes = root.rect_of("notes")
    assert(r_notes.x == 10 and r_notes.w == 480 and r_notes.h == 134)
else
    assert(False)
end

# Spacer pushes OK + Cancel to the right edge (10 + 480 = 490)
if let r_cancel = root.rect_of("btn_cancel")
    assert(r_cancel == gui.LayoutRect(400, 260, 90, 30))
else
    assert(False)
end

if let r_ok = root.rect_of("btn_ok")
    assert(r_ok == gui.LayoutRect(302, 260, 90, 30))
else
    assert(False)
end

# Re-apply at larger size (700x400) -> flex items grow cleanly
root.apply(0, 0, 700, 400, apply_bounds=False)
if let r_in2 = root.rect_of("in_host")
    assert(r_in2.w == 590)
else
    assert(False)
end
if let r_cancel2 = root.rect_of("btn_cancel")
    assert(r_cancel2.x == 600 and r_cancel2.y == 360)
else
    assert(False)
end

print("m46_ok")
"@ @(
    "m46_ok"
)

# M48: AST-backed LSP (exact Method kind=6, canonical signatures & type-alias member completion)
if (Test-MatchesFilter "m48_ast_lsp_symbols_and_alias_completion") {
    $wsDir = Join-Path $TmpDir "m48_lsp_ws"
    New-Item -ItemType Directory -Force -Path $wsDir | Out-Null
    $f1 = Join-Path $wsDir "ast_lsp.np"
    $src = "const LIMIT: int = 42`nenum MyRes[T, E]`n    Ok(T)`n    Err(E)`nend`nimpl MyRes[T, E]`n    def is_ok(self) -> bool`n        return True`n    end`nend`ntype IntRes = MyRes[int, str]`ndef run(x: IntRes) -> bool`n    return x.is_ok()`nend`n"
    Set-Content -Path $f1 -Value $src -Encoding UTF8

    $rootUri = "file:///" + ($wsDir -replace "\\", "/")
    $uri1 = "file:///" + ($f1 -replace "\\", "/")
    function Make-LspFrame48([string]$json) {
        $bytes = [System.Text.Encoding]::UTF8.GetByteCount($json)
        return "Content-Length: $bytes`r`n`r`n$json"
    }
    $m1 = @{ jsonrpc="2.0"; id=1; method="initialize"; params=@{ rootUri=$rootUri } } | ConvertTo-Json -Compress -Depth 5
    $m2 = @{ jsonrpc="2.0"; method="textDocument/didOpen"; params=@{ textDocument=@{ uri=$uri1; languageId="newpy"; version=1; text=$src } } } | ConvertTo-Json -Compress -Depth 5
    $m3 = @{ jsonrpc="2.0"; id=2; method="textDocument/documentSymbol"; params=@{ textDocument=@{ uri=$uri1 } } } | ConvertTo-Json -Compress -Depth 5
    $m4 = @{ jsonrpc="2.0"; id=3; method="textDocument/completion"; params=@{ textDocument=@{ uri=$uri1 }; position=@{ line=12; character=13 } } } | ConvertTo-Json -Compress -Depth 5
    $m5 = @{ jsonrpc="2.0"; id=4; method="shutdown"; params=$null } | ConvertTo-Json -Compress -Depth 5
    $m6 = @{ jsonrpc="2.0"; method="exit"; params=$null } | ConvertTo-Json -Compress -Depth 5
    $payload = (Make-LspFrame48 $m1) + (Make-LspFrame48 $m2) + (Make-LspFrame48 $m3) + (Make-LspFrame48 $m4) + (Make-LspFrame48 $m5) + (Make-LspFrame48 $m6)

    $lspOut = $payload | & $Compiler lsp 2>$null | Out-String
    if ($LASTEXITCODE -eq 0 -and $lspOut -match '"name":"is_ok","kind":6' -and $lspOut -match '"label":"Ok"' -and $lspOut -match '"label":"is_ok"') {
        Write-Host "[PASS] m48_ast_lsp_symbols_and_alias_completion" -ForegroundColor Green
        $Passed++
    } else {
        Write-Host "[FAIL] m48_ast_lsp_symbols_and_alias_completion (got: $lspOut)" -ForegroundColor Red
        $Failed++
    }
}

# M50: std/gui layout polish (justify, min/max clamping, margins, grid cell alignment & set_visible)
Run-Inline "m50_gui_layout_polish" @"
import gui

# 1. HBox justify="center"
hc = gui.HBox(padding=0, gap=10, justify="center")
hc.add(null_ptr(), width=80, height=30, tag="a")
hc.add(null_ptr(), width=80, height=30, tag="b")
hc.apply(0, 0, 400, 40, apply_bounds=False)
if let ra = hc.rect_of("a")
    assert(ra.x == 115 and ra.w == 80)
else
    assert(False)
end
if let rb = hc.rect_of("b")
    assert(rb.x == 205 and rb.w == 80)
else
    assert(False)
end

# 2. HBox justify="space-between" and "space-evenly"
hsb = gui.HBox(padding=0, gap=0, justify="space-between")
hsb.add(null_ptr(), width=50, tag="s0").add(null_ptr(), width=50, tag="s1").add(null_ptr(), width=50, tag="s2")
hsb.apply(0, 0, 350, 40, apply_bounds=False)
if let r0 = hsb.rect_of("s0")
    assert(r0.x == 0)
else
    assert(False)
end
if let r1 = hsb.rect_of("s1")
    assert(r1.x == 150)
else
    assert(False)
end
if let r2 = hsb.rect_of("s2")
    assert(r2.x == 300)
else
    assert(False)
end

hse = gui.HBox(padding=0, gap=0, justify="space-evenly")
hse.add(null_ptr(), width=50, tag="e0").add(null_ptr(), width=50, tag="e1")
hse.apply(0, 0, 250, 40, apply_bounds=False)
if let re0 = hse.rect_of("e0")
    assert(re0.x == 50)
else
    assert(False)
end
if let re1 = hse.rect_of("e1")
    assert(re1.x == 150)
else
    assert(False)
end

# 3. Min/Max clamping with redistribution
hmm = gui.HBox(padding=0, gap=0)
hmm.add(null_ptr(), weight=1, max_width=120, tag="side")
hmm.add(null_ptr(), weight=1, tag="main")
hmm.apply(0, 0, 600, 40, apply_bounds=False)
if let rs = hmm.rect_of("side")
    assert(rs.w == 120)
else
    assert(False)
end
if let rm = hmm.rect_of("main")
    assert(rm.x == 120 and rm.w == 480)
else
    assert(False)
end

# 4. Collapsible visibility (hidden item collapses space + gap)
vv = gui.VBox(padding=0, gap=10)
vv.add(null_ptr(), height=30, tag="top")
vv.add(null_ptr(), height=30, tag="mid")
vv.add(null_ptr(), weight=1, tag="bot")
vv.set_visible("mid", False)
vv.apply(0, 0, 200, 200, apply_bounds=False)
if let rmid = vv.rect_of("mid")
    assert(rmid == gui.LayoutRect(0, 0, 0, 0))
else
    assert(False)
end
if let rbot = vv.rect_of("bot")
    assert(rbot.y == 40 and rbot.h == 160)
else
    assert(False)
end

# 5. GridLayout per-cell alignment and margins
g = gui.GridLayout(1, 2, padding=0, hgap=0, vgap=0)
g.add(null_ptr(), 0, 0, width=40, height=20, halign="center", valign="center", tag="c0")
g.add(null_ptr(), 0, 1, margin=10, tag="c1")
g.apply(0, 0, 200, 100, apply_bounds=False)
if let rc0 = g.rect_of("c0")
    assert(rc0 == gui.LayoutRect(30, 40, 40, 20))
else
    assert(False)
end
if let rc1 = g.rect_of("c1")
    assert(rc1 == gui.LayoutRect(110, 10, 80, 80))
else
    assert(False)
end

print("m50_ok")
"@ @(
    "m50_ok"
)

# =========================================================================
# Milestone 51: Usability Quick Wins (doc, fmt, repl, QUICKSTART)
# =========================================================================

if (Test-MatchesFilter "m51_doc_impl_and_variants") {
    Write-Host -NoNewline "Test: m51_doc_impl_and_variants ..."
    $docOut = (& $Compiler doc err) -join "`n"
    if ($LASTEXITCODE -eq 0 -and $docOut -match "enum Result\[T, E\]" -and $docOut -match "Ok\(T\)" -and $docOut -match "impl Result\[T, E\]" -and $docOut -match "def unwrap\(self\)") {
        Write-Host " PASS" -ForegroundColor Green
        $Passed++
    } else {
        Write-Host " FAIL" -ForegroundColor Red
        $Failed++
    }
}

if (Test-MatchesFilter "m51_fmt_impl_trait_and_match_arrow") {
    Write-Host -NoNewline "Test: m51_fmt_impl_trait_and_match_arrow ..."
    $fmtFile = Join-Path $TmpDir "m51_fmt_sample.np"
    Set-Content -Path $fmtFile -Encoding UTF8 -Value @"
trait Greet
def greet(self) -> str
end

enum Opt
Some(int)
NoneVal
end

impl Opt
def is_some(self) -> bool
return match self
case Opt.Some(_) => True
case Opt.NoneVal => False
end
end
end
"@
    & $Compiler fmt $fmtFile | Out-Null
    $fmtRc = $LASTEXITCODE
    & $Compiler fmt --check $fmtFile | Out-Null
    $chkRc = $LASTEXITCODE
    $fmtText = (Get-Content -Path $fmtFile -Raw) -replace "`r`n", "`n"
    if ($fmtRc -eq 0 -and $chkRc -eq 0 -and $fmtText -match "    def greet\(self\) -> str\nend" -and $fmtText -match "            case Opt\.Some\(_\) => True\n            case Opt\.NoneVal => False") {
        Write-Host " PASS" -ForegroundColor Green
        $Passed++
    } else {
        Write-Host " FAIL" -ForegroundColor Red
        $Failed++
    }
}

if (Test-MatchesFilter "m51_repl_bare_expr_autoprint") {
    Write-Host -NoNewline "Test: m51_repl_bare_expr_autoprint ..."
    $replOut = ("x = 20`nx + 22`n:quit`n" | & $Compiler repl) -join "`n"
    if ($LASTEXITCODE -eq 0 -and $replOut -match "42") {
        Write-Host " PASS" -ForegroundColor Green
        $Passed++
    } else {
        Write-Host " FAIL" -ForegroundColor Red
        $Failed++
    }
}

# =========================================================================
# Milestone 52: LSP Daily-Driver Polish (references, formatting, inlayHint)
# =========================================================================

if (Test-MatchesFilter "m52_lsp_refs_fmt_and_inlay_toggle") {
    Write-Host -NoNewline "Test: m52_lsp_refs_fmt_and_inlay_toggle ..."
    $lspDir = Join-Path $TmpDir "m52_lsp_ws"
    New-Item -ItemType Directory -Force -Path $lspDir | Out-Null
    $lspFile = Join-Path $lspDir "sample.np"
    $sampleSrc = "def double(n: int)`nreturn n * 2`nend`n`nx = 21`nys = [1, 2, 3]`nres = double(x)`nprint(res)`n"
    Set-Content -Path $lspFile -Encoding UTF8 -NoNewline -Value $sampleSrc
    $uri = "file:///" + ($lspFile -replace "\\", "/")
    $rootUri = "file:///" + ($lspDir -replace "\\", "/")

    function Frame-Lsp([string]$jsonBody) {
        $bytes = [System.Text.Encoding]::UTF8.GetByteCount($jsonBody)
        return "Content-Length: $bytes`r`n`r`n$jsonBody"
    }

    $escSrc = ($sampleSrc -replace "\\", "\\\\" -replace '"', '\"' -replace "`r", "" -replace "`n", "\n")
    $payload = ""
    $payload += Frame-Lsp ('{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"rootUri":"' + $rootUri + '"}}')
    $payload += Frame-Lsp ('{"jsonrpc":"2.0","method":"textDocument/didOpen","params":{"textDocument":{"uri":"' + $uri + '","languageId":"newpy","version":1,"text":"' + $escSrc + '"}}}')
    $payload += Frame-Lsp ('{"jsonrpc":"2.0","id":2,"method":"textDocument/references","params":{"textDocument":{"uri":"' + $uri + '"},"position":{"line":0,"character":5},"context":{"includeDeclaration":true}}}')
    $payload += Frame-Lsp ('{"jsonrpc":"2.0","id":3,"method":"textDocument/formatting","params":{"textDocument":{"uri":"' + $uri + '"},"options":{"tabSize":4,"insertSpaces":true}}}')
    $payload += Frame-Lsp ('{"jsonrpc":"2.0","id":4,"method":"textDocument/inlayHint","params":{"textDocument":{"uri":"' + $uri + '"},"range":{"start":{"line":0,"character":0},"end":{"line":10,"character":0}}}}')
    $payload += Frame-Lsp ('{"jsonrpc":"2.0","method":"workspace/didChangeConfiguration","params":{"settings":{"newpy":{"inlayHints":{"enabled":false}}}}}')
    $payload += Frame-Lsp ('{"jsonrpc":"2.0","id":5,"method":"textDocument/inlayHint","params":{"textDocument":{"uri":"' + $uri + '"},"range":{"start":{"line":0,"character":0},"end":{"line":10,"character":0}}}}')
    $payload += Frame-Lsp ('{"jsonrpc":"2.0","id":6,"method":"shutdown","params":null}')
    $payload += Frame-Lsp ('{"jsonrpc":"2.0","method":"exit","params":null}')

    $lspOut = ($payload | & $Compiler lsp) -join "`n"
    $okCaps = ($lspOut -match '"referencesProvider":true' -and $lspOut -match '"documentFormattingProvider":true' -and $lspOut -match '"inlayHintProvider":true')
    $okFmt = ($lspOut -match '    return n \* 2')
    $okIhOn = ($lspOut -match ': int' -and $lspOut -match ': list\[int\]' -and $lspOut -match ' -> int')
    $okIhOff = ($lspOut -match '"id":5,"result":\[\]')
    if ($LASTEXITCODE -eq 0 -and $okCaps -and $okFmt -and $okIhOn -and $okIhOff) {
        Write-Host " PASS" -ForegroundColor Green
        $Passed++
    } else {
        Write-Host " FAIL" -ForegroundColor Red
        $Failed++
    }
}

# =========================================================================
# Milestone 53: Language & Stdlib Ergonomics
# =========================================================================

Run-Inline "m53_ergonomics_result_try_and_collections" @'
import fs
import json
import toml
import db
import http
import gui
from err import Result

# 1. str methods: removeprefix, removesuffix, isalnum, isspace
assert("hello_world".removeprefix("hello_") == "world")
assert("hello_world".removeprefix("nope") == "hello_world")
assert("report.pdf".removesuffix(".pdf") == "report")
assert("report.pdf".removesuffix(".txt") == "report.pdf")
assert("abc123".isalnum() and not "abc_123".isalnum() and not "".isalnum())
assert(" \t\r\n".isspace() and not " a ".isspace() and not "".isspace())

# 2. list methods: insert, index
xs = [10, 30, 40]
xs.insert(1, 20)
xs.insert(0, 5)
xs.insert(99, 50)
xs.insert(-1, 45)
assert(xs == [5, 10, 20, 30, 40, 45, 50])
assert(xs.index(20) == 2)
assert(xs.index(50) == 6)

caught = False
try
    _ = xs.index(999)
catch e
    caught = "ValueError" in e
end
assert(caught)

# 3. dict methods: update, setdefault
d = {"a": 1, "b": 2}
d.update({"b": 20, "c": 30})
assert(d["a"] == 1 and d["b"] == 20 and d["c"] == 30)
v1 = d.setdefault("b", 99)
v2 = d.setdefault("d", 40)
assert(v1 == 20 and v2 == 40 and d["d"] == 40)

# 4. Result[T, E] combinators
r_ok = Result[int, str].Ok(10)
r_err = Result[int, str].Err("bad")
assert(r_ok.map(fn(x: int) => x * 2).unwrap() == 20)
assert(r_ok.and_then(fn(x: int) => Result[int, str].Ok(x + 5)).unwrap() == 15)
assert(r_err.map_err(fn(e: str) => "wrapped: " + e).unwrap_err() == "wrapped: bad")
assert(r_err.or_else(fn(e: str) => Result[int, str].Ok(len(e))).unwrap() == 3)
assert(r_ok.ok() == 10 and r_ok.err() == None)
assert(r_err.ok() == None and r_err.err() == "bad")
assert(r_err.unwrap_or_else(fn(e: str) => len(e) * 10) == 30)

# 5. Broader try_* stdlib coverage
rt = toml.try_parse("name = \"newpy\"\nver = 18\n")
assert(rt.is_ok())
rt_bad = toml.try_parse("= invalid")
assert(rt_bad.is_err())
rj_bad = json.try_load("__no_such_file_m53__.json")
assert(rj_bad.is_err())
rf_bad = fs.try_read_bytes("__no_such_file_m53__.bin")
assert(rf_bad.is_err())
rt_file_bad = toml.try_load("__no_such_file_m53__.toml")
assert(rt_file_bad.is_err())

# Typecheck references to db.try_open, http.try_get, and gui closure callbacks
def _check_refs(run_it: bool) -> void
    if run_it
        _d = db.try_open(":memory:")
        _h = http.try_get("http://127.0.0.1:1/")
        w = gui.Window("t", 200, 120)
        w.on_close_fn(fn() -> void => print("closed"))
        _s = w.slider_fn(10, 10, 100, 24, 0, 100, 50, fn() -> void => print("slide"))
    end
end
_check_refs(False)

print("m53_ok")
'@ @(
    "m53_ok"
)

# =========================================================================
# Milestone 54: Line-Accurate Runtime Tracebacks (-g / -O0 / --no-trace)
# =========================================================================

if (Test-MatchesFilter "m54_line_accurate_traceback") {
    Write-Host -NoNewline "Test: m54_line_accurate_traceback ..."
    $tbSrc = Join-Path $TmpDir "m54_tb.np"
    $tbExe = Join-Path $TmpDir "m54_tb.exe"
    $tbNoTraceExe = Join-Path $TmpDir "m54_tb_notrace.exe"
    Set-Content -Path $tbSrc -Encoding UTF8 -Value @'
def inner(x: int) -> int
    a = x + 1
    b = a * 2
    if b > 0
        raise "m54_boom"
    end
    return b
end

def outer(v: int) -> int
    y = v + 10
    return inner(y)
end

z = 5
print(outer(z))
'@
    & $Compiler $tbSrc -O0 -o $tbExe | Out-Null
    $rcCompile1 = $LASTEXITCODE
    $tbErr = (& $tbExe 2>&1) -join "`n"
    $rcRun1 = $LASTEXITCODE

    & $Compiler $tbSrc -O2 --no-trace -o $tbNoTraceExe | Out-Null
    $rcCompile2 = $LASTEXITCODE
    $ntErr = (& $tbNoTraceExe 2>&1) -join "`n"
    $rcRun2 = $LASTEXITCODE

    $okLines = ($tbErr -match "line 16, in <module>" -and $tbErr -match "line 12, in outer" -and $tbErr -match "line 5, in inner" -and $tbErr -match "m54_boom")
    $okNoTrace = ($ntErr -notmatch "Traceback" -and $ntErr -match "m54_boom")
    if ($rcCompile1 -eq 0 -and $rcRun1 -ne 0 -and $okLines -and $rcCompile2 -eq 0 -and $rcRun2 -ne 0 -and $okNoTrace) {
        Write-Host " PASS" -ForegroundColor Green
        $Passed++
    } else {
        Write-Host " FAIL" -ForegroundColor Red
        Write-Host "  -O0 stderr: $tbErr"
        Write-Host "  --no-trace stderr: $ntErr"
        $Failed++
    }
}

# =========================================================================
# Milestone 55: Developer Experience CLI (doctor, check, run --watch)
# =========================================================================

if (Test-MatchesFilter "m55_doctor_check_and_watch") {
    Write-Host -NoNewline "Test: m55_doctor_check_and_watch ..."
    $docOut = (& $Compiler doctor) -join "`n"
    $rcDoc = $LASTEXITCODE

    $chkOut = (& $Compiler check (Join-Path $Root "mini_ide")) -join "`n"
    $rcChk = $LASTEXITCODE

    $wFile = Join-Path $TmpDir "m55_watch.np"
    Set-Content -Path $wFile -Encoding UTF8 -Value 'print("m55_watch_ok")'
    $wOut = (& $Compiler run --watch --once $wFile) -join "`n"
    $rcWatch = $LASTEXITCODE

    if ($rcDoc -eq 0 -and $docOut -match "All checks passed" -and
        $rcChk -eq 0 -and $chkOut -match "0 failed" -and
        $rcWatch -eq 0 -and $wOut -match "m55_watch_ok") {
        Write-Host " PASS" -ForegroundColor Green
        $Passed++
    } else {
        Write-Host " FAIL" -ForegroundColor Red
        Write-Host "  doctor($rcDoc): $docOut"
        Write-Host "  check($rcChk): $chkOut"
        Write-Host "  watch($rcWatch): $wOut"
        $Failed++
    }
}

Run-Inline "entry_main_with_top_level_consts" @'
const APP_VER = "1.2.3"
GREETING = "hello"

def main() -> int
    print(f"{GREETING} {APP_VER}")
    return 0
end
'@ @(
    "hello 1.2.3"
)

Run-Inline "Method-level generics & polymorphic Result combinators" @'
from err import Result
import json

class Box[T]
    val: T

    def map[U](self, f: (T) -> U) -> Box[U]
        return Box(f(self.val))
    end
end

def main() -> void
    r1: Result[int, str] = Result[int, str].Ok(42)
    r2: Result[str, str] = r1.map(fn(x) => f"v={x}")
    e1: Result[int, str] = Result[int, str].Err("boom")
    e2: Result[int, int] = e1.map_err(fn(msg) => len(msg))
    p1: Result[str, str] = Result[str, str].Ok("{\"k\": 9}").and_then(fn(s) => json.try_parse(s)).map(fn(j) => json.stringify(j))
    rec: Result[int, int] = e1.or_else(fn(msg) => Result[int, int].Err(len(msg) * 10))
    b2: Box[str] = Box(7).map(fn(n) => str(n * 2))
    print(r2.unwrap(), e2.unwrap_err(), p1.is_ok(), rec.unwrap_err(), b2.val)
end
'@ @(
    "v=42 4 True 40 14"
)

# M60: Explicit method type arguments & expanded try_* stdlib coverage
Run-Inline "m60_explicit_method_type_args_and_try_stdlib" @'
import csv
import re
import cli
import db
from err import Result

class Box[T]
    val: T

    def map[U](self, f: (T) -> U) -> Box[U]
        return Box(f(self.val))
    end
end

def main() -> void
    r1: Result[int, str] = Result[int, str].Ok(21)
    r2: Result[str, str] = r1.map[str](fn(x) => f"n={x * 2}")
    b2: Box[str] = Box(9).map[str](fn(n) => f"b={n}")
    c_ok = csv.try_parse("a,b\n1,2\n")
    re_ok = re.try_compile("[0-9]+")
    re_bad = re.try_compile("[unclosed")
    p = cli.CliParser()
    p.flag("verbose", "v", "Verbose")
    cli_ok = p.try_parse(["-v", "file.np"])
    conn = db.try_open(":memory:").unwrap()
    ex = conn.try_execute("CREATE TABLE t (x INT)")
    ins = conn.try_execute("INSERT INTO t VALUES (7)")
    qr = conn.try_query("SELECT x FROM t")
    conn.close()
    print(r2.unwrap(), b2.val, c_ok.is_ok(), re_ok.is_ok(), re_bad.is_err(), cli_ok.is_ok(), ex.is_ok(), ins.is_ok(), len(qr.unwrap()))
end
'@ @(
    "n=42 b=9 True True True True True True 1"
)

# M60: newpyc doc emits class/struct fields
if (Test-MatchesFilter "M60 newpyc doc class fields") {
    Write-Host -NoNewline "Test: M60 newpyc doc class fields ..."
    $docOut = (& $Compiler doc http 2>&1) -join "`n"
    if ($LASTEXITCODE -eq 0 -and $docOut -match "status: int" -and $docOut -match "body: str" -and $docOut -match "try_post") {
        Write-Host " PASS" -ForegroundColor Green
        $Passed++
    } else {
        Write-Host " FAIL" -ForegroundColor Red
        $Failed++
    }
}

# M61: Automatic native handle finalizers & safe double-close
Run-Inline "m61_gc_finalizers_and_safe_double_close" @'
import sys
import image
import db
import net

def alloc_and_drop() -> void
    img = image.new(16, 16, 10, 20, 30, 255)
    _ = img.width()
    conn = db.open(":memory:")
    conn.execute("CREATE TABLE t (x INT)")
    ln = net.tcp_listen("127.0.0.1", 0)
    _ = ln.local_port()
end

def main() -> void
    before = sys.gc_finalized_count()
    alloc_and_drop()
    # Scrub stack and trigger GC collection
    tmp = [0, 0, 0, 0, 0, 0, 0, 0]
    _ = len(tmp)
    sys.gc_collect()
    after = sys.gc_finalized_count()
    # Verify explicit double-close is completely safe (disarms finalizer, no double-free)
    img2 = image.new(8, 8, 0, 0, 0, 255)
    img2.close()
    img2.close()
    c2 = db.open(":memory:")
    c2.close()
    c2.close()
    ln2 = net.tcp_listen("127.0.0.1", 0)
    ln2.close()
    ln2.close()
    print(after > before, True)
end
'@ @(
    "True True"
)

# M62: Short-circuit or-chain optional narrowing & Result.inspect / inspect_err
Run-Inline "m62_or_narrowing_and_result_inspect" @'
from err import Result

def check_str(s: str?) -> bool
    if s == None or len(s) == 0
        return True
    end
    return False
end

def check_pair(a: str?, b: str?) -> int
    if a == None or b == None or len(a) + len(b) == 0
        return -1
    end
    return len(a) + len(b)
end

def main() -> void
    seen: list[str] = []
    r1 = Result[int, str].Ok(7).inspect(fn(v) => seen.append(f"ok:{v}")).inspect_err(fn(e) => seen.append(f"err:{e}"))
    r2 = Result[int, str].Err("bad").inspect(fn(v) => seen.append(f"ok:{v}")).inspect_err(fn(e) => seen.append(f"err:{e}"))
    print(check_str(None), check_str(""), check_str("hi"), check_pair(None, "x"), check_pair("ab", "cde"), r1.unwrap(), r2.unwrap_err(), ",".join(seen))
end
'@ @(
    "True True False -1 5 7 bad ok:7,err:bad"
)

# M63: Project & Dependency CLI (new, add, deps, remove, test --list, install)
if (Test-MatchesFilter "m63_project_cli_new_add_deps_remove_install") {
    Write-Host -NoNewline "Test: m63_project_cli_new_add_deps_remove_install ..."
    $pRoot = Join-Path $TmpDir "m63_proj_test"
    if (Test-Path $pRoot) { Remove-Item -Recurse -Force $pRoot }
    $depDir = Join-Path $TmpDir "m63_dep_mod"
    New-Item -ItemType Directory -Force -Path $depDir | Out-Null
    $binDir = Join-Path $TmpDir "m63_bin"
    & $Compiler new $pRoot --cli | Out-Null
    $okNew = ($LASTEXITCODE -eq 0) -and (Test-Path (Join-Path $pRoot "newpy.toml")) -and (Test-Path (Join-Path $pRoot "src\main.np"))
    Push-Location $pRoot
    & $Compiler add mydep --path $depDir | Out-Null
    $okAdd = ($LASTEXITCODE -eq 0)
    $depsOut = (& $Compiler deps 2>&1) -join "`n"
    $okDeps = ($LASTEXITCODE -eq 0) -and ($depsOut -match "mydep")
    $listOut = (& $Compiler test --list 2>&1) -join "`n"
    $okList = ($LASTEXITCODE -eq 0) -and ($listOut -match "basic_test.np")
    & $Compiler remove mydep | Out-Null
    $okRem = ($LASTEXITCODE -eq 0)
    & $Compiler install --dir $binDir | Out-Null
    $okInst = ($LASTEXITCODE -eq 0) -and (Test-Path (Join-Path $binDir "m63_proj_test.exe"))
    Pop-Location
    if ($okNew -and $okAdd -and $okDeps -and $okList -and $okRem -and $okInst) {
        Write-Host " PASS" -ForegroundColor Green
        $Passed++
    } else {
        Write-Host " FAIL" -ForegroundColor Red
        $Failed++
    }
}

# M65: Git dependency manifest/clean --all & parallel project test runner
if (Test-MatchesFilter "m65_git_deps_and_parallel_test_runner") {
    Write-Host -NoNewline "Test: m65_git_deps_and_parallel_test_runner ..."
    $pRoot = Join-Path $TmpDir "m65_proj"
    if (Test-Path $pRoot) { Remove-Item -Recurse -Force $pRoot }
    & $Compiler new $pRoot --cli | Out-Null
    Set-Content -LiteralPath (Join-Path $pRoot "tests\second_test.np") -Value "assert(3 * 3 == 9)`nprint(`"second ok`")" -Encoding UTF8
    Push-Location $pRoot
    & $Compiler add fakegit --git https://example.com/fake.git --tag v1.0.0 --no-fetch | Out-Null
    $okAdd = ($LASTEXITCODE -eq 0)
    $depsOut = (& $Compiler deps 2>&1) -join "`n"
    $okDeps = ($LASTEXITCODE -eq 0) -and ($depsOut -match "git:https://example.com/fake.git@v1.0.0")
    $testOut = (& $Compiler test --parallel 2>&1) -join "`n"
    $okPar = ($LASTEXITCODE -eq 0) -and ($testOut -match "2 passed, 0 failed")
    & $Compiler clean --all | Out-Null
    $okClean = ($LASTEXITCODE -eq 0) -and (-not (Test-Path (Join-Path $pRoot "target")))
    Pop-Location
    if ($okAdd -and $okDeps -and $okPar -and $okClean) {
        Write-Host " PASS" -ForegroundColor Green
        $Passed++
    } else {
        Write-Host " FAIL" -ForegroundColor Red
        $Failed++
    }
}

# M65.1: TOML inline-table URL safety, dep name validation & parallel test isolation
if (Test-MatchesFilter "m65_1_review_hardening") {
    Write-Host -NoNewline "Test: m65_1_review_hardening ..."
    $pRoot = Join-Path $TmpDir "m65_1_proj"
    if (Test-Path $pRoot) { Remove-Item -Recurse -Force $pRoot }
    & $Compiler new $pRoot --cli | Out-Null
    Push-Location $pRoot
    # URL containing 'path' and 'tag' substrings must still parse as git dep
    & $Compiler add pathutils --git https://example.com/org/path-tag-utils.git --tag v2.1.0 --no-fetch | Out-Null
    $okUrlAdd = ($LASTEXITCODE -eq 0)
    $depsOut = (& $Compiler deps 2>&1) -join "`n"
    $okUrlParse = ($LASTEXITCODE -eq 0) -and ($depsOut -match "git:https://example.com/org/path-tag-utils.git@v2.1.0")
    # Invalid dep names & flag-like git URLs must be rejected
    & $Compiler add "../evil" --path ../foo 2>&1 | Out-Null
    $okRejectName = ($LASTEXITCODE -ne 0)
    & $Compiler add badflag --git --upload-pack=evil --no-fetch 2>&1 | Out-Null
    $okRejectFlag = ($LASTEXITCODE -ne 0)
    Pop-Location
    if ($okUrlAdd -and $okUrlParse -and $okRejectName -and $okRejectFlag) {
        Write-Host " PASS" -ForegroundColor Green
        $Passed++
    } else {
        Write-Host " FAIL" -ForegroundColor Red
        $Failed++
    }
}

# M66: Stdlib usability polish (impl Json/Toml, with guards, uniform try_* Results, Color/DateTime equality)
Run-Inline "m66_stdlib_usability_polish" @"
import json
import toml
import thread
import datetime
import encoding
import image
import pdf
import ffi

j = json.parse("{\"name\":\"newpy\",\"ver\":28,\"ok\":true}")
assert(j.get_str("name") == "newpy")
assert(j.get_int("ver") == 28)
assert(j.get_bool("ok"))
assert(not j.is_null())
assert(len(j.stringify()) > 0)

t = toml.parse("[pkg]\nname = \"demo\"\ncount = 3\n")
assert(t.get_str("pkg.name") == "demo")
assert(t.get_int("pkg.count") == 3)

dt_ok = datetime.try_parse_iso("2026-12-07T10:00:00Z")
assert(dt_ok.is_ok())
assert(datetime.try_parse_iso("bad-date").is_err())
assert(dt_ok.unwrap() == datetime.of(2026, 12, 7, 10, 0, 0, True))

b64 = encoding.base64_encode_str("hello")
assert(encoding.try_base64_decode_str(b64).unwrap() == "hello")
hx = encoding.hex_encode(bytes("AB"))
assert(encoding.try_hex_decode(hx).unwrap().to_str() == "AB")

c1 = image.Color(10, 20, 30, 255)
c2 = image.Color(10, 20, 30, 255)
assert(c1 == c2)
assert(str(c1) == "Color(10, 20, 30, 255)")
assert(image.try_open("nonexistent_m66_img.png").is_err())
assert(pdf.try_open("nonexistent_m66_doc.pdf").is_err())

buf = ffi.from_bytes(bytes("hi"))
assert(len(buf.as_bytes()) == 2)

mu = thread.Mutex()
with mu.guard() as _g
    _ = 1
end
mu.with_lock(fn() => print("m66 ok"))
mu.close()
"@ "m66 ok"

# M67: Closure-backed webview/ui/scintilla callbacks & CPython GC finalization + collection helpers
Run-Inline "m67_closures_and_py_gc" @"
import py
import webview
import ui
import scintilla

if py.is_available()
    with py.eval("[10, 20, 30]") as lst
        assert(len(lst.to_list()) == 3)
        assert(lst.to_str_list()[0] == "10")
    end
    with py.eval("{'a': 1, 'b': 2}") as d
        assert(len(d.keys()) == 2)
        mp = d.to_dict()
        assert(mp["a"].to_int() == 1)
    end
end

if False
    w = webview.Window("Demo")
    echo_cb = fn(s: str) -> str
        return "hi " + s
    end
    w.bind_fn("echo", echo_cb)
    w.bind_void_fn("ping", fn() => print("pong"))

    app = ui.App("UI Demo")
    app.button_fn("Click", fn() => print("clicked"))
    _sld = app.slider_fn(fn(v: str) => print(v), 0, 100, 50)

    ed = scintilla.create(null_ptr(), 0, 0, 400, 300)
    ed.on_change_fn(fn() => print("changed"))
    ed.on_cursor_fn(fn(ln: int, col: int) => print(ln, col))
    ed.on_gutter_click_fn(fn(ln: int) => print(ln))
end
print("m67 ok")
"@ "m67 ok"

# M68: Everyday stdlib ergonomics (path/os/math/csv/cli/random/re.sub_fn/http/soup)
Run-Inline "m68_everyday_stdlib_ergonomics" @"
import path
import os
import math
import csv
import cli
import random
import re
import http
import soup

root, e = path.split_ext("demo/app.np")
assert(root == "demo/app" and e == ".np")
assert(path.with_ext("demo/app.np", "exe") == "demo/app.exe")
assert(len(path.abspath("demo.np")) > 0)
assert(len(path.relpath("a/b/c.txt", "a")) > 0)

assert(os.getenv_or("NEWPY_DEFINITELY_MISSING_VAR", "fallback") == "fallback")
assert(len(os.temp_dir()) > 0)

assert(math.gcd(48, 18) == 6)
assert(math.lcm(12, 18) == 36)
assert(math.lerp(10.0, 20.0, 0.5) == 15.0)

rows = [{"name": "Alice", "age": "30"}, {"name": "Bob", "age": "25"}]
out_csv = csv.stringify_dicts(rows, ["name", "age"])
assert("Alice,30" in out_csv)

p = cli.CliParser()
p.option("rate", "r", "1.5", "rate")
p.option("count", "c", "4", "count")
res = p.parse(["--rate", "2.5", "--count", "7"])
assert(res.try_get_int("count").unwrap() == 7)
assert(res.try_get_float("rate").unwrap() == 2.5)

random.seed(42)
assert(len(random.sample([1, 2, 3, 4, 5], 3)) == 3)
assert(len(random.rand_hex(8)) == 16)

double_num = fn(m: re.Match) -> str
    return str(int(m.group(0)) * 2)
end
assert(re.sub_fn("[0-9]+", "a=3 b=10", double_num) == "a=6 b=20")
m0 = re.search("[0-9]+", "x=42")
if m0 != None
    assert("42" in str(m0))
end

u = http.parse_url("https://example.com/a?x=1")
assert(str(u) == "https://example.com/a?x=1")

doc = soup.try_parse("<p>hi</p>").unwrap()
assert("<p>hi</p>" in str(doc))
print("m68 ok")
"@ "m68 ok"

# M69: DAP auto-compile .np + args array + stopOnEntry + VS Code debugger manifest
if (Test-MatchesFilter "m69_dap_and_vscode_debugger") {
    Write-Host -NoNewline "Test: m69_dap_and_vscode_debugger ..."
    $pkgJson = Get-Content -Raw (Join-Path $Root "editors\vscode\package.json") | ConvertFrom-Json
    $hasDbg = ([version]$pkgJson.version -ge [version]"0.7.0") -and ($pkgJson.contributes.debuggers.Count -ge 1) -and ($pkgJson.contributes.debuggers[0].type -eq "newpy")
    $srcPath = Join-Path $TmpDir "m69_dap_demo.np"
    Set-Content -LiteralPath $srcPath -Value "class Box`n    x: int`nend`ndef main() -> void`n    b = Box(42)`n    nums = [10, 20]`n    print(b.x, len(nums))`nend" -Encoding UTF8
    $escSrc = $srcPath.Replace("\", "\\")
    function Make-DapFrame($obj) {
        $j = $obj | ConvertTo-Json -Compress -Depth 6
        return "Content-Length: " + [System.Text.Encoding]::UTF8.GetByteCount($j) + "`r`n`r`n" + $j
    }
    $dapIn = (Make-DapFrame @{ seq = 1; type = "request"; command = "initialize"; arguments = @{ adapterID = "newpy" } }) +
             (Make-DapFrame @{ seq = 2; type = "request"; command = "launch"; arguments = @{ program = $srcPath; args = @("a", "b"); stopOnEntry = $false } }) +
             (Make-DapFrame @{ seq = 3; type = "request"; command = "configurationDone"; arguments = @{} }) +
             (Make-DapFrame @{ seq = 4; type = "request"; command = "disconnect"; arguments = @{} })
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $Compiler
    $psi.Arguments = "dap"
    $psi.UseShellExecute = $false
    $psi.RedirectStandardInput = $true
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.CreateNoWindow = $true
    $proc = [System.Diagnostics.Process]::Start($psi)
    $proc.StandardInput.Write($dapIn)
    $proc.StandardInput.Close()
    $dapOut = $proc.StandardOutput.ReadToEnd()
    $proc.WaitForExit(15000) | Out-Null
    $okDap = ($dapOut -match '"command":"launch","body":\{\}') -and ($dapOut -match '42 2')
    if ($hasDbg -and $okDap) {
        Write-Host " PASS" -ForegroundColor Green
        $Passed++
    } else {
        Write-Host " FAIL" -ForegroundColor Red
        $Failed++
    }
}

# M70: DAP conditional/hit-count/logpoint/exception capabilities & logpoint smoke
if (Test-MatchesFilter "m70_dap_smart_breakpoints") {
    Write-Host -NoNewline "Test: m70_dap_smart_breakpoints ..."
    $srcPath = Join-Path $TmpDir "m70_bp_demo.np"
    Set-Content -LiteralPath $srcPath -Value "def main() -> void`n    s = 0`n    for i in range(1, 5)`n        s = s + i`n    end`n    print(s)`nend" -Encoding UTF8
    function Make-DapFrame70($obj) {
        $j = $obj | ConvertTo-Json -Compress -Depth 6
        return "Content-Length: " + [System.Text.Encoding]::UTF8.GetByteCount($j) + "`r`n`r`n" + $j
    }
    $dapIn = (Make-DapFrame70 @{ seq = 1; type = "request"; command = "initialize"; arguments = @{ adapterID = "newpy" } }) +
             (Make-DapFrame70 @{ seq = 2; type = "request"; command = "launch"; arguments = @{ program = $srcPath; args = @() } }) +
             (Make-DapFrame70 @{ seq = 3; type = "request"; command = "setBreakpoints"; arguments = @{ source = @{ path = $srcPath }; breakpoints = @(@{ line = 4; logMessage = "m70_log_hit" }) } }) +
             (Make-DapFrame70 @{ seq = 4; type = "request"; command = "setExceptionBreakpoints"; arguments = @{ filters = @("raised") } }) +
             (Make-DapFrame70 @{ seq = 5; type = "request"; command = "configurationDone"; arguments = @{} }) +
             (Make-DapFrame70 @{ seq = 6; type = "request"; command = "disconnect"; arguments = @{} })
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $Compiler
    $psi.Arguments = "dap"
    $psi.UseShellExecute = $false
    $psi.RedirectStandardInput = $true
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.CreateNoWindow = $true
    $proc = [System.Diagnostics.Process]::Start($psi)
    $proc.StandardInput.Write($dapIn)
    $proc.StandardInput.Close()
    $dapOut = $proc.StandardOutput.ReadToEnd()
    $proc.WaitForExit(15000) | Out-Null
    $okCaps = ($dapOut -match '"supportsConditionalBreakpoints":true') -and ($dapOut -match '"supportsLogPoints":true') -and ($dapOut -match '"filter":"raised"')
    $okLog = ($dapOut -match 'm70_log_hit') -and ($dapOut -match '10')
    if ($okCaps -and $okLog) {
        Write-Host " PASS" -ForegroundColor Green
        $Passed++
    } else {
        Write-Host " FAIL" -ForegroundColor Red
        $Failed++
    }
}

# M71: std/tui GC-finalized Screen, table scrolling, Rect.centered/pad, wrap_text, modal, edit_line
Run-Inline "m71_tui_hardening_and_widgets" @"
import tui

with tui.Screen(40, 12) as scr
    r = scr.rect().centered(20, 6)
    assert(r == tui.Rect(10, 3, 20, 6))
    assert(str(r) == "Rect(10, 3, 20, 6)")
    pr = r.pad(1, 2, 1, 2)
    assert(pr.w == 16 and pr.h == 4)

    rows = [["r0"], ["r1"], ["r2"], ["r3"], ["r4"], ["r5"], ["r6"]]
    scr.table(0, 0, 20, 7, ["Item"], rows, selected=6, title="Scroll")
    assert("r6" in scr.to_plain_text())

    lines_drawn = scr.wrap_text(0, 7, 15, 4, "hello world from newpy tui")
    assert(lines_drawn >= 2)

    mr = scr.modal(24, 6, "Confirm", ["Are you sure?", "[OK] [Cancel]"])
    assert(mr.w == 24 and mr.h == 6)
    assert("Confirm" in scr.to_plain_text())

    ev_a = tui.Event("key", "a", "", "", -1, -1)
    assert("key='a'" in str(ev_a))
    t1, c1, ch1 = tui.edit_line("hi", 2, ev_a)
    assert(t1 == "hia" and c1 == 3 and ch1)
    ev_bs = tui.Event("key", "backspace", "", "", -1, -1)
    t2, c2, ch2 = tui.edit_line(t1, c1, ev_bs)
    assert(t2 == "hi" and c2 == 2 and ch2)
end
print("m71 ok")
"@ "m71 ok"

# M72: std/tui flex split_cols/split_rows, hit-testing, custom table col_widths, log_view, Style/Theme, run_app
Run-Inline "m72_tui_layouts_hit_themes_run_app" @"
import tui

with tui.Screen(60, 16) as scr
    rows = scr.rect().split_rows([1, -1, 1])
    assert(len(rows) == 3 and rows[0].h == 1 and rows[1].h == 14 and rows[2].h == 1)
    cols = rows[1].split_cols([16, -1, 18])
    assert(len(cols) == 3 and cols[0].w == 16 and cols[1].w == 26 and cols[2].w == 18)

    th = tui.theme_nord()
    st = tui.Style(th.accent, th.bg, bold=True)
    scr.put_styled(0, 0, "Nord Header", st)

    scr.table(cols[1].x, cols[1].y, cols[1].w, cols[1].h, ["ID", "Msg"], [["1", "alpha"], ["2", "beta"]], selected=1, col_widths=[6, -1])
    scr.log_view(cols[2].x, cols[2].y, cols[2].w, cols[2].h, ["l1", "l2", "l3", "l4"], title="Logs")
    plain = scr.to_plain_text()
    assert("Nord Header" in plain and "alpha" in plain and "l4" in plain)

    tlabels = ["Home", "Logs"]
    assert(tui.tabs_hit(0, 0, 40, tlabels, 2, 0) == 0)
    assert(tui.tabs_hit(0, 0, 40, tlabels, 9, 0) == 1)
    assert(tui.list_hit(0, 0, 20, 6, 10, 5, 2, 1) == 2)
    assert(tui.table_hit(0, 0, 20, 7, 10, 5, 2, 3) == 3)
end
if False
    tui.run_app(fn(s: tui.Screen) => s.clear(), fn(ev: tui.Event) => not ev.is_key("q"), 30, 1, "Demo")
end
print("m72 ok")
"@ "m72 ok"

# M73: std/webview ergonomics, JSON RPC, event bus, window controls & owned dialogs
Run-Inline "m73_webview_hardening_and_ergonomics" @"
import webview
import json

if False
    res = webview.try_new("M73 Demo", 800, 500)
    if res.is_ok()
        w = res.unwrap()
        w.center()
        w.set_min_size(400, 300)
        w.set_dark_titlebar(True)
        w.set_fullscreen(False)
        w.init_js("window.__ready = true;")
        w.load_file("index.html")
        w.emit("ping", "hello")
        w.emit_json("status", json.Json.Bool(True))
        rpc = fn(arg: json.Json) -> json.Json
            return arg
        end
        w.bind_json_fn("echo_json", rpc)
        w.on_close_fn(fn() => True)
        _p = w.open_file_dialog("Open", "All (*.*)|*.*")
        _s = w.save_file_dialog("Save", "All (*.*)|*.*")
        w.alert("Hi", "Body")
        _ok = w.confirm("Sure?", "Quit?")
        w.close()
    end
end
print("m73 ok")
"@ "m73 ok"

Run-Inline "webview_scriptability_e2e" @"
import webview
import json
import fs
import os
import path
import thread
from err import Result

assert(webview.is_available())

tmp_dir = path.join(os.temp_dir(), "newpy_wv_e2e")
if not fs.exists(tmp_dir)
    fs.mkdir(tmp_dir)
end
html_path = path.join(tmp_dir, "index.html")
fs.write_text(html_path, """<!doctype html>
<html><head><title>E2E Title</title></head>
<body>
<script>
window.__got_emit = null;
window.__got_call = null;
window.newpy.on('tick', (d) => { window.__got_emit = d; });
window.on_call_js = (s, n) => { window.__got_call = s + ':' + n; };
async function runChecks() {
  const s = await window.sum_nums(10, 32);
  const ok_res = await window.check_res({id: 5});
  let err_msg = '';
  try { await window.check_res({id: -1}); } catch (e) { err_msg = e.message; }
  let boom_msg = '';
  try { await window.boom(); } catch (e) { boom_msg = e.message; }
  await window.report_js({
    boot: window.__boot === true,
    sum: s,
    ok_val: ok_res.v,
    err_msg: err_msg,
    boom_msg: boom_msg,
    emit_ok: (typeof window.__got_emit === 'object' && window.__got_emit !== null && window.__got_emit.count === 7),
    call_val: window.__got_call
  });
}
</script>
</body></html>""")

w = webview.Window("E2E", width=360, height=240)
w.allow_origin("https://newpy-test.local")

loaded_url = ""
loaded_ok = False
nav_blocked = False
js_err = ""
report_ok = False

w.bind_json_fn("sum_nums", fn(arg: json.Json) -> json.Json
    arr = arg.as_array() ?? []
    a = arr[0].as_int() ?? 0
    b = arr[1].as_int() ?? 0
    return json.Json.Int(a + b)
end)

w.bind_json_result_fn("check_res", fn(arg: json.Json) -> Result[json.Json, str]
    id = arg.get_int("id", -1)
    if id < 0
        return Result[json.Json, str].Err("bad_input")
    end
    return Result[json.Json, str].Ok(json.Json.Object({"v": json.Json.Int(id * 2)}))
end)

w.bind_fn("boom", fn(arg: str) -> str
    _ = arg
    if True
        raise "boom_err"
    end
    return ""
end)

w.bind_json_fn("report_js", fn(arg: json.Json) -> json.Json
    global report_ok
    assert(arg.get_bool("boot", False))
    assert(arg.get_int("sum", 0) == 42)
    assert(arg.get_int("ok_val", 0) == 10)
    assert("bad_input" in arg.get_str("err_msg", ""))
    assert("boom_err" in arg.get_str("boom_msg", ""))
    assert(arg.get_bool("emit_ok", False))
    assert(arg.get_str("call_val", "") == "hi'\"\\:9")
    report_ok = True
    return json.Json.Bool(True)
end)

w.on_navigate_fn(fn(u: str) -> bool
    global nav_blocked
    if u.startswith("https://blocked.example")
        nav_blocked = True
        return False
    end
    return True
end)

w.on_js_error_fn(fn(msg: str) -> void
    global js_err
    js_err = msg
end)

def bg_close(arg: int) -> int
    _ = arg
    w.post_fn(fn() -> void
        w.close()
    end)
    return 0
end

w.on_load_fn(fn(u: str, ok: bool) -> void
    global loaded_url, loaded_ok
    if loaded_ok or not ok
        return
    end
    loaded_url = u
    loaded_ok = ok
    w.emit_json("tick", json.Json.Object({"count": json.Json.Int(7)}))
    w.call_js("window.on_call_js", [json.Json.Str("hi'\"\\"), json.Json.Int(9)])
    w.eval_js("runChecks();")
    w.navigate("https://blocked.example/")
    w.set_timeout_fn(450, fn() -> void
        _t = thread.spawn(fn_ptr(bg_close), 0)
    end)
end)

w.map_dir("newpy-test.local", tmp_dir)
w.navigate("https://newpy-test.local/index.html")
w.init_js("window.__boot = true;")

sync_res = w.eval_js_sync("1 + 2")
assert(sync_res.is_ok() and (sync_res.unwrap().as_int() ?? 0) == 3)
assert("newpy-test.local" in w.url())
assert(w.document_title() == "E2E Title")

w.run()

assert(loaded_ok and "newpy-test.local" in loaded_url)
assert(report_ok)
assert(nav_blocked)
print("webview_e2e_ok")
"@ "webview_e2e_ok"

Run-Inline "webview_batch1_e2e" @"
import webview
import json
import fs
import os
import path
import thread
from err import Result

assert(webview.is_available())

tmp_dir = path.join(os.temp_dir(), "newpy_wv_b1")
if not fs.exists(tmp_dir)
    fs.mkdir(tmp_dir)
end
png_path = path.join(tmp_dir, "shot.png")

w = webview.Window("Batch1", width=400, height=300)
w.set_background_color(15, 23, 42, 255)
w.set_zoom(1.0)
assert(w.is_open())
sz_w, sz_h = w.get_size()
assert(sz_w > 0 and sz_h > 0)

strict_ok = False
async_ok = False
title_seen = ""
eval_async_val = 0
btn_clicked = False

w.bind_json_fn("check_strict", fn(arg: json.Json) -> json.Json
    global strict_ok
    arr = arg.as_array() ?? []
    s_ok = (arr[0].as_str() ?? "") == "42"
    n_ok = (arr[1].as_int() ?? 0) == 42
    strict_ok = s_ok and n_ok
    return json.Json.Bool(strict_ok)
end)

def async_worker(rep: webview.Reply, should_err: bool) -> void
    thread.sleep_ms(20)
    if should_err
        rep.err("async_fail")
    else
        rep.ok_json(json.Json.Object({"async": json.Json.Int(99)}))
    end
end

w.bind_json_async_fn("do_async", fn(arg: json.Json, rep: webview.Reply) -> void
    fail = arg.as_bool() ?? False
    _t = thread.spawn_fn(fn() => async_worker(rep, fail))
end)

w.bind_void_fn("on_btn", fn() -> void
    global btn_clicked
    btn_clicked = True
end)

w.bind_fn("temp_fn", fn(a: str) -> str => a)
w.unbind("temp_fn")

w.on_title_changed_fn(fn(t: str) -> void
    global title_seen
    title_seen = t
end)

w.on_new_window_fn(fn(u: str) -> bool
    _ = u
    return False
end)

tid = w.set_interval_fn(50, fn() -> void
end)
w.clear_timer(tid)
w.clear_timer(tid)

w.set_html("""<!doctype html>
<html><head><title>Initial</title></head>
<body>
  <div id="lbl">old</div>
  <input id="inp" value="v0" />
  <div id="box"></div>
  <button id="btn" onclick="window.on_btn()">Go</button>
  <script>
    async function runB1() {
      await window.check_strict("42", 42);
      const r1 = await window.do_async(false);
      let r2_err = "";
      try { await window.do_async(true); } catch (e) { r2_err = e.message; }
      const unb_ok = (typeof window.temp_fn === "undefined");
      document.title = "Updated Title";
      await window.report_b1(r1.async === 99 && r2_err.includes("async_fail") && unb_ok);
    }
  </script>
</body></html>""")

w.bind_json_fn("report_b1", fn(arg: json.Json) -> json.Json
    global async_ok
    async_ok = arg.as_bool() ?? False
    return json.Json.Bool(True)
end)

w.on_load_fn(fn(u: str, ok: bool) -> void
    _ = u
    if ok
        w.eval_js("runB1();")
        w.eval_js_async("21 * 2", fn(res: json.Json) -> void
            global eval_async_val
            eval_async_val = res.as_int() ?? 0
        end)
    end
end)

# DOM helpers + wait_for_selector + capture_png before main loop
wf = w.wait_for_selector("#lbl", 15000)
assert(wf.is_ok() and wf.unwrap())
w.set_text("#lbl", "new_txt")
w.set_value("#inp", "v1")
w.set_html_at("#box", "<span id='inner'>ok</span>")
w.add_css("#lbl { color: red; }")
w.click("#btn")

qt = w.query_text("#lbl")
assert(qt.is_ok() and (qt.unwrap() ?? "") == "new_txt")
qv = w.query_value("#inp")
assert(qv.is_ok() and (qv.unwrap() ?? "") == "v1")

cap = w.capture_png(png_path, 10000)
assert(cap.is_ok() and cap.unwrap())
assert(fs.exists(png_path))
raw = fs.read_bytes(png_path)
assert(len(raw) > 8 and raw[0] == 137 and raw[1] == 80 and raw[2] == 78 and raw[3] == 71)

_ = w.set_interval_fn(50, fn() -> void
    if strict_ok and async_ok and eval_async_val == 42 and btn_clicked and title_seen == "Updated Title"
        w.close()
    end
end)
_ = w.set_timeout_fn(5000, fn() -> void
    w.close()
end)

w.run()

assert(strict_ok)
assert(async_ok)
assert(eval_async_val == 42)
assert(btn_clicked)
assert(title_seen == "Updated Title")
print("webview_b1_ok")
"@ "webview_b1_ok"

Run-Inline "webview_batch2_e2e" @"
import webview
import json
import fs
import os
import path
import time

assert(webview.is_available())

tmp_dir = path.join(os.temp_dir(), "newpy_wv_b2")
if not fs.exists(tmp_dir)
    fs.mkdir(tmp_dir)
end
pdf_path = path.join(tmp_dir, "out.pdf")

w = webview.Window("Batch2", width=400, height=300)

w.serve_text("https://mem.newpy.local/mod.js", "export const magic = 777;", "application/javascript")
w.serve_bytes("https://mem.newpy.local/bin.dat", b"NPBIN", "application/octet-stream")
w.serve_text("https://mem.newpy.local/index.html", """<!doctype html>
<html><head><title>MemApp</title></head>
<body>
  <h1>Hello PDF</h1>
  <script type="module">
    import { magic } from '/mod.js';
    const resp = await fetch('/bin.dat');
    const txt = await resp.text();
    window.__mem_ok = (magic === 777 && txt === 'NPBIN');
  </script>
  <script>
    async function runOriginCheck() {
      window.__origin_res = null;
      try {
        window.__origin_res = await window.secret_op();
      } catch (e) {
        window.__origin_res = 'ERR:' + e.message;
      }
    }
  </script>
</body></html>""")

secret_calls = 0
w.bind_fn("secret_op", fn(a: str) -> str
    _ = a
    global secret_calls
    secret_calls += 1
    return "SECRET_OK"
end)

js_err_seen = ""
w.on_js_error_fn(fn(m: str) -> void
    global js_err_seen
    js_err_seen = m
end)

w.navigate("https://mem.newpy.local/index.html")

# Wait for ES module + fetch to complete
wf = w.eval_js_sync("window.__mem_ok === true")
# Give module script a moment if needed
for _i in range(250)
    if wf.is_ok() and (wf.unwrap().as_bool() ?? False)
        break
    end
    _ = w.poll()
    time.sleep_ms(30)
    wf = w.eval_js_sync("window.__mem_ok === true")
end
assert(wf.is_ok() and (wf.unwrap().as_bool() ?? False))

# Test allow_origin prefix-spoof rejection
w.allow_origin("https://mem.newpy.loc")
w.eval_js("runOriginCheck();")
r_rej_str = ""
for _i in range(50)
    rv = w.eval_js_sync("window.__origin_res")
    if rv.is_ok() and not rv.unwrap().is_null()
        r_rej_str = rv.unwrap().as_str() ?? ""
        break
    end
    _ = w.poll()
    time.sleep_ms(20)
end
assert("origin not allowed" in r_rej_str)
assert(secret_calls == 0)

# Clear and allow actual origin
w.clear_allowed_origins()
w.allow_origin("https://mem.newpy.local")
w.eval_js("runOriginCheck();")
r_ok_str = ""
for _i in range(50)
    rv = w.eval_js_sync("window.__origin_res")
    if rv.is_ok() and not rv.unwrap().is_null()
        r_ok_str = rv.unwrap().as_str() ?? ""
        break
    end
    _ = w.poll()
    time.sleep_ms(20)
end
assert(r_ok_str == "SECRET_OK")
assert(secret_calls == 1)

# Test print_to_pdf
pdf_res = w.print_to_pdf(pdf_path, 10000)
assert(pdf_res.is_ok() and pdf_res.unwrap())
assert(fs.exists(pdf_path))
pdf_bytes = fs.read_bytes(pdf_path)
assert(len(pdf_bytes) > 5 and pdf_bytes[0] == 37 and pdf_bytes[1] == 80 and pdf_bytes[2] == 68 and pdf_bytes[3] == 70 and pdf_bytes[4] == 45)

# Test on_js_error_fn + poll()
w.eval_js("window.dispatchEvent(new ErrorEvent('error', { message: 'b2_js_err' }));")
w.show()
for _i in range(50)
    if "b2_js_err" in js_err_seen
        break
    end
    _ = w.poll()
    time.sleep_ms(20)
end
assert("b2_js_err" in js_err_seen)

w.clear_served()
w.close()
_ = w.poll()
print("webview_b2_ok")
"@ "webview_b2_ok"

Run-Inline "stdlib_http_sse_streaming" @"
import http
import json
import thread
import time

srv = http.server("127.0.0.1", 0)
srv.sse("/events", fn(_req: http.ServerRequest, sse: http.SseWriter) -> void
    _c = sse.comment("keepalive")
    _ok1 = sse.send("line1\nline2", "update", "1", 1500)
    _ok2 = sse.send_json(json.Json.Object({"n": json.Json.Int(42)}), "data", "2")
    sse.close()
end)

port = srv.listen()
t = thread.spawn_fn(fn() => srv.serve_threaded())
time.sleep_ms(30)

st = http.open_sse("127.0.0.1", port, "/events", None, 5000)
assert(st.status == 200)
assert("text/event-stream" in st.header("content-type", "").lower())

ev1 = st.next_event()
if let e1 = ev1
    assert(e1.event == "update" and e1.id == "1" and e1.retry_ms == 1500)
    assert(e1.data == "line1\nline2")
else
    assert(False)
end

ev2 = st.next_event()
if let e2 = ev2
    assert(e2.event == "data" and e2.id == "2")
    assert(e2.json().get_int("n", 0) == 42)
else
    assert(False)
end

ev3 = st.next_event()
assert(ev3 == None)

st.close()
srv.close()
_rc = t.join()
print("sse_ok")
"@ "sse_ok"

Run-Inline "stdlib_mcp_full" @"
import mcp
import http
import json
import time
from err import Result

srv = mcp.server("test-mcp", "1.2.3", "Test MCP Server")
srv.tool_text(
    "echo",
    "Echo input text",
    mcp.schema_object({"msg": mcp.prop_str("Message")}, ["msg"]),
    fn(args: json.Json) -> Result[str, str]
        m = args.get_str("msg", "")
        if m == "fail"
            return Result[str, str].Err("boom")
        end
        return Result[str, str].Ok("echo:" + m)
    end
)
srv.tool_ctx(
    "stream_job",
    "Stream progress and logs",
    mcp.schema_object({"n": mcp.prop_int("Steps")}, ["n"]),
    fn(args: json.Json, ctx: mcp.ToolContext) -> Result[json.Json, str]
        n = args.get_int("n", 1)
        ctx.log("info", "working")
        ctx.progress(1.0, 2.0, "halfway")
        return Result[json.Json, str].Ok(mcp.tool_json(json.Json.Object({"done": json.Json.Int(n)})))
    end
)
srv.resource_static("mem://hello", "Hello", "world", "Greeting")
srv.prompt("greet", "Greet user", [], fn(args: json.Json) -> Result[str, str]
    return Result[str, str].Ok("Hi " + args.get_str("who", "there"))
end)

# 1. Direct JSON-RPC / Stdio line dispatch
r_init = json.parse(srv.handle_line('{"jsonrpc":"2.0","id":1,"method":"initialize","params":{}}') ?? "{}")
assert((r_init.get("result") ?? json.Json.Null()).get_str("protocolVersion", "") == mcp.PROTOCOL_VERSION)
assert(srv.handle_line('{"jsonrpc":"2.0","method":"notifications/initialized"}') == None)

r_list = json.parse(srv.handle_line('{"jsonrpc":"2.0","id":2,"method":"tools/list"}') ?? "{}")
assert(len((r_list.get("result") ?? json.Json.Null()).get("tools")?.as_array() ?? []) == 2)

r_err = json.parse(srv.handle_line('{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"echo","arguments":{"msg":"fail"}}}') ?? "{}")
assert((r_err.get("result") ?? json.Json.Null()).get_bool("isError", False))

r_res = json.parse(srv.handle_line('{"jsonrpc":"2.0","id":4,"method":"resources/read","params":{"uri":"mem://hello"}}') ?? "{}")
assert(((r_res.get("result") ?? json.Json.Null()).get("contents")?.at(0)?.get_str("text", "") ?? "") == "world")

r_prm = json.parse(srv.handle_line('{"jsonrpc":"2.0","id":5,"method":"prompts/get","params":{"name":"greet","arguments":{"who":"NewPy"}}}') ?? "{}")
assert(((r_prm.get("result") ?? json.Json.Null()).get("messages")?.at(0)?.get("content")?.get_str("text", "") ?? "") == "Hi NewPy")

r_404 = json.parse(srv.handle_line('{"jsonrpc":"2.0","id":6,"method":"no/such"}') ?? "{}")
assert((r_404.get("error") ?? json.Json.Null()).get_int("code", 0) == mcp.ERR_METHOD_NOT_FOUND)

r_parse = json.parse(srv.handle_line('{bad json') ?? "{}")
assert((r_parse.get("error") ?? json.Json.Null()).get_int("code", 0) == mcp.ERR_PARSE)

# 2. Streamable HTTP (JSON + SSE) & Legacy SSE Push
hs = srv.start_http("127.0.0.1", 0)
port = hs.port
time.sleep_ms(30)

# Streamable HTTP JSON
hresp = http.post_json(
    f"http://127.0.0.1:{port}/mcp",
    json.Json.Object({
        "jsonrpc": json.Json.Str("2.0"),
        "id": json.Json.Int(10),
        "method": json.Json.Str("tools/call"),
        "params": json.Json.Object({
            "name": json.Json.Str("echo"),
            "arguments": json.Json.Object({"msg": json.Json.Str("http")})
        })
    })
)
assert(hresp.status == 200)
assert(((hresp.json().get("result") ?? json.Json.Null()).get("content")?.at(0)?.get_str("text", "") ?? "") == "echo:http")

# Streamable HTTP SSE (progress + log + final result)
sse_req = json.Json.Object({
    "jsonrpc": json.Json.Str("2.0"),
    "id": json.Json.Int(11),
    "method": json.Json.Str("tools/call"),
    "params": json.Json.Object({
        "name": json.Json.Str("stream_job"),
        "arguments": json.Json.Object({"n": json.Json.Int(7)}),
        "_meta": json.Json.Object({"progressToken": json.Json.Str("tok1")})
    })
}).stringify()
sst = http.open_sse_post(
    "127.0.0.1", port, "/mcp", sse_req,
    {"Content-Type": "application/json", "Accept": "text/event-stream"}, 5000
)
assert(sst.status == 200)
m1 = sst.next_event()
m2 = sst.next_event()
m3 = sst.next_event()
assert(m1 != None and m1.json().get_str("method", "") == "notifications/message")
assert(m2 != None and m2.json().get_str("method", "") == "notifications/progress")
assert(m3 != None and m3.json().get_int("id", 0) == 11)
sst.close()

# Legacy SSE + Server-Initiated Broadcast
lsse = http.open_sse("127.0.0.1", port, "/sse", None, 5000)
ep = lsse.next_event()
assert(ep != None and ep.event == "endpoint" and "/messages?sessionId=" in ep.data)
sent_cnt = hs.broadcast("notifications/tools/list_changed", json.Json.Object({}))
assert(sent_cnt >= 1)
bcast = lsse.next_event()
assert(bcast != None and bcast.json().get_str("method", "") == "notifications/tools/list_changed")
lsse.close()

hs.close()
print("mcp_ok")
"@ "mcp_ok"

Run-Inline "stdlib_mcp_hardening" @"
import mcp
import http
import json
import time
from err import Result

srv = mcp.server("hardened-mcp", "1.0.0")
srv.tool_text("ping_t", "v1", mcp.schema_object({}, []), fn(_a: json.Json) -> Result[str, str]
    return Result[str, str].Ok("v1")
end)
# Upsert duplicate tool name
srv.tool_text("ping_t", "v2", mcp.schema_object({}, []), fn(_a: json.Json) -> Result[str, str]
    return Result[str, str].Ok("v2")
end)

# 1. JSON-RPC 2.0 validation & batching
bad_obj = json.parse(srv.handle_line('123') ?? "{}")
assert((bad_obj.get("error") ?? json.Json.Null()).get_int("code", 0) == mcp.ERR_INVALID_REQUEST)

bad_ver = json.parse(srv.handle_line('{"jsonrpc":"1.0","id":1,"method":"ping"}') ?? "{}")
assert((bad_ver.get("error") ?? json.Json.Null()).get_int("code", 0) == mcp.ERR_INVALID_REQUEST)

bad_meth = json.parse(srv.handle_line('{"jsonrpc":"2.0","id":1}') ?? "{}")
assert((bad_meth.get("error") ?? json.Json.Null()).get_int("code", 0) == mcp.ERR_INVALID_REQUEST)

empty_batch = json.parse(srv.handle_line('[]') ?? "{}")
assert((empty_batch.get("error") ?? json.Json.Null()).get_int("code", 0) == mcp.ERR_INVALID_REQUEST)

batch_resp = json.parse(srv.handle_line('[{"jsonrpc":"2.0","id":1,"method":"tools/list"},{"jsonrpc":"2.0","method":"notifications/initialized"},{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"ping_t","arguments":{}}}]') ?? "[]")
batch_arr = batch_resp.as_array() ?? []
assert(len(batch_arr) == 2)
assert(len((batch_arr[0].get("result") ?? json.Json.Null()).get("tools")?.as_array() ?? []) == 1)
assert(((batch_arr[1].get("result") ?? json.Json.Null()).get("content")?.at(0)?.get_str("text", "") ?? "") == "v2")

# 2. HTTP Origin validation, Bearer auth, SSE cap, session-targeted POST /messages, DELETE /mcp
srv.set_auth_token("sec-tok-123")
srv.set_max_sse_clients(1)
hs = srv.start_http("127.0.0.1", 0)
port = hs.port
time.sleep_ms(30)

# Unauthenticated -> 401 (must not mint Mcp-Session-Id)
r_unauth = http.post(f"http://127.0.0.1:{port}/mcp", '{"jsonrpc":"2.0","id":1,"method":"ping"}', {"Content-Type": "application/json"})
assert(r_unauth.status == 401)
assert(r_unauth.header("mcp-session-id", "") == "")

# OPTIONS preflight -> 204, exposes MCP-Protocol-Version & Last-Event-ID, does not mint Mcp-Session-Id
r_opt = http.request("OPTIONS", f"http://127.0.0.1:{port}/mcp", "", {"Origin": "http://localhost:3000"})
assert(r_opt.status == 204)
assert(r_opt.header("mcp-session-id", "") == "")
assert("MCP-Protocol-Version" in r_opt.header("access-control-allow-headers", ""))
assert("Last-Event-ID" in r_opt.header("access-control-allow-headers", ""))

# Case-insensitive bearer scheme -> 200
r_ci_auth = http.post(f"http://127.0.0.1:{port}/mcp", '{"jsonrpc":"2.0","id":1,"method":"ping"}', {"Content-Type": "application/json", "Authorization": "bearer sec-tok-123"})
assert(r_ci_auth.status == 200)

# Disallowed Origin -> 403
r_evil = http.post(f"http://127.0.0.1:{port}/mcp", '{"jsonrpc":"2.0","id":1,"method":"ping"}', {"Content-Type": "application/json", "Origin": "https://evil.example", "Authorization": "Bearer sec-tok-123"})
assert(r_evil.status == 403)

# Allowed localhost Origin + valid Bearer -> 200
r_ok = http.post(f"http://127.0.0.1:{port}/mcp", '{"jsonrpc":"2.0","id":1,"method":"ping"}', {"Content-Type": "application/json", "Origin": "http://localhost:3000", "Authorization": "Bearer sec-tok-123"})
assert(r_ok.status == 200)

# Legacy SSE with auth + max_sse_clients(1) + single CORS ACAO header
lsse = http.open_sse("127.0.0.1", port, "/sse", {"Authorization": "Bearer sec-tok-123", "Origin": "http://localhost:3000"}, 5000)
assert(lsse.status == 200)
assert(lsse.header("access-control-allow-origin", "") == "http://localhost:3000")
ep = lsse.next_event()
assert(ep != None and ep.event == "endpoint")
ep_path = ""
if let ep_ev = ep
    ep_path = ep_ev.data
end
sid = ""
eq_pos = ep_path.find("sessionId=")
if eq_pos >= 0
    sid = ep_path[eq_pos + 10:]
end

# Second concurrent SSE client -> 503
r_cap = http.get(f"http://127.0.0.1:{port}/sse", {"Authorization": "Bearer sec-tok-123"})
assert(r_cap.status == 503)

# Session-targeted POST /messages?sessionId=<sid>
r_msg = http.post(f"http://127.0.0.1:{port}{ep_path}", '{"jsonrpc":"2.0","id":9,"method":"ping"}', {"Content-Type": "application/json", "Authorization": "Bearer sec-tok-123"})
assert(r_msg.status == 202)
pong_ev = lsse.next_event()
assert(pong_ev != None and pong_ev.json().get_int("id", 0) == 9)

# DELETE /mcp terminates the session SSE stream
r_del = http.delete(f"http://127.0.0.1:{port}/mcp", {"Authorization": "Bearer sec-tok-123", "Mcp-Session-Id": sid})
assert(r_del.status == 200)
lsse.close()

# 3. Review fixes: image_content/resource_content, remove_*, invalid id, progressToken gating, logging/setLevel, 202 notification, 415, 404 unknown sessionId, CSPRNG sid
ic = mcp.image_content("AQID", "image/png")
assert(ic.get_str("type", "") == "image" and ic.get_str("mimeType", "") == "image/png")
rc = mcp.resource_content("mem://x", "hello", "text/plain")
assert(rc.get_str("type", "") == "resource")

bad_id = json.parse(srv.handle_line('{"jsonrpc":"2.0","id":{"bad":1},"method":"ping"}') ?? "{}")
assert((bad_id.get("error") ?? json.Json.Null()).get_int("code", 0) == mcp.ERR_INVALID_REQUEST)

# Protocol version 2024-11-05 negotiation
r_v24 = json.parse(srv.handle_line('{"jsonrpc":"2.0","id":20,"method":"initialize","params":{"protocolVersion":"2024-11-05"}}') ?? "{}")
assert((r_v24.get("result") ?? json.Json.Null()).get_str("protocolVersion", "") == "2024-11-05")

# logging/setLevel filtering & validation
r_bad_lvl = json.parse(srv.handle_line('{"jsonrpc":"2.0","id":21,"method":"logging/setLevel","params":{"level":"bogus"}}') ?? "{}")
assert((r_bad_lvl.get("error") ?? json.Json.Null()).get_int("code", 0) == mcp.ERR_INVALID_PARAMS)
r_set_lvl = json.parse(srv.handle_line('{"jsonrpc":"2.0","id":22,"method":"logging/setLevel","params":{"level":"warning"}}') ?? "{}")
assert(r_set_lvl.get("result") != None)

# ToolContext.progress() without progressToken is a no-op; log("info") is filtered, log("error") is emitted
emitted: list[str] = []
srv.tool_ctx("log_prog", "test", mcp.schema_object({}, []), fn(_a: json.Json, ctx: mcp.ToolContext) -> Result[json.Json, str]
    ctx.progress(1.0, 2.0, "ignored")
    ctx.log("info", "suppressed")
    ctx.log("error", "kept")
    return Result[json.Json, str].Ok(mcp.tool_result("ok", False))
end)
_ = srv.handle_json(json.parse('{"jsonrpc":"2.0","id":23,"method":"tools/call","params":{"name":"log_prog","arguments":{}}}'), fn(pkt: json.Json) -> void
    emitted.append(pkt.get_str("method", "") + ":" + (pkt.get("params")?.get_str("level", "") ?? ""))
end)
assert(len(emitted) == 1 and emitted[0] == "notifications/message:error")
assert(srv.remove_tool("log_prog"))
assert(not srv.remove_tool("log_prog"))

# Origin port-spoof -> 403
r_spoof = http.post(f"http://127.0.0.1:{port}/mcp", '{"jsonrpc":"2.0","id":1,"method":"ping"}', {"Content-Type": "application/json", "Origin": "http://localhost:80@evil.com", "Authorization": "Bearer sec-tok-123"})
assert(r_spoof.status == 403)

# Non-JSON Content-Type -> 415
r_ct = http.post(f"http://127.0.0.1:{port}/mcp", 'hello', {"Content-Type": "text/plain", "Authorization": "Bearer sec-tok-123"})
assert(r_ct.status == 415)

# Notification-only POST /mcp with Accept: text/event-stream -> 202 (not SSE 200)
r_notif = http.post(f"http://127.0.0.1:{port}/mcp", '{"jsonrpc":"2.0","method":"notifications/initialized"}', {"Content-Type": "application/json", "Accept": "application/json, text/event-stream", "Authorization": "Bearer sec-tok-123"})
assert(r_notif.status == 202)
assert("Mcp-Session-Id" in r_notif.header("access-control-expose-headers", ""))
csprng_sid = r_notif.header("mcp-session-id", "")
assert(len(csprng_sid) == 32 and not csprng_sid.startswith("np-mcp-"))

# Missing sessionId on POST /messages -> 400 (no broadcast leak)
r_misssess = http.post(f"http://127.0.0.1:{port}/messages", '{"jsonrpc":"2.0","id":98,"method":"ping"}', {"Content-Type": "application/json", "Authorization": "Bearer sec-tok-123"})
assert(r_misssess.status == 400)

# Unknown sessionId on POST /messages -> 404 (no broadcast leak)
r_nosess = http.post(f"http://127.0.0.1:{port}/messages?sessionId=nonexistent-sid", '{"jsonrpc":"2.0","id":99,"method":"ping"}', {"Content-Type": "application/json", "Authorization": "Bearer sec-tok-123"})
assert(r_nosess.status == 404)

# Non-object arguments on tools/call -> ERR_INVALID_PARAMS
bad_targs = json.parse(srv.handle_line('{"jsonrpc":"2.0","id":77,"method":"tools/call","params":{"name":"ping_t","arguments":[1,2]}}') ?? "{}")
assert((bad_targs.get("error") ?? json.Json.Null()).get_int("code", 0) == mcp.ERR_INVALID_PARAMS)

# JSON-only mode: forces application/json even with Accept: text/event-stream, and GET /mcp -> 405
srv.set_json_response(True)
r_jo = http.post(f"http://127.0.0.1:{port}/mcp", '{"jsonrpc":"2.0","id":55,"method":"ping"}', {"Content-Type": "application/json", "Accept": "application/json, text/event-stream", "Authorization": "Bearer sec-tok-123"})
assert(r_jo.status == 200)
assert("application/json" in r_jo.header("content-type", "").lower())
assert(r_jo.json().get_int("id", 0) == 55)
r_get405 = http.get(f"http://127.0.0.1:{port}/mcp", {"Authorization": "Bearer sec-tok-123"})
assert(r_get405.status == 405)

hs.close()
print("mcp_hardening_ok")
"@ "mcp_hardening_ok"

# M74: Core stdlib polish (math, time, path, datetime, os, sys)
Run-Inline "m74_core_stdlib_polish" @"
import math
import time
import path
import datetime
import os
import sys

assert(math.is_finite(3.14))
assert(not math.is_finite(math.INF))
assert(not math.is_finite(math.NAN))
assert(math.is_close(0.1 + 0.2, 0.3))
assert(math.sign(-4.2) == -1 and math.sign(0.0) == 0 and math.sign(7.5) == 1)
assert(math.is_close(math.remap(5.0, 0.0, 10.0, 0.0, 100.0), 50.0))
assert(math.factorial(5) == 120 and math.comb(5, 2) == 10)
assert(math.is_close(math.mean([2.0, 4.0, 6.0]), 4.0))
assert(math.is_close(math.median([10.0, 2.0, 6.0]), 6.0))
assert(math.is_close(math.median([1.0, 2.0, 3.0, 4.0]), 2.5))
assert(math.is_close(math.stdev([2.0, 4.0, 6.0]), 2.0))

sw = time.Stopwatch()
_lap = sw.lap_ms()
assert(len(str(sw)) > 0)
dl = time.after_ms(500)
assert(not dl.expired() and dl.remaining_ms() >= 0)
assert(time.measure_ms(fn() => time.sleep_ms(1)) >= 0)
assert(time.format_duration(500) == "500ms")
assert(time.format_duration(65000) == "1m 05s")
assert(time.format_duration(3661000) == "1h 01m 01s")

d, f = path.split("a/b/c.txt")
assert(d == "a/b" and f == "c.txt")
assert(path.parent("a/b/c.txt") == "a/b")
assert(path.to_posix("a\\b\\c.txt") == "a/b/c.txt")
wn = path.with_name("a/b/old.txt", "new.md")
assert(wn == "a/b/new.md" or wn == "a\\b\\new.md")
assert(len(path.parts("a/b/c.txt")) == 3)
cp = path.common_prefix(["src/a/x.np", "src/a/y.np"])
assert(cp == "src/a" or cp == "src\\a")

dt = datetime.of(2026, 2, 28, 23, 30, 0, True)
dt2 = dt.add_minutes(45)
assert(dt2.date_str() == "2026-03-01" and dt2.time_str() == "00:15:00")
dt3 = dt.add_hours(2)
assert(dt.is_before(dt3) and dt3.is_after(dt) and dt.compare(dt3) == -1 and dt.compare(dt) == 0)
assert(dt.weekday_name() == "Saturday" and dt.is_weekend())
assert(dt.to_utc().timestamp() == dt.to_local().timestamp())
assert(datetime.is_leap_year(2024) and not datetime.is_leap_year(2026))
assert(datetime.days_in_month(2024, 2) == 29 and datetime.days_in_month(2026, 2) == 28)

os.setenv("NP_M74_INT", "42")
os.setenv("NP_M74_BOOL", "true")
assert(os.has_env("NP_M74_INT") and os.require_env("NP_M74_INT") == "42")
assert(os.getenv_int("NP_M74_INT", 0) == 42 and os.getenv_int("NP_M74_MISSING", 99) == 99)
assert(os.getenv_bool("NP_M74_BOOL", False) and not os.getenv_bool("NP_M74_MISSING", False))
assert(os.is_windows() or os.is_linux() or os.is_macos())
assert(os.try_capture("echo hello").is_ok())

assert(len(sys.VERSION) > 0 and sys.version() == sys.VERSION)
assert(sys.is_windows() or sys.is_linux() or sys.is_macos())
_pn = sys.prog_name()
_ca = sys.cli_args()
assert(sys.gc_live_objects() >= 0 and sys.gc_live_bytes() >= 0)
print("m74 ok")
"@ "m74 ok"

# M75: Batch A stdlib polish (io, random, encoding, zip, subprocess)
Run-Inline "m75_batch_a_stdlib_polish" @"
import io
import random
import encoding
import zip
import subprocess
import fs
import os
import path
import sys

# io
_tty = io.is_tty()
if False
    _ls = io.read_lines()
    _pd = io.prompt_default("Name", "anon")
    _pi = io.prompt_int("Port", 8080)
    _pf = io.prompt_float("Rate", 1.5)
    _cf = io.confirm("Continue?", True)
end

# random
random.seed(12345)
rr = random.randrange(10, 20, 2)
assert(rr >= 10 and rr < 20 and rr % 2 == 0)
g = random.gauss(10.0, 2.0)
assert(g > -100.0 and g < 100.0)
cs = random.choices(["a", "b", "c"], 5)
assert(len(cs) == 5)
assert(random.weighted_choice(["low", "high"], [0.0, 10.0]) == "high")
assert(len(random.rand_bytes(8)) == 8)
assert(len(random.rand_str(12, "abc")) == 12)

# encoding
assert(encoding.hex_decode("6869").to_str() == "hi")
b64u = encoding.base64url_encode_str("hello+world/test=")
assert(not ("+" in b64u) and not ("/" in b64u) and not ("=" in b64u))
assert(encoding.base64url_decode_str(b64u) == "hello+world/test=")
assert(encoding.try_base64url_decode_str(b64u).unwrap() == "hello+world/test=")
assert(encoding.hmac_sha256_str("key", "msg") == encoding.hmac_sha256_hex(bytes("key"), bytes("msg")))
assert(encoding.constant_time_eq("secret", "secret"))
assert(not encoding.constant_time_eq("secret", "secreX"))
tmp_hash = path.join(os.temp_dir(), "np_m75_hash.txt")
fs.write_text(tmp_hash, "abc")
assert(encoding.sha256_file(tmp_hash) == encoding.sha256_str("abc"))
fs.remove(tmp_hash)

# zip
zpath = path.join(os.temp_dir(), "np_m75_test.zip")
ext_path = path.join(os.temp_dir(), "np_m75_extracted.txt")
with zip.create(zpath) as zw
    zw.add_text("hello.txt", "world")
end
with zip.open(zpath) as zr
    assert(zr.has("hello.txt"))
    assert("hello.txt" in str(zr.info("hello.txt")))
    assert(zr.try_read_text("hello.txt").unwrap() == "world")
    assert(zr.try_read_text("missing.txt").is_err())
    zr.extract("hello.txt", ext_path)
end
assert(fs.read_text(ext_path) == "world")
fs.remove(zpath)
fs.remove(ext_path)

# subprocess
cp = subprocess.shell("echo line1")
assert(cp.ok() and len(cp.lines()) == 1 and "CompletedProcess(" in str(cp))
assert(subprocess.shell_output("echo hi") == "hi")
assert(subprocess.try_shell("echo ok").is_ok())
found_sh = subprocess.which("cmd") if sys.is_windows() else subprocess.which("sh")
assert(found_sh != None)
with subprocess.popen_shell("echo piped") as p
    assert(p.read_all().strip() == "piped")
end

assert(len(sys.VERSION) > 0 and sys.version() == sys.VERSION)
print("m75 ok")
"@ "m75 ok"

# M76: Batch B stdlib polish (thread, ffi, pdf)
Run-Inline "m76_batch_b_stdlib_polish" @"
import thread
from thread import Channel, Shared
import ffi
import pdf
import sys

# thread
wg = thread.WaitGroup()
wg.add(2)
counter = Shared[int](0)
ch = Channel[int]()
w1 = fn() -> void
    counter.update(fn(x: int) => x + 10)
    ch.send(1)
    wg.done()
end
w2 = fn() -> void
    counter.update(fn(x: int) => x + 15)
    ch.send(2)
    wg.done()
end
ts = thread.spawn_all([w1, w2])
wg.wait()
codes = thread.join_all(ts)
assert(len(codes) == 2 and wg.pending() == 0)
assert(counter.get() == 25)
counter.set(7)
assert(counter.get() == 7)
drained = ch.drain()
assert(len(drained) == 2 and ch.len() == 0)

# ffi
buf = ffi.buffer(16)
buf.copy_from(b"hello", 0)
assert(buf.slice(0, 5) == b"hello")
assert("16 bytes" in str(buf))
buf.zero()
assert(buf.read_u8(0) == 0)
assert(ffi.try_dlopen("nonexistent_lib_m76_xyz.dll").is_err())
assert(ffi.try_open_library("nonexistent_lib_m76_xyz.dll").is_err())
if sys.is_windows()
    with ffi.open_library("kernel32.dll") as lib
        assert(lib.is_open() and "open" in str(lib))
        assert(lib.try_sym("GetCurrentProcessId").is_ok())
        assert(lib.try_sym("NoSuchSymM76").is_err())
    end
end

# pdf
bm = pdf.Bookmark("Intro", 0, 1)
assert("Intro" in str(bm))
rc = pdf.TextRect(1.0, 2.0, 3.0, 4.0)
assert("TextRect(" in str(rc))
sm = pdf.SearchMatch(0, 5, 4, "test", [rc])
assert("SearchMatch(" in str(sm))
if False
    with pdf.open("sample.pdf") as doc
        _t = doc.title()
        _a = doc.author()
        _pts = doc.page_texts()
        _ds = str(doc)
        with doc.page(0) as p
            _ps = str(p)
        end
    end
end

assert(len(sys.VERSION) > 0 and sys.version() == sys.VERSION)
print("m76 ok")
"@ "m76 ok"

# M77: Batch C stdlib polish (ui, scintilla)
Run-Inline "m77_batch_c_stdlib_polish" @"
import ui
import scintilla
import sys

# ui pure-data + compile-time API verification
node = ui.TreeNode("root", "Project", [ui.TreeNode("a", "main.np")])
assert("Project" in str(node) and "children=1" in str(node))

if False
    res = ui.try_app("M77 UI Demo", 800, 500)
    if res.is_ok()
        app = res.unwrap()
        app.set_theme("light")
        app.set_title("Updated")
        app.set_size(900, 600)
        app.set_min_size(400, 300)
        app.center()
        app.set_dark_titlebar(False)
        app.set_fullscreen(False)
        app.on_close_fn(fn() => True)
        _inp = app.input_fn(fn(v: str) => app.toast(v), "Search...")
        _chk = app.checkbox_fn("Enable", fn(b: bool) => app.toast("on" if b else "off"), True)
        _sel = app.select_fn(["A", "B"], fn(v: str) => app.toast(v), "A")
        _tbl = app.table_fn(["Name"], [["NewPy"]], fn(idx: int) => app.toast(str(idx)))
        _tr = app.treeview_fn([node], fn(nid: str) => app.toast(nid))
        _p = app.open_file_dialog()
        _s = app.save_file_dialog()
        app.alert("Info", "Ready")
        _ok = app.confirm("Confirm", "Proceed?")
        app.close()
    end

    sres = scintilla.try_create(null_ptr(), 0, 0, 400, 300)
    if sres.is_ok()
        ed = sres.unwrap()
        _len = ed.length()
        _ln = ed.get_line(1)
        _pos = ed.find_text("main", 0)
        _ro = ed.is_read_only()
        _mod = ed.is_modified()
        ed.set_save_point()
        ed.clear_undo_buffer()
        ed.set_line_numbers(True, 48)
        ed.set_whitespace_visible(False)
        ed.set_eol_visible(False)
        _z = ed.zoom()
        ed.goto_pos(0)
        _cp = ed.cursor_pos()
        _sel_s, _sel_e = ed.selection_range()
        ed.set_selection(0, 4)
        _st = ed.selected_text()
        ed.replace_selection("hello")
        _es = str(ed)
    end
end

_avail = scintilla.is_available()
assert(len(sys.VERSION) > 0 and sys.version() == sys.VERSION)
print("m77 ok")
"@ "m77 ok"

# M78: Qualified generic instantiation & generic __init__ parameter annotations
Run-Inline "m78_qualified_generics_and_init_tparams" @"
import thread
import err
import random
import sys

# 1. Qualified generic class instantiation (explicit + inferred)
ch = thread.Channel[int]()
def push_it(c: thread.Channel[int], v: int) -> void
    c.send(v)
end
push_it(ch, 42)
assert(ch.try_recv() == 42)

b1 = thread.Shared[int](10)
assert(b1.get() == 10)
b2 = thread.Shared("hello")
assert(b2.get() == "hello")

# 2. Qualified generic function call with explicit type args
b3 = thread.shared[int](99)
assert(b3.get() == 99)
picked = random.choice[str](["only"])
assert(picked == "only")

# 3. Qualified generic enum construction
ok_val: err.Result[int, str] = err.Result[int, str].Ok(7)
assert(ok_val.unwrap() == 7)

# 4. Local generic class with typed __init__(self, initial: T)
class Pair[A, B]
    first: A
    second: B
    def __init__(self, first: A, second: B)
        self.first = first
        self.second = second
    end
end
p1 = Pair[int, str](1, "one")
p2 = Pair(2, "two")
assert(p1.first == 1 and p1.second == "one")
assert(p2.first == 2 and p2.second == "two")

assert(len(sys.VERSION) > 0 and sys.version() == sys.VERSION)
print("m78 ok")
"@ "m78 ok"

# M79: Operator & indexing dunders (__sub__, __mul__, __truediv__, __floordiv__, __mod__, __neg__, __lt__/__le__/__gt__/__ge__, __getitem__/__setitem__)
Run-Inline "m79_operator_and_index_dunders" @"
import datetime
import sys

class Vec2
    x: float
    y: float

    def __add__(self, o: Vec2) -> Vec2
        return Vec2(self.x + o.x, self.y + o.y)
    end

    def __sub__(self, o: Vec2) -> Vec2
        return Vec2(self.x - o.x, self.y - o.y)
    end

    def __mul__(self, s: float) -> Vec2
        return Vec2(self.x * s, self.y * s)
    end

    def __truediv__(self, s: float) -> Vec2
        return Vec2(self.x / s, self.y / s)
    end

    def __neg__(self) -> Vec2
        return Vec2(-self.x, -self.y)
    end

    def __eq__(self, o: Vec2) -> bool
        return self.x == o.x and self.y == o.y
    end

    def __lt__(self, o: Vec2) -> bool
        return (self.x * self.x + self.y * self.y) < (o.x * o.x + o.y * o.y)
    end

    def __le__(self, o: Vec2) -> bool
        return (self.x * self.x + self.y * self.y) <= (o.x * o.x + o.y * o.y)
    end

    def __gt__(self, o: Vec2) -> bool
        return (self.x * self.x + self.y * self.y) > (o.x * o.x + o.y * o.y)
    end

    def __ge__(self, o: Vec2) -> bool
        return (self.x * self.x + self.y * self.y) >= (o.x * o.x + o.y * o.y)
    end

    def __getitem__(self, i: int) -> float
        return self.x if i == 0 else self.y
    end

    def __setitem__(self, i: int, v: float) -> void
        if i == 0
            self.x = v
        else
            self.y = v
        end
    end
end

class ModInt
    v: int
    def __floordiv__(self, d: int) -> int
        return self.v // d
    end
    def __mod__(self, d: int) -> int
        return self.v % d
    end
end

a = Vec2(3.0, 4.0)
b = Vec2(1.0, 2.0)
assert((a + b) == Vec2(4.0, 6.0))
assert((a - b) == Vec2(2.0, 2.0))
assert((a * 2.0) == Vec2(6.0, 8.0))
assert((a / 2.0) == Vec2(1.5, 2.0))
assert((-a) == Vec2(-3.0, -4.0))
assert(b < a and b <= a and a > b and a >= b and a <= a and a >= a)
assert(a[0] == 3.0 and a[1] == 4.0)
a[0] = 10.0
a[1] += 5.0
assert(a[0] == 10.0 and a[1] == 9.0)

m = ModInt(17)
assert((m // 5) == 3 and (m % 5) == 2)

# Dogfooded DateTime comparison operators
d1 = datetime.of(2026, 1, 1, 0, 0, 0, True)
d2 = datetime.of(2026, 6, 1, 0, 0, 0, True)
assert(d1 < d2 and d1 <= d2 and d2 > d1 and d2 >= d1 and d1 <= d1 and d1 >= d1)

assert(len(sys.VERSION) > 0 and sys.version() == sys.VERSION)
print("m79 ok")
"@ "m79 ok"

# M80: std/ndarray (N-D arrays, views, broadcasting, reductions & linear algebra)
Run-Inline "m80_ndarray" @"
import ndarray as np
import math
import sys

# Constructors, shape, views
a = np.arange(1.0, 7.0).reshape([2, 3])
assert(a.ndim() == 2 and a.size() == 6 and a.shape() == [2, 3])
assert(a.dtype() == "f64" and a.is_contiguous())
assert(a.at(0, 0) == 1.0 and a.at(1, 2) == 6.0)

at = a.transpose()
assert(at.shape() == [3, 2] and at.at(2, 1) == 6.0 and not at.is_contiguous())
assert(at.contiguous().is_contiguous())

# Zero-copy row view mutation reflects in parent
r0 = a.row(0)
r0[1] = 20.0
assert(a.at(0, 1) == 20.0)
a.set_at(0, 1, 2.0)

# Broadcasting + M79 operator & indexing dunders
bias = np.from_list([10.0, 20.0, 30.0])
s = a + bias
assert(s.at(0, 0) == 11.0 and s.at(1, 2) == 36.0)
assert((s - bias) == a)
assert((-a).at(0, 0) == -1.0)

v = np.from_list([1.0, 2.0, 3.0])
v[0] += 4.0
assert(v[0] == 5.0)
assert(math.is_close(v.sum(), 10.0))
assert(math.is_close(v.dot(np.ones([3])), 10.0))
assert(v.argmax() == 0 and v.argmin() == 1)

# Axis reductions
col_sums = a.sum_axis(0)
assert(col_sums.shape() == [3] and col_sums[0] == 5.0 and col_sums[2] == 9.0)

# Ufuncs & clip
cl = np.from_list([-2.0, 0.5, 5.0]).clip(0.0, 1.0)
assert(cl[0] == 0.0 and cl[1] == 0.5 and cl[2] == 1.0)

# Linear algebra: matmul, det, solve, inv
A = np.from_2d([[3.0, 1.0], [1.0, 2.0]])
b = np.from_list([9.0, 8.0])
x = np.solve(A, b)
assert(math.is_close(x[0], 2.0) and math.is_close(x[1], 3.0))
assert(math.is_close(np.det(A), 5.0))
id2 = A.matmul(np.inv(A))
assert(math.is_close(id2.at(0, 0), 1.0) and math.is_close(id2.at(1, 1), 1.0))
assert(math.is_close(id2.at(0, 1), 0.0, 0.000001, 0.000001))

# u8 & f32 dtypes + bytes interop
u = np.from_bytes(bytes_from_hex("01020304"), [2, 2], "u8")
assert(u.dtype() == "u8" and u.nbytes() == 4 and u.at(1, 1) == 4.0)
assert(u.to_bytes() == bytes_from_hex("01020304"))
f32 = u.astype("f32")
assert(f32.dtype() == "f32" and f32.nbytes() == 16)
assert("NdArray(" in str(A))

_hb = np.has_blas()
assert(len(sys.VERSION) > 0 and sys.version() == sys.VERSION)
print("m80 ok")
"@ "m80 ok"

# M82/M83: std/com (Windows IDispatch COM automation for Office & WMI)
Run-Inline "m82_com_automation" @"
import com
import sys

assert(com.s("hi").as_str() == "hi" and str(com.s("hi")) == "hi")
assert(com.i(42).as_int() == 42)
assert(com.f(1.5).as_float() == 1.5)
assert(com.b(True).as_bool())
assert(com.null_val().is_null() and not com.null_val().as_bool())

if sys.is_windows()
    assert(com.is_available())
    rows = com.wmi_rows("SELECT Caption, Version FROM Win32_OperatingSystem", ["Caption", "Version"])
    assert(len(rows) >= 1 and len(rows[0]["Caption"]) > 0)
    assert(com.try_create("NoSuch.ProgID.M82").is_err())
    assert(com.try_get_active("NoSuch.ProgID.M82").is_err())
    with com.get_object("winmgmts:") as svc
        assert(svc.try_get("NoSuchPropM83").is_err())
        assert(svc.try_call("NoSuchMethodM83").is_err())
    end
else
    assert(not com.is_available())
end

assert(len(sys.VERSION) > 0 and sys.version() == sys.VERSION)
print("m82 ok")
"@ "m82 ok"


# M85: Multi-index (obj[r, c], obj[r, c] = v, obj[r, c] += v), reverse operator dunders, and std/ndarray polish
Run-Inline "m85_multi_index_and_rdunders" @"
import ndarray as np
import sys

# 1. Custom class with tuple-key __getitem__ / __setitem__ via multi-index syntax
class Grid
    cells: dict[str, str]
    def __getitem__(self, key: tuple[int, int]) -> str
        return self.cells[f"{key[0]},{key[1]}"]
    end
    def __setitem__(self, key: tuple[int, int], val: str) -> void
        self.cells[f"{key[0]},{key[1]}"] = val
    end
end

grid = Grid({})
grid[1, 2] = "treasure"
assert(grid[1, 2] == "treasure")

# 2. Custom class with all 6 reverse operator dunders
class Vec
    x: float
    def __rmul__(self, s: float) -> Vec
        return Vec(s * self.x)
    end
    def __radd__(self, s: float) -> Vec
        return Vec(s + self.x)
    end
    def __rsub__(self, s: float) -> Vec
        return Vec(s - self.x)
    end
    def __rtruediv__(self, s: float) -> Vec
        return Vec(s / self.x)
    end
    def __rfloordiv__(self, s: float) -> Vec
        return Vec(s // self.x)
    end
    def __rmod__(self, s: float) -> Vec
        return Vec(s % self.x)
    end
end

v = Vec(2.0)
assert((3.0 * v).x == 6.0)
assert((1.5 + v).x == 3.5)
assert((10.0 - v).x == 8.0)
assert((10.0 / v).x == 5.0)
assert((7.0 // v).x == 3.0)
assert((7.0 % v).x == 1.0)

# 3. std/ndarray M85 polish: A[r, c], A[r, c] = v, A[r, c] += v, scalar op NdArray
A = np.zeros([2, 3])
A[0, 1] = 5.0
A[1, 2] = 2.5
A[1, 2] += 1.5
assert(A[0, 1] == 5.0)
assert(A[1, 2] == 4.0)

x = np.from_list([1.0, 2.0, 4.0])
assert(np.allclose(2.0 * x, np.from_list([2.0, 4.0, 8.0])))
assert(np.allclose(1.0 + x, np.from_list([2.0, 3.0, 5.0])))
assert(np.allclose(10.0 - x, np.from_list([9.0, 8.0, 6.0])))
assert(np.allclose(8.0 / x, np.from_list([8.0, 4.0, 2.0])))

# 4. seed, hstack, vstack, try_solve, try_inv
np.seed(12345)
r1 = np.rand([4])
np.seed(12345)
r2 = np.rand([4])
assert(np.allclose(r1, r2))

h1 = np.hstack([np.from_list([1.0, 2.0]), np.from_list([3.0])])
assert(np.allclose(h1, np.from_list([1.0, 2.0, 3.0])))

h2 = np.hstack([np.ones([2, 1]), np.zeros([2, 2])])
assert(h2.shape()[0] == 2 and h2.shape()[1] == 3)
assert(h2[0, 0] == 1.0 and h2[0, 1] == 0.0)

vs = np.vstack([np.from_list([1.0, 2.0]), np.from_list([3.0, 4.0])])
assert(vs.shape()[0] == 2 and vs.shape()[1] == 2)
assert(vs[1, 0] == 3.0 and vs[1, 1] == 4.0)

M = np.from_2d([[2.0, 1.0], [1.0, 3.0]])
b = np.from_list([7.0, 11.0])
assert(np.try_solve(M, b).is_ok())
assert(np.try_inv(M).is_ok())
sing = np.from_2d([[1.0, 2.0], [2.0, 4.0]])
assert(np.try_solve(sing, b).is_err())
assert(np.try_inv(sing).is_err())

assert(len(sys.VERSION) > 0 and sys.version() == sys.VERSION)
print("m85 ok")
"@ "m85 ok"

# M86: std/ffi.Handle (GC-finalized + with RAII) & newpy.toml [native] auto-linking/DLL staging
Run-Inline "m86_ffi_handle" @"
import ffi
import sys

# 1. managed_alloc + with block RAII
with ffi.managed_alloc(16, "buf16") as h
    assert(h.is_open())
    assert("open" in str(h))
    ffi.write_i64(h.ptr(), 123456789, 0)
    ffi.write_i64(h.ptr(), 987654321, 8)
    assert(ffi.read_i64(h.ptr(), 0) == 123456789)
    assert(ffi.read_i64(h.ptr(), 8) == 987654321)
end

# 2. Explicit close is idempotent and closed .ptr() raises FfiError
h2 = ffi.handle(ffi.alloc(8), ffi.free_fn_ptr(), "manual")
assert(h2.is_open())
ffi.write_i64(h2.ptr(), 42, 0)
assert(ffi.read_i64(h2.ptr(), 0) == 42)
h2.close()
h2.close()
assert(not h2.is_open())
assert(h2.raw() == null_ptr())
assert("closed" in str(h2))
caught = False
try
    _ = h2.ptr()
catch e
    caught = "FfiError" in e
end
assert(caught)

# 3. release() transfers ownership without running dtor
h3 = ffi.managed_alloc(8, "rel")
ffi.write_i64(h3.ptr(), 77, 0)
raw = h3.release()
assert(not h3.is_open())
assert(raw != null_ptr())
assert(ffi.read_i64(raw, 0) == 77)
ffi.free(raw)

# 4. Unclosed handles are cleaned up by GC finalizer without crashing
for i in range(64)
    _tmp = ffi.managed_alloc(64, "gc_tmp")
end
sys.gc_collect()

assert(len(sys.VERSION) > 0 and sys.version() == sys.VERSION)
print("m86 ok")
"@ "m86 ok"

if (Test-MatchesFilter "m86_native_manifest") {
    Write-Host -NoNewline "Test: m86_native_manifest ..."
    $projDir = Join-Path $TmpDir "m86_native_proj"
    if (Test-Path $projDir) { Remove-Item -Recurse -Force $projDir }
    New-Item -ItemType Directory -Force -Path (Join-Path $projDir "src"), (Join-Path $projDir "native\bin") | Out-Null
    Set-Content -LiteralPath (Join-Path $projDir "native\bin\sample_ext.dll") -Value "dummy-dll-payload" -Encoding ASCII
    Set-Content -LiteralPath (Join-Path $projDir "src\main.np") -Value "import fs`nprint(`"staged=`" + str(fs.exists(`"target/sample_ext.dll`")))`n" -Encoding UTF8
    Set-Content -LiteralPath (Join-Path $projDir "newpy.toml") -Value "[package]`nname = `"natdemo`"`nversion = `"0.1.0`"`nentry = `"src/main.np`"`n`n[native]`ndlls = [`"native/bin/sample_ext.dll`"]`nwindows_libs = [`"kernel32`"]`n" -Encoding UTF8
    Push-Location $projDir
    try {
        $depsOut = (& $Compiler deps) | Out-String
        $runOut = (& $Compiler run) | Out-String
        $staged = Test-Path (Join-Path $projDir "target\sample_ext.dll")
        if ($LASTEXITCODE -eq 0 -and $staged -and $depsOut.Contains("sample_ext.dll") -and $runOut.Contains("staged=True")) {
            Write-Host " PASS" -ForegroundColor Green
            $Passed++
        } else {
            Write-Host " FAIL" -ForegroundColor Red
            Write-Host $depsOut
            Write-Host $runOut
            $Failed++
        }
    } finally {
        Pop-Location
    }
}

# std/ffi hardening + Batches 1-3
Run-Inline "stdlib_ffi_hardening_and_batches" @"
import ffi
import sys

# 1. Buffer bounds checks
buf = ffi.buffer(8)
idx_err = 0
for bad_fn in [0, 1, 2, 3, 4]
    try
        if bad_fn == 0
            _p1 = buf.ptr(-1)
        elif bad_fn == 1
            _p2 = buf.ptr(9)
        elif bad_fn == 2
            _i1 = buf.read_i32(5)
        elif bad_fn == 3
            buf.write_i64(1, 1)
        else
            buf.write_cstr("abc", -1)
        end
    catch e
        if "IndexError" in e
            idx_err += 1
        end
    end
end
assert(idx_err == 5)

# 2. Buffer __getitem__/__setitem__, fill, to_bytes, read_bytes/write_bytes, resize, equals, out_*
buf[0] = 0xAA
buf[-1] = 0x55
assert(buf[0] == 0xAA and buf[7] == 0x55 and buf[-1] == 0x55)
buf.fill(0x2A, 2, 4)
assert(buf[2] == 0x2A and buf[5] == 0x2A and buf[1] == 0)
snap = buf.to_bytes()
buf[0] = 0x01
assert(snap[0] == 0xAA)
buf.write_bytes(b"XYZ", 1)
assert(buf.read_bytes(1, 3) == b"XYZ")
b2 = ffi.from_bytes(buf.to_bytes())
assert(buf.equals(b2))
buf.resize(12)
assert(buf.len() == 12 and buf[11] == 0 and buf.read_bytes(1, 3) == b"XYZ")
buf.resize(4)
assert(buf.len() == 4 and buf.read_bytes(1, 3) == b"XYZ")
assert(ffi.out_u32().len() == 4 and ffi.out_u64().len() == 8 and ffi.out_f32().len() == 4 and ffi.out_bool().len() == 1)

# 3. Pointer / memory helpers
assert(ffi.is_null(null_ptr()) and not ffi.is_null(buf.ptr()))
addr = ffi.ptr_to_int(buf.ptr())
assert(addr != 0 and ffi.int_to_ptr(addr) == buf.ptr())
assert(ffi.ptr_diff(ffi.ptr_add(buf.ptr(), 3), buf.ptr()) == 3)
p_raw = ffi.alloc(8)
ffi.fill(p_raw, 0x7F, 8)
p_raw2 = ffi.alloc(8)
ffi.fill(p_raw2, 0x7F, 8)
assert(ffi.memeq(p_raw, p_raw2, 8) and ffi.memcmp(p_raw, p_raw2, 8) == 0)
ffi.free(p_raw)
ffi.free(p_raw2)
null_caught = False
try
    _rb = ffi.read_bytes(null_ptr(), 4)
catch e
    null_caught = "RuntimeError" in e
end
assert(null_caught)

# 4. Endianness (LE & BE) on ffi.* and Buffer.*
ebuf = ffi.buffer(16)
ebuf.write_u16_be(0x1234, 0)
assert(ebuf[0] == 0x12 and ebuf[1] == 0x34 and ebuf.read_u16_be(0) == 0x1234)
ebuf.write_u16_le(0x1234, 0)
assert(ebuf[0] == 0x34 and ebuf[1] == 0x12 and ebuf.read_u16_le(0) == 0x1234)
ebuf.write_i32_be(-123456, 0)
assert(ebuf.read_i32_be(0) == -123456)
ebuf.write_i32_le(-123456, 0)
assert(ebuf.read_i32_le(0) == -123456)
ebuf.write_i64_be(-9876543210123, 0)
assert(ebuf.read_i64_be(0) == -9876543210123)
ebuf.write_f32_be(3.5, 0)
assert(ebuf.read_f32_be(0) == 3.5)
ebuf.write_f64_be(-12.25, 0)
assert(ebuf.read_f64_be(0) == -12.25)
ffi.write_u32_be(ebuf.ptr(), 0xAABBCCDD, 8)
assert(ffi.read_u32_be(ebuf.ptr(), 8) == 0xAABBCCDD and ebuf[8] == 0xAA and ebuf[11] == 0xDD)

# 5. UTF-16 wide strings + surrogate-pair safety
sample_w = "Hi café 日本語 🚀"
wb = ffi.wstr_buf(sample_w)
assert(ffi.read_wstr(wb.ptr()) == sample_w)
assert(ffi.read_wstr(wb.ptr(), 2) == "Hi")
wbuf2 = ffi.buffer(6) # 3 UTF-16 units -> max 2 + NUL; 'A🚀' needs 3 so '🚀' is not split
written_u = wbuf2.write_wstr("A🚀B", 0)
assert(written_u == 1 and wbuf2.read_wstr(0) == "A")

# 6. C string / pointer arrays
cb = ffi.cstr_buf("hello")
assert(ffi.read_cstr(cb.ptr()) == "hello")
arr_buf = ffi.buffer(3 * ffi.ptr_size())
s1 = ffi.cstr_buf("one")
s2 = ffi.cstr_buf("two")
arr_buf.write_ptr(s1.ptr(), 0)
arr_buf.write_ptr(s2.ptr(), ffi.ptr_size())
arr_buf.write_ptr(null_ptr(), 2 * ffi.ptr_size())
assert(ffi.read_cstr_array(arr_buf.ptr()) == ["one", "two"])
assert(ffi.read_cstr_array(arr_buf.ptr(), 2) == ["one", "two"])
assert(len(ffi.read_ptr_array(arr_buf.ptr(), 3)) == 3)

# 7. OS errors, platform ABI, dynamic libs
ffi.set_errno(0)
assert(ffi.last_errno() == 0)
assert(len(ffi.format_os_error(0)) > 0)
assert(ffi.ptr_size() == 8 and (ffi.c_long_size() == 4 or ffi.c_long_size() == 8))
assert(ffi.wchar_size() == 2 or ffi.wchar_size() == 4)
assert(ffi.is_little_endian())
assert("sqlite3" in ffi.lib_name("sqlite3"))
dl_res = ffi.try_dlopen("nonexistent_lib_ffi_test_999.dll")
assert(dl_res.is_err() and len(ffi.dlerror()) > 0)
with ffi.open_self() as self_lib
    assert(self_lib.is_open())
end
if sys.is_windows()
    with ffi.open_library("kernel32.dll") as k32
        assert(k32.has_sym("GetCurrentProcessId") and not k32.has_sym("NoSuchSymFfi99"))
    end
    for i in range(8)
        _leak_safe = ffi.open_library("kernel32.dll")
    end
    sys.gc_collect()
end

# 8. Aligned allocation + Handle.try_ptr
ap = ffi.aligned_alloc(64, 128)
assert(ffi.ptr_to_int(ap) % 64 == 0)
ffi.aligned_free(ap)
bad_align = False
try
    _ = ffi.aligned_alloc(24, 64)
catch e
    bad_align = "ValueError" in e
end
assert(bad_align)
with ffi.managed_aligned_alloc(64, 64, "al64") as ah
    assert(ah.try_ptr().is_ok())
    assert(ffi.ptr_to_int(ah.ptr()) % 64 == 0)
end
assert(ah.try_ptr().is_err())

# 9. Arena
with ffi.arena() as ar
    assert(ar.is_open() and ar.count() == 0)
    p1 = ar.alloc(32)
    p2 = ar.aligned_alloc(64, 64)
    p3 = ar.cstr("arena_cstr")
    p4 = ar.wstr("arena_wstr")
    p5 = ar.bytes_copy(b"ABCD")
    assert(ar.count() == 5 and ffi.ptr_to_int(p2) % 64 == 0)
    assert(ffi.read_cstr(p3) == "arena_cstr" and ffi.read_wstr(p4) == "arena_wstr")
    assert(ffi.read_bytes(p5, 4) == b"ABCD")
    ar.reset()
    assert(ar.is_open() and ar.count() == 0)
    _ = ar.alloc(16)
    assert(ar.count() == 1)
end
assert(not ar.is_open())
ar.close()
arena_closed_err = False
try
    _ = ar.alloc(8)
catch e
    arena_closed_err = "FfiError" in e
end
assert(arena_closed_err)
for i in range(16)
    _tmp_a = ffi.arena()
    _ = _tmp_a.cstr("gc")
end
sys.gc_collect()

print("stdlib_ffi_hardening_and_batches ok")
"@ "stdlib_ffi_hardening_and_batches ok"

# std/ffi Batch 4 (thread-safety/UTF-8/alignment, View, Cursor, call_*/Fn, typed arrays, secure_zero, page_size, open_any)
Run-Inline "stdlib_ffi_batch4" @"
import ffi
import sys

def add3_cb(a: i64, b: i64, c: i64) -> i64
    return a + b * 10 + c * 100
end

# 1. Unaligned UTF-16 + UTF-8-safe write_cstr truncation
ubuf = ffi.buffer(24)
u_written = ubuf.write_wstr("Hi🚀", 1)
assert(u_written == 4 and ubuf.read_wstr(1) == "Hi🚀")
cbuf = ffi.buffer(8)
cbuf.write_cstr("Aé", 0)
# "A" (1) + "é" (2) = 3 bytes -> cap 3 (max 2 + NUL) must truncate cleanly to "A"
cbuf2 = ffi.buffer(3)
cbuf2.write_cstr("Aé", 0)
assert(cbuf2.read_cstr(0) == "A" and cbuf2[1] == 0)
cbuf3 = ffi.buffer(4)
cbuf3.write_cstr("A🚀", 0)
assert(cbuf3.read_cstr(0) == "A" and cbuf3[1] == 0)

# 2. View (non-owning bounded view + subview + GC keepalive + Handle.view)
v_keep = ffi.from_bytes(b"alive!").view()
sys.gc_collect()
assert(v_keep.len() == 6 and not v_keep.is_empty() and v_keep.to_bytes() == b"alive!")
sub = v_keep.subview(1, 4)
assert(sub.to_bytes() == b"live" and sub[0] == 108 and sub[-1] == 101)
sub[0] = 76
assert(v_keep[1] == 76)
v_bad = False
try
    _vi = sub.read_i32(2)
catch e
    v_bad = "IndexError" in e
end
assert(v_bad)
with ffi.managed_alloc(8, "hview") as hv
    hview = hv.view(8)
    hview.write_u32_be(0x11223344, 0)
    assert(hview.read_u32_be(0) == 0x11223344)
    hview.secure_zero()
    assert(hview.read_u32_be(0) == 0)
end

# 3. Dynamic function invocation (call_* & Fn)
assert(ffi.call_i64(fn_ptr(add3_cb), [1, 2, 3]) == 321)
fn_obj = ffi.func(fn_ptr(add3_cb), "add3_cb")
assert(fn_obj.call_i64([4, 5, 6]) == 654 and "add3_cb" in str(fn_obj))
too_many = False
try
    _ = ffi.call_i64(fn_ptr(add3_cb), [1, 2, 3, 4, 5, 6, 7])
catch e
    too_many = "ValueError" in e
end
assert(too_many)
null_fn = False
try
    _nf = ffi.Fn(null_ptr(), "bad")
catch e
    null_fn = "FfiError" in e
end
assert(null_fn)
if sys.is_windows()
    with ffi.open_library("kernel32.dll") as k32
        pid = k32.func("GetCurrentProcessId").call_i64([])
        assert(pid > 0)
        md = k32.func("MulDiv").call_i64([10, 20, 5])
        assert(md == 40)
    end
    with ffi.open_library("ucrtbase.dll") as ucrt
        assert(ucrt.func("pow").call_f64_2(2.0, 10.0) == 1024.0)
    end
end

# 4. Sequential Cursor
cur_buf = ffi.buffer(64)
cur = cur_buf.cursor()
cur.write_u8(0x7F)
cur.write_u16_be(0xCAFE)
pad = cur.align(4)
assert(pad == 1 and cur.pos() == 4)
cur.write_i32_le(-42)
cur.write_f64_be(3.25)
_wc = cur.write_cstr("hi")
_ww = cur.write_wstr("ok")
cur.rewind()
assert(cur.read_u8() == 0x7F)
assert(cur.read_u16_be() == 0xCAFE)
_ = cur.align(4)
assert(cur.read_i32_le() == -42)
assert(cur.read_f64_be() == 3.25)
assert(cur.read_cstr() == "hi")
assert(cur.read_wstr() == "ok")
assert(cur.remaining() >= 0 and not cur.is_eof())

# 5. Numeric array readers & Arena builders
with ffi.arena() as ar
    p_i32 = ar.i32_array([-10, 0, 42])
    p_u32 = ar.u32_array([1, 2, 3])
    p_i64 = ar.i64_array([-10000000000, 99999999999])
    p_f32 = ar.f32_array([1.5, -2.5])
    p_f64 = ar.f64_array([3.125, -9.5])
    p_cs = ar.cstr_array(["alpha", "beta"])
    p_ptrs = ar.ptr_array([p_i32, p_u32], True)
    assert(ffi.read_i32_array(p_i32, 3) == [-10, 0, 42])
    assert(ffi.read_u32_array(p_u32, 3) == [1, 2, 3])
    assert(ffi.read_i64_array(p_i64, 2) == [-10000000000, 99999999999])
    assert(ffi.read_f32_array(p_f32, 2) == [1.5, -2.5])
    assert(ffi.read_f64_array(p_f64, 2) == [3.125, -9.5])
    assert(ffi.read_cstr_array(p_cs) == ["alpha", "beta"])
    assert(len(ffi.read_ptr_array(p_ptrs, 3)) == 3)
end

# 6. secure_zero, page_size, open_any
sz_buf = ffi.from_bytes(b"secret123")
sz_buf.secure_zero()
assert(sz_buf[0] == 0 and sz_buf[8] == 0)
ps = ffi.page_size()
assert(ps >= 4096 and (ps & (ps - 1)) == 0)
assert(ffi.try_open_any(["no_such_lib_a.dll", "no_such_lib_b.dll"]).is_err())
if sys.is_windows()
    with ffi.open_any(["no_such_lib_a.dll", "kernel32.dll"]) as oa
        assert(oa.is_open())
    end
end

print("stdlib_ffi_batch4 ok")
"@ "stdlib_ffi_batch4 ok"

Run-Inline "stdlib_ffi_safety_and_abi_fixes" @"
import ffi
import sys

# 1. Handle.view() keepalive across GC
def _make_handle_view() -> ffi.View
    h = ffi.managed_alloc(16, "hv_keep")
    ffi.write_i64(h.ptr(), 0x1122334455667788, 0)
    return h.view(16)
end

hv = _make_handle_view()
gc_collect()
assert(hv.read_i64(0) == 0x1122334455667788)

# 2. Arena.view() keepalive across GC
def _make_arena_view() -> ffi.View
    ar = ffi.arena()
    p = ar.alloc(8)
    ffi.write_i64(p, 987654321, 0)
    return ar.view(p, 8)
end

av = _make_arena_view()
gc_collect()
assert(av.read_i64(0) == 987654321)

# 3. Library.func() keepalive across GC
def _get_tick_fn() -> ffi.Fn
    lib = ffi.open_library("kernel32.dll")
    return lib.func("GetTickCount64")
end
if sys.is_windows()
    tfn = _get_tick_fn()
    gc_collect()
    assert(tfn.call_i64([]) >= 0)
end

# 4. Overflow-safe bounds checks
ov_buf = ffi.buffer(16)
ov_hit1 = False
try
    _ = ov_buf.read_i64(9223372036854775800)
catch _e
    ov_hit1 = True
end
assert(ov_hit1)

ov_view = ov_buf.view()
ov_hit2 = False
try
    _ = ov_view.read_i64(9223372036854775800)
catch _e
    ov_hit2 = True
end
assert(ov_hit2)

ov_cur = ov_view.cursor()
ov_hit3 = False
try
    ov_cur.skip(9223372036854775800)
catch _e
    ov_hit3 = True
end
assert(ov_hit3)

# 5. Negative-size & fill byte_val validation
neg_cnt = 0
try
    _b = ffi.buffer(-1)
catch _e
    neg_cnt += 1
end
try
    _bs = ffi.read_bytes(ov_buf.ptr(), -5)
catch _e
    neg_cnt += 1
end
try
    ffi.copy(ov_buf.ptr(), ov_buf.ptr(), -1)
catch _e
    neg_cnt += 1
end
try
    ffi.zero(ov_buf.ptr(), -1)
catch _e
    neg_cnt += 1
end
try
    ov_buf.fill(300)
catch _e
    neg_cnt += 1
end
assert(neg_cnt == 5)

# 6. call_i32 & call_u32
def _ret_neg1_i32() -> i32
    return -1
end
def _ret_u32_max() -> u32
    return 4294967295
end
assert(ffi.call_i32(fn_ptr(_ret_neg1_i32), []) == -1)
assert(ffi.call_u32(fn_ptr(_ret_u32_max), []) == 4294967295)
assert(ffi.func(fn_ptr(_ret_neg1_i32), "neg1").call_i32([]) == -1)

# 7. lib_name edge cases
if sys.is_windows()
    assert(ffi.lib_name("sqlite3") == "sqlite3.dll")
    assert(ffi.lib_name("KERNEL32.DLL") == "KERNEL32.DLL")
end

print("stdlib_ffi_safety_and_abi_fixes ok")
"@ "stdlib_ffi_safety_and_abi_fixes ok"

# std/thread hardening + Batches 1-3
Run-Inline "stdlib_thread_hardening_and_batches" @"
import thread
import sys

# 1. Hardening: GC stop-the-world while worker is blocked in Mutex.lock() & Channel.recv()
gc_mu = thread.Mutex()
gc_ch = thread.Channel[int]()
gc_mu.lock()
def _gc_mu_worker() -> void
    gc_mu.lock()
    gc_mu.unlock()
end
def _gc_ch_worker() -> void
    _v = gc_ch.recv()
end
t_gc_mu = thread.spawn_fn(_gc_mu_worker)
t_gc_ch = thread.spawn_fn(_gc_ch_worker)
thread.sleep_ms(10)
for i in range(16)
    _tmp = [i, i + 1, i + 2]
end
sys.gc_collect()
gc_mu.unlock()
gc_ch.send(77)
_ = t_gc_mu.join()
_ = t_gc_ch.join()

# 2. Hardening: worker exception propagation, try_join, double-join safety, detach, idempotent close/free
def boom_fn() -> void
    raise "WorkerBoom: something failed"
end
t_boom = thread.spawn_fn(boom_fn)
rj = t_boom.try_join()
assert(rj.is_err() and "WorkerBoom" in rj.unwrap_err())
dbl_caught = False
try
    _ = t_boom.join()
catch e
    dbl_caught = "ThreadError" in e
end
assert(dbl_caught)

t_det = thread.spawn_fn(fn() => thread.sleep_ms(5))
t_det.detach()
m_idemp = thread.Mutex()
assert(m_idemp.try_lock())
m_idemp.unlock()
m_idemp.close()
m_idemp.close()

# 3. Batch 1: CondVar, RwLock, AtomicInt, AtomicBool, yield_now
cv = thread.CondVar()
cmu = thread.Mutex()
ready = False
def _cv_worker() -> void
    global ready
    thread.sleep_ms(10)
    cmu.lock()
    ready = True
    cv.notify_one()
    cmu.unlock()
end
cmu.lock()
assert(not cv.wait_timeout_ms(cmu, 1))
cmu.unlock()
t_cv = thread.spawn_fn(_cv_worker)
cmu.lock()
while not ready
    cv.wait(cmu)
end
cmu.unlock()
_ = t_cv.join()
cv.close()

rw = thread.RwLock()
assert(rw.try_read_lock())
rw.read_unlock()
with rw.read_guard()
    assert(not rw.try_write_lock())
end
with rw.write_guard()
    assert(not rw.try_read_lock())
end
rw.close()

atom = thread.AtomicInt(0)
def _atom_worker() -> void
    for i in range(200)
        _ = atom.fetch_add(1)
    end
end
a_ts = thread.spawn_all([_atom_worker, _atom_worker])
_codes1 = thread.join_all(a_ts)
assert(atom.load() == 400)
assert(atom.swap(10) == 400 and atom.load() == 10)
assert(atom.compare_exchange(10, 20) and not atom.compare_exchange(10, 30))
assert(atom.load() == 20)
ab = thread.AtomicBool(False)
assert(not ab.load() and not ab.swap(True) and ab.load())
thread.yield_now()

# 4. Batch 2: WaitGroup, bounded/O(1) Channel[T], IntChannel/StrChannel try_recv/timeout, Event, Semaphore, Barrier, Once
wg = thread.WaitGroup()
wg.add(1)
assert(not wg.wait_timeout_ms(2))
def _wg_worker() -> void
    thread.sleep_ms(5)
    wg.done()
end
t_wg = thread.spawn_fn(_wg_worker)
assert(wg.wait_timeout_ms(1000))
_ = t_wg.join()

bch = thread.Channel[int](2)
assert(bch.try_send(1) and bch.try_send(2) and not bch.try_send(3))
assert(not bch.send_timeout_ms(3, 2))
assert(bch.recv() == 1 and bch.recv() == 2)
assert(bch.recv_timeout_ms(2) == None)
for i in range(500)
    bch.send(i)
    assert(bch.recv() == i)
end
bch.close()

ich = thread.IntChannel()
assert(ich.try_recv() == None)
ich.send(0)
assert(ich.try_recv() == 0)
assert(ich.recv_timeout_ms(2) == None)
ich.free()
ich.free()

sch = thread.StrChannel()
assert(sch.try_recv() == None)
sch.send("")
assert(sch.try_recv() == "")
sch.free()

ev = thread.Event()
assert(not ev.wait_timeout_ms(2))
def _ev_worker() -> void
    thread.sleep_ms(5)
    ev.set()
end
t_ev = thread.spawn_fn(_ev_worker)
ev.wait()
assert(ev.is_set())
_ = t_ev.join()

sem = thread.Semaphore(2)
with sem.guard()
    assert(sem.available() == 1 and sem.try_acquire())
    assert(not sem.acquire_timeout_ms(2))
    sem.release(1)
end
assert(sem.available() == 2)

bar = thread.Barrier(3)
bar_sum = thread.AtomicInt(0)
def _bar_worker() -> void
    _ = bar.wait()
    _ = bar_sum.add(1)
    _ = bar.wait()
end
bar_ts = thread.spawn_all([_bar_worker, _bar_worker, _bar_worker])
_codes2 = thread.join_all(bar_ts)
assert(bar_sum.load() == 3)

once = thread.Once()
once_runs = thread.AtomicInt(0)
once_trues = thread.AtomicInt(0)
once_ts: list[thread.Thread] = []
def _once_body() -> void
    _ = once_runs.inc()
end
def _once_worker() -> void
    if once.call_once(_once_body)
        _ = once_trues.inc()
    end
end
for i in range(6)
    once_ts.append(thread.spawn_fn(_once_worker))
end
_codes3 = thread.join_all(once_ts)
assert(once.is_done() and once_runs.load() == 1 and once_trues.load() == 1)

# 5. Batch 3: Future[T], spawn_value, ThreadPool, submit_value, parallel_map
f_ok = thread.spawn_value(fn() -> int => 21 * 2)
assert(f_ok.get() == 42 and f_ok.is_ok())

def fail_val() -> int
    raise "FutureBoom"
    return 0
end
f_err = thread.spawn_value(fail_val)
assert(f_err.try_get().is_err() and f_err.is_err())

with thread.pool(4) as p
    f1 = thread.submit_value(p, fn() -> int => 10 + 5)
    f2 = thread.submit_value(p, fn() -> int => 20 + 5)
    p.wait_idle()
    assert(f1.get() == 15 and f2.get() == 25)
end

mapped = thread.parallel_map([1, 2, 3, 4, 5], fn(x: int) -> int => x * x, 3)
assert(mapped == [1, 4, 9, 16, 25])

print("stdlib_thread_hardening_and_batches ok")
"@ "stdlib_thread_hardening_and_batches ok"

# std/time + std/datetime hardening & upgrades
Run-Inline "stdlib_time_and_datetime_hardening" @"
import time
import datetime
import thread
import sys

# 1. std/time: high-res clocks, GC-parked sleep, Stopwatch pause/resume, Deadline, Duration, Instant
assert(time.now_us() > 0 and time.now_ns() > 0)
t0_ns = time.monotonic_ns()
t0_us = time.monotonic_us()
assert(t0_ns > 0 and t0_us > 0)
time.sleep_us(1500)
assert(time.monotonic_ns() >= t0_ns)
assert(time.measure_us(fn() => time.sleep_ms(1)) >= 0)
assert(time.measure_ns(fn() => time.sleep_us(100)) >= 0)

# GC stop-the-world while worker is in time.sleep_ms
t_slp = thread.spawn_fn(fn() => time.sleep_ms(30))
thread.sleep_ms(5)
sys.gc_collect()
_ = t_slp.join()

sw = time.Stopwatch()
time.sleep_ms(5)
sw.pause()
assert(not sw.is_running())
e1 = sw.elapsed_us()
time.sleep_ms(10)
e2 = sw.elapsed_us()
assert(e1 == e2)
sw.resume()
assert(sw.is_running())
_lu = sw.lap_us()

dl = time.after_ms(50)
dl.extend_ms(50)
assert(not dl.expired() and dl.remaining_s() > 0.0 and "remaining" in str(dl))
time.sleep_until_ms(time.monotonic_ms() + 1)

d1 = time.duration_ms(1500)
d2 = time.duration_secs(2)
d3 = d1 + d2
assert(d3.as_ms() == 3500 and (d2 - d1).as_ms() == 500 and (-d1).is_negative() and (-d1).abs() == d1)
assert((d1 * 2).as_secs() == 3 and d1 < d2)
assert(time.format_duration_us(450) == "450us" and time.format_duration_us(1500000) == "1.50s")

inst1 = time.instant_now()
inst2 = inst1.add(time.duration_ms(250))
assert(inst2 > inst1 and inst2.duration_since(inst1).as_ms() == 250)

# 2. std/datetime: strict calendar validation
bad_dates = 0
for c in [0, 1, 2, 3]
    try
        if c == 0
            _bad_dt = datetime.of(2025, 2, 30)
        elif c == 1
            _bad_dt = datetime.of(2025, 13, 1)
        elif c == 2
            _bad_dt = datetime.of(2025, 1, 1, 25, 0, 0)
        else
            _bad_dt = datetime.of(2025, 1, 1, 0, 0, 0, True, 1000)
        end
    catch e
        if "ValueError" in e
            bad_dates += 1
        end
    end
end
assert(bad_dates == 4)

# 3. Pre-1970 negative timestamps & wide year range
apollo = datetime.of(1969, 7, 20, 20, 17, 40, True)
assert(apollo.timestamp() < 0)
apollo_rt = datetime.from_timestamp(apollo.timestamp(), True)
assert(apollo_rt.iso() == "1969-07-20T20:17:40Z")
d1900 = datetime.of(1900, 1, 1, 0, 0, 0, True)
d2100 = datetime.of(2100, 12, 31, 23, 59, 59, True)
assert(d1900.iso() == "1900-01-01T00:00:00Z" and d2100.iso() == "2100-12-31T23:59:59Z")

# 4. Crash-proof format()
dt_fmt = datetime.of(2025, 1, 15, 14, 5, 9, True, 42)
formatted = dt_fmt.format("%Y-%m-%d %H:%M:%S.%L %z %Z %a %A %b %B %p %Q %")
assert("2025-01-15 14:05:09.042 +0000 UTC Wed Wednesday Jan January PM %Q %" == formatted)

# 5. Sub-second precision, calendar math, offsets
dt_ms = datetime.from_timestamp_ms(1736942400123, True)
assert(dt_ms.millisecond == 123 and dt_ms.iso_ms() == "2025-01-15T12:00:00.123Z")
assert(dt_ms.add_ms(877).millisecond == 0 and dt_ms.add_ms(877).second == 1)
assert(dt_ms.add_ms(500).diff_ms(dt_ms) == 500)
assert(dt_ms.add_ms(1) > dt_ms)

jan31 = datetime.of(2025, 1, 31, 10, 0, 0, True)
assert(jan31.add_months(1).date_str() == "2025-02-28")
leap_feb = datetime.of(2024, 2, 29, 10, 0, 0, True)
assert(leap_feb.add_years(1).date_str() == "2025-02-28")
assert(jan31.add_weeks(1).date_str() == "2025-02-07")
assert(jan31.month_name() == "January" and datetime.day_of_year(2024, 3, 1) == 61)
assert(jan31.start_of_day().iso_ms() == "2025-01-31T00:00:00.000Z")
assert(jan31.end_of_day().iso_ms() == "2025-01-31T23:59:59.999Z")
assert(jan31.replace(day=15, millisecond=250).iso_ms() == "2025-01-15T10:00:00.250Z")
iw_y, iw_w = datetime.of(2025, 1, 1, 0, 0, 0, True).iso_week()
assert(iw_y == 2025 and iw_w == 1)

jst = dt_ms.with_offset(540)
assert(jst.hour == 21 and jst.offset_str() == "+09:00" and jst.rfc3339() == "2025-01-15T21:00:00.123+09:00")
assert(jst.to_utc().timestamp_ms() == dt_ms.timestamp_ms())

# 6. parse_iso, strptime, rfc2822
p1 = datetime.parse_iso("2025-01-15t12:30:45.5+09:00")
assert(p1.millisecond == 500 and p1.tz_offset_min == 540 and p1.rfc3339() == "2025-01-15T12:30:45.500+09:00")
p2 = datetime.parse_iso("2025-01-15")
assert(p2.date_str() == "2025-01-15" and p2.hour == 0)
assert(datetime.try_parse_iso("2025-02-30T00:00:00Z").is_err())

sp1 = datetime.strptime("2025/01/15 02:05:09 PM", "%Y/%m/%d %I:%M:%S %p")
assert(sp1.hour == 14 and sp1.minute == 5 and sp1.second == 9)
sp2 = datetime.strptime("15 Jan 2025 12:30:00 +0900", "%d %b %Y %H:%M:%S %z")
assert(sp2.tz_offset_min == 540 and sp2.month == 1)
assert(datetime.try_strptime("bad", "%Y-%m-%d").is_err())

r2822 = datetime.of(2025, 1, 15, 12, 30, 45, True).rfc2822()
assert(r2822 == "Wed, 15 Jan 2025 12:30:45 GMT")
assert(datetime.parse_rfc2822(r2822).iso() == "2025-01-15T12:30:45Z")
assert(datetime.try_parse_rfc2822("not a date").is_err())

print("stdlib_time_and_datetime_hardening ok")
"@ "stdlib_time_and_datetime_hardening ok"

# std/collections
Run-Inline "stdlib_collections" @"
import collections

# 1. Deque
dq = collections.deque_from([1, 2, 3])
dq.push_front(0)
dq.push_back(4)
assert(dq.len() == 5 and dq[0] == 0 and dq[-1] == 4)
dq[1] = 10
assert(dq.pop_front() == 0 and dq.pop_back() == 4 and dq.to_list() == [10, 2, 3])
dq.rotate(1)
assert(dq.to_list() == [3, 10, 2])
dq.rotate(-1)
assert(dq.to_list() == [10, 2, 3])
bdq = collections.deque[int](3)
bdq.extend([1, 2, 3, 4, 5])
assert(bdq.to_list() == [3, 4, 5])

# 2. MinHeap & MaxHeap
mh = collections.min_heap[int]()
for x in [5, 1, 4, 2, 3]
    mh.push(x)
end
assert(mh.peek() == 1 and mh.to_sorted_list() == [1, 2, 3, 4, 5])
assert(mh.push_pop(6) == 1 and mh.peek() == 2)
xh = collections.max_heap[int]()
for x in [1, 5, 2, 4, 3]
    xh.push(x)
end
assert(xh.peek() == 5 and xh.to_sorted_list() == [5, 4, 3, 2, 1])

# 3. PriorityQueue (FIFO tie-breaking)
pq = collections.priority_queue[str]()
pq.push(2, "b1")
pq.push(1, "a1")
pq.push(2, "b2")
pq.push(1, "a2")
assert(pq.pop() == "a1" and pq.pop() == "a2")
p_val, item_val = pq.pop_with_priority()
assert(p_val == 2 and item_val == "b1" and pq.pop() == "b2")

# 4. LruCache
lru = collections.lru_cache[str, int](2)
lru.put("a", 1)
lru.put("b", 2)
assert(lru.get("a") == 1) # "a" is now MRU, "b" is LRU
lru.put("c", 3) # evicts "b"
assert(lru.get("b") == None and lru.peek("c") == 3)
assert(lru.keys() == ["c", "a"] and lru.hits() == 1 and lru.misses() == 1)
assert(lru.remove("a") and not lru.contains("a"))

# 5. Counter
cnt = collections.counter_from(["a", "b", "a", "c", "a", "b"])
assert(cnt.get("a") == 3 and cnt.get("z") == 0 and cnt.total() == 6)
mc = cnt.most_common(2)
mk0, mv0 = mc[0]
assert(mk0 == "a" and mv0 == 3)
cnt.sub("b", 2)
assert(not cnt.contains("b"))

# 6. DefaultDict
dd = collections.default_dict[str, int](fn() -> int => 100)
assert(dd.peek("x") == None)
assert(dd["x"] == 100)
dd["x"] = 250
assert(dd.get("x") == 250 and dd.len() == 1)

# 7. OrderedSet
oset = collections.ordered_set_from(["x", "y", "x", "z"])
assert(oset.to_list() == ["x", "y", "z"] and oset.first() == "x" and oset.last() == "z")
oset2 = collections.ordered_set_from(["y", "w"])
assert(oset.union(oset2).to_list() == ["x", "y", "z", "w"])
assert(oset.intersection(oset2).to_list() == ["y"])
assert(oset.difference(oset2).to_list() == ["x", "z"])

# 8. BitSet
bs = collections.bit_set()
bs.set(0)
bs.set(65)
bs.set(130)
assert(bs.test(0) and bs.test(65) and bs.test(130) and not bs.test(64))
assert(bs.count() == 3 and bs.to_list() == [0, 65, 130])
bs.toggle(65)
assert(not bs.test(65) and bs.count() == 2)
bs2 = collections.bit_set()
bs2.set(130)
bs2.set(200)
assert(bs.intersection(bs2).to_list() == [130])

# 9. Trie
tr = collections.trie()
tr.insert("apple", "fruit")
tr.insert("app", "soft")
tr.insert("apricot", "fruit2")
tr.insert("banana", "yellow")
assert(tr.contains("app") and tr.get("apple") == "fruit" and tr.starts_with("apr"))
pref = tr.keys_with_prefix("app")
assert(len(pref) == 2 and tr.remove("app") and not tr.contains("app") and tr.len() == 3)

print("stdlib_collections ok")
"@ "stdlib_collections ok"

# std/log
Run-Inline "stdlib_log" @"
import log
import json
import fs
import path
import os
import thread

# 1. Levels
assert(log.level_name(log.WARN) == "WARN")
assert(log.parse_level("debug") == log.DEBUG and log.parse_level("unknown", log.ERROR) == log.ERROR)

# 2. Memory sink (text + JSON + filtering + child context)
ms_txt = log.memory_sink(log.INFO, False)
ms_json = log.memory_sink(log.WARN, True)
lg = log.new("srv", log.INFO)
lg.add_sink(ms_txt)
lg.add_sink(ms_json)

lg.debug("ignored")
f1: dict[str, str] = {}
f1["user"] = "alice smith"
lg.info("login", f1)
child = lg.child("auth").with_field("req", "r-42")
child.warn("slow", None)

assert(ms_txt.count() == 2 and ms_json.count() == 1)
assert("user=\"alice smith\"" in ms_txt.lines()[0])
parsed = json.parse(ms_json.lines()[0])
assert(json.get_str(parsed, "level") == "WARN" and json.get_str(parsed, "logger") == "srv.auth")

# 3. Timed + callback sink
cb_msgs: list[str] = []
def _on_rec(r: log.Record) -> void
    cb_msgs.append(r.message)
end
lg2 = log.new("t", log.INFO)
lg2.add_sink(log.callback_sink(_on_rec, log.INFO))
_ms = lg2.timed("work", fn() => thread.sleep_ms(1))
assert(len(cb_msgs) == 1 and cb_msgs[0] == "work")

# 4. File sink with rotation
log_dir = path.join(fs.temp_dir(), "newpy_log_test")
_ = fs.remove_all(log_dir)
_ = fs.mkdir_all(log_dir)
log_path = path.join(log_dir, "app.log")
fl = log.new("file", log.INFO)
fl.add_sink(log.file_sink(log_path, False, log.INFO, 80, 2))
for i in range(6)
    fl.info(f"line number {i} padding for rotation")
end
assert(fs.exists(log_path) and fs.exists(f"{log_path}.1"))
_ = fs.remove_all(log_dir)

# 5. Thread-safe concurrent logging
ms_conc = log.memory_sink(log.INFO, False)
clg = log.new("conc", log.INFO)
clg.add_sink(ms_conc)
def _log_worker() -> void
    for i in range(25)
        clg.info("tick")
    end
end
ts = thread.spawn_all([_log_worker, _log_worker, _log_worker, _log_worker])
_codes = thread.join_all(ts)
assert(ms_conc.count() == 100)

# 6. Env configuration
os.setenv("NP_TEST_LOG_LVL", "ERROR")
_dlg = log.configure_from_env("NP_TEST_LOG_LVL", log.INFO)
assert(log.default_logger().get_level() == log.ERROR)

print("stdlib_log ok")
"@ "stdlib_log ok"

# std/encoding + std/os hardening & upgrades
Run-Inline "stdlib_encoding_and_os_hardening" @"
import encoding
import os
import fs
import path

# 1. std/encoding: strict base64 padding, CSPRNG, hashes, checksums, KDFs, base32, URL, HTML
assert(encoding.try_base64_decode("AA==AAAA").is_err())
assert(encoding.try_base64_decode("AA=A").is_err())
raw_bin = b"\x00\x01\x02\xff\xfe"
assert(encoding.base64_decode(encoding.base64_encode(raw_bin)) == raw_bin)
assert(encoding.base64url_decode(encoding.base64url_encode(raw_bin)) == raw_bin)

r1 = encoding.random_bytes(32)
r2 = encoding.random_bytes(32)
assert(len(r1) == 32 and r1 != r2)
assert(len(encoding.token_hex(16)) == 32 and len(encoding.token_urlsafe(24)) > 0)

assert(encoding.sha256_str("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")
assert(encoding.sha512_str("abc") == "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f")
assert(encoding.sha1_str("abc") == "a9993e364706816aba3e25717850c26c9cd0d89d")
assert(encoding.md5_str("abc") == "900150983cd24fb0d6963f7d28e17f72")
assert(encoding.crc32_str("123456789") == 3421780262) # 0xCBF43926
assert(encoding.fnv1a_64_str("") != 0)
assert(len(encoding.hmac_sha512_str("key", "msg")) == 128)

tmp_f = path.join(fs.temp_dir(), "np_enc_hash_test.bin")
fs.write_text(tmp_f, "abc")
assert(encoding.sha256_file(tmp_f) == encoding.sha256_str("abc"))
assert(encoding.sha512_file(tmp_f) == encoding.sha512_str("abc"))
_ = fs.try_remove(tmp_f)

# RFC 6070 PBKDF2-HMAC-SHA256
assert(encoding.pbkdf2_hmac_sha256_str("password", "salt", 1, 32) == "120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b")
# RFC 5869 HKDF-SHA256
ikm = encoding.hex_decode("0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b")
salt = encoding.hex_decode("000102030405060708090a0b0c")
info = encoding.hex_decode("f0f1f2f3f4f5f6f7f8f9")
assert(encoding.hkdf_sha256_hex(ikm, salt, info, 42) == "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865")

assert(encoding.constant_time_eq("secret", "secret") and not encoding.constant_time_eq("secret", "secreX"))
assert(encoding.constant_time_eq_bytes(b"\x00\x01", b"\x00\x01") and not encoding.constant_time_eq_bytes(b"\x00\x01", b"\x00\x02"))

assert(encoding.base32_encode(b"foobar") == "MZXW6YTBOI======")
assert(encoding.base32_decode("MZXW6YTBOI======") == b"foobar")
assert(encoding.try_base32_decode("!!!").is_err())

assert(encoding.url_encode("hello world! café", True) == "hello+world%21+caf%C3%A9")
assert(encoding.url_decode("hello+world%21+caf%C3%A9", True) == "hello world! café")
assert(encoding.html_escape("<a href=\"x\">a & b</a>") == "&lt;a href=&quot;x&quot;&gt;a &amp; b&lt;/a&gt;")
assert(encoding.html_unescape("&lt;a&gt; &amp; &quot;b&quot;") == "<a> & \"b\"")

# 2. std/os: UTF-8 env, empty env vs unset, environ(), expand_vars, process info, which, TempEnv, TempCwd
assert(os.setenv("NP_OS_U8", "café 日本語"))
assert(os.has_env("NP_OS_U8") and os.getenv("NP_OS_U8") == "café 日本語")
assert(os.setenv("NP_OS_EMPTY", ""))
assert(os.has_env("NP_OS_EMPTY") and os.getenv("NP_OS_EMPTY") == "")
assert(os.unsetenv("NP_OS_EMPTY") and not os.has_env("NP_OS_EMPTY") and os.getenv("NP_OS_EMPTY") == None)

env_map = os.environ()
assert("NP_OS_U8" in env_map and env_map["NP_OS_U8"] == "café 日本語")
assert(os.unsetenv("NP_OS_U8"))

assert(os.setenv("NP_OS_FLT", "3.25"))
assert(os.getenv_float("NP_OS_FLT", 0.0) == 3.25)
assert(os.setenv("NP_OS_LST", "a, b , c"))
assert(os.getenv_list("NP_OS_LST") == ["a", "b", "c"])
assert(os.expand_vars("`${NP_OS_FLT}-`${NP_OS_MISSING_99:-fallback}") == "3.25-fallback")
_u1 = os.unsetenv("NP_OS_FLT")
_u2 = os.unsetenv("NP_OS_LST")

assert(os.ppid() > 0 and len(os.exe_path()) > 0 and len(os.hostname()) > 0)
assert(len(os.config_dir()) > 0 and len(os.cache_dir()) > 0 and len(os.data_dir()) > 0)
sys_tool = "cmd" if os.is_windows() else "sh"
assert(os.which(sys_tool) != None and os.which("definitely_no_such_bin_xyz_999") == None)

with os.temp_env("NP_TEMP_ENV_K", "inside")
    assert(os.getenv("NP_TEMP_ENV_K") == "inside")
end
assert(not os.has_env("NP_TEMP_ENV_K"))

orig_cwd = os.getcwd()
sub_dir = path.join(fs.temp_dir(), "np_os_cwd_café")
_mk = fs.mkdir_all(sub_dir)
with os.temp_cwd(sub_dir)
    assert(os.getcwd() != orig_cwd)
end
assert(os.getcwd() == orig_cwd)
_rm = fs.remove_all(sub_dir)

print("stdlib_encoding_and_os_hardening ok")
"@ "stdlib_encoding_and_os_hardening ok"

Run-Inline "stdlib_url" @"
import url

def main()
    # Percent-encoding
    assert(url.encode_component("hello world!") == "hello%20world%21")
    assert(url.decode_component("hello%20world%21") == "hello world!")
    assert(url.encode_form("a b+c") == "a+b%2Bc")
    assert(url.decode_form("a+b%2Bc") == "a b+c")
    assert(url.encode_path("/foo bar/baz qux") == "/foo%20bar/baz%20qux")

    # Full URL parsing
    u = url.parse("https://user:p%40ss@Example.COM:8443/a/b/../c?x=1&y=2&x=3#sec")
    assert(u.scheme == "https")
    assert(u.username == "user")
    assert(u.password == "p@ss")
    assert(u.has_password == True)
    assert(u.host == "Example.COM")
    assert(u.port == 8443)
    assert(u.effective_port() == 8443)
    assert(u.default_port() == 443)
    assert(u.is_absolute() == True)
    assert(u.is_relative() == False)
    assert(u.path == "/a/b/../c")
    assert(u.query == "x=1&y=2&x=3")
    assert(u.fragment == "sec")
    assert(u.origin() == "https://example.com:8443")
    assert(u.host_port() == "Example.COM:8443")
    assert(u.request_target() == "/a/b/../c?x=1&y=2&x=3")

    # Normalization
    nu = u.normalize()
    assert(nu.scheme == "https")
    assert(nu.host == "example.com")
    assert(nu.path == "/a/c")
    assert(url.normalize_url("HTTP://Example.COM:80") == "http://example.com/")

    # IPv6 host literal
    v6 = url.parse("http://[::1]:8080/api")
    assert(v6.host == "[::1]")
    assert(v6.port == 8080)
    assert(v6.path == "/api")

    # Error cases
    assert(url.try_parse("http://[::1").is_err())
    assert(url.try_parse("http://example.com:99999").is_err())
    assert(url.is_valid("https://example.com/ok") == True)
    assert(url.is_valid("http://[::1") == False)

    # Relative resolution (RFC 3986)
    base = "http://a/b/c/d;p?q"
    assert(url.join(base, "g") == "http://a/b/c/g")
    assert(url.join(base, "./g") == "http://a/b/c/g")
    assert(url.join(base, "/g") == "http://a/g")
    assert(url.join(base, "../g") == "http://a/b/g")
    assert(url.join(base, "../../g") == "http://a/g")
    assert(url.join(base, "?y") == "http://a/b/c/d;p?y")
    assert(url.join(base, "#s") == "http://a/b/c/d;p?q#s")
    assert(url.join(base, "//g") == "http://g")

    # QueryParams
    qp = url.parse_query("?b=2&a=1&b=3")
    assert(qp.len() == 3)
    assert(qp.get("b") == "2")
    assert(qp.get_or("missing", "def") == "def")
    assert(qp.get_all("b") == ["2", "3"])
    assert(qp.has("a") == True)
    assert(qp.keys() == ["b", "a"])
    qp.set("a", "10")
    assert(qp.get("a") == "10")
    qp.sort()
    assert(qp.encode() == "a=10&b=2&b=3")
    assert(qp.remove("b") == 2)
    assert(qp.len() == 1)

    # Builders & same_origin
    u2 = url.parse("https://example.com/v1").with_path("/v2").with_query("k=v").with_fragment("top")
    assert(u2.to_str() == "https://example.com/v2?k=v#top")
    assert(u2.same_origin(url.parse("https://EXAMPLE.COM:443/other")) == True)
    assert(u2.same_origin(url.parse("http://example.com/other")) == False)

    # file:// helpers
    fu = url.from_file_path("C:\\Users\\test\\my file.txt")
    assert(fu.to_str() == "file:///C:/Users/test/my%20file.txt")
    fp_res = url.to_file_path(fu)
    assert(fp_res.is_ok())
    assert(fp_res.unwrap() == "C:/Users/test/my file.txt")

    print("stdlib_url ok")
end
"@ "stdlib_url ok"

Run-Inline "generic_field_class_order_reallocation" @"
class Box[T]
    val: T
    def __init__(self, v: T)
        self.val = v
    end
end

enum Maybe[T]
    Just(T)
    Nothing
end

class Holder
    b: Box[int]
    def __init__(self, x: int)
        self.b = Box[int](x)
    end
end

enum Wrap
    Some(Maybe[int])
end

class D1
    x: int
end
class D2
    x: int
end
class D3
    x: int
end
class D4
    x: int
end
class D5
    x: int
end
class D6
    x: int
end
class D7
    x: int
end
class D8
    x: int
end
class D9
    x: int
end
class D10
    x: int
end
class D11
    x: int
end
class D12
    x: int
end
class D13
    x: int
end
class D14
    x: int
end
class D15
    x: int
end
class D16
    x: int
end

enum E1
    A
end
enum E2
    A
end
enum E3
    A
end
enum E4
    A
end
enum E5
    A
end
enum E6
    A
end
enum E7
    A
end
enum E8
    A
end

def main() -> void
    h = Holder(42)
    assert(h.b.val == 42)
    w = Wrap.Some(Maybe[int].Just(99))
    match w
        case Wrap.Some(m)
            match m
                case Maybe.Just(v)
                    assert(v == 99)
                case Maybe.Nothing
                    assert(False)
            end
    end
    print("generic_field_class_order_reallocation ok")
end
"@ "generic_field_class_order_reallocation ok"

# Mini-IDE unit tests (mini_ide/tests/*_test.np)
foreach ($mtest in @("basic_test.np", "terminal_test.np", "welcome_and_palettes_test.np", "state_and_config_test.np", "git_and_lsp_edits_test.np", "watch_test.np", "workspace_symbols_test.np", "dialogs_layout_test.np", "lsp_m52_test.np", "m64_modules_test.np", "plugins_test.np", "debug_test.np")) {
    $tlabel = "mini_ide/tests/$mtest"
    if (Test-MatchesFilter $tlabel) {
        Write-Host -NoNewline "Test: $tlabel ..."
        if ($mtest -eq "plugins_test.np") {
            foreach ($pname in @("style_linter", "text_tools", "todo_scanner")) {
                $pBinDir = Join-Path $Root "mini_ide\plugins\$pname\bin"
                New-Item -ItemType Directory -Force -Path $pBinDir | Out-Null
                $pExe = Join-Path $pBinDir "$pname.exe"
                & $Compiler (Join-Path $Root "mini_ide\plugins\$pname\src\main.np") -O0 -o $pExe | Out-Null
                if ($LASTEXITCODE -ne 0) {
                    Write-Host " FAIL ($pname build failed with exit $LASTEXITCODE)" -ForegroundColor Red
                    $Failed++
                    continue
                }
            }
        }
        $mexe = Join-Path $TmpDir ("mini_ide_" + [System.IO.Path]::GetFileNameWithoutExtension($mtest) + ".exe")
        & $Compiler (Join-Path $Root "mini_ide\tests\$mtest") -I (Join-Path $Root "mini_ide\src") -O0 -o $mexe --run | Out-Null
        if ($LASTEXITCODE -eq 0) {
            Write-Host " PASS" -ForegroundColor Green
            $Passed++
        } else {
            Write-Host " FAIL (exit $LASTEXITCODE)" -ForegroundColor Red
            $Failed++
        }
    }
}

if ($Skipped -gt 0) {
    Write-Host "=== Summary: $Passed passed, $Failed failed, $Skipped skipped ===" -ForegroundColor Cyan
} else {
    Write-Host "=== Summary: $Passed passed, $Failed failed ===" -ForegroundColor Cyan
}
if ($Failed -gt 0) {
    exit 1
}
