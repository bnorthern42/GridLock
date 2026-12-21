# Lua Debugger & MPI API (`gl.dbg` / `gl.mpi`)

Back to [Lua API Hub](Lua-API) · [Plugin API Hub](Plugin-API-Hub).

---

## 1. Debugger, Expressions, Tracepoints & Async GDB/MI

`gl.mpi` points to the exact same table as `gl.dbg`, so every debugger and multi-rank symbol below is available under both `gl.dbg.*` and `gl.mpi.*`:

| `gl.dbg` Symbol | `gl.mpi` Alias | Signature / Parameters | Callback / Return |
| :--- | :--- | :--- | :--- |
| `gl.dbg.active_rank` | `gl.mpi.active_rank` | `()` | Integer focused MPI rank ID (`0`-based). |
| `gl.dbg.rank_count` | `gl.mpi.rank_count` | `()` | Integer total rank count (`0` when idle). |
| `gl.dbg.rank_state` | `gl.mpi.rank_state` | `(rank)` (`rank`: integer) | State string (`"stopped"`, `"running"`, `"idle"`, etc.) or `nil`. |
| `gl.dbg.eval` | `gl.mpi.eval` | `(expr, [rank])` (`expr`: C/C++/Fortran expression string; `rank` defaults to `active_rank()`) | Evaluates `expr` on `rank` and returns `{ value = string, number = number\|nil, error = string\|nil }`. `number` is populated when `value` parses as a finite scalar; `error` is `nil` on `GRIDLOCK_OK`. |
| `gl.dbg.add_breakpoint` | `gl.mpi.add_breakpoint` | `(target, [opts])` (`target`: `"file.cpp:42"` or symbol `"MPI_Allreduce"`; `opts = { condition, log_expr, rank, auto_continue, on_hit = function(rank, ctx) }`) | Installs a line, symbolic (`-break-insert -f`), or non-stopping tracepoint/logpoint and returns integer `bp_id` (or `nil`). `auto_continue` defaults to `true` when `log_expr` is non-empty; `ctx = { file, line, reason, log_value }`. |
| `gl.dbg.event_points` | `gl.mpi.event_points` | `()` | Returns a 1-indexed array of all registered `EventPointRegistry` items `{ id = int, code = string, type = string, target = string, scope = string, condition = string, enabled = bool, hits = int }` across breakpoints, watchpoints, catchpoints, tracepoints, and MPI events. |
| `gl.dbg.add_event_point` | `gl.mpi.add_event_point` | `(spec)` (`{ type = "source"\|"symbolic"\|"watchpoint"\|"catchpoint"\|"tracepoint"\|"mpi"\|"timepoint", target = string, condition = string, scope = string, log = string, suspend = bool, checkpoint = bool, capture_stack = bool }`) | Registers a unified event point in `EventPointRegistry` (supporting non-stopping tracepoints, timepoints, and event-triggered CoW checkpoints) and returns the assigned integer event-point ID. |
| `gl.dbg.timepoints` | `gl.mpi.timepoints` | `()` | Returns a 1-indexed array of registered `EventPointType::Timepoint` metrics `{ id = int, code = string, start_target = string, end_target = string, samples = int, min_ms = number, avg_ms = number, max_ms = number, skew_pct = number, per_rank = { { rank = int, last_ms = number, min_ms = number, avg_ms = number, max_ms = number, samples = int }, ... } }` computed by `TimepointTracker`. |
| `gl.dbg.send_mi_async` | `gl.mpi.send_mi_async` | `(rank, mi_cmd, [cb])` | Dispatches tokenized async MI command; invokes `cb(res)` on GUI thread with `res = { ok, status, status_code, rank, raw, value, memory, begin, contents }` (leading numeric MI token stripped). Returns boolean. |
| `gl.dbg.read_register` | `gl.mpi.read_register` | `(rank, reg_name, [cb])` (e.g. `"rsp"`, `"$rsp"`, `"rip"`, `"rdi"`) | Evaluates `-data-evaluate-expression "(unsigned long long)$<reg>"`; `res.value` holds the numeric register value string when `res.ok == true`. Returns boolean. |
| `gl.dbg.read_memory` | `gl.mpi.read_memory` | `(rank, addr, byte_len, [cb])` (`addr`: hex string or integer; `byte_len <= 1 MiB`) | Issues `-data-read-memory-bytes <addr> <byte_len>`; `res.begin` holds start address, `res.contents` holds lowercase hex byte string (`2 * byte_len` chars), and `res.memory` holds raw MI memory block. Returns boolean. |
| `gl.dbg.register_type_visualizer` | `gl.mpi.register_type_visualizer` | `(opts)` (`{ id = string, type_regex = string, priority = int, format = function(v) }`) | Registers custom formatter in `VariablesDockWidget`. `v = { rank, name, expression, type, value, address }`; `format(v)` returns summary string or `{ summary = "...", children = { { name, value, type }, ... } }`. Returns boolean. |
| `gl.dbg.set_rank_badge` | `gl.mpi.set_rank_badge` | `(rank, text, [severity, tooltip])` (`severity`: `"info" \| "success" \| "warning" \| "error"`) | Overlays custom per-rank status pill on `ServerRackView`. Returns boolean. |
| `gl.dbg.clear_rank_badge` | `gl.mpi.clear_rank_badge` | `(rank)` (`rank`: integer) | Clears custom plugin badge from `rank` on `ServerRackView`. Returns boolean. |
| `gl.dbg.collectives` | `gl.mpi.collectives` | `()` | Returns a 1-indexed array of per-rank collective alignment tables `{ rank = int, in_mpi_wait = bool, collective = string, caller_file = string, caller_line = int, caller_func = string, mismatch = bool }` computed by `MpiCollectiveAnalyzer`. |
| `gl.dbg.queues` | `gl.mpi.queues` | `([rank])` (`rank`: optional 0-based integer rank filter; omit or `nil` for all ranks) | Returns `{ posted_recvs = {...}, unexpected = {...}, active_sends = {...}, open_requests = {...}, diagnostics = {...} }` from `MpiQueueAnalyzer` (`libgridlock_pmpi.so` POSIX SHM sidecar + `MPIR` queue tables), flagging tag/partner mismatches and overwritten or orphaned `MPI_Request` handles. |

> **Event-Point Hit Actions:** You can trigger external `.lua` script files (**Script File** + `Browse...`) or **Inline Code** snippets directly on breakpoint, watchpoint, catchpoint, tracepoint, or MPI event hits via the **Create Event Point** dialog or the **Execution Control Center** (`Ctrl+Shift+B`) **Actions** tab (see [User Manual: UI and Debugging](User-Manual-UI-and-Debugging)).

---

## 2. Breakpoint `ExecuteLua` Arguments (`ctx`, `args`, `...`)

When an EventPoint fires an **`ExecuteLua`** action, GridLock evaluates its configured `Args` bindings (`name=expr` or positional expressions, including C/C++ arrays `u[i]`, Fortran slices `u(1, 5)`, registers `$pc`, and literals) on the stopped rank and injects them into the watchdog-guarded Lua environment:

- **`ctx`:** `{ event_id, code, rank, thread_id, file, line, ["function"], hit_count, timestamp_ns, args }`
- **`args`:** Alias for `ctx.args` containing named keys (`args.residual`) and 1-based positional keys (`args[1]`).
- **`arg` & `...`:** Standard Lua `arg` table (`arg[0]` = script path or `"<inline>"`, `arg[1..N]` = positional values) plus positional varargs (`local step, idx = ...`).
- **Output Routing:** `print(...)` calls and non-nil return values are captured into `HitHistoryStore` and headless `--batch` logs without blocking the GUI thread.

```lua
-- Example Args: residual=err, u_cell=u(1, 5), tag="halo_check", iter
local iter = ...
if type(args.residual) == "number" and args.residual > 1e-4 then
  print(string.format("[%s] R%d iter=%d u=%.6f err=%.3e",
                      args.tag, ctx.rank, iter, args.u_cell, args.residual))
end
```

---

## 3. Debugger Example Templates

> [!NOTE]
> These snippets are **templates**, not bundled tutorial fixtures. Replace `solver.cpp:84` and `residual_norm` with a real file, line number, and variable from your target (for example, a stop in `tutorial/ghost_cell_drift.cpp`). Example 2 reads the x86-64 register `"rsp"`; substitute `"sp"` on AArch64 or `"esp"` on 32-bit x86.

### Example 1: Zero-Recompile MPI Tracepoint Streaming (`add_breakpoint` + `eval`)

```lua
local pid = gl.ui.create_panel({
  key = "lua.residual_trace",
  title = "MPI Residual Trace",
  kind = "table",
  dock = "bottom",
  columns = { "Rank", "Location", "Residual Norm" },
})
local rows = {}

gl.dbg.add_breakpoint("solver.cpp:84", {
  log_expr = "residual_norm",
  auto_continue = true,
  on_hit = function(rank, ctx)
    rows[#rows + 1] = {
      id = tostring(#rows + 1),
      cells = { tostring(rank), ctx.file .. ":" .. tostring(ctx.line), ctx.log_value or "?" },
    }
    gl.ui.update_panel_rows(pid, rows)
  end,
})
```

### Example 2: Live GDB Stack & Memory Inspector (`read_register` + `read_memory`)

```lua
local cid = gl.ui.create_canvas("Live Stack & Memory Inspector", "popup")

local function render_lines(lines)
  local cmds = { { op = "clear", color = 0x1E1E2EFF } }
  for i, line in ipairs(lines) do
    cmds[#cmds + 1] = {
      op = "text",
      x = 16,
      y = 24 + (i - 1) * 20,
      text = line,
      rgba = (i == 1) and 0x89B4FAFF or 0xA6E3A1FF,
      font_pt = 10,
    }
  end
  gl.ui.canvas_draw(cid, cmds)
end

local function refresh_stack()
  local rank = gl.dbg.active_rank()
  gl.dbg.read_register(rank, "rsp", function(reg)
    if not reg.ok then
      render_lines({ "Rank " .. rank .. ": waiting (" .. reg.status .. ")" })
      return
    end
    local rsp_hex = string.format("0x%x", tonumber(reg.value) or 0)
    gl.dbg.read_memory(rank, rsp_hex, 32, function(mem)
      local hex = (mem.ok and mem.contents) or "(memory unreadable)"
      render_lines({
        string.format("Rank %d  RSP = %s", rank, rsp_hex),
        "Top 16B: " .. string.sub(hex, 1, 32),
        "Next 16B: " .. string.sub(hex, 33, 64),
      })
    end)
  end)
end

gl.autocmd.create("RankStopped", { pattern = "*", callback = refresh_stack })
refresh_stack()
```
