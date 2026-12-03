-- GridLock Reference Lua MPI Workflow Pack (`plugins/examples/mpi_workflow_lua/init.lua`)
-- Copy to `<config-dir>/init.lua` and launch with `gridlock --config-dir <config-dir>`.
-- Offline-only: zero network requests. Optional local LuaRocks modules can be placed under
-- `<data-dir>/luarocks/share/lua/<abi>/` and `<data-dir>/luarocks/lib/lua/<abi>/`.

local state = {
  ranks = {},
  overview_buf = nil,
  overview_ns = nil,
  telemetry_panel = nil,
}

local function sorted_rank_ids()
  local ids = {}
  for r, _ in pairs(state.ranks) do
    ids[#ids + 1] = r
  end
  table.sort(ids)
  return ids
end

local function refresh_views()
  local lines = {
    "GridLock MPI Workflow Overview (Lua ABI " .. tostring(gl.api.abi_version) .. ")",
    "Shortcuts: Emacs `C-c m r` or Vim Normal `<leader>mr` to refresh",
    "----------------------------------------------------------------",
  }
  local rows = {}
  local ids = sorted_rank_ids()

  if #ids == 0 then
    lines[#lines + 1] = "(Waiting for MPI rank stop or finalize events...)"
  else
    for _, rank in ipairs(ids) do
      local info = state.ranks[rank]
      local loc = (info.file ~= "" and info.line > 0)
          and (info.file .. ":" .. tostring(info.line))
          or "-"
      lines[#lines + 1] = string.format(
        "Rank %d | %-10s | %s | %s",
        rank, info.status, loc, info.reason
      )
      rows[#rows + 1] = {
        id = "rank_" .. tostring(rank),
        cells = { tostring(rank), info.status, loc, info.reason },
        color = info.color,
        tooltip = "MPI Rank " .. tostring(rank) .. " (" .. info.status .. ")",
      }
    end
  end

  if state.overview_buf ~= nil then
    gl.buf.set_lines(state.overview_buf, 0, -1, lines)
    if state.overview_ns ~= nil then
      gl.buf.clear_namespace(state.overview_buf, state.overview_ns)
      gl.buf.set_extmark(state.overview_buf, state.overview_ns, {
        line = 1,
        col = 0,
        sign_text = "MP",
        sign_hl = "accent",
        virt_text = "[" .. tostring(#ids) .. " tracked ranks]",
        virt_text_hl = "info",
      })
    end
  end

  if state.telemetry_panel ~= nil then
    gl.ui.update_panel_rows(state.telemetry_panel, rows)
  end

  gl.ui.set_status_segment("mpi_workflow.status", "MPI Lua: " .. tostring(#ids) .. " ranks", {
    color = (#ids > 0) and "accent" or "muted",
    tooltip = "MPI Workflow Lua pack active (click or press C-c m r to refresh)",
    on_click = function()
      refresh_views()
    end,
  })
end

-- 1. Open read-only scratch buffer and declarative bottom table panel.
state.overview_buf = gl.buf.open_buffer("gridlock://mpi-overview", "MPI Overview", {
  readonly = true,
  scratch = true,
})
state.overview_ns = gl.buf.create_namespace("mpi_workflow.overview")

state.telemetry_panel = gl.ui.create_panel({
  key = "mpi.rank_telemetry",
  title = "MPI Rank Telemetry",
  kind = "table",
  dock = "bottom",
  columns = { "Rank", "State", "Location", "Reason" },
})

-- 2. Register Command Palette action and Emacs + Vim chorded keymaps.
gl.keymap.register_command("mpi_workflow.refresh", "MPI Workflow: Refresh Overview", function()
  refresh_views()
  gl.api.log("info", "mpi_workflow:refreshed")
end, "Refresh the MPI Overview virtual buffer and telemetry table")

gl.keymap.set("global", "C-c m r", "mpi_workflow.refresh", {
  desc = "Refresh MPI Overview (Emacs chord)",
})
gl.keymap.set("normal", "<leader>mr", "mpi_workflow.refresh", {
  desc = "Refresh MPI Overview (Vim Normal leader)",
})

-- 3. Subscribe to debugger lifecycle autocmds.
gl.autocmd.create("RankStopped", {
  pattern = "*",
  priority = 10,
  group = "mpi_workflow",
  callback = function(ev)
    state.ranks[ev.rank_id] = {
      status = "STOPPED",
      file = ev.file or "",
      line = ev.line or 0,
      reason = ev.reason or "stopped",
      color = "warning",
    }
    refresh_views()
  end,
})

gl.autocmd.create("FinalizeDetected", {
  pattern = "*",
  priority = 10,
  group = "mpi_workflow",
  callback = function(ev)
    state.ranks[ev.rank_id] = {
      status = "FINALIZING",
      file = ev.file or "",
      line = ev.line or 0,
      reason = ev.reason or "MPI_Finalize",
      color = "info",
    }
    refresh_views()
  end,
})

refresh_views()
gl.api.log("info", "mpi_workflow_lua:initialized")
