# Plugin Architecture, Lifecycle & Security (ABI v2.2, Pre-1.0)

This guide documents the host-side architecture of GridLock's modular **C99 Plugin ABI v2.2** (`GRIDLOCK_PLUGIN_API_VERSION = 0x00020002u`, `GRIDLOCK_PLUGIN_ABI_MAJOR = 2`, `GRIDLOCK_PLUGIN_ABI_MINOR = 2`, entry symbol `gridlock_plugin_init`; pre-1.0 `lang`/`ide` hooks may still evolve before `1.0`) implemented under `src/core/plugins/` and `src/ui/`, including `PluginHostBridge` subsystem orchestration, `RTLD_GLOBAL` symbol visibility for C-backed LuaRocks, pre-`dlopen` global `plugins-lock.toml` and workspace SHA-256 trust gating, `--config-dir` configuration isolation, `PluginVerifier` conformance checks, and the shell-free `PluginInstaller` pipeline.

See also:
* [Plugin API v2.2 Documentation Hub](Plugin-API-Hub) ([C99 ABI](Plugin-C99-ABI) | [C++23 Guide](Plugin-CPP23-API) | [Lua / LuaJIT `gl.*` API](Lua-API))
* [Using Plugins in GridLock](Plugins) (End-User Guide)

---

## 1. C99 ABI v2.2 & Optional Lua / LuaJIT Host

Native plugins compile strictly against the pure-C99 headers in `include/gridlock/` and never include Qt 6 headers across the plugin boundary. Note that when Lua is enabled in CMake or Meson, the core library can link `liblua`/`libluajit` for the built-in `InitLuaLoader`, while the `gl.*` plugin host remains a separate plugin (`libgridlock_lua.so`).

1. **Direct Native Scientific & HPC Access (C99 & C++23):** Native plugins link directly against C, C++, and Fortran libraries (HDF5, VTK, Eigen, PETSc/MFEM) with zero FFI marshaling overhead and compiler-independent C99 ABI stability.
2. **Optional Tier-2 Lua / LuaJIT Host (`plugins/gridlock_lua/`):** Built as a regular C++23 plugin (`-Dlua=auto|enabled|disabled`) strictly against `include/gridlock/plugin_api.h`, embedding LuaJIT (`5.1`) or PUC Lua (`5.4`) and exposing idiomatic `gl.*` APIs (`gl.api`/`gl.core`, `gl.buf`, `gl.keymap`, `gl.autocmd`, `gl.dbg`/`gl.mpi`, `gl.ui`, `gl.marks`, `gl.regs`, `gl.diag`).
3. **Deterministic Subsystem Reclamation:** `PluginHostBridge` assigns every loaded plugin a dedicated `PluginBindingContext` and `gridlock_host_api_t` copy, and delegates ownership to polymorphic `IPluginSubsystem` implementations so unloading or hot-reloading automatically purges panels, floating popups, timers, keymaps, autocmds, type visualizers, rank badges, diagnostics, marks, registers, and tracked heap allocations.

---

## 2. System Architecture & `IPluginSubsystem` Ownership

```mermaid
flowchart TD
  subgraph PluginSpace["Out-of-Tree & Tier-2 Plugins (.so / .dylib / .dll & init.lua)"]
    C99["C99 / C++23 Native Plugins (gridlock_plugin_init)"]
    LUA["libgridlock_lua.so (LuaJIT / Lua 5.4 Host)"]
    SCRIPTS["~/.config/gridlock/init.lua & .gridlock/init.lua"]
    SCRIPTS --> LUA
  end

  subgraph CorePluginSubsystem["Modular Plugin Subsystem (src/core/plugins/)"]
    LDR["loader/ (PluginManager, PluginManifestParser, SHA-256 Gate, RTLD_GLOBAL)"]
    PHB["PluginHostBridge (gridlock_host_api_t v2.x + PluginBindingContext)"]
    CORE["core_api/ (CoreApiSubSystem: alloc, logs, paths, trust, defer_fn)"]
    BUF["buffers/ (BufferExtensionStore -> BufferEngine + AnchorStore extmarks)"]
    KM["keymaps/ (KeymapTrieEngine, CommandRegistry, modal/chord trie)"]
    AC["autocmds/ (AutocmdDispatcher: priority, glob, vetoable hooks)"]
    DBG["debugger/ (DebuggerExtensionRegistry, TypeVisualizerBridge, async MI)"]
    UI["ui_surfaces/ (DeclarativeUiRegistry, PluginPanelModel, PluginCanvasWidget)"]
    EX["extras/ (MarksAndRegistersStore, PluginDiagnosticsStore)"]
    PG["playground/ (PluginPlaygroundRunner, isolated /tmp C99 + Lua eval)"]
    PV["PluginVerifier (--verify-plugin & post-build conformance check)"]
    PI["PluginInstaller (shell-free QProcess Git clone/build/update)"]
  end

  subgraph WorkstationUI["Workstation UI & Config (src/ui/, src/core/)"]
    CFG["ConfigManager (--config-dir > GRIDLOCK_CONFIG_DIR > ~/.config/gridlock)"]
    COORD["GdbRankCoordinator (silent MI tokens, process_vm_readv)"]
    MW["MainWindowPlugins & MainWindowPluginSurfaces (docks, floating Qt::Tool, menus)"]
    ED["EditorTabManager & SourceCodeView (virtual buffers, extmarks, squiggles, keymaps)"]
    VDW["VariablesDockWidget & ServerRackView (type visualizers, rank badges)"]
  end

  C99 <-->|"C99 ABI v2.2 (0x00020002u)"| PHB
  LUA <-->|"C99 ABI v2.2 (0x00020002u)"| PHB
  LDR --> PHB
  LDR <--> CFG
  PHB --> CORE
  PHB --> BUF
  PHB --> KM
  PHB --> AC
  PHB --> DBG
  PHB --> UI
  PHB --> EX
  PG --> PHB
  PI --> PV
  PV -.->|"Mock 2-Rank Session"| LDR
  DBG <--> COORD
  UI --> MW
  BUF --> ED
  KM --> ED
  EX --> ED
  DBG --> VDW
```

### Subsystem Modules (`src/core/plugins/`)

| Directory / Module | Primary Classes | ABI Sub-Table & Responsibility |
| :--- | :--- | :--- |
| `loader/` | `PluginManager`, `PluginManifestParser` | Discovery across `<config-dir>/plugins/` and `<workspace>/.gridlock/plugins/`, POSIX permission & symlink checks, pre-`dlopen` SHA-256 trust gate, `QLibrary::ExportExternalSymbolsHint` (`RTLD_GLOBAL`), `STB_GNU_UNIQUE` detection, and deterministic `numericPluginId` sweep on unload/hot-reload. |
| `PluginHostBridge.{hpp,cpp}` | `PluginHostBridge`, `IPluginSubsystem` | Root `gridlock_host_api_t` v2.x factory, `PluginBindingContext` isolation, `onPluginLoaded` / `onPluginUnloading` / `clearAll` lifecycle dispatch, and `noexcept` C ABI exception firewalls. |
| `core_api/` | `CoreApiSubSystem` | `host->core`: tracked heap (`alloc_bytes`/`free_bytes`), ANSI/OSC-sanitized logging, `--config-dir`-aware config/data/workspace paths, trust queries, and cancellable GUI-thread `defer_fn` timers. |
| `buffers/` | `BufferExtensionStore` | `host->buf`: binds directly to `BufferEngine` (`PieceTable` + `AnchorStore`) for both file-backed and virtual (`gridlock://...`) buffers, 0-based line slices, cursor/selection sync, and namespaced `O(log N + K)` `AnchorStore` extmarks (gutter signs, line highlights, inline EOL virtual text). |
| `keymaps/` | `KeymapTrieEngine`, `CommandRegistry` | `host->keymap`: Command Palette & `Tools -> Plugins` command registry plus modal (`Global`, `Normal`, `Insert`, `Visual`, `Debug`) and chorded (`<leader>mr`, `C-c m r`) prefix trie. |
| `autocmds/` | `AutocmdDispatcher` | `host->autocmd`: priority-sorted, glob-filtered, and vetoable lifecycle hooks (`BufReadPost`, `BufWritePre`, `BufWritePost`, `CursorMoved`, `ModeChanged`, `BuildFinished`, `ThemeChanged`, `DebugLaunchPre`, `DebugSessionStart`, `RankStopped`, `BreakpointHit`, `FinalizeDetected`). |
| `debugger/` | `DebuggerExtensionRegistry`, `TypeVisualizerBridge` | `host->dbg`: rank telemetry, token-stripped `send_mi_async`, regex type visualizers in `VariablesDockWidget`, per-rank badges in `ServerRackView`, zero-call DWARF type/contiguous-range queries, and silent memory reads. |
| `ui_surfaces/` | `DeclarativeUiRegistry`, `PluginPanelModel`, `PluginCanvasWidget` | `host->ui`: declarative `table`, `tree`, `text`, `custom_buffer`, and `canvas` panels (bottom, right, or floating `Qt::Tool` `"popup"` dialogs with draggable header and close button), 2D draw lists, scalar heatmaps, RGBA pixel blits, click/key handlers, anchored popups, status segments, toasts, and async prompts. |
| `extras/` | `MarksAndRegistersStore`, `PluginDiagnosticsStore` | `host->marks_regs` & `host->diag`: buffer marks, named registers, and namespaced diagnostic squiggles synced to `SourceCodeView` and `BuildDiagnosticsDockWidget`. |
| `lang/` & `ide/` | `LanguageProviderRegistry`, `IdePluginSubSystem` | **ABI v2.2:** `host->lang` (highlight spans, injections, folds, outline) and `host->ide` (build providers, refactor providers, declarative LSP profiles, in-process or `TrustedProcessRunner` host-exec formatters, file-tree icons, language metadata, and compiler diagnostic parsers); automatically revoked with `destroy_user_data` prior to `dlclose()`. |
| `playground/` | `PluginPlaygroundRunner`, `PluginPlaygroundSidebarWidget` | Opt-in (`-Dplugin_playground=true`) isolated `/tmp` C99 compilation and isolated `LuaVmRuntime::evalPlaygroundScript()` evaluation with zero `~/.config/gridlock/` writes. |

---

## 3. Discovery, Trust Gating, `RTLD_GLOBAL` & Teardown Lifecycle

```mermaid
sequenceDiagram
  participant PM as PluginManager (loader/)
  participant CFG as ConfigManager (--config-dir)
  participant PHB as PluginHostBridge + IPluginSubsystems
  participant LIB as QLibrary (.so/.dylib/.dll)

  PM->>CFG: Resolve configDirectory() (--config-dir > GRIDLOCK_CONFIG_DIR > ~/.config/gridlock)
  PM->>PM: Scan global & workspace plugin dirs (reject world-writable / symlink escapes)
  PM->>PM: Compute SHA-256 & check hasGnuUniqueSymbols() before dlopen()
  alt Workspace Plugin & Untrusted SHA-256
    PM->>CFG: isWorkspacePluginTrusted(canonicalPath, sha256) -> false
    Note over PM,LIB: QLibrary::load() is NOT called (ELF .init_array never executes)
  else Trusted & Enabled
    PM->>LIB: load() with ResolveAllSymbolsHint | ExportExternalSymbolsHint (RTLD_GLOBAL)
    PM->>LIB: resolve("gridlock_plugin_init")
    PM->>PHB: makeHostApi(bindingCtx) + notify onPluginLoaded(numericPluginId)
    PM->>LIB: gridlock_plugin_init(host, &out_desc) [ScopedCallbackDepth]
    alt api_version major != 2 or Invalid struct_size / Descriptor / Duplicate ID
      PM->>PHB: onPluginUnloading(numericPluginId) -> sweep all subsystems
      PM->>LIB: unload()
    else Validation Passed
      Note over PM,LIB: Active: autocmds, keymaps, commands, panels, timers, MI replies
      PM->>PHB: bindingCtx->shuttingDown = true
      PM->>LIB: on_session_end() -> shutdown(plugin_ctx, host) [ScopedCallbackDepth]
      PM->>PHB: onPluginUnloading(numericPluginId) -> purge panels, timers, keymaps, leaks
      PM->>LIB: unload()
    end
  end
```

### Key Loader & Isolation Guarantees

* **`RTLD_GLOBAL` for Nested Native Modules:** `PluginManager` sets `QLibrary::ExportExternalSymbolsHint` (`RTLD_GLOBAL` on Linux) so Tier-2 language hosts such as `libgridlock_lua.so` export Lua VM symbols needed by native C-backed LuaRocks modules loaded via `require(...)`. Native plugins should still compile with `-fvisibility=hidden` and a `plugin.map` linker version script so only `gridlock_plugin_init` is exported and `STB_GNU_UNIQUE` symbols do not pin `dlclose()` during hot-reload.
* **Isolated Configuration (`--config-dir` & `GRIDLOCK_CONFIG_DIR`):** `ConfigManager::configDirectory()` resolves configuration in strict precedence order:
  1. `--config-dir <path>` CLI flag
  2. `GRIDLOCK_CONFIG_DIR` environment variable
  3. `GRIDLOCK_TEST_CONFIG_DIR` environment variable
  4. `~/.config/gridlock` (default)
  This redirects `config.toml`, `plugins/`, `host->core->get_config_dir()`, and `gridlock_lua` `init.lua` resolution away from user settings. It isolates configuration paths only and is not an OS security sandbox.
* **Workspace & Global SHA-256 Trust Gating:** User-global plugins are verified against their recorded `binary_sha256` in `~/.config/gridlock/plugins-lock.toml` before loading. Untrusted binaries in `<workspace>/.gridlock/plugins/` are blocked by SHA-256 before `dlopen()`, freshly compiled or recompiled `.so` binaries are never auto-trusted without explicit confirmation, manifest sync (`PluginInstaller::syncFromManifests`) requires workspace trust for workspace scopes, and untrusted `<workspace>/.gridlock/init.lua` scripts run inside `LuaVmRuntime`'s restricted read-only sandbox (blocking Git commands, raw debugger commands, MCP tool registration, `os.execute`, `os.remove`, `os.rename`, `io.popen`, and `package.loadlib`) with a `1,000,000`-instruction `lua_sethook` timeout watchdog.
* **Conformance Gate (`PluginVerifier::verifyBinary`):** Both `gridlock --verify-plugin <path.so>` and `PluginInstaller` load the native shared library in-process (`QLibrary::load`) and execute `gridlock_plugin_init` against a mock 2-rank coordinator session. It checks `gridlock_plugin_init` resolution, `GRIDLOCK_API_VERSION_MAJOR(desc.api_version) == GRIDLOCK_PLUGIN_ABI_MAJOR` (`2`), `struct_size` bounds, descriptor fields, dry-run `init -> on_session_start(2) -> on_session_end -> shutdown`, and zero leaked `alloc_bytes` allocations (`outstandingAllocBytes() == 0`). **Because native code executes during verification, only verify trusted binaries.**

---

## 4. Security Quotas & Shell-Free `PluginInstaller` Pipeline

* **Boundary Validation:** Every pointer, UTF-8 string length, PCRE2 regex (`<= 512 B`, match/recursion limits), memory read (`<= 64 MiB` with `uint64_t` wrap checks), memory write (`<= 16 MiB`), and UI payload (`<= 1 MiB`) is validated before dereferencing or execution. Every `GRIDLOCK_CALL` host callback is `noexcept` with a `try { ... } catch (...)` exception firewall.
* **Shell-Free Git Build Pipeline (`PluginInstaller` & `PluginManifest`):** `PluginInstaller` invokes `git` (with `GitCommandSafety` hardened flags and without `protocol.file.allow=always` unless explicitly permitted in trusted mode), `meson`, `ninja`, `cmake`, `make`, `c++`, `cc`, and `nm --` directly via argv (never `/bin/sh -c`) with `GIT_TERMINAL_PROMPT=0` and bounded timeouts + process-group `kill()`, supports GitHub/GitLab/Codeberg/Gitea/custom URLs, runs `PluginVerifier::verifyBinary()` before atomic `.tmp.<pid>` replacement, and records resolved 40-char commit SHAs and binary SHA-256 digests exclusively in user-global `~/.config/gridlock/plugins-lock.toml`.
