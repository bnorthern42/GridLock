# GridLock

*An open-source, MIT-licensed, zero-license native Linux IDE and parallel debugger for small research labs, HPC classrooms, and everyday MPI/OpenMP development.*

[![release v0.17.5](https://img.shields.io/badge/release-v0.17.5-brightgreen?style=flat-square)](https://github.com/bnorthern42/GridLock/releases)
[![docs](https://img.shields.io/badge/docs-GitHub%20Pages-0ea5e9?style=flat-square)](https://bnorthern42.github.io/GridLock/)
![C++ 23](https://img.shields.io/badge/C%2B%2B-23-blue?style=flat-square&logo=c%2B%2B)
![Qt 6](https://img.shields.io/badge/Qt-6-41CD52?style=flat-square&logo=qt)
[![build passing](https://img.shields.io/badge/build-passing-2ea44f?style=flat-square&logo=githubactions&logoColor=white)](https://github.com/bnorthern42/GridLock/actions/workflows/release.yml)
![platform Linux](https://img.shields.io/badge/platform-Linux-orange?style=flat-square)
[![license MIT](https://img.shields.io/badge/license-MIT-lightgrey?style=flat-square)](LICENSE)

**GridLock** is a native Linux IDE written in pure C++23 and Qt 6 Widgets (lightweight, with no QML or GPU rendering requirement) where **parallel and distributed development (MPI, OpenMP, and multi-rank debugging)** sits at the core of the editor, execution model, and inspection tools - not bolted on as an afterthought. It combines a custom zero-copy `PieceTable` editor engine, Tree-sitter AST navigation, optional Vim modal editing, and synchronized multi-rank GDB (`GDB/MI3`) + LLDB (`DAP`) debugging inside one binary with zero licensing overhead.

[Download](#getting-started) · [Docs Site](https://bnorthern42.github.io/GridLock/) · [Documentation](#documentation) · [Quickstart](docs/Quickstart-and-Workflows.md) · [Roadmap](#roadmap)

> **Beta Status (`0.17.x`):** GridLock is in active beta on the road to `v1.0`. Core editing, parallel debugging, MPI diagnostics, and binary analysis workflows are usable today, while rough edges may still appear across diverse cluster, MPI, and Slurm environments. Feedback, bug reports, and sanitized GDB/MI traces are welcome via [Issues](https://github.com/bnorthern42/GridLock/issues) and [CONTRIBUTING.md](CONTRIBUTING.md).

---

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/workspace_overview-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="docs/screenshots/workspace_overview-light.png">
  <img alt="GridLock workspace overview" src="docs/screenshots/workspace_overview-dark.png">
</picture>

---

## Why GridLock?

General-purpose IDEs treat software as single-process and leave MPI/OpenMP developers juggling terminal panes, while commercial HPC debuggers carry enterprise per-seat licensing that prices out students, individual researchers, and smaller labs.

GridLock is an open-source, MIT-licensed, zero-license parallel debugger and IDE designed for **small labs, classrooms, and everyday MPI/OpenMP development** - unifying editing, building, parallel debugging, memory analysis, and binary inspection in one native Qt 6 Widgets workstation.

### Who GridLock Is Built For
- **HPC Education & Courses:** No license servers or vendor procurement. Students can install GridLock on Linux and learn editing, building, running, and parallel debugging in one window instead of juggling `mpirun` and a dozen `xterm`/`gdb` windows.
- **Small Research Labs:** A practical option for groups without commercial DDT or TotalView site licenses, or teams working on local workstations and small departmental clusters.
- **Small-Scale Dev & Inner Loop:** Targets the common 2-to-16-rank development runs where most MPI and OpenMP bugs surface before scaling up to production allocations.

### Scope & What GridLock Does Not Try to Replace
GridLock is **not** intended to replace **Perforce TotalView** or **Linaro Forge DDT** for leadership-scale production runs, full GPU warp debugging, or reverse debugging. Think of it as complementary: use GridLock for lightweight daily iteration, teaching, and small-lab jobs, and use commercial enterprise debuggers when running massive production allocations or vendor GPU stacks.

---

## Core Pillars

### 1. Parallel & Distributed Debugging First
- **Simultaneous Multi-Rank Control:** Coordinate 1 to 256 MPI ranks via `mpirun`/`mpiexec`, switch across dynamic rank sub-groups (`All Ranks`, `Root`, `Workers`, `Stopped`, `Diverged`, custom ranges), attach to running `/proc` OpenMPI, MPICH, PMIx, and Slurm jobs (`Ctrl+Alt+P`), or connect to remote `gdbserver` / QEMU / SSH targets via [`remote.toml`](examples/remote.toml).
- **`[MPI WAIT]` Collective Alignment, Semantic Validation & Late-Rank Skew:** Automatically unwinds MPI/OpenMPI-PAL/UCX/Libfabric progress loops to the exact user solver callsite, presents a **Collective Alignment Matrix** (`Caller Location`, `MPI Collective`, `Rank Set`, `Status`), validates cross-rank `MPI_Op`, datatype signature, element count, `root`, `MPI_IN_PLACE` aliasing, and non-blocking collective (`MPI_Ibcast`/`MPI_Iallreduce`) ordering with a `"Jump to Late Rank"` skew action, and guards against single-rank collective resume deadlocks.
- **Point-to-Point Message Queue, Derived `MPI_Datatype` Decoding & `MPI_Request` Inspector:** Inspects per-rank **Posted Receives**, **Unexpected Messages**, **Active Sends**, and **Open `MPI_Request` Handles** (`MPIR` queues + optional `LD_PRELOAD` `libgridlock_pmpi.so` POSIX SHM sidecar), decodes leading payload elements for derived `contiguous`/`vector`/`indexed`/`struct`/`subarray` datatypes, and flags datatype-signature, tag, or partner mismatches plus overwritten or orphaned requests before `MPI_Finalize`.
- **Rank-Aware Editor, Sub-Communicator Filtering, Cartesian Grid, OpenMP Inspector & Server Rack:** Inline per-rank value lenses directly at end-of-line, automatic cross-rank control-flow and numerical divergence (`NaN`/`Inf`/outlier) highlights, STAT-style Merged Parallel Stack Trees, sub-communicator filtering (`MPI_Comm_split`/`dup`/`create*`) across **Server Rack**, **Differential Grid**, and **Call Stack** with a 2D/3D `MPI_Cart_create` topology overlay, nested OpenMP OMPD/`libgomp` team & multi-scope ICV inspection, `.omp_data_*` variable unpacking, barrier straggler jump, lock/critical deadlock detection, `depend(in|out|inout)` task DAG, and single-host `/proc` CPU/NUMA pinning.

### 2. Custom Native Editor Engine (`PieceTable` + `TreeSitterService`)
- **Zero-Copy Large-File Performance:** UTF-8 byte-addressed `PieceTable` backed by `QFile::map` (`mmap`) opens and paints `64+ MiB` / `1,000,000+`-line source files, solver logs, and disassembly dumps smoothly without hidden `QTextDocument` mirrors.
- **Modern Multi-Pane, Git Gutter & Multi-Cursor Editing:** Side-by-side and stacked `EditorSplitContainer` splits (`Ctrl+\`, `:vsp`, `:sp`, `:only`, `Ctrl+W`), cross-file cursor jump-list history (`Ctrl+O` / `Ctrl+I`), one-key Header/Source switching (`Alt+O` / `:A`), multi-cursor (`Ctrl+D`), UTF-8 rectangular column box selection (`Shift+Alt+Drag`), deterministic `clang-format` & `fprettify` formatting (`Ctrl+Shift+I` / `:Format`), **Hybrid Relative Line Numbers** (`editor.relative_line_numbers`, Preferences + `:set rnu`/`nornu`/`rnu!`/`rnu?`), **Mouse-Resizable Dynamic Gutter** with automatic event-point floor & double-click reset, synchronized multi-pane Git Blame gutter lanes (`Alt+B`) with slim diff strips and hunk revert popovers (`Alt+G`), and unified `AnchorStore` tracking for breakpoints, rank PCs, diagnostics, folds, and plugin extmarks.
- **AST Intelligence, Full LSP 3.17 & Snippets:** `TreeSitterService`-powered `Go to Symbol` (`Ctrl+Shift+O` / Command Palette `@`), AST/preprocessor code folding (`za`/`zo`/`zc`/`zM`/`zR`), Markdown syntax highlighting, incremental AST selection (`Alt+Up` / `Alt+Down`), pinned **Sticky Scope Headers**, calm `clangd` & `fortls` completions with side-by-side preview drawer (`LspCompletionPopup`, suppressed cleanly on Vim command-mode entry and focus loss), Code Actions & Quick Fixes (`Alt+Enter` + bottom **Code Diagnostics** dock with `Quick Fix` & `Fix All`), virtual Inlay Hints, Signature Help, Call & Type Hierarchy Explorer, Semantic Token modifiers & `#if 0` dimming, `snippets.toml` live templates with multi-forge pack importer ([Snippets Guide](docs/snippets.md)), Search Everywhere (`Double Shift` / `Ctrl+P`), offline Dash/Zeal `.docset` and Unix `man` page viewer (`F1`, built on native Qt6 Widgets `QTextBrowser` HTML with Back/Forward history, `Ctrl+F` find, zoom, section selection, clickable `printf(3)` cross-references, and `man -Thtml` / plain-text fallback; no `QtWebEngine`, QML, or GPU required; see [Reference Manual Guide](docs/Reference-Manual-and-Package-Search.md)), `QtAwesome` (Font Awesome 7) vector iconography, and 19 customizable dark/light themes.
- **Opt-In Vim Modal Editing & `What-Key` Chords (`editor.vim_mode`):** Full `Normal`, `Insert`, `Visual`, `VisualLine`, and `Ctrl+V` `VisualBlock` modes with Emacs/Neovim-style multi-stroke `KeyChordDispatcher` and floating `WhatKeyPopup` (`<leader>` & `Ctrl+K` chord trees), counted motions, composable `[count][operator][motion | text-object]` editing, registers (`""`, `"0`, `"a`-`"z`, `"_`, `"+`), AST text objects (`if/af`, `ic/ac`, `il/al`), `.` dot-repeat, `q`/`@`/`@@` macros, and an inline `:` Ex command bar (`:w`, `:q`, `:wq`, `:vsp`, `:sp`, `:only`, `:A`, `:AV`, `:AS`, `:Format`, `:<line>`, `:[%]s/pat/rep/[gi]`, `:noh`, `:set vim`/`novim`, `:set rnu`/`nornu`/`rnu!`/`rnu?`) with full debugger shortcut passthrough.

### 3. Unified Execution Control Center (`Ctrl+Shift+B`)
- **Consolidated Event Points:** Manage source breakpoints, pending symbolic `-f` function breakpoints, hardware data watchpoints (`Write`, `Read`, `Read/Write`), runtime catchpoints (`C++ throw`/`catch`, `syscall`, `fork`, `exec`), zero-recompile non-stopping tracepoints/logpoints, and MPI event points in one dockable **Execution Control Center** (`ExecutionControlDock`) and **Universal Create Event Point Dialog** (`EventPointEditorDialog`), while keeping the lightweight gutter popover (`ConditionalBreakpointDialog`) one right-click away.
- **Composable Action Pipelines & Capabilities:** Attach ordered on-hit actions (`Suspend`, `Log message`, `Capture stack`, `Create checkpoint`, `Capture memory`, `Execute Lua script`, `Run debugger commands`, `Enable/Disable event point`, `Notify user`) with `depends_on_id` activation chaining, hit-count policies (`Always`, `EveryNthHit`, `AfterNthHit`, `Once`), `HitHistoryStore`, TOML/JSON preset export, and pre-execution `GDB/MI3` vs. `LLDB` capability validation.
- **Signal Disposition, Execution Scope & Per-Rank CoW Checkpoints:** Configure POSIX `Stop`/`Print`/`Pass` matrices, GDB `scheduler-locking`, and per-rank Copy-on-Write `fork` checkpoints with honest `Not Evaluated` pre-attach safety checks, `/proc/[pid]/fd` + `/proc/[pid]/maps` hazard scanning, and bounded rolling retention caps for periodic event-triggered snapshots.

### 4. Binary Analysis, Scientific Visualization & LuaJIT Extensibility
- **Deterministic `SOURCE | DEBUG | BINARY` Perspectives, Editable Layout Profiles & First-Class x86/ARM Assembly Debugging:** Clean three-mode perspective switching (`SOURCE`, `DEBUG`, `BINARY`) with editable built-in and custom **Layout Profiles** (`Preferences -> Appearance -> Docks & Panels`), single-file `.s`/`.S`/`.asm` builds (`-g -no-pie`, automatic `-nostartfiles` for `_start`, GNU `as` diagnostics), automatic `Disassembly` + `Registers` + `Memory View ($rsp/$sp)` focus and instruction-level `[ASM STEP]` (`stepi`/`nexti`), synthetic `[Registers & ELF Symbols]` inspection in the `Variables` dock, 2D Control Flow Graphs (`Space`), pseudo-C decompiler, SysV AMD64 ABI argument decoding (`rdi..r9`, `xmm0..xmm7`) with one-click `Cast Address as Type...`, and validated binary patching (`Alt+P`).
- **Optional LLNL Caliper Profiling & Array / Timing Plotter:** Zero-build-dependency runtime integration with [LLNL Caliper](docs/caliper-integration.md) via **Execution Control Center -> PROFILING -> Caliper Profiler** (`CALI_CONFIG` presets, optional `LD_PRELOAD` injection, and `.cali` output capture) paired with the **Caliper Report** dock featuring sortable `cali-query` tables, pure-`QPainter` **Flamegraph / Icicle**, **Swimlane Timeline** (`event-trace`), **Multi-Run Compare** delta views, and the **Array & Timing Plotter** (`PNG` / `SVG` / `CSV` export).
- **Memory & Scientific Visualization:** Fast `process_vm_readv` hex/ASCII diffing, DWARF struct layout & 64-byte cache-line padding inspector, `(StructType*)0x...` typed overlays, `LD_PRELOAD` heap-caller profiling, multi-rank 1D/2D/3D array & tensor plotting (`Ctrl+Alt+G`), topological pointer graphs, and a 64-bit programmer's calculator (`Ctrl+Alt+C`).
- **Modular Plugin ABI v2.0 & LuaJIT Host:** Zero-padding LP64 pure-C99 ABI (`include/gridlock/plugin_*.h`, `0x00020000u`, PMPI SHM `v5`) with C++23 and optional Lua/LuaJIT (`libgridlock_lua.so`, `-Dlua=auto`) exposing `gl.buf` (including folds, inlay hints, snippet expansion, and async formatting), `gl.marks`, `gl.dbg` / `gl.mpi` (`eval`, `add_breakpoint`, `event_points`, `add_event_point`, `collectives`, `queues`, `send_mi_async`), `gl.editor` (`vim_mode`), `gl.ui` (split panes, `QtAwesome` `fa_icon` codes, 2D canvases), `gl.keymap` (`What-Key` chord groups & snippet bindings), `gl.autocmd` (`PaneFocusChanged`), and a live Plugin Playground (`-Dplugin_playground=true`).

---

## Getting Started

Download a standalone Linux `x86_64` / `aarch64` (ARM64) AppImage or Debian `amd64` / `arm64` `.deb` package from [GitHub Releases](https://github.com/bnorthern42/GridLock/releases), or run directly via Nix:

```bash
# Run or install declaratively via Nix Flake (full or minimal lite edition):
nix run github:bnorthern42/GridLock
nix run github:bnorthern42/GridLock#lite
nix develop

# Launch a target binary with arguments directly:
./builddir/gridlock ./build/my_mpi_solver -- --steps 100

# Run in an isolated sandbox without touching ~/.config/gridlock:
./builddir/gridlock --config-dir /tmp/gl-sandbox
```

> [!IMPORTANT]
> Compile debug targets with `-g -O0` so DWARF symbols, locals, stepping, and container introspection work without inlining. See [Quickstart and Workflows](docs/Quickstart-and-Workflows.md) for a guided walkthrough.

---

## Screenshot Gallery

| Unified Execution Control Center | Universal Create Event Point Dialog |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/execution_control_center-dark.png"><source media="(prefers-color-scheme: light)" srcset="docs/screenshots/execution_control_center-light.png"><img alt="Unified Execution Control Center" src="docs/screenshots/execution_control_center-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/create_event_point_dialog-dark.png"><source media="(prefers-color-scheme: light)" srcset="docs/screenshots/create_event_point_dialog-light.png"><img alt="Universal Create Event Point Dialog" src="docs/screenshots/create_event_point_dialog-dark.png"></picture> |

| MPI Deadlock & Collective Analyzer | Scientific Array Visualization (`1D Multi-Rank Line Graph` & `CSV/PNG/Gnuplot`) |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/mpi_diagnostics_docsets-dark.png"><source media="(prefers-color-scheme: light)" srcset="docs/screenshots/mpi_diagnostics_docsets-light.png"><img alt="MPI Deadlock Analyzer" src="docs/screenshots/mpi_diagnostics_docsets-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/v087_array_plotter_1d_2d-dark.png"><source media="(prefers-color-scheme: light)" srcset="docs/screenshots/v087_array_plotter_1d_2d-light.png"><img alt="Scientific Array Visualization showing 1D multi-rank line graph of domain.data()[0:8] across Ranks 0..3" src="docs/screenshots/v087_array_plotter_1d_2d-dark.png"></picture> |

| Pointer Graph Visualizer | Control Flow Graph & Decompiler |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/pointer_graph-dark.png"><source media="(prefers-color-scheme: light)" srcset="docs/screenshots/pointer_graph-light.png"><img alt="Pointer Graph Visualizer" src="docs/screenshots/pointer_graph-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/cfg_decompiler_split-dark.png"><source media="(prefers-color-scheme: light)" srcset="docs/screenshots/cfg_decompiler_split-light.png"><img alt="Control Flow Graph and Decompiler" src="docs/screenshots/cfg_decompiler_split-dark.png"></picture> |

<details>
<summary><strong>More Screenshots</strong></summary>

| Memory Profiler | Attach to Running MPI Job |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/memory_profiler-dark.png"><source media="(prefers-color-scheme: light)" srcset="docs/screenshots/memory_profiler-light.png"><img alt="Memory Profiler" src="docs/screenshots/memory_profiler-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/attach_process-dark.png"><source media="(prefers-color-scheme: light)" srcset="docs/screenshots/attach_process-light.png"><img alt="Attach to Running MPI Job" src="docs/screenshots/attach_process-dark.png"></picture> |

| Search Everywhere (`Double Shift` / `Ctrl+P`) | Conditional Breakpoint Popover |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/v088_search_everywhere-dark.png"><source media="(prefers-color-scheme: light)" srcset="docs/screenshots/v088_search_everywhere-light.png"><img alt="Search Everywhere" src="docs/screenshots/v088_search_everywhere-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/breakpoint_popover-dark.png"><source media="(prefers-color-scheme: light)" srcset="docs/screenshots/breakpoint_popover-light.png"><img alt="Conditional Breakpoint Popover" src="docs/screenshots/breakpoint_popover-dark.png"></picture> |

| DWARF Struct Layout & Cache-Line Inspector | Typed `(StructType*)0x...` Memory Overlay |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/dwarf_struct_layout_inspector-dark.png"><source media="(prefers-color-scheme: light)" srcset="docs/screenshots/dwarf_struct_layout_inspector-light.png"><img alt="DWARF Struct Layout and Cache-Line Inspector" src="docs/screenshots/dwarf_struct_layout_inspector-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/memview_typed_struct_overlay-dark.png"><source media="(prefers-color-scheme: light)" srcset="docs/screenshots/memview_typed_struct_overlay-light.png"><img alt="Typed Struct Memory Overlay" src="docs/screenshots/memview_typed_struct_overlay-dark.png"></picture> |

| Merged Parallel Stack Tree & Rank Sub-Groups | OpenMP Logical Region & Barrier Inspector (OMPD) |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/merged_parallel_stack_tree-dark.png"><source media="(prefers-color-scheme: light)" srcset="docs/screenshots/merged_parallel_stack_tree-light.png"><img alt="Merged Parallel Stack Tree" src="docs/screenshots/merged_parallel_stack_tree-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/openmp_ompd_inspector-dark.png"><source media="(prefers-color-scheme: light)" srcset="docs/screenshots/openmp_ompd_inspector-light.png"><img alt="OpenMP OMPD Inspector" src="docs/screenshots/openmp_ompd_inspector-dark.png"></picture> |

| x86-64 Assembly (`[Registers & ELF Symbols]`) | Interactive Tutorials Launcher |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/asm_registers_elf_symbols-dark.png"><source media="(prefers-color-scheme: light)" srcset="docs/screenshots/asm_registers_elf_symbols-light.png"><img alt="x86-64 Assembly Registers and ELF Symbols Inspection" src="docs/screenshots/asm_registers_elf_symbols-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/interactive_tutorials_dialog-dark.png"><source media="(prefers-color-scheme: light)" srcset="docs/screenshots/interactive_tutorials_dialog-light.png"><img alt="Interactive Tutorials Launcher Dialog" src="docs/screenshots/interactive_tutorials_dialog-dark.png"></picture> |

| Code Diagnostics Dock (`Quick Fix` & `Fix All`) | Synchronized Multi-Pane Git Blame & Hunk Popovers |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/code_diagnostics_bottom_dock-dark.png"><source media="(prefers-color-scheme: light)" srcset="docs/screenshots/code_diagnostics_bottom_dock-light.png"><img alt="Bottom Code Diagnostics Dock with Quick Fix and Fix All" src="docs/screenshots/code_diagnostics_bottom_dock-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/git_blame_split_panes-dark.png"><source media="(prefers-color-scheme: light)" srcset="docs/screenshots/git_blame_split_panes-light.png"><img alt="Multi-pane Git Blame Gutter, Git Context Menu, and Hunk Revert Popover" src="docs/screenshots/git_blame_split_panes-dark.png"></picture> |

| LSP Completion & Snippet Preview Drawer | `What-Key` Multi-Stroke Chord Overlay (`<leader> s`) |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/lsp_completion_preview_drawer-dark.png"><source media="(prefers-color-scheme: light)" srcset="docs/screenshots/lsp_completion_preview_drawer-light.png"><img alt="LSP Completion Popup with Side-by-Side Preview Drawer" src="docs/screenshots/lsp_completion_preview_drawer-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/what_key_chord_popup-dark.png"><source media="(prefers-color-scheme: light)" srcset="docs/screenshots/what_key_chord_popup-light.png"><img alt="What-Key Multi-Stroke Chord Popup" src="docs/screenshots/what_key_chord_popup-dark.png"></picture> |

| LLNL Caliper Flamegraph & Metadata Inspector | LLNL Caliper Swimlane Timeline (`event-trace`) |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/caliper-flamegraph-dark.png"><source media="(prefers-color-scheme: light)" srcset="docs/screenshots/caliper-flamegraph-light.png"><img alt="Caliper Flamegraph view showing matmul_naive and matmul_ikj call hierarchy with metadata inspector" src="docs/screenshots/caliper-flamegraph-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/caliper-timeline-dark.png"><source media="(prefers-color-scheme: light)" srcset="docs/screenshots/caliper-timeline-light.png"><img alt="Caliper Swimlane Timeline view showing timestamped trace.cali spans on a zoomable time axis" src="docs/screenshots/caliper-timeline-dark.png"></picture> |

| Caliper Multi-Run Compare (`-O2` vs `-O0`) | Array & Timing Plotter (`PNG` / `SVG` / `CSV`) |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/caliper-compare-dark.png"><source media="(prefers-color-scheme: light)" srcset="docs/screenshots/caliper-compare-light.png"><img alt="Caliper Multi-Run Compare view contrasting -O2 and -O0 matmul runs with signed delta table" src="docs/screenshots/caliper-compare-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/timing-plotter-dark.png"><source media="(prefers-color-scheme: light)" srcset="docs/screenshots/timing-plotter-light.png"><img alt="Pure-QPainter Array and Timing Plotter rendering Caliper region timings with PNG, SVG, and CSV export" src="docs/screenshots/timing-plotter-dark.png"></picture> |

Browse the full [Screenshot Gallery](docs/Gallery.md), [LLNL Caliper Integration Guide](docs/caliper-integration.md), [Snippets Guide](docs/snippets.md), and [Preferences Reference](docs/Preferences.md) for checkpoints, signals, calculator, remote target dialogs, multi-forge snippet pack import, every Preferences tab, and all 19 themes.

</details>

---

## Supported Languages & Backends

| Language | Support | Compilers & Capabilities |
| :--- | :--- | :--- |
| **C** | First-class | GCC, Clang, Intel `icx`; multi-rank MPI debugging, `T[N]` introspection, row-major array plotting, and pointer graphs. |
| **C++** | First-class | GCC, Clang, Intel `icpx`; STL introspection (`std::array`, `std::vector`, `std::span`, `std::valarray`), `libstdc++` pretty-printers, and `clangd` LSP. |
| **Fortran** | First-class | GFortran, Intel `ifx`, NVIDIA `nvfortran`, Cray `ftn`; `fortls` LSP (`F77`–`F2018`), `FortranArrayDescriptorResolver` (`gfortran` element-stride & `ifx`/`CFI_cdesc_t` byte-stride decoding with custom `lbound`), 1-based inclusive slicing (`arr(1:16)`, `mat(2:5, 1:4)`), and column-major heatmaps ([Fortran + OpenMP Tutorial](docs/Tutorial-Fortran-OpenMP.md)). |
| **Assembly (`x86_64`, `i386`, `AArch64`, `ARM`)** | First-class | GCC/Clang/GNU `as`; single-file `.s`/`.S`/`.asm` builds (`-g -no-pie`, automatic `-nostartfiles` for `_start`, `mpicc -g` for MPI assembly, assembler diagnostics), automatic `Disassembly`/`Registers`/`MemView ($rsp/$sp)` focus, instruction-level stepping (`stepi`/`nexti`), and `[Registers & ELF Symbols]` inspection in **Variables** ([x86-64 Assembly Tutorial](docs/Tutorials-Walkthrough.md#tutorial-9-x86-64-assembly-registers--stack-inspection-tutorialx86_64_asm_demos)). |
| **Rust, Zig, Odin** | Experimental | Standard DWARF debugging via `rustc`/`cargo` (`rsmpi`), `zig build -Doptimize=Debug -fllvm`, and `odin build . -debug`. |

**Backends & Platforms:** GDB `10+` (`GDB/MI3`), `cuda-gdb`, `rocgdb`, LLDB (`lldb-dap`); OpenMPI, MPICH, and OpenMP; native Linux `x86_64` and `aarch64` (Wayland, X11, and `--batch` / `--mcp-stdio` headless modes).

**Verified Hardware Testbenches (Brad Northern / `@bnorthern42`):**
* **`x86_64` Workstation:** AMD Ryzen 9 5900XT CPU and AMD Radeon RX 7700 XT GPU (including preliminary ROCm compatibility testing).
* **`aarch64` Single-Board Computer:** Orange Pi 4 Pro / [Orange Pi 4 LTS](http://www.orangepi.org/html/hardWare/computerAndMicrocontrollers/details/orange-pi-4-LTS.html) (6 GB RAM) running Debian Bookworm (`aarch64`, Linux `5.15.147-sun60iw2`) - native runtime parity, AArch64 GPR/NEON/`FPCR`/`FPSR` decoding, Capstone AArch64 CFG, `tutorial/armv8_asm_demo.s`, native `arm64` `.deb`, `aarch64` AppImage, and `aarch64` Tutorials AppImage builds (alongside QEMU AArch64).
* **RISC-V (`riscv64`) Policy:** Not currently on the official release roadmap, but may be added upon community request if enough users ask for it. GitHub Actions does not provide hosted `riscv64` runners; while local **StarFive VisionFive 2** hardware is available on-hand for testing, an official release carries board- and distro-specific packaging/runtime caveats - please specify the desired artifact type (`.deb`, AppImage, or source/tarball build) when opening a request.

---

## Documentation

All pages in `docs/` are mirrored automatically to the [GridLock GitHub Wiki](https://github.com/bnorthern42/GridLock/wiki).

### Getting Started & Tutorials
* [Installation and Building](docs/Installation-and-Building.md)
* [Quickstart and Workflows](docs/Quickstart-and-Workflows.md)
* [Tutorials Walkthrough](docs/Tutorials-Walkthrough.md)
* [Hybrid MPI + OpenMP Fortran Tutorial](docs/Tutorial-Fortran-OpenMP.md)

### Core IDE & Parallel Debugging Guides
* [User Manual: UI and Debugging](docs/User-Manual-UI-and-Debugging.md)
* [View Modes and Central Workspace Layout](docs/View-Modes-and-Layout.md)
* [Vim Modal Editing](docs/Vim-Modal-Editing.md)
* [Snippets, Live Templates & Multi-Forge Pack Importer (`snippets.toml`)](docs/snippets.md)
* [Build Diagnostics and Find in Files](docs/Build-and-Find-in-Files.md)
* [Server Rack View](docs/Server-Rack-View.md)
* [MPI Diagnostics and HPC Analysis](docs/MPI-Diagnostics-and-HPC-Analysis.md)
* [MPI Message Queue (`MPIR` / `mqs_`) Inspector](docs/MPI-Message-Queue-Inspector.md)
* [MPI-3/4 One-Sided RMA Audits & Deterministic Wildcard Replay](docs/MPI-RMA-and-Deterministic-Replay.md)
* [Hybrid MPI + OpenMP Debugging](docs/Hybrid-MPI-OpenMP-Debugging.md)
* [OpenMP Logical Region, Task DAG, Sync, and CPU/NUMA Affinity Inspector (OMPD)](docs/OpenMP-OMPD-Inspector.md)
* [Registers and SIMD Vector Inspection](docs/Registers-and-SIMD-Inspection.md)
* [Memory, Reverse Engineering, and Profiling](docs/Memory-Reverse-Engineering-and-Profiling.md)
* [Struct Layout, Cache-Line Inspector, and Typed Memory Overlays](docs/Struct-Layout-and-Cache-Line-Inspector.md)
* [Reference Manual and Package Manager Search](docs/Reference-Manual-and-Package-Search.md)

### Languages, Parallel Runtimes, Debugger & Assembly Reference (`docs/reference/`)
* [Language, Runtime & Assembly Reference Index](docs/reference/README.md)
* [C++ (C++17 / C++20 / C++23) Systems Reference](docs/reference/cpp.md)
* [C (C11 / C17 / C23) Systems Reference](docs/reference/c.md)
* [Fortran (Fortran 90 / 2003 / 2008 / 2018) Reference](docs/reference/fortran.md)
* [GDB Reference & Cheat Sheet](docs/reference/gdb.md)
* [MPI (Message Passing Interface) Reference](docs/reference/mpi.md)
* [OpenMP Reference](docs/reference/openmp.md)
* [POSIX Threads (Pthreads) Reference](docs/reference/pthreads.md)
* [x86-64 (AMD64) Assembly Reference](docs/reference/asm-x86_64.md)
* [ARMv8-A (AArch64) Assembly Reference](docs/reference/asm-armv8.md)

### Customization, Architecture & Plugins
* [CLI Batch Mode, MCP Server & Automation](docs/CLI-and-Automation.md)
* [Configuration and Customization](docs/Configuration-and-Customization.md)
* [Preferences Reference (`Ctrl+,`)](docs/Preferences.md)
* [TOML Configuration Reference](docs/TOML-Configuration-Reference.md)
* [Remote Target (`remote.toml`) Guide & Tutorials](docs/Remote-TOML-Guide.md)
* [Keyboard Shortcuts and Quick Reference](docs/Keyboard-Shortcuts-and-Reference.md)
* [Screenshot Gallery](docs/Gallery.md)
* [Plugin API Documentation Hub (C99, C++23 & Lua)](docs/Plugin-API-Hub.md)
* [Lua / LuaJIT `gl.*` API Reference](docs/Lua-API.md)
* [Using Plugins in GridLock](docs/Plugins.md)
* [Developer Architecture and Testing](docs/Developer-Architecture-and-Testing.md)
* [C++23 Concepts and Qt 6 Developer Reference](docs/Cpp23-and-Qt6-Developer-Reference.md)
* [Engineering Roadmap](docs/Roadmap.md) · [Stability Audit](docs/Stability-Audit.md)

---

## Building from Source

### Quick Install (Interactive TUI or CLI)

```bash
git clone --recurse-submodules https://github.com/bnorthern42/GridLock.git
cd GridLock

# Interactive TUI installer (auto-detects gum / whiptail, or pure-Bash ANSI fallback):
./scripts/install.sh

# Non-interactive installs (CI, Docker, HPC scripts):
./scripts/install.sh --yes --preset workstation --prefix ~/.local
./scripts/install.sh --yes --build-system cmake --mode lite --without-playground --prefix ~/.local
./scripts/install.sh --yes --preset hpc --spack --prefix /opt/gridlock

# Replay saved build configuration, run toolchain health checks, or uninstall:
./scripts/install.sh --upgrade
./scripts/install.sh --doctor
./scripts/install.sh --uninstall --prefix ~/.local
```

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/installer-tui-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="docs/screenshots/installer-tui-light.png">
  <img alt="GridLock interactive TUI source installer" src="docs/screenshots/installer-tui-dark.png">
</picture>

<details>
<summary><strong>Manual Build from Source (Meson + Ninja)</strong></summary>

**Prerequisites:** GCC `13+`, Clang `17+`, or Intel `icpx` `2024+` (C++23); Meson `>= 1.3.0` and Ninja; Qt 6 (`Core`, `Gui`, `Widgets`, `Network`, `Sql`, `Concurrent`, optional `Svg` via `-Dsvg=auto`, `Test` for tests, optional `qtermwidget6` via `-Dqtermwidget=auto`); `Qt-Advanced-Stylesheets` submodule; GDB `>= 10.0`; OpenMPI or MPICH.

```bash
git clone --recurse-submodules https://github.com/bnorthern42/GridLock.git
cd GridLock

cmake -S external/Qt-Advanced-Stylesheets -B external/Qt-Advanced-Stylesheets/build \
      -GNinja -DQT_VERSION_MAJOR=6 -DCMAKE_BUILD_TYPE=Release
ninja -C external/Qt-Advanced-Stylesheets/build

meson setup builddir
ninja -C builddir
./builddir/gridlock

# Run all 70 headless test suites:
QT_QPA_PLATFORM=offscreen meson test -C builddir --print-errorlogs

# Optional user-initiated ASan/UBSan + TSan multi-rank stress-soak harness:
bash scripts/stress_soak.sh --mode asan --duration 30 --ranks 16 --seed 42
```

See [Installation and Building](docs/Installation-and-Building.md) for distro package lists, minimal HPC flags (`-Dqtermwidget=disabled -Dsvg=disabled`), AppImage builds, and optional local **CMake** (`CMakeLists.txt`) / **Bazel** (`MODULE.bazel`, `BUILD.bazel`) development workflows (Meson remains the canonical build and release system).

</details>

---

## FAQ

**Is GridLock a replacement for Perforce TotalView or Linaro Forge DDT?**
No. GridLock is built to complement enterprise debuggers, not replace them. It is designed for everyday 2-to-16-rank MPI/OpenMP development, small research labs without commercial site licenses, and HPC classrooms where zero-license setup matters. For leadership-scale production runs, full GPU warp debugging, or reverse debugging, use commercial tools like TotalView or Linaro Forge DDT. GridLock stays intentionally lightweight: pure C++23 and Qt 6 Widgets with no QML or GPU rendering requirement.

---

## Roadmap

During the `0.17.x` beta cycle, development is focused on hardening stability toward `v1.0`: Slurm staging and SSH port-forwarding resilience, golden GDB/MI regression fixtures across GDB/compiler releases, and community-driven DWARF container support for Rust, Zig, and Odin. See the [Engineering Roadmap](docs/Roadmap.md) and [Stability and Dependency Audit](docs/Stability-Audit.md).

---

## Contributing, Attributions & License

Contributions, sanitized GDB/MI traces, and regression tests are welcome. See the [Contributing Guide](CONTRIBUTING.md) and [Pull Request Template](.github/pull_request_template.md).

- **LLNL Caliper (Optional External Runtime Integration):** GridLock optionally launches instrumented targets with `CALI_CONFIG` / `CALI_USE_OMPT` / optional `LD_PRELOAD` and reads `.cali` files via `cali-query` at runtime without vendoring or requiring `libcaliper` as a build dependency. Caliper ([GitHub](https://github.com/LLNL/Caliper), [Docs](https://software.llnl.gov/Caliper/)) is `Copyright (c) 2015-2024, Lawrence Livermore National Security, LLC. All rights reserved.` (BSD 3-Clause License, `LLNL-CODE-678900`). All rights and trademarks remain with their respective owners; LLNL / Lawrence Livermore National Security, LLC does not endorse or sponsor GridLock.
- **kitpp (`v0.1.0`):** C++ utility and structured terminal logging library ([`bnorthern42/Kitpp`](https://github.com/bnorthern42/Kitpp), `Copyright (c) 2025 Brad Northern`, MIT License, vendored in `third_party/kitpp/`).

* [Changelog](CHANGELOG.md) · [Accessibility](ACCESSIBILITY.md) · [Security](SECURITY.md) · [MIT License](LICENSE)
