# NewPy VS Code Extension & LSP

Zero-dependency VS Code extension for **NewPy (`.np`)**, powered by the built-in native `newpyc lsp` language server.

## Features
- Syntax highlighting (`syntaxes/newpy.tmLanguage.json`) for keywords, `end` blocks, types, raw/f/bytes/multiline strings, classes, structs, enums, and built-ins
- Live diagnostics on open/save powered by `newpyc --check --json`
- Hover signatures for built-ins and local `def` / `class` / `struct` / `enum` declarations
- Go-to-definition (`F12`) and completions for stdlib modules, built-ins, and local symbols
- Command palette: **NewPy: Run Current File**
- Powered by the native stdio LSP server (`newpyc lsp`) — also directly usable in Neovim / Helix / Emacs

## Quick Install (VS Code)
Copy or symlink `editors/vscode` into `~/.vscode/extensions/newpy-lang` (no `npm install` required), or open `editors/vscode` in VS Code and press **F5**.
