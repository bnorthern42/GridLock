# GridLock Screenshot Gallery

Extended visual tour of GridLock's workstation tools, preferences, remote debugging dialogs, and themes. Every feature preview adapts automatically to Light and Dark mode. See the [README](https://github.com/bnorthern42/GridLock#screenshot-gallery) for the primary parallel debugging and analysis highlights.

---

## `v0.17.5` LLNL Caliper Profiler, Timing Plotter, Relative Line Numbers & Layout Profiles

| Caliper Flamegraph & Metadata Inspector (`matmul.cali`) | Caliper Swimlane Timeline (`event-trace` / `trace.cali`) |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/caliper-flamegraph-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/caliper-flamegraph-light.png"><img alt="Caliper Flamegraph view showing matmul_naive and matmul_ikj hierarchy with Run Metadata and Selected Region inspector" src="screenshots/caliper-flamegraph-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/caliper-timeline-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/caliper-timeline-light.png"><img alt="Caliper Swimlane Timeline view showing timestamped trace.cali spans on a millisecond axis" src="screenshots/caliper-timeline-dark.png"></picture> |

| Caliper Multi-Run Compare (`-O2` vs `-O0` Delta Table) | Execution Control Center (`PROFILING -> Caliper Profiler`) |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/caliper-compare-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/caliper-compare-light.png"><img alt="Caliper Multi-Run Compare view contrasting -O2 and -O0 runs with grouped bars and signed deltas" src="screenshots/caliper-compare-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/caliper-exec-center-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/caliper-exec-center-light.png"><img alt="Execution Control Center Caliper Profiler sidebar page with runtime-report preset and injected environment preview" src="screenshots/caliper-exec-center-dark.png"></picture> |

| Array & Timing Plotter (`PNG` / `SVG` / `CSV` Export) | Hybrid Relative Line Numbers & Mouse-Resizable Gutter |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/timing-plotter-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/timing-plotter-light.png"><img alt="Pure-QPainter Array and Timing Plotter dialog rendering real matmul.cali timings with PNG, SVG, and CSV export" src="screenshots/timing-plotter-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/editor-relative-gutter-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/editor-relative-gutter-light.png"><img alt="Source editor showing hybrid relative line numbers, breakpoints, active execution line, and widened mouse-resizable gutter" src="screenshots/editor-relative-gutter-dark.png"></picture> |

| Editable Layout Profiles (`Preferences -> Docks & Panels`) | Caliper Report Table (`cali-query` Multi-Rank MPI) |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/layout-profiles-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/layout-profiles-light.png"><img alt="Preferences Docks and Panels page with Editable Layout Profiles toolbar and dock toggles" src="screenshots/layout-profiles-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/caliper-report-mpi-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/caliper-report-mpi-light.png"><img alt="Caliper Report dock displaying 4-rank MPI matrix multiplication timings" src="screenshots/caliper-report-mpi-dark.png"></picture> |

---

## `v0.17` Code Editing, LSP 3.17, Snippets, Git Blame & Theme Customization

| Bottom `Build` Rail & `Code Diagnostics` Dock (`Quick Fix` / `Fix All`) | Synchronized Multi-Pane Git Blame, Context Menu & Hunk Popover |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/code_diagnostics_bottom_dock-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/code_diagnostics_bottom_dock-light.png"><img alt="Bottom Build category rail and Code Diagnostics dock with clickable Quick Fix row buttons and Fix All toolbar action" src="screenshots/code_diagnostics_bottom_dock-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/git_blame_split_panes-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/git_blame_split_panes-light.png"><img alt="Split editor panes with synchronized Git Blame gutter columns, Git context submenu, commit details card, and hunk revert popover" src="screenshots/git_blame_split_panes-dark.png"></picture> |

| LSP Completion & Snippet Side-by-Side Preview Drawer | Floating `SnippetHoverCard` & `What-Key` Multi-Stroke Chords |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/lsp_completion_preview_drawer-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/lsp_completion_preview_drawer-light.png"><img alt="LSP Completion Popup with attached side-by-side snippet and symbol documentation preview drawer" src="screenshots/lsp_completion_preview_drawer-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/what_key_chord_popup-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/what_key_chord_popup-light.png"><img alt="What-Key multi-column chord discovery popup showing leader snippet bindings" src="screenshots/what_key_chord_popup-dark.png"></picture> |

| `Preferences -> Snippets` (`Installed Snippets` & Live TOML Preview) | Multi-Forge Snippet Pack Importer (`GitHub` / `GitLab` / `Codeberg` / `Gist`) |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/prefs_snippets_installed-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/prefs_snippets_installed-light.png"><img alt="Preferences Snippets tab showing installed C++, Fortran, and Assembly snippets with syntax-highlighted TOML body and expanded preview" src="screenshots/prefs_snippets_installed-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/prefs_snippets_import-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/prefs_snippets_import-light.png"><img alt="Preferences Import Snippet Packs tab showing multi-pack repository discovery and editable trigger validation" src="screenshots/prefs_snippets_import-dark.png"></picture> |

| Editor Token `SnippetHoverCard` Preview | Interactive Palette Swatch Color Picker & `Reset to Default` |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/snippet_hover_card-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/snippet_hover_card-light.png"><img alt="Floating SnippetHoverCard previewing an ARMv8 NEON FMLA microkernel snippet" src="screenshots/snippet_hover_card-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/theme_customizer_color_picker-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/theme_customizer_color_picker-light.png"><img alt="Preferences Appearance page with interactive palette swatch QColorDialog picker and Reset to Default button" src="screenshots/theme_customizer_color_picker-dark.png"></picture> |

---

## Navigation, Breakpoints & Workstation Ergonomics

| Search Everywhere (`Double Shift` / `Ctrl+P`) | Customizable Toolbar Layout (`Appearance -> Toolbar`) |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/v088_search_everywhere-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/v088_search_everywhere-light.png"><img alt="Search Everywhere showing tabbed scopes, 2-line rows, S/M/L/XL size toggle, and 35-line numbered context preview" src="screenshots/v088_search_everywhere-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/v088_preferences_toolbar-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/v088_preferences_toolbar-light.png"><img alt="Preferences Appearance -> Toolbar showing item reordering, 24px spacers, flex springs, and separators" src="screenshots/v088_preferences_toolbar-dark.png"></picture> |

| Line-Anchored Conditional Breakpoint & Logpoint Popover | Bottom Tool-Window Rail (`Debug` Mode) |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/breakpoint_popover-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/breakpoint_popover-light.png"><img alt="Conditional Breakpoint Popover anchored to line 34 of deadlock_ring.cpp" src="screenshots/breakpoint_popover-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/tool_rail_debug_tabs-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/tool_rail_debug_tabs-light.png"><img alt="Bottom Tool Rail in Debug mode showing Build, Program Output, Find in Files, GDB Console, Memory View, and Evaluator" src="screenshots/tool_rail_debug_tabs-dark.png"></picture> |

| Unified Build Diagnostics & Side-by-Side Splitter | Find in Files (`Ctrl+Shift+F` / `Ctrl+Shift+H`) |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/build_diagnostics_splitter-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/build_diagnostics_splitter-light.png"><img alt="Build tab inside BottomConsoleTabs with side-by-side diagnostics table, raw compiler log, and checked filter toggles" src="screenshots/build_diagnostics_splitter-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/find_in_files_bottom_tab-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/find_in_files_bottom_tab-light.png"><img alt="Find in Files tab inside BottomConsoleTabs with grouped matches, Replace input, and active Aa toggle" src="screenshots/find_in_files_bottom_tab-dark.png"></picture> |

| Toolbar Build Dropdown Menu | Interactive Multi-Rank GDB/MI Console |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/build_menu-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/build_menu-light.png"><img alt="Toolbar Build split-button menu open above the unified Build tab" src="screenshots/build_menu-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/gdb_mi_console-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/gdb_mi_console-light.png"><img alt="Interactive multi-rank GDB/MI console tab with broadcast command history" src="screenshots/gdb_mi_console-dark.png"></picture> |

| Merged Parallel Stack Tree & Sub-Groups | DWARF Struct Layout & 64-Byte Cache-Line Inspector |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/merged_parallel_stack_tree-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/merged_parallel_stack_tree-light.png"><img alt="Call Stack dock in Merged Tree mode isolating straggler ranks alongside Diverged execution scope" src="screenshots/merged_parallel_stack_tree-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/dwarf_struct_layout_inspector-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/dwarf_struct_layout_inspector-light.png"><img alt="Struct Layout and 64-Byte Cache-Line Inspector analyzing HaloParticle" src="screenshots/dwarf_struct_layout_inspector-dark.png"></picture> |

| Typed Struct Memory Overlay in `Memory View` | OpenMP Logical Region & Barrier Inspector (OMPD) |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/memview_typed_struct_overlay-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/memview_typed_struct_overlay-light.png"><img alt="Memory View displaying a live typed (Particle*)0x00404000 overlay alongside hex and ASCII rows" src="screenshots/memview_typed_struct_overlay-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/openmp_ompd_inspector-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/openmp_ompd_inspector-light.png"><img alt="OpenMP Logical Region, Team, Task, and Barrier Inspector paired with collapsed OpenMP runtime frames in Call Stack" src="screenshots/openmp_ompd_inspector-dark.png"></picture> |

---

## Remote Targets, MPI Queues, Slurm & HPC Package Discovery

| Remote GDB Target (`qemu-user -g` / `gdbserver`) | 16-Directive `#SBATCH` Batch Script Importer (Experimental / Untested) |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/attach_remote-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/attach_remote-light.png"><img alt="Remote Target dialog expanding localhost:1234..1237 with gdb-multiarch" src="screenshots/attach_remote-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/preferences_slurm_autodetect-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/preferences_slurm_autodetect-light.png"><img alt="Preferences dialog showing 16 auto-detected SLURM batch directives" src="screenshots/preferences_slurm_autodetect-dark.png"></picture> |

| MPI Message Queue (`MPIR` / `mqs_`) Inspector | Cross-Rank Variable Comparison Grid |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/mpi_message_queue_inspector-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/mpi_message_queue_inspector-light.png"><img alt="MPI Message Queue Inspector showing posted receives, active sends, unexpected messages, and tag mismatch diagnostics" src="screenshots/mpi_message_queue_inspector-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/tutorial_differential_grid-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/tutorial_differential_grid-light.png"><img alt="Differential variable comparison highlighting divergent values across MPI ranks" src="screenshots/tutorial_differential_grid-dark.png"></picture> |

| System & HPC Package Search (`Table` View) | Package Manager (`List` View) |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/package_manager_mpi_search-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/package_manager_mpi_search-light.png"><img alt="Package Manager showing MPI package search results in Table mode" src="screenshots/package_manager_mpi_search-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/package_manager_list_view-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/package_manager_list_view-light.png"><img alt="Package Manager displaying installed and available packages in List View" src="screenshots/package_manager_list_view-dark.png"></picture> |

---

## Checkpoints, Signals, Calculator & Scoped Search

| Copy-on-Write Fork Checkpoints (`Ctrl+Alt+K`) | Signal Disposition Matrix & Catchpoints (`Ctrl+Alt+S`) |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/v087_cow_checkpoints-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/v087_cow_checkpoints-light.png"><img alt="Checkpoints dialog listing saved process snapshots with pre-fork safety checks" src="screenshots/v087_cow_checkpoints-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/v087_signals_and_catchpoints-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/v087_signals_and_catchpoints-light.png"><img alt="Signals and Catchpoints dialog showing Stop/Print/Pass matrix and C++/syscall catchpoints" src="screenshots/v087_signals_and_catchpoints-dark.png"></picture> |

| Programmer's Calculator (`Ctrl+Alt+C`) | Standalone Scoped Search (`All` / `Symbols`) |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/v087_programmer_calculator-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/v087_programmer_calculator-light.png"><img alt="Programmer Calculator showing hex, decimal, octal, binary, IEEE-754 floats, and 64-bit interactive grid" src="screenshots/v087_programmer_calculator-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/search_everywhere-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/search_everywhere-light.png"><img alt="Search Everywhere standalone dialog across All and Symbols scopes" src="screenshots/search_everywhere-dark.png"></picture> |

See [Configuration and Customization](Configuration-and-Customization#theme-gallery-previews) for all 19 curated dark and light theme previews.
