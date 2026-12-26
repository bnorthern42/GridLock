# GridLock

*A native IDE for C/C++, Fortran, x86/ARM Assembly, and scientific computing - built from the ground up with parallel and distributed programming as a first-class citizen.*

[![release v0.18.1](https://img.shields.io/badge/release-v0.18.1-brightgreen?style=flat-square)](https://github.com/bnorthern42/GridLock/releases)
[![docs](https://img.shields.io/badge/docs-GitHub%20Pages-0ea5e9?style=flat-square)](https://bnorthern42.github.io/GridLock/)
![C++ 23](https://img.shields.io/badge/C%2B%2B-23-blue?style=flat-square&logo=c%2B%2B)
![Qt 6](https://img.shields.io/badge/Qt-6-41CD52?style=flat-square&logo=qt)
[![build passing](https://img.shields.io/badge/build-passing-2ea44f?style=flat-square&logo=githubactions&logoColor=white)](https://github.com/bnorthern42/GridLock/actions/workflows/release.yml)
![platform Linux](https://img.shields.io/badge/platform-Linux-orange?style=flat-square)
[![license MIT](https://img.shields.io/badge/license-MIT-lightgrey?style=flat-square)](LICENSE)

**GridLock** is a native Linux IDE written in C++23 and Qt 6 where **parallel and distributed development (MPI, OpenMP, and multi-rank debugging)** sits at the core of the editor, execution model, and inspection tools - not bolted on as an afterthought. It combines a custom zero-copy `PieceTable` editor engine, built-in polyglot syntax highlighting with optional Tree-sitter runtime support, optional Vim/Emacs modal editing, and synchronized multi-rank GDB (`GDB/MI3`) + LLDB (`DAP`) debugging inside one lightweight binary with zero licensing overhead.

[Download](#getting-started) · [Docs Site](https://bnorthern42.github.io/GridLock/) · [Documentation](#documentation) · [Quickstart](docs/Quickstart-and-Workflows.md) · [Roadmap](#roadmap)

> **Beta Status (`0.18.x`):** GridLock is in active beta on the road to `v1.0`. Core editing, parallel debugging, MPI diagnostics, and binary analysis workflows are usable today, while rough edges may still appear across diverse cluster, MPI, and Slurm environments. Feedback, bug reports, and sanitized GDB/MI traces are welcome via [Issues](https://github.com/bnorthern42/GridLock/issues) and [CONTRIBUTING.md](CONTRIBUTING.md).

---

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/workspace_overview-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="docs/screenshots/workspace_overview-light.png">
  <img alt="GridLock workspace overview" src="docs/screenshots/workspace_overview-dark.png">
</picture>

---

## Why GridLock?

GridLock is an open-source, MIT-licensed native Linux IDE and parallel debugger built in C++23 and Qt 6 Widgets. Today it is focused on HPC education, small research labs, and small-scale MPI and OpenMP development runs rather than acting as a full replacement for commercial enterprise debuggers, though its scope may expand in the future as the project matures.

GridLock unifies editing, building, parallel debugging, memory analysis, and binary inspection in a single open-source native workstation designed around **multi-rank awareness from the editor gutter down to the wire**.

---

## Core Pillars

### 1. Parallel & Distributed Debugging

| Capability | Features |
| :--- | :--- |
| MPI Debugging | Synchronized control of up to 256 ranks, dynamic rank groups, live process attachment, OpenMPI, MPICH, PMIx and Slurm |
| Collective Analysis | Collective alignment matrix, semantic validation, late-rank detection and collective deadlock prevention |
| Message Inspection | Posted receives, unexpected messages, active sends, MPI requests and derived datatype decoding |
| Parallel State | Inline rank values, control-flow divergence, NaN/Inf detection and merged parallel stack trees |
| Process Topology | Sub-communicators, Cartesian grids, server rack visualization and CPU/NUMA affinity |
| OpenMP | Nested teams, ICV inspection, barrier analysis, lock deadlocks and task dependency graphs |
| OS Threads & Locks | `LD_PRELOAD` pthread contention tracking, wait-for deadlock cycle detection and AB-BA lock-order warnings |
| Remote Debugging | SSH, gdbserver and QEMU targets |

<details>
<summary><b>MPI collective analysis: technical details</b></summary>

- `MPI_Op` and datatype signature validation
- Element count and root consistency
- `MPI_IN_PLACE` aliasing detection
- Non-blocking collective ordering
- OpenMPI, UCX and Libfabric progress-loop unwinding
- Late-rank identification and navigation

</details>

### 2. Native Editor Engine

Powered by a custom C++23 Piece Table editor architecture with built-in lexical highlighting and optional `<tree_sitter/api.h>` runtime support, independent of `QTextDocument`.

| Capability | Features |
| :--- | :--- |
| Large Files | `SafeFileLoader` caps editable text-buffer loads at `32 MiB` (larger files open in bounded `2 MiB` read-only preview mode in `EditorTabManager`, while the underlying `PieceTable` supports `QFile::map` mapped buffers directly) |
| Editing | Split panes, multi-cursor, rectangular selection, soft word wrap, formatting and navigation history |
| Code Intelligence | LSP 3.17 (`clangd` scoped strictly to C/C++, `fortls` for Fortran), completions, diagnostics, quick fixes, inlay hints, signature help and type/call hierarchies |
| AST Navigation | Symbol search, structural selection, code folding and sticky scope headers |
| Git & VCS | Top-level VCS menu, standalone 8-tab Git dock (`Changes`, `Stashes`, `Graph`, `Reflog`, `Bisect`, `Branches`, `Worktrees`, `Notes`), multi-lane commit graph, split diff inspector, inline blame, diff gutters and hunk staging/reversion |
| Modal Editing | Vim modes, optional Emacs mode, macros, registers, text objects, Ex commands and What-Key chords |
| Documentation | Offline Dash/Zeal docsets, Unix man pages and reference navigation |
| Customization | 21 catalog themes (28 total built-ins), theme importer, unified `config.toml` (`schema_version = 1` on `master`), global `init.lua`, snippets, 15 Preferences pages, configurable gutters, keybindings and optional file/tab color highlighting |

<details>
<summary><b>Editor engine & tooling: technical details</b></summary>

- Zero-copy `QFile::map` (`mmap`) UTF-8 byte-addressed `PieceTable` with unified `AnchorStore` tracking for breakpoints, rank PCs, diagnostics, folds and plugin extmarks
- `clangd` and `fortls` LSP integration with `clang-format` / `fprettify` formatting (`Ctrl+Shift+I`), hybrid relative line numbers, mouse-resizable gutters and `snippets.toml` multi-forge pack import ([Snippets Guide](docs/Snippets.md))
- Offline Dash/Zeal `.docset` and Unix `man` page viewer (`F1`) built on native Qt 6 Widgets `QTextBrowser` HTML with zero `QtWebEngine`, QML or GPU dependencies ([Reference Manual Guide](docs/Reference-Manual-and-Package-Search.md))

</details>

### 3. Unified Execution Control

A centralized interface for managing debugger events, execution policies and runtime state across debugging sessions.

| Capability | Features |
| :--- | :--- |
| Event Points | Breakpoints, watchpoints, catchpoints, tracepoints, logpoints and MPI events |
| Action Pipelines | Ordered on-hit actions, conditional activation and hit-count policies |
| Runtime Control | POSIX signal disposition, scheduler locking and execution scopes |
| Checkpoints | Per-rank copy-on-write snapshots, hazard detection and rolling retention |
| Debugger Backends | GDB/MI3 (full breakpoints, watchpoints, catchpoints, signals, checkpoints) and LLDB-DAP (capability-gated breakpoints, watchpoints, variables, memory and stepping) |
| Automation | Lua scripting, debugger commands, notifications and TOML/JSON presets |

### 4. Binary Analysis, Visualization & Extensibility

| Capability | Features |
| :--- | :--- |
| Assembly Debugging | Native x86/ARM assembly builds, instruction stepping and register inspection |
| Binary Analysis | Disassembly, control-flow graphs, heuristic Pseudo-C lifting, ABI decoding and binary patching |
| Memory Analysis | Live per-rank/thread memory diffing, DWARF layouts, cache-line inspection, typed overlays and pointer graphs |
| Scientific Visualization | Multi-rank 1D/2D/3D array and tensor plotting with PNG, SVG and CSV export |
| Performance Profiling | LLNL Caliper integration, flamegraphs, timelines and multi-run comparison |
| Workspace Profiles | Dedicated Source, Debug and Binary perspectives with customizable layouts |
| Plugin System | Frozen C99 ABI v2.1 (`0x00020001u`), header-only C++23 helpers (`include/gridlock/plugin_cpp_helpers.hpp`), and LuaJIT/Lua 5.4 extensions with custom panels, menu separators, patch/email hooks, file color highlights, canvases and debugger automation |

<details>
<summary><b>Plugin ABI v2.1 & LuaJIT host: technical details</b></summary>

- Zero-padding LP64 pure-C99 ABI (`include/gridlock/plugin_*.h`, `0x00020001u`, PMPI SHM `v5`) with pre-launch env/arg hooks, `focus_rank`, file diagnostics and profile dataset sinks
- Optional Lua/LuaJIT host (`libgridlock_lua.so`, `-Dlua=auto`) exposing `gl.buf`, `gl.marks`, `gl.dbg`/`gl.mpi`, `gl.editor`, `gl.ui`, `gl.keymap`, `gl.autocmd`, `gl.git` and `gl.colors`, plus live Plugin Playground (`-Dplugin_playground=true`)
- First-class single-file `.s`/`.S`/`.asm` builds (`-g -no-pie`, automatic `-nostartfiles` for `_start`), SysV AMD64 ABI decoding and optional [LLNL Caliper](docs/Caliper-Integration.md) runtime capture

</details>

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

Browse the full [Screenshot Gallery](docs/Gallery.md), [LLNL Caliper Integration Guide](docs/Caliper-Integration.md), [Snippets Guide](docs/Snippets.md), and [Preferences Reference](docs/Preferences.md) for checkpoints, signals, calculator, remote target dialogs, multi-forge snippet pack import, every Preferences tab, and all 21 catalog themes.

</details>

---

## Supported Languages & Backends

GridLock's primary focus is on widely used HPC languages (**C**, **C++**, and **Fortran**, alongside **Assembly** for binary-level inspection), where most testing, MPI/OpenMP tuning, and new feature development are concentrated. **Rust**, **Odin**, and **Zig** are included as secondary compiled languages: they are treated as assumed working for standard DWARF debugging and core workflows based on current testbed checks, while bug-fix priority and deeper feature work stay focused on C, C++, and Fortran (community bug reports and PRs are welcome).

| Language | Support Tier | Compilers & Capabilities |
| :--- | :--- | :--- |
| **C** | Primary Focus | GCC, Clang, Intel `icx`; multi-rank MPI debugging, `T[N]` introspection, row-major array plotting, and pointer graphs. |
| **C++** | Primary Focus | GCC, Clang, Intel `icpx`; STL introspection (`std::array`, `std::vector`, `std::span`, `std::valarray`), `libstdc++` pretty-printers, and `clangd` LSP. |
| **Fortran** | Primary Focus | GFortran, Intel `ifx`, NVIDIA `nvfortran`, Cray `ftn`; `fortls` LSP (`F77`-`F2018`), `FortranArrayDescriptorResolver` (`gfortran` element-stride & `ifx`/`CFI_cdesc_t` byte-stride decoding with custom `lbound`), 1-based inclusive slicing (`arr(1:16)`, `mat(2:5, 1:4)`), and column-major heatmaps ([Fortran + OpenMP Tutorial](docs/Tutorial-Fortran-OpenMP.md)). |
| **Assembly (`x86_64`, `i386`, `AArch64`, `ARM`)** | Primary Focus | GCC/Clang/GNU `as`; single-file `.s`/`.S`/`.asm` builds (`-g -no-pie`, automatic `-nostartfiles` for `_start`, `mpicc -g` for MPI assembly, assembler diagnostics), automatic `Disassembly`/`Registers`/`MemView ($rsp/$sp)` focus, instruction-level stepping (`stepi`/`nexti`), and `[Registers & ELF Symbols]` inspection in **Variables** ([x86-64 Assembly Tutorial](docs/Tutorials-Walkthrough.md#tutorial-9-x86-64-assembly-registers--stack-inspection-tutorialx86_64_asm_demos)). |
| **Rust** | Secondary (Assumed working) | `cargo`/`rustc` (`1.100.1`), `rust-analyzer` (`1.100.1`), `rustfmt` (not tested locally); standard DWARF debugging, Cargo/standalone builds, and AST + LSP refactorings. Live `rustc`/`cargo` checks are opt-in locally (`GRIDLOCK_TEST_EXTERNAL_TOOLCHAINS=1`) rather than gating CI. |
| **Odin** | Secondary (Pre-1.0, assumed working) | `odin` (`dev-2026-12`), `ols` (`dev-2026-12-25-78304a15`), `odinfmt`; standard DWARF debugging, `odin build` workflows, and AST + LSP refactorings. Pre-1.0 breaking changes can occur across releases; live checks are opt-in locally and excluded from CI. |
| **Zig** | Secondary (Pre-1.0, assumed working) | `zig` (`0.16.0`), `zls` (`0.16.1`); standard DWARF debugging, `zig build` workflows, and AST + LSP refactorings. Pre-1.0 breaking changes can occur across releases; live checks are opt-in locally and excluded from CI. |

See [Secondary Language Toolchains (Rust, Odin, Zig)](docs/Build-and-Find-in-Files.md#secondary-language-toolchains-rust-odin-zig) for the full verified version baseline, Debian `odin` apt-package caveat, and local opt-in test commands.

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
* [Emacs Editing Mode](docs/Emacs-Mode.md)
* [Snippets, Live Templates & Multi-Forge Pack Importer (`snippets.toml`)](docs/Snippets.md)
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
* [C++ (C++17 / C++20 / C++23) Systems Reference](docs/reference/CPP.md)
* [C (C11 / C17 / C23) Systems Reference](docs/reference/C.md)
* [Fortran (Fortran 90 / 2003 / 2008 / 2018) Reference](docs/reference/Fortran.md)
* [GDB Reference & Cheat Sheet](docs/reference/GDB.md)
* [MPI (Message Passing Interface) Reference](docs/reference/MPI.md)
* [OpenMP Reference](docs/reference/OpenMP.md)
* [POSIX Threads (Pthreads) Reference](docs/reference/Pthreads.md)
* [Slurm Workload Manager Reference](docs/reference/Slurm.md)
* [x86-64 (AMD64) Assembly Reference](docs/reference/ASM-x86_64.md)
* [ARMv8-A (AArch64) Assembly Reference](docs/reference/ASM-ARMv8.md)

### Customization, Architecture & Plugins
* [CLI Batch Mode, MCP Server & Automation](docs/CLI-and-Automation.md)
* [Configuration and Customization](docs/Configuration-and-Customization.md)
* [Preferences Reference (`Ctrl+,`)](docs/Preferences.md)
* [TOML Configuration Reference](docs/TOML-Configuration-Reference.md)
* [Remote Target (`remote.toml`) Guide & Tutorials](docs/Remote-TOML-Guide.md)
* [Keyboard Shortcuts and Quick Reference](docs/Keyboard-Shortcuts-and-Reference.md)
* [Screenshot Gallery](docs/Gallery.md)
* [Plugin API Documentation Hub (C99, C++23 & Lua)](docs/Plugin-API-Hub.md)
* [Lua / LuaJIT `gl.*` API Hub](docs/Lua-API.md) ([Editor & Hooks](docs/Lua-Editor-And-Hooks.md) · [Debugger & MPI](docs/Lua-Debugger-Api.md) · [UI, Panels & Colors](docs/Lua-Ui-And-Panels.md) · [Layout API](docs/Lua-Layout-Api.md) · [Git & MCP](docs/Lua-Git-And-Mcp-Api.md))
* [Using Plugins in GridLock](docs/Plugins.md)
* [Developer Architecture and Testing](docs/Developer-Architecture-and-Testing.md)
* [C++23 Concepts and Qt 6 Developer Reference](docs/Cpp23-and-Qt6-Developer-Reference.md)
* [v0.18 Roadmap](docs/Roadmap-v0.18.md) · [v0.17 Roadmap](docs/Roadmap.md) · [Stability Audit](docs/Stability-Audit.md)

---

## Building from Source

### Quick CMake Source Build (First-Class User Build)

Run configure, compile, and test commands as your normal user (use `sudo` only if installing to a system prefix such as `/usr/local`):

```bash
git clone --recurse-submodules https://github.com/bnorthern42/GridLock.git
cd GridLock

# 1. Build the bundled Qt-Advanced-Stylesheets submodule once:
cmake -S external/Qt-Advanced-Stylesheets -B external/Qt-Advanced-Stylesheets/build \
      -G Ninja -DQT_VERSION_MAJOR=6 -DCMAKE_BUILD_TYPE=Release
ninja -C external/Qt-Advanced-Stylesheets/build

# 2. Configure, compile, and launch GridLock with CMake:
cmake -S . -B build-cmake -G Ninja -DBUILD_TESTING=ON
cmake --build build-cmake -j
./build-cmake/gridlock

# 3. Run headless CTest suites (123 test targets):
QT_QPA_PLATFORM=offscreen ctest --test-dir build-cmake --output-on-failure
```

**Prerequisites:** GCC `13+`, Clang `17+`, or Intel `icpx` `2024+` (C++23); CMake `>= 3.24` and Ninja (or Bazel for CI/fast developer loops, or Meson `>= 1.3.0`); Qt 6 Widgets (`Core`, `Gui`, `Widgets`, `Network`, `Concurrent`, optional `Svg`, optional `Sql`, `Test` for unit tests; zero QML or GPU rendering required); `Qt-Advanced-Stylesheets` submodule; GDB `>= 10.0`; OpenMPI or MPICH (`qtermwidget6` and LLNL Caliper are optional).

<details>
<summary><strong>Interactive TUI Source Installer (<code>./scripts/install.sh</code>)</strong></summary>

```bash
# Interactive TUI installer (auto-detects gum / whiptail, or pure-Bash ANSI fallback):
./scripts/install.sh --interactive

# Non-interactive installs (CI, Docker, workstation, or HPC scripts):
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

</details>

<details>
<summary><strong>Bazel (Primary CI, Release &amp; Fast Developer Build) &amp; Meson (Supported)</strong></summary>

```bash
# Bazel (primary CI, release build in release.yml, and fast developer loop; 113 cc_test targets; .bazelrc configures offscreen Qt6/OpenMPI):
bazel build //...
bazel test //... --test_output=errors

# Meson (supported source build; 122 headless test targets):
meson setup builddir
meson compile -C builddir
QT_QPA_PLATFORM=offscreen meson test -C builddir --print-errorlogs
```

Bazel registers **113** headless `cc_test` targets and drives official `.deb` and AppImage release builds in `.github/workflows/release.yml` (default `bazel/common.bzl` `HOST_COPTS`: `GRIDLOCK_HAS_QT_SVG=1`, `GRIDLOCK_HAS_QT_SQL=1`, `HAVE_QTERMWIDGET6=0`, `GRIDLOCK_HAS_CAPSTONE=0`, `GRIDLOCK_HAS_LIBDW=0`, `GRIDLOCK_HAS_TREESITTER=0`, `GRIDLOCK_HAS_LUA=0`). **CMake** registers **123** CTest targets and **Meson** registers **122** test targets, adding the monolithic `ui_tests_part1`..`4` shards and host-toolchain/optional-library suites (`mpi_queue_analyzer_tests`, `debugger_lifetimes_tests`, `gdb_crash_resilience_tests`, `libdw_dwarf_tests`, and `test_fortran_toolchain`).

See [Installation and Building](docs/Installation-and-Building.md) for distro dependency lists, system-wide install and tutorial paths, optional LLNL Caliper runtime integration, AppImage / `.deb` packaging, and troubleshooting.

</details>

### Testbed & Validation

Companion polyglot and HPC validation fixtures live in [`bnorthern42/GridLock-Testbed`](https://github.com/bnorthern42/GridLock-Testbed). It provides reproducible debug-built targets across C, C++, Fortran, Assembly, Rust, Odin, and Zig, along with runtime matrix scripts, a SQLite QA orchestrator, and headless AT-SPI2 GUI E2E harnesses tracking ongoing serial, threading, and MPI regression coverage.

---

## Roadmap

**`v0.18.1` is released** (and **`master`** adds the unified `config.toml` `schema_version = 1` + XDG state/cache layout, `[treesitter]` per-language configuration and optional `<tree_sitter/api.h>` runtime, in-IDE config editing with autoreload, the 8-tab Git dock refactor, GNU Make/Autotools project support, `include/gridlock/plugin_cpp_helpers.hpp`, and Bazel-driven release packaging in `.github/workflows/release.yml`).

The next milestone is **`v0.18.5`**, strictly a maintenance and **E2E test harness** update under `tests/e2e/` (no major new IDE features planned). Major new feature work (such as additional language refactor providers, optional runtime HPC tool integrations, and hardening toward `v1.0`) is deferred to **`v0.19.0+`**. See the [v0.18.0 & v0.18.5 Roadmap](docs/Roadmap-v0.18.md), [v0.17 Roadmap](docs/Roadmap.md), and [Stability and Dependency Audit](docs/Stability-Audit.md).

---

## Contributing, Attributions & License

Contributions, sanitized GDB/MI traces, and regression tests are welcome. See the [Contributing Guide](CONTRIBUTING.md) and [Pull Request Template](.github/pull_request_template.md).

- **LLNL Caliper (Optional External Runtime Integration):** GridLock optionally launches instrumented targets with `CALI_CONFIG` / `CALI_USE_OMPT` / optional `LD_PRELOAD` and reads `.cali` files via `cali-query` at runtime without vendoring or requiring `libcaliper` as a build dependency. Caliper ([GitHub](https://github.com/LLNL/Caliper), [Docs](https://software.llnl.gov/Caliper/)) is `Copyright (c) 2015-2024, Lawrence Livermore National Security, LLC. All rights reserved.` (BSD 3-Clause License, `LLNL-CODE-678900`). All rights and trademarks remain with their respective owners; LLNL / Lawrence Livermore National Security, LLC does not endorse or sponsor GridLock.
- **kitpp (`v0.1.0`):** C++ utility and structured terminal logging library ([`bnorthern42/Kitpp`](https://github.com/bnorthern42/Kitpp), `Copyright (c) 2025 Brad Northern`, MIT License, vendored in `third_party/kitpp/`).

* [Changelog](CHANGELOG.md) · [Accessibility](ACCESSIBILITY.md) · [Security](SECURITY.md) · [MIT License](LICENSE)
