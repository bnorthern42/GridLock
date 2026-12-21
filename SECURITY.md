# Security Policy

## Supported Versions

The following table indicates which versions of GridLock currently receive security updates.

| Version | Supported | Notes |
| :--- | :---: | :--- |
| `0.18.x` (`>= 0.18.0`) | ✅ | Current `0.x` release line (`0.18.0`, best-effort pre-`1.0.0` security fixes) |
| `< 0.18.0` | ❌ | Unsupported |

> [!NOTE]
> GridLock is pre-`1.0.0` software. Security fixes target the latest `0.18.x` release line on `master` rather than backporting to older `0.17.x` or earlier snapshots.

## Plugin & Lua Sandbox Security Model (`v0.18.0`)

GridLock's modular **C99 Plugin ABI v2.1** (`0x00020001u`, binary-compatible with `v2.0`) and optional Tier-2 **Lua / LuaJIT** host (`plugins/gridlock_lua/libgridlock_lua.so`) enforce defense-in-depth boundaries so opening an untrusted project directory never executes arbitrary native or scripted code:

* **Workspace Trust Prompts (`trusted_workspaces` & `SHA-256` Allowlist):**
  * Native shared libraries inside `<workspace>/.gridlock/plugins/` are hashed (`SHA-256`) **before** `dlopen()` (so ELF `.init_array` constructors never execute) and remain blocked until explicitly approved in the user-owned `[plugins.trusted_workspace_binaries]` allowlist inside `~/.config/gridlock/config.toml`.
  * Workspace trust state (`trusted_workspaces`) is queried through `host->core->is_workspace_trusted()` (`gl.api.is_workspace_trusted()`) and persisted exclusively in user-owned configuration, never read from workspace files.
  * `PluginManager` rejects world-writable directories/binaries (`st_mode & 002`) and symlinks escaping the plugin root prior to load.
* **Lua Instruction-Count Watchdog (`lua_sethook`):** Every `lua_pcall` entry point (startup `init.lua`, commands, keymaps, autocmds, `gl.api.defer_fn` timers, async MI replies, canvas click/key handlers, and Plugin Playground evaluations) executes under a `1,000,000`-instruction `lua_sethook` timeout guard in `LuaVmRuntime`, preventing runaway or malicious infinite loops from freezing the IDE.
* **Untrusted Workspace Lua Restrictions:** When a workspace is not explicitly trusted, `<workspace>/.gridlock/init.lua` executes inside a restricted Lua environment that strips `os.execute`, `os.remove`, `os.rename`, `io.popen`, and `package.loadlib`.
* **Offline LuaRocks & Isolated Playground:** `gridlock_lua` seeds `package.path` / `package.cpath` strictly from local directories with zero network requests. The opt-in **Plugin Playground** (`-Dplugin_playground=true`) compiles C99 scratchpads in `/tmp` and evaluates Lua scripts in isolation with zero writes to `~/.config/gridlock/`.
* **Isolated Configuration (`--config-dir` & `GRIDLOCK_CONFIG_DIR`):** Developers and security researchers can test untrusted plugins or scripts in a disposable profile via `gridlock --config-dir /tmp/gl-sandbox` (`--config-dir` > `GRIDLOCK_CONFIG_DIR` > `GRIDLOCK_TEST_CONFIG_DIR` > `~/.config/gridlock`), leaving `~/.config/gridlock/` completely untouched.

## Threat Model & Scope

GridLock is an HPC-focused graphical debugger frontend for GDB (`GDB/MI`) and LLDB (`DAP`). As such, it interfaces with low-level kernel APIs, external debug servers, dynamically loaded native plugins, Lua scripts, and remote batch-scheduling systems. We consider the following attack surfaces within our threat model and actively defend against them:

* **Shell Escaping, Output Sanitization & Filesystem Safety (`v0.12.0`+):** `WorkspaceSecurityGuard` enforces POSIX single-quote shell escaping (`shellQuotePosix`) across build profiles, Trojan Source (`CVE-2021-42574`) Unicode bidi override/isolate detection in `SourceCodeView`, and ANSI/OSC/DCS/BEL escape sequence sanitization in build, plugin log, and program output panes. `SafeFileLoader` validates regular files via non-blocking POSIX `lstat`/`stat`/`fstat` (rejecting FIFOs, sockets, `/dev/zero`, and `ELOOP` symlink loops), caps text buffers at `32 MiB`, detects NUL-byte binaries, and preserves original files on write failures via atomic `QSaveFile` commits; `BufferRecoveryJournal` writes crash-recovery snapshots atomically with `0600` permissions.
* **Native C99 Plugin ABI & Shell-Free Installer (`v0.17.0`):** `PluginInstaller` executes `git` and build tools strictly via shell-free `QProcess` argument vectors (`GIT_TERMINAL_PROMPT=0`), gates installation on sandboxed `PluginVerifier::verifyBinary()`, and `PluginHostBridge` enforces PCRE2 backtracking limits, `noexcept` C ABI exception firewalls, and strict buffer/quota caps across all v2.0 sub-tables.
* **GDB/MI & DAP Telemetry Parsing (`v0.12.0`+ Hardened):** We defend against stack exhaustion, buffer overflows, regex backtracking DoS, and format string attacks from poisoned `gdbserver` / DAP outputs via strict nesting depth limits (`MiSanitizer` and `kMaxMiNestingDepth = 64` in `GdbMiParser`), `JsonRpcFramer` resynchronization on malformed `Content-Length` headers, PCRE2 match/depth/timeout guards in `WorkspaceReplaceEngine`, and bounded per-rank `RankOutputRingBuffer` backpressure under 256-rank message floods.
* **Network Side-Channel Leaks:** We actively prevent the inference of HPC payload structures (for example, sparse matrix non-zero density) via network packet timing and size analysis through `TelemetryObfuscator`.
* **Local `ptrace` & `process_vm_readv` Memory Boundaries:** We enforce strict bounds checking (`MemoryBoundsValidator`: null-page guard, natural alignment, 64-bit overflow prevention, and 64 MiB read / 16 MiB write caps) during `process_vm_readv` native kernel memory extraction and honor OS `kernel.yama.ptrace_scope` restrictions.
* **SLURM / Spack Command Injection:** We explicitly defend against arbitrary code execution by validating and escaping arguments during package queries and batch template generation.

## Reporting a Vulnerability

**DO NOT OPEN A PUBLIC GITHUB ISSUE TO REPORT A VULNERABILITY.**

If you discover a security vulnerability within GridLock, please use the GitHub Security Advisory feature. Navigate to the **Security** tab of the GridLock repository and click **Report a vulnerability** to submit a private report.

When submitting your report, you **must** include the following:
1. A fully reproducible Proof of Concept (PoC) demonstrating the exploit.
2. Exact environment details, including:
   - Your Linux distribution and Wayland compositor / X11 version.
   - The MPI implementation (for example, OpenMPI, MPICH) and version.
   - The debugger backend (for example, GDB, LLDB) and version.

Our team will evaluate the report and work with you privately to triage, patch, and properly disclose the issue.
