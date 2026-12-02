#!/usr/bin/env node
// Standalone Zero-Dependency NewPy LSP Server (JSON-RPC 2.0 over stdio)
// Supports diagnostics (via newpyc --check --json), completions, hover, and go-to-definition.

const cp = require('child_process');
const fs = require('fs');
const url = require('url');

const compiler = process.env.NEWPY_COMPILER || 'newpyc';
const docs = new Map(); // uri -> text
let buf = Buffer.alloc(0);

const KEYWORDS = [
  'def', 'class', 'struct', 'enum', 'end', 'if', 'elif', 'else',
  'while', 'for', 'in', 'break', 'continue', 'return', 'pass',
  'match', 'case', 'try', 'catch', 'raise', 'import', 'from', 'as',
  'extern', 'export', 'and', 'or', 'not', 'is', 'fn', 'lambda',
  'global', 'defer', 'with', 'trait', 'True', 'False', 'None', 'self'
];

const TYPES = [
  'int', 'float', 'bool', 'str', 'bytes', 'void', 'ptr',
  'list', 'set', 'dict', 'tuple',
  'i8', 'u8', 'i16', 'u16', 'i32', 'u32', 'i64', 'u64', 'f32', 'f64'
];

const BUILTINS = [
  'print', 'len', 'range', 'int', 'float', 'str', 'bool', 'bytes', 'set',
  'chr', 'ord', 'abs', 'min', 'max', 'assert', 'input', 'exit',
  'map', 'filter', 'sort', 'sizeof', 'addr_of', 'fn_ptr',
  'gc_collect', 'gc_live_objects', 'gc_live_bytes'
];

const STDLIB_MODULES = [
  'cli', 'csv', 'datetime', 'db', 'encoding', 'err', 'ffi', 'fs', 'gui', 'http',
  'io', 'json', 'math', 'net', 'os', 'path', 'pdf', 'py', 'random', 're',
  'scintilla', 'soup', 'subprocess', 'sys', 'thread', 'time', 'toml',
  'tui', 'ui', 'webview', 'zip'
];

const MODULE_MEMBERS = {
  http: ['get', 'post', 'put', 'patch', 'delete', 'head', 'post_json', 'put_json', 'patch_json', 'post_form', 'post_multipart', 'download', 'client', 'parse_url', 'url_encode', 'url_decode', 'build_query', 'parse_query', 'basic_auth_header', 'bearer_auth_header', 'read_request', 'write_response', 'text_response', 'html_response', 'json_response'],
  net: ['tcp_listen', 'tcp_connect', 'udp_bind', 'udp_open', 'poll_readable', 'resolve', 'resolve_one', 'hostname', 'is_ipv4', 'is_ipv6', 'join_host_port', 'split_host_port'],
  pdf: ['is_available', 'load_library', 'open', 'open_bytes'],
  fs: ['read_text', 'write_text', 'read_bytes', 'write_bytes', 'exists', 'remove', 'mkdir', 'mkdir_all', 'listdir', 'walk', 'walk_files', 'glob', 'remove_all', 'temp_dir', 'temp_file', 'must_mkdir', 'must_remove', 'must_rename', 'must_copy_file'],
  err: ['Error', 'parse', 'is_kind', 'format'],
  thread: ['spawn', 'spawn_fn', 'Thread', 'Mutex', 'Channel', 'IntChannel', 'StrChannel', 'current_id', 'cpu_count', 'sleep_ms'],
  json: ['parse', 'stringify', 'get_str', 'get_int', 'get_bool'],
  zip: ['open', 'create', 'compress_files', 'extract_all'],
  gui: ['Window', 'Canvas', 'HtmlLite', 'CodeEditor', 'DockHost', 'rgb', 'rgba', 'alert', 'open_file_dialog', 'save_file_dialog', 'open_folder_dialog', 'stock_icon'],
  tui: ['Screen', 'Rect', 'Event', 'poll_event', 'sparkline', 'tabs', 'text_input']
};

const HOVER_DOCS = {
  defer: '`defer <stmt>` — Schedules `<stmt>` to run in LIFO order before function exit or `return`.',
  with: '`with <expr> [as <name>] ... end` — Automatically calls `__exit__()` or `close()` when leaving the block.',
  global: '`global <name>[, ...]` — Declares module-level global variables mutable inside a function.',
  set: '`set[T]` — Built-in hash set (`add`, `remove`, `discard`, `clear`, `to_list`, `union`, `intersection`, `difference`, `in`, `len`, `for`).',
  match: '`match <expr> / case <pattern> ... end` — Exhaustive pattern matching on enums, optionals, ints, bools, and strings.',
  fn_ptr: '`fn_ptr(func)` — Obtains a C-compatible function pointer for callbacks and FFI.'
};

function send(msg) {
  const json = JSON.stringify(msg);
  const header = `Content-Length: ${Buffer.byteLength(json, 'utf8')}\r\n\r\n`;
  process.stdout.write(header + json);
}

function uriToPath(uri) {
  try { return url.fileURLToPath(uri); } catch (_) { return uri; }
}

function getWordAt(text, line, character) {
  const lines = text.split(/\r?\n/);
  const l = lines[line] || '';
  let start = character;
  while (start > 0 && /[A-Za-z0-9_]/.test(l[start - 1])) start--;
  let end = character;
  while (end < l.length && /[A-Za-z0-9_]/.test(l[end])) end++;
  const word = l.slice(start, end);
  const before = l.slice(0, start);
  return { word, before, lineText: l };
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

function handleCompletion(msg) {
  const { textDocument, position } = msg.params;
  const text = docs.get(textDocument.uri) || '';
  const { before } = getWordAt(text, position.line, position.character);
  const dotMatch = before.match(/([A-Za-z_][A-Za-z0-9_]*)\.$/);
  const items = [];

  if (dotMatch) {
    const obj = dotMatch[1];
    const members = MODULE_MEMBERS[obj] || [
      'append', 'extend', 'pop', 'clear', 'keys', 'values', 'items',
      'add', 'remove', 'discard', 'to_list', 'union', 'intersection', 'difference',
      'strip', 'split', 'join', 'replace', 'find', 'rfind', 'startswith', 'endswith', 'lower', 'upper'
    ];
    for (const m of members) items.push({ label: m, kind: 2 });
  } else {
    for (const k of KEYWORDS) items.push({ label: k, kind: 14 });
    for (const t of TYPES) items.push({ label: t, kind: 7 });
    for (const b of BUILTINS) items.push({ label: b, kind: 3 });
    for (const m of STDLIB_MODULES) items.push({ label: m, kind: 9 });
  }
  send({ jsonrpc: '2.0', id: msg.id, result: items });
}

function handleHover(msg) {
  const { textDocument, position } = msg.params;
  const text = docs.get(textDocument.uri) || '';
  const { word } = getWordAt(text, position.line, position.character);
  if (HOVER_DOCS[word]) {
    send({ jsonrpc: '2.0', id: msg.id, result: { contents: { kind: 'markdown', value: HOVER_DOCS[word] } } });
    return;
  }
  if (STDLIB_MODULES.includes(word)) {
    send({ jsonrpc: '2.0', id: msg.id, result: { contents: { kind: 'markdown', value: `NewPy standard library module \`std/${word}.np\`.` } } });
    return;
  }
  send({ jsonrpc: '2.0', id: msg.id, result: null });
}

function handleDefinition(msg) {
  const { textDocument, position } = msg.params;
  const text = docs.get(textDocument.uri) || '';
  const { word } = getWordAt(text, position.line, position.character);
  if (!word) {
    send({ jsonrpc: '2.0', id: msg.id, result: null });
    return;
  }
  const lines = text.split(/\r?\n/);
  const re = new RegExp(`^\\s*(?:def|class|struct|enum)\\s+${word}\\b`);
  for (let i = 0; i < lines.length; i++) {
    const col = lines[i].search(re);
    if (col >= 0) {
      send({
        jsonrpc: '2.0',
        id: msg.id,
        result: {
          uri: textDocument.uri,
          range: { start: { line: i, character: col }, end: { line: i, character: col + word.length } }
        }
      });
      return;
    }
  }
  send({ jsonrpc: '2.0', id: msg.id, result: null });
}

function handleMessage(msg) {
  if (msg.method === 'initialize') {
    send({
      jsonrpc: '2.0',
      id: msg.id,
      result: {
        capabilities: {
          textDocumentSync: 1,
          completionProvider: { triggerCharacters: ['.'] },
          hoverProvider: true,
          definitionProvider: true
        },
        serverInfo: { name: 'newpy-lsp', version: '0.2.0' }
      }
    });
  } else if (msg.method === 'shutdown') {
    send({ jsonrpc: '2.0', id: msg.id, result: null });
  } else if (msg.method === 'exit') {
    process.exit(0);
  } else if (msg.method === 'textDocument/didOpen') {
    docs.set(msg.params.textDocument.uri, msg.params.textDocument.text || '');
    publishDiagnostics(msg.params.textDocument.uri);
  } else if (msg.method === 'textDocument/didChange') {
    const changes = msg.params.contentChanges || [];
    if (changes.length > 0) docs.set(msg.params.textDocument.uri, changes[changes.length - 1].text || '');
  } else if (msg.method === 'textDocument/didSave') {
    publishDiagnostics(msg.params.textDocument.uri);
  } else if (msg.method === 'textDocument/didClose') {
    docs.delete(msg.params.textDocument.uri);
  } else if (msg.method === 'textDocument/completion') {
    handleCompletion(msg);
  } else if (msg.method === 'textDocument/hover') {
    handleHover(msg);
  } else if (msg.method === 'textDocument/definition') {
    handleDefinition(msg);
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
