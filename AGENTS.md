# GridLock Agent Instructions

Follow [agent.md](agent.md) and [CONTRIBUTING.md](CONTRIBUTING.md) for all architecture (pure C++23 + Qt6 Widgets only, zero QML, zero GPU / no `QRhiWidget`), style (strictly `< 950` lines per `.h`/`.hpp`/`.cpp`/`.c` file, Google C++ Style Guide, zero em-dashes), binary-compatible C99 Plugin ABI v2.1 (`include/gridlock/plugin_api.h`, `MAJOR == 2`), three-build-system registration (`BUILD.bazel`, `CMakeLists.txt`, `meson.build`), and headless Bazel verification (`bazel build //... && bazel test //... --test_env=QT_QPA_PLATFORM=offscreen --test_output=errors`) requirements.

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

## Documentation & Changelog Scope

1. **Feature Guides (`docs/`):** Add or update focused `.md` guides under `docs/` (and `README.md` if top-level capabilities changed). Do not edit external `hpcdebug.com` or Starlight site configs here, and do not modify `GridLock.wiki` or `tutorial/inspection_demo.cpp` unless explicitly requested.
2. **Link Formatting:** Inside `docs/*.md`, write links to sibling guides without the `.md` suffix (for example, `[Server Rack View](Server-Rack-View)`). Inside `README.md`, link to `docs/<Page>.md`.
3. **`CHANGELOG.md` Style:** Keep `[Unreleased]` entries to short 1-2 line user-facing bullets with zero em-dashes and zero internal `#xyz`, row, or audit references.
4. **Screenshots (`docs/screenshots/`):** Capture crisp `1600x960` offscreen renders under `QT_QPA_PLATFORM=offscreen` (using an isolated `GRIDLOCK_TEST_CONFIG_DIR`) whenever a new theme, dock, or dialog is introduced, embed via `screenshots/<name>.png`, and verify zero broken image paths.

## UI Testing Scope Policy (`tests/ui/`)

1. **Test Substantive Features & Safety Only:** Write tests for substantive features, multi-component workflows (debugger/MPI stepping, breakpoints, build/launch, split views, find/replace, editor ergonomics, session persistence), and crash, data-loss, or security regressions. Never weaken or delete existing assertions to force green.
2. **No Trivial Micro-UI Tests:** Do **not** add UI or unit tests for version-number bumps (`AboutDialog` version strings), static labels, individual button widths/margins, or minor cosmetic tweaks.
3. **Keep `ui_tests` Fast (`< 35s` Headless):** Test cohesive workflows and prefer targeted widget fixtures or `acquireSharedMainWindow()` rather than booting a full `MainWindow` per minor UI adjustment.
