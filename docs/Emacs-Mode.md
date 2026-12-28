# Emacs Editing Mode

GridLock includes an optional **Emacs editing mode** alongside its Standard and [Vim Modal Editing](Vim-Modal-Editing) modes. It provides classic Emacs cursor navigation, mark/region selection, a 32-entry kill ring with `M-y` yank cycling, incremental search, and `C-x` prefix chords routed through GridLock's **Which-Key** popup.

## Enabling Emacs Mode

1. Open **Edit -> Preferences -> Editing** (`Ctrl+,`).
2. Set **Keymap / Editing Mode** to **`Emacs`** (mutually exclusive with `Standard` and `Vim (Modal)`).
3. Click **`Apply`** or **`OK`**.

You can also enable it globally or per workspace via TOML configuration (`~/.config/gridlock/config.toml` or `.gridlock.toml`):

```toml
[editor]
emacs_mode = true
```

When active, the status bar displays **`EMACS`** (switching to **`EMACS [MARK]`** while a mark is active). Enabling Emacs mode automatically disables Vim mode, and enabling Vim mode automatically disables Emacs mode. Standard typing, debugger F-keys, and `C-c` shortcuts remain unaffected.

## Movement and Navigation

When a mark is active (`C-Space` / `C-@`), all movement chords extend the region selection from the mark to point.

| Chord | Action |
| :--- | :--- |
| `C-f` / `C-b` | Move forward / backward one character |
| `C-n` / `C-p` | Move down / up one line |
| `C-a` / `C-e` | Move to beginning / end of line |
| `M-f` / `M-b` | Move forward / backward one word |
| `C-v` / `M-v` | Page down / page up |
| `M-<` / `M->` | Jump to start / end of buffer |
| `C-l` | Recenter viewport on cursor |

## Editing, Mark/Region, and Kill Ring

| Chord | Action |
| :--- | :--- |
| `C-d` | Delete character forward |
| `M-d` | Kill word forward (pushes to kill ring) |
| `M-Backspace` | Kill word backward (pushes to kill ring) |
| `C-k` | Kill to end of line (kills newline if at end of line; consecutive `C-k` appends to top kill-ring entry) |
| `C-Space` / `C-@` | Set or toggle mark at point to extend region selection |
| `C-w` | Kill active region into kill ring |
| `M-w` | Copy active region into kill ring and clear mark |
| `C-y` | Yank most recent kill-ring entry (or system clipboard if kill ring is empty) |
| `M-y` | Cycle through earlier kill-ring entries immediately after `C-y` / `M-y` |
| `C-/` or `C-_` | Undo last edit |
| `C-g` | Keyboard quit: clear active mark, cancel pending `C-x` chord, and close inline search |

## Search and `C-x` Prefix Chords (Which-Key)

Pressing `C-x` in Emacs mode activates GridLock's unified **Which-Key** sequence dispatcher. Pausing briefly reveals the non-activating **Which-Key** popup showing every available `C-x` sub-command; pressing `C-g` or `Esc` cancels cleanly without modifying the buffer, and pressing `Backspace` steps back one prefix level.

> [!NOTE]
> **Emacs Chords Stay Protected:** Built-in Emacs editing keys (`Ctrl+K` kill-to-end-of-line, `Ctrl+A` beginning-of-line, and `Ctrl+Y` yank) always defer to Emacs mode rather than being hijacked by global or editor Which-Key leaders, unless you intentionally create an explicit **`Editor Emacs`** binding override in **Edit -> Preferences -> Keybindings -> Which-Key**.

| Chord | Action |
| :--- | :--- |
| `C-s` / `C-r` | Incremental search forward / backward via the inline Find bar |
| `C-x C-s` | Save active buffer |
| `C-x C-f` | Open file dialog (`Find File`) |
| `C-x b` | Switch buffer via Search Everywhere |
| `C-x k` | Close active buffer tab (`Kill Buffer`) |
| `C-x h` | Select entire buffer (`Select All`) |
