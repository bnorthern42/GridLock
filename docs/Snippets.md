# Snippets, Live Templates & Multi-Forge Pack Importer (`snippets.toml`)

GridLock provides a human-editable TOML snippet and live-template system for C, C++, Fortran, OpenMP, MPI, x86-64 / ARMv8-A Assembly, Lua, and Markdown workflows, complete with `Tab` / `Shift+Tab` placeholder navigation, **Which-Key** multi-stroke chord bindings, side-by-side completion preview drawer, floating snippet hover previews, duplicate-trigger detection, one-click trigger renaming, and multi-forge pack imports.

---

## File Locations & Override Precedence

GridLock resolves snippets from highest precedence to lowest precedence (`Workspace > Global > Imported Packs > Legacy JSON > Built-In`):

1. **Workspace Local (`<workspaceRoot>/.gridlock/snippets.toml`):** Project-specific templates checked into or customized for a single repository. Overrides matching `(language, prefix)` triggers from global or imported packs.
2. **Global Personal (`~/.config/gridlock/snippets.toml`):** User-wide personal templates. On first launch, GridLock automatically seeds `~/.config/gridlock/snippets.toml` with curated C/C++ (`forr`, `fori`, `struct`, `class`, `ns`, `guard`, `dox`, `omp_par`, `mpi_init`), Fortran (`sub`, `func`, `mod`, `do_loop`, `omp_do`), and Lua (`bp_cb`) starter templates.
3. **Imported Community Packs (`~/.config/gridlock/snippets.d/snippets-<slug>.toml` and `<workspaceRoot>/.gridlock/snippets.d/snippets-<slug>.toml`):** Self-contained community or team packs installed side-by-side without overwriting your personal `snippets.toml`.
4. **Legacy JSON Fallback (`~/.config/gridlock/snippets/*.json`):** Read-only compatibility loader for existing TextMate/VS Code JSON snippet files.

All `snippets.toml` and `snippets-*.toml` files are monitored via `QFileSystemWatcher`, so edits saved inside GridLock or an external editor reload automatically.

---

## `snippets-<slug>.toml` Naming & TOML Schema

Imported and shared snippet packs use the **`snippets-<slug>.toml`** filename convention (for example, `snippets-mpi_collectives_cpp.toml`, `snippets-fortran_openmp_helpers.toml`, or `snippets-arm64_neon_asm.toml`). When `[pack]` metadata omits `slug` or `title`, GridLock derives the pack slug directly from the filename suffix after `snippets-`.

Multiline snippet bodies use TOML triple-quoted literal strings (`'''...'''`) via `tomlplusplus` so backslashes, C/Fortran format strings, and `$1` placeholders require zero escaping:

```toml
[pack]
slug = "mpi_collectives_cpp"
title = "MPI Collectives & Halo Exchange"
description = "Non-blocking MPI_Isend/Irecv and collective templates"
language = "cpp"
author = "bnorthern42"
version = "1.2.0"

[[snippet]]
name = "MPI Non-Blocking Halo Exchange"
prefix = "mpi_halo"
language = "cpp"
version = "1.2.0"
description = "Posted Irecv/Isend pair with MPI_Waitall"
enabled = true
chord = "<leader> s h"
body = '''
MPI_Request reqs[4];
MPI_Irecv(${1:recv_left}, ${2:count}, ${3:MPI_DOUBLE}, ${4:left_rank}, 0, ${5:MPI_COMM_WORLD}, &reqs[0]);
MPI_Irecv(${6:recv_right}, ${2:count}, ${3:MPI_DOUBLE}, ${7:right_rank}, 1, ${5:MPI_COMM_WORLD}, &reqs[1]);
MPI_Isend(${8:send_left}, ${2:count}, ${3:MPI_DOUBLE}, ${4:left_rank}, 1, ${5:MPI_COMM_WORLD}, &reqs[2]);
MPI_Isend(${9:send_right}, ${2:count}, ${3:MPI_DOUBLE}, ${7:right_rank}, 0, ${5:MPI_COMM_WORLD}, &reqs[3]);
MPI_Waitall(4, reqs, MPI_STATUSES_IGNORE);
$0
'''
```

### `[[snippet]]` Fields & Supported Languages

| Field | Type | Required | Description |
| :--- | :--- | :--- | :--- |
| `name` | `string` | Recommended | Human-readable display title shown in `Preferences -> Snippets`, the completion popup, the **Which-Key** popup, and snippet hover cards. |
| `prefix` | `string` | **Yes** | Autocomplete trigger token typed in the editor (for example `mpi_halo` or `neon_fmla`). |
| `language` | `string` | Recommended | Scope key: `"cpp"` (also matches `"c"`), `"fortran"`, `"lua"`, `"x86_asm"`, `"arm_asm"`, `"markdown"`, or `"all"`. |
| `version` | `string` | Optional | Semantic version string (default `"1.0.0"`), used by pack update comparison (`New` vs `Update v1.0 -> v1.2`). |
| `description` | `string` | Optional | Concise explanation displayed in the completion preview drawer and hover card. |
| `enabled` | `bool` | Optional | Enables or disables the snippet without deleting it from `snippets.toml` (default `true`). |
| `chord` | `string` | Optional | Multi-stroke **Which-Key** sequence (for example `"<leader> s h"` or `"Ctrl+K s"`) registered automatically in the **Which-Key** popup. |
| `body` | `string` | **Yes** | Multiline template body (`'''...'''`) using TextMate/LSP tab-stop placeholders. |

### Placeholder Syntax

- `$1`, `$2`, ... : Tab-stop cursor positions visited in ascending order via `Tab` (and backward via `Shift+Tab`).
- `${1:default}` : Tab-stop with pre-selected default text. Repeating `$1` anywhere in `body` mirrors live edits across all occurrences inside a single atomic `EditHistory` undo group.
- `${2|static,dynamic,guided|}` : Choice placeholder initialized to the first option.
- `$0` : Final cursor exit position (exits the active snippet session; `Esc` or clicking outside cancels early).
- `\$` : Escaped literal `$` character.

---

## In-Editor Completion Preview Drawer & Floating Snippet Hover Card

When typing in `SourceCodeView` or triggering completion (`Ctrl+Space`), matching snippets appear alongside `clangd` and `fortls` symbols inside `LspCompletionPopup`:

- **Side-by-Side Completion Preview Drawer:** Selecting any snippet or symbol displays an attached preview drawer showing the snippet's human name, trigger badge, language, version, source pack, description, and syntax-highlighted expanded code preview (or `completionItem/resolve` documentation for LSP symbols). Toggle the drawer at any time with **`Ctrl+Q`** or the info icon button. The drawer automatically positions to the right, left, or vertically below/above `LspCompletionPopup` so the two cards never overlap.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/lsp_completion_preview_drawer-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/lsp_completion_preview_drawer-light.png">
  <img alt="In-editor LSP completion popup with attached side-by-side snippet preview drawer" src="screenshots/lsp_completion_preview_drawer-dark.png">
</picture>

- **Floating Snippet Hover Preview:** Hovering over a snippet prefix in the editor (when no completion or diagnostic popup is active) or hovering a snippet entry inside the **Which-Key** (`<leader> s`) chord popup displays a non-activating rounded preview card with full syntax highlighting.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/snippet_hover_card-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/snippet_hover_card-light.png">
  <img alt="Floating SnippetHoverCard showing syntax-highlighted ARMv8 NEON snippet preview" src="screenshots/snippet_hover_card-dark.png">
</picture>

---

## Managing Snippets, Duplicate Triggers & Trigger Remapping (`Preferences -> Snippets`)

Open **`Edit -> Preferences -> Snippets`** (`Ctrl+,`) to manage templates across two tabs:

### 1. Installed Snippets Tab

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/prefs_snippets_installed-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/prefs_snippets_installed-light.png">
  <img alt="Preferences Snippets Installed Snippets tab showing x86/ARM/MPI templates, trigger editor, and syntax-highlighted previews" src="screenshots/prefs_snippets_installed-dark.png">
</picture>

- **Filter & Toggle:** Filter by scope (`All Scopes`, `Global`, `Workspace`, `Imported Packs`, or `Duplicate Triggers Only`), language (`All Languages`, `C / C++`, `Fortran`, `Lua`, `x86_asm`, `arm_asm`, `Markdown`), or search keyword, and check/uncheck the **On** column to enable or disable individual snippets immediately.
- **Change Any Trigger Prefix:** Select any snippet (Global, Workspace, or Imported Pack), edit **Trigger Prefix**, and click **Save Trigger & Snippet** (or **Apply** / **OK**) to update its trigger keyword in-place without leaving duplicate ghost entries behind.
- **Duplicate Snippets & Conflict Resolution:**
  - Click **Duplicate** to clone an existing template with an automatically generated unique trigger (`<prefix>_2`, `<prefix>_3`, ...) and immediate focus on **Trigger Prefix**.
  - Whenever two enabled snippets share the same `(language, prefix)` trigger (for example, across two imported packs), GridLock flags both rows with `[dup]`, displays a live conflict notice naming the conflicting pack/scope, and provides a one-click **Make Unique** button.
- **Direct Editor Tab:** Click **Open snippets.toml in Editor** to edit `~/.config/gridlock/snippets.toml` or `.gridlock/snippets.toml` directly inside a GridLock editor tab.

### 2. Import Snippet Packs Tab

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/prefs_snippets_import-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/prefs_snippets_import-light.png">
  <img alt="Preferences Snippets Import Snippet Packs tab showing multi-pack Git repository discovery, editable metadata, and syntax-highlighted template preview" src="screenshots/prefs_snippets_import-dark.png">
</picture>

GridLock's multi-forge pack importer fetches, validates (`tomlplusplus` schema check requiring at least one valid `[[snippet]]` with non-empty `prefix` and `body`), previews, and atomically installs `snippets-<slug>.toml` packs from:

- **GitHub (`github.com`):** Repository URLs (`https://github.com/<owner>/<repo>[/tree/<branch>/<dir>]`) scanned via the recursive Git Trees API (with automatic shallow `git clone` fallback), file blob URLs (`/blob/<branch>/.../snippets-<slug>.toml`), `github:<owner>/<repo>` shorthand, and `raw.githubusercontent.com` links.
- **GitLab (`gitlab.com` & self-hosted GitLab):** Repository URLs (`https://gitlab.com/<group>/<repo>[/-/tree/<branch>/<dir>]`) scanned via `/api/v4/projects/<id>/repository/tree?recursive=true`, blob URLs (`/-/blob/<branch>/.../snippets-<slug>.toml`), and `/-/raw/` links.
- **Codeberg (`codeberg.org`):** Repository URLs (`https://codeberg.org/<owner>/<repo>[/src/branch/<branch>/<dir>]`) scanned via `/api/v1/repos/<owner>/<repo>/git/trees/<branch>?recursive=1`, file URLs, and `/raw/` links.
- **Gitea / Forgejo (Self-Hosted Instances):** Repository URLs (`https://<host>/<owner>/<repo>[/src/branch/<branch>/<dir>]`), file URLs, and `/raw/` links.
- **Custom Git Repositories (HTTPS / SSH / Local):** Any `.git`, `git@host:org/snippets.git`, `ssh://`, or `file://` URL via shallow `git clone --depth 1 --single-branch`, recursively scanning the working tree (excluding `.git/`) for all `snippets-*.toml` files (with `.gridlock/snippets.toml` / `snippets.toml` fallback).
- **GitHub Gist (`gist.github.com`):** Single-file or multi-file Gists (`https://gist.github.com/<user>/<gist_id>`), surfacing every `snippets-*.toml` (or `*.toml`) file in the Gist.
- **Pastebin (`pastebin.com`):** `https://pastebin.com/<paste_id>` and `https://pastebin.com/raw/<paste_id>`.

---

## Creating & Publishing Your Own Snippet Repository

You can publish a single `snippets-<slug>.toml` Gist or host a multi-pack Git repository for your research lab, HPC team, or the wider community:

1. **Create a Git Repository (GitHub, GitLab, Codeberg, Gitea/Forgejo, or SSH Git):**
   Organize one or more `snippets-<slug>.toml` files at the root or in subdirectories:
   ```text
   my-hpc-snippets/
     README.md
     snippets-mpi_collectives_cpp.toml
     snippets-fortran_openmp.toml
     asm/
       snippets-arm64_neon_asm.toml
       snippets-x86_avx2_asm.toml
   ```
2. **Copy-Pasteable `snippets-<slug>.toml` Starter Template:**
   ```toml
   [pack]
   slug = "arm64_neon_asm"
   title = "ARMv8-A NEON & SVE Vector Microkernels"
   description = "AArch64 AAPCS64 frame prologues and ASIMD float64 vector loops"
   language = "arm_asm"
   author = "your_handle"
   version = "1.0.0"

   [[snippet]]
   name = "ARMv8 NEON FMLA Stencil"
   prefix = "neon_fmla"
   language = "arm_asm"
   version = "1.0.0"
   description = "AArch64 ASIMD 2x float64 fmla vector accumulate"
   enabled = true
   chord = "<leader> s n"
   body = '''
   1:
       ld1   {v0.2d}, [${1:x0}], #16
       ld1   {v1.2d}, [${2:x1}], #16
       fmla  v2.2d, v0.2d, v1.2d
       subs  ${3:x2}, ${3:x2}, #2
       b.gt  1b
   $0
   '''
   ```
3. **Import & Update in One Click:**
   Paste your repository URL into **`Preferences -> Snippets -> Import Snippet Packs`**, click **Fetch & Preview**, select the packs you want (`Select All` or individual checkboxes), optionally customize `[pack]` metadata or triggers, and click **Install Selected Packs**. GridLock records the origin URL, relative path, and Git ref inside `[pack]` so teammates can pull future version bumps via **Update** in the Installed Packs table.

## See Also

- [Preferences Reference](Preferences)
- [Keyboard Shortcuts and Quick Reference](Keyboard-Shortcuts-and-Reference)
- [Vim Modal Editing](Vim-Modal-Editing)
- [Lua Scripting API Reference](Lua-API)
