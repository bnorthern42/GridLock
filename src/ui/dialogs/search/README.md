# Search Everywhere & Command Palette (`src/ui/dialogs/search/`)

Multi-scope global Search Everywhere and fuzzy command palette overlay triggered via Double-Shift, `Ctrl+P`, or `Ctrl+Shift+P`.

## Contents

- `CommandPaletteDialog.hpp`:
  - Defines `PaletteItem` metadata (`File`, `Symbol`, `Text`, `Action`, `Rank`, `Theme`).
  - Declares `CommandPaletteDialog` entry points (`openWithScope`, `openWithPrefix`, `populateFromMainWindow`).
  - Exposes scope tabs (`All | Files | Symbols | Text | Actions | Ranks`), recent items state, and preview widget hooks.
- `CommandPaletteDialog.cpp`:
  - Constructs the Search Everywhere overlay UI (top-bar scope tabs, match counter, size preset cycler, `Preview` toggle, `ESC` keycap close pill, inline `Aa` / `W` / `.*` filter pills, results list, and preview splitter), manages background scan cancellation and keyboard/event filtering, and dispatches selection triggers.
- `CommandPaletteCatalog.cpp`:
  - Implements power-prefix parsing (`>`, `@`, `#`, `/`, `theme:`), fuzzy scoring and result ranking (`refreshFilteredResults`), async workspace text search (`launchAsyncTextSearch`), and MainWindow catalog population across menus, actions, plugins, files, AST/ELF symbols, MPI ranks, and themes (`populateFromMainWindow`).
- `CommandPaletteMatcher.hpp`, `CommandPaletteMatcher.cpp`:
  - Compiles unified `SearchQueryMatcher` instances supporting Case Sensitive, Whole Word (`\b`), and Regex (`QRegularExpression`) modes with safe invalid-regex error reporting across all Search Everywhere scopes.
- `CommandPaletteRender.cpp`:
  - Implements `CommandPaletteItemDelegate`, theme-aware QSS geometry (`reloadStyle` / `updateScopeTabHeights`), `showEvent` DPI polish, size preset layout, and live syntax-highlighted source preview rendering.

## Expected Behavior & Invariants

- **Trigger Modes & `Tab` Scope Cycling**:
  - Double-Shift (two Shift taps `<= 350 ms` in `MainWindow`) opens `All` mode, `Ctrl+P` opens `Files` mode, and `Ctrl+Shift+P` opens `Actions` mode.
  - Clicking scope pills or pressing `Tab` / `Shift+Tab` switches active scopes predictably.
- **Unconditional `Esc` Dismissal**:
  - Pressing `Esc` from the search box, scope bar, results list, or preview pane, or clicking the `ESC` pill button, closes the palette cleanly (`tests/ui/test_ui_viz_and_ux.cpp`).
- **Enter & Ctrl+Enter Navigation**:
  - `Enter` executes or opens the selected match immediately; `Ctrl+Enter` opens file/symbol hits in a split pane when supported.
- **Bounded Interactive Latency**:
  - File indexing, symbol scanning, and grep caps run via bounded `SearchEverywhereEngine` routines.

## Maintainer & Agent Notes

- Scoring & Indexing Ownership:
  - Keep workspace file scanning, symbol indexing, grep caps, and CamelCase fuzzy scoring strictly inside `src/core/utils/SearchEverywhereEngine.{hpp,cpp}` rather than duplicating logic inside `CommandPaletteDialog.cpp`.
- UI Selectors & Event Filters:
  - Preserve `CommandPaletteDialog` child `objectName()` values, integrated `ESC` pill button wiring, and event filter precedence verified in `tests/ui/test_ui_viz_and_ux.cpp`.
  - Keep `Esc` dismissal unconditional even when the results list or syntax preview pane currently holds keyboard focus.
- Theme & Size Hygiene:
  - Keep both `.hpp` and `.cpp` well below `< 950` lines and maintain Light/Dark theme alignment through `ThemeManager`.
  - Update this `README.md` whenever adding new search scopes, keybinding triggers, or preview formats.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:ui_helpers_and_dialogs_tests //:workspace_replace_tests --test_output=errors` (`ui_tests_part1`..`4` are registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(ui_helpers_and_dialogs_tests|workspace_replace_tests|ui_tests_part1|ui_tests_part2|ui_tests_part3|ui_tests_part4)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir ui_helpers_and_dialogs_tests workspace_replace_tests ui_tests_part1 ui_tests_part2 ui_tests_part3 ui_tests_part4 --print-errorlogs`
