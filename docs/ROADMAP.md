# GridLock Engineering Roadmap

GridLock is currently on **`v0.15.1`** (unified menu hierarchy, dock/perspective persistence, cross-pane debugging & EventPoint synchronization, local process attach parity, updated `2x` HiDPI/installer documentation, Wave 1 & Wave 2 stability/UX hardening, and first-class x86/ARM assembly debugging). For the complete history of shipped releases and capabilities, see [CHANGELOG.md](https://github.com/bnorthern42/GridLock/blob/master/CHANGELOG.md) and the user guides in `docs/` (published live at [bnorthern42.github.io/GridLock](https://bnorthern42.github.io/GridLock/)). For active quality-gate tracking, see [Stability Audit](Stability-Audit).

> [!IMPORTANT]
> **Scope Boundary:** GridLock focuses on local workstation MPI debugging, remote `gdbserver` / `qemu-user` target attachment (`remote.toml`), and opt-in Slurm batch submission (`sbatch` / `squeue` / `scontrol` with per-rank `gdbserver --multi` auto-attach, experimental on production clusters).

---

## Completed in `v0.15.1`

- [x] **IDE Layout Ergonomics, Menu Hierarchy & Dock/Perspective Persistence:**
  - Unified `&Debug` menu construction, canonical cross-platform shortcuts, grouped execution toolbar dividers, Command Palette parity, right-dock tab ordering (`Variables | Registers | Watch | Symbols` and `Call Stack | Breakpoints | Server Rack`), `SOURCE` default `Build` console, and screen-clamped window/dock state persistence.
- [x] **Cross-Pane Debugging Workflows, Local Process Attach Parity & Full EventPoint Sync:**
  - Unified local `/proc` attach with `DEBUG` perspective switching, ELF loading, and multi-rank chrome; synced all enabled EventPoint types and live hit history bidirectionally; added `DifferentialGrid` rank focus, `ServerRackView` blade actions, DWARF `Jump in MemView` / `Inspect Struct Layout...`, and Meson/CMake/Make build-before-run detection.
- [x] **Documentation & HiDPI Visual Suite:**
  - Regenerated all `2x` HiDPI Light & Dark screenshots, added interactive `scripts/install.sh` TUI & `--doctor` captures, created [Preferences Reference](Preferences), and updated `AboutDialog` to report `Plugin C99 ABI v2.0` from header macros.

---

## Completed in `v0.15.0`

- [x] **Stability & Static Analysis Hardening** ([Stability Audit](Stability-Audit)):
  - Resolved 100% of Wave 1 and Wave 2 stability audit findings plus verified `CodeChecker` (`clangsa` + `clang-tidy`) static-analysis findings across core, debugger, MPI, editor, and UI subsystems.
- [x] **Desktop UX & WCAG Accessibility Pass (`116 / 116`)** ([UI Audit](UI-Audit)):
  - Standardized WCAG AA Light/Dark contrast, font-metric scaling, keyboard navigation, async non-blocking I/O (`/proc`, `man`, DWARF, package queries, replace-in-files), and responsive scrollable dialogs across all docks and dialogs.
- [x] **First-Class x86 & ARM Assembly Debugging & Workstation Ergonomics:**
  - Added single-file `.s`/`.S`/`.asm` build profiles, automatic `Disassembly`/`Registers`/`MemView` layout focus, `[Registers & ELF Symbols]` inspection in `VariablesDockWidget`, and an interactive x86-64 System V ABI assembly tutorial.
  - Relocated `Symbols / Strings` to the right inspection tab group (`Variables | Registers | Watch | Symbols`), added Execution & Stepping toolbar visual grouping, label toggle, and button-size preferences, upgraded `scripts/install.sh` with an interactive TUI wizard, and shipped multi-resolution hicolor application icons.

---

## Completed in `v0.14.2` (Hotfix)

- [x] **Execution Control Center & Timepoint Reliability Hotfixes** ([User Manual: UI and Debugging](User-Manual-UI-and-Debugging)):
  - Made the floating **Execution Control Center** popup interactively resizable (`760×520` minimum, `960×660` default, bottom-right `QSizeGrip`, and persisted window size across open/close cycles).
  - Placed the Event Points table and bottom detail card inside a non-collapsible vertical `QSplitter` (`220px / 360px` initial split, `150px` minimum table height) so multiple timepoint rows remain visible without clipping.
  - Added `.gridlock/workspace.toml` `[event_points]` (plus `QSettings` fallback) timepoint persistence and automatic multi-run re-arming with `GdbRankCoordinator` / `DapCoordinator` on every launch/attach while clearing stale run starts.
  - Wired immediate `Log message` action edits and runtime `{rank}` / `{file}` / `{line}` / `{id}` / `{point}` / `{dt}` template expansion on `T0`/`T1` hits to **Hit History**, **Timing Metrics**, and **Program Output**, with automatic non-stopping continuation in GDB and DAP backends.

---

## Completed in `v0.14.1`

- [x] **Dynamic All-Register Discovery & SIMD Vector Lanes** ([Registers and SIMD Inspection](Registers-and-SIMD-Inspection)):
  - Multi-architecture dynamic GDB/MI register discovery (`x86-64`, `AArch64`, `RISC-V`) with collapsible categories (`General Purpose`, `Pointer & Frame`, `Status & Control`, `FPU`, `SIMD / Vector`, `Mask Registers`), expandable FPU/SSE/AVX/AVX-512/NEON vector lanes (`f32`, `f64`, `i32`, `i64`, `hex`) with per-lane step diffing, interactive AVX-512 `k0`–`k7` opmask toggles, decoded `RFLAGS`/`MXCSR`/`NZCV`/`FPCR`/`fcsr` status bitfields, typed `x/FMT` memory jumps, and one-click hardware address watchpoint shortcuts.
- [x] **MPI Message Queue & Unmatched Request Inspector (`MPIR` / `mqs_`)** ([MPI Message Queue Inspector](MPI-Message-Queue-Inspector)):
  - Portable `mpi_interface.h` (`mqs_*`) adapter for OpenMPI (`libompi_dbg_msgq.so`) and MPICH (`libtvmpich.so`) via `dlopen` and GDB/MI `-data-read-memory-bytes` bridging, exposing **Posted Receives**, **Pending Sends**, **Unexpected Messages** (with clickable `Buffer Addr` -> Memory View), and an interactive **2D Rank-by-Rank Communication Matrix** with click-to-filter `(src, dst)` isolation.
- [x] **Workspace Perspectives, Execution Control Center & Gutter Refinements:**
  - Shape-by-event-type and color-by-MPI-rank gutter markers, dynamic multi-point gutter width scaling with min/max preferences, cross-rank/cross-file `T0 -> T1` timepoint intervals with live timing logs and dedicated context menus, `SOURCE`-perspective hiding of `SYMBOLS`/`STRINGS` tabs, floating-popup default for the Execution Control Center, and Lua popup `Escape` focus/sizing fixes.

## Completed in `v0.14.0`

- [x] **Native `PieceTable` + Tree-Sitter Editor Engine & Multi-View Workspace:**
  - Replaced `QPlainTextEdit` / `QTextDocument` / `QSyntaxHighlighter` with a persistent AVL UTF-8 byte-offset `PieceTable` (`MappedFileLoader` zero-copy `QFile::map` + `std::memchr` newline indexing for instant `64+ MiB` / `1,000,000+` line files), `SelectionSet` (multi-cursor, `Ctrl+D`, UTF-8 column/box selection via `Shift+Alt+Drag` & `Ctrl+Shift+Alt+Up/Down`, and single-pass `O(P+K)` batch edits), `EditHistory`, and unified `AnchorStore` (`Breakpoint`, `RankPC`, `Diagnostic`, `GitDiff`, `Extmark` EOL virtual text & multi-line `virt_lines`).
  - Incremental `TreeSitterService` (`-Dtreesitter=auto`) driving theme-aware syntax highlighting, instant `Ctrl+Shift+O` AST symbol outline (`AstOutline`), `Alt+Up`/`Alt+Down` AST selection expansion/shrink, `EditorViewport` sticky scope headers (`editor.sticky_scroll`), opt-in Vim modal editing (`VimInputHandler`), and `2 MB` viewport-windowed highlighting on huge files.
  - True shared-`BufferEngine` split editor panes (`Ctrl+\`), inline per-rank value lenses (`InlineRankLensService`), Execution Control Center (`Ctrl+Shift+B`) & Event Point Editor, MPI Collective Mismatch Analyzer & PMPI Queue Inspector (`libgridlock_pmpi.so`), symbolic/pending function breakpoints (`-break-insert -f`), zero-recompile non-stopping tracepoints/logpoints (`gl.dbg.add_breakpoint` + `gl.dbg.eval`), GDB `set substitute-path` source remapping (`SourcePathMapper`), automatic `[ASM STEP]` sourceless frame stepping (`DebugStepModeController`), SysV AMD64 ABI register argument decoding + one-click type casts (`SysVAmd64AbiDecoder`), deterministic `SOURCE / SPLIT / CFG / DECOMPILER / BINARY` layout state sync, and equivalent CMake/Bazel local build systems.

## Completed in `v0.13.0`

- [x] **Extensible Plugin System v2.0 (C99 ABI + C++23 + Optional Lua/LuaJIT Host + Interactive Plugin Playground & 2D Vector Canvas):**
  - Modular zero-core-linkage C99 ABI v2.0 (`GRIDLOCK_PLUGIN_API_VERSION = 0x00020000u`) across 8 sub-tables (`core`, `buf`, `keymap`, `autocmd`, `dbg`, `ui`, `marks_regs`, `diag`) backed by polymorphic `IPluginSubsystem` cleanup and direct `BufferEngine` / `AnchorStore` binding.
  - Optional Tier-2 Lua / LuaJIT scripting host (`plugins/gridlock_lua/libgridlock_lua.so`, `-Dlua=auto|enabled|disabled`) with `gl.*` bindings, offline LuaRocks path seeding, `1,000,000`-instruction watchdog, untrusted workspace sandbox, and `--config-dir` / `GRIDLOCK_CONFIG_DIR` isolation.
  - Opt-in live **Plugin Playground** (`-Dplugin_playground=true`) with Lua/C99 templates, blank scratchpads, `Ctrl+Shift+R` isolated reload, `Ctrl+S` export, and retained-mode 2D vector canvas + scalar heatmaps (`GRIDLOCK_PANEL_CANVAS`, floating `"popup"` `Qt::Tool` dialogs, click & keyboard dispatch).
- [x] **Native Assembly Syntax Highlighting & Packaging Pipelines:**
  - Theme-aware x86/x86-64 (Intel & AT&T) and ARMv8/AArch64 assembly syntax highlighting for `.s`, `.S`, `.asm`, and `.inc`.
  - Debian/Ubuntu `.deb` release packaging (`scripts/build_deb.sh` + GitHub Actions release workflow) and automated GitHub Wiki -> MkDocs Material -> GitHub Pages pipeline (`scripts/prepare_mkdocs_from_wiki.py`).

---

## Post-`v0.15.1` Milestones (Planned & Exploratory)

> [!NOTE]
> **Not Promised for Any Specific Version:** The items below outline post-`v0.15.1` engineering milestones and exploratory candidates. Each item is evaluated through feasibility checks, architectural audits, and headless test gates before landing, and many domain-specific inspectors can ship as out-of-tree plugins using GridLock's C99 ABI v2.0 or Lua `gl.*` API.

### Debugger Backends, Remote Clusters & Accelerators

* **DAP Adapter Bridge Expansion:** Deepen `DapCoordinator` parity with `GdbRankCoordinator` across multi-rank sessions, plugin `host->dbg` type visualizers, and async expression/memory inspection for `lldb-dap` and custom DAP servers.
* **Multi-Node SLURM / SSH Remote Target Wizard:** Guided interactive setup for SSH jump-host tunnels, `sbatch` / `srun` allocation discovery, automatic `remote.toml` generation, and per-rank `gdbserver --multi` attachment across cluster compute nodes.
* **GPU Kernel Warp Inspector (ROCm `rocgdb` / CUDA `cuda-gdb`):** Dedicated warp/wavefront lane-mask visualizer, divergent branch highlighting, shared/local memory inspection, and thread-block coordinate navigation built on `PluginCanvasWidget` and `IBackendCoordinator`.

### Memory & Post-Mortem Inspection

* **Cross-Rank IEEE-754 Anomaly & Poison-Pattern Scanner** *(core or plugin candidate)*: Concurrent sweep across stopped ranks reporting per-rank `Min | Mean | Max | L2 Norm`, quiet/signaling `NaN`, `+-Inf`, subnormals, allocator poison patterns (`0xdeadbeef`, `0xcdcdcdcd`), and hardware FP trap toggles.
* **Core Dump Post-Mortem Inspection:** Loading ELF executables paired with single or multi-rank core dump files (`core-file`, `core.*` globs) and `coredumpctl` crash listings with ELF `PT_NOTE` (`NT_GNU_BUILD_ID` / `NT_FILE`) matching.

### Large-Scale HPC Runtime Introspection & Workstation Ergonomics

* **Odin, Zig, & Rust Container Support (Community-Driven):** Breakpoints, stepping, stack unwinding, and scalar inspection work today via standard DWARF output (`odin build . -debug`, `zig build -Doptimize=Debug -fllvm`, `cargo build` / `rsmpi`). Richer fat-pointer/container pretty-printers can be built cleanly as ABI v2.0 type-visualizer plugins.
* **Version Control Scope (Status-Bar Indicator in Core; Full Clients Out of Core Scope):** GridLock ships a lightweight, non-blocking status-bar VCS branch indicator (`WorkspaceGitBranchProbe`). Full VCS client workflows remain intentionally out of core scope and are best handled by dedicated VCS tools or external ABI v2.0 plugins.
* **Optional Linux `perf` CPU Hotspot Sampling Tab (Build- & Runtime-Optional):** Opt-in `-Dperf_profiler` sampling tab (`perf record` / `perf report --stdio` parsing with source-line jump) that self-gates cleanly when `perf` is absent or restricted on shared HPC nodes.
