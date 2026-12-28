# Workstation Preferences (`src/ui/dialogs/preferences/`)

Modular `PreferencesDialog` shell with a hierarchical `QTreeWidget` category tree paired with per-category settings pages and shared form/chrome helpers.

## Contents

- `PreferencesDialog.hpp`, `PreferencesDialog.cpp`, `PreferencesDialogChrome.cpp`:
  - Dialog coordinator owning the hierarchical `QTreeWidget` category tree, vertical `QScrollArea` page wrappers, `Open Config File...` button, `preferencesChanged` signaling, and `ThemeManager` QSS/palette/icon chrome.
- `PreferencesFormHelpers.hpp`:
  - Shared form row builders, file/directory browse rows, section headers, and monospace font discovery helpers.
- `AppearanceSettingsPage.hpp`, `AppearanceSettingsPage.cpp`:
  - Theme preset selector, live import/rollback preview, global UI font sizing, editor font family/size controls, and UI chrome layout controls.
- `ToolbarSettingsPage.hpp`, `ToolbarSettingsPage.cpp`:
  - KDE-style dual-pane `#MainToolbar` layout customization page (`Appearance -> Toolbar`) with spacer/separator insertion and reset-to-defaults.
- `DocksPanelsSettingsPage.hpp`, `DocksPanelsSettingsPage.cpp`:
  - Multi-column Docks & Panels visibility and layout configuration page.
- `DebuggerSettingsPage.hpp`, `DebuggerSettingsPage.cpp`:
  - GDB/LLDB binary paths, backend engine mode, MPI launcher defaults, and MI console logging.
- `EditingBehaviorPages.hpp`, `EditingBehaviorPages.cpp`:
  - `EditingSettingsPage` (tab width, rainbow brackets, show whitespace, `[treesitter]` syntax highlighting toggles, large-file thresholds) and `BehaviorSettingsPage`.
- `HpcSettingsPages.hpp`, `HpcSettingsPages.cpp`, `SlurmBatchParser.cpp`:
  - `HpcSettingsPage`, `HpcIntegrationSettingsPage`, and bidirectional `#SBATCH` batch script parser/generator.
- `KeybindingsSettingsPage.hpp`, `KeybindingsSettingsPage.cpp`, `KeybindingsSettingsPageWhatKey.cpp`, `KeyCaptureDialog.hpp`, `KeyCaptureDialog.cpp`, `ShortcutItemDelegate.cpp`:
  - Categorized searchable `QTreeWidget` shortcuts page with interactive `What-Key` (`Find by Key...`) lookup, modal `KeyCaptureDialog` single-key/chord capture with live conflict resolution (`Replace Conflicting` / `Keep Both`), per-action/category/all resets, and staged `ShortcutManager` persistence.
- `KeyBindingTreeModel.hpp`, `KeyBindingTreeModel.cpp`, `KeySequenceRecorder.hpp`, `KeySequenceRecorder.cpp`, `AddKeyBindingDialog.hpp`, `AddKeyBindingDialog.cpp`, `KeyBindingPreferencesPage.hpp`, `KeyBindingPreferencesPage.cpp`, `KeyBindingPreferencesBehaviorTab.cpp`:
  - Nested `Keybindings -> Which-Key` hierarchical keybinding editor backed by `KeyBindingManager` / `KeyBindingTrie`: 5-column drag-and-drop `QTreeView` model with cycle/conflict checks, arbitrary-depth `KeySequenceRecorder` (supporting modifier-only leaders on release while pausing `ShortcutManager` and `KeySequenceDispatcher`), `AddKeyBindingDialog` with inherited prefix preview, searchable built-in + plugin commands, `Editor Emacs` notes, and 5 ambiguous-prefix policies, plus `Behavior & Defaults` tab exposing all 15 Which-Key settings synced bidirectionally with `whatKeyDelaySpin`.
- `PreferencesGitPage.hpp`, `PreferencesGitPage.cpp`:
  - VCS preferences and safe `.git/info/exclude` pattern editor.
- `PreferencesRefactorPage.hpp`, `PreferencesRefactorPage.cpp`:
  - Refactoring preferences (`RefactorPreferences` preview/confirmation toggles) and UI page.
- `PluginSettingsPage.hpp`, `PluginSettingsPage.cpp`:
  - Two-tab `Preferences -> Plugins` page (`Installed`, multi-forge `Install from Git`, and `plugins.toml` sync).
- `SnippetSettingsPage.hpp`, `SnippetSettingsPage.cpp`, `SnippetSettingsImportTab.cpp`, `SnippetSettingsImportActions.cpp`:
  - Two-tab `Preferences -> Snippets` page managing global/workspace/pack `snippets.toml` entries, duplicate triggers, and multi-forge snippet pack imports.
- `TerminalDocsetsPages.hpp`, `TerminalDocsetsPages.cpp`:
  - `DocsetSettingsPage` (Dash/Zeal docset registry) and `TerminalSettingsPage` (shell, scrollback, colors).

## Expected Behavior & Invariants

- **Hierarchical Category Tree (`Appearance -> Toolbar`, `Keybindings -> Which-Key`)**:
  - Top-level categories expand by default in `#preferencesCategoryTree`, switching `QStackedWidget` pages cleanly via `Qt::UserRole`.
- **Selector & Persistence Parity**:
  - Preserves stable `QWidget::objectName()` strings, `QScrollArea` wrappers, `preferencesChanged` signals, and `ConfigManager`/`ShortcutManager`/`ThemeManager` round-trips.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:config_tests //:test_plugin_settings_page //:test_theme_importer_and_prefs_rollback //:test_appearance_and_terminal_theme //:test_light_themes_and_importer --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(config_tests|test_plugin_settings_page|test_theme_importer_and_prefs_rollback|test_appearance_and_terminal_theme|test_light_themes_and_importer)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir config_tests test_plugin_settings_page test_theme_importer_and_prefs_rollback test_appearance_and_terminal_theme test_light_themes_and_importer --print-errorlogs`
