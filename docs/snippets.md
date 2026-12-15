# Snippets, Live Templates & Multi-Forge Pack Importer (`snippets.toml`)

GridLock provides a human-editable TOML snippet and live-template system for C, C++, Fortran, OpenMP, MPI, and Lua workflows, complete with `Tab` / `Shift+Tab` placeholder navigation, duplicate-trigger detection, one-click trigger renaming, and multi-forge pack imports.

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

Imported and shared snippet packs use the **`snippets-<slug>.toml`** filename convention (for example, `snippets-mpi_collectives_cpp.toml` or `snippets-fortran_openmp_helpers.toml`). When `[pack]` metadata omits `slug` or `title`, GridLock derives the pack slug directly from the filename suffix after `snippets-`.

Multiline snippet bodies use TOML triple-quoted literal strings (`'''...'''`) via `tomlplusplus` so backslashes, C/Fortran format strings, and `$1` placeholders require zero escaping:

```toml
[pack]
slug = "mpi_collectives_cpp"
title = "MPI Collectives & Halo Exchange"
description = "Non-blocking MPI_Isend/Irecv and collective templates"
language = "cpp"
author = "bnorthern42"
version = "1.0.0"

[[snippet]]
name = "Non-Blocking Halo Exchange"
prefix = "mpi_halo"
language = "cpp"
version = "1.0.0"
description = "Posted Irecv/Isend pair with Waitall"
enabled = true
body = '''
MPI_Request reqs[4];
MPI_Irecv(${1:recv_left}, ${2:count}, ${3:MPI_DOUBLE}, ${4:left_rank}, 0, ${5:MPI_COMM_WORLD}, &reqs[0]);
$0
'''
```

### Placeholder Syntax

- `$1`, `$2`, ... : Tab-stop cursor positions visited in ascending order via `Tab` (and backward via `Shift+Tab`).
- `${1:default}` : Tab-stop with pre-selected default text. Repeating `$1` anywhere in `body` mirrors live edits across all occurrences.
- `${2|static,dynamic,guided|}` : Choice placeholder initialized to the first option.
- `$0` : Final cursor exit position (exits the active snippet session; `Esc` cancels early).
- `\$` : Escaped literal `$` character.

---

## Managing Snippets, Duplicate Triggers & Trigger Remapping (`Preferences -> Snippets`)

Open **Preferences -> Snippets** to manage templates across two tabs:

### 1. Installed Snippets Tab

- **Filter & Toggle:** Filter by scope (`All Scopes`, `Global`, `Workspace`, `Imported Packs`, or `Duplicate Triggers Only`), language (`All`, `C / C++`, `Fortran`, `Lua`), or search keyword, and check/uncheck the **On** column to enable or disable individual snippets immediately.
- **Change Any Trigger Prefix:** Select any snippet (Global, Workspace, or Imported Pack), edit **Trigger Prefix**, and click **Save Trigger & Snippet** (or **Apply** / **OK**) to update its trigger keyword in-place without leaving duplicate ghost entries behind.
- **Duplicate Snippets & Conflict Resolution:**
  - Click **Duplicate** to clone an existing template with an automatically generated unique trigger (`<prefix>_2`, `<prefix>_3`, ...) and immediate focus on **Trigger Prefix**.
  - Whenever two enabled snippets share the same `(language, prefix)` trigger (for example, across two imported packs), GridLock flags both rows with `[dup]`, displays a live conflict notice naming the conflicting pack/scope, and provides a one-click **Make Unique** button.
- **Direct Editor Tab:** Click **Open snippets.toml in Editor** to edit `~/.config/gridlock/snippets.toml` or `.gridlock/snippets.toml` directly inside a GridLock editor tab.

### 2. Import Snippet Packs Tab

GridLock's multi-forge pack importer fetches, validates (`tomlplusplus` schema check requiring at least one valid `[[snippet]]` with non-empty `prefix` and `body`), previews, and atomically installs `snippets-<slug>.toml` packs from:

- **GitHub (`github.com`):** Repository URLs (`https://github.com/<owner>/<repo>[/tree/<branch>/<dir>]`) scanned via the recursive Git Trees API (with automatic shallow `git clone` fallback), file blob URLs (`/blob/<branch>/.../snippets-<slug>.toml`), `github:<owner>/<repo>` shorthand, and `raw.githubusercontent.com` links.
- **GitLab (`gitlab.com` & self-hosted GitLab):** Repository URLs (`https://gitlab.com/<group>/<repo>[/-/tree/<branch>/<dir>]`) scanned via the Repository Tree API (`/api/v4/projects/<id>/repository/tree?recursive=true`), blob URLs (`/-/blob/<branch>/.../snippets-<slug>.toml`), and `/-/raw/` links.
- **Codeberg (`codeberg.org`):** Repository URLs (`https://codeberg.org/<owner>/<repo>[/src/branch/<branch>/<dir>]`) scanned via `/api/v1/repos/<owner>/<repo>/git/trees/<branch>?recursive=1`, file URLs (`/src/branch/<branch>/.../snippets-<slug>.toml`), and `/raw/` links.
- **Gitea / Forgejo (Self-Hosted Instances):** Repository URLs (`https://<host>/<owner>/<repo>[/src/branch/<branch>/<dir>]`), file URLs (`/src/branch/<branch>/.../snippets-<slug>.toml`), and `/raw/` links.
- **Custom Git Repositories (HTTPS / SSH / Local):** Any `.git`, `git@host:org/snippets.git`, `ssh://`, or `file://` URL via shallow `git clone --depth 1 --single-branch`, recursively scanning the working tree (excluding `.git/`) for all `snippets-*.toml` files (with `.gridlock/snippets.toml` / `snippets.toml` fallback).
- **GitHub Gist (`gist.github.com`):** Single-file or multi-file Gists (`https://gist.github.com/<user>/<gist_id>` or `https://gist.github.com/<gist_id>`), surfacing every `snippets-*.toml` (or `*.toml`) file in the Gist.
- **Pastebin (`pastebin.com`):** `https://pastebin.com/<paste_id>` and `https://pastebin.com/raw/<paste_id>` (prompting for a pack slug when omitted from `[pack]`).

### Multi-Pack Repository & Gist Layouts

A single Git repository or multi-file GitHub Gist can host an entire collection of language- or domain-specific packs side-by-side:

```text
hpc-snippets/
  snippets-cpp_mpi.toml
  snippets-fortran_omp.toml
  asm/
    snippets-arm_neon.toml
    snippets-avx2_kernels.toml
```

When you paste the repository or Gist URL into **Preferences -> Snippets -> Import Snippet Packs** and click **Fetch & Preview**:

- GridLock discovers every `snippets-*.toml` pack in the tree (disambiguating duplicate filenames across subdirectories automatically and isolating any malformed TOML file without blocking valid packs).
- Use the **Discovered Snippet Packs** master list checkboxes (or **Select All** / **Select None**) to pick which packs to install. Each row shows its slug/file, title, language(s), author/version, snippet count, and status (`New`, `Update v1.0 -> v1.2`, or `Invalid TOML`).
- Click any pack row to inspect and edit its `[pack]` metadata (`Title`, `Slug`, `Author`, `Version`, `Description`), double-click any **Trigger (Editable)** cell to customize triggers, and inspect the syntax-highlighted template preview. Edits are preserved as you switch between packs.
- Click **Install Selected Packs (N)** to write each checked pack atomically into `snippets.d/snippets-<slug>.toml` (recording `sourceUrl`, `relativePath`, `forgeType`, `gitRef`, and `installedAt` in `[pack]` so one-click **Update** re-fetches the matching pack cleanly), or click **Merge Selected Into snippets.toml** to append/update selected templates directly into your personal or workspace `snippets.toml`.
