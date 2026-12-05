# gitmsg

A fast, native `git commit` message generator written in **NewPy** (`newpy.toml` project).

Supports **offline heuristics** (zero setup, instant), **local Ollama** (`localhost:11434`), **Gemini API** (`GEMINI_API_KEY`), and **OpenAI-compatible APIs** (`OPENAI_API_KEY` + optional `OPENAI_BASE_URL`).

## Build & Test

```powershell
# Type-check project + tests
newpyc check gitmsg

# Run unit tests
newpyc test gitmsg

# Build native executable (gitmsg/target/gitmsg.exe)
newpyc build gitmsg --force
```

## Usage

```powershell
# Interactive mode (auto-selects Gemini / OpenAI / Ollama, or falls back to offline heuristic)
gitmsg

# Stage modified tracked files and generate interactively
gitmsg -a

# Force instant offline mode (no network / API key required)
gitmsg --offline

# Print the suggested message only (great for scripts)
gitmsg --dry-run

# Commit immediately with bullet-point body
gitmsg --yes --body

# Use local Ollama with a specific model
gitmsg --provider ollama --model qwen2.5-coder:7b

# Create starter ~/.gitmsg.toml config
gitmsg --init-config

# Auto-fill commit messages when running plain `git commit`
gitmsg --install-hook
```

## Configuration

Set environment variables (`GEMINI_API_KEY`, `OPENAI_API_KEY`, `OPENAI_BASE_URL`, `OLLAMA_HOST`, `OLLAMA_MODEL`, `GITMSG_PROVIDER`, `GITMSG_MODEL`) or edit `~/.gitmsg.toml`.
