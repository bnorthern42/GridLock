# Workstation Preferences (`src/ui/dialogs/preferences/`)

Modular `PreferencesDialog` shell with a hierarchical `QTreeWidget` category tree paired with per-category settings pages and shared form/chrome helpers.

## Contents

- `PreferencesDialog.hpp` (`96`), `PreferencesDialog.cpp` (`383`), `PreferencesDialogChrome.cpp` (`227`):
  - Dialog coordinator owning the hierarchical `QTreeWidget` category selector (`Appearance -> Toolbar` expanded by default), vertical `QScrollArea` page wrappers, `Search Everywhere Popup Size` selector inside `Appearance`, `preferencesChanged` signaling, and `ThemeManager` QSS/palette/icon chrome.
- `ToolbarSettingsPage.hpp` (`57`), `ToolbarSettingsPage.cpp` (`234`):
  - Dedicated `Appearance -> Toolbar` settings page (`#preferencesToolbarPage`) managing the main toolbar visible/available item lists, staging buffer (`m_stagedToolbarIds`), move-up/move-down/separator controls, reset-to-defaults, and theme chrome updates.
- `PreferencesFormHelpers.hpp` (`126`):
  - Shared form row builders, file/directory browse rows, section headers, and monospace font discovery helpers.
- `AppearanceSettingsPage.hpp` (`54`), `AppearanceSettingsPage.cpp` (`227`):
  - Theme preset selector, global UI font sizing, editor font family/size controls, and general UI chrome layout controls.
- `DebuggerSettingsPage.hpp` (`46`), `DebuggerSettingsPage.cpp` (`139`):
  - GDB/LLDB binary paths, backend engine mode, MPI launcher defaults, and MI console logging.
- `EditingBehaviorPages.hpp` (`72`), `EditingBehaviorPages.cpp` (`206`):
  - `EditingSettingsPage` (tab width, rainbow brackets, large-file thresholds) and `BehaviorSettingsPage`.
- `HpcSettingsPages.hpp` (`104`), `HpcSettingsPages.cpp` (`340`), `SlurmBatchParser.cpp` (`241`):
  - `HpcSettingsPage`, `HpcIntegrationSettingsPage`, and bidirectional `#SBATCH` batch script parser/generator.
- `KeybindingsSettingsPage.hpp` (`108`), `KeybindingsSettingsPage.cpp` (`201`), `ShortcutItemDelegate.cpp` (`201`):
  - Shortcut table, opaque centered `KeySequenceRecorderWidget` (`QFrame` + `QLabel` + clear button), and `ShortcutManager` binding persistence.
- `TerminalDocsetsPages.hpp` (`63`), `TerminalDocsetsPages.cpp` (`203`):
  - `DocsetSettingsPage` (Dash/Zeal docset registry) and `TerminalSettingsPage` (shell, scrollback, colors).
- `SnippetSettingsPage.hpp`, `SnippetSettingsPage.cpp`, `SnippetSettingsImportTab.cpp`, `SnippetSettingsImportActions.cpp`:
  - `SnippetSettingsPage` snippet editor, multi-forge pack import UI and fetch lifecycle (`SnippetSettingsImportTab.cpp`), plus discovered pack inspection, metadata editing, batch install/merge, and installed pack management (`SnippetSettingsImportActions.cpp`).

## Expected Behavior & Invariants

- **Translation Unit Headroom (`< 950` Lines)**:
  - Keep every file well below `< 950` lines by placing separate settings categories in dedicated page files.
- **Hierarchical Category Tree (`Appearance -> Toolbar`)**:
  - Top-level categories expand by default in `#preferencesCategoryTree` (`headerHidden = true`, `indentation = 14`), and selecting either a top-level category or nested child item (`Toolbar`) switches `QStackedWidget` directly via `Qt::UserRole`.
- **Opaque Key Sequence Recorder**:
  - `KeySequenceRecorderWidget` paints an opaque vertically centered recorder widget without badge bleed-through (`tests/ui/test_ui_viz_and_ux.cpp`).
- **Selector & Persistence Parity**:
  - Preserve existing `QWidget::objectName()` strings, `QScrollArea` wrappers, page ordering, `preferencesChanged` signals, and `ConfigManager`/`ShortcutManager`/`ThemeManager` round-trips.

## Maintainer & Agent Notes

- Never consolidate separate pages back into `PreferencesDialog.cpp`; register new pages through the sidebar stack and update `meson.build` (`src_files`, `moc_headers`, `ui_test_src`, `ui_test_moc_headers`).
- Reuse `PreferencesFormHelpers.hpp` helpers instead of duplicating path-browse or spinbox boilerplate across pages.
- Verify Light/Dark theme chrome and `KeySequenceRecorderWidget` offscreen geometry via `GRIDLOCK_VERIFY_KEYBINDS_RECORDER_PNG` when modifying delegates.
- Update this `README.md` whenever adding, moving, or splitting settings page files.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:config_tests //:test_theme_importer_and_prefs_rollback //:test_appearance_and_terminal_theme //:test_light_themes_and_importer --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(config_tests|test_theme_importer_and_prefs_rollback|test_appearance_and_terminal_theme|test_light_themes_and_importer)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir config_tests test_theme_importer_and_prefs_rollback test_appearance_and_terminal_theme test_light_themes_and_importer --print-errorlogs`
