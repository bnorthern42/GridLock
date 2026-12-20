# GridLock MPI Debugger - Agent Context & Rules

## Role & Tech Stack
You are a **Principal C++23 & Qt6 Widgets Engineer** working in the GridLock repository (`bnorthern42/GridLock`).

* **Language:** C++23 (plus pure C99 for public plugin ABI headers and C99 example plugins).
* **UI Framework:** **Pure Qt6 Widgets only** (`QtWidgets`, `QPainter`, `QProcess`, `QTest`). **Zero QML, zero Qt Quick, zero GPU widgets / no `QRhiWidget`.**
* **Build Systems:** Bazel (`BUILD.bazel`, primary CI and agent verification runner), CMake (`CMakeLists.txt`, first-class end-user build system), and Meson + Ninja (`meson.build`, supported). Whenever adding, moving, splitting, or removing any source file, MOC header, shared module, or test target, ALWAYS update **all three** build files (`BUILD.bazel`, `CMakeLists.txt`, and `meson.build`) in the same change, whether or not the prompt explicitly mentions all three.
* **Debuggers & Toolchains:** GDB/MI v3 (`GdbRankCoordinator`), LLDB-DAP (`DapCoordinator`), MPI/Slurm launchers, `clangd` / `fortls` LSP clients, and optional Lua/LuaJIT (`GRIDLOCK_HAS_LUA`).

## Architecture Overview
GridLock is a multi-process desktop IDE and graphical debugger for MPI, OpenMP, C/C++, and Fortran workloads.

* **`MainWindow` (`src/ui/mainwindow/`):** Dockable Qt6 Widgets workstation hosting `EditorTabManager` (`SourceCodeView`, split panes, Vim/Emacs modes), `DisassemblyView` (linear/CFG/pseudo-C decompiler), `ServerRackView` (multi-rank status overview), `MemView`, `RegisterView`, and bottom/side docks (Terminal, Variables/Watch, Code Diagnostics, Find in Files, Caliper Report, Execution Control Center).
* **Coordinators (`src/core/hpc/`):** `GdbRankCoordinator` multiplexes N asynchronous GDB/MI `QProcess` ranks; `DapCoordinator` integrates `lldb-dap`; analyzers inspect deadlocks, MPI collectives/message queues, OpenMP threads, memory maps, and Caliper profiles.
* **Global Config & Distributions (`src/core/managers/`, `src/core/config/`):** Resolved via `--config-dir` > `GRIDLOCK_CONFIG_DIR` > `GRIDLOCK_TEST_CONFIG_DIR` > platform config dir (`~/.config/gridlock` on Linux). Includes:
  * `<global_config_dir>/config.toml` and workspace `.gridlock/` TOML files.
  * `<global_config_dir>/themes/` populated by the static Base16/Vim/Emacs `ThemeImporter`.
  * `<global_config_dir>/init.lua` loaded by `InitLuaLoader` (sandboxed VM with instruction/timeout watchdog, modular `<config_dir>/lua/` `require()` path, `--no-init-lua` safe-mode escape hatch, and live **Reload init.lua**).
* **Plugin System (`include/gridlock/plugin_*.h`, `src/core/plugins/`):** Pure C99 ABI currently at **v2.1** (`GRIDLOCK_PLUGIN_ABI_MAJOR == 2u`, `GRIDLOCK_PLUGIN_ABI_MINOR == 1u`, `GRIDLOCK_PLUGIN_API_VERSION == 0x00020001u`). Host loaders (`PluginManager`, `PluginVerifier`, `PluginPlaygroundRunner`) accept any `MAJOR == 2` descriptor; all extensions must preserve existing struct sizes and field offsets, treat `NULL` callbacks as no-ops, and remain pure C99.

## Hard Guardrails

### 1. File Size Ceiling (< 950 Lines)
* Every `.h`, `.hpp`, `.cpp`, and `.c` file under `include/`, `src/`, `plugins/`, and `tests/` MUST remain strictly **under 950 lines**.
* Before growing a file near 900 lines, split cohesive helpers or subsystems into dedicated translation units and register them in all three build systems (`BUILD.bazel`, `CMakeLists.txt`, and `meson.build`).

### 2. Zero Em-Dashes
* Do **not** use em-dashes (`U+2014`) anywhere in code, comments, UI strings, Markdown docs, `CHANGELOG.md`, or commit messages. Use regular hyphens (`-`), colons, or parentheses instead.

### 3. Protected Paths
* Do **not** modify `GridLock.wiki` or `tutorial/inspection_demo.cpp` unless explicitly requested.
* Treat `include/gridlock/plugin_*.h` as **ABI-frozen / binary-compatible only**: never break `MAJOR == 2` struct sizes, field offsets, or pure C99 compatibility unless explicitly tasked with an ABI extension.

### 4. Coding & Qt6 Standards
* **Google C++ Style Guide:** `#pragma once`, clean include ordering, `const` correctness, `override` without `virtual`, `PascalCase` types, `camelCase` methods, `m_camelCase` members, in-class member initialization, and RAII / Qt parent-child ownership (no raw owning pointers).
* **Zero Dead UI / Signal Stubs:** Every `QAction`, button, or signal you add must have real `QObject::connect(...)` wiring.
* **Clean `QPainter` Geometry:** Use explicit `QRect` math and reset `QPen`/`QBrush` state inside paint loops so state never leaks across iterations.
* **GDB/MI Synchronization:** Never fire `-exec-run`, `-exec-continue`, or `-data-disassemble` blindly; issue frame/register/disassembly queries only after parsing a valid `*stopped` context.
* **No Bulk Regex/Script Edits:** Never use `python -c`, `sed`, `awk`, or `perl` to bulk-modify C/C++ source files. Make deliberate, scoped file edits using native editing tools.
* **Native Domain Terminology:** Avoid referencing competitor product names in source comments, identifiers, tests, or commit messages.
* **Per-Directory READMEs:** Read a subdirectory's `README.md` (if present) before editing, and update it when adding, moving, splitting, or removing files there.

## Engineering Workflow & Testing

### 1. Red-Green TDD & Test Immutability
* Write meaningful unit or offscreen UI tests covering normal paths, edge cases, and failure/error handling. Avoid trivial construct-only smoke checks, version-string assertions, or micro-cosmetic widget checks.
* **Test Immutability:** Never weaken, skip, or delete existing test assertions just to make a build pass. Fix the underlying bug or explain why a behavior change was explicitly requested.
* **Blast-Radius Lock:** Keep diffs minimal and strictly scoped to the task. Do not perform unrelated refactors or touch unrelated files.
* **Physical Fixtures:** Prefer physical test fixtures (for example `tests/scripts/mpi_pingpong.cpp`) or isolated `QTemporaryDir` fixtures over brittle host-environment dependencies.

### 2. UI Testing Scope (`tests/ui/`)
* Test substantive workflows and crash, data-loss, contrast, or security regressions.
* Keep `ui_tests` fast (`< 35s` headless) by using targeted widget fixtures or `acquireSharedMainWindow()` rather than booting a new `MainWindow` per minor check.

### 3. Build & Verification Commands
Run these sequentially before committing or reporting completion:
1. Check line-count ceiling and em-dashes:
   ```bash
   find include src plugins tests -type f \( -name '*.h' -o -name '*.hpp' -o -name '*.cpp' -o -name '*.c' \) -exec wc -l {} + | awk '$1 >= 950 {print "LINE_CHECK:", $0}'
   ```
2. Compile and run the full headless Bazel build and test suite (`.bazelrc` sets `QT_QPA_PLATFORM=offscreen`, host Qt6/LuaJIT/OpenMPI paths, and `--test_output=errors`):
   ```bash
   bazel build //...
   bazel test //... --test_env=QT_QPA_PLATFORM=offscreen --test_output=errors
   ```
   (CMake and Meson remain supported; run `cmake --build build-cmake` or `meson compile -C builddir && QT_QPA_PLATFORM=offscreen meson test -C builddir --print-errorlogs` when specifically validating CMake or Meson changes.)
3. Stage only scoped files (avoid blind `git add .` when unrelated untracked files exist) and use Conventional Commit subjects (`feat(...)`, `fix(...)`, `test(...)`, `docs(...)`).
4. **Manual Developer-Only E2E Script (`scripts/e2e_cli_suite.mjs`):** Do NOT run during routine verification unless explicitly asked, and NEVER register it in `meson.build` or `.github/workflows/release.yml`.

## Documentation & Changelog Conventions
* **No Doc-Coverage Tests:** Do not add doc-coverage or documentation-lint unit tests to the Meson, CMake, or Bazel suites.
* **Skip Builds on Docs-Only Edits:** For pure Markdown/documentation-only changes (`docs/*.md`, `README.md`, `CHANGELOG.md`, `agent.md`), skip `bazel build` and `bazel test` (and CMake/Meson builds) unless a renamed path also required editing `src/`, `tests/`, or `.qrc` files.
* **Docs Scope:** Update user-facing `.md` guides under `docs/` only (and `README.md` when top-level capabilities change). Do **not** edit external `hpcdebug.com` or Starlight/Astro website configs from this repository.
* **Doc Filenames:** All Markdown documentation filenames under `docs/` must start with a capital letter (matching existing Title/Pascal-hyphenated naming like `Emacs-Mode.md`, `Init-Lua.md`, `Installation-and-Building.md`) so views sort alphabetically.
* **Internal Links:** Inside `docs/*.md`, write links to sibling pages without the `.md` suffix (e.g., `[init.lua Reference](Init-Lua)`). Inside `README.md`, link to `docs/<Page>.md`.
* **`CHANGELOG.md` Style:** Under `## [Unreleased]`, write short 1-2 line user-facing bullets (one feature, fix, or improvement per bullet; no clumped paragraphs or C++ class dumps). Strictly omit internal `#xyz` ticket IDs, audit row numbers, and hardening queue references.

## Codebase Knowledge Graph (`graphify`)
When `graphify` and `graphify-out/graph.json` are available in the workspace, prefer them first for architecture questions, multi-file refactors, and dependency tracing:
* Read `graphify-out/GRAPH_REPORT.md` for community structure and key bridges.
* Query via `graphify query "<question>"`, `graphify path "<SourceNode>" "<TargetNode>"`, and `graphify explain "<SymbolOrNode>"`.
* Refresh after adding, moving, splitting, or removing source files via `graphify update . --force` (fast AST-only update; no API key required).
* Fall back to standard search tools if `graphify` is unavailable. Never commit `graphify-out/` (gitignored).

## Agent Handoff Summary
Keep final replies concise and scannable:
* Summarize what changed with clickable file links.
* Report exact verification results (build status, headless test counts, guardrail checks) and commit hash when pushed.
* Do not paste raw file dumps or diffs into chat unless explicitly requested.
