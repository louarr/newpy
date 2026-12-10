# NewPy Local Folders — MCP Server

A native NewPy desktop GUI and headless CLI **Model Context Protocol (MCP)** server that exposes user-selected local folders to **Gemini Web** (via an HTTPS tunnel) or local MCP clients.

## Features

- **Sandboxed Local Folder Access**: Only paths inside explicitly added root folders are accessible; `..` traversal, UNC/network paths, and symlinks/junctions are rejected.
- **Read-Only by Default**: Write tools (`write_file`, `create_directory`, `move_file`, `delete_file`) are disabled unless `--writable` or the GUI **Writable** checkbox is enabled.
- **Native Win32 Desktop GUI** (default) + **Headless HTTP/SSE** (`--headless`) + **Stdio** (`--stdio`).
- **CSPRNG Bearer Token Auth & CORS**: Auto-generates a 64-character hex Bearer token using the OS CSPRNG (`encoding.token_hex(32)`) and allows `https://gemini.google.com` by default.

## Exposed MCP Tools & Resources

### Read-Only Tools (Always Available)
- `list_roots` — List allowed root folders and write mode status.
- `list_directory` (`path`) — List files and subdirectories (sorted, excluding symlinks).
- `directory_tree` (`path`, `max_depth`, `max_entries`) — Recursive tree view (skips `.git`, `node_modules`, `build`, `.venv`, `__pycache__`, `target`, `.next`).
- `read_file` (`path`, `start_line`, `end_line`) — Read text file contents (bounded by 512 KB; rejects binary files).
- `search_files` (`path`, `pattern`, `max_results`) — Bounded glob search inside allowed folders.
- `grep_files` (`path`, `query`, `max_results`) — Case-insensitive text search across non-binary files.
- `file_info` (`path`) — Metadata (`exists`, `is_file`, `is_dir`, `size`, `ext`).

### Writable Tools (Require `--writable` or GUI Checkbox)
- `write_file` (`path`, `content`) — Write or overwrite a text file.
- `create_directory` (`path`) — Create a directory (including parents).
- `move_file` (`src`, `dst`) — Move or rename a file/directory (cannot move/overwrite root folders).
- `delete_file` (`path`) — Delete a file or empty directory (cannot delete root folders).

### Resource
- `local-folders://roots` — JSON summary of allowed roots and write mode.

## Building & Running

From the repository root:

```powershell
# Build executable
.\build\newpyc.exe mcp_folders\src\main.np -o build\mcp_folders.exe

# Run GUI (default)
.\build\mcp_folders.exe

# Run headless HTTP/SSE server
.\build\mcp_folders.exe --headless --root C:\path\to\folder --port 3333 --token my-secret

# Run stdio mode (for local CLI clients)
.\build\mcp_folders.exe --stdio --root C:\path\to\folder
```

### CLI Options
- `--headless` — Run HTTP/SSE server without GUI
- `--stdio` — Run MCP over stdio
- `--root <dir>` — Add allowed local root folder (repeatable)
- `--host <host>` — HTTP bind host (default: `127.0.0.1`)
- `--port <port>` — HTTP bind port (default: `3333`, `0` for ephemeral)
- `--token <token>` — Bearer auth token (auto-generated if omitted)
- `--no-auth` — Disable Bearer token authentication
- `--allow-origin <origin>` — Allow CORS origin (repeatable; default: `https://gemini.google.com`)
- `--writable` — Enable write/create/move/delete tools
- `-h, --help` — Show help

## Connecting to Gemini Web

Gemini Web (`gemini.google.com`) requires a public **HTTPS** endpoint for remote MCP servers. Run `mcp_folders` locally, then expose `http://127.0.0.1:3333` using your preferred HTTPS tunnel (e.g. `cloudflared tunnel --url http://127.0.0.1:3333`, Tailscale Funnel, or ngrok) and register `<https-tunnel-url>/mcp` with your Bearer token in Gemini Web.
