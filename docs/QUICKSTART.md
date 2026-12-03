# NewPy Quickstart & Cookbook

NewPy is a statically typed, type-inferred Python-like language (`end`-delimited blocks, no colons) that compiles to native executables via LLVM + MSVC.

## 1. Install & First Program

```powershell
# Run a one-liner
newpyc -e 'print("Hello from NewPy!")'

# Create a new project
newpyc init myapp
cd myapp
newpyc run
```

## 2. CLI Tool (`std/cli` + `std/fs`)

```python
import cli
import fs
import sys

p = cli.Parser("wordcount", "Count lines and words in a file")
p.flag("lines", "l", "Only print line count")
p.option("ext", "e", "Filter extension", ".txt")
res = p.parse(sys.args())

if len(res.positionals) == 0
    print(p.usage())
    sys.exit(1)
end

text = fs.read_text(res.positionals[0])
lines = text.splitlines()
if res.has("lines")
    print(f"Lines: {len(lines)}")
else
    print(f"Lines: {len(lines)}, Chars: {len(text)}")
end
```

## 3. HTTP & JSON Script (`std/http` + `std/json`)

```python
import http
import json

resp = http.get("https://httpbin.org/json")
if resp.status == 200
    data = json.parse(resp.body)
    print(f"Status {resp.status}, received {len(resp.body)} bytes")
else
    print(f"HTTP error: {resp.status}")
end
```

## 4. SQLite App (`std/db`)

```python
import db

with db.open(":memory:") as conn
    conn.exec("CREATE TABLE users (id INTEGER PRIMARY KEY, name TEXT, score INT)")
    conn.exec("INSERT INTO users (name, score) VALUES ('Alice', 95)")
    conn.exec("INSERT INTO users (name, score) VALUES ('Bob', 88)")

    total = conn.scalar_int("SELECT COUNT(*) FROM users")
    top = conn.scalar_str("SELECT name FROM users ORDER BY score DESC LIMIT 1")
    print(f"Users: {total}, Top scorer: {top}")
end
```

## 5. Native Win32 Desktop GUI (`std/gui`)

```python
import gui

clicks = 0

def on_click()
    global clicks
    clicks = clicks + 1
    lbl.set_text(f"Clicked {clicks} times")
end

win = gui.Window("NewPy Counter", 360, 180)
win.center()
lbl = win.label("Click the button below", 24, 24, 300, 28)
btn = win.button("Click Me", 24, 68, 120, 34, fn_ptr(on_click))
btn.set_tooltip("Increment the counter")
win.run()
```

Build as a console-free Windows GUI executable:

```powershell
newpyc counter.np --windows -o counter.exe
```

## 6. Useful CLI Commands

| Command | Description |
| :--- | :--- |
| `newpyc run app.np` | Compile and run a file (incremental cache) |
| `newpyc build` | Build project defined in `newpy.toml` |
| `newpyc test [filter]` | Run project tests |
| `newpyc fmt app.np` | Format NewPy source code in place |
| `newpyc doc <module>` | Print stdlib module documentation |
| `newpyc repl` | Start interactive REPL |
| `newpyc --check --json app.np` | Machine-readable diagnostics |

See [STDLIB.md](STDLIB.md) for the full standard library API reference.
