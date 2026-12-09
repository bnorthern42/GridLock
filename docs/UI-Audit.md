# GridLock Qt6 UX & UI Audit (`v0.15.0-stability-run`)

**Target Branch:** `v0.15.0-stability-run` (audit baseline commit: `1d6aed0`)
**Scope:** `src/ui/` and `src/core/managers/Theme*.{hpp,cpp}` across MainWindow, Toolbars, StatusBar, Theme System, Editor, Gutter, Disassembly, Memory, MPI Rack, Explorer, Docks, Execution Control, MPI/OpenMP/Console Widgets, and all Dialogs.
**Total Findings:** `116` UX/UI items (`54` P1 High Friction, `46` P2 Visual & Ergonomic Polish, `16` P3 Minor Consistency).

---

## Progress Overview

| Batch | Subsystem Scope | Severity Mix | Status | Progress |
| :--- | :--- | :---: | :--- | :---: |
| **UX Batch 1** | MainWindow, Toolbars, StatusBar & Theme System (`UX-001` - `UX-018`) | `10 P1`, `6 P2`, `2 P3` | Complete | `18 / 18` |
| **UX Batch 2** | Editor, Gutter, Disassembly, Memory, MPI Rack & Explorer Views (`UX-019` - `UX-048`) | `12 P1`, `13 P2`, `5 P3` | In Progress | `25 / 30` |
| **UX Batch 3** | Docks, Execution Control & Build/Diagnostics Views (`UX-049` - `UX-052`, `UX-060`, `UX-063`, `UX-065` - `UX-069`, `UX-073`, `UX-075` - `UX-077`, `UX-080`, `UX-082`) | `5 P1`, `8 P2`, `4 P3` | Pending | `0 / 17` |
| **UX Batch 4** | MPI Telemetry, OpenMP, Reference Manual, HPC & Terminal Consoles (`UX-053` - `UX-059`, `UX-061` - `UX-062`, `UX-064`, `UX-070` - `UX-072`, `UX-074`, `UX-078` - `UX-079`, `UX-081`) | `7 P1`, `7 P2`, `3 P3` | Pending | `0 / 17` |
| **UX Batch 5** | Preferences, Project & Debugger Dialogs (`UX-083` - `UX-093`, `UX-103` - `UX-107`, `UX-115` - `UX-116`) | `11 P1`, `5 P2`, `2 P3` | Pending | `0 / 18` |
| **UX Batch 6** | Pointer Graph, Array Plotter, Struct Layout, Calculator, Search & Tutorial Dialogs (`UX-094` - `UX-102`, `UX-108` - `UX-114`) | `9 P1`, `7 P2`, `0 P3` | Pending | `0 / 16` |
| **Total** | **All UI & Theme Subsystems** | **`54 P1`, `46 P2`, `16 P3`** | **In Progress** | **`43 / 116` (`37.1%`)** |

---

<details open>
<summary><strong>UX Batch 1: MainWindow, Toolbars, StatusBar & Theme System (18 / 18 Complete)</strong></summary>

- [x] **UX-001** (`P1` | Theme/Contrast) - `ThemePalette::contrastTextFor()` luminance formula & hardcoded white `QPalette::HighlightedText` (`src/core/managers/ThemeManager.hpp:149-151`, `src/core/managers/ThemePalettes.cpp:326-327, 364`)
  - **Problem:** `contrastTextFor()` checked HSL `QColor::lightness() < 165` instead of WCAG 2.1 relative luminance, putting white text onto bright saturated accents (`gruvbox_dark` 1.70:1, `terminal_amber` 1.83:1, `gridlock_obsidian` 1.93:1), while `applyApplicationPalette()` hardcoded `#ffffff` for `QPalette::HighlightedText` across all themes (`monokai_pro` 1.38:1, `nord_dark` 2.00:1, `catppuccin_mocha` 2.11:1).
  - **Solution:** Implemented linearized sRGB WCAG 2.1 relative luminance and contrast helpers (`wcagRelativeLuminance()`, `wcagContrastRatio()`) on `ThemePalette`, updated `contrastTextFor()` to enforce `>= 4.5:1` contrast (with `#000000`/`#ffffff` fallback around the `0.179` luminance crossover), bound `QPalette::HighlightedText` to `QColor(tp.accentTextHex)`, and routed light-theme QSS selection foregrounds through `menuPal.contrastTextFor(sw[3])`.
- [x] **UX-002** (`P1` | Theme/Contrast) - Hidden High Contrast themes, light/dark WCAG AA failures & hardcoded Slate hex leaks (`src/core/managers/ThemePalettes.cpp:126, 347-354, 535-544, 632-636`)
  - **Problem:** `high_contrast_dark` and `high_contrast_light` had `inCatalog = false`, hiding both from Preferences and Command Palette; `solarized_light` body text (4.39:1), light-theme selection text (3.23:1-4.32:1), and `nord_dark` muted text (3.27:1) failed WCAG AA 4.5:1; `buildDynamicWorkstationQss()` left hardcoded Slate hex colors unsubstituted across non-Slate dark themes.
  - **Solution:** Enabled `inCatalog = true` for `high_contrast_dark` and `high_contrast_light`, replaced sequential QSS hex replacements in `buildDynamicWorkstationQss()` with a single-pass collision-free `ThemePalette` token mapper covering all button, surface, input, border, hover, selection, muted, and disabled tokens, updated `solarized_light` (`#3f5359`) and `solarized_dark` (`#93a1a1`) text swatches, and enforced `>= 4.5:1` WCAG contrast for `textHex`, `mutedTextHex`, and `selectionTextHex` in `paletteForTheme()`.
- [x] **UX-003** (`P1` | Affordance/Feedback) - Permanent stretch-1 telemetry label hides `statusBar()->showMessage()` & crowds right-side pills (`src/ui/mainwindow/MainWindowDocks.cpp:437-438`, `src/ui/mainwindow/MainWindowPerspectives.cpp:405-412`)
  - **Problem:** Adding `m_statusTelemetryLabel` via `addPermanentWidget(..., 1)` claimed the entire `QStatusBar` width permanently, hiding `statusBar()->showMessage(...)` confirmations while un-elided telemetry crowded Vim/Git/restart pills and resisted window narrowing.
  - **Solution:** Mounted `m_statusTelemetryLabel` via `bar->addWidget(m_statusTelemetryLabel, 1)` using `ElidingStatusLabel` (`QSizePolicy::Ignored`, `0px` minimum width, `Qt::ElideRight` resize/paint elision while preserving full `QLabel::text()`) and synchronized the full telemetry string in `setToolTip()`.
- [x] **UX-004** (`P1` | Keyboard/Focus) - Ambiguous `Ctrl+Shift+R` `Qt::WindowShortcut` collision on `MainWindow` (`src/ui/mainwindow/MainWindowToolbarLayout.cpp:520-521`, `src/ui/mainwindow/MainWindowPluginSurfaces.cpp:730-733`)
  - **Problem:** Both `View -> Redock All Floating Panels` and Plugin Playground Reload registered `Ctrl+Shift+R` as a `Qt::WindowShortcut` on `MainWindow`, causing an ambiguous shortcut conflict where neither action fired.
  - **Solution:** Rebound Plugin Playground Reload (`#shortcutReloadPlaygroundPlugin`) and its tab/sidebar tooltips to `Ctrl+Alt+Shift+R` so `View -> Redock All Floating Panels` (`#actionRedockAllFloatingPanels`) owns `Ctrl+Shift+R` exclusively.
- [x] **UX-005** (`P1` | Keyboard/Focus) - Global `qApp` `KeyPress` event filter fires `MainWindow` shortcuts inside active dialogs (`src/ui/mainwindow/MainWindowLifecycle.cpp:617-653`)
  - **Problem:** `MainWindow::eventFilter()` intercepted `Ctrl+F`, `Ctrl+P`, `Ctrl+Shift+P`, `F5`/`F6`/`F10`/`F11`, `Alt+1..7`, and `Ctrl+W` even when a modal or modeless dialog had focus, triggering MainWindow actions behind or over the dialog.
  - **Solution:** Added an early return at the top of the `QEvent::KeyPress` branch in `MainWindow::eventFilter()` whenever `QApplication::activeModalWidget() != nullptr` or the watched widget's top-level `window()` is not `this`.
- [x] **UX-006** (`P1` | Affordance/Feedback) - `Edit -> Go to Line...` highlights Line 1 & Edit clipboard/undo actions ignore focused `QLineEdit`/`QTextEdit` (`src/ui/mainwindow/MainWindowCohesion.cpp:424-457`, `src/ui/mainwindow/MainWindow.cpp:502-513`)
  - **Problem:** `Edit -> Go to Line...` (`Ctrl+L`) called `srcView->selectSourceLine(1)` instead of prompting for a line number; `triggerEditMenuAction()` skipped focused `QLineEdit` and `QTextEdit` widgets and mutated the background source editor instead.
  - **Solution:** Updated `Edit -> Go to Line...` to prompt for a 1-based line number via `QInputDialog::getInt` and invoke `srcView->goToLine(targetLine)`, and routed `Undo`, `Redo`, `Cut`, `Copy`, `Paste`, and `Select All` to focused `QLineEdit*` and `QTextEdit*` widgets before falling back to `SourceCodeView`.
- [x] **UX-007** (`P1` | Layout/Clipping) - Hardcoded pixel height caps clip controls at UI font sizes above `11pt` (`src/core/managers/ThemePalettes.cpp:285, 340-343, 405, 413`, `src/ui/mainwindow/MainWindowToolbar.cpp:164`, `src/ui/mainwindow/MainWindowCohesion.cpp:110-113`)
  - **Problem:** `QDialogButtonBox QPushButton` `max-height: 18px`, `QMenu::item`/`QComboBox::item` fixed `22px`/`24px` heights, `toolbar->setMaximumHeight(32)`, and `setFixedHeight(22)` stamped across all bottom console tabs vertically clipped text at larger UI fonts.
  - **Solution:** Removed fixed `max-height` and `height` QSS pixel caps, derived control, menu, combo, tab, and toolbar minimum heights from `QFontMetrics(ThemeManager::uiFont()).height() + padding`, removed the bottom-console `setFixedHeight(22)` stamp loop, and uncapped `#MainToolbar` with `setMaximumHeight(QWIDGETSIZE_MAX)`.
- [x] **UX-008** (`P1` | Layout/Clipping) - Narrow fixed widths on `#MainToolbar` clip addresses, config names & rank scopes (`src/ui/mainwindow/MainWindowPerspectives.cpp:560-562, 586`, `src/ui/mainwindow/MainWindowLaunch.cpp:52-72, 89`)
  - **Problem:** `#cutterSeekBar` (`40-48px`), `m_launchConfigSelector` (`74px` + frozen `26px` height), `m_rankCountSpin` (`80px`), `m_executionScopeCombo` (`115px`), and `m_targetSelector` (`165px`) truncated 64-bit addresses, `"Workers (1..N-1)"`, and target/config labels.
  - **Solution:** Updated `CompactToolbarComboBox` and `CompactToolbarSpinBox` size hints to reflect live dimensions, derived widths and heights for `#cutterSeekBar`, `m_launchConfigSelector`, `m_rankCountSpin`, `m_executionScopeCombo`, and `m_targetSelector` from `QFontMetrics(selFont)` sample strings, and refreshed `m_launchConfigSelector` inside `propagateThemeToAllWidgets()`.
- [x] **UX-009** (`P1` | Theme/Contrast) - `AddressSpaceNavBar` hardcodes dark-only colors, `8pt`/`20px`, lacks elision & is keyboard-unreachable (`src/ui/mainwindow/MainWindowBinaryNav.cpp:70-83, 107-182`)
  - **Problem:** `AddressSpaceNavBar::paintEvent()` painted a hardcoded dark `#141619` canvas and dark segment fills across all Light/High-Contrast themes, clipped labels in a fixed `20px` bar with no tooltips, and had `Qt::NoFocus` with zero keyboard support.
  - **Solution:** Styled `AddressSpaceNavBar` and `DynamicAddressRibbonFilter` (`#addressNavBar`) from `ThemeManager::activePalette()` with polarity-aware fills, borders, and indicator needles, derived ribbon and `#AddressNavToolbar` heights dynamically from `QFontMetrics`, elided labels with `Qt::ElideRight`, exposed hover `[0xstart - 0xend]` section address-range tooltips, and enabled `Qt::StrongFocus` with Left/Right/Home/End/Enter keyboard navigation and a `1.5px` accent focus ring.
- [x] **UX-010** (`P1` | Affordance/Feedback) - Reduced Motion preference does not apply live and never stops cursor blinking (`src/ui/mainwindow/MainWindowLifecycle.cpp:555-561`, `src/ui/mainwindow/MainWindowNavigation.cpp:168-183`, `src/ui/mainwindow/MainWindowPerspectives.cpp:485-494`)
  - **Problem:** Toggling Reduced Motion did not trigger `propagateThemeToAllWidgets()` until restart when theme/font were unchanged, and neither `EditorViewport::set_reduced_motion()` nor `QApplication::setCursorFlashTime(0)` was ever called.
  - **Solution:** Handled `gridlock_reduced_motion_rev` in `MainWindow::eventFilter()` and wired `PreferencesDialog::preferencesChanged` in `openPreferences()` and show hooks to `propagateThemeToAllWidgets()`, propagated `set_reduced_motion(reducedMotion)` across all open and newly constructed `EditorViewport` instances, and toggled `QApplication::setCursorFlashTime(reducedMotion ? 0 : defaultFlashMs)`.
- [x] **UX-011** (`P2` | Keyboard/Focus) - Widget-local stylesheets erase `:focus` rings across toolbars, rails & dock headers (`src/ui/mainwindow/MainWindowPerspectives.cpp:522-547, 592-611`, `src/ui/mainwindow/MainWindowDockHeaders.cpp:144-146`, `src/ui/mainwindow/MainWindowToolbarLayout.cpp:149-154`)
  - **Problem:** Local `setStyleSheet()` blocks re-declared `border:` without `:focus` rules on `#MainToolbar`, `#bottomToolWindowRail`, `#customDockHeader`, bottom-tab buttons, and window controls, hiding keyboard focus.
  - **Solution:** Added explicit `:focus { border: 1.5px solid %accent; outline: none; }` rules across `#MainToolbar`, `#cutterSeekBar`, `#bottomToolWindowRail`, `#customDockHeader`, bottom-tab buttons/inputs, and menu-bar window controls.
- [x] **UX-012** (`P2` | Keyboard/Focus) - Top-level menus omit `&` mnemonics (`src/ui/mainwindow/MainWindow.cpp:414, 500, 522, 530, 574`, `src/ui/mainwindow/MainWindowDebugger.cpp:200`)
  - **Problem:** None of the 6 top-level menus (`File`, `Edit`, `View`, `Debug`, `Tools`, `Help`) included `&` accelerators, blocking `Alt+F/E/V/D/T/H` keyboard access despite `WorkstationProxyStyle` Alt-underline support.
  - **Solution:** Prefixed all 6 top-level menu titles with `&` mnemonics (`&File`, `&Edit`, `&View`, `&Debug`, `&Tools`, `&Help`).
- [x] **UX-013** (`P2` | Theme/Contrast) - Bottom rail icons use 1x DPR dark pastels (1.41:1-2.53:1 on Light themes) and never refresh (`src/ui/mainwindow/MainWindowCohesion.cpp:170-192`)
  - **Problem:** Bottom rail icons (`Debug`, `MPI`, `Terminal`, `Docs`) were painted once at `1x` DPR with hardcoded dark pastels and `#181a1f` fills, dropping to 1.41:1-2.53:1 contrast on Light themes and blurring on HiDPI displays.
  - **Solution:** Added `MainWindow::refreshBottomRailIcons()` rendering `32x32` (`2.0` DPR) vector icons with contrast-reinforced `ThemePalette` strokes and `pal.headerHex` node centers, and invoked it during setup and inside `propagateThemeToAllWidgets()`.
- [x] **UX-014** (`P2` | Theme/Contrast) - Persistent chrome surfaces freeze polarity on live theme switch (`src/ui/mainwindow/MainWindowToolbar.cpp:232-239, 428`, `src/ui/mainwindow/MainWindowPlugins.cpp:514-519`, `src/ui/mainwindow/MainWindowToolbarLayout.cpp:152-154, 572-589`, `src/ui/mainwindow/MainWindowPluginSurfaces.cpp:269-292, 580-585`)
  - **Problem:** Launch Options popover, Plugin Restart banner, Vim mode status pill, and floating plugin panel headers retained old-polarity styles on live theme switches; `#toolbarAsmStepBadge` hardcoded `10px`; light-theme close hover put a dark X over dark red (`2.47:1`).
  - **Solution:** Refreshed `#toolbarLaunchOptionsPanel`, `#mainWindowPluginRestartBanner`, `updateVimStatusIndicator()`, and `applyFloatingPanelChromeStyle()` across live theme switches, scaled `#toolbarAsmStepBadge` from `uiPt` with `ThemePalette` tokens, and installed a hover icon filter on `m_windowCloseBtn` tinting the close glyph with `pal.contrastTextFor(pal.errorHex)`.
- [x] **UX-015** (`P2` | Layout/Clipping) - Fixed `18x18` dock header buttons, monotonic dock `minimumWidth` ratchet & uncapped combo popup width (`src/ui/mainwindow/MainWindowDockHeaders.cpp:144-145, 183`, `src/ui/mainwindow/MainWindowPerspectives.cpp:611, 623`, `src/ui/style/WorkstationProxyStyle.cpp:312-333`)
  - **Problem:** Dock header float/close buttons stayed `18x18px` as font size grew; `dock->setMinimumWidth(max(...))` never shrank when decreasing UI font size; `syncComboBoxPopupMetrics()` disabled elision with no screen-width cap.
  - **Solution:** Scaled `#dockFloatBtn` and `#dockCloseBtn` dimensions from `qRound(uiPt) + 8`, assigned `dock->setMinimumWidth(minHeaderWidth)` directly so docks shrink back down cleanly when UI font size decreases, and capped `WorkstationProxyStyle::syncComboBoxPopupMetrics()` popup widths to `60%` of `screen->availableGeometry().width()` with `Qt::ElideMiddle`.
- [x] **UX-016** (`P2` | Affordance/Feedback) - Synchronous binary/symbol loads, double-compile on Run, clickable Running ambiguity & stuck tutorial error status (`src/ui/mainwindow/MainWindowCohesion.cpp:262-334`, `src/ui/mainwindow/MainWindowNavigation.cpp:261-274, 567-579`, `src/ui/mainwindow/MainWindowToolbar.cpp:338-349, 521-527`, `src/ui/mainwindow/MainWindowDebugger.cpp:350`)
  - **Problem:** `loadBinaryTarget()` and `openStructLayoutInspector()` froze the GUI thread without busy cursors; `Run` called `ensureTargetBinaryCompiled()` twice and kept `"Running"` clickable; failed tutorial compiles left status stuck on `"COMPILING TUTORIAL..."`.
  - **Solution:** Wrapped `loadBinaryTarget()` and `openStructLayoutInspector()` symbol/DWARF loads in RAII `QApplication::setOverrideCursor(Qt::WaitCursor)` guards, removed the duplicate `ensureTargetBinaryCompiled()` call in `m_runAction` (delegating once to `startTargetWorkflow()`), disabled and relabeled `m_runAction` during builds (`"Compiling..."`) and active debug sessions (`"Running"`), and updated failed tutorial builds to report `"TUTORIAL BUILD FAILED"` and activate `ProgramOutputDock`.
- [x] **UX-017** (`P3` | Affordance/Feedback) - Inconsistent ALL-CAPS/ambiguous `COPY`/`CLEAR` buttons & missing tooltips (`src/ui/mainwindow/MainWindowDocks.cpp:728-736`, `src/ui/mainwindow/MainWindowToolbar.cpp:252-254`, `src/ui/mainwindow/MainWindowWorkspace.cpp:251-257`)
  - **Problem:** Program Output used ALL-CAPS `"COPY"`/`"CLEAR"` without tooltips where `"COPY"` copied the launch command rather than stdout; Launch Options browse (`"..."`) and Watch controls lacked tooltips.
  - **Solution:** Renamed the Program Output header buttons to Title Case `"Copy Cmd"` and `"Clear"`, and added descriptive tooltips across Program Output (`Copy Cmd`, `Clear`, launch command banner, rank filter), Launch Options working-directory browse (`"..."`), and Watch controls (`#watchExpressionInput` and `#addWatchBtn`).
- [x] **UX-018** (`P3` | Theme/Contrast) - `PlainJaneTooltip` hover popover lacks theme styling & word-wrap (`src/ui/mainwindow/MainWindow.cpp:76-102`)
  - **Problem:** `PlainJaneTooltip` subclassed `QLabel` instead of `QToolTip`, skipping global `QToolTip` QSS and stretching long hovered values off-screen without word-wrap.
  - **Solution:** Styled `PlainJaneTooltip` (`#plainJaneTooltip`) from `ThemeManager::activePalette()` and `ThemeManager::uiFont()` on every `showTooltip()` invocation and enabled `setWordWrap(true)` with `setMaximumWidth(480)`.

</details>

---

<details open>
<summary><strong>UX Batch 2: Editor, Gutter, Disassembly, Memory, MPI Rack & Explorer Views (25 / 30 Complete)</strong></summary>

- [x] **UX-019** (`P1` | Layout/Clipping) - Sticky scope headers occlude primary caret when scrolling upward (`src/ui/editor/EditorViewport.cpp:199-221`)
  - **Problem:** When Sticky Scroll was enabled, navigating upward (Up Arrow, PageUp, Find Previous) into lines covered by pinned scope headers left the active line and caret hidden behind the opaque sticky header overlay.
  - **Solution:** Refreshed sticky headers inside `EditorViewport::ensure_primary_caret_visible()` and offset both the top visibility boundary and upward scroll target by `sticky_header_height_px()` (including a post-scroll pass for jumps from unindented regions into deeply nested scopes).
- [x] **UX-020** (`P1` | Keyboard/Focus) - `InlineFindBar` ignores `Escape` once focus moves to any button or toggle (`src/ui/widgets/explorer/InlineFindBar.cpp:65, 139, 377-392`)
  - **Problem:** Tabbing from the find input onto `Prev`, `Next`, `Aa`, `W`, `.*`, or `Replace` and pressing `Escape` fails to close `InlineFindBar` because the event filter only watches `m_findEdit` and `m_replaceEdit`.
  - **Solution:** Installed a `Qt::WidgetWithChildrenShortcut` for `Qt::Key_Escape` on `InlineFindBar` and overrode `InlineFindBar::keyPressEvent()` so pressing `Escape` closes the bar regardless of which child button, checkbox, or toggle holds focus.
- [x] **UX-021** (`P1` | Layout/Clipping) - `InlineFindBar` clips rightmost controls in narrow splits and clips vertically at larger fonts (`src/ui/widgets/explorer/InlineFindBar.cpp:55-151, 347-352`)
  - **Problem:** Ten horizontal controls (`~470px` min width) clip `W`, `.*`, and the close button in split panes, while fixed `22px`/`24px` heights clip text vertically at 13-16pt UI fonts.
  - **Solution:** Added `syncControlMetrics()` deriving button and input heights from `QFontMetrics(ThemeManager::uiFont())` and added a collapsible `#inlineFindOptionsRow` that wraps `All`, `Aa`, `W`, and `.*` onto a compact second row whenever available host width is narrower than the single-row `sizeHint()`.
- [x] **UX-022** (`P1` | Keyboard/Focus) - `DisassemblyView` `Space` shortcut hijacks child button and checkbox activation (`src/ui/views/disassembly/DisassemblyView.cpp:449-451`)
  - **Problem:** `spaceShortcut` uses `Qt::WidgetWithChildrenShortcut` on `DisassemblyView`, intercepting `Space` on focused child checkboxes/buttons/combos (`Auto`, `Stepi`, `Nexti`, `Minimap`) and toggling Linear/CFG mode instead.
  - **Solution:** Scoped the `Space` toggle shortcut specifically to `m_linearEdit` (`Qt::WidgetWithChildrenShortcut`) and `m_cfgView`/`m_cfgView->viewport()` (`Qt::WidgetShortcut`) so pressing `Space` on focused header/footer buttons, checkboxes, or combo boxes activates those controls normally.
- [x] **UX-023** (`P1` | Keyboard/Focus) - Project Explorer `QTreeView` ignores `Enter`/`Return` (`src/ui/widgets/explorer/ProjectExplorerWidget.cpp:228`)
  - **Problem:** `m_treeView` connects only `doubleClicked` (not `activated`), so keyboard users navigating files with arrow keys cannot open files with `Enter`.
  - **Solution:** Connected `QTreeView::activated` to `ProjectExplorerWidget::onItemActivated()`, opening files on `Enter`/`Return` (and double-click) while toggling directory expansion on keyboard activation without double-toggling on mouse double-clicks.
- [x] **UX-024** (`P1` | Affordance/Feedback) - Synchronous recursive file indexing (up to 25,000 files) freezes GUI thread on first filter keystroke (`src/ui/widgets/explorer/ProjectExplorerActions.cpp:226-251, 274`)
  - **Problem:** Typing the first character into `m_explorerFilterEdit` runs `rebuildProjectFileIndex()` synchronously on the main thread, freezing the IDE on large HPC repositories or network filesystems.
  - **Solution:** Offloaded `collectProjectFiles()` to `QtConcurrent::run` with a generation counter (`m_indexGeneration`) and `QPointer` lifetime guard, displaying a non-interactive muted `"Indexing..."` placeholder row in the filtered tree until the background scan finishes and re-applies the active query.
- [x] **UX-025** (`P1` | Affordance/Feedback) - Full-width breakpoint, plugin annotation & extmark line highlights are dropped during paint (`src/ui/views/editor/SourceCodeViewOverlays.cpp:73-109, 321-322`)
  - **Problem:** `highlightCurrentLine()` built `fullWidth = true` spans for breakpoints, plugin annotations, and extmarks, but `paintViewportOverlays()` unconditionally skipped every `span.fullWidth` entry.
  - **Solution:** Tagged the active caret line span with `SourceOverlaySpan::isCurrentLine = true` (already drawn behind text by `EditorViewport`) and added a full-width translucent background pass at the start of `SourceCodeView::paintViewportOverlays()` rendering all non-current-line `fullWidth` breakpoint, execution-line, plugin annotation, and extmark line highlights before inline spans and badges.
- [x] **UX-026** (`P1` | Layout/Clipping) - `MemView` hex toolbar overflows ~700px and misses theme styling due to dead CSS selectors (`src/ui/views/memory/MemView.cpp:107-153`, `src/ui/views/memory/MemViewRender.cpp:366-378`)
  - **Problem:** `#cutterMemHexToolbar` packs 14 controls into one fixed-`26px` row (`~700px+` min width) clipping `Target`/`Diff Ranks`, and `reloadStyle()` targets `#cutterMemHeader` instead of `#cutterMemHexToolbar` so inputs stay unstyled across theme switches.
  - **Solution:** Split `#cutterMemHexToolbar` into two compact rows (`#cutterMemHexRow1` for Addr/Bytes/Type/Read/Export and `#cutterMemHexRow2` for Base/Pin Rank/Target/Diff Ranks) with `QFontMetrics(ThemeManager::uiFont())`-scaled heights and updated `MemView::reloadStyle()` to style both `#cutterMemHeader` and `#cutterMemHexToolbar`.
- [x] **UX-027** (`P1` | Keyboard/Focus) - `EditorBreadcrumbBar` uses `Qt::NoFocus`, fixed `26px` height & clips long paths/scopes (`src/ui/views/editor/EditorBreadcrumbBar.cpp:26, 158-216`)
  - **Problem:** All breadcrumb buttons set `Qt::NoFocus` (unreachable via keyboard, no `:focus` ring or tooltips), fixed `26px` height clipped larger fonts, and long paths clipped horizontally without elision or collapse.
  - **Solution:** Switched breadcrumb segment buttons to `Qt::TabFocus` with a `1.5px` accent `:focus` ring and full path/symbol tooltips, derived bar height dynamically from `QFontMetrics(ThemeManager::uiFont())`, and collapsed overflowing leading directory segments into a keyboard-focusable `...` ellipsis dropdown menu (`#editorBreadcrumbEllipsisBtn`) that expands back out on widen.
- [x] **UX-028** (`P1` | Keyboard/Focus) - Read-only `EditorController` traps `Tab`/`Shift+Tab` focus and always swallows `Escape` (`src/ui/editor/EditorController.cpp:317-325`)
  - **Problem:** In read-only buffers, `Tab`/`Shift+Tab` were marked handled without moving focus (creating a keyboard focus trap), and `Escape` was consumed even with a single cursor.
  - **Solution:** Left `handled = false` in `EditorController::handle_key_press()` for `Qt::Key_Tab`/`Qt::Key_Backtab` when `m_readOnly` is true (and avoided duplicate `TabFocus` on `SourceCodeView` alongside its `focusProxy`) so Qt focus traversal exits read-only editors cleanly, and for `Qt::Key_Escape` whenever `eng->selections().size() <= 1`.
- [x] **UX-029** (`P1` | Theme/Contrast) - `AsmSyntaxHighlighter` hardcodes dark-theme pastels invisible on Light themes (`src/ui/views/disassembly/DisassemblyViewActions.cpp:48-88`)
  - **Problem:** Branch (`#dcdcaa`, ~1.4:1 on white), call (`#4ec9b0`, ~2.1:1), return, and comment formats hardcode VS Code Dark+ colors without checking theme polarity.
  - **Solution:** Updated `AsmSyntaxHighlighter::reloadRules()` to select WCAG AA (`>= 4.5:1`) Light/Dark polarity colors from `ThemeManager::activePalette()` for branches (`#9a3412` light), calls (`#0f766e` light), returns (`#b91c1c` light), and comments (`#15803d` light), rehighlighting on theme switches.
- [ ] **UX-030** (`P1` | Layout/Clipping) - `MemoryProfilerWidget` control bar overflows ~780px, `refreshForPid()` blocks GUI & treemap lacks keyboard access (`src/ui/views/memory/MemoryProfilerWidget.cpp:33-90`, `src/ui/views/memory/MemoryProfilerChart.cpp:72-77, 154-244, 258-264`)
  - **Problem:** `#memProfileControlBar` forces 6 controls into a fixed `28px` row (`~780px` min width); single-rank `refreshForPid()` reads `/proc/<pid>/smaps` + `addr2line` synchronously on the GUI thread; `MemoryTreemapCanvas` has `Qt::NoFocus` and no keyboard navigation.
  - **Planned Fix:** Split control bar into 2 rows with font-metric heights, run `refreshForPid()` via `QtConcurrent::run`, and give `MemoryTreemapCanvas` `Qt::StrongFocus`, arrow-key selection, `Enter`/`Space` activation, and a focus ring.
- [x] **UX-031** (`P2` | Theme/Contrast) - `EditorViewport` virtual text highlight groups hardcode dark Catppuccin pastels (`src/ui/editor/EditorViewport.cpp:32-67`)
  - **Problem:** Named highlight groups (`Keyword`, `String`, `Number`, `Type`, `Error`, `Warning`) hardcoded Catppuccin Mocha pastels at `alpha <= 190`, washing out on Light themes.
  - **Solution:** Added polarity-aware virtual-text highlight tokens (`virt_keyword_fg`, `virt_string_fg`, `virt_number_fg`, `virt_function_fg`, `virt_type_fg`, `virt_error_fg`, `virt_warning_fg`, `virt_info_fg`) to `EditorViewportPalette` populated from `ThemeManager::activePalette()` in `SourceCodeView::reloadStyle()`, removed the `alpha <= 190` washout clamp, and provided WCAG AA (`>= 4.5:1`) Light/Dark fallback pairs in `resolve_virt_hl_color()`.
- [x] **UX-032** (`P2` | Theme/Contrast) - `SourceCodeView`, Gutter & Overlays hardcode dark-theme colors ignoring polarity (`src/ui/views/editor/SourceCodeView.cpp:614-617`, `src/ui/views/editor/SourceCodeViewGutter.cpp:621, 648-658`, `src/ui/views/editor/SourceCodeViewOverlays.cpp:139`)
  - **Problem:** Hardcoded `#1e222a` current-line fill clashes with non-Slate dark themes; gutter line numbers hardcode `#4ec9b0`/`#61afef`/`#6b7280` and near-white hover outline invisible on Light gutters; LSP warning squiggles hardcode `#e0af68` (~1.9:1 on white).
  - **Solution:** Replaced hardcoded `#1e222a` current-line highlights, `#4ec9b0`/`#61afef`/`#6b7280`/white gutter indicators and rank pill fills, and `#f7768e`/`#e0af68` diagnostic squiggle colors across `SourceCodeView`, `SourceCodeViewGutter`, and `SourceCodeViewOverlays` with `ThemeManager::activePalette()` semantic tokens (`surfaceHex`, `successHex`, `accentHex`, `warningHex`, `errorHex`, `mutedTextHex`, and `contrastTextFor()`).
- [x] **UX-033** (`P2` | Theme/Contrast) - `EventPointVisuals` hardcodes `#F8FAFC` white glyph border and subset halo (`src/ui/views/editor/EventPointVisuals.cpp:86, 189-194`)
  - **Problem:** White `#F8FAFC` glyph outline and multi-rank subset outer halo vanish into Light gutter backgrounds.
  - **Solution:** Derived `EventPointColorStyle::border` in `colorStyleForScope()` from `ThemeManager::activePalette().isDark ? QColor("#F8FAFC") : QColor("#1E293B")` so both eventpoint glyph borders and multi-rank subset outer halos keep crisp contrast on Dark and Light gutters.
- [x] **UX-034** (`P2` | Layout/Clipping) - Hardcoded `36px`/`40px` MPI rank gutter lanes and `8px` pixel font clip multi-digit rank badges (`src/ui/editor/EditorGutter.cpp:29, 369-382`, `src/ui/views/editor/SourceCodeViewGutter.cpp:572, 645-655`)
  - **Problem:** Fixed `36px`/`40px` rank lanes, `13px` pill height, and `8px` pixel font clip badges like `R128+15` and ignore font scaling.
  - **Solution:** Replaced fixed rank lane widths, `13px` pill heights, and `8px` pixel fonts in `EditorGutter` and `SourceCodeViewGutter` with `QFontMetricsF`-driven helpers (`compute_rank_lane_width()` / `computeRankBadgeMetrics()`) measuring the widest active rank badge (`R<lead>` or `R<lead>+<count-1>`) and scaling both pill width and height from the active editor font.
- [ ] **UX-035** (`P2` | Layout/Clipping) - `ServerRackView` fixed `136x34` cards clip PC strings, lack focus ring & empty state, and use low-contrast Light badges (`src/ui/views/mpi/ServerRackView.cpp:55-56, 83-99, 118-170, 430-443, 581-593`)
  - **Problem:** Fixed `136x34` cards clip PC/source strings mid-character without elision or tooltips, use `#f1c40f`/`#2ecc71` text on Light cards (`1.6:1`/`2.1:1`), draw no `State_HasFocus` ring, and render blank when filtered to 0 ranks.
  - **Planned Fix:** Scale `sizeHint()` from `QFontMetrics`, elide PC text with `Qt::ElideMiddle` + full tooltips, use palette badge colors, paint a focus ring, and render a centered empty-state hint.
- [ ] **UX-036** (`P2` | Theme/Contrast) - `RegisterView` misses SIMD tree/ABI on theme switch, clips `18px`/`20px` rows, lacks keyboard mask toggle & uses color-only SIMD diffs (`src/ui/views/memory/RegisterView.cpp:102-182, 274-314, 644-671`, `src/ui/views/memory/RegisterViewSimdTree.cpp:62-100, 276-281`)
  - **Problem:** `themeModeChanged` skips `m_tree` and `m_abiSection` (leaving `#382216` dark diffs on Light themes); empty ABI table stays visible when idle (and shows `"SysV AMD64"` on ARM64); fixed `18px`/`20px` rows clip larger fonts; AVX-512 opmask bits ignore keyboard `itemActivated`; SIMD tree diffs rely on color alone.
  - **Planned Fix:** Refresh SIMD tree and ABI table on `themeModeChanged`, hide empty/non-AMD64 ABI section, size rows via `QFontMetrics`, connect `itemActivated`, add bold + `Delta` cue in `m_tree`, and add empty-state hints.
- [x] **UX-037** (`P2` | Affordance/Feedback) - `MemView` hardcodes `10pt` inline HTML font, lacks empty state & discards async export status (`src/ui/views/memory/MemView.cpp:156-160, 444-466`, `src/ui/views/memory/MemViewRender.cpp:152-154`)
  - **Problem:** `<pre>` HTML hardcodes `10pt` `'JetBrains Mono'` ignoring `ThemeManager::codeFont()`, `m_dumpEdit` has no placeholder when idle, and `onExportMatrixClicked()` discards export success/error results.
  - **Solution:** Interpolated `ThemeManager::codeFontCssStack()` and `ThemeManager::codeFont().pointSizeF()` into `<pre>` HTML rendering and `m_dumpEdit`, added an idle placeholder message to `m_dumpEdit`, and marshaled `MemoryExporter` export completion/failure back to the GUI thread with busy button state and confirmation/warning dialogs.
- [ ] **UX-038** (`P2` | Theme/Contrast) - `MemoryTreemapCanvas` clips unwrapped empty text, uses low-contrast Light borders/table text & silently ignores idle Refresh (`src/ui/views/memory/MemoryProfilerChart.cpp:160-187, 323, 371-392`, `src/ui/views/memory/MemoryProfilerWidget.cpp:174-182`)
  - **Problem:** Unwrapped empty-state text clips in narrow panes; selected tiles hardcode white borders invisible on bright yellow/Light tiles; table col 0 yellow text yields ~1.7:1 in Light mode and `reloadStyle()` skips `reapplyColors()`; clicking `"Refresh Now"` with no live PID fails silently.
  - **Planned Fix:** Add `Qt::TextWordWrap` + margins, draw dual-stroke selection borders, enforce luminance contrast in col 0 and call `reapplyColors()` in `reloadStyle()`, and disable/explain `"Refresh Now"` when idle.
- [x] **UX-039** (`P2` | Layout/Clipping) - `DisassemblyView` header overflows narrow panes, hardcodes `9pt` CFG font, uses dark-only token highlight & lacks empty states (`src/ui/views/disassembly/DisassemblyView.cpp:135-192`, `src/ui/views/disassembly/DisassemblyViewActions.cpp:285-286`, `src/ui/views/disassembly/DisassemblyAnalysis.cpp:309-311`)
  - **Problem:** `#cutterDisasmHeader` (`~430px+` min width, `30px` fixed height) crushes badge/stats in narrow splits; linear token highlight hardcodes dark `#3a4454`/`#ffd700` on Light themes; CFG cards hardcode `9pt`; idle Linear/CFG/Decompiler views render blank.
  - **Solution:** Removed fixed header/signature-bar height caps and scaled `#cutterDisasmHeader` controls from `QFontMetrics(ThemeManager::uiFont())`, branched linear token highlight colors on `isDark`, switched CFG card fonts to `ThemeManager::codeFont()`, and added idle empty-state placeholders across Linear, CFG, and Decompiler views.
- [x] **UX-040** (`P2` | Affordance/Feedback) - `InlineFindBar` keeps Replace enabled on read-only buffers and hides regex errors behind bare `"err"` (`src/ui/widgets/explorer/InlineFindBar.cpp:142-155`, `src/ui/widgets/explorer/InlineFindBarSearch.cpp:211, 457-464`)
  - **Problem:** Replace controls stay enabled on read-only documents and silently do nothing; invalid regex patterns show only `"err"` without `errorString()` tooltip or error border.
  - **Solution:** Added `syncReadOnlyState()` disabling Replace input and buttons with `"Buffer is read-only"` tooltips (plus `:disabled` palette styling) whenever `hostIsReadOnly()` is true, and populated `m_regexErrorString` on invalid regular expressions to display `re.errorString()` in tooltips alongside a `pal.errorHex` `gl_invalid_regex` border on `#inlineFindEdit`.
- [x] **UX-041** (`P2` | Affordance/Feedback) - `VimExCommandBar` swallows failed Ex commands and stays open on `Tab` (`src/ui/widgets/editor/VimExCommandBar.cpp:24, 88-137`, `src/ui/views/editor/SourceCodeView.cpp:93-95`)
  - **Problem:** Failed/unknown Ex commands close silently with zero feedback, `Tab` moves focus away leaving the bar floating open, and fixed `28px` height clips enlarged fonts.
  - **Solution:** Added an inline `#vimExErrorLabel` (`showError()` / `clearError()`) to `VimExCommandBar` that keeps the bar open with `E492: Not an editor command` feedback whenever `SourceCodeView::executeExCommand()` returns `false` (clearing automatically on text edits), consumed `Tab`/`Shift+Tab` while closing on `QEvent::FocusOut`, derived bar height from `QFontMetrics(ThemeManager::codeFont())`, and guarded `updatePositionAndStyle()` against re-entrant `QEvent::FontChange` recursion.
- [x] **UX-042** (`P2` | Affordance/Feedback) - `ProjectExplorerWidget` uses Nerd Font PUA glyph without tooltip, clips mode buttons, swallows CRUD errors & lacks table empty states (`src/ui/widgets/explorer/ProjectExplorerWidget.cpp:63-94, 125-128, 188-200`, `src/ui/widgets/explorer/ProjectExplorerActions.cpp:371, 668-686`)
  - **Problem:** `m_collapseAllBtn` renders Nerd Font PUA `U+F192` (missing-glyph box without Nerd Fonts) with no tooltip; mode buttons clip in narrow sidebars; file create/rename/delete errors fail silently; `SYMBOLS`/`STRINGS` tables have no empty states.
  - **Solution:** Replaced the PUA glyph on `#explorerCollapseAllBtn` with a `@2x` theme-aware drawn vector icon and `"Collapse All Folders"` tooltip, sized mode/filter/top-bar controls from `QFontMetrics(ThemeManager::uiFont())` with tooltips and no fixed `24px` cap, surfaced `QMessageBox::warning` when create/rename/delete fails, and painted centered muted empty-state hints in both `SYMBOLS` and `STRINGS` tables.
- [x] **UX-043** (`P2` | Affordance/Feedback) - `EditorTabManager` breadcrumb shows `"No file open"` for large CSV/TSV preview tabs (`src/ui/EditorTabManagerSplits.cpp:79-95`)
  - **Problem:** `refreshBreadcrumbBar()` only checks `currentSourceCodeView()`, resetting the breadcrumb to `"No file open"` when a `CsvTablePreviewWidget` tab is active.
  - **Solution:** Updated `EditorTabManager::refreshBreadcrumbBar()` to fall back to `activeFilePath()` when `currentSourceCodeView()` is null so non-text preview tabs such as `CsvTablePreviewWidget` display their workspace-relative path in `EditorBreadcrumbBar`.
- [ ] **UX-044** (`P3` | Affordance/Feedback) - `SpackManager` keeps Refresh enabled without backend, lacks placeholder & hardcodes `10pt` monospace (`src/ui/widgets/explorer/SpackManager.cpp:38-66, 116-125`)
  - **Problem:** Clicking Refresh when `m_backend == nullptr` silently no-ops, console has no placeholder text, and `10pt` monospace ignores `ThemeManager::codeFont()`.
  - **Planned Fix:** Gate `m_fetchButton` on `m_backend != nullptr` with tooltip, add placeholder text, and sync `ThemeManager::codeFont()`.
- [x] **UX-045** (`P3` | Layout/Clipping) - `CsvTablePreviewWidget` hardcodes fixed `24px` table row height (`src/ui/views/editor/CsvTablePreviewWidget.cpp:230-231`)
  - **Problem:** Fixed `24px` row height clips enlarged UI/code fonts.
  - **Solution:** Added `CsvTablePreviewWidget::syncRowHeight()` computing `(std::max)(24, fontMetrics().height() + 8)` across both the widget and table view, and refreshed vertical header `defaultSectionSize` in `changeEvent()` on `QEvent::FontChange`, `QEvent::ApplicationFontChange`, and `QEvent::StyleChange`.
- [x] **UX-046** (`P3` | Theme/Contrast) - `FileIconProvider` re-reads `QSettings` on every `icon()` call and has sub-AA badge contrast (`src/ui/widgets/explorer/FileIconProvider.cpp:28-35, 261-264, 281-295`)
  - **Problem:** `icon()` opens two `QSettings` INI files from disk on every GUI-thread item lookup; white text on yellow/lime/amber fills (`PY` ~2.9:1, `CU` ~3.1:1, `build` ~3.2:1) fails WCAG AA 4.5:1.
  - **Solution:** Cached the colorize-icons flag in an atomic `FileIconProvider::m_colorize` refreshed via `refreshColorizeSetting()` on construction and `ProjectExplorerWidget::reloadStyle()`, and upgraded `build` (`#b45309` with white), `PY` (`#eab308` with `#0f172a`), and `CU` (`#84cc16` with `#0f172a`) badges to exceed WCAG AA 4.5:1 contrast.
- [x] **UX-047** (`P3` | Affordance/Feedback) - `SourceCodeView` gutter cursor flickers on execution PC line (`src/ui/views/editor/SourceCodeViewInteraction.cpp:334-335`, `src/ui/views/editor/SourceCodeViewGutter.cpp:478-479`)
  - **Problem:** `lineNumberAreaMouseMoveEvent()` sets `OpenHandCursor`, then `setHoveredGutterLine()` immediately overwrites it with `PointingHandCursor`.
  - **Solution:** Unified gutter hover cursor selection inside `SourceCodeView::setHoveredGutterLine()` (picking `Qt::OpenHandCursor` on `m_executionLine`) and called `setHoveredGutterLine()` before updating the cursor in `lineNumberAreaMouseMoveEvent()`.
- [x] **UX-048** (`P3` | Theme/Contrast) - `ProjectExplorerWidget` dock close/float hover hardcodes translucent white (`src/ui/widgets/explorer/ProjectExplorerWidget.cpp:248-249`)
  - **Problem:** Hovering close/float buttons paints `rgba(255, 255, 255, 0.1)`, invisible on Light themes.
  - **Solution:** Moved `#ProjectExplorerWidget::close-button:hover` and `::float-button:hover` styling into `ProjectExplorerWidget::reloadStyle()` using `ThemePalette::hoverHex`.

</details>

---

<details open>
<summary><strong>UX Batch 3: Docks, Execution Control & Build/Diagnostics Views (0 / 17 Complete)</strong></summary>

- [ ] **UX-049** (`P1` | Layout/Clipping) - `ExecutionControlDock` locks `760x520` docked minimum & clips 14-item sidebar and `generalTab` without `QScrollArea` (`src/ui/docks/ExecutionControlDock.cpp:77-84, 160-233`, `src/ui/docks/ExecutionControlDockPages.cpp:114-223, 319`, `src/ui/mainwindow/MainWindowDockHeaders.cpp:468`)
  - **Problem:** Initial docked and redocked states enforce `760x520` minimum size (crushing the central editor on 1080p); its fixed `198px` sidebar stacks 14 categories (`~530px` tall) with no `QScrollArea`, clipping bottom categories, and `generalTab` also lacks scrolling.
  - **Planned Fix:** Default docked minimum size to `320x260` (resetting in `redockWidget()`), wrap both the sidebar and `generalTab` in `QScrollArea`, and relax `m_table`/`m_detailCard` minimum heights when docked.
- [ ] **UX-050** (`P1` | Layout/Clipping) - `MpiDiagnosticsWidget` single-row `26px` header bar overflows ~1,200px horizontally (`src/ui/widgets/mpi/MpiDiagnosticsWidget.cpp:37-103`)
  - **Problem:** One fixed-`26px` non-wrapping row packs a long title (`"MPI COLLECTIVE & WAIT-FOR GRAPH TELEMETRY"`), 5 ALL-CAPS mode buttons, status badge, and filter box, overflowing 1080p/split-screen layouts.
  - **Planned Fix:** Remove the redundant static title label, split into a concise mode-tab bar plus a compact status/filter row, and remove the `26px` height cap.
- [ ] **UX-051** (`P1` | Layout/Clipping) - `BuildDiagnosticsDockWidget` packs 13 controls into one non-wrapping horizontal toolbar (`src/ui/docks/BuildDiagnosticsDockWidget.cpp:64-143`)
  - **Problem:** Profile combo, 5 build buttons, 3 severity pills, filter box, status label, and Raw Log toggle share one horizontal row, crushing the filter input or overflowing horizontally.
  - **Planned Fix:** Split into two compact rows (build lifecycle + status; severity pills + expanding filter + Raw Log) or group Rebuild/Reconfigure/Clean into a split-button menu.
- [ ] **UX-052** (`P1` | Affordance/Feedback) - `FindInFilesDockWidget::executeReplace()` runs destructive Replace All synchronously without confirmation or busy state (`src/ui/docks/FindInFilesDockWidget.cpp:288-328`)
  - **Problem:** Clicking `Replace All` or `Replace Checked` executes `WorkspaceReplaceEngine::apply()` synchronously on the GUI thread, irreversibly rewriting workspace files on a single click with no confirmation dialog or progress feedback.
  - **Planned Fix:** Confirm `Replace All` with file/occurrence counts, disable Replace buttons with `"Replacing..."` feedback, and execute `apply()` via `QtConcurrent::run`.
- [ ] **UX-060** (`P1` | Affordance/Feedback) - `ExecutionControlDock` secondary tables permit accidental in-place cell editing (`src/ui/docks/ExecutionControlDockPages.cpp:566-597, 659-680`)
  - **Problem:** `m_signalTable`, `m_checkpointsTable`, and `m_snapshotsTable` omit `NoEditTriggers`, so double-clicking read-only cells opens an inline editor and allows corrupting signal names or checkpoint/snapshot data.
  - **Planned Fix:** Set `QAbstractItemView::NoEditTriggers` and `QAbstractItemView::SelectRows` on all three tables.
- [ ] **UX-063** (`P2` | Layout/Clipping) - `PluginReportDockWidget` disables both tab scrolling and tab elision (`src/ui/docks/PluginReportDockWidget.cpp:86-90, 391-397`)
  - **Problem:** `setUsesScrollButtons(false)` plus `Qt::ElideNone` forces the tab bar wider than the dock once 3-5 plugin reports open, clipping close buttons off-screen.
  - **Planned Fix:** Enable `setUsesScrollButtons(true)` and `Qt::ElideRight`, and replace hardcoded `24px`/`9pt` QSS with `ThemeManager::uiFont()`.
- [ ] **UX-065** (`P2` | Layout/Clipping) - `BreakpointsDockWidget` clips symbol input and lacks keyboard `Enter`/`Delete` support (`src/ui/docks/BreakpointsDockWidget.cpp:33-45, 70-75`)
  - **Problem:** Long `"Add Function Breakpoint"` button leaves `< 90px` for `m_symbolEdit` in narrow side docks, and `m_tree` lacks `itemActivated` (`Enter`) navigation and `Delete` key removal.
  - **Planned Fix:** Shorten button label to `"+ Add"` with descriptive tooltip, connect `itemActivated`, and bind `QKeySequence::Delete` (`Qt::WidgetWithChildrenShortcut`).
- [ ] **UX-066** (`P2` | Layout/Clipping) - `FindInFilesDockWidget` cramps glob inputs, lacks `:disabled` Replace styling & shows regex errors in muted gray (`src/ui/docks/FindInFilesDockWidget.cpp:42-107, 128-133, 369-380`)
  - **Problem:** Include/Exclude glob inputs are squeezed into column 0, disabled Replace buttons look identical to enabled ones, invalid regex errors render muted gray, and `m_replaceEdit` has no `returnPressed` handler.
  - **Planned Fix:** Span globs across all columns, add `:disabled` button QSS, color invalid regex text with `pal.errorHex`, and wire `m_replaceEdit::returnPressed`.
- [ ] **UX-067** (`P2` | Keyboard/Focus) - `GdbConsoleWidget` completion popup leaks open on `FocusOut`, overflows `< 256px` docks & lacks selection QSS (`src/ui/widgets/console/GdbConsoleWidget.cpp:230-235, 648-658, 676-745`)
  - **Problem:** Clicking another pane leaves `m_completionPopup` orphaned over console output, narrow docks clip the right edge of the `240px`-min popup, and `::item:selected` QSS is missing.
  - **Planned Fix:** Dismiss popup on `QEvent::FocusOut`, clamp `popW` to `(std::max)(120, width() - 16)`, and add `::item:selected` styling.
- [ ] **UX-068** (`P2` | Layout/Clipping) - Systemic fixed `20-26px` control heights and hardcoded `8-9pt` QSS across docks & consoles (`src/ui/docks/CallStackDockWidget.cpp:80, 478`, `src/ui/docks/VariablesDockWidget.cpp:229-248`, `src/ui/widgets/console/GdbConsoleWidget.cpp:90-244`, `src/ui/widgets/ExpressionEvaluatorWidget.cpp:43-169`, `src/ui/widgets/OpenMpInspectorWidget.cpp:59-76, 332-341`, `src/ui/widgets/ReferenceManualWidget.cpp:67-74, 667-670`, `src/ui/widgets/mpi/MpiNetworkLogWidget.cpp:43-86`)
  - **Problem:** Hardcoded `20-26px` control/row heights and `8-9pt` QSS clip ascenders/descenders and ignore user UI/code font size preferences.
  - **Planned Fix:** Derive control and table row heights from `QFontMetrics` and inject `ThemeManager::uiFont()`/`codeFont()` sizes into QSS.
- [ ] **UX-069** (`P2` | Keyboard/Focus) - Missing keyboard `Enter` activation across 7 debugger/MPI tables & duplicate double-click signals (`src/ui/docks/ExecutionControlDock.cpp:307`, `src/ui/widgets/mpi/DifferentialGrid.cpp:123`, `src/ui/widgets/mpi/CollectiveAlignmentWidget.cpp:59`, `src/ui/widgets/mpi/MpiDiagnosticsWidget.cpp:188-199`, `src/ui/widgets/mpi/MpiMessageQueueWidget.cpp:218-231`, `src/ui/widgets/OpenMpInspectorWidget.cpp:138-150`, `src/ui/widgets/plugins/PluginPlaygroundSidebarWidget.cpp:266`)
  - **Problem:** Keyboard users cannot press `Enter` (`cellActivated`/`itemActivated`) to jump or inspect rows across these 7 tables/lists (nor press `Delete` in `ExecutionControlDock`), while `MpiDiagnosticsWidget` and `MpiMessageQueueWidget` emit duplicate jump signals on double-click.
  - **Planned Fix:** Connect `cellActivated`/`itemActivated`, remove redundant single+double click dual wiring, and bind `Qt::Key_Delete` in `ExecutionControlDock`.
- [ ] **UX-073** (`P2` | Layout/Clipping) - `ActionPipelineEditorWidget` cramps Lua path input & `ExecutionControlDock` never calls `applyCapabilities()` (`src/ui/widgets/debugger/ActionPipelineEditorWidget.cpp:76-78, 126-165, 375-391`, `src/ui/docks/ExecutionControlDockPages.cpp:293-299`)
  - **Problem:** The Lua script path input is squeezed to a narrow slit in docked layouts, and backend-unsupported actions (such as Linux CoW checkpoints on LLDB) appear enabled with no explanatory tooltip in `ExecutionControlDock`.
  - **Planned Fix:** Stack the Lua mode combo above the path+browse row and invoke `m_actionPipelineEditor->applyCapabilities(...)` on coordinator/backend updates.
- [ ] **UX-075** (`P2` | Affordance/Feedback) - Missing empty-state guidance across primary debugger/diagnostic tables & `VariablesDockWidget` idle rank-selector bug (`src/ui/docks/BreakpointsDockWidget.cpp:136-172`, `src/ui/docks/BuildDiagnosticsDockWidget.cpp:494-524`, `src/ui/docks/CallStackDockWidget.cpp:265-338`, `src/ui/docks/VariablesDockWidget.cpp:549, 579`, `src/ui/widgets/mpi/MpiNetworkLogWidget.cpp:78-111`)
  - **Problem:** Idle or zero-match tables render completely blank without guidance; Build Diagnostics Severity cells lack error/warning colors; `VariablesDockWidget` shows `"Scope: Rank 0 (Master)"` when idle (`count == 0` via `count != 1`).
  - **Planned Fix:** Paint centered muted empty-state hints on all five views, color Build Diagnostics severity cells, and standardize `VariablesDockWidget` rank-selector visibility to `count > 1`.
- [ ] **UX-076** (`P3` | Theme/Contrast) - `ExecutionControlDock` re-applies full dock QSS on every category click/row selection (`src/ui/docks/ExecutionControlDock.cpp:382-386, 758-791`)
  - **Problem:** Every sidebar click or table selection rebuilds and calls `setStyleSheet()` on the entire dock while hardcoding `7.5pt-10.5pt` font sizes.
  - **Planned Fix:** Repolish only the toggled nav buttons (`unpolish`/`polish`) and derive QSS font sizes from `ThemeManager::uiFont()`.
- [ ] **UX-077** (`P3` | Theme/Contrast) - `BreakpointsDockWidget::reloadStyle()` incomplete & `BuildDiagnosticsDockWidget::reloadStyle()` not `Q_INVOKABLE` (`src/ui/docks/BreakpointsDockWidget.cpp:200-208`, `src/ui/docks/BuildDiagnosticsDockWidget.hpp:60`)
  - **Problem:** `BreakpointsDockWidget` omits alternating-row, selection, header, and button-state QSS; `BuildDiagnosticsDockWidget::reloadStyle()` is skipped by `ThemeManager`'s reflective `reloadStyle()` broadcast.
  - **Planned Fix:** Complete `BreakpointsDockWidget` QSS with full palette tokens and mark `BuildDiagnosticsDockWidget::reloadStyle()` as `Q_INVOKABLE` (or `public slots:`).
- [ ] **UX-080** (`P3` | Layout/Clipping) - `ExecutionControlDock` action pills overflow horizontally without wrapping (`src/ui/docks/ExecutionControlDockPages.cpp:217-222, 323-345`)
  - **Problem:** Non-wrapping `m_actionPillsLayout` widens the detail card horizontally when 4 or more actions are attached.
  - **Planned Fix:** Use a wrapping/flow layout (or horizontal scroll strip) for `m_actionPillsHost`.
- [ ] **UX-082** (`P3` | Affordance/Feedback) - `BuildDiagnosticsDockWidget` & `GdbConsoleWidget` toolbar buttons lack tooltips (`src/ui/docks/BuildDiagnosticsDockWidget.cpp:74-90`, `src/ui/widgets/console/GdbConsoleWidget.cpp:98-114, 176-178`)
  - **Problem:** Build/Cancel/Raw Log and GDB Console buttons lack tooltips (including why `Cancel` is disabled), and `GdbConsoleWidget`'s filter lacks `setClearButtonEnabled(true)`.
  - **Planned Fix:** Add concise tooltips with disabled-state explanations and enable the clear button on `m_filterEdit`.

</details>

---

<details open>
<summary><strong>UX Batch 4: MPI Telemetry, OpenMP, Reference Manual, HPC & Terminal Consoles (0 / 17 Complete)</strong></summary>

- [ ] **UX-053** (`P1` | Affordance/Feedback) - `HpcConsoleWidget::executePackageSearch()` blocks GUI thread up to 2.5s and lacks busy/cancel feedback (`src/ui/widgets/console/HpcConsoleWidget.cpp:326-338, 476-502`)
  - **Problem:** Local installed-package queries call `proc.waitForFinished(2500)` synchronously on the GUI thread, and slow remote `dnf`/`spack`/`zypper` searches (5-15s) run with no loading indicator or Cancel button.
  - **Planned Fix:** Make local package queries asynchronous via `QProcess` signals, show a `"Searching..."` status indicator, and convert `Search` to `Cancel` while a search is active.
- [ ] **UX-054** (`P1` | Affordance/Feedback) - `DocsetViewerWidget` runs synchronous `man -P cat` & un-debounced SQLite search with hardcoded dark HTML (`src/ui/widgets/ReferenceManualWidget.cpp:101-102, 260-319`, `src/core/managers/DocsetManager.cpp:470-519`)
  - **Problem:** Every keystroke runs un-debounced SQLite queries; man-page fallback blocks the GUI thread up to `1.5s`; generated HTML hardcodes dark `#16181d`/`#d7dae0` CSS across all Light themes.
  - **Planned Fix:** Debounce search (`120-150 ms`), run `man` lookups asynchronously via `QProcess` with a `"Loading..."` placeholder, and generate HTML using `ThemeManager::activePalette()`.
- [ ] **UX-055** (`P1` | Theme/Contrast) - `DifferentialGrid` paints light-pink divergent cells in Dark themes & hardcoded Solarized beige in Light themes (`src/ui/widgets/mpi/DifferentialGrid.cpp:356-362, 463-478, 534`)
  - **Problem:** Divergent watch cells always get `QColor(255, 200, 200)` pastel pink even in dark/high-contrast themes; alternating rows hardcode `#181b20` and `#f5efdc`; `<Out of Scope>` uses hardcoded `Qt::gray`.
  - **Planned Fix:** Use `pal.errorBgHex`/`pal.errorHex` for divergent cells, `pal.altRowHex` for alternating rows, and `pal.mutedTextHex` for `<Out of Scope>`.
- [ ] **UX-056** (`P1` | Theme/Contrast) - `HpcConsoleWidget::reloadStyle()` never refreshes table/HTML views on theme switch (`src/ui/widgets/console/HpcConsoleFormatting.cpp:211-243, 291-335`, `src/ui/widgets/console/HpcConsoleWidget.cpp:54-73`)
  - **Problem:** Existing package table rows and HTML list items remain frozen in the previous theme's text colors after switching Dark <-> Light (light-on-light or dark-on-dark), and combo icons bake OneDark hex colors once at construction.
  - **Planned Fix:** Call `refreshFilteredViews()` and rebuild combo status icons from `ThemePalette` inside `reloadStyle()`.
- [ ] **UX-057** (`P1` | Theme/Contrast) - `ReferenceManualWidget` leaves baked HTML `<style>` stuck in previous theme polarity (`src/ui/widgets/ReferenceManualWidget.cpp:126-146, 438-446, 511-529`)
  - **Problem:** `ManPageViewerWidget` and `DocsetViewerWidget` bake inline `<style>body { background-color: ...; color: ...; }</style>` into HTML, overriding widget QSS on live theme switches until a new search is run.
  - **Planned Fix:** Cache the last raw HTML/symbol and re-render with updated `ThemePalette` `<style>` inside `reloadStyle()`.
- [ ] **UX-058** (`P1` | Affordance/Feedback) - `MpiDiagnosticsWidget::onDeadlockDetected()` omits error styling on live deadlock rows & `reloadStyle()` masks selection (`src/ui/widgets/mpi/MpiDiagnosticsWidget.cpp:316-339, 684-702`)
  - **Problem:** Newly inserted deadlock/collective-mismatch cells are plain unstyled `QTableWidgetItem`s with no error highlight until a theme switch occurs, while `reloadStyle()` sets per-cell `setBackground(rowBg)` without `::item:selected` QSS.
  - **Planned Fix:** Apply `pal.errorHex`/`pal.errorBgHex` + bold styling immediately in `onDeadlockDetected()`, rely on `alternate-background-color` instead of per-cell backgrounds, and add `::item:selected` QSS.
- [ ] **UX-059** (`P1` | Theme/Contrast) - `CollectiveAlignmentWidget::reloadStyle()` ignores table cells on theme switch & colors `"IDLE"` green (`src/ui/widgets/mpi/CollectiveAlignmentWidget.cpp:75-105, 129-137`)
  - **Problem:** Hardcoded `#f87171`/`#fbbf24`/`#34d399` table cell colors never refresh on theme switch, and `"COLLECTIVE ALIGNMENT: IDLE"` renders in green (`pal.successHex`).
  - **Planned Fix:** Use `ThemePalette` tokens, restyle cells from `m_cachedGroups` in `reloadStyle()`, and color `"IDLE"` with `pal.mutedTextHex`.
- [ ] **UX-061** (`P2` | Affordance/Feedback) - `MpiDiagnosticsWidget` keeps an inert top filter box visible on sub-views it does not filter (`src/ui/widgets/mpi/MpiDiagnosticsWidget.cpp:97-102, 178-185, 609-621`)
  - **Problem:** Top `m_filterEdit` only filters Deadlock Analyzer and Message Queues yet stays visible on Network Log (creating two stacked filter boxes), OpenMP Inspector, and Collective Alignment.
  - **Planned Fix:** Show `m_filterEdit` only when `DeadlockAnalyzer` or `MessageQueues` is active (or wire it to filter the active sub-view and remove duplicate inputs).
- [ ] **UX-062** (`P2` | Layout/Clipping) - `MpiMessageQueueWidget` clips `19px` buttons and keeps Tab-0-only filter pills active on Tabs 1-4 (`src/ui/widgets/mpi/MpiMessageQueueWidget.cpp:82-125, 292-296`)
  - **Problem:** Fixed `19px` buttons inside a `24px` strip clip vertically and overflow horizontally (`~850-950px`), and the 5 section filter pills remain visible and inert on Tabs 1-4.
  - **Planned Fix:** Remove fixed `19px`/`24px` heights in favor of font-metric padding and scope section filter pills strictly to Tab 0 (`Unified & Requests`).
- [ ] **UX-064** (`P2` | Layout/Clipping) - `HpcConsoleWidget` single-row toolbar packs 11 controls (~950px min width), squeezing search input (`src/ui/widgets/console/HpcConsoleWidget.cpp:121-181`)
  - **Problem:** Backend combo, status filter, search input, 4 view/action buttons, Refresh, Clear, and count label share one horizontal row, crushing `m_searchEdit` in narrow docks.
  - **Planned Fix:** Split into two compact rows (search + actions; backend + status + view-mode toggle + count) with font-metric heights.
- [ ] **UX-070** (`P2` | Theme/Contrast) - `OpenMpInspectorWidget` disabled action buttons lack `:disabled` styling & tooltips (`src/ui/widgets/OpenMpInspectorWidget.cpp:201-202, 334-336`)
  - **Problem:** Disabled `Focus Thread` and `Sync Team` buttons look visually identical to enabled buttons and provide no explanation when idle.
  - **Planned Fix:** Add `:disabled` styling (`pal.disabledBgHex`/`pal.disabledTextHex`) and explanatory tooltips when no OpenMP parallel region is active.
- [ ] **UX-071** (`P2` | Affordance/Feedback) - `ReferenceManualWidget` Quick Topic re-selection no-ops & Man Pages lacks Search button/loading state (`src/ui/widgets/ReferenceManualWidget.cpp:451-483, 591-616`)
  - **Problem:** `m_quickTopicCombo` uses `currentIndexChanged`, so picking the already-selected topic again does nothing; Man Pages mode has no Search button and shows no `"Loading..."` indicator while `man -Thtml` runs.
  - **Planned Fix:** Connect `QComboBox::activated`, add a Search button/Enter hint, and show a themed `"Loading man page..."` placeholder.
- [ ] **UX-072** (`P2` | Affordance/Feedback) - `ExpressionEvaluatorWidget` lacks history, leaves buttons enabled when empty, seeds 2 ranks unconditionally & keeps stale HTML colors (`src/ui/widgets/ExpressionEvaluatorWidget.cpp:53-65, 95-126, 142-171, 244-254`)
  - **Problem:** No Up/Down history recall, `+ Watch`/`Evaluate` fail silently when empty, `Rank 0`/`Rank 1` appear even when idle or single-rank, and `reloadStyle()` leaves old HTML colors and unstyled child controls.
  - **Planned Fix:** Add Up/Down expression history, disable buttons on empty input, seed only `All Ranks` until `setAvailableRankCount()`, and re-render history + style controls in `reloadStyle()`.
- [ ] **UX-074** (`P2` | Keyboard/Focus) - `TerminalDockWidget` hijacks plain `Ctrl+V` & hardcodes `"DarkPastels"` on construction (`src/ui/docks/TerminalDockWidget.cpp:103, 125, 468-475`)
  - **Problem:** Intercepting plain `Ctrl+V` for clipboard paste breaks Vim Visual Block mode and bash/readline literal-next inside the terminal, and constructor hardcodes `"DarkPastels"` even on Light themes.
  - **Planned Fix:** Restrict paste interception to `Ctrl+Shift+V` and `Shift+Insert`, and call `reloadStyle()` in the constructor.
- [ ] **UX-078** (`P3` | Layout/Clipping) - `PluginPlaygroundSidebarWidget` squeezes 3 buttons on one narrow row & omits `[ERR]` error coloring (`src/ui/widgets/plugins/PluginPlaygroundSidebarWidget.cpp:217-229, 299-303`)
  - **Problem:** `Unload`, `Load File...`, and `Save File...` clip below ~260px; `m_templateList` omits `::item:selected`; `[ERR]` log lines render in plain text without `pal.errorHex`.
  - **Planned Fix:** Use concise labels (`Load...`/`Save...`) or a 2-row layout, add `::item:selected` QSS, and color `[ERR]` lines with `pal.errorHex`.
- [ ] **UX-079** (`P3` | Theme/Contrast) - `MpiNetworkLogWidget` omits alternating/selection QSS, clear button, tooltips & mixes `20px`/`22px` heights (`src/ui/widgets/mpi/MpiNetworkLogWidget.cpp:51-81, 296-309`)
  - **Problem:** Table omits `alternate-background-color` and `::item:selected`, `m_clearBtn` is `20px` beside `22px` siblings, `m_filterEdit` lacks clear button, and controls lack tooltips.
  - **Planned Fix:** Complete table QSS, align control heights via font metrics, enable `setClearButtonEnabled(true)`, and add tooltips.
- [ ] **UX-081** (`P3` | Theme/Contrast) - `HpcConsoleWidget` Search button hover pairs `pal.accentHex` with `pal.selectionTextHex` (`src/ui/widgets/console/HpcConsoleFormatting.cpp:326-333`)
  - **Problem:** Hovering `Search` paints `pal.accentHex` background with `pal.selectionTextHex`, which can lose contrast when `selectionBgHex` and `accentHex` differ in lightness.
  - **Planned Fix:** Use `pal.accentTextHex` as the `:hover` text color on `QPushButton#packageSearchSubmitBtn`.

</details>

---

<details open>
<summary><strong>UX Batch 5: Preferences, Project & Debugger Dialogs (0 / 18 Complete)</strong></summary>

- [ ] **UX-083** (`P1` | Theme/Contrast) - Preferences inline `activePalette()` stylesheets freeze at construction and break live theme preview (`src/ui/dialogs/preferences/PreferencesFormHelpers.hpp:158-163`, `src/ui/dialogs/preferences/HpcSettingsPages.cpp:60-64, 111-117`, `src/ui/dialogs/preferences/TerminalDocsetsPages.cpp:236-237`, `src/ui/dialogs/preferences/KeybindingsSettingsPage.cpp:56-58`, `src/ui/dialogs/preferences/PluginSettingsPage.cpp:215-220`)
  - **Problem:** Form notes, HPC section subtitles/hints, and restart/warning banners bake creation-time palette colors into inline stylesheets and never refresh during live theme preview, leaving light text on white backgrounds (or dark on dark).
  - **Planned Fix:** Style these labels via semantic dynamic properties (`QLabel[role="formNote"]`, `QLabel[role="warning"]`) inside `PreferencesDialog::applyDialogThemeChrome()`.
- [ ] **UX-084** (`P1` | Layout/Clipping) - Preferences fixed `200px` sidebar, `setPixelSize(13)` & hardcoded `font-size: 10pt` override UI font scaling (`src/ui/dialogs/preferences/PreferencesDialog.cpp:141, 148, 392`, `src/ui/dialogs/preferences/PreferencesDialogChrome.cpp:40-53, 167-178`)
  - **Problem:** Fixed `200px` sidebar prevents resizing and clips longer labels (`HPC Integration`, `Keybindings`) at larger fonts; hardcoded `font-size: 10pt` ignores user UI font scaling; `outline: none` hides keyboard focus on `m_categoryTree`.
  - **Planned Fix:** Use font-metrics min/max widths on `m_categoryTree`, inject `ThemeManager::uiFont().pointSizeF()` (or inherit `qApp->font()`), and add explicit `:focus` rings.
- [ ] **UX-085** (`P1` | Theme/Contrast) - `CompilerLogHighlighter` in `PluginSettingsPage` hardcodes dark-only hex colors (`src/ui/dialogs/preferences/PluginSettingsPage.cpp:56-60`)
  - **Problem:** Build log step headers (`#38bdf8`) and warnings (`#f59e0b`) have low contrast on Light theme canvases.
  - **Planned Fix:** Populate `m_errFmt`, `m_warnFmt`, and `m_stepFmt` from `ThemeManager::activePalette()` and call `rehighlight()` on `themeModeChanged`.
- [ ] **UX-086** (`P1` | Layout/Clipping) - `ProjectWizard` unclamped `setMinimumSize(920, 680)` blocks screen clamping on 720p/150%-1080p displays (`src/ui/dialogs/project/ProjectWizard.cpp:49-50, 141-150`)
  - **Problem:** `showEvent()` tries to clamp height to `avail.height() - 32`, but Qt enforces `minimumHeight() == 680`, pushing **Create Project / Cancel** off-screen on 720p or 150%-scaled 1080p displays.
  - **Planned Fix:** Clamp `minW`/`minH` against `screen->availableGeometry()` (allowing down to `680x480` since the right pane already uses `QScrollArea`).
- [ ] **UX-087** (`P1` | Layout/Clipping) - `ProjectSettingsDialog` & `LaunchConfigDialog` lack `QScrollArea` and hardcode `max-height: 24px; font-size: 9pt` (`src/ui/dialogs/project/ProjectDialogStyle.hpp:26-33`, `src/ui/dialogs/project/ProjectSettingsDialog.cpp:150-297`, `src/ui/dialogs/project/LaunchConfigDialog.cpp:78-154`)
  - **Problem:** Dense forms + `EnvVarsEditorWidget` have no `QScrollArea`, `ProjectSettingsDialog`'s `calcRow` overflows at `560px`, and `workstationDialogStyleSheet()` + `setFixedHeight(24)` clip scaled fonts.
  - **Planned Fix:** Wrap both form bodies in `QScrollArea(widgetResizable=true)`, split `calcRow` into two rows, and replace `24px`/`9pt` caps with `QFontMetrics`-scaled minimums.
- [ ] **UX-088** (`P1` | Layout/Clipping) - `EventPointEditorDialog` lacks `QScrollArea` around dynamically expanding `ActionPipelineEditorWidget` (`src/ui/dialogs/debugger/EventPointEditorDialog.cpp:74-211, 371-401`)
  - **Problem:** Enabling 2-3 parameterized actions expands the dialog via `adjustSize()` past 720p/1080p screen heights, pushing **Cancel / Create Event Point** off the bottom edge.
  - **Planned Fix:** Pin header and footer (`QDialogButtonBox`) outside a `QScrollArea(widgetResizable=true)` wrapping the form body and cap height to `avail.height() - 48`.
- [ ] **UX-089** (`P1` | Affordance/Feedback) - `EventPointEditorDialog::accept()` silently ignores empty targets with zero error message (`src/ui/dialogs/debugger/EventPointEditorDialogSync.cpp:310-317`)
  - **Problem:** Clicking **Create Event Point** with a blank/invalid target silently returns with no error banner, disabled button, or focus jump; **Copy example configuration** gives zero confirmation.
  - **Planned Fix:** Show an inline validation label and focus the missing target input (or disable Create with explanation), and flash `"Copied!"` for `1.5s` on copy.
- [ ] **UX-090** (`P1` | Theme/Contrast) - `XrefInspectorDialog` & `AttachProcessDialog` hardcode One-Dark pastels unreadable on Light themes (`src/ui/dialogs/debugger/XrefInspectorDialog.cpp:407-415`, `src/ui/dialogs/debugger/AttachProcessDialog.cpp:672`)
  - **Problem:** `#e5c07b` (~1.6:1), `#98c379` (~2.0:1), and `#61afef` (~2.4:1) fail WCAG AA on Light table backgrounds, and `XrefInspectorDialog` never connects `themeModeChanged`.
  - **Planned Fix:** Map xref/MPI group colors from `ThemeManager::activePalette()` and connect `XrefInspectorDialog` to `themeModeChanged`.
- [ ] **UX-091** (`P1` | Affordance/Feedback) - `AttachProcessDialog` blocks GUI thread scanning `/proc` & gives no empty-state explanation (`src/ui/dialogs/debugger/AttachProcessDialog.cpp:102-128, 289, 504-512, 607-621`)
  - **Problem:** `refreshProcesses()` synchronously scans `/proc` on the GUI thread (freezing on busy HPC login nodes), 0-match filters show a blank tree with silently disabled Attach, fixed `24px`/`26px` heights clip scaled fonts, and `"Copied!"` never resets.
  - **Planned Fix:** Run `ProcessScanner::scanRunningProcesses()` via `QtConcurrent::run` with a loading indicator, display an empty-state hint, derive heights from `QFontMetrics`, and reset `"Copied!"` via a `1.5s` timer.
- [ ] **UX-092** (`P1` | Affordance/Feedback) - `CheckpointDialog` allows Create when idle (prompting Yes then silently failing), ignores `themeModeChanged` & blocks GUI on `/proc` scan (`src/ui/dialogs/debugger/CheckpointDialog.cpp:189-230, 277-293, 370-374, 409-427`)
  - **Problem:** **Create CoW Checkpoint** stays enabled without an active session (showing a confirmation dialog then silently returning false on Yes); modeless dialog skips `themeModeChanged`; `refreshSafetyScan()` reads `/proc/<pid>/fd`+`maps` synchronously; `m_noteEdit` lacks `returnPressed` and table lacks empty state.
  - **Planned Fix:** Disable `m_createBtn` with tooltip when idle, connect `themeModeChanged`, offload safety scan to `QtConcurrent`, connect `m_noteEdit::returnPressed`, and add an empty-state hint.
- [ ] **UX-093** (`P1` | Keyboard/Focus) - `SignalCatchpointDialog` binds Enter to `Close` (`autoDefault`), ignores `themeModeChanged` & lacks `QScrollArea` (`src/ui/dialogs/debugger/SignalCatchpointDialog.cpp:19-30, 60-66, 157-265`)
  - **Problem:** Top-right Close button holds first `autoDefault` while catchpoint inputs lack `returnPressed` (so Enter fails to add and can close the dialog); ignores `themeModeChanged`; `catchTab` stacks 3 group boxes above `m_catchpointTable` with no `QScrollArea`.
  - **Planned Fix:** Move Close to a footer `QDialogButtonBox`, set `setAutoDefault(false)` on non-primary buttons, wire `returnPressed` on catchpoint inputs, connect `themeModeChanged`, and wrap `catchTab` in a `QScrollArea`.
- [ ] **UX-103** (`P2` | Layout/Clipping) - Fixed pixel heights/widths clip scaled fonts in Appearance swatches, Plugins buttons, Toolbar rows & Keybindings delegate (`src/ui/dialogs/preferences/AppearanceSettingsPage.cpp:193-200`, `src/ui/dialogs/preferences/PluginSettingsPage.cpp:115`, `src/ui/dialogs/preferences/ToolbarSettingsPage.cpp:279-324`, `src/ui/dialogs/preferences/ShortcutItemDelegate.cpp:45-112`, `src/ui/dialogs/preferences/KeybindingsSettingsPage.cpp:73-79`)
  - **Problem:** Fixed `26px`/`max-width: 84px` swatches, `max-height: 26px` plugin buttons, `22px` toolbar rows, and `12px` pixel badge font / fixed `38px` rows / `200px` shortcut column clip scaled fonts and multi-modifier shortcuts.
  - **Planned Fix:** Compute swatch, row, badge, and column dimensions dynamically from `QFontMetrics` and remove fixed pixel caps.
- [ ] **UX-104** (`P2` | Affordance/Feedback) - Missing empty states & awkward button-text feedback in Docsets & Plugins pages (`src/ui/dialogs/preferences/TerminalDocsetsPages.cpp:84-102, 205-207`, `src/ui/dialogs/preferences/PluginSettingsPage.cpp:622-741`)
  - **Problem:** Auto-Detect Zeal gives zero feedback when nothing is found; Auto-Detect Needs writes a long comma-separated list into `m_autoDetectBtn->setText(...)`; both Docsets and Plugins tables render blank when empty.
  - **Planned Fix:** Add a dedicated status `QLabel` for detection/suggestion output and show empty-state guidance when 0 items are installed.
- [ ] **UX-105** (`P2` | Affordance/Feedback) - `EnvVarsEditorWidget` does not enter edit mode on Add, keeps Remove enabled when empty & silently drops `KEY=VALUE` keys (`src/ui/dialogs/project/EnvVarsEditorWidget.cpp:44-61, 131-140`)
  - **Problem:** Clicking Add requires an extra double-click to edit, Remove stays enabled with no selection, and typing `FOO=bar` into column 0 is silently discarded on save.
  - **Planned Fix:** Call `m_table->editItem(...)` on Add, gate Remove on selection, and auto-split `KEY=VALUE` or show an inline validation hint.
- [ ] **UX-106** (`P2` | Keyboard/Focus) - `XrefInspectorDialog` lacks keyboard `Enter` navigation, Close button, empty states & font scaling (`src/ui/dialogs/debugger/XrefInspectorDialog.cpp:50-176`)
  - **Problem:** Jumping to xrefs requires mouse double-click (`cellActivated` not connected), there is no Close button or empty-state message, and fixed `24px`/`8pt` styles ignore user fonts.
  - **Planned Fix:** Connect `cellActivated`, add `QDialogButtonBox(Close)`, use `ThemeManager::codeFont()`, remove `24px` caps, and add empty-state hints.
- [ ] **UX-107** (`P2` | Affordance/Feedback) - `ConditionalBreakpointDialog` gives no feedback on `"Make Default"`, hardcodes `8.5pt` & skips clamping on short screens (`src/ui/dialogs/debugger/ConditionalBreakpointDialog.cpp:169-172, 598-657`)
  - **Problem:** Clicking **Make Default** gives no visual confirmation; when `avail.height() < dlgH + 16`, screen clamping is skipped so the popover extends off-screen; hardcodes `8.5pt`/`9pt` fonts.
  - **Planned Fix:** Flash `"Default Staged"` on click, clamp coordinates unconditionally against `avail`, and derive fonts from `ThemeManager::uiFont()`.
- [ ] **UX-115** (`P3` | Layout/Clipping) - `UiShowcaseDialog` has unclamped `960x680` min size, un-reverted theme preview & blank tabs (`src/ui/dialogs/project/UiShowcaseDialog.cpp:33-34, 67-91, 312-313`)
  - **Problem:** Hardcoded `setMinimumSize(960, 680)` without `QScrollArea` clips on 720p/scaled screens, Preview Theme permanently changes the app theme on close, and two showcase tabs are blank.
  - **Planned Fix:** Wrap body in a `QScrollArea`, clamp minimum size to screen geometry, and revert previewed theme on close unless explicitly applied.
- [ ] **UX-116** (`P3` | Affordance/Feedback) - Inconsistent top-right Close buttons & manual footers instead of `QDialogButtonBox` (`src/ui/dialogs/debugger/CheckpointDialog.cpp:200`, `src/ui/dialogs/debugger/SignalCatchpointDialog.cpp:60`, `src/ui/dialogs/graph/PointerGraphDialog.cpp:328`, `src/ui/dialogs/plotter/ArrayPlotDialog.cpp:118`, `src/ui/dialogs/calculator/ProgrammerCalculatorDialog.cpp:74`, `src/ui/dialogs/debugger/EventPointEditorDialog.cpp:200`, `src/ui/dialogs/memory/StructLayoutDialog.cpp:147`)
  - **Problem:** Dialogs mix red top-right Close buttons, manual `QHBoxLayout` Cancel/OK pairs, and `QDialogButtonBox`, breaking OS button ordering and Escape/default-button consistency.
  - **Planned Fix:** Standardize dialog footers on `QDialogButtonBox` (`Close` or `Ok`/`Cancel`).

</details>

---

<details open>
<summary><strong>UX Batch 6: Pointer Graph, Array Plotter, Struct Layout, Calculator, Search & Tutorial Dialogs (0 / 16 Complete)</strong></summary>

- [ ] **UX-094** (`P1` | Keyboard/Focus) - `PointerGraphView` & `PointerGraphNodeItem` lack keyboard navigation, zoom/pan shortcuts & focus rings (`src/ui/dialogs/graph/PointerGraphNodeItem.cpp:50-54`, `src/ui/dialogs/graph/PointerGraphDialog.cpp:101-235`)
  - **Problem:** `PointerGraphNodeItem` omits `ItemIsFocusable` and `keyPressEvent`, and `PointerGraphView` has no `keyPressEvent`, making panning, zooming, cycling cards, dereferencing pointers, and unpinning roots mouse-only.
  - **Planned Fix:** Enable `ItemIsFocusable` with focus borders and add arrow-pan, `Ctrl++`/`-`/`0` zoom, `Tab` node cycling, `Enter` dereference, and `Delete` unpin.
- [ ] **UX-095** (`P1` | Theme/Contrast) - Modeless `PointerGraphDialog` ignores `themeModeChanged` (stale `DeviceCoordinateCache`) & hardcodes low-contrast Light colors (`src/ui/dialogs/graph/PointerGraphDialog.cpp:77-98, 236-244`, `src/ui/dialogs/graph/PointerGraphNodeItem.cpp:53, 314-465`)
  - **Problem:** Switching themes leaves cached struct cards and completer popup frozen in old polarity; `#38bdf8` edges (~2.1:1 on white), `#94a3b8` on `#f1f5f9` `nullptr` badges (~2.4:1), dark `#451a03` pills, and `11px` pixel font fail Light/HiDPI themes.
  - **Planned Fix:** Connect `themeModeChanged` to invalidate node caches and restyle chrome/completer, derive all colors from `ThemePalette` with Light/Dark pairs, and use `ThemeManager::codeFont()`.
- [ ] **UX-096** (`P1` | Theme/Contrast) - Modeless `ArrayPlotDialog` ignores `themeModeChanged` & `ArrayPlotCanvas` plots low-contrast pastels on white Light canvases (`src/ui/dialogs/plotter/ArrayPlotDialog.cpp:41-334`, `src/ui/dialogs/plotter/ArrayPlotCanvas.cpp:191-198, 282-290, 371-372`)
  - **Problem:** `ArrayPlotDialog` never refreshes on theme switch, and `rankOverlayColor()` plots bright pastels (`#fbbf24` = 1.67:1, `#34d399` = 1.92:1, `#38bdf8` = 2.1:1) directly onto white Light canvases.
  - **Planned Fix:** Connect `themeModeChanged` to `reloadStyle()` + completer refresh, and define distinct WCAG-compliant Light and Dark series palettes.
- [ ] **UX-097** (`P1` | Keyboard/Focus) - `ArrayPlotCanvas` cannot receive keyboard focus or keyboard inspection/zoom commands (`src/ui/dialogs/plotter/ArrayPlotCanvas.cpp:162-167, 645-787`)
  - **Problem:** `ArrayPlotCanvas` neither sets `Qt::StrongFocus` nor overrides `keyPressEvent`, preventing keyboard users from stepping samples, zooming, or resetting zoom.
  - **Planned Fix:** Set `Qt::StrongFocus`, draw a focus border when focused, and implement `keyPressEvent` for `Left`/`Right` sample stepping, `+`/`-` zoom, and `0`/`Esc` reset.
- [ ] **UX-098** (`P1` | Affordance/Feedback) - `StructLayoutDialog::inspectStruct()` runs DWARF/GDB analysis synchronously on GUI thread (up to 15s) (`src/ui/dialogs/memory/StructLayoutDialog.cpp:226-233`)
  - **Problem:** Pressing **Inspect** on large ELF binaries or when GDB `ptype /o` fallback runs freezes the entire GUI for up to 15 seconds with no busy cursor or cancel option.
  - **Planned Fix:** Run `DwarfStructLayoutAnalyzer::analyzeStructFromBinary()` in `QtConcurrent::run` + `QFutureWatcher` with disabled `Inspect` button and `"Analyzing DWARF..."` status.
- [ ] **UX-099** (`P1` | Theme/Contrast) - `ProgrammerCalculatorDialog` uses unsupported CSS `opacity: 0.35` & ignores `themeModeChanged` (`src/ui/dialogs/calculator/ProgrammerCalculatorDialog.cpp:53-290, 507-527`)
  - **Problem:** Qt Widgets QSS silently ignores `opacity: 0.35`, leaving out-of-range bit buttons and disallowed radix digits (`A-F` in DEC, `2-9` in BIN) looking active; modeless dialog skips `themeModeChanged` and hardcodes `7pt-10pt` fonts.
  - **Planned Fix:** Style `:disabled` with explicit `pal.disabledBgHex`, `pal.borderHex`, and `pal.disabledTextHex`, connect `themeModeChanged`, and scale fonts from `ThemeManager::codeFont()`.
- [ ] **UX-100** (`P1` | Layout/Clipping) - `ProgrammerCalculatorDialog` enforces unclamped `setMinimumSize(760, 680)` without `QScrollArea` & fixed `19x22` bit buttons (`src/ui/dialogs/calculator/ProgrammerCalculatorDialog.cpp:164, 197, 285-286`)
  - **Problem:** Unclamped `760x680` minimum pushes the bottom keypad off 720p/150%-1080p screens, and fixed `19x22` bit / `44x28` radix buttons clip scaled fonts.
  - **Planned Fix:** Clamp minimum size to screen geometry with a `QScrollArea` fallback and size bit/radix/base buttons from `QFontMetrics`.
- [ ] **UX-101** (`P1` | Keyboard/Focus) - `CommandPaletteDialog` `eventFilter` hijacks all `Tab`/`Backtab` keys, blocking keyboard access to header controls (`src/ui/dialogs/search/CommandPaletteDialog.cpp:112, 121, 428-432`)
  - **Problem:** Intercepting every `Tab`/`Backtab` to cycle scopes makes `Preview` and `Size Preset` (explicitly marked `Qt::TabFocus`) completely mouse-only; `PageUp`/`PageDown` are not forwarded to `m_resultsList`.
  - **Planned Fix:** Add explicit shortcuts (`Alt+P` Preview, `Alt+S` Size Preset) shown in tooltips (or cycle scopes via `Ctrl+Tab`), and forward `PageUp`/`PageDown`.
- [ ] **UX-102** (`P1` | Keyboard/Focus) - `TutorialDialog` lacks Cancel/Close button & Enter/double-click launch, clips fixed `180px`/`24px` controls & ignores `themeModeChanged` (`src/ui/dialogs/tutorial/TutorialDialog.cpp:46-129`)
  - **Problem:** No Cancel/Close button (`QDialogButtonBox`), `Enter`/double-click on the tutorial list does nothing, `launchBtn` lacks `setDefault(true)`, fixed `180px` list / `24px` button / `8.5pt` QSS clip scaled fonts, `outline: none` hides focus, and `themeModeChanged` is ignored.
  - **Planned Fix:** Add a shared footer `QDialogButtonBox(Cancel)` + default `Launch Tutorial`, connect `itemActivated`, derive dimensions from `QFontMetrics`, restore `:focus` outline, and connect `themeModeChanged`.
- [ ] **UX-108** (`P2` | Layout/Clipping) - `PointerGraphDialog` 10-button toolbar overflows narrow screens, empty canvas lacks guidance & SVG/PNG exports discard failures (`src/ui/dialogs/graph/PointerGraphDialog.cpp:281-356`)
  - **Problem:** Ten buttons in `row2` overflow narrow widths, blank canvas gives no usage instructions, 12/13 toolbar buttons lack tooltips, and `exportGraphToSvg`/`exportGraphToPng` discard `bool` results.
  - **Planned Fix:** Group Export/Zoom controls into compact menus/tool buttons, paint an empty-state hint, add tooltips, and report export success/errors.
- [ ] **UX-109** (`P2` | Layout/Clipping) - `ArrayPlotDialog` 9-control top row, fixed `22px`/`90px` tensor cells & hardcoded canvas margin/legend rects clip labels (`src/ui/dialogs/plotter/ArrayPlotDialog.cpp:73-124, 231-234`, `src/ui/dialogs/plotter/ArrayPlotCanvas.cpp:244, 393-453, 622-623`, `src/ui/dialogs/plotter/TensorSliceTableModel.cpp:153`)
  - **Problem:** 9-control top row crushes `m_exprEdit`; fixed `22px`x`90px` tensor cells clip scientific notation and larger fonts; hardcoded `plotAreaRect` margins and `96x16` legend box clip wide axis numbers and multi-digit rank labels.
  - **Planned Fix:** Move secondary combos onto the slice row, compute tensor section sizes and canvas margins/legend bounds from `QFontMetrics`, and allow interactive column resizing.
- [ ] **UX-110** (`P2` | Affordance/Feedback) - `ArrayPlotDialog` CSV & PNG exports discard success/failure results (`src/ui/dialogs/plotter/ArrayPlotDialog.cpp:322-329`)
  - **Problem:** **Export CSV...** and **Save PNG...** ignore `bool` return values, giving zero confirmation on success or error feedback when empty/unwritable.
  - **Planned Fix:** Check return values, update `setHoverSummaryText(...)` on success, and show `QMessageBox::warning` on write failure.
- [ ] **UX-111** (`P2` | Affordance/Feedback) - `StructLayoutDialog` silently no-ops on empty Inspect, caps preview at `165px` & hardcodes Tailwind hex colors (`src/ui/dialogs/memory/StructLayoutDialog.cpp:84-98, 147-152`)
  - **Problem:** Empty **Inspect** silently does nothing, `m_packedPreview->setMaximumHeight(165)` caps preview even when maximized, and `displayReport()` hardcodes Tailwind hex colors instead of `ThemePalette`.
  - **Planned Fix:** Disable/prompt on empty input, place table + packed preview inside a vertical `QSplitter`, and use `ThemePalette` semantic tokens.
- [ ] **UX-112** (`P2` | Affordance/Feedback) - `ProgrammerCalculatorDialog` silently ignores invalid base edits, gives zero Copy feedback & omits `setDefault(true)` on `=` (`src/ui/dialogs/calculator/ProgrammerCalculatorDialog.cpp:96-130, 280`)
  - **Problem:** Invalid base input leaves fields out of sync with zero error highlight, Copy buttons give no confirmation, and `=` is not the default button while `m_width64Btn` holds first `autoDefault`.
  - **Planned Fix:** Highlight invalid base inputs (or attach validators), flash `"Copied!"` for `1.2s`, and set `setDefault(true)` on `=` with `setAutoDefault(false)` on bit/radix buttons.
- [ ] **UX-113** (`P2` | Layout/Clipping) - `CommandPaletteRender` fixed `46px` category tag rect & `max-height: 18px` headers clip scaled fonts (`src/ui/dialogs/search/CommandPaletteRender.cpp:94-105, 253`)
  - **Problem:** Fixed `46px` pill clips 5-letter tags (`THEME`) above `11pt`, and `max-height: 18px; font-size: 8.5pt` clips section headers.
  - **Planned Fix:** Measure `tagW` dynamically via `QFontMetrics` and remove `max-height: 18px`.
- [ ] **UX-114** (`P2` | Affordance/Feedback) - `CommandPaletteDialog` shows blank `"0 matches"` during async search & performs synchronous file reads on every Up/Down keypress (`src/ui/dialogs/search/CommandPaletteDialog.cpp:562-575, 608-610`, `src/ui/dialogs/search/CommandPaletteRender.cpp:449-462`)
  - **Problem:** Blank list with `"0 matches"` appears while async workspace text search is still running (and no `"No matching items"` placeholder when empty), and `updatePreviewForRow()` reads files synchronously on the GUI thread on every arrow key.
  - **Planned Fix:** Show `"Searching..."` while `m_textSearchWatcher->isRunning()`, paint an empty-state message when empty, and debounce/async-load file previews (~40 ms).

</details>
