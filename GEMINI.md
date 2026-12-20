# GridLock Gemini Agent Instructions

Follow [agent.md](agent.md), [AGENTS.md](AGENTS.md), and [CONTRIBUTING.md](CONTRIBUTING.md) for all architecture, coding standards (`< 950` lines per C++ file, C++23), frozen C99 plugin ABI rules (`include/gridlock/plugin_api.h`), three-build-system registration (`BUILD.bazel`, `CMakeLists.txt`, `meson.build`), and headless Bazel test verification (`bazel build //... && bazel test //... --test_env=QT_QPA_PLATFORM=offscreen --test_output=errors`).

## Codebase Knowledge Graph (`graphify`)

When `graphify` and `graphify-out/graph.json` are available in this workspace, **use them first** before scanning the codebase blindly:

- Read `graphify-out/GRAPH_REPORT.md` for community layout, god nodes, and cross-module bridges.
- Query the existing graph via `graphify query "<question>"`, `graphify path "<SourceNode>" "<TargetNode>"`, and `graphify explain "<SymbolOrNode>"`.
- Re-index after adding, moving, splitting, or removing source files using `graphify update . --force` (fast AST-only update, no API key required).
- If `graphify` or `graphify-out/graph.json` is unavailable, fall back cleanly to standard search tools.
- Never commit `graphify-out/` (gitignored local cache).

## Documentation & GitHub Wiki Synchronization

Whenever you add, rename, or remove user-facing UI views, docks, dialogs, themes, preference tabs, or workflow features, update the documentation in the same commit:

1. **Feature Guides (`docs/`):** Add or update the corresponding guide under `docs/` (keeping each feature domain in its own focused page rather than bundling unrelated panels together) and update `README.md` if top-level capabilities changed.
2. **Wiki Navigation (`docs/Home.md` & `docs/_Sidebar.md`):** Register every new or renamed guide in both `docs/Home.md` and `docs/_Sidebar.md` under the appropriate category.
3. **Wiki Link Formatting:** Inside `docs/*.md`, write internal wiki page links **without** the `.md` suffix (for example, `[Server Rack View](Server-Rack-View)` rather than `[Server Rack View](Server-Rack-View.md)`), because GitHub Wiki resolves slug URLs without `.md` extensions. Inside `README.md`, link to `docs/<Page>.md`.
4. **Screenshots (`docs/screenshots/`):** Capture crisp `1600x960` offscreen renders under `QT_QPA_PLATFORM=offscreen` (using an isolated `GRIDLOCK_TEST_CONFIG_DIR`) whenever a new theme, dock, or dialog is introduced, embed them via `screenshots/<name>.png`, and verify zero broken image paths before committing.
