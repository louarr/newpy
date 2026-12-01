# NewPy VS Code Extension & LSP

Zero-dependency VS Code extension and standalone stdio LSP server for **NewPy (`.np`)**.

## Features
- Syntax highlighting (`syntaxes/newpy.tmLanguage.json`) for keywords, `end` blocks, types, raw/f/bytes/multiline strings, classes, structs, enums, and built-ins
- Live diagnostics on open/save powered by `newpyc --check --json`
- Hover signatures for built-ins and local `def` / `class` / `struct` / `enum` declarations
- Go-to-definition (`F12`) and completions for stdlib modules, built-ins, and local symbols
- Command palette: **NewPy: Run Current File**
- Standalone stdio LSP server (`lsp/server.js`) for Neovim / Helix / Emacs

## Quick Install (VS Code)
Copy or symlink `editors/vscode` into `~/.vscode/extensions/newpy-lang` (no `npm install` required), or open `editors/vscode` in VS Code and press **F5**.
