# Creating and Sharing Custom GridLock Distributions

Because GridLock loads `<global_config_dir>/init.lua` and exposes `<global_config_dir>/lua/` on Lua's `package.path`, you can package a complete, portable configuration repository containing settings, themes, snippet packs, keybindings, and optional plugins. Teammates or cluster users can clone your repository directly into their GridLock configuration directory just like a Doom Emacs or Neovim distribution.

For the complete `gridlock.*` function reference and list of supported setting keys, see [Global `init.lua` Configuration Reference](Init-Lua).

## Recommended Directory Layout

Keep everything self-contained inside one Git repository root that maps directly to `<global_config_dir>`:

```text
my-gridlock-distro/
├── init.lua               # Entry point loaded by GridLock on startup
├── lua/
│   ├── settings.lua       # Editor, debugger, UI, and terminal preferences
│   ├── keybindings.lua    # Global shortcuts and leader/Emacs chords
│   └── plugins.lua        # Plugin ID toggles and local plugin paths
├── themes/
│   └── cluster_dark.yaml  # Optional Base16 YAML, Vim (.vim), or Emacs (*-theme.el) themes
├── snippets/
│   └── mpi_kernels.toml   # Optional TOML/JSON snippet packs
├── plugins/
│   └── README.md          # Optional distro-local C99 (.so/.dylib/.dll) or Lua plugins
└── README.md              # Distribution overview, screenshots, and install steps
```

## Step 1: Start From a Clean `init.lua`

Always use relative paths (or build from the read-only `gridlock.config_dir` string) so your distribution works regardless of username, operating system, or `--config-dir` overrides.

```lua
-- init.lua
gridlock.log("info", "Booting custom GridLock distribution from " .. gridlock.config_dir)

require("settings")
require("keybindings")
require("plugins")
```

Because `package.path` includes both `<config_dir>/?.lua` and `<config_dir>/lua/?.lua`, `require("settings")` automatically resolves `lua/settings.lua`.

## Step 2: Bundle Themes

You can activate any built-in GridLock theme directly with `gridlock.theme("<id>")`, or bundle external color schemes under `themes/` and import them with `gridlock.import_theme(...)`.

- **Supported formats (experimental static importer):** Base16 YAML (`*.yaml`/`*.yml`), Vim color schemes (`*.vim`), and Emacs themes (`*-theme.el`).
- **Static parsing and contrast safety:** `ThemeImporter` parses tokens statically without running Vimscript, Emacs Lisp, or external interpreters, auto-derives missing UI surfaces, and runs WCAG `>= 4.5` contrast normalization before saving the theme under `<config_dir>/themes/` with a canonical `imported_<slug>` ID.

```lua
-- Bundle and activate a custom Base16 YAML theme
if gridlock.import_theme("themes/cluster_dark.yaml") then
  gridlock.theme("imported_cluster_dark")
else
  -- Fall back cleanly to a built-in theme if import fails
  gridlock.theme("tokyo_night")
end
```

## Step 3: Bundle Snippets and Keybindings

### Snippets

Place one or more `.toml` (or legacy `.json`) snippet files under `snippets/` and register either individual files or the entire directory:

```toml
# snippets/mpi_kernels.toml
[pack]
slug = "distro_mpi"
title = "Distribution MPI Snippets"

[[snippet]]
prefix = "mpiinit"
name = "MPI Init/Finalize Skeleton"
language = "cpp"
description = "Initialize MPI communicator, query rank/size, and finalize."
body = '''
MPI_Init(&argc, &argv);
int rank = 0, size = 1;
MPI_Comm_rank(MPI_COMM_WORLD, &rank);
MPI_Comm_size(MPI_COMM_WORLD, &size);
${1:// parallel work}
MPI_Finalize();
'''
```

Register it in `init.lua` or `lua/settings.lua`:

```lua
gridlock.snippets("snippets")
```

### Keybindings

Organize custom shortcuts and multi-stroke chords inside `lua/keybindings.lua`. Use `"leader"`, `"normal"`, `"vim"`, or `"emacs"` for modal chords surfaced in `WhichKeyPopup` (`KeySequenceDispatcher`), and `"global"` for standard `ShortcutManager` bindings:

```lua
-- lua/keybindings.lua
gridlock.keymap("leader", "<leader> r c", "actionReloadInitLua")
gridlock.keymap("leader", "<leader> o c", "actionOpenOrCreateInitLua")
gridlock.keymap("leader", "<leader> p", "actionPreferences")
gridlock.keymap("global", "Ctrl+Alt+P", "actionPreferences")
```

If a chord collides with an existing shortcut or an earlier binding in your distribution, GridLock logs a conflict warning to the console without failing startup.

## Step 4: Bundle Plugins

Keep plugin configuration inside `lua/plugins.lua`. You can toggle already-installed plugins by canonical ID or load distro-local plugin binaries placed under `plugins/`:

```lua
-- lua/plugins.lua

-- Disable an installed plugin globally by ID
gridlock.plugin("com.example.unused_plugin", { enabled = false })

-- Load a distro-local plugin binary (resolved under <config_dir>/ then <config_dir>/plugins/)
gridlock.plugin("plugins/libsparse_matrix_viz.so", { enabled = true })
```

Notes for portable distributions:

- Native C99 shared libraries (`.so` on Linux, `.dylib` on macOS, `.dll` on Windows) are architecture- and OS-specific. If you distribute native plugins across heterogeneous clusters, consider shipping build instructions or a small build script in `plugins/README.md` instead of committing prebuilt binaries.
- If a declared plugin path is missing on a user's machine (for example before they build optional native plugins), `gridlock.plugin(...)` logs a warning and returns `false` without aborting startup.

## Step 5: Test Safely in Isolation

Never test an unfinished distribution directly over your personal `~/.config/gridlock` directory. Launch GridLock against your repository clone using `--config-dir`:

```bash
# Test your distribution in complete isolation
gridlock --config-dir /path/to/my-gridlock-distro

# Verify safe-mode bypass works cleanly
gridlock --config-dir /path/to/my-gridlock-distro --no-init-lua
```

While GridLock is running:

1. Check the console output for any `[init.lua] Warning:` or `[init.lua] Error:` messages (unknown setting keys, type mismatches, missing paths, or keymap collisions).
2. Edit a setting or chord in your repo and run **Tools -> Reload init.lua** (or `Ctrl+Shift+P` -> **`Reload init.lua`**) to verify your distribution reloads cleanly and idempotently without restarting.
3. Verify that **Edit -> Preferences** reflects your settings and that your bundled snippets appear in editor completion.

## Step 6: Package and Share

Publish your directory as a Git repository with clear install and uninstall steps in `README.md`.

### Installing a Distribution (Linux Example)

Try the distribution in an isolated directory first without moving your personal configuration:

```bash
git clone https://example.org/you/my-gridlock-distro.git ~/src/my-gridlock-distro
gridlock --config-dir ~/src/my-gridlock-distro
```

Once verified, close GridLock, back up any existing `~/.config/gridlock` to a timestamped path that does not already exist (avoiding nested backup directories), and clone or symlink the repository into `~/.config/gridlock`:

```bash
# 1. Close GridLock first, then back up existing config to an unused path
BACKUP="$HOME/.config/gridlock.bak-$(date +%Y%m%d-%H%M%S)"
if [ -e ~/.config/gridlock ] || [ -L ~/.config/gridlock ]; then
  mv ~/.config/gridlock "$BACKUP"
fi

# 2a. Clone directly into the config directory
git clone https://example.org/you/my-gridlock-distro.git ~/.config/gridlock

# -- OR --
# 2b. Keep the repo elsewhere and symlink it
ln -s ~/src/my-gridlock-distro ~/.config/gridlock
```

On macOS, target `~/Library/Preferences/gridlock`; on Windows, target `%LOCALAPPDATA%\gridlock`.

### Updating a Distribution

```bash
# Update a cloned or symlinked distribution and reload live via Tools -> Reload init.lua
git -C ~/.config/gridlock pull --ff-only
```

### Uninstalling and Restoring Your Backup

Close GridLock before restoring. Verify that your backup exists first, move the active distribution profile or symlink aside to an unused name (do not run `rm -rf` before verifying the backup), and then restore the backup:

```bash
BACKUP="$HOME/.config/gridlock.bak-YYYYMMDD-HHMMSS"  # replace with your actual backup path
test -d "$BACKUP" || { echo "Backup not found: $BACKUP"; exit 1; }

# Preserve the active distribution directory or symlink under an unused name
if [ -e ~/.config/gridlock ] || [ -L ~/.config/gridlock ]; then
  mv ~/.config/gridlock "$HOME/.config/gridlock.distro-old-$(date +%Y%m%d-%H%M%S)"
fi

mv "$BACKUP" ~/.config/gridlock
```

Open GridLock and confirm your settings and plugins are restored before deleting the `.distro-old-*` directory manually.

## Minimal Complete Example

Copy these two files into a fresh directory and launch `gridlock --config-dir <dir>` to verify end-to-end loading.

### `init.lua`

```lua
-- Minimal portable GridLock distribution entry point
gridlock.log("info", "Starting HPC distribution from " .. gridlock.config_dir)

gridlock.theme("tokyo_night")

gridlock.settings({
  editor = {
    vim_mode = true,
    relative_line_numbers = true,
    leader_key = "Space",
    what_key_delay_ms = 250,
    show_edge_column = true,
    edge_column = 100,
    show_edge_column_shadow = true,
    lsp_completion_min_chars = 3,
    inlay_hints = true,
    semantic_highlighting = true,
  },
  debugger = {
    auto_focus_stopped_rank = true,
    default_disassembly_mode = "cfg",
  },
  behavior = {
    confirm_quit = false,
  },
  logging = {
    terminal_log_level = "warn",
  },
})

require("keybindings")
```

### `lua/keybindings.lua`

```lua
-- Distribution keybindings loaded via require("keybindings")
gridlock.keymap("leader", "<leader> r c", "actionReloadInitLua")
gridlock.keymap("leader", "<leader> o c", "actionOpenOrCreateInitLua")
gridlock.keymap("leader", "<leader> ,", "actionPreferences")
gridlock.keymap("leader", "<leader> :", "actionCommandPalette")
```
