# View Modes and Central Workspace Layout

GridLock manages the central source editor (`EditorTabManager` / `SourceCodeView`) and binary analysis container (`DisassemblyView`) through a single deterministic state machine (`MainWindow::EditorViewMode`). Toolbar perspective pills, `View -> View Mode` menu checkmarks, keyboard shortcuts, and internal `DisassemblyView` header buttons stay mutually exclusive and synchronized across manual switches and automatic debugger frame transitions.

---

## Central View-Mode Reference Matrix

| Mode (`EditorViewMode`) | Toolbar / Header Control | View Menu Action | Shortcut | Visible Central Panes | `MasterHorizontalSplitter` Behavior | Automatic Debugger Transition Rules |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **`SOURCE`** (`SourceOnly`) | `#perspectiveSourceBtn` (`SOURCE`) | `View Mode: Source Only` | `Alt+1` | `EditorTabManager` (`SourceCodeView` / `EditorViewport`) only; `DisassemblyView` hidden | Unpins any active disassembly split, sets disassembly width to `0`, and allocates `100%` of central width to `SourceCodeView` | Default editing mode. If stepping enters a sourceless frame (`Auto-Assembly Step Mode`), GridLock saves `SourceOnly` in `pre_auto_asm_mode`, switches to `AsmCfgOnly`, and automatically restores full-width `SourceOnly` upon returning to a frame with DWARF source lines. |
| **`SPLIT`** (`SplitSourceAsm`) | `#perspectiveDebugBtn` (`DEBUG`) or pinned `Toggle Disassembly Split` | `View Mode: Split Source + Assembly` | `Alt+2` / `Ctrl+Alt+D` | `SourceCodeView` (left) + `DisassemblyView` linear listing (right) | Restores user-adjusted `MasterHorizontalSplitter` ratio (`m_savedSplitSourceRatio`, default `50% / 50%`) and records drag changes via `QSplitter::splitterMoved` | Activated when entering the `DEBUG` perspective or toggling disassembly split. Stepping across sourceless frames keeps both panes visible and restores `SplitSourceAsm` with the saved splitter ratio when returning to source code. |
| **`CFG / ASM`** (`AsmCfgOnly`) | `DisassemblyView` `#cutterCfgToggleBtn` (`CFG (Space)` / `Linear (Space)`) | `View Mode: Assembly / CFG Only` | `Ctrl+Shift+Alt+3` (`Space` toggles Linear/CFG inside pane) | `DisassemblyView` 2D Control Flow Graph or linear assembly only; `SourceCodeView` & Decompiler hidden | Hides `EditorTabManager` (`width = 0`) and allocates `100%` width to `DisassemblyView` without orphaned decompiler splitters | Automatically entered when `Auto-Assembly Step Mode` stops in a sourceless library/PLT/assembly frame while `SourceOnly` was active; toolbar displays `[ASM STEP]` and routes `F11`/`F10` to `-exec-step-instruction` / `-exec-next-instruction`. |
| **`DECOMPILER`** (`DecompilerOnly`) | `DisassemblyView` `#cutterDecompilerBtn` (`DECOMPILER`) | `View Mode: Decompiler Only` | `Ctrl+Shift+Alt+4` | Standalone pseudo-C decompiler (`#decompilerPageContainer`) only; `SourceCodeView` & CFG stack hidden | Hides `EditorTabManager` (`width = 0`) and collapses the internal assembly/CFG stack (`{0, 100%}` inside `DisassemblyView`) | Stays active while inspecting stripped functions until the user selects another view mode or clicks `SOURCE` (`Alt+1`). |
| **`BINARY`** (`BinaryHex`) | `#perspectiveBinaryBtn` (`BINARY`) & `#cutterSplitViewBtn` (`SPLIT (CFG+DECOMP)`) | `View Mode: Binary (CFG + Decompiler)` | `Alt+3` | Full-width `DisassemblyView` in side-by-side `2D CFG + Decompiler` split alongside `Registers` & `Memory View` docks | Hides `EditorTabManager` (`width = 0`), allocates `100%` central width to `DisassemblyView`, and splits internal CFG / Decompiler `50% / 50%` | Shows `AddressNavToolbar` segment ribbon and synchronizes instruction PC, basic-block highlight, and pseudo-C decompilation on every rank stop. |

---

## State-Machine Invariants

1. **Full-Width `SOURCE` Guarantee:** Clicking the toolbar **`SOURCE`** button (`#perspectiveSourceBtn`) or triggering `View -> View Mode: Source Only` unconditionally clears `m_disassemblySplitPinned`, sets `DisassemblyView` minimum width to `0` and `isVisible() == false`, and gives `EditorTabManager` `100%` of `MasterHorizontalSplitter`.
2. **Splitter Ratio Persistence:** Whenever both `EditorTabManager` and `DisassemblyView` are visible in `SplitSourceAsm`, dragging the `MasterHorizontalSplitter` handle records the exact horizontal proportion (`clamped` to `[0.15, 0.85]`). Toggling to `SOURCE`, `BINARY`, or `DECOMPILER` and back to `SPLIT` restores that user-chosen ratio instead of resetting to hardcoded pixel widths.
3. **Mutually Exclusive Toggle State:**
   - Top-level perspective buttons (`SOURCE`, `DEBUG`, `BINARY`) and the five `QActionGroup` items in `View -> View Mode` reflect `MainWindow::editorViewMode()` without signal feedback loops; parallel runtime views live cleanly in the bottom activity rail (**Debug**, **MPI**, **Threading / OpenMP**, **Terminal**, **Docs**) and right-hand dock tabs (**Server Rack**, **Watch / Differential Grid**), with zero stacked secondary bottom docks.
   - Inside `DisassemblyView`, the three header mode buttons (`SPLIT (CFG+DECOMP)`, `CFG (Space)`, `DECOMPILER`) update `setChecked()` deterministically from `DisassemblyView::updateViewModeLayout()`.
4. **Live `View -> Docks & Panels` and `View -> Bottom Panels` Checkmarks:**
   - Every dock and bottom-panel item in **`View -> Docks & Panels`** (with grouped vector icons) and **`View -> Bottom Panels`** is checkable and synchronized dynamically on `aboutToShow`, dock `visibilityChanged`, and bottom tab/rail switches (`syncViewMenuCheckStates()`).
   - Dockable panels (`Project / Files`, `Variables`, `Watch`, `Call Stack`, `Breakpoints`, `Symbols`, `Disassembly / CFG`, `Registers & SIMD`, `Server Rack`) display a checkmark whenever the dock is currently visible (including when raised as the active tab in a tabified dock group).
   - Bottom-rail panels (`Build Output`, `Program Output`, `Find in Files`, `GDB / LLDB Console`, `Memory View`, `MPI Diagnostics`, `MPI Message Queue`, `Collective Alignment`, `OpenMP Inspector`, `Terminal`, `Reference Manual`) display a checkmark whenever the bottom workspace is visible and that panel/category is the active tab. Clicking an already-checked item hides that dock or bottom panel cleanly; clicking an unchecked item reveals and focuses it.
5. **Assembly & Sourceless Frame Recovery (`Auto-Assembly Step Mode`):**
   - When stopping inside an `.s`/`.S`/`.asm` assembly source file, GridLock activates instruction-level stepping (`stepi`/`nexti`) while preserving the active `.s` editor line highlight, surfaces `SplitSourceAsm`, raises the **`Registers`** dock with the target architecture's register groups (`x86-64`, `i386`, `AArch64`, `ARM`) expanded, and syncs **`Memory View`** to `$rsp`/`$esp`/`$sp` on initial stop (unless a watch address is pinned or custom layout lock is enabled).
   - When `Step Into` (`F11`) enters a stripped or sourceless frame with no DWARF line table (or a missing source file after path substitution), `DebugStepModeController` enters `Auto-Assembly Step Mode`, saves the user's prior `EditorViewMode` in `m_preAutoAsmViewMode`, switches `SourceOnly` workspaces cleanly into `AsmCfgOnly`, and surfaces `Registers` + `Memory View ($rsp/$sp)`.
   - As soon as execution stops back in a frame with valid C/C++/Fortran source coordinates, GridLock restores `*m_preAutoAsmViewMode`-collapsing the assembly pane automatically if the user started in `SOURCE` mode, or preserving side-by-side panes if the user started in `SPLIT` mode.

---

## Suckless ZEN Editing Mode (`Ctrl+Alt+Z`)

**ZEN Editing Mode** (`View -> ZEN Editing Mode`, `Ctrl+Alt+Z`, or Command Palette `View: Toggle ZEN Editing Mode`) enforces a pure distraction-free **`EditorViewMode::SourceOnly`** canvas:

- **Complete Pre-ZEN Snapshot & Pure Source-Only Canvas:** Entering ZEN Mode saves the active `EditorViewMode`, window/dock state, toolbar/menu/status visibility, and `bottomDockContainer` / `bottomToolWindowRail` visibility, then switches strictly to `SourceOnly` and hides `DISASM`/CFG/Decompiler panes, all side/floating docks, the bottom workspace & activity rail, toolbars, menu bar, and status bar so the source editor fills 100% of the viewport.
- **Mid-ZEN Layout Guard & Vim-Safe Exit:** Background perspective or view-mode switches cannot re-open `DISASM` or bottom panels while ZEN Mode is active. Pressing **`Ctrl+Alt+Z`** or **`Escape`** (when not dismissing an inline Find bar, Vim Ex command bar, or Vim Insert/Visual sub-mode) restores the exact pre-ZEN `EditorViewMode`, splitter ratios, docks, and toolbars.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/zen-mode-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/zen-mode-light.png">
  <img alt="GridLock Suckless ZEN Editing Mode showing pure source-only layout" src="screenshots/zen-mode-dark.png">
</picture>

- **Editable Layout Profiles & Live `Preferences -> Docks & Panels` Sync:** Open **Preferences -> Appearance -> Docks & Panels** to switch, update, create, rename, delete, or reset built-in (`Source`, `Debug`, `Binary`) and custom **Layout Profiles** persisted in `config.toml`. Opening **Docks & Panels** synchronizes every toggle button directly from `MainWindow`'s live visible docks and bottom-rail tabs (ensuring hidden or tab-obscured docks never report false positives), and **Preferences -> Terminal** persists your chosen login shell (`zsh`, `/usr/bin/zsh`, `bash`, etc.) cleanly across restarts.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/layout-profiles-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/layout-profiles-light.png">
  <img alt="Preferences Docks and Panels page showing Editable Layout Profiles toolbar and grouped dock toggles" src="screenshots/layout-profiles-dark.png">
</picture>

---

## Related Guides

- [User Manual: UI and Debugging](User-Manual-UI-and-Debugging)
- [Keyboard Shortcuts and Quick Reference](Keyboard-Shortcuts-and-Reference)
- [Memory, Reverse Engineering, and Profiling](Memory-Reverse-Engineering-and-Profiling)
