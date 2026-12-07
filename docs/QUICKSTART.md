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

p = cli.CliParser()
p.flag("lines", "l", "Only print line count")
p.option("ext", "e", ".txt", "Filter extension")
res = p.parse(sys.args())

if len(res.positionals) == 0
    print(p.usage("wordcount"))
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
    conn.execute("CREATE TABLE users (id INTEGER PRIMARY KEY, name TEXT, score INT)")
    conn.execute("INSERT INTO users (name, score) VALUES ('Alice', 95)")
    conn.execute("INSERT INTO users (name, score) VALUES ('Bob', 88)")

    total = conn.scalar_int("SELECT COUNT(*) FROM users")
    top = conn.scalar_str("SELECT name FROM users ORDER BY score DESC LIMIT 1")
    print(f"Users: {total}, Top scorer: {top}")
end
```

## 5. Error Handling Pipelines (`std/err` `Result[T, E]`)

```python
import fs
import json

# Chain fallible operations across types with polymorphic and_then / map:
summary = fs.try_read_text("config.json").and_then(fn(s) => json.try_parse(s)).map(fn(j) => json.stringify(j))

if summary.is_ok()
    print("Loaded:", summary.unwrap())
else
    print("Fallback:", summary.unwrap_or("{}"))
end
```

## 6. Native Win32 Desktop GUI (`std/gui`)

```python
import gui

win = gui.Window("NewPy Counter", 360, 180)
win.center_on_screen()

clicks = [0]
lbl = win.label("Click the button below", 0, 0, 300, 28)
on_click = fn() -> void
    clicks[0] = clicks[0] + 1
    lbl.set_text(f"Clicked {clicks[0]} times")
end
btn = win.button_fn("Click Me", 0, 0, 120, 34, on_click)
win.set_tooltip(btn.hwnd(), "Increment the counter")

layout = gui.VBox(padding=20, gap=12, justify="center")
layout.add(lbl.hwnd(), height=28)
layout.add(btn.hwnd(), width=140, height=34, align="start")
win.set_vbox(layout)
win.run()
```

`*_fn` callbacks (`button_fn`, `slider_fn`, `item_fn`, `set_timer_fn`, `on_close_fn`, `on_submit_fn`, `on_change_fn`) are backed by an unlimited C-dispatched closure pool—no manual `fn_ptr()` boilerplate required.

Build as a console-free Windows GUI executable:

```powershell
newpyc counter.np --windows -o counter.exe
```

## 7. Image Processing (`std/image`)

```python
import image

img = image.new(320, 180, 24, 28, 36, 255)
img.fill_rect(20, 20, 120, 120, 59, 130, 246, 255)
img.draw_circle(220, 90, 50, 34, 197, 94, 220, True)
img.draw_text(24, 148, "Hello from NewPy!", "Segoe UI", 18, 255, 255, 255, 255)
img.save("demo.png")
img.close()
```

## 8. Useful CLI Commands

| Command | Description |
| :--- | :--- |
| `newpyc run app.np` | Compile and run a file (incremental cache) |
| `newpyc new <name> [--cli\|--gui\|--lib]` | Create a new project from a CLI, Win32 GUI, or DLL template |
| `newpyc add <name> --path <dir>` / `--git <url>` | Add local path or git (`--tag`) dependency to `newpy.toml` |
| `newpyc remove` / `deps [--fetch]` | Remove a dependency or list/fetch/update resolved dependencies |
| `newpyc build [folder] [--release] [--force]` | Build project defined in `newpy.toml` (`--release` uses `-O2 --no-trace`) |
| `newpyc install [folder] [--dir <path>]` | Build release binary and install to PATH bin dir |
| `newpyc test [folder] [filter] [--parallel|-j N] [--list]` | Run (optionally in isolated parallel workers) or list project tests |
| `newpyc clean [folder] [--all]` | Remove `target/` (and `.newpy/` dep cache with `--all`) |
| `newpyc lsp` / `newpyc dap` | Native LSP or DAP debugger (auto-compiles `.np`, powers VS Code `F5` & Mini-IDE) |
| `newpyc fmt app.np` | Format NewPy source code in place |
| `newpyc doc <module>` | Print stdlib module documentation |
| `newpyc repl` | Start interactive REPL |
| `newpyc doctor` | Check compiler, `std/`, runtime, and linker toolchain |
| `newpyc check [file\|folder]` | Type-check a file or `newpy.toml` project + tests |
| `newpyc run --watch app.np` | Re-run automatically when `.np` files change |
| `newpyc --check --json app.np` | Machine-readable diagnostics |

## 9. Idiomatic Stdlib Patterns (`impl Json`/`Toml`, `with`, `try_*`)

```ruby
import json
import thread
import datetime

cfg = json.try_parse("{\"port\": 8080, \"host\": \"127.0.0.1\"}").unwrap()
print(cfg.get_str("host"), cfg.get_int("port"))

mu = thread.Mutex()
with mu.guard() as _
    print(datetime.try_parse_iso("2026-12-07T10:00:00Z").unwrap())
end
```

See [STDLIB.md](STDLIB.md) for the full standard library API reference and [GUI_LAYOUTS.md](GUI_LAYOUTS.md) for the `std/gui` layout guide (`VStack`/`HStack` & `VBox`/`HBox`/`GridLayout`).
