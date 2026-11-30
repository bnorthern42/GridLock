# GridLock Stability & Modernization Audit (v0.11.0)

**Scope:** Active architecture, C++23/Qt6 modernization, and release quality-gate checklist for GridLock **`v0.11.0`** on `master`.
**Archived Baseline:** All `v0.10.0` stability, security, protocol, lifecycle, and UI hardening items (`62 Completed | 1 Deferred`) are archived in [`docs/audits/Stability-Audit-v0.10.0.md`](audits/Stability-Audit-v0.10.0.md).
**Reconciliation Status (v0.11.0 Kickoff + `qt-ui-design` Audit):** **4 Completed (`[x]`) | 19 Open (`[ ]`)** actionable items across Section 1 (`1` open), Section 2 (`6` open), Section 3 (`3` open), and Section 4 (`4` Critical completed, `6` Warning + `3` Opportunity = `9` open; plus `2/6` passing on the Section 4.4 Desktop Accessibility & UX Gate Checklist). All C/C++ source and header files under `src/`, `include/`, and `tests/` remain strictly under the `800`-line `agent.md` ceiling (`0` files `>= 800` lines).

---

## Executive Summary

| Section | Focus Area | Completed (`[x]`) | Open (`[ ]`) | Priority |
| :--- | :--- | :---: | :---: | :---: |
| **1. Directory & Module Layout** | Deferred `v0.10.0` `src/ui/` & `src/backend/` domain partitioning | 0 | 1 | Medium |
| **2. C++23 & Qt6 Modernization** | Deferred `qt-cpp-review` type-safety, container, and API naming cleanups | 0 | 6 | Low-Medium |
| **3. v0.11.0 Release Quality Gates** | Visual/DPI/contrast review, extended ASan/TSan soak, and file-size headroom | 0 | 3 | High |
| **4. `qt-ui-design` UX & WCAG 2.2 Audit** | `4` Critical (completed), `6` Warning, and `3` Opportunity UI/UX & accessibility findings | 4 | 9 | Critical |
| **Total** | **v0.11.0 Actionable Audit Plan** | **4** | **19** | |

---

## 1. Deferred Architectural & Directory Grouping (v0.10.0 Carry-Over)

- [ ] **Partition dense `src/ui/views/` and `src/ui/widgets/` by feature domain and fold single-purpose sibling directories (`src/ui/tutorial/`, `src/backend/`)**:
  - **Target Paths:** `meson.build`, `src/ui/views/{Disassembly*,SourceCode*,EditorSyntaxHighlighter*,CsvTablePreviewWidget*,MemView*,MemoryProfiler*,RegisterView*,ServerRackView*}`, `src/ui/widgets/{DifferentialGrid*,MpiDiagnosticsWidget*,MpiNetworkLogWidget*,ProjectExplorer*,FileIconProvider*,InlineFindBar*,SpackManager*,HpcConsole*}`, `src/ui/GdbConsoleWidget.{hpp,cpp}`, `src/ui/tutorial/TutorialDialog.{hpp,cpp}`, `src/backend/{GridLockAutomationRunner.*,TestGenerator.hpp}`.
  - **Rationale:** `src/ui/views/` flattens three independent multi-file subsystems (Disassembly/CFG/Decompiler, Source Editor, and Memory/Hardware Inspection) into one directory; `src/ui/widgets/` mixes MPI rank telemetry with IDE explorer and console chrome; `src/ui/tutorial/` holds only `TutorialDialog.{hpp,cpp}` outside `src/ui/dialogs/`; and `src/backend/` drives `ui::MainWindow` for headless UI automation rather than implementing a debugger backend.
  - **Target Layout:** Organize `src/ui/views/{editor,disassembly,memory}/` (with `ServerRackView` in `src/ui/views/mpi/` or `memory/`), split `src/ui/widgets/{mpi,console,explorer}/` (including `GdbConsoleWidget`), move `TutorialDialog.{hpp,cpp}` to `src/ui/dialogs/tutorial/`, and rename `src/backend/` to `src/automation/`. Update all module `README.md` indexes and run `graphify update . --force`.

---

## 2. Deferred `qt-cpp-review` Modernization Backlog

- [ ] **Convert stringly-typed state, theme, perspective, gutter, and view-mode vocabularies to scoped `enum class` types**:
  - **Target Paths:** `src/RankState.hpp`, `src/core/managers/ThemeManager.{hpp,cpp}`, `src/ui/mainwindow/MainWindowPerspectives.cpp`, `src/ui/views/SourceCodeTypes.hpp`, `src/ui/widgets/HpcConsoleWidget.{hpp,cpp}`, `src/ui/widgets/MpiDiagnosticsWidget.{hpp,cpp}`.
  - **Goal:** Replace repeated string comparisons (`"stopped"`, `"running"`, `"Debug"`, `"Binary"`, `"Table"`, `"List"`, `"Raw"`) with strongly typed `enum class` values and explicit serialization helpers at persistence/UI boundaries.

- [ ] **Add `const`-correct child-widget and sub-model accessor overloads**:
  - **Target Paths:** `src/ui/mainwindow/MainWindow.hpp`, `src/ui/EditorTabManager.hpp`, `src/ui/dialogs/preferences/PreferencesDialog.hpp`, `src/ui/views/DisassemblyView.hpp`, `src/ui/widgets/ProjectExplorerWidget.hpp`.
  - **Goal:** Ensure read-only queries and `const` member functions do not rely on `const_cast` or non-const widget pointers when inspecting child state.

- [ ] **Standardize timestamp generation on `QDateTime::currentDateTimeUtc()`**:
  - **Target Paths:** `src/core/hpc/gdb/GdbMiTranscriptRecorder.hpp`, `src/core/managers/SessionManager.cpp`, `src/core/plugins/PluginManifest.cpp`, `src/core/hpc/system/LocalSlurmBackend.cpp`, `src/core/hpc/memory/MemoryExporter.cpp`.
  - **Goal:** Replace remaining local-time `QDateTime::currentDateTime()` calls in logs, lockfiles, and exported artifacts with UTC ISO-8601 timestamps (`Qt::ISODateWithMs`) so multi-node cluster logs compare cleanly across timezones and DST boundaries.

- [ ] **Replace unordered `QMap` lookups with `QHash` on hot paths**:
  - **Target Paths:** `src/core/hpc/gdb/GdbRankCoordinator.{hpp,cpp}`, `src/core/hpc/dap/DapCoordinator.{hpp,cpp}`, `src/ui/views/ServerRackView.{hpp,cpp}`, `src/ui/views/RegisterView.{hpp,cpp}`, `src/ui/dialogs/graph/PointerGraphEvaluator.cpp`.
  - **Goal:** Keep `QMap` only where sorted key iteration or `lowerBound`/`upperBound` range queries (such as address-to-line tables) are required; switch pure key-lookup caches to `QHash`.

- [ ] **Apply C++23 `std::pair` / `std::clamp` / structured-binding cleanups**:
  - **Target Paths:** `src/ui/views/Disassembly*.cpp`, `src/ui/dialogs/plotter/ArrayPlot*.cpp`, `src/ui/views/SourceCodeView*.cpp`, `src/core/binary/ElfBinaryInspector.cpp`.
  - **Goal:** Replace legacy `qBound`/`qMin`/`qMax` and verbose `QPair` boilerplate with standard C++23 `std::clamp`, `std::min`/`std::max`, and structured bindings where types match directly.

- [ ] **Align getter naming conventions (`API-5`) across Core and UI headers**:
  - **Target Paths:** `src/core/managers/ConfigManager.hpp`, `src/core/hpc/IBackendCoordinator.hpp`, `src/core/Version.hpp`, `src/ui/dialogs/project/ProjectWizard.hpp`.
  - **Goal:** Standardize Qt-idiomatic getter names (dropping redundant `get*` prefixes on new or internal C++ accessors while keeping frozen C99 ABI headers under `include/gridlock/plugin_api.h` untouched).

---

## 3. Scheduled v0.11.0 Quality Gates

- [ ] **Run a comprehensive `qt-ui-design` visual, HiDPI, and contrast review pass**:
  - **Target Paths:** `src/core/managers/ThemePalettes.cpp`, `src/ui/dialogs/`, `src/ui/views/`, `src/ui/widgets/`, `docs/screenshots/`.
  - **Goal:** Audit all 8 curated dark and light themes at 1x and 2x DPI scaling for >= 4.5:1 text contrast, zero clipped headers or buttons (including `MpiDiagnosticsWidget` column headers and `VariablesDockWidget` toolbar spacing in light themes), and regenerate `docs/screenshots/` via `./scripts/capture_ui.sh --docs`.

- [ ] **Execute an extended multi-hour ASan/UBSan + TSan soak verification run**:
  - **Target Paths:** `scripts/stress_soak.sh`, `tests/stress/stress_soak.cpp`, `tests/stress/mpi_chaos_target.cpp`, `scripts/lsan_qt.supp`, `scripts/tsan_qt.supp`.
  - **Goal:** Run `./scripts/stress_soak.sh --mode all --ranks 8 --duration 3600` (and overnight soak) prior to tagging `v0.11.0`, verifying zero ASan/UBSan/TSan diagnostics, zero deadlocks, and bounded `VmHWM` peak RSS in `builddir-soak-logs/`.

- [ ] **Decompose caution-tier files sitting at `790` to `799` lines to restore headroom below the `800`-line ceiling**:
  - **Target Paths:** `src/ui/GdbConsoleWidget.cpp` (`799`), `src/ui/dialogs/preferences/PluginSettingsPage.cpp` (`799`), `src/core/plugins/PluginInstaller.cpp` (`799`), `src/ui/mainwindow/MainWindowPlugins.cpp` (`797`), `src/core/plugins/PluginHostBridge.cpp` (`797`), `tests/ui/test_ui_aux.cpp` (`799`), `tests/hpc/test_mi_parser.cpp` (`798`).
  - **Goal:** Extract focused helper units where natural so future `v0.11.0` feature work does not collide with the `800`-line file cap.

---

## 4. qt-ui-design UX & WCAG 2.2 Accessibility Audit (v0.11.0)

**Target Profile & Evidence:** Linux Desktop (`Qt 6.11` Widgets + `Qt-Advanced-Stylesheets`, `1600x960` workstation + native dialogs), 8 curated dark/light themes (`ThemeManager` / `ThemePalettes`), `11` live renders in `docs/screenshots/`, and static scan of `84` `src/ui/**/*.cpp` files.

### 4.1 Critical Findings (`4` Completed | `0` Open)

- [x] **Light-theme inline variable ghost contrast (`< 4.5:1` WCAG AA)**:
  - **Target Paths:** `src/ui/views/SourceCodeViewInteraction.cpp`, `src/ui/views/SourceCodeView.cpp`, `src/ui/views/SourceCodeView.hpp`.
  - **Evidence:** `docs/screenshots/theme_daylight_light.png`, `docs/screenshots/theme_catppuccin_latte.png`.
  - **Remediation:** Added `SourceCodeView::inlineGhostTextColor()` backed by `ThemeManager::paletteForTheme()` (`#4b5563` on light canvases, `#8b949e` on dark canvases, `>= 4.5:1` WCAG AA contrast) and viewport repaint on `reloadStyle()`.

- [x] **`MpiDiagnosticsWidget` invisible rows 1-3 & clipped headers in Light Themes**:
  - **Target Paths:** `src/ui/widgets/MpiDiagnosticsWidget.cpp`, `src/core/managers/ThemePalettes.cpp`, `src/core/managers/ThemeManager.cpp`.
  - **Evidence:** `docs/screenshots/theme_daylight_light.png`, `docs/screenshots/theme_catppuccin_latte.png`.
  - **Remediation:** Separated `QHeaderView` from `QHeaderView::section` in `getHighContrastLightQssOverlay()` so hidden vertical headers are no longer clamped to `max-height: 24px` (fixing row 1-3 paint clipping across all light themes), added explicit light `QTableView::item` padding/color, recomputed per-cell colors in `MpiDiagnosticsWidget::reloadStyle()`, and sized `PEER / TARGET` and `COMMUNICATOR` columns from `QFontMetrics` + padding.

- [x] **`ArrayPlotDialog` Row 3 horizontal control clipping at `1040x600`**:
  - **Target Paths:** `src/ui/dialogs/plotter/ArrayPlotDialog.hpp`, `src/ui/dialogs/plotter/ArrayPlotDialog.cpp`, `src/ui/dialogs/plotter/ArrayPlotExport.cpp`.
  - **Evidence:** `docs/screenshots/v087_array_plotter_1d_2d.png`.
  - **Remediation:** Grouped secondary/export actions (`Clear History`, `Undo Clear`, `Export CSV...`, `Save PNG...`, `Open in gnuplot`) into a compact `Actions / Export` menu button (`arrayPlotActionsExportBtn`) while retaining hidden legacy buttons for test compatibility, sized Row 3 buttons with `QSizePolicy::Minimum` and `fontMetrics()`, and tightened the hover readout width.

- [x] **`VariablesDockWidget` `Scope:` combo box blank/unreadable selected text**:
  - **Target Paths:** `src/ui/docks/VariablesDockWidget.hpp`, `src/ui/docks/VariablesDockWidget.cpp`, `src/ui/mainwindow/MainWindowPerspectives.cpp`.
  - **Evidence:** `docs/screenshots/workspace_overview.png`, `docs/screenshots/theme_daylight_light.png`, `docs/screenshots/theme_catppuccin_latte.png`.
  - **Remediation:** Retained the default `Rank 0 (Master)` item whenever `onProcessCountChanged()` receives `count <= 0`, added `VariablesDockWidget::reloadStyle()` wired to `ThemeManager::themeModeChanged` and `propagateThemeToAllWidgets()`, and applied explicit theme palette colors and `AdjustToContents` sizing.

### 4.2 Warning Findings (`6` Open)

- [ ] **`PROJECT / SYMBOL` dock title truncation in Light Themes**:
  - **Target Paths:** `src/ui/mainwindow/MainWindowDocks.cpp`, `src/ui/widgets/ProjectExplorerWidget.cpp`.
  - **Evidence:** `docs/screenshots/theme_daylight_light.png`, `docs/screenshots/theme_catppuccin_latte.png`.
  - **Remediation:** Tighten dock title-bar spacing or use a concise `PROJECT` label / `fontMetrics()` minimum width.

- [ ] **Hardcoded pixel font sizes (`136` `font-size: *px` vs `7` `pt`) & `797` raw `#hex` literals across `src/ui/`**:
  - **Target Paths:** `src/ui/**/*.cpp`, `src/core/managers/ThemePalettes.cpp`.
  - **Remediation:** Migrate inline QSS font sizes to `pt` for OS font-scale accessibility and route widget colors through `ThemeManager::paletteForTheme()`.

- [ ] **CFG minimap overlap on bottom-right basic block in `DisassemblyView`**:
  - **Target Paths:** `src/ui/views/DisassemblyAnalysis.cpp`, `src/ui/views/DisassemblyView.cpp`.
  - **Evidence:** `docs/screenshots/cfg_decompiler_split.png`.
  - **Remediation:** Add bottom-right scene padding equal to the minimap footprint (or a collapsible minimap toggle).

- [ ] **`CommandPaletteDialog` `Symbols` tab descender clipping**:
  - **Target Paths:** `src/ui/dialogs/search/CommandPaletteDialog.cpp`.
  - **Evidence:** `docs/screenshots/v088_search_everywhere.png`.
  - **Remediation:** Derive scope-tab height from `fontMetrics().height() + 10` instead of a fixed pixel height.

- [ ] **`PreferencesDialog` scroll boundary lacks visual separation above `OK / Cancel / Apply` footer**:
  - **Target Paths:** `src/ui/dialogs/preferences/PreferencesDialog.cpp`.
  - **Evidence:** `docs/screenshots/preferences_slurm_autodetect.png`.
  - **Remediation:** Add a `1 px` `border-top` on the footer button box and clean vertical viewport margins.

- [ ] **Keyboard focus traversal gaps (`7` `Qt::NoFocus` usages across `src/ui/`)**:
  - **Target Paths:** `src/ui/**/*.cpp`.
  - **Remediation:** Audit `Qt::NoFocus` usages so interactive controls remain keyboard-accessible with visible `:focus` rings.

### 4.3 Opportunity Findings (`3` Open)

- [ ] **Progressive disclosure (Hick's Law) in `ArrayPlotDialog` and `PointerGraphDialog`**:
  - **Target Paths:** `src/ui/dialogs/plotter/ArrayPlotDialog.cpp`, `src/ui/dialogs/graph/PointerGraphDialog.cpp`.
  - **Remediation:** Move infrequent export/layout actions into overflow menus.

- [ ] **Reduced-motion preference (`appearance/reduced_motion`)**:
  - **Target Paths:** `src/ui/dialogs/preferences/AppearanceSettingsPage.cpp`, `src/core/managers/ConfigManager.cpp`.
  - **Remediation:** Add a toggle in `Preferences -> Appearance` to gate smooth-scrolling or fade transitions.

- [ ] **Localization & text expansion readiness**:
  - **Target Paths:** `src/ui/**/*.cpp`.
  - **Remediation:** Replace `12` `setFixedWidth()` calls on labeled buttons with `setMinimumWidth()` + `sizeHint()` and wrap user-visible `QStringLiteral` labels in `tr()`.

### 4.4 Desktop Accessibility & UX Checklist (`qt-ui-design` §5)

- [x] **Motion:** No excessive (`> 400 ms`) animations; reduced-motion toggle tracked as an Opportunity item above.
- [ ] **Typography:** `136` hardcoded `px` font rules bypass OS Large Font scaling; some secondary badges use `10px`.
- [ ] **Keyboard:** Mostly strong (shortcuts, Search Everywhere, Esc closes modals/popovers), but `7` `Qt::NoFocus` controls and missing `:focus` rings remain.
- [ ] **Colour:** Critical light-theme inline ghost and `MpiDiagnosticsWidget` contrast/clipping findings are resolved; `797` raw `#hex` literals remain outside `ThemePalettes.cpp`.
- [ ] **Localisation:** `ArrayPlotDialog` Row 3 clipping is resolved; `12` `setFixedWidth()` calls remain to be audited for 30-40% translation expansion.
- [x] **AI features:** N/A (GridLock has no in-app generative AI UI).
