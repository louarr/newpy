# NewPy GUI Layouts Guide (`std/gui`)

`std/gui` provides two tiers of layout helpers depending on whether your window is **fixed-size** or **resizable**:

| Helper | Type | Best For | 
| ----- | ----- | ----- | 
| `VStack` / `HStack` | Static placement cursors | Simple fixed-size forms, toolbars, and quick scripts | 
| `VBox` / `HBox` / `GridLayout` | Dynamic layout managers | Resizable windows and dialogs with live `WM_SIZE` reflow, weights, spacers, alignment, and spans | 

## 1. Static Placement Cursors: `VStack` and `HStack`

`VStack` and `HStack` track a running `(x, y)` cursor so you can place controls sequentially without manually recalculating coordinates when you add or reorder widgets.

### API Reference

* **`gui.VStack(x: int = 16, y: int = 16, gap: int = 8)`**

  * `stack.x` — fixed horizontal origin

  * `stack.next_y(height: int) -> int` — returns the current `y`, then advances `stack.y` by `height + gap`

* **`gui.HStack(x: int = 16, y: int = 16, gap: int = 8)`**

  * `stack.y` — fixed vertical origin

  * `stack.next_x(width: int) -> int` — returns the current `x`, then advances `stack.x` by `width + gap`

### Vertical Form with `VStack`

```
import gui

win = gui.Window("VStack Form", width=360, height=220)
win.set_theme("dark")

col = gui.VStack(x=16, y=16, gap=10)

win.label("Username:", col.x, col.next_y(20), w=310, h=20)
in_user = win.input("", col.x, col.next_y(26), w=310, h=26)
win.checkbox("Remember me", col.x, col.next_y(24), w=180, h=24, checked=True)
win.button("Sign In", col.x, col.next_y(30), w=110, h=30)

win.run()

```

### Horizontal Button Row with `HStack`

```
import gui

win = gui.Window("HStack Toolbar", width=420, height=120)
win.set_theme("dark")

row = gui.HStack(x=16, y=24, gap=8)

win.button("New", row.next_x(80), row.y, w=80, h=28)
win.button("Open", row.next_x(80), row.y, w=80, h=28)
win.button("Save", row.next_x(80), row.y, w=80, h=28)
win.button("Close", row.next_x(80), row.y, w=80, h=28)

win.run()

```

### Combining `VStack` and `HStack`

Grab a vertical slot from `VStack` and pass its `y` into an `HStack` for a bottom button row:

```
import gui

win = gui.Window("Combined VStack + HStack", width=380, height=210)
win.set_theme("dark")

col = gui.VStack(x=16, y=16, gap=10)

win.label("Project Name:", col.x, col.next_y(20), w=330, h=20)
in_name = win.input("my_app", col.x, col.next_y(26), w=330, h=26)

btn_y = col.next_y(30)
row = gui.HStack(x=col.x, y=btn_y, gap=8)
win.button("Create", row.next_x(96), row.y, w=96, h=30)
win.button("Cancel", row.next_x(96), row.y, w=96, h=30)

win.run()

```

## 2. Dynamic Layout Managers: `VBox`, `HBox`, and `GridLayout`

When your window or dialog is resizable, use `VBox`, `HBox`, and `GridLayout` with `win.set_vbox(...)`, `win.set_hbox(...)`, or `win.set_grid(...)`. They compute `(x, y, w, h)` bounds dynamically on initial display and on every `WM_SIZE` resize event, with automatic resize-callback cleanup for both modal and modeless windows.

```
import gui

win = gui.Window("Resizable Settings Form", width=540, height=340)
win.set_theme("dark")

title = win.label("Server Settings", 0, 0, 100, 24)
lbl_host = win.label("Host:", 0, 0, 80, 24)
in_host = win.input("127.0.0.1", 0, 0, 200, 26)
btn_ok = win.button("Save", 0, 0, 90, 28)
btn_cancel = win.button("Cancel", 0, 0, 90, 28)

form = gui.GridLayout(1, 2, padding=0, hgap=10, vgap=8)
form.set_col_fixed(0, 80).set_col_weight(1, 1)
form.set_row_fixed(0, 28)
form.add(lbl_host.handle, 0, 0)
form.add(in_host.handle, 0, 1)

buttons = gui.HBox(padding=0, gap=8)
buttons.add_spacer(weight=1)
buttons.add(btn_ok.handle, width=96, height=30)
buttons.add(btn_cancel.handle, width=96, height=30)

root = gui.VBox(padding=16, gap=12)
root.add(title.handle, height=28)
root.add_grid(form, weight=1)
root.add_hbox(buttons, height=32)

win.set_vbox(root)
win.run()

```

See `examples/layout_managers_demo.np` for a complete runnable example.

### Justification, Min/Max Constraints, Margins & Visibility

`VBox` and `HBox` support Flexbox-style spacing, alignment, and constraints:

- **Main-axis justification** (`justify` / `set_justify(mode)`):
  - `"start"` (default), `"center"`, `"end"`, `"space-between"`, `"space-around"`, `"space-evenly"`
- **Cross-axis default alignment** (`align_items` / `set_align_items(align)`):
  - `"stretch"` (default), `"start"`, `"center"`, `"end"` (overridable per item with `align=...`)
- **Min/Max flex constraints** (`min_width`/`max_width` on `HBox`, `min_height`/`max_height` on `VBox`, `set_col_min`/`set_col_max` and `set_row_min`/`set_row_max` on `GridLayout`):
  - Clamped flex items automatically redistribute leftover space to unclamped siblings.
- **Per-item margins & dynamic spacing**:
  - Pass `margin=4` on any `add(...)` call, or adjust spacing with `set_gap(px)` / `set_gaps(hgap, vgap)` / `set_padding(l, t, r, b)`.
- **Grid cell alignment**:
  - `grid.add(ctrl, row, col, width=80, height=24, halign="end", valign="center")`
- **Collapsible visibility**:
  - `layout.set_visible("tag", False)` hides the control and collapses its space and gap on the next `apply(...)`.

```newpy
# Centered button bar + sidebar clamped between 160px and 260px
toolbar = gui.HBox(padding=8, gap=10, justify="space-between", align_items="center")
toolbar.add(btn_back.handle, width=72, height=28)
toolbar.add(btn_next.handle, width=72, height=28)

split = gui.HBox(padding=0, gap=8)
split.add(sidebar.handle, weight=1, min_width=160, max_width=260)
split.add(editor.handle, weight=3)
```
