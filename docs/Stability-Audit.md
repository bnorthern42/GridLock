# GridLock Stability & Modernization Audit (v0.11.0)

**Scope:** Active architecture, C++23/Qt6 modernization, and release quality-gate checklist for GridLock **`v0.11.0`** on `master`.
**Archived Baseline:** All `v0.10.0` stability, security, protocol, lifecycle, and UI hardening items (`62 Completed | 1 Deferred`) are archived in [`docs/audits/Stability-Audit-v0.10.0.md`](audits/Stability-Audit-v0.10.0.md).
**Reconciliation Status (v0.11.0 Kickoff):** **0 Completed (`[x]`) | 10 Open (`[ ]`)** across Section 1 (`1` open), Section 2 (`6` open), and Section 3 (`3` open). All C/C++ source and header files under `src/`, `include/`, and `tests/` remain strictly under the `800`-line `agent.md` ceiling (`0` files `>= 800` lines).

---

## Executive Summary

| Section | Focus Area | Completed (`[x]`) | Open (`[ ]`) | Priority |
| :--- | :--- | :---: | :---: | :---: |
| **1. Directory & Module Layout** | Deferred `v0.10.0` `src/ui/` & `src/backend/` domain partitioning | 0 | 1 | Medium |
| **2. C++23 & Qt6 Modernization** | Deferred `qt-cpp-review` type-safety, container, and API naming cleanups | 0 | 6 | Low-Medium |
| **3. v0.11.0 Release Quality Gates** | Visual/DPI/contrast review, extended ASan/TSan soak, and file-size headroom | 0 | 3 | High |
| **Total** | **v0.11.0 Audit Plan** | **0** | **10** | |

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
  - **Target Paths:** `src/core/hpc/gdb/GdbMiTranscriptRecorder.hpp`, `src/core/managers/SessionManager.cpp`, `src/core/plugins/PluginManifest.cpp`, `src/core/hpc/system/LocalSlurmBackend.cpp`, `src/ui/views/MemoryExporter.cpp`.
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
