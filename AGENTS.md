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

## Documentation & GitHub Wiki Synchronization

Whenever you add, rename, or remove user-facing UI views, docks, dialogs, themes, preference tabs, or workflow features, update the documentation in the same commit:

1. **Feature Guides (`docs/`):** Add or update the corresponding guide under `docs/` (keeping each feature domain in its own focused page rather than bundling unrelated panels together) and update `README.md` if top-level capabilities changed.
2. **Wiki Navigation (`docs/Home.md` & `docs/_Sidebar.md`):** Register every new or renamed guide in both `docs/Home.md` and `docs/_Sidebar.md` under the appropriate category.
3. **Wiki Link Formatting:** Inside `docs/*.md`, write internal wiki page links **without** the `.md` suffix (for example, `[Server Rack View](Server-Rack-View)` rather than `[Server Rack View](Server-Rack-View.md)`), because GitHub Wiki resolves slug URLs without `.md` extensions. Inside `README.md`, link to `docs/<Page>.md`.
4. **Screenshots (`docs/screenshots/`):** Capture crisp `1600x960` offscreen renders under `QT_QPA_PLATFORM=offscreen` (using an isolated `GRIDLOCK_TEST_CONFIG_DIR`) whenever a new theme, dock, or dialog is introduced, embed them via `screenshots/<name>.png`, and verify zero broken image paths before committing.

## UI Testing Scope Policy (`tests/ui/`)

1. **Test Substantive Features & Safety Only:** Write tests only for substantive features, multi-component workflows (debugger/MPI stepping, breakpoints, build/launch, split views, find/replace, editor ergonomics, session persistence), and crash, data-loss, or security regressions.
2. **No Trivial Micro-UI Tests:** Do **not** add UI or unit tests for version-number bumps (`AboutDialog` version strings), static labels, individual button widths/margins, or minor cosmetic tweaks.
3. **Keep `ui_tests` Fast (`< 35s` Headless):** Test cohesive workflows and prefer targeted widget fixtures or `acquireSharedMainWindow()` rather than booting a full `MainWindow` per minor UI adjustment.
