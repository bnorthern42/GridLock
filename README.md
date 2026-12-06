# GridLock

*An open-source graphical debugger for parallel and high-performance computing.*

[![release v0.13.0](https://img.shields.io/badge/release-v0.13.0-brightgreen?style=flat-square)](https://github.com/bnorthern42/GridLock/releases)
[![docs](https://img.shields.io/badge/docs-GitHub%20Pages-0ea5e9?style=flat-square)](https://bnorthern42.github.io/GridLock/)
![C++ 23](https://img.shields.io/badge/C%2B%2B-23-blue?style=flat-square&logo=c%2B%2B)
![Qt 6](https://img.shields.io/badge/Qt-6-41CD52?style=flat-square&logo=qt)
[![build passing](https://img.shields.io/badge/build-passing-2ea44f?style=flat-square&logo=githubactions&logoColor=white)](https://github.com/bnorthern42/GridLock/actions/workflows/release.yml)
![platform Linux](https://img.shields.io/badge/platform-Linux-orange?style=flat-square)
[![license MIT](https://img.shields.io/badge/license-MIT-lightgrey?style=flat-square)](LICENSE)

**GridLock** is a Linux graphical debugging workstation written in C++23 and Qt 6 for MPI, OpenMP, and native binary development. Powered by GDB (`GDB/MI3`) and LLDB (`DAP`), it coordinates up to 256 MPI ranks in one interface, attaches to running OpenMPI, MPICH, and Slurm jobs, and supports cross-architecture remote debugging via `gdbserver` and `qemu-user`.

Beyond standard stepping and breakpoints, GridLock detects MPI collective mismatches and circular wait-for deadlocks, diffs process memory across ranks with `process_vm_readv`, profiles heap allocations via `LD_PRELOAD`, and visualizes multi-rank scientific arrays, pointer graphs, and ELF64 control flow graphs.

[Download](#getting-started) · [Docs Site](https://bnorthern42.github.io/GridLock/) · [Documentation](#documentation) · [Quickstart](docs/Quickstart-and-Workflows.md) · [Roadmap](#roadmap)

> **Beta Status (`0.13.x`):** GridLock is in active beta on the road to an eventual `v1.0` stable release. Core workflows are usable today, but rough edges and cluster-specific quirks may still occur across different GDB, MPI, and Slurm environments. Feedback, bug reports, and exported sanitized GDB/MI traces are very welcome via [Issues](https://github.com/bnorthern42/GridLock/issues) and [CONTRIBUTING.md](CONTRIBUTING.md).

---

![GridLock workspace overview](docs/screenshots/workspace_overview.png)

---

## Why GridLock?

Commercial multi-process HPC debuggers carry enterprise licensing that prices out individual researchers, students, and smaller labs, while general-purpose IDE frontends target single-process debugging or force developers to juggle separate terminal panes per rank.

GridLock delivers a unified, open-source workstation built around rank-aware inspection: synchronized multi-rank stepping, cross-rank outlier detection, memory diffing, scientific array plotting, and a stable C99 plugin ABI for domain-specific diagnostics.

---

## Key Features

| Capability | Features |
| :--- | :--- |
| **Parallel Debugging** | Coordinate 1 to 256 MPI ranks via `mpirun`/`mpiexec`, switch across dynamic rank sub-groups (`All Ranks`, `Root`, `Workers`, `Stopped`, `Diverged`, custom subsets), isolate stragglers in the STAT-style Merged Parallel Stack Tree, and inspect OpenMP regions, barriers, and task backtraces via `libompd`. |
| **MPI Diagnostics** | Automatic wait-for deadlock and collective mismatch detection across 16 `MPI_*` routines, per-rank state cards (`RUN`, `BRK`, `DEADLOCK`, `EXITED`), and cross-rank variable outlier highlighting. |
| **Execution Control** | Source/instruction stepping (`F10`, `F11`, `Shift+F11`, `stepi`, `nexti`), automatic `[ASM STEP]` instruction-level stepping on sourceless library frames, Run to Cursor, reverse execution, Copy-on-Write fork checkpoints (`Ctrl+Alt+K`), symbolic/pending function breakpoints (`-break-insert -f`), conditional/rank-scoped breakpoints, zero-recompile non-stopping tracepoints/logpoints, source-path remapping (`set substitute-path`), hardware watchpoints, signal handling, and C++/syscall/library catchpoints. |
| **Remote Debugging** | Attach to running `/proc` OpenMPI, MPICH, PMIx, and Slurm jobs (`Ctrl+Alt+P`), or use `Attach -> Remote Target` with [`remote.toml`](examples/remote.toml) presets for QEMU, `gdbserver --multi`, and SSH-tunneled targets. |
| **Memory Analysis** | Fast `process_vm_readv` hex/ASCII inspection, `(StructType*)0x...` typed overlays, DWARF struct layout & 64-byte cache-line padding inspector, cross-rank byte diffing, CSV/`.bin` export, `/proc/<pid>/smaps` + `LD_PRELOAD` heap-caller treemap profiling, and a 64-bit programmer's calculator (`Ctrl+Alt+C`). |
| **Scientific Visualization** | Multi-rank 1D overlays, 2D/3D row-major (C/C++) and column-major (Fortran) heatmaps and tensor tables with `Complex64`/`Complex128` decoding and `gnuplot` export (`Ctrl+Alt+G`), plus topological pointer graphs with live mutation diffs. |
| **Binary Analysis** | Source-synced ELF64 disassembly, interactive 2D control flow graphs (`Space`), pseudo-C decompiler, synchronized `SOURCE / SPLIT / CFG / DECOMPILER / BINARY` view modes, SysV AMD64 ABI call-site/entry argument decoding (`rdi..r9`, `rax`, `xmm0..xmm7`) with one-click `Cast Address as Type...`, cross-references, register editing, and validated binary patching (`Alt+P`). |
| **Source Editing** | Native UTF-8 byte-offset `PieceTable` + zero-copy `mmap` large-file engine (`1,000,000+` lines), Tree-sitter incremental AST syntax highlighting, `Ctrl+Shift+O` AST symbol outline, `Alt+Up`/`Alt+Down` AST selection expansion, sticky scope headers, true shared-buffer split views (`Ctrl+\`), multi-cursor (`Ctrl+D`) & UTF-8 column/box selection (`Shift+Alt+Drag`, `Ctrl+Shift+Alt+Up/Down`), inline per-rank value lenses, `clangd` LSP diagnostics/go-to-definition (`F12`)/rename, Search Everywhere (`Double Shift` / `Ctrl+P`), Git diff gutter, offline Zeal `.docset`/`man` lookup (`F1`), and 19 dark/light themes. |
| **Extensibility** | Modular pure-C99 plugin ABI v2.0 (`0x00020000u`, `gridlock_plugin_init`) with C++23 support, optional Lua/LuaJIT scripting host (`init.lua`, `gl.*` including `gl.dbg.eval`, `gl.dbg.add_breakpoint` tracepoints, and EOL virtual-text extmarks), live Plugin Playground (`-Dplugin_playground=true`), retained-mode 2D canvases, `--config-dir` isolation, live hot-reload, and `--verify-plugin` validation. |
| **HPC Integration** | Opt-in experimental Slurm batch submit/attach (`sbatch` / `srun` with automatic compute-node endpoint discovery and `scancel` cleanup), `#SBATCH` auto-detection, Spack/system package search, and one-click sanitized GDB/MI trace export. |

> [!NOTE]
> * **QEMU, `gdbserver`, & SSH (`remote.toml`):** Use [`remote.toml`](examples/remote.toml) presets in the Remote Target attach dialog (`Attach -> Remote Target`) to configure explicit `host:port` endpoints, local symbol binaries, and source path substitutions for QEMU virtual machines, bare-metal `gdbserver --multi` targets, and SSH-tunneled sessions.
> * **Slurm Clusters (Opt-In / Experimental):** Enable **Show "Submit Slurm Job..." in File menu** in `Preferences -> HPC / Cluster`. Standard Slurm submissions launch via `sbatch` / `srun` and resolve compute-node rank endpoints automatically without `remote.toml`. On clusters with strict compute-node firewalls or custom `srun` / `pmix` setups that prevent direct attachment, you can optionally launch `gdbserver --multi` inside an allocation and attach manually with a [`remote.toml`](examples/remote.toml) preset.

---

## Getting Started

Download a standalone Linux `x86_64` AppImage or Debian `.deb` package from [GitHub Releases](https://github.com/bnorthern42/GridLock/releases):

* **`GridLock-0.13.0-x86_64.AppImage`** (Lite Edition)
* **`GridLock-0.13.0-Tutorials-x86_64.AppImage`** (Includes C++ and Fortran MPI tutorials and pre-built debug binaries)
* **`gridlock_0.13.0_amd64.deb`** (Ubuntu 24.04 / Debian package)

```bash
chmod +x GridLock-0.13.0-Tutorials-x86_64.AppImage
./GridLock-0.13.0-Tutorials-x86_64.AppImage

# Open a target binary with program arguments directly:
./GridLock-0.13.0-x86_64.AppImage ./build/my_mpi_solver -- --steps 100

# Test plugins or init.lua in a disposable sandbox without touching ~/.config/gridlock:
./builddir/gridlock --config-dir /tmp/gl-sandbox
```

> [!TIP]
> **Live Lua / C99 Plugin Playground:** Build with `meson setup builddir -Dlua=auto -Dplugin_playground=true` to enable the **`PLAYGROUND`** sidebar tab (`Ctrl+Shift+R` reload, `Ctrl+S` save, blank Lua/C99 scratchpads) for zero-install plugin prototyping.

> [!IMPORTANT]
> Compile debug targets with `-g -O0` so DWARF symbols, locals, stepping, and container introspection work without inlining. See [Quickstart and Workflows](docs/Quickstart-and-Workflows.md) for a guided walkthrough.

### Nix Flake (NixOS & Linux)

Run, install, or develop declaratively via the root [flake.nix](flake.nix) (`default`/`full`, `lite`, and `devShells.default`):

```bash
# Run once (full or minimal lite edition):
nix run github:bnorthern42/GridLock
nix run github:bnorthern42/GridLock#lite

# Install into your Nix profile:
nix profile install github:bnorthern42/GridLock

# Enter the full C++23 / Qt6 / OpenMPI / GDB contributor shell:
nix develop
```

See [Installation and Building](docs/Installation-and-Building.md) for NixOS (`configuration.nix`) and Home Manager (`home.nix`) flake input snippets.

---

## Screenshot Gallery

| MPI Deadlock & Collective Analyzer | Scientific Array Visualization |
| :---: | :---: |
| ![MPI Deadlock Analyzer](docs/screenshots/mpi_diagnostics_docsets.png) | ![Scientific Array Visualization](docs/screenshots/v087_array_plotter_1d_2d.png) |

| Pointer Graph Visualizer | Control Flow Graph & Decompiler |
| :---: | :---: |
| ![Pointer Graph Visualizer](docs/screenshots/pointer_graph.png) | ![Control Flow Graph and Decompiler](docs/screenshots/cfg_decompiler_split.png) |

| Memory Profiler | Attach to Running MPI Job |
| :---: | :---: |
| ![Memory Profiler](docs/screenshots/memory_profiler.png) | ![Attach to Running MPI Job](docs/screenshots/attach_process.png) |

<details>
<summary><strong>More Screenshots</strong></summary>

| Search Everywhere (`Double Shift` / `Ctrl+P`) | Customizable Toolbar |
| :---: | :---: |
| ![Search Everywhere](docs/screenshots/v088_search_everywhere.png) | ![Customizable Toolbar](docs/screenshots/v088_preferences_toolbar.png) |

| Conditional Breakpoint Popover | System & HPC Package Search |
| :---: | :---: |
| ![Conditional Breakpoint Popover](docs/screenshots/breakpoint_popover.png) | ![Package Search](docs/screenshots/package_manager_mpi_search.png) |

| Bottom Tool Rail (`Debug` Mode) | `#SBATCH` Batch Importer (Experimental) |
| :---: | :---: |
| ![Bottom Tool Rail](docs/screenshots/tool_rail_debug_tabs.png) | ![Slurm Batch Importer](docs/screenshots/preferences_slurm_autodetect.png) |

| DWARF Struct Layout & Cache-Line Inspector | Typed `(StructType*)0x...` Memory Overlay |
| :---: | :---: |
| ![DWARF Struct Layout and Cache-Line Inspector](docs/screenshots/dwarf_struct_layout_inspector.png) | ![Typed Struct Memory Overlay](docs/screenshots/memview_typed_struct_overlay.png) |

| Unified Build Diagnostics & Side-by-Side Splitter | Find in Files Inside Unified Bottom Pane |
| :---: | :---: |
| ![Unified Build Diagnostics Splitter](docs/screenshots/build_diagnostics_splitter.png) | ![Find in Files Bottom Tab](docs/screenshots/find_in_files_bottom_tab.png) |

| Merged Parallel Stack Tree & Rank Sub-Groups | OpenMP Logical Region & Barrier Inspector (OMPD) |
| :---: | :---: |
| ![Merged Parallel Stack Tree](docs/screenshots/merged_parallel_stack_tree.png) | ![OpenMP OMPD Inspector](docs/screenshots/openmp_ompd_inspector.png) |

Browse the full [Screenshot Gallery](docs/Gallery.md) for checkpoints, signals, calculator, remote target dialogs, and themes.

</details>

---

## Supported Languages & Backends

| Language | Support | Compilers & Capabilities |
| :--- | :--- | :--- |
| **C** | First-class | GCC, Clang, Intel `icx`; multi-rank MPI debugging, `T[N]` introspection, row-major array plotting, and pointer graphs. |
| **C++** | First-class | GCC, Clang, Intel `icpx`; STL introspection (`std::array`, `std::vector`, `std::span`, `std::valarray`), `libstdc++` pretty-printers, and `clangd` LSP. |
| **Fortran** | First-class | GFortran, Intel `ifx`; automatic frame detection, 1-based inclusive slicing (`arr(1:16)`, `mat(2:5, 1:4)`), bounds parsing, and column-major heatmaps ([Fortran + OpenMP Tutorial](docs/Tutorial-Fortran-OpenMP.md)). |
| **Rust, Zig, Odin** | Experimental | Standard DWARF debugging via `rustc`/`cargo` (`rsmpi`), `zig build -Doptimize=Debug -fllvm`, and `odin build . -debug`. Richer slice/container inspection and pretty-printers are under development and welcome community PRs. |

**Backends & Platforms:** GDB `10+` (`GDB/MI3`), `cuda-gdb`, `rocgdb`, LLDB (`lldb-dap`); OpenMPI, MPICH, and OpenMP; native Linux Wayland, X11, and `--headless` offscreen mode.

---

## Native Plugin Ecosystem

GridLock exposes a modular, zero-core-linkage **C99 plugin ABI v2.0 (`0x00020000u`, `gridlock_plugin_init`)** across `include/gridlock/plugin_*.h` with first-class **C99**, **C++23**, and optional **Lua / LuaJIT (`plugins/gridlock_lua/`, `-Dlua=auto`)** support:

* **Modular v2.0 Subsystems:** Composable sub-tables for `core`, `buf` (virtual buffers & extmarks), `keymap` (modal/chorded keymaps & commands), `autocmd` (ordered/vetoable hooks), `dbg` (MI async, type visualizers, rank badges, DWARF inspection), `ui` (tables, trees, 2D retained-mode canvases, heatmaps, floating `Qt::Tool` popups), `marks_regs`, and `diag`.
* **Optional Lua / LuaJIT Scripting & Live Plugin Playground:** Write `init.lua` scripts using idiomatic `gl.*` APIs with offline LuaRocks support and instruction-count watchdog protection, or iterate live with `-Dplugin_playground=true` and `--config-dir <path>` isolation.
* **Multi-Forge Package Manager & Live Hot-Reload:** Install and update plugins from GitHub, GitLab, Codeberg, Gitea, or custom Git URLs with `plugins.toml` / `plugins-lock.toml` manifests, SHA-256 workspace trust, and deterministic resource reclamation on unload.
* **Scaffolding & Headless CI Verification:** Scaffold out-of-tree plugins via `lua scripts/init_plugin.lua` and verify binaries via `./builddir/gridlock --verify-plugin <path.so>`.

Read the [Plugins User Guide](docs/Plugins.md), [Plugin API Documentation Hub](docs/Plugin-API-Hub.md) ([C99](docs/Plugin-C99-ABI.md), [C++23](docs/Plugin-CPP23-API.md), [Lua / LuaJIT](docs/Lua-API.md)), and [Plugin Architecture & Lifecycle](docs/Plugin-Architecture-and-Lifecycle.md).

---

## Documentation

All pages in `docs/` are mirrored automatically to the [GridLock GitHub Wiki](https://github.com/bnorthern42/GridLock/wiki).

### Getting Started & Tutorials
* [Installation and Building](docs/Installation-and-Building.md)
* [Quickstart and Workflows](docs/Quickstart-and-Workflows.md)
* [Tutorials Walkthrough](docs/Tutorials-Walkthrough.md)
* [Hybrid MPI + OpenMP Fortran Tutorial](docs/Tutorial-Fortran-OpenMP.md)

### Debugging Workflows (How-To Guides)
* [User Manual: UI and Debugging](docs/User-Manual-UI-and-Debugging.md)
* [View Modes and Central Workspace Layout](docs/View-Modes-and-Layout.md)
* [Build Diagnostics and Find in Files](docs/Build-and-Find-in-Files.md)
* [Server Rack View](docs/Server-Rack-View.md)
* [MPI Diagnostics and HPC Analysis](docs/MPI-Diagnostics-and-HPC-Analysis.md)
* [OpenMP Logical Region, Task, and Barrier Inspector (OMPD)](docs/OpenMP-OMPD-Inspector.md)
* [Memory, Reverse Engineering, and Profiling](docs/Memory-Reverse-Engineering-and-Profiling.md)
* [Struct Layout, Cache-Line Inspector, and Typed Memory Overlays](docs/Struct-Layout-and-Cache-Line-Inspector.md)
* [Reference Manual and Package Manager Search](docs/Reference-Manual-and-Package-Search.md)

### Customization & Reference
* [Configuration and Customization](docs/Configuration-and-Customization.md)
* [Vim Modal Editing](docs/Vim-Modal-Editing.md)
* [Keyboard Shortcuts and Quick Reference](docs/Keyboard-Shortcuts-and-Reference.md)
* [GDB Reference & Cheat Sheet](docs/GDB-Reference.md)
* [Screenshot Gallery](docs/Gallery.md)
* [Engineering Roadmap](docs/ROADMAP.md)

### Extending & Contributing (Architecture & Plugins)
* [Plugin API Documentation Hub (C99, C++23 & Lua)](docs/Plugin-API-Hub.md)
* [Lua / LuaJIT `gl.*` API Reference](docs/Lua-API.md)
* [Using Plugins in GridLock](docs/Plugins.md)
* [Developer Architecture and Testing](docs/Developer-Architecture-and-Testing.md)
* [Plugin Architecture and Lifecycle](docs/Plugin-Architecture-and-Lifecycle.md)
* [Plugin C99 ABI Reference](docs/Plugin-C99-ABI-Reference.md)
* [Plugin Authoring Guide (ABI v2.0 & Lua Host)](docs/Plugin-Authoring.md)
* [Plugin Authoring and UI Surfaces](docs/Plugin-Authoring-and-UI-Surfaces.md)
* [Stability and Dependency Audit](docs/Stability-Audit.md)
* [Engineering Roadmap](docs/ROADMAP.md)

---

## Building from Source

<details>
<summary><strong>Build from Source</strong></summary>

**Prerequisites:** GCC `13+`, Clang `17+`, or Intel `icpx` `2024+` (C++23); Meson `>= 1.3.0` and Ninja; Qt 6 (`Core`, `Gui`, `Widgets`, `Network`, `Sql`, `Concurrent`, optional `Svg` via `-Dsvg=auto`, `Test` for tests, optional `qtermwidget6` via `-Dqtermwidget=auto` with built-in Qt 6 fallback); `Qt-Advanced-Stylesheets` submodule; GDB `>= 10.0`; OpenMPI or MPICH.

```bash
git clone --recurse-submodules https://github.com/bnorthern42/GridLock.git
cd GridLock

cmake -S external/Qt-Advanced-Stylesheets -B external/Qt-Advanced-Stylesheets/build \
      -GNinja -DQT_VERSION_MAJOR=6 -DCMAKE_BUILD_TYPE=Release
ninja -C external/Qt-Advanced-Stylesheets/build

meson setup builddir
ninja -C builddir
./builddir/gridlock

# Run all 67 headless test suites:
QT_QPA_PLATFORM=offscreen meson test -C builddir --print-errorlogs

# Optional user-initiated ASan/UBSan + TSan multi-rank stress-soak harness (local dev only):
bash scripts/stress_soak.sh --mode asan --duration 30 --ranks 16 --seed 42
```

See [Installation and Building](docs/Installation-and-Building.md) for distro package lists, minimal HPC flags (`-Dqtermwidget=disabled -Dsvg=disabled`), and AppImage builds.

</details>

---

## Roadmap

During the `0.13.x` beta cycle, development is focused on hardening stability toward `v1.0`: Slurm staging and SSH port-forwarding resilience, golden GDB/MI regression fixtures across GDB/compiler releases, and community-driven DWARF container support for Rust, Zig, and Odin. See the [Engineering Roadmap](docs/ROADMAP.md) and [Stability and Dependency Audit](docs/Stability-Audit.md).

---

## Contributing & License

Contributions, sanitized GDB/MI traces, and regression tests are welcome. See the [Contributing Guide](CONTRIBUTING.md) and [Pull Request Template](.github/pull_request_template.md).

* [Changelog](CHANGELOG.md) · [Accessibility](ACCESSIBILITY.md) · [Security](SECURITY.md) · [MIT License](LICENSE)
