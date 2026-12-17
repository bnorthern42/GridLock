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
  <img alt="Tools menu showing Open Caliper Report (.cali) action" src="screenshots/caliper-menu-dark.png">
</picture>

*Top-level Tools menu entry for opening `.cali` reports directly.*

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/caliper-file-context-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/caliper-file-context-light.png">
  <img alt="File Explorer context menu on a .cali file with Open in Caliper Report and Run cali-query in Terminal" src="screenshots/caliper-file-context-dark.png">
</picture>

*File Explorer context menu actions for `.cali` profile files.*

### Caliper Report Toolbar & Row Actions

- **Toolbar:** **Open .cali...**, **Refresh**, live region **Filter** input, and **Copy Raw Output**.
- **Row context menu:** Right-click any table row to **Copy Row**, **Copy Region Path**, or **Filter by Region**.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/caliper-report-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/caliper-report-light.png">
  <img alt="Caliper Report dock displaying parsed cali-query rows and toolbar" src="screenshots/caliper-report-dark.png">
</picture>

*Caliper Report dock displaying parsed `cali-query` timing columns and region paths.*

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/caliper-report-context-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/caliper-report-context-light.png">
  <img alt="Caliper Report dock with live region filter applied" src="screenshots/caliper-report-context-dark.png">
</picture>

*Caliper Report dock filtered to `compute_` regions.*

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/caliper-report-mpi-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/caliper-report-mpi-light.png">
  <img alt="Caliper Report dock showing MPI matrix multiplication regions" src="screenshots/caliper-report-mpi-dark.png">
</picture>

*Caliper Report inspecting a multi-rank MPI matrix multiplication `.cali` capture.*

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/caliper-report-omp-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/caliper-report-omp-light.png">
  <img alt="Caliper Report dock showing OpenMP parallel matrix multiplication regions" src="screenshots/caliper-report-omp-dark.png">
</picture>

*Caliper Report inspecting an OpenMP parallel matrix multiplication `.cali` capture.*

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

For a complete C++ walkthrough with source annotations, build commands, and cache-locality analysis, see [Caliper Example: Matrix Multiplication](caliper-matmul-example). For full Caliper documentation, visit the [LLNL Caliper Documentation](https://software.llnl.gov/Caliper/).
