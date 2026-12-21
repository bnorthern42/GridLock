---
title: LLNL Caliper Integration
description: Profile HPC targets in GridLock using LLNL Caliper CALI_CONFIG presets, .cali output capture, and the integrated cali-query report viewer.
---

# LLNL Caliper Integration

GridLock integrates with [LLNL Caliper](https://software.llnl.gov/Caliper/) so you can collect runtime performance profiles from instrumented C, C++, Fortran, MPI, and OpenMP targets and inspect `.cali` reports directly inside the IDE.

## Requirements

- **Zero GridLock build dependency:** `libcaliper` is not required to build or run GridLock.
- **Target binary instrumentation:** Only the target application you want to profile needs to be compiled with Caliper annotations and linked against `libcaliper`.
- **In-app `.cali` viewer:** `cali-query` must be available on `PATH` to render `.cali` files in the Caliper Report dock or run `cali-query` from the integrated terminal. If `cali-query` is not detected when a non-`Off` preset is selected, Execution Center displays a non-blocking `cali-query not in PATH` status badge.

---

## Execution Center Presets

Open **Execution Center** (`ExecutionControlDock`) and select **PROFILING -> Caliper Profiler** in the left sidebar to configure Caliper profiling before launching a local or MPI run. GridLock injects the selected environment variables into both standard launches and GDB/MPI parallel launches.

| Preset | Injected Environment | Notes |
| --- | --- | --- |
| `Off` (default) | *(none)* | Leaves the launch environment untouched. |
| `runtime-report` | `CALI_CONFIG=runtime-report,profile.mpi` | Prints a wall-time summary with MPI profiling enabled. |
| `runtime-profile` | `CALI_CONFIG=runtime-profile` | Records per-region runtime profile metrics. |
| `openmp-report` | `CALI_CONFIG=openmp-report,show_threads=true,show_regions=false` and `CALI_USE_OMPT=1` | Collects OpenMP thread activity via OMPT. |
| `mpi-report (LD_PRELOAD)` | `CALI_CONFIG=mpi-report` and prepends `libcaliper.so` to `LD_PRELOAD` | Profiles unmodified dynamically linked MPI binaries at launch. |
| `callpath-sample-report (LD_PRELOAD)` | `CALI_CONFIG=callpath-sample-report` and prepends `libcaliper.so` to `LD_PRELOAD` | Profiles unmodified dynamically linked binaries via sampling. |
| `Custom` | `CALI_CONFIG=<custom string>` | Uses your custom `CALI_CONFIG` specification verbatim. |

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/caliper-exec-center-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/caliper-exec-center-light.png">
  <img alt="Execution Control Center PROFILING -> Caliper Profiler sidebar page with runtime-report preset and .cali output path" src="screenshots/caliper-exec-center-dark.png">
</picture>

*Execution Center showing the Caliper Profiler preset selector and optional `.cali` output path.*

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/caliper-ld-preload-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/caliper-ld-preload-light.png">
  <img alt="Execution Center Caliper LD_PRELOAD preset with libcaliper.so path field" src="screenshots/caliper-ld-preload-dark.png">
</picture>

*Execution Center configured with an `LD_PRELOAD` diagnostic preset and explicit `libcaliper.so` path.*

### Optional `.cali` Output Path

- Enter a file path in the optional `.cali` output field (or use the default `gridlock_profile.cali` toggle and `...` browse button) to append `spot(output=<path>)` to `CALI_CONFIG`.
- In `Custom` mode, GridLock preserves any explicit `.cali` or `output=` clause you already wrote instead of overwriting it.
- All Caliper settings (`preset`, `custom_config`, and `output_path`) are persisted automatically in `config.toml` under the `[caliper]` section via `ConfigManager`.

---

## Inspecting `.cali` Files in GridLock

GridLock provides a dedicated **Caliper Report** viewer (`CaliperReportWidget`) that runs `cali-query -t <file>` asynchronously off the GUI thread and displays the parsed results in a sortable table styled with `ThemeManager`.

### Ways to Open a `.cali` Report

1. **Top-level menu:** Select **Tools -> Open Caliper Report (.cali)...** to choose a `.cali` file from disk and load it into the Caliper Report dock.
2. **Docks & Panels:** Toggle **View -> Docks & Panels -> Runtimes & Output -> Caliper Report** (or click the **Caliper Report** tab in the bottom panel under the **MPI** rail group).
3. **Project / File Explorer:**
   - Double-click any `*.cali` file to open it directly in **Caliper Report**.
   - Right-click any `*.cali` file to choose **Open in Caliper Report (cali-query)** or **Run cali-query in Terminal**.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/caliper-menu-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/caliper-menu-light.png">
  <img alt="Tools menu showing Open Caliper Report (.cali) action and keyboard shortcuts" src="screenshots/caliper-menu-dark.png">
</picture>

*Top-level **Tools** menu entry for opening `.cali` reports directly.*

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/caliper-file-context-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/caliper-file-context-light.png">
  <img alt="File Explorer context menu on a .cali file with Open in Caliper Report and Run cali-query in Terminal" src="screenshots/caliper-file-context-dark.png">
</picture>

*File Explorer context menu actions for `.cali` profile files.*

### Caliper Report Toolbar, Plotter & Row Actions

- **Toolbar:** **Open .cali...**, **Refresh**, live region **Filter** input, **Copy Raw Output**, and **Plot Report...** (opens the pure-`QPainter` **Array & Timing Plotter** with PNG, SVG, and CSV export).
- **Row context menu:** Right-click any table row to **Copy Row**, **Copy Region Path**, or **Filter by Region**.
- **Two linked tabs:** Switch between the sortable **Table** view and the interactive **Timeline & Flamegraph** (`CaliperProfilerView`) view directly inside the Caliper Report dock.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/caliper-report-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/caliper-report-light.png">
  <img alt="Caliper Report dock displaying parsed cali-query rows from matmul.cali" src="screenshots/caliper-report-dark.png">
</picture>

*Caliper Report dock displaying parsed `cali-query` timing columns and hierarchical region paths from a real `matmul.cali` run.*

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/timing-plotter-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/timing-plotter-light.png">
  <img alt="Array and Timing Plotter dialog rendering Caliper region timings with PNG, SVG, and CSV export" src="screenshots/timing-plotter-dark.png">
</picture>

*Array & Timing Plotter opened from Caliper Report (`Plot Report...`) with 1x/2x PNG, vector SVG, and CSV export.*

---

## Timeline, Flamegraph & Multi-Run Compare

Switch to the **Timeline & Flamegraph** tab inside **Caliper Report** to inspect profiles visually with pure `QPainter` rendering (no GPU or QML required):

- **Flamegraph & Icicle View:** Works on every `.cali` file (including aggregate `runtime-profile` and `spot` captures). Click any frame to zoom into a subtree with interactive breadcrumb navigation, toggle **Icicle** orientation, search regions with live matched `% of total` calculation, or enable **Color by Delta** when comparing two runs.
- **Swimlane Timeline View:** Automatically renders collapsible Process / MPI Rank / OpenMP Thread lanes with nested region bars on a zoomable time axis whenever timestamped trace data (`event-trace` / `time.offset`) is present.
- **Multi-Run Compare View:** Click **Add Compare...** to load a second `.cali` run (for example `-O2` vs `-O0` builds) and inspect side-by-side grouped bar charts, signed `Delta (ms)` / `Delta %` tables, and the **Run Metadata** & **Selected Region** inspector.
- **Direct Export:** Export the active Flamegraph, Timeline, or Compare view to **PNG**, **SVG**, or **CSV** directly from the toolbar.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/caliper-flamegraph-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/caliper-flamegraph-light.png">
  <img alt="Caliper Profiler Flamegraph view showing matmul_naive and matmul_ikj hierarchy with Run Metadata and Selected Region inspector" src="screenshots/caliper-flamegraph-dark.png">
</picture>

*Interactive Flamegraph view populated from a real `matmul.cali` capture with breadcrumb zoom and Run Metadata / Selected Region inspector.*

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/caliper-timeline-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/caliper-timeline-light.png">
  <img alt="Caliper Profiler Swimlane Timeline view showing timestamped trace.cali spans on a millisecond time axis" src="screenshots/caliper-timeline-dark.png">
</picture>

*Swimlane Timeline view populated from a real `event-trace` (`trace.cali`) capture showing nested region spans along a zoomable time axis.*

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/caliper-compare-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/caliper-compare-light.png">
  <img alt="Caliper Profiler Compare Runs view comparing -O2 and -O0 matmul runs with grouped bar chart and signed delta percentages" src="screenshots/caliper-compare-dark.png">
</picture>

*Multi-Run Compare view contrasting `-O2` (`matmul_O2.cali`) against `-O0` (`matmul_O0.cali`) with grouped bar charts and signed delta percentages.*

---

## Multi-Rank MPI & OpenMP Captures

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/caliper-report-mpi-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/caliper-report-mpi-light.png">
  <img alt="Caliper Report dock showing 4-rank MPI matrix multiplication regions" src="screenshots/caliper-report-mpi-dark.png">
</picture>

*Caliper Report inspecting a 4-rank MPI matrix multiplication (`mpi_matmul.cali`) capture.*

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/caliper-report-omp-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/caliper-report-omp-light.png">
  <img alt="Caliper Report dock showing 4-thread OpenMP parallel matrix multiplication regions" src="screenshots/caliper-report-omp-dark.png">
</picture>

*Caliper Report inspecting a 4-thread OpenMP parallel matrix multiplication (`omp_matmul.cali`) capture.*

---

## Quick `cali-query` CLI Reference

You can also inspect `.cali` files or explore available Caliper configurations from the terminal:

```bash
# List all built-in Caliper ConfigManager presets
cali-query --help=configs

# Inspect options for a specific preset (for example, runtime-report)
cali-query --help=runtime-report

# Print a formatted tree/table report from a .cali file
cali-query -t run.cali

# Run a custom CalQL aggregation query
cali-query -q "SELECT *,sum(time.inclusive.duration) FORMAT table" run.cali
```

For a complete C++ walkthrough with source annotations, build commands, and cache-locality analysis, see [Caliper Example: Matrix Multiplication](Caliper-Matmul-Example). For full Caliper documentation, visit the [LLNL Caliper Documentation](https://software.llnl.gov/Caliper/).

---

## Attribution

GridLock's optional runtime Caliper integration interfaces with [LLNL Caliper](https://github.com/LLNL/Caliper) (`Copyright (c) 2015-2024, Lawrence Livermore National Security, LLC. All rights reserved.`, BSD 3-Clause License, `LLNL-CODE-678900`). Neither the name of Lawrence Livermore National Security, LLC, nor the names of Caliper's contributors are used to endorse or promote GridLock.
