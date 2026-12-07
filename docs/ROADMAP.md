# GridLock Engineering Roadmap

GridLock is currently on **`v0.14.1`** (custom `PieceTable` editor engine, Execution Control Center, and parallel MPI/OpenMP debugger). For the complete history of shipped releases and capabilities, see [CHANGELOG.md](https://github.com/bnorthern42/GridLock/blob/master/CHANGELOG.md) and the user guides in `docs/` (published live at [bnorthern42.github.io/GridLock](https://bnorthern42.github.io/GridLock/)). For active quality-gate tracking, see [Stability Audit](Stability-Audit).

> [!IMPORTANT]
> **Scope Boundary:** GridLock focuses on local workstation MPI debugging, remote `gdbserver` / `qemu-user` target attachment (`remote.toml`), and opt-in Slurm batch submission (`sbatch` / `squeue` / `scontrol` with per-rank `gdbserver --multi` auto-attach, experimental on production clusters).

---

## Completed in `v0.14.1`

- [x] **Native `PieceTable` + Tree-Sitter Editor Engine & Multi-View Workspace (`v0.14`):**
  - Replaced `QPlainTextEdit` / `QTextDocument` / `QSyntaxHighlighter` with a persistent AVL UTF-8 byte-offset `PieceTable` (`MappedFileLoader` zero-copy `QFile::map` + `std::memchr` newline indexing for instant `64+ MiB` / `1,000,000+` line files), `SelectionSet` (multi-cursor, `Ctrl+D`, UTF-8 column/box selection via `Shift+Alt+Drag` & `Ctrl+Shift+Alt+Up/Down`, and single-pass `O(P+K)` batch edits), `EditHistory`, and unified 5-category `AnchorStore` (`Breakpoint`, `RankPC`, `Diagnostic`, `GitDiff`, `Extmark` EOL virtual text).
  - Incremental `TreeSitterService` (`-Dtreesitter=auto`) driving theme-aware syntax highlighting, instant `Ctrl+Shift+O` AST symbol outline (`AstOutline`), `Alt+Up`/`Alt+Down` AST selection expansion/shrink, `EditorViewport` sticky scope headers (`editor.sticky_scroll`), and `2 MB` viewport-windowed highlighting on huge files.
  - True shared-`BufferEngine` split editor panes (`Ctrl+\`), inline per-rank value lenses (`InlineRankLensService`), symbolic/pending function breakpoints (`-break-insert -f`), zero-recompile non-stopping tracepoints/logpoints (`gl.dbg.add_breakpoint` + `gl.dbg.eval`), GDB `set substitute-path` source remapping (`SourcePathMapper`), automatic `[ASM STEP]` sourceless frame stepping (`DebugStepModeController`), SysV AMD64 ABI register argument decoding + one-click type casts (`SysVAmd64AbiDecoder`), and deterministic `SOURCE / SPLIT / CFG / DECOMPILER / BINARY` layout state sync (`59/59` headless Meson test suites).
- [x] **Extensible Plugin System v2.0 (C99 ABI + C++23 + Optional Lua/LuaJIT Host + Interactive Plugin Playground & 2D Vector Canvas):**
  - Modular zero-core-linkage C99 ABI v2.0 (`GRIDLOCK_PLUGIN_API_VERSION = 0x00020000u`) across 8 sub-tables (`core`, `buf`, `keymap`, `autocmd`, `dbg`, `ui`, `marks_regs`, `diag`) backed by polymorphic `IPluginSubsystem` cleanup and direct `BufferEngine` / `AnchorStore` binding.
  - Optional Tier-2 Lua / LuaJIT scripting host (`plugins/gridlock_lua/libgridlock_lua.so`, `-Dlua=auto|enabled|disabled`) with `gl.*` bindings, offline LuaRocks path seeding, `1,000,000`-instruction watchdog, untrusted workspace sandbox, and `--config-dir` / `GRIDLOCK_CONFIG_DIR` isolation.
  - Opt-in live **Plugin Playground** (`-Dplugin_playground=true`) with Lua/C99 templates, blank scratchpads, `Ctrl+Shift+R` isolated reload, `Ctrl+S` export, and retained-mode 2D vector canvas + scalar heatmaps (`GRIDLOCK_PANEL_CANVAS`, floating `"popup"` `Qt::Tool` dialogs, click & keyboard dispatch).
- [x] **Native Assembly Syntax Highlighting & Packaging Pipelines:**
  - Theme-aware x86/x86-64 (Intel & AT&T) and ARMv8/AArch64 assembly syntax highlighting for `.s`, `.S`, `.asm`, and `.inc`.
  - Debian/Ubuntu `.deb` release packaging (`scripts/build_deb.sh` + GitHub Actions release workflow) and automated GitHub Wiki -> MkDocs Material -> GitHub Pages pipeline (`scripts/prepare_mkdocs_from_wiki.py`).

---

## Post-`v0.14.1` Milestones (Planned & Exploratory)

> [!NOTE]
> **Not Promised for Any Specific Version:** The items below outline post-`v0.14.1` engineering milestones and exploratory candidates. Each item is evaluated through feasibility checks, architectural audits, and headless test gates before landing, and many domain-specific inspectors can ship as out-of-tree plugins using GridLock's C99 ABI v2.0 or Lua `gl.*` API.

### Debugger Backends, Remote Clusters & Accelerators

* **DAP Adapter Bridge Expansion:** Deepen `DapCoordinator` parity with `GdbRankCoordinator` across multi-rank sessions, plugin `host->dbg` type visualizers, and async expression/memory inspection for `lldb-dap` and custom DAP servers.
* **Multi-Node SLURM / SSH Remote Target Wizard:** Guided interactive setup for SSH jump-host tunnels, `sbatch` / `srun` allocation discovery, automatic `remote.toml` generation, and per-rank `gdbserver --multi` attachment across cluster compute nodes.
* **GPU Kernel Warp Inspector (ROCm `rocgdb` / CUDA `cuda-gdb`):** Dedicated warp/wavefront lane-mask visualizer, divergent branch highlighting, shared/local memory inspection, and thread-block coordinate navigation built on `PluginCanvasWidget` and `IBackendCoordinator`.

### Deep Register, Memory & Post-Mortem Inspection

* **Dynamic All-Register Discovery & SIMD Vector Lanes:** Dynamic register discovery across x86-64, AArch64, and RISC-V; expandable FPU/SSE/AVX/NEON vector lanes (`f32`, `f64`, `i32`, `i64`, `hex`) with per-lane step diffing, AVX-512 mask toggles, decoded `RFLAGS`/`MXCSR` status bitfields, typed `x/FMT` memory views, and address watchpoint shortcuts.
* **Cross-Rank IEEE-754 Anomaly & Poison-Pattern Scanner** *(core or plugin candidate)*: Concurrent sweep across stopped ranks reporting per-rank `Min | Mean | Max | L2 Norm`, quiet/signaling `NaN`, `+-Inf`, subnormals, allocator poison patterns (`0xdeadbeef`, `0xcdcdcdcd`), and hardware FP trap toggles.
* **Core Dump Post-Mortem Inspection:** Loading ELF executables paired with single or multi-rank core dump files (`core-file`, `core.*` globs) and `coredumpctl` crash listings with ELF `PT_NOTE` (`NT_GNU_BUILD_ID` / `NT_FILE`) matching.

### Large-Scale HPC Runtime Introspection & Workstation Ergonomics

* **MPI Message Queue & Unmatched Request Inspector (`MPIR` / `mqs_`):** Adapter for `mpi_interface.h` (`libompi_dbg_msgq.so` / `libtvmpich.so`) exposing **Posted Receives**, **Pending Sends**, **Unexpected Messages**, and a 2D Rank-by-Rank communication matrix.
* **Odin, Zig, & Rust Container Support (Community-Driven):** Breakpoints, stepping, stack unwinding, and scalar inspection work today via standard DWARF output (`odin build . -debug`, `zig build -Doptimize=Debug -fllvm`, `cargo build` / `rsmpi`). Richer fat-pointer/container pretty-printers can be built cleanly as ABI v2.0 type-visualizer plugins.
* **Version Control Scope (Status-Bar Indicator in Core; Full Clients Out of Core Scope):** GridLock ships a lightweight, non-blocking status-bar VCS branch indicator (`WorkspaceGitBranchProbe`). Full VCS client workflows remain intentionally out of core scope and are best handled by dedicated VCS tools or external ABI v2.0 plugins.
* **Optional Linux `perf` CPU Hotspot Sampling Tab (Build- & Runtime-Optional):** Opt-in `-Dperf_profiler` sampling tab (`perf record` / `perf report --stdio` parsing with source-line jump) that self-gates cleanly when `perf` is absent or restricted on shared HPC nodes.
