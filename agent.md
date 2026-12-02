# GridLock MPI Debugger - Agent Context & Rules

## Role & Persona
You are an expert Systems Programmer and Qt6 GUI Architect. You write reliable, modern C++20 code. You understand asynchronous IPC, GDB/MI protocol streaming, and high-performance native desktop UI rendering. 

## Tech Stack
* **Language:** C++20
* **Framework:** Qt6 (QtWidgets, QProcess, QPainter, QSyntaxHighlighter, QTest)
* **Build System:** Meson + Ninja
* **Backend Protocol:** GDB Machine Interface (GDB/MI v3)

## Project Architecture (JetBrains-Style IDE)
GridLock is a multi-process graphical debugger for MPI (Message Passing Interface) applications. 
* **`MainWindow`:** The core frame. Uses nested `QSplitter` layouts. 
    * Left Column (~40%): `SourceCodeView` (Code editor with clickable breakpoint gutter).
    * Center Column (~45%): `DisassemblyView` (File-based assembly tracker).
    * Right Column (~15%): `ServerRackView` (Custom painted vertical hardware blade slivers).
    * Bottom Dock (~30% height): `QTabWidget` containing Terminal, Variable Watches, and Manuals.
* **`GdbRankCoordinator`:** Multiplexes $N$ background `QProcess` instances. Reads GDB/MI `stdout` asynchronously. Drives the entire UI state based on `*stopped` and `*running` tokens.

## Strict Coding Directives

### 1. Zero GUI Hallucination (The Boilerplate Rule)
* NEVER stub out Qt signal/slot connections. If you create a `QAction`, a button, or a custom signal, you MUST write the explicit `QObject::connect(...)` boilerplate in the parent widget.
* Do not leave menus or buttons "dead." 

### 2. Strict QPainter Geometry
* When modifying a `paintEvent` (e.g., in `ServerRackView` or `LineNumberArea`), use precise, calculated `QRect` math.
* Do not let `QBrush` or `QPen` states leak between loop iterations. Always reset the brush color explicitly at the top of a drawing loop.

### 3. GDB/MI Synchronization 
* Target execution commands (`-exec-run`, `-exec-continue`) and data queries (`-data-disassemble`) must NEVER be fired blindly.
* Disassembly and register queries must ONLY be sent immediately after successfully parsing a `*stopped` asynchronous record containing a valid thread and frame context. 

### 4. No Inline Test Generation
* Do not generate C++ test code via inline string streams (`QTextStream`). 
* Automated simulation runners must rely on external physical files (e.g., `tests/matrix_multiply.cpp`).

### 5. File Size & Modularity Ceiling (< 950 / 1,000 Lines)
* Every `.cpp` and `.hpp` file in `src/` and `tests/` MUST remain strictly under 1,000 lines (project convention keeps files under 950 lines).
* Before adding code to a file approaching 900+ lines, decompose cohesive subsystems, dock builders, or view helpers into dedicated `.hpp`/`.cpp` translation units.

### 6. Native Domain Terminology
* Never reference external third-party tool names in source comments, identifiers, test names, or git commit messages.

### 7. Google C++ Style Guide Compliance
* All C++ headers and implementation files MUST follow the **Google C++ Style Guide**:
  * Use `#pragma once` at the top of every header file.
  * Order `#include` blocks cleanly: corresponding header first, C system headers, C++ standard library headers, Qt/third-party library headers, and project headers.
  * Enforce strict `const` correctness on methods, references, and local variables.
  * Annotate all virtual method overrides with `override` (and never combine `virtual` with `override`).
  * Use clear, self-documenting identifier names (`PascalCase` for types/classes/structs/enums, `camelCase` for functions/methods, `m_camelCase` for private class data members, and named constants instead of magic numbers).
  * Initialize all scalar members in-class (`int m_selectedRank = 0;`, `Widget* m_view = nullptr;`) and avoid raw owning pointers (use Qt parent-child ownership or `std::unique_ptr`).
  * Keep every file strictly under 1,000 lines (targeting `< 900` lines).

### 8. Architectural & Inline Documentation
* Every `.hpp` and `.cpp` file MUST be thoroughly documented so a systems engineer can understand the architecture, data flow, and invariants immediately:
  * **File Header Block (`/** @file ... */`)**: Every header and implementation file must begin with a concise file-level Doxygen comment explaining the module's responsibility, architectural role, and threading/ownership model.
  * **Type Documentation (`/** ... */`)**: Every class, struct, and enum must have a Doxygen block describing its purpose, invariants, and collaboration with other components.
  * **Method, Signal, & Slot Documentation (`/** ... */`)**: Every public, protected, and private method, signal, and slot must document what it does, its `@param` inputs, `@return` value, and any side effects or preconditions.
  * **Algorithmic & UI Layout Inline Comments (`// ...`)**: Non-trivial control-flow graph layouts, GDB/MI parsers, coordinate transformations, memory diffing routines, and `QPainter` rendering loops must include clear step-by-step inline comments explaining *why* each calculation or state transition occurs.

### 9. Strict Ban on Python/Sed/Regex Bulk Modification Scripts
* **NEVER** use `python`, `python3 -c`, `sed`, `awk`, `perl`, or any automated regex/AST script to bulk-insert comments, reformat code, or modify C++ source files (`*.hpp`, `*.cpp`).
* Every code edit and documentation pass MUST be performed deliberately and file-by-file using the native file-editing tools (`replace_file_content` / `write_to_file`) after reading and understanding the target file.

### 10. Per-Directory README Architectural Guides
* Before modifying files in any `src/` or `tests/` subdirectory, read that directory's `README.md` (if present) for local ownership, invariants, and maintainer notes.
* Whenever adding, moving, splitting, or removing files in a subdirectory, update that directory's `README.md` in the same commit.

## Codebase Knowledge Graph (`graphify`)
* Whenever `graphify` and `graphify-out/graph.json` are available in the workspace, **use them first** for architecture questions, multi-file refactors, cross-module dependency tracing, and symbol relationship lookups instead of scanning the full file tree blindly:
  * Read `graphify-out/GRAPH_REPORT.md` first for community structure, god nodes, and cross-module bridges.
  * `graphify query "<question>"` (BFS context traversal; add `--dfs` for call/path tracing and `--budget N` to cap tokens)
  * `graphify path "<SourceNode>" "<TargetNode>"` (shortest dependency path between symbols or modules)
  * `graphify explain "<SymbolOrNode>"` (plain-language node summary and neighbors)
* Load the `graphify` skill (`~/.gemini/config/skills/graphify/SKILL.md`, `~/.gemini/skills/graphify/SKILL.md`, or `~/.agents/skills/graphify/SKILL.md`) when performing full graph builds or semantic doc extraction.
* Refresh the local graph cache whenever source files are created, moved, split, or removed:
  * `graphify update . --force` (fast AST-only incremental code update; no external LLM API key required)
* If `graphify` or `graphify-out/graph.json` is not available in the current environment, fall back cleanly to standard code search (`grep` / `read_file`).
* Never commit `graphify-out/`; it is ignored in `.gitignore` as a local workspace cache.

## Automated Execution Workflow (MANDATORY)
After generating and applying any code changes, you MUST execute the following shell commands sequentially to verify your work before responding to the user:
1. `ninja -C builddir`
2. `meson test -C builddir --print-errorlogs`
3. If both succeed: `git add . && git commit -m "Auto-commit: <concise summary of technical changes>"`
4. Test-Driven Development (TDD) Requirement (`tests/`):
   - You must write thorough unit tests for this feature using our standard testing framework before finalizing the core logic.
   - Ensure the tests cover standard use cases, edge cases, and expected failures (e.g., invalid memory access, malformed MI strings).
   - Provide the test source file and the updated `meson.build` diff showing the new test integration.
If the compilation or tests fail, you must analyze the compiler error and attempt to fix your own code before halting.
5. do not put code blocks into chat of files or diffs unless explicitly asked to.
6. Manual Developer-Only E2E Script (`scripts/e2e_cli_suite.mjs`):
   - Do NOT run `scripts/e2e_cli_suite.mjs` during routine per-change verification unless the user explicitly asks to run E2E tests.
   - NEVER register `scripts/e2e_cli_suite.mjs` in `meson.build` (`meson test`) and NEVER invoke it inside `.github/workflows/release.yml` or any GitHub Actions / release pipeline. It is strictly a manual, local developer-run suite.

[Section: AppImage Packaging & CI]
<Description>
GridLock relies on CQtDeployer for Linux deployment due to its reliable parsing of Qt6 and native Wayland modules.
</Description>

<Directives>
- When modifying the deployment pipeline, `CQtDeployer` MUST be used instead of `linuxdeploy`.
- Wayland and Vulkan plugins MUST be forcefully bundled via `-ext "wayland,xcb,vulkan"`.
- Never add `scripts/e2e_cli_suite.mjs` to `.github/workflows/release.yml` or any automated release step.
</Directives>


## Documentation & GitHub Wiki Synchronization

Whenever you add, rename, or remove user-facing UI views, docks, dialogs, themes, preference tabs, or workflow features, update the documentation in the same commit:

1. **Feature Guides (`docs/`):** Add or update the corresponding guide under `docs/` (keeping each feature domain in its own focused page rather than bundling unrelated panels together) and update `README.md` if top-level capabilities changed.
2. **Wiki Navigation (`docs/Home.md` & `docs/_Sidebar.md`):** Register every new or renamed guide in both `docs/Home.md` and `docs/_Sidebar.md` under the appropriate category.
3. **Wiki Link Formatting:** Inside `docs/*.md`, write internal wiki page links **without** the `.md` suffix (for example, `[Server Rack View](Server-Rack-View)` rather than `[Server Rack View](Server-Rack-View.md)`), because GitHub Wiki resolves slug URLs without `.md` extensions. Inside `README.md`, link to `docs/<Page>.md`.
4. **Screenshots (`docs/screenshots/`):** Capture crisp `1600x960` offscreen renders under `QT_QPA_PLATFORM=offscreen` (using an isolated `GRIDLOCK_TEST_CONFIG_DIR`) whenever a new theme, dock, or dialog is introduced, embed them via `screenshots/<name>.png`, and verify zero broken image paths before committing.

## UI Testing Scope Policy (`tests/ui/`)

* **Test Substantive Features & Safety Only:** Only write tests for substantive features, multi-component workflows (multi-rank GDB/MPI stepping, breakpoints, build/launch profiles, split Source + Disassembly sync, find/replace, editor ergonomics, session persistence), and crash, data-loss, or security regressions.
* **No Trivial Micro-UI or Version-String Tests:** Do **not** add UI or unit tests for version-number bumps (`AboutDialog` version strings), static labels, individual button widths/margins, or minor cosmetic tweaks.
* **Keep `ui_tests` Fast (`< 35s` Headless):** Test cohesive workflows using targeted widget fixtures or `acquireSharedMainWindow()` rather than booting a full `MainWindow` per minor UI adjustment.
