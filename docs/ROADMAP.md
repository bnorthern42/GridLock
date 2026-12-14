# GridLock Engineering Roadmap

GridLock is actively developing **`v0.16`** on top of the **`v0.15.1`** release baseline. For the complete history of shipped releases and capabilities, see [CHANGELOG.md](https://github.com/bnorthern42/GridLock/blob/master/CHANGELOG.md) and the user guides in `docs/` (published live at [bnorthern42.github.io/GridLock](https://bnorthern42.github.io/GridLock/)). For active quality-gate tracking, see [Stability Audit](Stability-Audit).

> [!IMPORTANT]
> **Single-Host Scope Boundary (`v0.16`, `<= 256` Ranks):** GridLock `v0.16` targets single-host workstation CPU MPI and OpenMP debugging (`<= 256` local ranks), remote `gdbserver` / `qemu-user` target attachment (`remote.toml`), and opt-in local Slurm batch testing. Multi-node cluster orchestration (`> 256` ranks, distributed Slurm/PBS scheduling, and cross-node aggregation) is explicitly deferred to post-`v0.16` milestones.

---

## Active Milestone: `v0.16` (Single-Host CPU MPI & OpenMP, `<= 256` Ranks)

### Completed (`v0.16`)

- [x] **OpenMP Runtime Introspection & Sub-Tab Inspector** — *Completed (`v0.16`)* ([OpenMP OMPD Inspector](OpenMP-OMPD-Inspector)):
  - Nested `#pragma omp parallel` team and task lineage traversal (`ompd_get_enclosing_parallel_handle`) with multi-scope **Global / Parallel / Task / Thread** ICV inspection (`nthreads-var`, `dyn-var`, `nest-var`, `max-active-levels-var`, `run-sched-var`, `bind-var`, `place-partition-var`).
  - Lightweight GCC `libgomp` symbol/DWARF fallback (`gomp_thread`, `gomp_team`, `gomp_icv`) when `libompd.so` is unavailable.
  - Compiler-outlined `.omp_data_*` variable unpacking into top-level `Variables` rows (`shared`, `private`, `firstprivate`, `threadprivate`) and `Call Stack` runtime frame folding (`Hide OMP`).
  - Barrier straggler detection with `"Jump to Straggler Thread"`, plus `omp_lock_t`, `omp_nest_lock_t`, and `#pragma omp critical` AB–BA lock cycle and barrier-inside-critical deadlock analysis.
  - Compact OpenMP Task & `depend(in|out|inout)` table/DAG view (`tied`/`untied`/`final`, parent-child edges, unmet dependency blockers) and single-host Linux `/proc` + `sched_getaffinity` + `/sys/devices/system/node` CPU core & NUMA pinning diagnostics.
  - ParaView-style grouped `View -> Docks & Panels` submenu with theme-tinted vector icons (with `OpenMP Inspector` hidden by default on fresh startup) and 4-tab `OpenMpInspectorWidget` layout (`Teams & Barriers`, `Tasks & DAG`, `ICV Scopes`, `CPU & NUMA`) with font-metric anti-clipping sizing.
- [x] **Single-Host CPU MPI Communicators, Derived Datatypes & Collective Semantics** — *Completed (`v0.16`)* ([MPI Diagnostics and HPC Analysis](MPI-Diagnostics-and-HPC-Analysis), [MPI Message Queue Inspector](MPI-Message-Queue-Inspector), [Server Rack View](Server-Rack-View)):
  - PMPI communicator registry (`MPI_Comm_split`, `MPI_Comm_split_type`, `MPI_Comm_create`, `MPI_Comm_create_group`, `MPI_Comm_dup`, `MPI_Cart_create`, `MPI_Comm_free`) mapping sub-communicator ranks back to `MPI_COMM_WORLD` (`0..255`), sub-communicator filtering across Server Rack, `DifferentialGrid`, and merged `Call Stack`, plus a 2D/3D Cartesian topology grid overlay.
  - Derived `MPI_Datatype` tracking (`contiguous`, `vector`, `indexed`, `struct`, `subarray`), recursive leading payload element decoding in the MPI Message Queue, and sender/receiver datatype signature mismatch detection.
  - Collective semantic validation (`MPI_Op`, datatype signature, element count, `root` rank, `MPI_IN_PLACE` buffer aliasing, non-blocking collective ordering) and `"Jump to Late Rank"` skew navigation.

### In Progress (`v0.16`)

- [ ] **Single-Host CPU MPI RMA, Persistent/Partitioned & Wildcard Replay** — *In Progress (`v0.16`)*:
  - One-sided RMA (`MPI_Win_*`) epoch/synchronization audits and persistent/partitioned request lifecycle tracking (`MPI_Send_init`, `MPI_Recv_init`, `MPI_Psend_init`, `MPI_Precv_init`).
  - Deterministic wildcard (`MPI_ANY_SOURCE` / `MPI_Waitany`) record and replay for reproducing non-deterministic message races.
  - Unified `256`-rank single-host cap enforced consistently across backend coordinators, PMPI shared memory, and UI views.
- [ ] **Hybrid MPI + OpenMP, Floating-Point, UX, Automation, MCP & ARM64** — *In Progress (`v0.16`)*:
  - Hybrid `MPI_Init_thread` concurrency linter and team-thread `DifferentialGrid` comparison.
  - Hardware floating-point traps (`feenableexcept`), `MXCSR`/`FPCR` FTZ/DAZ consistency auditing, and mixed-precision / IEEE-754 anomaly diagnostics.
  - Suckless ZEN editing mode for distraction-free source navigation.
  - Headless `gridlock --batch` CLI mode exporting SARIF, JUnit XML, and JSON reports for CI pipelines.
  - Core MCP server (`stdio` and localhost `SSE`) for programmatic debugger control and inspection.
  - Assembly breakpoint gutter alignment fix.
  - Native ARM64 (`aarch64`) `.deb`, AppImage, and Tutorials AppImage release packaging.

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

## Post-`v0.16` Milestones (Deferred, Planned & Exploratory)

> [!NOTE]
> **Not Promised for Any Specific Version:** The items below outline deferred post-`v0.16` multi-node cluster milestones and exploratory candidates. Each item is evaluated through feasibility checks, architectural audits, and headless test gates before landing, and many domain-specific inspectors can ship as out-of-tree plugins using GridLock's C99 ABI v2.0 or Lua `gl.*` API.

### Multi-Node Cluster Orchestration (`> 256` Ranks, Deferred Post-`v0.16`) & Backends

* **Multi-Node Cluster Orchestration (`> 256` Ranks):** Distributed Slurm / PBS job scheduling, SSH jump-host tunnel management, remote multi-node process/telemetry aggregation, and hierarchical rank grouping beyond the `v0.16` `256`-rank single-host workstation boundary.
* **DAP Adapter Bridge Expansion:** Deepen `DapCoordinator` parity with `GdbRankCoordinator` across multi-rank sessions, plugin `host->dbg` type visualizers, and async expression/memory inspection for `lldb-dap` and custom DAP servers.
* **GPU Kernel Warp Inspector (ROCm `rocgdb` / CUDA `cuda-gdb`):** Dedicated warp/wavefront lane-mask visualizer, divergent branch highlighting, shared/local memory inspection, and thread-block coordinate navigation built on `PluginCanvasWidget` and `IBackendCoordinator`.

### Memory & Post-Mortem Inspection

* **Cross-Rank Memory Poison & Statistical Anomaly Scanner** *(core or plugin candidate)*: Concurrent sweep across stopped ranks reporting per-rank `Min | Mean | Max | L2 Norm` and allocator poison patterns (`0xdeadbeef`, `0xcdcdcdcd`) complementing `v0.16` hardware FP traps and mixed-precision diagnostics.
* **Core Dump Post-Mortem Inspection:** Loading ELF executables paired with single or multi-rank core dump files (`core-file`, `core.*` globs) and `coredumpctl` crash listings with ELF `PT_NOTE` (`NT_GNU_BUILD_ID` / `NT_FILE`) matching.

### Large-Scale HPC Runtime Introspection & Workstation Ergonomics

* **Odin, Zig, & Rust Container Support (Community-Driven):** Breakpoints, stepping, stack unwinding, and scalar inspection work today via standard DWARF output (`odin build . -debug`, `zig build -Doptimize=Debug -fllvm`, `cargo build` / `rsmpi`). Richer fat-pointer/container pretty-printers can be built cleanly as ABI v2.0 type-visualizer plugins.
* **Version Control Scope (Status-Bar Indicator in Core; Full Clients Out of Core Scope):** GridLock ships a lightweight, non-blocking status-bar VCS branch indicator (`WorkspaceGitBranchProbe`). Full VCS client workflows remain intentionally out of core scope and are best handled by dedicated VCS tools or external ABI v2.0 plugins.
* **Optional Linux `perf` CPU Hotspot Sampling Tab (Build- & Runtime-Optional):** Opt-in `-Dperf_profiler` sampling tab (`perf record` / `perf report --stdio` parsing with source-line jump) that self-gates cleanly when `perf` is absent or restricted on shared HPC nodes.
