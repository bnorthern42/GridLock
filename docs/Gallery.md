# GridLock Screenshot Gallery

Extended visual tour of GridLock's workstation tools, preferences, remote debugging dialogs, and themes. See the [README](../README.md#screenshot-gallery) for the primary parallel debugging and analysis highlights.

---

## Navigation, Breakpoints & Workstation Ergonomics

| Search Everywhere (`Double Shift` / `Ctrl+P`) | Customizable Toolbar Layout (`Appearance -> Toolbar`) |
| :---: | :---: |
| ![Search Everywhere showing tabbed scopes, 2-line rows, S/M/L/XL size toggle, and 35-line numbered context preview](screenshots/v088_search_everywhere.png) | ![Preferences Appearance -> Toolbar showing item reordering, 24px spacers, flex springs, and separators](screenshots/v088_preferences_toolbar.png) |

| Line-Anchored Conditional Breakpoint & Logpoint Popover | Bottom Tool-Window Rail (`Debug` Mode) |
| :---: | :---: |
| ![Conditional Breakpoint Popover anchored to line 34 of deadlock_ring.cpp](screenshots/breakpoint_popover.png) | ![Bottom Tool Rail in Debug mode showing GDB Console, Memory View, and Evaluator](screenshots/tool_rail_debug_tabs.png) |

---

## Remote Targets, Slurm & HPC Package Discovery

| Remote GDB Target (`qemu-user -g` / `gdbserver`) | 16-Directive `#SBATCH` Batch Script Importer (Experimental / Untested) |
| :---: | :---: |
| ![Remote Target dialog expanding localhost:1234..1237 with gdb-multiarch](screenshots/attach_remote.png) | ![Preferences dialog showing 16 auto-detected SLURM batch directives](screenshots/preferences_slurm_autodetect.png) |

| System & HPC Package Search (`spack`, `dnf`, `pacman`, `apt`) | Cross-Rank Variable Comparison Grid |
| :---: | :---: |
| ![Package Manager showing MPI package search results in Table mode](screenshots/package_manager_mpi_search.png) | ![Differential variable comparison highlighting divergent values across MPI ranks](screenshots/tutorial_differential_grid.png) |

---

## Checkpoints, Signals, Calculator & Themes

| Copy-on-Write Fork Checkpoints (`Ctrl+Alt+K`) | Signal Disposition Matrix & Catchpoints (`Ctrl+Alt+S`) |
| :---: | :---: |
| ![Checkpoints dialog listing saved process snapshots with pre-fork safety checks](screenshots/v087_cow_checkpoints.png) | ![Signals and Catchpoints dialog showing Stop/Print/Pass matrix and C++/syscall catchpoints](screenshots/v087_signals_and_catchpoints.png) |

| Programmer's Calculator (`Ctrl+Alt+C`) | Daylight Paper Light Theme |
| :---: | :---: |
| ![Programmer Calculator showing hex, decimal, octal, binary, IEEE-754 floats, and 64-bit interactive grid](screenshots/v087_programmer_calculator.png) | ![GridLock workstation rendered in the Daylight Paper light theme](screenshots/theme_daylight_light.png) |
