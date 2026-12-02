# 5. Markdown Documentation Support

The **NewPy Help Viewer** includes a built-in pure-NewPy *Markdown-to-HTML* converter, so you can browse both `.html` and `.md` files side-by-side!

## Supported Markdown Features

- Headings (`#`, `##`, `###`)
- **Bold text**, *italic text*, and `inline_code()` spans
- Clickable links like [Back to Handbook Home](index.html) or [Native GUI Reference](03_gui.html)
- Bullet lists and callout blockquotes
- Fenced code blocks

> You can open any project folder (even one containing `README.md` or `docs/*.md`) using **File -> Open Help Folder...**!

## Sample Code Block

```newpy
import gui

win = gui.Window("Quick Docs", width=800, height=560)
hl = win.html_lite(0, 0, 800, 560)
win.fill(hl.hwnd())
hl.set_html("<h1>Hello Docs!</h1>")
win.run()
```

---

Try searching for `DockHost`, `SQLite`, or `Markdown` in the **Search** tab on the left!
