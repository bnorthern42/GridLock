# GridLock Agent Instructions

Follow [agent.md](agent.md) and [CONTRIBUTING.md](CONTRIBUTING.md) for all architecture, style (`< 800` lines per C++ file, C++23, Google C++ Style Guide), C ABI (`include/gridlock/plugin_api.h`), and headless Meson test (`QT_QPA_PLATFORM=offscreen meson test -C builddir --print-errorlogs`) requirements.

## Codebase Knowledge Graph (`graphify`)

When `graphify` and `graphify-out/graph.json` are available in this workspace, **use them first** for codebase architecture questions, multi-file refactors, and dependency tracing instead of scanning raw files blindly:

1. Check `graphify-out/GRAPH_REPORT.md` for community structure, god nodes, and cross-module bridges.
2. Query the graph directly before falling back to broad `grep` scans:
   - `graphify query "<question>"` (BFS traversal; add `--dfs` for call/path tracing or `--budget 1500`)
   - `graphify path "<SourceNode>" "<TargetNode>"` (shortest dependency path)
   - `graphify explain "<SymbolOrNode>"` (node relationships and neighbors)
3. Refresh the local index after creating, moving, splitting, or deleting source files:
   - `graphify update . --force` (fast AST-only incremental update; no external API key needed)
4. If `graphify` or `graphify-out/graph.json` is unavailable, fall back normally to standard search tools.
5. Never commit `graphify-out/`; it is ignored in `.gitignore` as a local cache.
