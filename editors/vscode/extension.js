const vscode = require('vscode');
const cp = require('child_process');
const path = require('path');
const fs = require('fs');
const os = require('os');

const STDLIB_MODULES = [
  'cli', 'csv', 'datetime', 'db', 'encoding', 'err', 'ffi', 'fs', 'gui', 'http',
  'io', 'json', 'math', 'net', 'os', 'path', 'pdf', 'py', 'random', 're',
  'scintilla', 'soup', 'subprocess', 'sys', 'thread', 'time', 'toml',
  'tui', 'ui', 'webview', 'zip'
];

const BUILTIN_DOCS = {
  print: 'print(*args) -> void — Print values to stdout.',
  len: 'len(x) -> int — Length of str, bytes, list, dict, tuple, or fixed array.',
  range: 'range(stop) | range(start, stop[, step]) — Integer range iterator.',
  fn_ptr: 'fn_ptr(func) -> ptr — C-callable function pointer to a top-level annotated def.',
  sizeof: 'sizeof(T) -> int — Byte size of a C-layout struct or FFI scalar type.',
  addr_of: 'addr_of(x) -> ptr — Raw pointer to a C-layout struct instance.',
  map: 'map(fn, list[T]) -> list[U] — Apply function to each element.',
  filter: 'filter(pred, list[T]) -> list[T] — Keep elements where pred(x) is True.',
  sort: 'sort(list[T][, key]) -> list[T] — Return a sorted copy of a list.'
};

function resolveCompiler(doc) {
  const cfg = vscode.workspace.getConfiguration('newpy');
  const configured = cfg.get('compilerPath', 'newpyc');
  if (configured && configured !== 'newpyc' && fs.existsSync(configured)) {
    return configured;
  }
  const ws = vscode.workspace.getWorkspaceFolder(doc.uri);
  if (ws) {
    const localWin = path.join(ws.uri.fsPath, 'build', 'newpyc.exe');
    if (fs.existsSync(localWin)) return localWin;
    const localPosix = path.join(ws.uri.fsPath, 'build', 'newpyc');
    if (fs.existsSync(localPosix)) return localPosix;
  }
  return configured || 'newpyc';
}

function collectSymbols(doc) {
  const symbols = new Map();
  const re = /^\s*(def|class|struct|enum|trait)\s+([A-Za-z_][A-Za-z0-9_]*)(.*)$/;
  for (let i = 0; i < doc.lineCount; i++) {
    const text = doc.lineAt(i).text;
    const m = text.match(re);
    if (m) {
      symbols.set(m[2], { kind: m[1], name: m[2], sig: text.trim(), line: i });
    }
  }
  return symbols;
}

function activate(context) {
  const diagCollection = vscode.languages.createDiagnosticCollection('newpy');
  context.subscriptions.push(diagCollection);

  function checkDocument(doc) {
    if (!doc || doc.languageId !== 'newpy' || doc.isUntitled) return;
    const compiler = resolveCompiler(doc);
    cp.execFile(compiler, ['--check', '--json', doc.uri.fsPath], { timeout: 5000 }, (_err, stdout) => {
      const diags = [];
      try {
        const items = JSON.parse((stdout || '[]').trim());
        for (const item of items) {
          const line = Math.max(0, (item.line || 1) - 1);
          const col = Math.max(0, (item.col || 1) - 1);
          const range = new vscode.Range(line, col, line, col + 12);
          diags.push(new vscode.Diagnostic(range, item.message || 'Compile error', vscode.DiagnosticSeverity.Error));
        }
      } catch (_) {}
      diagCollection.set(doc.uri, diags);
    });
  }

  context.subscriptions.push(
    vscode.workspace.onDidOpenTextDocument(checkDocument),
    vscode.workspace.onDidSaveTextDocument(checkDocument)
  );
  if (vscode.window.activeTextEditor) {
    checkDocument(vscode.window.activeTextEditor.document);
  }

  context.subscriptions.push(
    vscode.languages.registerHoverProvider('newpy', {
      provideHover(doc, pos) {
        const range = doc.getWordRangeAtPosition(pos);
        if (!range) return null;
        const word = doc.getText(range);
        if (BUILTIN_DOCS[word]) {
          return new vscode.Hover(new vscode.MarkdownString('```newpy\n' + BUILTIN_DOCS[word] + '\n```'));
        }
        const syms = collectSymbols(doc);
        if (syms.has(word)) {
          return new vscode.Hover(new vscode.MarkdownString('```newpy\n' + syms.get(word).sig + '\n```'));
        }
        return null;
      }
    }),
    vscode.languages.registerDefinitionProvider('newpy', {
      provideDefinition(doc, pos) {
        const range = doc.getWordRangeAtPosition(pos);
        if (!range) return null;
        const word = doc.getText(range);
        const syms = collectSymbols(doc);
        if (syms.has(word)) {
          const s = syms.get(word);
          return new vscode.Location(doc.uri, new vscode.Position(s.line, 0));
        }
        return null;
      }
    }),
    vscode.languages.registerCompletionItemProvider('newpy', {
      provideCompletionItems(doc) {
        const items = [];
        for (const mod of STDLIB_MODULES) {
          items.push(new vscode.CompletionItem(mod, vscode.CompletionItemKind.Module));
        }
        for (const k of Object.keys(BUILTIN_DOCS)) {
          const it = new vscode.CompletionItem(k, vscode.CompletionItemKind.Function);
          it.detail = BUILTIN_DOCS[k];
          items.push(it);
        }
        for (const [name, sym] of collectSymbols(doc)) {
          const kind = sym.kind === 'def' ? vscode.CompletionItemKind.Function : vscode.CompletionItemKind.Class;
          items.push(new vscode.CompletionItem(name, kind));
        }
        return items;
      }
    }),
    vscode.languages.registerDocumentFormattingEditProvider('newpy', {
      provideDocumentFormattingEdits(doc) {
        const compiler = resolveCompiler(doc);
        const original = doc.getText();
        const tmpFile = path.join(os.tmpdir(), `newpy_fmt_${process.pid}_${Date.now()}.np`);
        return new Promise((resolve) => {
          try {
            fs.writeFileSync(tmpFile, original, 'utf8');
          } catch (_) {
            resolve([]);
            return;
          }
          cp.execFile(compiler, ['fmt', tmpFile], { timeout: 5000 }, (err) => {
            let formatted = null;
            try {
              if (!err && fs.existsSync(tmpFile)) {
                formatted = fs.readFileSync(tmpFile, 'utf8');
              }
            } catch (_) {
              formatted = null;
            } finally {
              try { fs.unlinkSync(tmpFile); } catch (_) {}
            }
            if (formatted === null || formatted === original) {
              resolve([]);
              return;
            }
            const lastLine = Math.max(0, doc.lineCount - 1);
            const fullRange = new vscode.Range(
              new vscode.Position(0, 0),
              doc.lineAt(lastLine).range.end
            );
            resolve([vscode.TextEdit.replace(fullRange, formatted)]);
          });
        });
      }
    }),
    vscode.commands.registerCommand('newpy.runFile', () => {
      const editor = vscode.window.activeTextEditor;
      if (!editor) return;
      const compiler = resolveCompiler(editor.document);
      const term = vscode.window.createTerminal('NewPy');
      term.show();
      term.sendText(`"${compiler}" run "${editor.document.uri.fsPath}"`);
    }),
    vscode.commands.registerCommand('newpy.formatFile', async () => {
      const editor = vscode.window.activeTextEditor;
      if (!editor || editor.document.languageId !== 'newpy') return;
      await editor.document.save();
      const compiler = resolveCompiler(editor.document);
      cp.execFile(compiler, ['fmt', editor.document.uri.fsPath], { timeout: 5000 }, (err, _stdout, stderr) => {
        if (err) {
          vscode.window.showErrorMessage(`NewPy format failed: ${stderr || err.message}`);
        } else {
          vscode.window.setStatusBarMessage('NewPy: Formatted file', 2500);
        }
      });
    }),
    vscode.commands.registerCommand('newpy.runTests', () => {
      const editor = vscode.window.activeTextEditor;
      const doc = editor ? editor.document : null;
      const compiler = doc ? resolveCompiler(doc) : 'newpyc';
      const term = vscode.window.createTerminal('NewPy Tests');
      term.show();
      term.sendText(`"${compiler}" test`);
    })
  );
}

function deactivate() {}

module.exports = { activate, deactivate };
