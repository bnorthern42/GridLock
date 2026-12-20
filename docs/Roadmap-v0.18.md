# GridLock v0.18.0 Roadmap

GridLock **`v0.18.0`** builds on the `v0.17.5` baseline with a multi-language refactoring and code manipulation framework, unified detachable panes with Lua layout scripting, a full asynchronous Git workbench and top-level `VCS` menu, OS-thread deadlock/contention visibility, UI/UX and LSP completion polish, and a Bazel-powered CI and developer verification loop while keeping **CMake** first-class for users and **Meson** supported.

> For the shipped `v0.17` milestone, see [Roadmap (v0.17)](Roadmap), [CHANGELOG.md](../CHANGELOG.md), and [hpcdebug.com](https://hpcdebug.com).

---

## Scope & Architecture Guardrails

- **Pure C++23 & Qt6 Widgets:** Zero QML, zero `QtWebEngine`, and zero GPU rendering (`QRhiWidget` is not used); all views and visualizers remain native Qt6 Widgets / `QPainter`.
- **Three Build Systems:** **CMake** is the first-class user source build, **Bazel** is the primary CI and fast incremental developer build/test runner, and **Meson** remains supported for builds and release packaging.
- **Target Scope:** Focused on HPC education, small research labs, and small-scale 2-to-16-rank MPI and OpenMP development runs (with single-host inspection up to 256 ranks).
- **Optional Runtime Integrations Only:** Mirroring the existing optional LLNL Caliper (`libcaliper` / `.cali`) integration, every optional HPC tool integration is discovered at runtime or via optional presets/importers with zero hard build-time dependencies.

---

## Completed on `master` for `v0.18.0` (Done)

### Refactoring & Code Manipulation Framework
- [x] **Core Types, Validator & Atomic Undo Transactions** - Implemented UTF-8 byte-offset coordinate types, revision-guarded snapshots, `std::expected` error modeling (`RefactorTypes`), preflight validation (`RefactorValidator`), and atomic single-step undo application across open `BufferEngine` documents and disk files (`WorkspaceEditTransaction`).
- [x] **Polymorphic Action Registry, Providers & Async LSP Adapter** - Added inverted polymorphic actions (`IRefactorAction`), `ILanguageRefactorProvider`, `RefactorRegistry`, `RefactorService`, composition-based C, C++, Fortran, and dialect-aware Assembly providers, and async `LspRefactorAdapter` with UTF-8/UTF-16 mapping, capability gating, and stale-revision checks.
- [x] **Local C/C++ Refactor & Generation Engines** - Implemented `ExtractRefactorEngine` (Extract Function / Method with parameter and return-type inference), `ConstructorGenerator` (declaration-ordered member initializer lists and `explicit`), `SpecialMembersGenerator` (Rule of 5 in `Default`/`Delete`/`Stub` modes), `ComparisonOperatorGenerator` (`operator==`, `operator!=`, and C++20 defaulted `operator<=>`), and `HeaderSourceMover` (synchronized `.hpp` <-> `.cpp` moves).
- [x] **Themed Refactor UI, Submenu & Command Palette** - Added `RefactorPreviewDialog`, `FieldMethodPickerDialog`, and `ExtractDialog`, wired the dynamic **Refactor / Generate** context and Edit submenus via `EditorRefactorController`, enabled single-step atomic undo grouping across multi-file moves, and registered searchable **Command Palette** actions.

### Unified Detachable Panes & Lua Layout Scripting
- [x] **Unified `DetachablePaneHost` & `IDetachablePane` Architecture** - Consolidated pop-out, redock, dock-area moving, geometry persistence, and live theme syncing for all registered tool and dock panes (Git, Debug/MPI/OpenMP, Binary/Memory, Core/Tools, and dynamic plugin panels) under `DetachablePaneHost` and `PaneLayoutController`.
- [x] **Floating Window Ergonomics & Lua `gl.layout.*` API** - Added resizable floating pop-out windows, a single left-side **Pop Out / Redock** toggle, a themed **Move** dropdown menu, and Lua `gl.layout.*` scripting control.

### Git Workbench & Top-Level `VCS` Menu
- [x] **Dedicated Git Dock & `VCS` Menu** - Added a standalone Git rail button with vector iconography and a top-level `VCS` menu dropdown (with `Init Repository...` disabled when already inside a Git repository).
- [x] **Async Git Services Suite** - Implemented non-blocking argument-array `QProcess` services covering notes (`GitNotesService`), bisect/reflog/worktrees/submodules (`GitPowerOpsService`), setup/config/clone (`GitSetupConfigService`), branches/merges/tags/remotes/grep (`GitWorkflowService`), patching/format-patch/send-email (`GitPatchEmailService`, plus dry-run-by-default Lua plugin API), repo maintenance/sparse-checkout (`GitAdminService`), and dynamic plumbing command catalog (`GitPlumbingService`).
- [x] **Commit Graph, Split Inspector & Conflict Resolution** - Added a multi-lane colored commit graph, split commit inspector with dual-gutter themed diffs, open-in-editor actions, and built-in merge conflict resolution (`Accept Ours` / `Accept Theirs` / `Accept Both`).

### Debugging, Runtime Inspection & Scripting
- [x] **OS-Thread Lifecycle, Contention & Deadlock Visibility** - Added foundational 1:1 OS kernel thread tracking, mutex/condvar contention tracing (`libgridlock_pthread.so`), and wait-for deadlock cycle detection integrated with debugger thread queries.
- [x] **Compare Ranks in Memory Tabbed Diff View** - Fixed multi-rank memory diffing and added a tabbed per-rank / per-thread memory comparison view inside `MemView`.
- [x] **Lua-Scriptable Headless Batch Mode & Menu Separators** - Extended headless Batch Mode to execute user Lua scripts for builds, launches, breakpoint callbacks, and structured output, and added Lua plugin menu separator support.

### UI/UX, LSP Completion, Reference Manual & Build/CI Hardening
- [x] **LSP Completion Popup & Doxygen Preview Drawer** - Fixed Wayland/X11 cursor anchoring and premature dismissal on `LspCompletionPopup` and `LspCompletionPreviewDrawer`, formatted Doxygen tags using theme-only palette colors, and added an **Always** / **Hover only** display preference.
- [x] **Light/Dark Theme Parity, WCAG Contrast, HiDPI & Accessibility Polish** - Completed paint-path and GUI-thread hotfixes, WCAG `>= 4.5:1` contrast normalization, polarity-keyed `FileIconProvider` caching, scoped `#objectName` QSS, Preferences validation/rollback on Cancel, `QFontMetrics`-based HiDPI sizing, keyboard focus rings, `setAccessibleName` labels, soft word wrap in `EditorViewport`/`TextLayoutCache`, slimmed editor tabs, faint edge-column guide line, inline Project Explorer file/folder creation, gutter right-click fix, exit prompt opt-out, and optional (default-off) project tree & editor tab color highlighting (with Lua API).
- [x] **Offline Reference Manuals & `ref:gdb` Resolution** - Embedded all `docs/reference/*.md` manuals (including `ref:slurm` and `ref:gdb`) into `resources/gridlock.qrc`, added `ref:*` link routing in `HtmlDocBrowser`, cleaned up Markdown rendering for `QTextBrowser`, and fixed companion `.md` navigation across working directories.
- [x] **Bazel Primary CI & Developer Test Runner** - Transitioned GitHub Actions CI and agent verification to **Bazel** (all 48 headless test targets green) while keeping **CMake** first-class for users and **Meson** supported for builds and release packaging.

---

## In Progress (Pre-`v0.18.0` Release Cut)

- [ ] **Pre-Release C++ & Qt UI Audit Sweep** - Run final `qt-cpp-review` and `qt-ui-design` checks across newly landed `v0.18.0` subsystems and resolve any remaining defects.
- [ ] **End-to-End Refactor & Cross-Dock Regression Hardening** - Expand headless `QT_QPA_PLATFORM=offscreen` coverage for full end-to-end refactor workflows, dock teardown order, and rapid light/dark theme switching.
- [ ] **`v0.18.0` Packaging & Release Cut** - Verify `x86_64` and `aarch64` `.deb` and AppImage artifacts across target Linux distributions, finalize `CHANGELOG.md`, and cut `v0.18.0`.

---

## Planned (Post-`v0.18.0` / Future)

### Additional Language Refactor Providers & Container DWARF Support
- [ ] **Additional Language Refactor Providers** - Add opt-in providers for Rust, Zig, Odin, Python, and other languages on top of the existing `ILanguageRefactorProvider` registry with zero core edits.
- [ ] **Community-Driven DWARF Container Support** - Expand DWARF pretty-printing and container inspection for Rust, Zig, and Odin binaries.

### Optional LLNL, ORNL, Argonne & Academic HPC Tool Integrations
All integrations below remain strictly **optional runtime integrations** with zero hard build dependencies:
- [ ] **LLVM / LLNL Archer (OpenMP Data Race Detection)** - Optional `-fsanitize=thread` + OMPT launch preset that parses Archer race reports into the **Code Diagnostics** dock with clickable source/line jumps.
- [ ] **UTK ICL PAPI (Hardware Performance Counters)** - Optional hardware counter preset selector paired with the existing optional LLNL Caliper Profiler sidebar.
- [ ] **LLNL STAT (`stat-cl`) Stack-Trace Prefix Trees** - Optional deadlock/hang stack-trace prefix-tree capture and equivalence-class jump-to-rank workflow for multi-rank stalls.
- [ ] **Argonne Darshan (MPI/POSIX I/O Characterization)** - Optional `LD_PRELOAD` I/O profiling preset displaying per-file summary tables and pure-`QPainter` bar charts.
- [ ] **Follow-On Optional Tooling Candidates** - Evaluate lightweight runtime/importer hooks for LLNL PnMPI chaining, LLNL Adiak run metadata, LLNL Flux launch backend, LLNL Spack environment discovery, MUST MPI correctness preset, and TAU/HPCToolkit trace importers.

### Extended Cluster & Regression Coverage
- [ ] **Expanded Local 2-Container Slurm + MPI Docker Coverage** - Extend end-to-end launch, `sbatch`/`srun` staging, and attachment tests using GridLock's local Docker Compose harness (`tests/scripts/run_slurm_docker_tests.mjs`).
- [ ] **Golden GDB/MI Regression Fixtures** - Expand cross-version GDB and compiler MI transcript regression fixtures toward `v1.0`.
