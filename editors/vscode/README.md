# NewPy VS Code Extension & LSP

Zero-dependency VS Code extension for **NewPy (`.np`)**, powered by the built-in native `newpyc lsp` language server.

## Features
- Syntax highlighting (`syntaxes/newpy.tmLanguage.json`) for keywords, `end` blocks, types, raw/f/bytes/multiline strings, `class`, `struct`, `enum`, `trait`, `impl`, `type`, `const`, and built-ins
- Live diagnostics on open/change/save (and cleanup on close) powered by `newpyc lsp`
- Hover signatures, signature help, and completions across all 32 `std` modules, built-ins, and local/member symbols
- Go-to-definition (`F12`), scope-aware Find All References (`Shift+F12`), and scope-aware Rename (`F2`) with `prepareRename` validation
- Document formatting (`Shift+Alt+F`), Quick Fix code actions (`Ctrl+.`), Workspace Symbols (`Ctrl+T`), Call Hierarchy (`Shift+Alt+H`), and toggleable Inlay Hints (`newpy.inlayHints.enabled`)
- Command palette: **NewPy: Run Current File**
- Built on the native stdio LSP server (`newpyc lsp`) — also directly usable in Neovim / Helix / Emacs

## Install (VS Code)
Package and install the VSIX from the repository root:

```powershell
Push-Location editors\vscode
npx --yes @vscode/vsce package --allow-missing-repository -o ..\..\build\newpy-lang-0.6.0.vsix
Pop-Location
code --install-extension build\newpy-lang-0.6.0.vsix --force
```

Or open `editors/vscode` in VS Code and press **F5** to launch an Extension Development Host.
