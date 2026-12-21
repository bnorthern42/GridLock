# CLI Batch Mode & Model Context Protocol (MCP) Server

GridLock supports non-interactive headless verification for CI/CD pipelines (`gridlock --batch`) and a JSON-RPC 2.0 **Model Context Protocol (MCP)** server over `stdio` (`gridlock --mcp-stdio`) or localhost-only (`127.0.0.1`) HTTP / Server-Sent Events (SSE). Both run within GridLock's single-host `<= 256` MPI rank scope and initialize cleanly under `QT_QPA_PLATFORM=offscreen` without opening GUI windows.

---

## 0. General Launch & Automation CLI Flags (Canonical Reference)

This guide is the single authoritative reference for GridLock's CLI flags across interactive, headless, and automation modes (`src/main.cpp`, `src/core/utils/CliParser.cpp`).

| Flag / Argument | Validation / Format | Behavior |
| :--- | :--- | :--- |
| `-v`, `--version` | none | Prints `gridlock <version>` to `stdout` and exits `0` before initializing Qt GUI plugins. |
| `-h`, `--help`, `--help-all` | none | Prints GridLock CLI options (or GridLock + Qt 6 options) and exits `0`. |
| `--config-dir <path>` | Writable directory | Overrides config root (`--config-dir` > `GRIDLOCK_CONFIG_DIR` > `GRIDLOCK_TEST_CONFIG_DIR` > `$XDG_CONFIG_HOME/gridlock`), isolating `config.toml`, `plugins/`, and `init.lua`. |
| `[target] [-- <args...>]` *(or `--args <args...>`)* | Path + trailing tokens | Loads `[target]` (ELF binary, source file, or workspace directory) and forwards `<args...>` verbatim as target program arguments. |
| `--ranks <N>` / `-np <N>` | `1..4096` (GUI) / `1..256` (headless) | Interactive parsing accepts `1..4096`, then clamps to `256` (`kMaxMpiRanks`) in toolbar, analyzers, and PMPI SHM; `--batch` and `--mcp-stdio` reject values outside `1..256` at parse time. |
| `--attach <pid>` | Positive integer `> 0` | Validated and shown as a startup status-bar message only (does not attach automatically; use **File -> Attach to Process...**). |
| `--remote <host:port>` | Host + port `1..65535` (supports `[::1]:port`) | Validated and shown as a startup status-bar message only (does not connect automatically; use **File -> Attach to Process...**). |
| `--core <file>` | Readable regular file | Validated and shown as a startup status-bar message only (does not load the core dump automatically). |
| `--session <name>` | `[A-Za-z0-9][A-Za-z0-9._-]*` (no `/` or `..`) | Restores `.gridlock/sessions/<name>.toml` on startup. |
| `--export-mi-trace <file>` | Writable file path | Captures a sanitized GDB/MI3 session transcript to `<file>`. |
| `--verify-plugin <path>` | Compiled `.so` plugin path | Loads `<path>` in-process and runs headless `PluginVerifier` checks (`major == 2`, `struct_size`, mock 2-rank lifecycle, leak check), exiting `0` on `[PASS]` or `1` on `[FAIL]`. **Verify trusted binaries only.** |
| `--no-init-lua` | none | Skips loading `<config-dir>/init.lua` in the core `InitLuaLoader` (does not disable the optional `libgridlock_lua.so` plugin host). |
| `--headless` | none | Runs under `QT_QPA_PLATFORM=offscreen` without requiring X11 or Wayland. |
| `--snapshot <file.png>` | Writable PNG path | Renders the window offscreen and saves a PNG screenshot to `<file.png>`. |
| `--test-mode` | none | Runs `GridLockAutomationRunner` against the supplied positional target. |
| `--verbose` / `--log-level <level>` | `off`, `warn`, `info`, `trace` | Adjusts terminal logging verbosity. |

For headless CI (`--batch`, `--batch-script`), MCP (`--mcp-stdio`), and developer telemetry (`--perf-hud`, `--capture-perf-hud`, `--perf-log`), see the sections below.

---

## 1. Headless CI/CD Batch Mode (`gridlock --batch`)

`gridlock --batch` runs before `QMainWindow` or theme initialization, executes composable `EventPointPipeline` rules alongside deadlock, collective, OpenMP, floating-point, and memory leak/sanitizer checks, emits structured **SARIF v2.1.0**, **JUnit XML**, or **JSON** reports, and exits with a non-zero status code whenever a failure occurs.

### CLI Flags

| Flag | Default | Description |
| :--- | :--- | :--- |
| `--batch` | off | Enable non-interactive headless verification mode (forces Qt `offscreen` platform). |
| `--target <bin>` | positional | Target executable binary path to verify. |
| `--args "<args>"` | empty | Command-line arguments passed to the target inferior. |
| `--ranks <1..256>` / `-np <N>` | `1` | Single-host MPI rank count (`1..256`). |
| `--timeout <sec>` | `30` | Maximum wall-clock execution window in seconds (`1..86400`). |
| `--pipeline <eventpoints.toml>` | none | Optional `EventPointRegistry` TOML preset of breakpoints, watchpoints, tracepoints, or catchpoints. |
| `--checks <list>` | `deadlock,mpi,openmp,fp,leaks` | Comma-separated subset (`deadlock`, `mpi`, `openmp`, `fp`, `leaks`, or `all`). |
| `--format <fmt>` | `json` | Report format: `sarif` (SARIF v2.1.0), `junit` (JUnit XML), or `json`. |
| `--output <path>` | stdout | Destination file path (`-` or omitted writes to `stdout`). |

### Exit Codes

| Code | Meaning |
| :---: | :--- |
| `0` | Target completed cleanly with zero blocking diagnostic failures. |
| `1` | CLI argument validation error, launch failure, or report export failure. |
| `2` | Diagnostic failure detected (MPI collective mismatch, sanitizer/leak finding, FP `SIGFPE`, or target crash). |
| `3` | Deadlock or hang detected (MPI deadlock/wait-cycle, OpenMP lock deadlock, or `--timeout` exceeded). |

### Example CI Invocations

```bash
# Run a 4-rank MPI verification and emit SARIF v2.1.0 for GitHub Code Scanning
gridlock --batch \
  --target ./build/solver \
  --args "--steps 50 --tol 1e-6" \
  --ranks 4 \
  --timeout 60 \
  --pipeline ./ci/eventpoints.toml \
  --checks deadlock,mpi,openmp,fp,leaks \
  --format sarif \
  --output reports/gridlock.sarif

# Emit JUnit XML for Jenkins / GitLab CI test dashboards
gridlock --batch --target ./build/stencil_test --ranks 2 --format junit --output reports/junit.xml
```

### Headless Lua Batch Mode (`gridlock --batch-script`)

`gridlock --batch-script <script.lua>` executes a standalone Lua automation script in a sandboxed, watchdog-guarded headless VM (`BatchLuaRunner`) before `QMainWindow` or theme initialization:

```bash
gridlock --batch-script ./ci/check_solver.lua --timeout 60 -- --steps 20
```

* **Script Path & Argument Passing:** `<script.lua>` must exist, be a regular file, and be readable (otherwise GridLock exits with code `1`). The path is resolved to an absolute path in Lua global `arg[0]`, and any trailing `-- <args...>` values populate `arg[1..N]`.
* **Timeout & Watchdog Guards:** `--timeout <sec>` is clamped to `1..86400` s (default `30` s). A Lua instruction hook (`LUA_MASKCOUNT` every `4096` instructions) enforces a per-turn watchdog (`5000` ms / `5,000,000` instructions default); on LuaJIT builds, the JIT engine is disabled (`luaJIT_setmode(..., LUAJIT_MODE_ENGINE | LUAJIT_MODE_OFF)`) so tight loops are deterministically interrupted. `SIGTERM` and `SIGINT` request cooperative cancellation (`requestCancel()`) and trigger RAII session teardown.
* **Exposed `batch.*` API:** `batch.build`, `batch.launch`, `batch.run`, `batch.continue`, `batch.stop`, `batch.exit([code])`, `batch.on_break(location, callback [, opts])`, plus I/O helpers.
* **Exit & Result Handling:** Returns `0` when the script finishes cleanly, `1` on invalid/unreadable scripts, VM allocation failure, or Lua syntax/runtime errors, and `code` directly when the script calls `batch.exit(code)` (`ok = (code == 0)`).
* **Lua Runtime Dependency:** Requires `GRIDLOCK_HAS_LUA=1`. When GridLock is compiled with `GRIDLOCK_HAS_LUA=0`, `--batch-script` prints `Lua scripting support is disabled in this build of GridLock (GRIDLOCK_HAS_LUA=0).` to `stderr` and exits with code `1`.

---

## 2. Core Model Context Protocol (MCP) Server

GridLock's core MCP server (`McpServerHost`, `McpToolRegistry`) bridges AI coding agents and automation clients to `IBackendCoordinator`, `DeadlockAnalyzer`, `MpiCollectiveAnalyzer`, `MpiQueueAnalyzer`, `OmpConcurrencyAnalyzer`, and `FloatingPointDiagnostics` over **JSON-RPC 2.0**.

### Transport Modes

1. **Headless `stdio` (`gridlock --mcp-stdio`)**:
   - Launches before `ThemeManager` or `MainWindow` construction and serves newline-delimited JSON-RPC (`NDJSON`) as well as `Content-Length` framed messages over `stdin` / `stdout` (diagnostics stay on `stderr`).
   - Optionally attach a target binary and single-host rank count (`1..256`) at startup:
     ```bash
     # Safe read-only inspection (default)
     gridlock --mcp-stdio --target ./build/collective_mismatch --ranks 2

     # Explicit opt-in for execution-mutating tools
     gridlock --mcp-stdio --mcp-allow-write --target ./build/solver --ranks 4
     ```
2. **Opt-In Localhost SSE (`127.0.0.1`) inside the IDE**:
   - Disabled by default. Enable via **`Tools -> Enable Localhost MCP Server (127.0.0.1 SSE)`** or **`Preferences -> Debugger -> Enable Localhost MCP Server (127.0.0.1 SSE)`** (default port `7331`, configurable `1024..65535`).
   - Exposes `GET /sse` (Server-Sent Events stream emitting `event: endpoint` + `event: message`), `POST /message?sessionId=<id>`, `POST /mcp`, `GET /discover`, and `GET /health`.

### Protocol Discovery & Lifecycle

GridLock supports both classic stateful MCP handshakes and stateless discovery:

* `initialize` + `notifications/initialized` (negotiates `protocolVersion`, returns `serverInfo` and `capabilities`)
* `server/discover` (stateless single-shot discovery returning `capabilities`, `accessMode`, `maxRanks`, `tools`, and `resources`)
* `ping`, `tools/list`, `tools/call`, `resources/list`, `resources/read`

### MCP Tools

| Tool | Mode | Description |
| :--- | :---: | :--- |
| `get_session_status` | Read-only | Active engine (`gdb` / `lldb-dap`), target binary, rank counts, access mode, and deadlock/collective flags. |
| `list_ranks` | Read-only | Single-host rank table (`0..255`) with OS PID, state, source `file:line`, function, and MPI wait status. |
| `get_call_stack` | Read-only | Per-rank frames (`merged: false`) or STAT-style merged parallel prefix trie (`merged: true`, `grouping: "location" \| "function"`). |
| `evaluate_expression` | Read-only* | Evaluates expressions sanitized by `MiSanitizer`; side-effecting expressions (`=`, `++`, `--`, function calls, or `allow_side_effects: true`) require Read-Write opt-in. |
| `list_variables` | Read-only | Cached local variables for a rank annotated with `[NaN]`, `[±Inf]`, `[SUBNORMAL]`, and `[FP16-RANGE]`/`[BF16-TRUNC]` diagnostics. |
| `set_breakpoint` | **Read-Write** | Install a `file:line` or symbolic breakpoint with optional condition and rank filter. |
| `remove_breakpoint` | **Read-Write** | Remove an installed `file:line` or symbolic breakpoint. |
| `step_execution` | **Read-Write** | Dispatch `continue`, `step_over`, `step_into`, or `pause` (surfaces collective single-rank resume warnings). |
| `get_mpi_diagnostics` | Read-only | Deadlock alerts, wait-for cycles, collective alignment groups, message queues, semantic validation, and RMA epoch audits. |
| `get_openmp_state` | Read-only | OpenMP teams, thread/task/ICV counts, barrier stragglers, and AB-BA lock/critical deadlock findings. |
| `list_loaded_plugins` | Read-only | Lists loaded C99 and Lua plugins (`kind`, `abi_version`, `enabled`) along with their registered `mcp_tools` and `mcp_resources`. |

### Plugin MCP Extensions (C99 & Lua)

Both native C99 plugins (`host->mcp` in `include/gridlock/plugin_mcp_api.h`, ABI v2.1 `0x00020001u`, `MAJOR == 2` with `12` trailing `_reserved` pointer slots per vtable) and Lua scripts (`gl.mcp.*` in `libgridlock_lua.so`) can register custom MCP tools (`plugin.<plugin_id>.<name>`) and resources (`gridlock://plugin/<plugin_id>/<uri_suffix>`):

* **Namespace & Caps:** Plugin tools cannot shadow core tools; each plugin is capped at `32` tools, `32` resources, and `256 KiB` per serialized output payload.
* **Read-Only Default:** Plugin tools with `read_only = false` (`0` in C99) are rejected with `-32003` (`PermissionDenied`) unless MCP Read-Write mode is explicitly enabled.
* **Automatic Cleanup & Local Recompile:** Unloading, disabling, or hot-reloading a plugin automatically unregisters all of its MCP tools and resources. After updating GridLock, click **Reload / Recompile** in **Preferences -> Plugins** to rebuild local `.c` plugin sources against current ABI `v2.x` (`v2.1`) headers and reload all plugins.

### MCP Resources

| Resource URI | MIME Type | Contents |
| :--- | :---: | :--- |
| `gridlock://session/summary` | `application/json` | Session metadata, engine status, access mode, and full per-rank state list. |
| `gridlock://mpi/queues` | `application/json` | Posted receives, unexpected messages, active sends, open `MPI_Request` count, collective validation, and RMA epochs/findings. |
| `gridlock://openmp/teams` | `application/json` | Nested OpenMP teams, barrier waiters, straggler findings, and lock/critical deadlocks. |
| `gridlock://diagnostics/report` | `application/json` | Consolidated snapshot combining session summary, ranks, MPI diagnostics, and OpenMP concurrency state. |

### Security Guardrails

* **Loopback-Only Binding:** The HTTP/SSE host binds strictly to `127.0.0.1` (`QHostAddress::LocalHost`) and rejects any non-loopback peer connection. No external network interfaces or cluster orchestration endpoints are exposed.
* **Read-Only by Default:** Execution-mutating tools (`set_breakpoint`, `remove_breakpoint`, `step_execution`, and side-effecting `evaluate_expression`) return JSON-RPC error `-32003` (`PermissionDenied`) unless explicitly opted in via `--mcp-allow-write` or **`Preferences -> Debugger -> Allow Mutating MCP Tools (Read-Write Mode)`**.
* **Input & Size Ceilings:** All evaluated expressions pass through `MiSanitizer::isSafeUserInput()` / `MiSanitizer::sanitize()`, and HTTP request payloads are capped at `1 MiB`.

---

### EventPoints C99 Plugin API (`query_event_points` & `add_event_point`)

Native C99 plugins (ABI `v2.x`, `include/gridlock/plugin_dbg_api.h`) can inspect and register unified EventPoints via two `gridlock_dbg_api_t` vtable slots:

* **`query_event_points(void* host_ctx, gridlock_event_point_record_t* out_records, size_t max_records, size_t* out_count)`:** Copies up to `max_records` active EventPoint snapshots into caller-allocated `gridlock_event_point_record_t` structs (with caller-filled `struct_size = sizeof(gridlock_event_point_record_t)`) and writes the count to `out_count`.
* **`add_event_point(void* host_ctx, const gridlock_event_point_create_desc_t* desc, uint64_t* out_id)`:** Registers a new EventPoint from `desc` (caller-filled `struct_size = sizeof(gridlock_event_point_create_desc_t)`) and writes the assigned EventPoint ID to `out_id`.

## 3. Breakpoint `ExecuteLua` Variable & Expression Arguments

EventPoints (breakpoints, watchpoints, catchpoints, and tracepoints) with an **`ExecuteLua`** action can pass live inferior variables, expressions, registers, and literals directly into inline Lua snippets or `.lua` script files. Configure them in **Execution Control -> Actions -> Args** (or via `lua_args` in `.gridlock/workspace.toml` / `--pipeline <file.toml>`):

```toml
[[event_points.actions]]
kind = 5 # ExecuteLua
lua_mode = 1 # InlineSnippet
payload = """
local iter = ...
if args.residual > args.threshold then
  print(string.format("Rank %d iter=%d residual=%.3e u[0]=%.4f", ctx.rank, iter, args.residual, args.u0))
end
"""
lua_args = [
  { name = "residual", expression = "err" },
  { name = "u0", expression = "u[0]" },
  { name = "threshold", expression = "1e-6" },
  { name = "", expression = "step" },
]
```

* **Accepted `lua_args` Forms:** Export writes `{ name = "...", expression = "..." }` tables. Import also accepts shorthand strings parsed via `LuaArgSpec::parseArgList` (for example, `"residual=err"`).
* **Hit-Time Context:** Scripts receive `ctx` (`event_id`, `code`, `rank`, `thread_id`, `file`, `line`, `function`, `hit_count`, `timestamp_ns`, and `ctx.args`), top-level `args` (`args.<name>` and `args[1..N]`), standard Lua `arg`, and positional varargs `...`.
* **Safe Read-Only Evaluation & Coercion:** Expressions are evaluated on the hit `(rank, thread_id)` under `MiSanitizer` and read-only mutation guards, with integers, floats, booleans (including Fortran `.TRUE.`/`.FALSE.`), strings, hex pointer addresses, and error tables (`{ error = "..." }`) coerced automatically. `print(...)` and non-nil return values are routed into the EventPoint hit history and `--batch` report logs.

---

## 4. Developer Telemetry Flags

Use these GUI-mode flags when profiling frame timings or capturing performance HUD overlays (`src/core/utils/CliParser.cpp`, `src/ui/widgets/PerfHudOverlay.cpp`):

| Flag | Environment Override | Behavior |
| :--- | :--- | :--- |
| `--perf-hud` | `GRIDLOCK_PERF_HUD=1` | Shows the real-time frame-time and render-stats developer HUD overlay inside `MainWindow`. |
| `--capture-perf-hud` | `GRIDLOCK_CAPTURE_PERF_HUD=1` | Overrides automatic HUD suppression during `--snapshot`, `GRIDLOCK_SCREENSHOT_MODE=1`, or `QT_QPA_PLATFORM=offscreen` runs so screenshots include the HUD. |
| `--perf-log <path>` | *(none)* | Creates missing parent directories and appends CSV telemetry rows to `<path>`. |

**CSV Output Format:** When `<path>` does not exist or is empty, GridLock writes the header line:

```text
timestamp_ms,frame_ms,paint_ms,backend
```

Each sampled frame appends epoch milliseconds (`timestamp_ms`), `frame_ms` and `paint_ms` formatted to 3 decimal places, and the active backend label (`backend`).


See also: [User Manual: UI and Debugging](User-Manual-UI-and-Debugging), [MPI Diagnostics and HPC Analysis](MPI-Diagnostics-and-HPC-Analysis), and [OpenMP OMPD Inspector](OpenMP-OMPD-Inspector).
