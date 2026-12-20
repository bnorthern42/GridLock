# GridLock v0.18 Roadmap

GridLock **`v0.18`** builds on the `v0.17.5` baseline to close remaining light/dark UX and code-editing polish gaps, add optional runtime integrations for DOE and academic HPC diagnostic tools (with zero hard build dependencies), and harden cross-dock stability and packaging across `x86_64` and `aarch64`.

> For the shipped `v0.17` milestone, see [Roadmap (v0.17)](Roadmap.md), [CHANGELOG.md](../CHANGELOG.md), and [hpcdebug.com](https://hpcdebug.com).

---

## Scope & Architecture Guardrails

- **Pure C++23 & Qt6 Widgets:** Zero QML, zero `QtWebEngine`, and zero GPU rendering (`QRhiWidget` is not used); all views and visualizers remain native Qt6 Widgets / `QPainter`.
- **Target Scope:** Focused on HPC education, small research labs, and small-scale 2-to-16-rank MPI and OpenMP development runs (with single-host inspection up to 256 ranks).
- **Optional Runtime Integrations Only:** Mirroring the existing optional LLNL Caliper (`libcaliper` / `.cali`) integration, every new HPC tool integration is discovered at runtime or via optional presets/importers with zero hard build-time dependencies.

---

## Completed Since `v0.17.5` Release

- [x] **Find in Files Light-Mode Fix (`81ac34f3`)** - Made `FindInFilesDockWidget::reloadStyle()` `Q_INVOKABLE`, replaced stringly-typed `QMetaObject::invokeMethod` in `MainWindowPerspectiveLayout.cpp` with a typed `QPointer` call, wired live `ThemeManager::themeChanged` updates, and themed search/replace/glob inputs, toolbar toggle buttons, status label, and results tree rows cleanly across light and dark modes.
- [x] **Distinct Light Color Scheme Palettes & QSS Cache Tag (`81ac34f3`, `2c765b27`)** - Derived `surfaceHex`, `inputHex`, `selectionBgHex`, `mutedTextHex`, and `disabledTextHex` dynamically per theme with WCAG `>= 4.5:1` contrast checks, fixed toolbar checked-state colors, added per-theme light syntax palettes in `SourceCodeView::reloadStyle()`, and updated the QSS disk cache tag to `v0.17.5`.
- [x] **Theme-Aware Assembly & Disassembly Syntax Highlighting (`27aa9023`)** - Replaced hardcoded neon lime-green (`#00ff7f`) and peach (`#ff7f50`) assembly token colors with a shared WCAG-verified `SyntaxPalette::forTheme()` helper backed by `ThemeManager::activePalette()`, connected `DisassemblyView` to `ThemeManager::themeChanged` for live `rehighlight()` on light-to-light switches, and aligned CFG basic-block and snippet highlighters.
- [x] **Watch Dock Light Mode, Toolbar Unwrapping & Populated Captures (`17c58e3a`)** - Fixed `DifferentialGrid` light-mode header and gutter rendering, unwrapped `#watchToolbar` into a two-row layout so controls do not clip at narrow side-dock widths, and seeded populated watch rows for light and dark captures.
- [x] **2x HiDPI Screenshot Refresh (`58b2815e`, `27aa9023`)** - Regenerated documentation, dock, and light/dark theme gallery screenshots at 2x HiDPI (`3360 x 2040`) using an isolated `GRIDLOCK_TEST_CONFIG_DIR` and the `v0.17.5` QSS cache.
- [x] **Documentation & Reference Updates (`f0d27e91`, `e7238b37`)** - Reorganized installation and building instructions with collapsible `<details>` sections aligned with actual Meson/CMake/Bazel build files, and added the [Slurm Workload Manager Reference](reference/Slurm.md) (`ref:slurm`) with verified SchedMD docs, university guides, and training videos inside GridLock's native `QTextBrowser` Reference Manual viewer.

---

## Planned for `v0.18`

### Pending UX & Polish Audits

- [ ] **Remaining Dock & Dialog Light/Dark Theme Parity Audits** - Audit secondary docks, popovers, tables, and modal dialogs beyond Find in Files, Watch, and Disassembly to eliminate any remaining hardcoded dark/light fills or low-contrast states.
- [ ] **Code-Completion UX & `clangd` Autocomplete Tuning Audit** - Review completion trigger characters, popup dismissal/acceptance ergonomics, ranking stability, and preview drawer interaction during rapid C/C++/Fortran editing.
- [ ] **Keyboard Focus, Narrow-Window / 2x-HiDPI Layout & Accessibility Checks** - Audit tab order, focus rings, label/button elision at narrow dock widths, and 2x HiDPI scaling across secondary dialogs and views.

### Optional LLNL, ORNL, Argonne & Academic HPC Tool Integrations

All integrations below remain strictly **optional runtime integrations** with zero hard build dependencies:

- [ ] **LLVM / LLNL Archer (OpenMP Data Race Detection)** - Optional `-fsanitize=thread` + OMPT launch preset that parses Archer race reports into the **Code Diagnostics** dock with clickable source/line jumps.
- [ ] **UTK ICL PAPI (Hardware Performance Counters)** - Optional hardware counter preset selector paired with the existing optional LLNL Caliper Profiler sidebar.
- [ ] **LLNL STAT (`stat-cl`) Stack-Trace Prefix Trees** - Optional deadlock/hang stack-trace prefix-tree capture and equivalence-class jump-to-rank workflow for multi-rank stalls.
- [ ] **Argonne Darshan (MPI/POSIX I/O Characterization)** - Optional `LD_PRELOAD` I/O profiling preset displaying per-file summary tables and pure-`QPainter` bar charts.
- [ ] **Follow-On Optional Tooling Candidates** - Evaluate lightweight runtime/importer hooks for LLNL PnMPI chaining, LLNL Adiak run metadata, LLNL Flux launch backend, LLNL Spack environment discovery, MUST MPI correctness preset, and TAU/HPCToolkit trace importers.

### Stability & Testing Hardening

- [ ] **Cross-Dock Teardown, Live Theme-Switch & Offscreen Regression Tests** - Expand headless `QT_QPA_PLATFORM=offscreen` tests covering dock teardown order, rapid light/dark theme switching, and contrast invariants.
- [ ] **Expanded Local 2-Container Slurm + MPI Docker Coverage** - Extend end-to-end launch, `sbatch`/`srun` staging, and attachment tests using GridLock's local Docker Compose harness (`tests/scripts/run_slurm_docker_tests.mjs`).
- [ ] **Defect Triage, Packaging & CI Hardening** - Continue bug triage, verify `x86_64` and `aarch64` AppImage and `.deb` artifacts across target Linux distributions, and keep headless Meson/CMake/Bazel CI green.
