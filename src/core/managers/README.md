# Core Managers (`src/core/managers/`)

Application-wide persistence (`config.toml` `schema_version = 1`, XDG `state.toml` and caches, `.gridlock/` workspace TOML), live config autoreloading, launch configurations, breakpoints, theming, keyboard chord routing, offline documentation, and session state.

## Contents

### Configuration, XDG State & Live Autoreload
- `ConfigManager.hpp`, `ConfigManager.cpp`, `ConfigTomlState.hpp`:
  - Singleton facade, Pimpl `ConfigTomlState` (isolating `<toml++/toml.h>`), and typed settings PODs (`DebuggerSettings`, `HpcSettings`, `SshSettings`, `SlurmSettings`, `TerminalSettings`, `ProjectSettings`, `BreakpointConfig`).
- `ConfigManagerToml.cpp`, `ConfigManagerTomlAccessors.cpp`, `ConfigManagerTomlTools.cpp`:
  - Global `config.toml` `schema_version = 1` bootstrap, atomic persistence, template generation, and staged hot-reload (`ConfigManagerToml.cpp`); global debugger/syntax-color/toolchain/`[ui]`/`[toolbar]`/`[terminal]` accessors (`ConfigManagerTomlAccessors.cpp`); and plugin trust (`trusted_workspaces`, `[plugins.trusted_workspace_binaries]`), EventPoints, theme swatch overrides, Caliper, and inlay hints (`ConfigManagerTomlTools.cpp`).
- `ConfigManagerState.cpp`:
  - XDG `stateDirectory()` / `cacheDirectory()` path resolution (`state.toml`, `gdb_history`, pruned `acss/`, `terminal_themes/`, `plugin_cache`, `clangd_xdg/`) with isolated test-override support.
- `ConfigManagerWorkspace.cpp`, `ConfigManagerPreferences.cpp`:
  - Per-workspace `.gridlock/workspace.toml` and `.gridlock/settings.toml` persistence (`ProjectSettings`, target-scoped `programArgs`, breakpoints) plus editor, appearance, VCS, recent-session, shortcut, and change-listener preferences.
- `LayoutProfile.hpp`, `ConfigManagerLayoutProfiles.cpp`:
  - Persisted workstation layout profile schemas (`LayoutProfile`) and switching/serialization helpers.
- `TreeSitterConfig.hpp`, `ConfigManagerTreeSitter.cpp`:
  - Schema and effective-policy resolution (`TreeSitterHighlightMode`, `TreeSitterLanguageConfig`, `TreeSitterConfig`) for `[treesitter]` and per-language `[treesitter.languages.<id>]` overrides.
- `ConfigAutoReloader.hpp`, `ConfigAutoReloader.cpp`:
  - Debounced `QFileSystemWatcher` monitor watching global `config.toml` and workspace `.gridlock/*.toml` for safe atomic-save re-watch and autoreload with self-write loop suppression.

### Launch Configurations, Breakpoints & Sessions
- `LaunchConfigManager.hpp`, `LaunchConfigManager.cpp`:
  - Per-workspace named Run/Debug `[[launch_config]]` persistence (`LaunchConfiguration`, `providerId`, `provider_options`, `before_launch`, `parallel`) in `.gridlock/settings.toml` with active-config synchronization and legacy migration.
- `LaunchConfigParallel.hpp`, `LaunchConfigParallel.cpp`:
  - Parallel runtime configuration schema (`ParallelRuntimeMode`, `ParallelRuntimeConfig`), trust-gated MPI argv and OpenMP/Pthreads environment synthesis, Hybrid oversubscription hints, and deterministic flat TOML serialization helpers.
- `LaunchConfigTemplates.hpp`, `LaunchConfigTemplates.cpp`:
  - Dynamic Run/Debug configuration template catalog populated from `BuildSystemRegistry` (including ABI v2.2 plugin providers) plus workspace provider detection helpers.
- `BreakpointManager.hpp`, `BreakpointManager.cpp`:
  - Centralized symbolic function breakpoint management (`BreakInsertFlag`, `TraceTelemetryRecord`), MI formatting, persistence, and multi-rank synchronization.
- `SessionManager.hpp`, `SessionManager.cpp`:
  - TOML debugging session serializer (`SessionBreakpoint`, `SessionState`) and MRU history tracker.

### Theming, Shortcuts & Offline Documentation
- `ThemeManager.hpp`, `ThemeManager.cpp`, `ThemePalettes.hpp`, `ThemePalettes.cpp`:
  - Runtime QSS compilation, pruned XDG disk caching, WCAG 2.1 AA palette normalization (`ThemePolarity`), UI typography scaling, and curated dark/light workstation palette catalog.
- `ThemeImporter.hpp`, `ThemeImporter.cpp`, `ThemeImporterParsers.cpp`:
  - Static importer (`ThemeSourceFormat`, `ImportedSyntaxColors`) for Base16 YAML, Vim (`.vim`), and Emacs (`*-theme.el`) color schemes with contrast finalization and TOML persistence.
- `ShortcutManager.hpp`, `ShortcutManager.cpp`:
  - Multi-stroke keyboard chord state machine (`HostHooks`) and safe `QPointer<QAction>` shortcut dispatcher.
- `DocsetManager.hpp`, `DocsetManager.cpp`, `DocsetManagerIndex.cpp`:
  - Offline SQLite Dash/Zeal docset indexer (`DocsetThemePalette`), built-in MPI-3.1 / System V AMD64 ABI / GDB-MI / x86_64 HTML manuals, and asynchronous symbol search.

## Architecture

Arrows below show configuration storage boundaries and live propagation from `ConfigManager` to managers and UI subsystems.

```mermaid
flowchart LR
  Global["config.toml (XDG Config)"] --> CM["ConfigManager (ConfigTomlState)"]
  State["state.toml & Caches (XDG State/Cache)"] --> CM
  WS[".gridlock/ workspace.toml & settings.toml"] --> CM
  Auto["ConfigAutoReloader"] --> CM
  CM --> Launch["LaunchConfigManager & BreakpointManager & SessionManager"]
  CM --> Theme["ThemeManager & ThemePalettes & ThemeImporter"]
  CM --> Misc["ShortcutManager & DocsetManager"]
```

## Expected Behavior & Invariants

- **Test Config Isolation**:
  - `ConfigManager` honors `GRIDLOCK_TEST_CONFIG_DIR` and `XDG_*` overrides across config, state, and cache directories so tests never touch `~/.config/gridlock/`.
- **Safe `QAction` Pointers**:
  - `ShortcutManager` tracks live menu actions via `QPointer<QAction>` and validates callbacks on window destruction.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:config_tests //:test_config_autoreload //:test_config_profiles //:test_layout_profiles //:launch_config_tests //:docset_tests //:test_theme_importer_and_prefs_rollback //:test_light_themes_and_importer --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(config_tests|test_config_autoreload|docset_tests|test_theme_importer_and_prefs_rollback|test_light_themes_and_importer)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir config_tests test_config_autoreload docset_tests test_theme_importer_and_prefs_rollback test_light_themes_and_importer --print-errorlogs`
