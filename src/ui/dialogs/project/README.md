# Project & Build Setup Dialogs (`src/ui/dialogs/project/`)

Modal dialogs managing HPC/MPI project creation, workspace imports, Make/Autotools and Rust/Odin/Zig build management, target binary settings, named launch configurations, and workstation build metadata.

## Contents

- `ProjectWizard.hpp`, `ProjectWizard.cpp`, `ProjectWizardIcons.hpp`, `ProjectWizardIcons.cpp`, `ProjectWizardRunEnvWidget.hpp`, `ProjectWizardRunEnvWidget.cpp`, `ProjectWizardTemplates.cpp`, `ProjectWizardState.cpp`, `ProjectWizardMpi.cpp`:
  - Decluttered 3-step `New Project` dialog (`Ctrl+Shift+N` / `File -> New Project...`) backed by `ProjectScaffolder`, featuring a searchable categorized template rail with theme-aware icons (`ProjectWizardIcons.cpp`), Step 2 language/standard/parallel-model/build-system selection, Step 3 core fields with live resolved-path preview, contextual `Run Environment` configuration (`ProjectWizardRunEnvWidget`: Local Host, Docker, Podman, LXD/LXC, QEMU VM), inline validation, a collapsed-by-default `Advanced Options` drawer (starter overlays, MPI launcher/topology in `ProjectWizardMpi.cpp`, and generated-files preview), and a sticky footer.
- `ProjectSettingsDialog.hpp`, `ProjectSettingsDialog.cpp`:
  - Configures active executable binary path (including `target/debug` and `zig-out/bin` discovery), runtime arguments, MPI rank count, working directory, and `KEY=VALUE` environment variables persisted to `.gridlock/settings.toml`.
- `OpenProjectWindowDialog.hpp`, `OpenProjectWindowDialog.cpp`:
  - Themed confirmation dialog offering `This Window`, `New Window`, and `Cancel` with a `Do not ask again` checkbox backed by `workspace.open_project_mode`.
- `LaunchConfigDialog.hpp`, `LaunchConfigDialog.cpp`, `LaunchConfigDialogActions.cpp`:
  - Unified Run / Debug Configurations hub (`LaunchConfigManager` + `BuildSystemRegistry`) supporting dynamic `+ Template` creation, grouped/filterable profiles, embedded per-provider settings panels, collapsible HPC instrumentation, Before Launch pipeline steps, and Run/Debug/Build Only footer actions.
- `RunConfigParallelSections.hpp`, `RunConfigParallelSections.cpp`:
  - Contextual `MPI Execution Settings`, `OpenMP Runtime Settings`, `Threading / Pthreads Settings`, and live `Command & Runtime Env Preview` panels embedded in `LaunchConfigDialog`.
- `NativeProviderSettingsWidget.hpp`, `NativeProviderSettingsWidget.cpp`:
  - Embeddable build settings widget for CMake, Meson, Ninja, Bazel, Xmake, Spack, Fortran (FPM), Single-File MPI, Custom Build Script, plugin providers, and Attach / Remote configurations.
- `ToolchainProviderSettingsWidget.hpp`, `ToolchainProviderSettingsWidget.cpp`, `ToolchainProviderSettingsActions.cpp`:
  - Embeddable Rust/Cargo, Odin, and Zig build settings panel: mode badge, static manifest inspection (`Cargo.toml`, `ols.json`, `build.zig.zon`), zero-click ACE protection before trust verification, settings sync, and trust-gated build actions.
- `MakeAutotoolsProviderSettingsWidget.hpp`, `MakeAutotoolsProviderSettingsWidget.cpp`:
  - Embeddable GNU Make and GNU Autotools settings panel: VPATH/in-tree layout, static and introspected Make targets, `./configure` option runner, `config.status --config` viewer, and `bear`/`compiledb` compile-commands generation.
- `BeforeLaunchStepsWidget.hpp`, `BeforeLaunchStepsWidget.cpp`:
  - Ordered Before Launch step editor (`+`, `-`, `Edit`, `Up`, `Down`) persisted under `[[launch_config.before_launch]]`, including container build, LXD binary push, and remote deploy steps.
- `ExecutionTargetSettingsWidget.hpp`, `ContainerTargetSettingsWidget.{hpp,cpp}`, `LxdLxcTargetSettingsWidget.{hpp,cpp}`, `RemoteTargetSettingsWidget.{hpp,cpp}`:
  - Contextual `Run On:` execution target forms embedded in `LaunchConfigDialog` for Docker/Podman containers, LXD/LXC system containers, and Remote SSH/`gdbserver` hosts.
- `WorkspaceTrustBannerWidget.hpp`, `WorkspaceTrustBannerWidget.cpp`:
  - Shared untrusted-workspace warning banner reused across all embedded provider sections in `LaunchConfigDialog`.
- `EnvVarsEditorWidget.hpp`, `EnvVarsEditorWidget.cpp`:
  - Reusable `KEY=VALUE` environment variable table supporting Add, Remove, and multi-line paste validation.
- `AboutDialog.hpp`, `AboutDialog.cpp`:
  - Displays runtime/compile-time Qt and C++ toolchain metadata, windowing platform, and one-click `Copy System Info`.
- `UiShowcaseDialog.hpp`, `UiShowcaseDialog.cpp`:
  - Hidden UI Control Showcase (`--ui-showcase`) rendering controls side-by-side with a live theme switcher for HiDPI/theme verification.
- `ProjectDialogStyle.hpp`:
  - Shared `ThemeManager`-routed QSS helper for compact project dialogs.

## Invariants

- All styling routes through `ThemeManager::activePalette()` using `pt` typography units with zero hardcoded `#hex` or `px` font rules.
- `ProjectWizard` performs zero side-effect writes until accepted, delegating disk and `.gridlock/` TOML creation once to `ProjectScaffolder::scaffoldProject()`.
- `LaunchConfigDialog` and its embedded `ToolchainProviderSettingsWidget` and `MakeAutotoolsProviderSettingsWidget` panels never execute workspace-configured binaries or build tools before workspace trust is verified.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:project_scaffolder_tests //:rust_odin_zig_dialog_security_tests //:ui_helpers_and_dialogs_tests //:launch_config_tests //:build_profiles_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(project_scaffolder_tests|rust_odin_zig_dialog_security_tests|ui_helpers_and_dialogs_tests|launch_config_tests|build_profiles_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir project_scaffolder_tests rust_odin_zig_dialog_security_tests ui_helpers_and_dialogs_tests launch_config_tests build_profiles_tests --print-errorlogs`
