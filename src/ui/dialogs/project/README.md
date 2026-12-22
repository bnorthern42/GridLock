# Project Setup Dialogs (`src/ui/dialogs/project/`)

Modal dialogs managing HPC/MPI project creation, workspace imports, target binary settings, and build metadata.

## Contents

- `ProjectWizard.hpp`, `ProjectWizard.cpp`, `ProjectWizardMpi.cpp`:
  - Single-screen split-pane `New Project` dialog (`Ctrl+Shift+N` / `File -> New Project...`) backed by `ProjectScaffolder` and `detectHostToolchain()`.
  - Left template rail (`MPI C++23`, `MPI C17`, `MPI + OpenMP Hybrid`, `Fortran MPI`, `Import Existing Source Tree`, `Existing Binary / Slurm Target`) paired with live `<BaseLocation>/<ProjectName>` synthesis, build-system selection (`CMake`, `Meson`, `Makefile`, `Single-File`), collapsible MPI topology/binding drawer, generated-file preview, and real-time inline validation.
- `ProjectSettingsDialog.hpp`, `ProjectSettingsDialog.cpp`:
  - Configures executable binary path, runtime arguments, MPI rank count, working directory, and `KEY=VALUE` environment variables persisted to `.gridlock/settings.toml`.
- `LaunchConfigDialog.hpp`, `LaunchConfigDialog.cpp`:
  - Split-pane Run/Debug configuration editor (`LaunchConfigManager`) supporting multiple named profiles, Add/Duplicate/Remove, build profile selection, and environment variable editing.
- `EnvVarsEditorWidget.hpp`, `EnvVarsEditorWidget.cpp`:
  - Reusable `KEY=VALUE` environment variable table supporting Add, Remove, and multi-line paste validation.
- `AboutDialog.hpp`, `AboutDialog.cpp`:
  - Displays runtime/compile-time Qt and C++ toolchain metadata, windowing platform, and one-click `Copy System Info`.
- `UiShowcaseDialog.hpp`, `UiShowcaseDialog.cpp`:
  - Hidden UI Control Showcase (`--ui-showcase` / Command Palette `Tools: UI Control Showcase`) rendering checkboxes, radio buttons, buttons, inputs, tabs, and group boxes side-by-side with a live theme switcher.
- `ProjectDialogStyle.hpp`:
  - Shared `ThemeManager`-routed QSS helper for compact project dialogs.

## Invariants

- All styling routes through `ThemeManager::activePalette()` using `pt` typography units with zero hardcoded `#hex` or `px` font rules.
- `ProjectWizard` performs zero side-effect writes until accepted, delegating disk and `.gridlock/` TOML creation once to `ProjectScaffolder::scaffoldProject()`.
- Every C++ source and header file remains strictly `< 800` lines.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:project_scaffolder_tests //:ui_helpers_and_dialogs_tests --test_output=errors` (`launch_config_tests` and `build_profiles_tests` are registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(project_scaffolder_tests|ui_helpers_and_dialogs_tests|launch_config_tests|build_profiles_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir project_scaffolder_tests ui_helpers_and_dialogs_tests launch_config_tests build_profiles_tests --print-errorlogs`
