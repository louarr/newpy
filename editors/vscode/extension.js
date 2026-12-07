const vscode = require('vscode');
const cp = require('child_process');
const path = require('path');
const fs = require('fs');
const os = require('os');

const STDLIB_MODULES = [
  'cli', 'com', 'csv', 'datetime', 'db', 'encoding', 'err', 'ffi', 'fs', 'gui', 'http',
  'image', 'io', 'json', 'math', 'ndarray', 'net', 'os', 'path', 'pdf', 'py', 'random',
  're', 'scintilla', 'soup', 'subprocess', 'sys', 'thread', 'time', 'toml',
  'tui', 'ui', 'webview', 'zip'
];

function resolveCompiler(doc) {
  const cfg = vscode.workspace.getConfiguration('newpy');
  const configured = cfg.get('compilerPath', 'newpyc');
  if (configured && configured !== 'newpyc' && fs.existsSync(configured)) {
    return configured;
  }
  const ws = doc ? vscode.workspace.getWorkspaceFolder(doc.uri) : (vscode.workspace.workspaceFolders && vscode.workspace.workspaceFolders[0]);
  if (ws) {
    const localWin = path.join(ws.uri.fsPath, 'build', 'newpyc.exe');
    if (fs.existsSync(localWin)) return localWin;
    const localPosix = path.join(ws.uri.fsPath, 'build', 'newpyc');
    if (fs.existsSync(localPosix)) return localPosix;
  }
  return configured || 'newpyc';
}

class NewPyLspClient {
  constructor(diagCollection) {
    this.diagCollection = diagCollection;
    this.proc = null;
    this.compiler = null;
    this.nextId = 1;
    this.pending = new Map();
    this.openedUris = new Set();
    this.buf = Buffer.alloc(0);
    this.initialized = false;
  }

  ensureStarted(doc) {
    const compiler = resolveCompiler(doc);
    if (this.proc && !this.proc.killed && this.compiler === compiler) {
      return true;
    }
    this.stop();
    this.compiler = compiler;
    try {
      this.proc = cp.spawn(compiler, ['lsp'], { stdio: ['pipe', 'pipe', 'pipe'] });
    } catch (_) {
      this.proc = null;
      return false;
    }
    this.buf = Buffer.alloc(0);
    this.openedUris.clear();
    this.initialized = false;

    this.proc.stdout.on('data', (chunk) => {
      this.buf = Buffer.concat([this.buf, chunk]);
      this._drainBuffer();
    });
    this.proc.on('exit', () => {
      for (const [, entry] of this.pending) {
        clearTimeout(entry.timer);
        entry.resolve(null);
      }
      this.pending.clear();
      this.proc = null;
      this.initialized = false;
    });
    this.proc.on('error', () => {
      this.proc = null;
    });

    const ws = doc ? vscode.workspace.getWorkspaceFolder(doc.uri) : (vscode.workspace.workspaceFolders && vscode.workspace.workspaceFolders[0]);
    const ihEnabled = vscode.workspace.getConfiguration('newpy').get('inlayHints.enabled', true);
    this.sendRequest('initialize', {
      processId: process.pid,
      rootUri: ws ? ws.uri.toString() : null,
      initializationOptions: { inlayHints: ihEnabled },
      capabilities: {}
    })
      .then(() => { this.initialized = true; })
      .catch(() => {});
    return true;
  }

  _sendRaw(obj) {
    if (!this.proc || this.proc.killed || !this.proc.stdin.writable) return false;
    const json = JSON.stringify(obj);
    const len = Buffer.byteLength(json, 'utf8');
    this.proc.stdin.write(`Content-Length: ${len}\r\n\r\n${json}`);
    return true;
  }

  sendNotification(method, params) {
    this._sendRaw({ jsonrpc: '2.0', method, params });
  }

  sendRequest(method, params, timeoutMs = 2000) {
    return new Promise((resolve) => {
      const id = this.nextId++;
      const timer = setTimeout(() => {
        this.pending.delete(id);
        resolve(null);
      }, timeoutMs);
      this.pending.set(id, { resolve, timer });
      if (!this._sendRaw({ jsonrpc: '2.0', id, method, params })) {
        clearTimeout(timer);
        this.pending.delete(id);
        resolve(null);
      }
    });
  }

  syncDocument(doc) {
    if (!doc || doc.languageId !== 'newpy') return false;
    if (!this.ensureStarted(doc)) return false;
    const uri = doc.uri.toString();
    if (!this.openedUris.has(uri)) {
      this.openedUris.add(uri);
      this.sendNotification('textDocument/didOpen', {
        textDocument: { uri, languageId: 'newpy', version: doc.version, text: doc.getText() }
      });
    } else {
      this.sendNotification('textDocument/didChange', {
        textDocument: { uri, version: doc.version },
        contentChanges: [{ text: doc.getText() }]
      });
    }
    return true;
  }

  _drainBuffer() {
    while (true) {
      const sep = this.buf.indexOf('\r\n\r\n');
      if (sep < 0) break;
      const header = this.buf.slice(0, sep).toString('ascii');
      const m = header.match(/Content-Length:\s*(\d+)/i);
      if (!m) {
        this.buf = this.buf.slice(sep + 4);
        continue;
      }
      const cl = parseInt(m[1], 10);
      const bodyStart = sep + 4;
      if (this.buf.length < bodyStart + cl) break;
      const body = this.buf.slice(bodyStart, bodyStart + cl).toString('utf8');
      this.buf = this.buf.slice(bodyStart + cl);
      try {
        const msg = JSON.parse(body);
        if (typeof msg.id === 'number' && this.pending.has(msg.id)) {
          const entry = this.pending.get(msg.id);
          this.pending.delete(msg.id);
          clearTimeout(entry.timer);
          entry.resolve(msg.result ?? null);
        } else if (msg.method === 'textDocument/publishDiagnostics' && msg.params) {
          this._applyDiagnostics(msg.params);
        }
      } catch (_) {}
    }
  }

  _applyDiagnostics(params) {
    if (!params.uri) return;
    const uri = vscode.Uri.parse(params.uri);
    const diags = (params.diagnostics || []).map((d) => {
      const r = d.range || { start: { line: 0, character: 0 }, end: { line: 0, character: 1 } };
      const range = new vscode.Range(
        Math.max(0, r.start.line || 0),
        Math.max(0, r.start.character || 0),
        Math.max(0, r.end.line || 0),
        Math.max(0, r.end.character || 1)
      );
      const sev = d.severity === 2 ? vscode.DiagnosticSeverity.Warning : vscode.DiagnosticSeverity.Error;
      return new vscode.Diagnostic(range, d.message || 'Error', sev);
    });
    this.diagCollection.set(uri, diags);
  }

  stop() {
    if (this.proc && !this.proc.killed) {
      try {
        this._sendRaw({ jsonrpc: '2.0', id: 99999, method: 'shutdown' });
        this._sendRaw({ jsonrpc: '2.0', method: 'exit' });
      } catch (_) {}
      try { this.proc.kill(); } catch (_) {}
    }
    this.proc = null;
    this.openedUris.clear();
  }
}

let lspClient = null;

function mapCompletionKind(k) {
  if (k === 3) return vscode.CompletionItemKind.Function;
  if (k === 6) return vscode.CompletionItemKind.Variable;
  if (k === 7) return vscode.CompletionItemKind.Class;
  if (k === 9) return vscode.CompletionItemKind.Module;
  if (k === 14) return vscode.CompletionItemKind.Keyword;
  return vscode.CompletionItemKind.Text;
}

function activate(context) {
  const diagCollection = vscode.languages.createDiagnosticCollection('newpy');
  lspClient = new NewPyLspClient(diagCollection);
  context.subscriptions.push(diagCollection);

  context.subscriptions.push(
    vscode.workspace.onDidOpenTextDocument((doc) => {
      if (doc.languageId === 'newpy') lspClient.syncDocument(doc);
    }),
    vscode.workspace.onDidChangeTextDocument((ev) => {
      if (ev.document.languageId === 'newpy') lspClient.syncDocument(ev.document);
    }),
    vscode.workspace.onDidSaveTextDocument((doc) => {
      if (doc.languageId === 'newpy' && lspClient.syncDocument(doc)) {
        lspClient.sendNotification('textDocument/didSave', { textDocument: { uri: doc.uri.toString() } });
      }
    }),
    vscode.workspace.onDidCloseTextDocument((doc) => {
      if (doc.languageId === 'newpy' && lspClient && lspClient.ready) {
        const uri = doc.uri.toString();
        lspClient.openedDocs.delete(uri);
        lspClient.sendNotification('textDocument/didClose', { textDocument: { uri } });
      }
    })
  );

  if (vscode.window.activeTextEditor && vscode.window.activeTextEditor.document.languageId === 'newpy') {
    lspClient.syncDocument(vscode.window.activeTextEditor.document);
  }

  context.subscriptions.push(
    vscode.languages.registerHoverProvider('newpy', {
      async provideHover(doc, pos) {
        if (!lspClient.syncDocument(doc)) return null;
        const res = await lspClient.sendRequest('textDocument/hover', {
          textDocument: { uri: doc.uri.toString() },
          position: { line: pos.line, character: pos.character }
        });
        if (!res || !res.contents) return null;
        const val = typeof res.contents === 'string' ? res.contents : (res.contents.value || '');
        return val ? new vscode.Hover(new vscode.MarkdownString(val)) : null;
      }
    }),
    vscode.languages.registerDefinitionProvider('newpy', {
      async provideDefinition(doc, pos) {
        if (!lspClient.syncDocument(doc)) return null;
        const res = await lspClient.sendRequest('textDocument/definition', {
          textDocument: { uri: doc.uri.toString() },
          position: { line: pos.line, character: pos.character }
        });
        if (!res || !res.range || !res.range.start) return null;
        const targetUri = res.uri ? vscode.Uri.parse(res.uri) : doc.uri;
        return new vscode.Location(targetUri, new vscode.Position(res.range.start.line || 0, res.range.start.character || 0));
      }
    }),
    vscode.languages.registerCompletionItemProvider('newpy', {
      async provideCompletionItems(doc, pos) {
        if (lspClient.syncDocument(doc)) {
          const res = await lspClient.sendRequest('textDocument/completion', {
            textDocument: { uri: doc.uri.toString() },
            position: { line: pos.line, character: pos.character }
          });
          if (Array.isArray(res) && res.length > 0) {
            return res.map((it) => {
              const item = new vscode.CompletionItem(it.label, mapCompletionKind(it.kind));
              if (it.detail) item.detail = it.detail;
              return item;
            });
          }
        }
        return STDLIB_MODULES.map((m) => new vscode.CompletionItem(m, vscode.CompletionItemKind.Module));
      }
    }, '.'),
    vscode.languages.registerSignatureHelpProvider('newpy', {
      async provideSignatureHelp(doc, pos) {
        if (!lspClient.syncDocument(doc)) return null;
        const res = await lspClient.sendRequest('textDocument/signatureHelp', {
          textDocument: { uri: doc.uri.toString() },
          position: { line: pos.line, character: pos.character }
        });
        if (!res || !Array.isArray(res.signatures) || res.signatures.length === 0) return null;
        const sh = new vscode.SignatureHelp();
        sh.signatures = res.signatures.map((s) => new vscode.SignatureInformation(s.label));
        sh.activeSignature = res.activeSignature || 0;
        sh.activeParameter = res.activeParameter || 0;
        return sh;
      }
    }, '(', ','),
    vscode.languages.registerWorkspaceSymbolProvider({
      async provideWorkspaceSymbols(query) {
        const res = await lspClient.sendRequest('workspace/symbol', { query: query || '' });
        if (!Array.isArray(res)) return [];
        return res.map((s) => {
          const loc = s.location || {};
          const r = loc.range || { start: { line: 0, character: 0 }, end: { line: 0, character: 0 } };
          const uri = vscode.Uri.parse(loc.uri || '');
          const range = new vscode.Range(
            new vscode.Position(r.start.line, r.start.character),
            new vscode.Position(r.end.line, r.end.character)
          );
          const kind = typeof s.kind === 'number' && s.kind > 0 ? s.kind - 1 : vscode.SymbolKind.Function;
          return new vscode.SymbolInformation(s.name, kind, '', new vscode.Location(uri, range));
        });
      }
    }),
    vscode.languages.registerDocumentSymbolProvider('newpy', {
      async provideDocumentSymbols(doc) {
        if (!lspClient.syncDocument(doc)) return [];
        const res = await lspClient.sendRequest('textDocument/documentSymbol', {
          textDocument: { uri: doc.uri.toString() }
        });
        if (!Array.isArray(res)) return [];
        const mapKind = (k) => {
          if (k === 5) return vscode.SymbolKind.Class;
          if (k === 6) return vscode.SymbolKind.Method;
          if (k === 8) return vscode.SymbolKind.Field;
          if (k === 10) return vscode.SymbolKind.Enum;
          if (k === 11) return vscode.SymbolKind.Interface;
          if (k === 12) return vscode.SymbolKind.Function;
          if (k === 13) return vscode.SymbolKind.Variable;
          if (k === 14) return vscode.SymbolKind.Constant;
          if (k === 23) return vscode.SymbolKind.Struct;
          return vscode.SymbolKind.Function;
        };
        const toSym = (s) => {
          const r = s.range || (s.location && s.location.range) || { start: { line: 0, character: 0 }, end: { line: 0, character: 0 } };
          const sr = s.selectionRange || r;
          const range = new vscode.Range(new vscode.Position(r.start.line, r.start.character), new vscode.Position(r.end.line, r.end.character));
          const selRange = new vscode.Range(new vscode.Position(sr.start.line, sr.start.character), new vscode.Position(sr.end.line, sr.end.character));
          const ds = new vscode.DocumentSymbol(s.name || '', s.detail || '', mapKind(s.kind), range, selRange);
          if (Array.isArray(s.children)) ds.children = s.children.map(toSym);
          return ds;
        };
        return res.map(toSym);
      }
    }),
    vscode.languages.registerCallHierarchyProvider('newpy', {
      async prepareCallHierarchy(doc, pos) {
        if (!lspClient.syncDocument(doc)) return null;
        const res = await lspClient.sendRequest('textDocument/prepareCallHierarchy', {
          textDocument: { uri: doc.uri.toString() },
          position: { line: pos.line, character: pos.character }
        });
        if (!Array.isArray(res) || res.length === 0) return null;
        return res.map((it) => {
          const r = it.range || { start: { line: 0, character: 0 }, end: { line: 0, character: 0 } };
          const sr = it.selectionRange || r;
          return new vscode.CallHierarchyItem(
            it.kind === 6 ? vscode.SymbolKind.Method : vscode.SymbolKind.Function,
            it.name || '',
            it.detail || '',
            vscode.Uri.parse(it.uri || doc.uri.toString()),
            new vscode.Range(new vscode.Position(r.start.line, r.start.character), new vscode.Position(r.end.line, r.end.character)),
            new vscode.Range(new vscode.Position(sr.start.line, sr.start.character), new vscode.Position(sr.end.line, sr.end.character))
          );
        });
      },
      async provideCallHierarchyIncomingCalls(item) {
        const res = await lspClient.sendRequest('callHierarchy/incomingCalls', {
          item: {
            name: item.name,
            kind: item.kind === vscode.SymbolKind.Method ? 6 : 12,
            uri: item.uri.toString(),
            range: { start: { line: item.range.start.line, character: item.range.start.character }, end: { line: item.range.end.line, character: item.range.end.character } },
            selectionRange: { start: { line: item.selectionRange.start.line, character: item.selectionRange.start.character }, end: { line: item.selectionRange.end.line, character: item.selectionRange.end.character } }
          }
        });
        if (!Array.isArray(res)) return [];
        return res.map((c) => {
          const it = c.from;
          const r = it.range || { start: { line: 0, character: 0 }, end: { line: 0, character: 0 } };
          const sr = it.selectionRange || r;
          const fromItem = new vscode.CallHierarchyItem(
            it.kind === 6 ? vscode.SymbolKind.Method : vscode.SymbolKind.Function,
            it.name || '',
            it.detail || '',
            vscode.Uri.parse(it.uri),
            new vscode.Range(new vscode.Position(r.start.line, r.start.character), new vscode.Position(r.end.line, r.end.character)),
            new vscode.Range(new vscode.Position(sr.start.line, sr.start.character), new vscode.Position(sr.end.line, sr.end.character))
          );
          const ranges = (c.fromRanges || []).map((fr) =>
            new vscode.Range(new vscode.Position(fr.start.line, fr.start.character), new vscode.Position(fr.end.line, fr.end.character))
          );
          return new vscode.CallHierarchyIncomingCall(fromItem, ranges);
        });
      },
      async provideCallHierarchyOutgoingCalls(item) {
        const res = await lspClient.sendRequest('callHierarchy/outgoingCalls', {
          item: {
            name: item.name,
            kind: item.kind === vscode.SymbolKind.Method ? 6 : 12,
            uri: item.uri.toString(),
            range: { start: { line: item.range.start.line, character: item.range.start.character }, end: { line: item.range.end.line, character: item.range.end.character } },
            selectionRange: { start: { line: item.selectionRange.start.line, character: item.selectionRange.start.character }, end: { line: item.selectionRange.end.line, character: item.selectionRange.end.character } }
          }
        });
        if (!Array.isArray(res)) return [];
        return res.map((c) => {
          const it = c.to;
          const r = it.range || { start: { line: 0, character: 0 }, end: { line: 0, character: 0 } };
          const sr = it.selectionRange || r;
          const toItem = new vscode.CallHierarchyItem(
            it.kind === 6 ? vscode.SymbolKind.Method : vscode.SymbolKind.Function,
            it.name || '',
            it.detail || '',
            vscode.Uri.parse(it.uri),
            new vscode.Range(new vscode.Position(r.start.line, r.start.character), new vscode.Position(r.end.line, r.end.character)),
            new vscode.Range(new vscode.Position(sr.start.line, sr.start.character), new vscode.Position(sr.end.line, sr.end.character))
          );
          const ranges = (c.fromRanges || []).map((fr) =>
            new vscode.Range(new vscode.Position(fr.start.line, fr.start.character), new vscode.Position(fr.end.line, fr.end.character))
          );
          return new vscode.CallHierarchyOutgoingCall(toItem, ranges);
        });
      }
    }),
    vscode.languages.registerRenameProvider('newpy', {
      async prepareRename(doc, pos) {
        if (!lspClient.syncDocument(doc)) return null;
        const res = await lspClient.sendRequest('textDocument/prepareRename', {
          textDocument: { uri: doc.uri.toString() },
          position: { line: pos.line, character: pos.character }
        });
        if (!res || !res.range) {
          throw new Error('Cannot rename this symbol');
        }
        return {
          range: new vscode.Range(
            new vscode.Position(res.range.start.line, res.range.start.character),
            new vscode.Position(res.range.end.line, res.range.end.character)
          ),
          placeholder: res.placeholder || ''
        };
      },
      async provideRenameEdits(doc, pos, newName) {
        if (!lspClient.syncDocument(doc)) return null;
        const res = await lspClient.sendRequest('textDocument/rename', {
          textDocument: { uri: doc.uri.toString() },
          position: { line: pos.line, character: pos.character },
          newName
        });
        if (!res || !res.changes) return null;
        const we = new vscode.WorkspaceEdit();
        for (const [u, edits] of Object.entries(res.changes)) {
          const targetUri = vscode.Uri.parse(u);
          for (const e of edits) {
            const range = new vscode.Range(
              new vscode.Position(e.range.start.line, e.range.start.character),
              new vscode.Position(e.range.end.line, e.range.end.character)
            );
            we.replace(targetUri, range, e.newText);
          }
        }
        return we;
      }
    }),
    vscode.languages.registerCodeActionsProvider('newpy', {
      async provideCodeActions(doc, range, context) {
        if (!lspClient.syncDocument(doc)) return [];
        const diags = (context.diagnostics || []).map((d) => ({ message: d.message }));
        const res = await lspClient.sendRequest('textDocument/codeAction', {
          textDocument: { uri: doc.uri.toString() },
          range: {
            start: { line: range.start.line, character: range.start.character },
            end: { line: range.end.line, character: range.end.character }
          },
          context: { diagnostics: diags }
        });
        if (!Array.isArray(res)) return [];
        return res.map((a) => {
          const act = new vscode.CodeAction(a.title || 'Quick Fix', vscode.CodeActionKind.QuickFix);
          if (a.edit && a.edit.changes) {
            const we = new vscode.WorkspaceEdit();
            for (const [u, edits] of Object.entries(a.edit.changes)) {
              const targetUri = vscode.Uri.parse(u);
              for (const e of edits) {
                const r = new vscode.Range(
                  new vscode.Position(e.range.start.line, e.range.start.character),
                  new vscode.Position(e.range.end.line, e.range.end.character)
                );
                we.replace(targetUri, r, e.newText);
              }
            }
            act.edit = we;
          }
          return act;
        });
      }
    }),
    vscode.languages.registerDocumentHighlightProvider('newpy', {
      async provideDocumentHighlights(doc, pos) {
        if (!lspClient.syncDocument(doc)) return [];
        const res = await lspClient.sendRequest('textDocument/documentHighlight', {
          textDocument: { uri: doc.uri.toString() },
          position: { line: pos.line, character: pos.character }
        });
        if (!Array.isArray(res)) return [];
        return res.map((h) => new vscode.DocumentHighlight(
          new vscode.Range(
            new vscode.Position(h.range.start.line, h.range.start.character),
            new vscode.Position(h.range.end.line, h.range.end.character)
          ),
          vscode.DocumentHighlightKind.Text
        ));
      }
    }),
    vscode.languages.registerFoldingRangeProvider('newpy', {
      async provideFoldingRanges(doc) {
        if (!lspClient.syncDocument(doc)) return [];
        const res = await lspClient.sendRequest('textDocument/foldingRange', {
          textDocument: { uri: doc.uri.toString() }
        });
        if (!Array.isArray(res)) return [];
        return res.map((f) => new vscode.FoldingRange(
          f.startLine,
          f.endLine,
          f.kind === 'comment' ? vscode.FoldingRangeKind.Comment : vscode.FoldingRangeKind.Region
        ));
      }
    }),
    vscode.languages.registerReferenceProvider('newpy', {
      async provideReferences(doc, pos, context) {
        if (!lspClient.syncDocument(doc)) return [];
        const res = await lspClient.sendRequest('textDocument/references', {
          textDocument: { uri: doc.uri.toString() },
          position: { line: pos.line, character: pos.character },
          context: { includeDeclaration: !!(context && context.includeDeclaration) }
        });
        if (!Array.isArray(res)) return [];
        return res.map((loc) => {
          const r = loc.range || { start: { line: 0, character: 0 }, end: { line: 0, character: 0 } };
          return new vscode.Location(
            vscode.Uri.parse(loc.uri || doc.uri.toString()),
            new vscode.Range(
              new vscode.Position(r.start.line, r.start.character),
              new vscode.Position(r.end.line, r.end.character)
            )
          );
        });
      }
    }),
    (() => {
      const inlayEmitter = new vscode.EventEmitter();
      context.subscriptions.push(inlayEmitter);
      context.subscriptions.push(vscode.workspace.onDidChangeConfiguration((e) => {
        if (e.affectsConfiguration('newpy.inlayHints.enabled')) {
          const enabled = vscode.workspace.getConfiguration('newpy').get('inlayHints.enabled', true);
          if (lspClient && lspClient.proc && !lspClient.proc.killed) {
            lspClient.sendNotification('workspace/didChangeConfiguration', {
              settings: { newpy: { inlayHints: { enabled } } }
            });
          }
          inlayEmitter.fire();
        }
      }));
      return vscode.languages.registerInlayHintsProvider('newpy', {
        onDidChangeInlayHints: inlayEmitter.event,
        async provideInlayHints(doc, range) {
          if (!vscode.workspace.getConfiguration('newpy').get('inlayHints.enabled', true)) {
            return [];
          }
          if (!lspClient.syncDocument(doc)) return [];
          const res = await lspClient.sendRequest('textDocument/inlayHint', {
            textDocument: { uri: doc.uri.toString() },
            range: {
              start: { line: range.start.line, character: range.start.character },
              end: { line: range.end.line, character: range.end.character }
            }
          });
          if (!Array.isArray(res)) return [];
          return res.map((h) => {
            const p = h.position || { line: 0, character: 0 };
            const kind = h.kind === 2 ? vscode.InlayHintKind.Parameter : vscode.InlayHintKind.Type;
            return new vscode.InlayHint(new vscode.Position(p.line, p.character), h.label || '', kind);
          });
        }
      });
    })(),
    vscode.languages.registerDocumentFormattingEditProvider('newpy', {
      async provideDocumentFormattingEdits(doc, options) {
        if (lspClient.syncDocument(doc)) {
          const res = await lspClient.sendRequest('textDocument/formatting', {
            textDocument: { uri: doc.uri.toString() },
            options: {
              tabSize: (options && options.tabSize) || 4,
              insertSpaces: options ? !!options.insertSpaces : true
            }
          }, 3000);
          if (Array.isArray(res)) {
            return res.map((e) => {
              const r = new vscode.Range(
                new vscode.Position(e.range.start.line, e.range.start.character),
                new vscode.Position(e.range.end.line, e.range.end.character)
              );
              return vscode.TextEdit.replace(r, e.newText || '');
            });
          }
        }
        const compiler = resolveCompiler(doc);
        const original = doc.getText();
        const tmpFile = path.join(os.tmpdir(), `newpy_fmt_${process.pid}_${Date.now()}.np`);
        return new Promise((resolve) => {
          try { fs.writeFileSync(tmpFile, original, 'utf8'); } catch (_) { resolve([]); return; }
          cp.execFile(compiler, ['fmt', tmpFile], { timeout: 5000 }, (err) => {
            let formatted = null;
            try {
              if (!err && fs.existsSync(tmpFile)) formatted = fs.readFileSync(tmpFile, 'utf8');
            } catch (_) {
              formatted = null;
            } finally {
              try { fs.unlinkSync(tmpFile); } catch (_) {}
            }
            if (formatted === null || formatted === original) { resolve([]); return; }
            const lastLine = Math.max(0, doc.lineCount - 1);
            const fullRange = new vscode.Range(new vscode.Position(0, 0), doc.lineAt(lastLine).range.end);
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
        if (err) vscode.window.showErrorMessage(`NewPy format failed: ${stderr || err.message}`);
        else vscode.window.setStatusBarMessage('NewPy: Formatted file', 2500);
      });
    }),
    vscode.commands.registerCommand('newpy.runTests', () => {
      const editor = vscode.window.activeTextEditor;
      const doc = editor ? editor.document : null;
      const compiler = doc ? resolveCompiler(doc) : 'newpyc';
      const term = vscode.window.createTerminal('NewPy Tests');
      term.show();
      term.sendText(`"${compiler}" test`);
    }),
    vscode.debug.registerDebugAdapterDescriptorFactory('newpy', {
      createDebugAdapterDescriptor(_session) {
        const editor = vscode.window.activeTextEditor;
        const compiler = resolveCompiler(editor ? editor.document : null);
        return new vscode.DebugAdapterExecutable(compiler, ['dap']);
      }
    }),
    vscode.debug.registerDebugConfigurationProvider('newpy', {
      resolveDebugConfiguration(_folder, config) {
        if (!config.type && !config.request && !config.name) {
          const editor = vscode.window.activeTextEditor;
          if (editor && editor.document.languageId === 'newpy') {
            config.type = 'newpy';
            config.name = 'NewPy: Debug Current File';
            config.request = 'launch';
            config.program = '${file}';
            config.args = [];
            config.stopOnEntry = false;
          }
        }
        return config;
      }
    })
  );
}

function deactivate() {
  if (lspClient) {
    lspClient.stop();
    lspClient = null;
  }
}

module.exports = { activate, deactivate };
