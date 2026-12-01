#!/usr/bin/env node
// Standalone Zero-Dependency NewPy LSP Server (JSON-RPC 2.0 over stdio)
// Usable from Neovim, Helix, Emacs, or any LSP client.

const cp = require('child_process');
const path = require('path');
const fs = require('fs');
const url = require('url');

const compiler = process.env.NEWPY_COMPILER || 'newpyc';
let buf = Buffer.alloc(0);

function send(msg) {
  const json = JSON.stringify(msg);
  const header = `Content-Length: ${Buffer.byteLength(json, 'utf8')}\r\n\r\n`;
  process.stdout.write(header + json);
}

function uriToPath(uri) {
  try { return url.fileURLToPath(uri); } catch (_) { return uri; }
}

function publishDiagnostics(uri) {
  const filePath = uriToPath(uri);
  if (!fs.existsSync(filePath)) return;
  cp.execFile(compiler, ['--check', '--json', filePath], { timeout: 5000 }, (_err, stdout) => {
    const diagnostics = [];
    try {
      const items = JSON.parse((stdout || '[]').trim());
      for (const item of items) {
        const line = Math.max(0, (item.line || 1) - 1);
        const col = Math.max(0, (item.col || 1) - 1);
        diagnostics.push({
          range: { start: { line, character: col }, end: { line, character: col + 10 } },
          severity: 1,
          source: 'newpyc',
          message: item.message || 'Compile error'
        });
      }
    } catch (_) {}
    send({ jsonrpc: '2.0', method: 'textDocument/publishDiagnostics', params: { uri, diagnostics } });
  });
}

function handleMessage(msg) {
  if (msg.method === 'initialize') {
    send({
      jsonrpc: '2.0',
      id: msg.id,
      result: {
        capabilities: {
          textDocumentSync: 1,
          completionProvider: { triggerCharacters: ['.'] }
        },
        serverInfo: { name: 'newpy-lsp', version: '0.1.0' }
      }
    });
  } else if (msg.method === 'shutdown') {
    send({ jsonrpc: '2.0', id: msg.id, result: null });
  } else if (msg.method === 'exit') {
    process.exit(0);
  } else if (msg.method === 'textDocument/didOpen' || msg.method === 'textDocument/didSave') {
    publishDiagnostics(msg.params.textDocument.uri);
  }
}

process.stdin.on('data', (chunk) => {
  buf = Buffer.concat([buf, chunk]);
  while (true) {
    const idx = buf.indexOf('\r\n\r\n');
    if (idx < 0) break;
    const header = buf.slice(0, idx).toString('utf8');
    const m = header.match(/Content-Length:\s*(\d+)/i);
    if (!m) break;
    const len = parseInt(m[1], 10);
    const total = idx + 4 + len;
    if (buf.length < total) break;
    const body = buf.slice(idx + 4, total).toString('utf8');
    buf = buf.slice(total);
    try { handleMessage(JSON.parse(body)); } catch (_) {}
  }
});
