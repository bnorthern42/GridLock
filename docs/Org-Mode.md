# Org-Mode Editing (Built-In)

GridLock includes built-in support for **Org-mode** (`.org` and `.org_archive` files) directly in the editor, with no external plugin required. You can write engineering notes, HPC run logs, experiment checklists, and technical specifications with theme-aware syntax highlighting, nested outlining, folding, TODO workflows, checkbox progress tracking, table alignment, and safe navigation.

---

## Opening & Highlighting Org Files

- **Supported extensions:** `.org` and `.org_archive` (matched case-insensitively), available in the **Open File** dialog, **Project Explorer** (with dedicated Org file icons), and **Search Everywhere** (`Ctrl+P` / `Double Shift`).
- **Theme-aware syntax highlighting:** Works cleanly across every built-in dark and light theme and responds to **Edit -> Preferences -> Editing -> Enable Syntax Highlighting for Config & Docs** (`[editing] data_doc_highlighting`).
  - Highlights heading levels (`*`, `**`, `***`, ...), active and done TODO keywords (including document-local `#+TODO:`, `#+SEQ_TODO:`, and `#+TYP_TODO:` workflows), priority cookies (`[#A]`, `[#B]`, `[#C]`), `:tags:`, active/inactive timestamps (`<YYYY-MM-DD ...>` and `[YYYY-MM-DD ...]`), `:PROPERTIES:` / `:LOGBOOK:` drawers, `#+KEY:` directives, comments (`#`), inline emphasis (`*bold*`, `/italic/`, `_underline_`, `=verbatim=`, `~code~`, `+strike+`), checkboxes (`[ ]`, `[-]`, `[X]`), progress cookies (`[n/m]`, `[n%]`), pipe tables (`| ... |` and `|---+---|`), footnotes (`[fn:...]`), and links (`[[target][description]]`).
- **Embedded source-block highlighting (`#+begin_src <lang>`):** Code inside `#+begin_src <lang>` ... `#+end_src` blocks automatically receives syntax highlighting for supported languages (such as `c`, `cpp`, `fortran`, `rust`, `zig`, `odin`, `assembly`, `nasm`, `python`, `lua`, `sh`/`bash`/`zsh`/`fish`/`csh`, `makefile`, `cmake`, `json`, `toml`, `yaml`, `markdown`, and more) while keeping unknown languages safely styled as plain text.
- **Zero unwanted C++ indexing:** Opening `.org` or `.org_archive` files (or an Org-only folder) never triggers `clangd` analysis.

---

## Outline Navigation & Folding

- **Hierarchical Outline:** Open the **Outline** panel or **Go to Symbol** (`Ctrl+Shift+O`) to browse and jump across nested Org headings (`*` -> `**` -> `***`).
- **Section, Drawer & Block Folding:** Fold and unfold individual headings, `:PROPERTIES:` / `:LOGBOOK:` drawers, and `#+begin_*` ... `#+end_*` blocks from the editor gutter, with `Ctrl+Shift+[` / `Ctrl+Shift+]`, or via **Org -> Toggle Fold**.

---

## Interactive Org Editing Actions

When editing an Org file, right-click in the editor to open the **`Org`** submenu (this submenu is hidden on non-Org files). Every multi-line edit (such as toggling a checkbox that updates parent checkboxes and heading cookies, or aligning a table) is recorded as **one single Undo step** (`Ctrl+Z`).

| Menu Action | What It Does |
| :--- | :--- |
| **Cycle TODO State** | Cycles the heading on the cursor line forward through your document's `#+TODO:` / `#+SEQ_TODO:` / `#+TYP_TODO:` workflow (default: none -> `TODO` -> `DONE` -> none). Strips `(k)` fast-access keys cleanly and preserves heading stars, priority (`[#A]`), title, and `:tags:`. Ignores lines inside `#+begin_*` blocks. |
| **Toggle Checkbox** | Toggles `- [ ]`, `+ [ ]`, `* [ ]`, or numbered `1. [ ]` items between `[ ]`/`[-]` and `[X]`, updates parent checkboxes automatically (`[ ]` none done, `[-]` partial, `[X]` all done), and recalculates `[n/m]` and `[n%]` progress cookies on parent list items and the enclosing heading. |
| **Align Table** | Formats the surrounding pipe table using UTF-8 column widths (so accented and multi-byte characters align cleanly), pads missing cells in short rows, formats horizontal divider rows, preserves escaped pipe characters and leading indentation, and leaves `#+TBLFM:` formula lines untouched. |
| **Open Link** | Follows the link under the cursor: jumps to internal headings (`[[*Heading]]`) or `:CUSTOM_ID:` targets (`[[#my-id]]`), opens non-binary text files inside your workspace (`[[file:notes.org]]` or `[[file:notes.org::42]]`), or opens validated `http://` / `https://` URLs in your system browser. |
| **Next Heading** / **Previous Heading** | Jumps to the next or previous Org heading in the file, unfolding collapsed targets automatically. |
| **Toggle Fold** | Folds or unfolds the current heading, drawer, or block (or the innermost enclosing foldable region when the cursor sits inside its body). |

### Binding Org Actions to Keyboard Shortcuts

All Org actions are unbound by default so they never collide with existing editor or debugger shortcuts (`Alt+B`, `F9`, `Ctrl+F5`, or Emacs editing keys). To assign single-key shortcuts or multi-stroke **Which-Key** sequences:

1. Open **Edit -> Preferences -> Keybindings** (`Ctrl+,`) and expand the **`Org`** category (scoped to **`Editor Org`**), or
2. Open **Edit -> Preferences -> Keybindings -> Which-Key** to place Org actions under your own leader key (for example `<leader> o t` for **Cycle TODO State**, `<leader> o c` for **Toggle Checkbox**, or `<leader> o a` for **Align Table**) in the **`Editor Org`** context.

---

## Security Defaults (No Automatic Execution)

> [!IMPORTANT]
> **Org files are treated as static documents by default.** For your safety when opening notes from shared repositories or HPC clusters, GridLock **never** executes:
> - `#+begin_src` code blocks (Babel evaluation is disabled)
> - `#+TBLFM:` spreadsheet formulas (left untouched when aligning tables)
> - `shell:` links, `elisp:` links, `javascript:` links, or `file://` URIs
> - Local `file:` links that point outside the active workspace or target binary/executable files
>
> Attempting to activate a blocked link, code block, or formula displays a non-blocking status bar notice instead of running anything.
