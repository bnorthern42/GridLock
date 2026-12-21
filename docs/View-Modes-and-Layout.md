# View Modes and Central Workspace Layout

GridLock keeps the central source editor and binary analysis views synchronized across toolbar perspective pills, **`View -> View Mode`**, keyboard shortcuts, and automatic debugger frame transitions.

---

## Choose a Workspace View

| View | How to Switch | What Changes on Screen |
| :--- | :--- | :--- |
| **`SOURCE`** | Toolbar **`SOURCE`**, **`View -> View Mode: Source Only`**, or `Alt+1` | Full-width source editor; hides disassembly, CFG, and decompiler panes. |
| **`SPLIT`** | Toolbar **`DEBUG`**, **`View -> View Mode: Split Source + Assembly`**, `Alt+2`, or `Ctrl+Alt+D` | Side-by-side source editor (left) and linear disassembly (right) at your last dragged split ratio. |
| **`CFG / ASM`** | **`View -> View Mode: Assembly / CFG Only`**, `Ctrl+Shift+Alt+3`, or `CFG` button (`Space` toggles Linear/CFG) | Full-width 2D Control Flow Graph or linear assembly listing; hides source and decompiler. |
| **`DECOMPILER`** | **`View -> View Mode: Decompiler Only`**, `Ctrl+Shift+Alt+4`, or **`DECOMPILER`** header button | Full-width pseudo-C decompiler; hides source, disassembly, and CFG. |
| **`BINARY`** | Toolbar **`BINARY`**, **`View -> View Mode: Binary (CFG + Decompiler)`**, or `Alt+3` | Full-width split between 2D CFG and pseudo-C decompiler alongside **Registers** and **Memory View**. |

### Key Workspace Behaviors

1. **Full-Width `SOURCE` & Saved Splits:** Switching to **`SOURCE`** always hides disassembly so the editor fills the central area. Dragging the divider in **`SPLIT`** remembers your chosen ratio when toggling away and back.
2. **Dynamic `View -> Docks & Panels` Checkmarks:** Checkmarks update live from dock and bottom-rail visibility (**Build**, **Debug**, **MPI**, **Threading / OpenMP**, **Terminal**, **Docs**, and right-hand dock tabs). Clicking a checked item hides that panel; clicking an unchecked item reveals and focuses it.
3. **Automatic Assembly Stepping:** Stopping inside `.s`, `.S`, or `.asm` source opens **`SPLIT`** and highlights instruction stepping (`stepi`/`nexti`) alongside **Registers** and **Memory View**. Stepping (`F11`) into a sourceless library frame temporarily switches **`SOURCE`** into **`CFG / ASM`** (`[ASM STEP]`) and restores your previous view as soon as execution returns to source code with DWARF line info.

<details>
<summary><strong>Developer implementation notes</strong></summary>

- Central layout state uses `MainWindow::EditorViewMode` (`SourceOnly`, `SplitSourceAsm`, `AsmCfgOnly`, `DecompilerOnly`, `BinaryHex`) synchronized across toolbar pills (`#perspectiveSourceBtn`, `#perspectiveDebugBtn`, `#perspectiveBinaryBtn`), `View -> View Mode` `QActionGroup` items, and `DisassemblyView` header buttons (`#cutterSplitViewBtn`, `#cutterCfgToggleBtn`, `#cutterDecompilerBtn`).
- `MasterHorizontalSplitter` persists `m_savedSplitSourceRatio` (clamped to `[0.15, 0.85]`, default `50% / 50%`) via `QSplitter::splitterMoved` and clears `m_disassemblySplitPinned` when entering `SourceOnly`.
- `DebugStepModeController` stores the prior view in `m_preAutoAsmViewMode` when entering auto-assembly mode on sourceless frames and collapses back on return.
- `syncViewMenuCheckStates()` refreshes `View -> Docks & Panels` and `View -> Bottom Panels` checkmarks on `aboutToShow`, `visibilityChanged`, and bottom tab switches.
- `DisassemblyView::updateViewModeLayout()` keeps internal CFG (`{100%, 0}`), Decompiler (`{0, 100%}`), and Split (`{50%, 50%}`) buttons mutually exclusive.

</details>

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
