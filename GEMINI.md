# GridLock Gemini Agent Instructions

Follow [agent.md](agent.md), [AGENTS.md](AGENTS.md), and [CONTRIBUTING.md](CONTRIBUTING.md) for all architecture, coding standards (`< 800` lines per C++ file, C++23), frozen C99 plugin ABI rules (`include/gridlock/plugin_api.h`), and headless Meson test verification (`QT_QPA_PLATFORM=offscreen meson test -C builddir --print-errorlogs`).

## Codebase Knowledge Graph (`graphify`)

When `graphify` and `graphify-out/graph.json` are available in this workspace, **use them first** before scanning the codebase blindly:

- Read `graphify-out/GRAPH_REPORT.md` for community layout, god nodes, and cross-module bridges.
- Query the existing graph via `graphify query "<question>"`, `graphify path "<SourceNode>" "<TargetNode>"`, and `graphify explain "<SymbolOrNode>"`.
- Re-index after adding, moving, splitting, or removing source files using `graphify update . --force` (fast AST-only update, no API key required).
- If `graphify` or `graphify-out/graph.json` is unavailable, fall back cleanly to standard search tools.
- Never commit `graphify-out/` (gitignored local cache).
