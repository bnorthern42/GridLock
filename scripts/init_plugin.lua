#!/usr/bin/env lua
-- scripts/init_plugin.lua
-- Interactive and flag-driven generator for out-of-tree GridLock plugins (ABI v2.1 & Lua gl.*).
-- Compatible with Lua 5.1, 5.3, 5.4, and LuaJIT.

local VALID_LICENSES = {
  ["MIT"] = true, ["Apache-2.0"] = true, ["BSD-3-Clause"] = true,
  ["GPL-3.0-or-later"] = true, ["Unlicense"] = true,
}
local VALID_LANGS = {
  ["c++23"] = true, ["cpp"] = "c++23", ["cxx"] = "c++23",
  ["c99"] = true, ["c"] = "c99",
  ["lua"] = true,
}
local VALID_BUILDS = { ["meson"] = true, ["cmake"] = true, ["make"] = true }
local FLAG_MAP = {
  name = "name", slug = "slug", id = "id", version = "version",
  description = "description", desc = "description", author = "author",
  license = "license", lang = "lang", build = "build", dir = "dir",
}

local function trim(s)
  if not s then return "" end
  return (s:gsub("^%s+", ""):gsub("%s+$", ""))
end

local function slugify(raw, sep)
  sep = sep or "-"
  local s = trim(raw):lower():gsub("[^a-z0-9]+", sep)
  s = s:gsub("^" .. sep .. "+", ""):gsub(sep .. "+$", "")
  if s == "" then s = "custom" .. sep .. "plugin" end
  if s:match("^[0-9]") then s = "p" .. sep .. s end
  return s
end

local function c_escape(s)
  return (tostring(s or ""):gsub("\\", "\\\\"):gsub('"', '\\"'):gsub("[\r\n\t]", " "))
end

local function shell_quote(path)
  return "'" .. tostring(path):gsub("'", "'\\''") .. "'"
end

local function read_cmd_line(cmd)
  local fh = io.popen(cmd .. " 2>/dev/null", "r")
  if not fh then return "" end
  local line = fh:read("*l") or ""
  fh:close()
  return trim(line)
end

local function ensure_dir(dir_path)
  local code = os.execute("mkdir -p " .. shell_quote(dir_path))
  return code == true or code == 0
end

local function write_text_file(path, contents)
  local fh, err = io.open(path, "wb")
  if not fh then
    io.stderr:write("error: failed to open " .. path .. " for writing: " .. tostring(err) .. "\n")
    os.exit(1)
  end
  fh:write(contents)
  fh:close()
end

local function print_help()
  io.stdout:write([=[
Usage: lua scripts/init_plugin.lua [options]

Scaffolds a ready-to-build out-of-tree GridLock plugin repository (ABI v2.1 or Tier-2 Lua).

Options:
  -y, --yes                 Accept defaults without interactive prompts
      --name <title>        Human-readable plugin title (e.g. "My Domain Inspector")
      --slug <kebab-slug>   Repository / identifier slug (default: derived from --name)
      --id <reverse.dns>    Unique plugin ID (default: io.github.<author>.<slug>)
      --version <semver>    Initial version string (default: 0.1.0)
      --description <text>  One-line capability summary
      --author <name>       Author or organization (default: git config user.name)
      --license <spdx>      MIT | Apache-2.0 | BSD-3-Clause | GPL-3.0-or-later | Unlicense
      --lang <std>          c++23 (default) | c99 | lua
      --build <sys>         meson (default) | cmake | make (native langs only)
      --dir <path>          Output directory (default: ./<slug>)
  -h, --help                Show this help text and exit
]=])
end

local function parse_args(argv)
  local opts = { yes = false }
  local i = 1
  while i <= #argv do
    local a = argv[i]
    local key, eq_val = a:match("^%-%-([a-z0-9%-]+)=(.*)$")
    local bare = key or a:match("^%-%-([a-z0-9%-]+)$")
    if a == "-h" or a == "--help" then
      print_help()
      os.exit(0)
    elseif a == "-y" or a == "--yes" then
      opts.yes = true
    elseif bare and FLAG_MAP[bare] then
      local val = eq_val
      if val == nil then
        i = i + 1
        if i > #argv then
          io.stderr:write("error: missing value for --" .. bare .. "\n")
          os.exit(1)
        end
        val = argv[i]
      end
      opts[FLAG_MAP[bare]] = val
    else
      io.stderr:write("error: unknown argument: " .. tostring(a) .. "\n")
      print_help()
      os.exit(1)
    end
    i = i + 1
  end
  return opts
end

local function prompt_value(yes_mode, preset, label, default_val, validator)
  if preset ~= nil and trim(preset) ~= "" then
    local norm = validator and validator(trim(preset)) or trim(preset)
    if not norm then
      io.stderr:write("error: invalid value '" .. tostring(preset) .. "' for " .. label .. "\n")
      os.exit(1)
    end
    return norm
  end
  if yes_mode then
    return validator and validator(default_val) or default_val
  end
  while true do
    io.stdout:write(string.format("%s [%s]: ", label, default_val))
    io.stdout:flush()
    local line = io.read("*l")
    if line == nil then return validator and validator(default_val) or default_val end
    line = trim(line)
    if line == "" then line = default_val end
    local norm = validator and validator(line) or line
    if norm then return norm end
    io.stdout:write("  Please enter a valid option.\n")
  end
end

local function normalize_license(v)
  for k, _ in pairs(VALID_LICENSES) do
    if k:lower() == v:lower() then return k end
  end
  return nil
end

local function normalize_lang(v)
  local hit = VALID_LANGS[v:lower()]
  if hit == true then return v:lower() end
  return type(hit) == "string" and hit or nil
end

local function normalize_build(v)
  local k = v:lower()
  return VALID_BUILDS[k] and k or nil
end

local function render_version_script()
  return "{\n  global:\n    gridlock_plugin_init;\n  local:\n    *;\n};\n"
end

local function render_gitignore()
  return "/build/\n/builddir/\n/*.so\n/*.dylib\n/*.dll\n/*.o\n/compile_commands.json\n/.cache/\n"
end

local function render_license(spdx, year, author)
  local hdr = string.format("SPDX-License-Identifier: %s\nCopyright (c) %s %s\n\n", spdx, year, author)
  if spdx == "Unlicense" then
    return hdr .. "Dedicated to the public domain under The Unlicense.\nFull text: https://spdx.org/licenses/Unlicense.html\n"
  end
  return hdr .. string.format("Licensed under the %s License.\nFull license terms: https://spdx.org/licenses/%s.html\n", spdx, spdx)
end

local function render_cpp_source(cfg)
  return string.format([=[/**
 * @file plugin.cpp
 * @brief %s (%s) - GridLock C++23 plugin scaffold (ABI v2.1).
 *
 * Quick-Start Map:
 *   1. Add custom per-session fields to `PluginState` below.
 *   2. Implement inspection and UI logic in the `on*` callbacks (wrapped in
 *      `gp::catchToStatus` so C++ exceptions never unwind across C ABI frames).
 *   3. Register commands, variable actions, and status segments inside
 *      `initPlugin` (exported as `gridlock_plugin_init`).
 */

#include "gridlock/plugin_api.h"
#include "gridlock/plugin_cpp_helpers.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace gp = gridlock::plugin;

namespace {

struct PluginState {
  const gridlock_host_api_t* host = nullptr;
  gridlock_buf_id_t summary_buf_id = GRIDLOCK_INVALID_BUF_ID;
  int32_t session_ranks = 0;
  int32_t stop_events = 0;
  int32_t is_dark_theme = 1;
  char accent_hex[16] = "#38bdf8";
};

GridLockStatus updateStatusSegment(PluginState* st, const char* text) noexcept {
  if (st == nullptr || st->host == nullptr || st->host->ui == nullptr ||
      st->host->ui->set_status_segment == nullptr) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
  gridlock_status_segment_desc_t seg{};
  seg.struct_size = static_cast<uint32_t>(sizeof(seg));
  seg.priority = 50;
  seg.segment_id_utf8 = "%s.status";
  seg.text_utf8 = text;
  seg.tooltip_utf8 = "%s status segment";
  seg.color_token_utf8 = "accent";
  seg.plugin_ctx = st;
  return st->host->ui->set_status_segment(st->host->host_ctx, &seg);
}

GridLockStatus GRIDLOCK_CALL onOpenSummaryCommand(
    void* plugin_ctx, const char* /*command_id_utf8*/, const char* /*args_utf8*/) noexcept {
  return gp::catchToStatus([&]() -> GridLockStatus {
    auto* st = static_cast<PluginState*>(plugin_ctx);
    if (st == nullptr || st->host == nullptr) return GRIDLOCK_ERR_INVALID_ARG;

    if (st->summary_buf_id == GRIDLOCK_INVALID_BUF_ID) {
      const auto bufRes = gp::openVirtualBuffer(
          st->host, "gridlock://%s-summary", "%s Summary",
          GRIDLOCK_BUF_FLAG_READONLY | GRIDLOCK_BUF_FLAG_SCRATCH | GRIDLOCK_BUF_FLAG_FOCUS_TAB);
      if (!bufRes.has_value()) return bufRes.error();
      st->summary_buf_id = *bufRes;
    }

    const auto activeR = gp::activeRank(st->host).value_or(-1);
    const auto totalR = gp::rankCount(st->host).value_or(st->session_ranks);
    const std::vector<std::string> lines = {
        "%s (%s)",
        "------------------------------------------------------------",
        "Active Rank: " + std::to_string(activeR) + " / " + std::to_string(totalR),
        "Recorded Stops: " + std::to_string(st->stop_events),
        std::string("Theme: ") + (st->is_dark_theme != 0 ? "dark" : "light") +
            " (" + st->accent_hex + ")",
    };
    (void)gp::setBufferLines(st->host, st->summary_buf_id, 0, -1, lines);
    return gp::showToast(st->host, GRIDLOCK_DIALOG_INFO, "%s", "Updated summary buffer.", 2500);
  });
}

GridLockStatus GRIDLOCK_CALL onInspectVariable(
    void* plugin_ctx, const gridlock_host_api_t* host, const GridLockVariableContext* var_ctx) noexcept {
  return gp::catchToStatus([&]() -> GridLockStatus {
    if (plugin_ctx == nullptr || host == nullptr || var_ctx == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
    if (var_ctx->expression_utf8 != nullptr && var_ctx->rank >= 0) {
      if (const auto rng = gp::resolveContiguousRange(host, var_ctx->rank, var_ctx->expression_utf8);
          rng.has_value()) {
        const std::string msg = std::string(rng->container_type_utf8) + " [" +
                                std::to_string(rng->element_count) + " elements]";
        return gp::showToast(host, GRIDLOCK_DIALOG_INFO, "%s", msg, 3000);
      }
    }
    return gp::logMessage(host, GRIDLOCK_LOG_INFO, "Variable action triggered.");
  });
}

GridLockStatus GRIDLOCK_CALL onSessionStart(
    void* plugin_ctx, const gridlock_host_api_t* host, int32_t rank_count) noexcept {
  auto* st = static_cast<PluginState*>(plugin_ctx);
  if (st == nullptr || host == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
  st->session_ranks = rank_count;
  st->stop_events = 0;
  return GRIDLOCK_OK;
}

GridLockStatus GRIDLOCK_CALL onRankStopped(
    void* plugin_ctx, const gridlock_host_api_t* host, const GridLockStopInfo* info) noexcept {
  auto* st = static_cast<PluginState*>(plugin_ctx);
  if (st == nullptr || host == nullptr || info == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
  st->stop_events += 1;
  char badge[64];
  std::snprintf(badge, sizeof(badge), "%s: %%d", static_cast<int>(st->stop_events));
  return updateStatusSegment(st, badge);
}

GridLockStatus GRIDLOCK_CALL onSessionEnd(void* plugin_ctx, const gridlock_host_api_t* host) noexcept {
  auto* st = static_cast<PluginState*>(plugin_ctx);
  if (st == nullptr || host == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
  st->session_ranks = 0;
  return GRIDLOCK_OK;
}

void GRIDLOCK_CALL onThemeChanged(void* plugin_ctx, const GridLockThemeInfo* theme) noexcept {
  auto* st = static_cast<PluginState*>(plugin_ctx);
  if (st == nullptr || theme == nullptr) return;
  st->is_dark_theme = theme->is_dark;
  std::memcpy(st->accent_hex, theme->accent_hex, sizeof(st->accent_hex));
  st->accent_hex[sizeof(st->accent_hex) - 1] = '\0';
}

void GRIDLOCK_CALL onShutdown(void* plugin_ctx, const gridlock_host_api_t* host) noexcept {
  gp::hostDelete(host, static_cast<PluginState*>(plugin_ctx));
}

GridLockStatus initPlugin(const gridlock_host_api_t* host, gridlock_plugin_descriptor_t* out_desc) {
  if (const GridLockStatus abi = gp::validateHostAbi(host); abi != GRIDLOCK_OK) return abi;
  if (const GridLockStatus hdr = gp::initPluginDescriptorHeader(out_desc); hdr != GRIDLOCK_OK) return hdr;

  auto* st = gp::hostNew<PluginState>(host);
  if (st == nullptr) return GRIDLOCK_ERR_BUFFER_TOO_SMALL;
  st->host = host;

  if (const auto theme = gp::getThemeInfo(host); theme.has_value()) {
    onThemeChanged(st, &(*theme));
  }

  GridLockStatus rc = GRIDLOCK_OK;
  if (host->keymap != nullptr && host->keymap->register_command != nullptr) {
    gridlock_command_desc_t cmd{};
    cmd.struct_size = static_cast<uint32_t>(sizeof(cmd));
    cmd.command_id_utf8 = "%s.summary";
    cmd.title_utf8 = "%s: Open Summary Buffer";
    cmd.description_utf8 = "Opens a read-only scratch buffer with plugin telemetry.";
    cmd.callback = &onOpenSummaryCommand;
    cmd.plugin_ctx = st;
    rc = host->keymap->register_command(host->host_ctx, &cmd);
  }
  if (rc == GRIDLOCK_OK) {
    rc = gp::registerVariableAction(
        host, "%s.inspect_var", "Inspect with %s", ".*", &onInspectVariable, st);
  }
  if (rc == GRIDLOCK_OK) {
    (void)updateStatusSegment(st, "%s: Ready");
  }
  if (rc != GRIDLOCK_OK) {
    gp::hostDelete(host, st);
    return rc;
  }

  out_desc->plugin_id_utf8 = "%s";
  out_desc->plugin_name_utf8 = "%s";
  out_desc->plugin_version_utf8 = "%s";
  out_desc->description_utf8 = "%s";
  out_desc->plugin_ctx = st;
  out_desc->on_session_start = &onSessionStart;
  out_desc->on_rank_stopped = &onRankStopped;
  out_desc->on_session_end = &onSessionEnd;
  out_desc->shutdown = &onShutdown;
  out_desc->on_theme_changed = &onThemeChanged;
  return GRIDLOCK_OK;
}

}  // namespace

GRIDLOCK_DEFINE_PLUGIN_INIT(initPlugin)
]=],
    cfg.c_name, cfg.c_id,
    cfg.c_stem, cfg.c_name,
    cfg.c_stem, cfg.c_name,
    cfg.c_name, cfg.c_id,
    cfg.c_name,
    cfg.c_name,
    cfg.c_name,
    cfg.c_stem, cfg.c_name,
    cfg.c_stem, cfg.c_name,
    cfg.c_name,
    cfg.c_id, cfg.c_name, cfg.c_version, cfg.c_desc)
end

local function render_c99_source(cfg)
  return string.format([=[/**
 * @file plugin.c
 * @brief %s (%s) - GridLock pure C99 plugin scaffold (ABI v2.1).
 */

#include "gridlock/plugin_api.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct PluginState {
  const gridlock_host_api_t* host;
  gridlock_buf_id_t summary_buf_id;
  int32_t session_ranks;
  int32_t stop_events;
  int32_t is_dark_theme;
  char accent_hex[16];
} PluginState;

static GridLockStatus update_status_segment(PluginState* st, const char* text) {
  gridlock_status_segment_desc_t seg;
  if (st == NULL || st->host == NULL || st->host->ui == NULL ||
      st->host->ui->set_status_segment == NULL) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
  memset(&seg, 0, sizeof(seg));
  seg.struct_size = (uint32_t)sizeof(seg);
  seg.priority = 50;
  seg.segment_id_utf8 = "%s.status";
  seg.text_utf8 = text;
  seg.tooltip_utf8 = "%s status segment";
  seg.color_token_utf8 = "accent";
  seg.plugin_ctx = st;
  return st->host->ui->set_status_segment(st->host->host_ctx, &seg);
}

static GridLockStatus GRIDLOCK_CALL on_open_summary(
    void* plugin_ctx, const char* command_id_utf8, const char* args_utf8) {
  PluginState* st = (PluginState*)plugin_ctx;
  int32_t active_rank = -1;
  int32_t total_ranks = 0;
  char l0[160];
  char l1[160];
  char l2[160];
  const char* lines[3];
  (void)command_id_utf8;
  (void)args_utf8;

  if (st == NULL || st->host == NULL || st->host->buf == NULL) return GRIDLOCK_ERR_INVALID_ARG;
  if (st->summary_buf_id == GRIDLOCK_INVALID_BUF_ID) {
    if (st->host->buf->open_virtual(
            st->host->host_ctx, "gridlock://%s-summary", "%s Summary",
            GRIDLOCK_BUF_FLAG_READONLY | GRIDLOCK_BUF_FLAG_SCRATCH | GRIDLOCK_BUF_FLAG_FOCUS_TAB,
            &st->summary_buf_id) != GRIDLOCK_OK) {
      return GRIDLOCK_ERR_EVAL_FAILED;
    }
  }
  if (st->host->dbg != NULL && st->host->dbg->active_rank != NULL) {
    (void)st->host->dbg->active_rank(st->host->host_ctx, &active_rank);
  }
  if (st->host->dbg != NULL && st->host->dbg->rank_count != NULL) {
    (void)st->host->dbg->rank_count(st->host->host_ctx, &total_ranks);
  }
  (void)snprintf(l0, sizeof(l0), "%s (%s)", "%s", "%s");
  (void)snprintf(l1, sizeof(l1), "Active Rank: %%d / %%d | Stops: %%d",
                 (int)active_rank, (int)total_ranks, (int)st->stop_events);
  (void)snprintf(l2, sizeof(l2), "Theme: %%s (%%s)",
                 st->is_dark_theme != 0 ? "dark" : "light", st->accent_hex);
  lines[0] = l0;
  lines[1] = l1;
  lines[2] = l2;
  (void)st->host->buf->set_lines(st->host->host_ctx, st->summary_buf_id, 0, -1, lines, 3u);
  if (st->host->ui != NULL && st->host->ui->show_toast != NULL) {
    return st->host->ui->show_toast(
        st->host->host_ctx, GRIDLOCK_DIALOG_INFO, "%s", "Updated summary buffer.", 2500);
  }
  return GRIDLOCK_OK;
}

static GridLockStatus GRIDLOCK_CALL on_inspect_var(
    void* plugin_ctx, const gridlock_host_api_t* host, const GridLockVariableContext* var_ctx) {
  if (plugin_ctx == NULL || host == NULL || var_ctx == NULL) return GRIDLOCK_ERR_INVALID_ARG;
  if (var_ctx->expression_utf8 != NULL && var_ctx->rank >= 0 &&
      host->dbg != NULL && host->dbg->resolve_contiguous_range != NULL) {
    GridLockContiguousRange rng;
    memset(&rng, 0, sizeof(rng));
    rng.struct_size = (uint32_t)sizeof(rng);
    if (host->dbg->resolve_contiguous_range(
            host->host_ctx, var_ctx->rank, var_ctx->expression_utf8, &rng) == GRIDLOCK_OK &&
        host->ui != NULL && host->ui->show_toast != NULL) {
      char msg[384];
      (void)snprintf(msg, sizeof(msg), "%%s [%%llu elements]",
                     rng.container_type_utf8, (unsigned long long)rng.element_count);
      return host->ui->show_toast(host->host_ctx, GRIDLOCK_DIALOG_INFO, "%s", msg, 3000);
    }
  }
  if (host->core != NULL && host->core->log_message != NULL) {
    return host->core->log_message(host->host_ctx, GRIDLOCK_LOG_INFO, "Variable action triggered.");
  }
  return GRIDLOCK_OK;
}

static GridLockStatus GRIDLOCK_CALL on_session_start(
    void* plugin_ctx, const gridlock_host_api_t* host, int32_t rank_count) {
  PluginState* st = (PluginState*)plugin_ctx;
  if (st == NULL || host == NULL) return GRIDLOCK_ERR_INVALID_ARG;
  st->session_ranks = rank_count;
  st->stop_events = 0;
  return GRIDLOCK_OK;
}

static GridLockStatus GRIDLOCK_CALL on_rank_stopped(
    void* plugin_ctx, const gridlock_host_api_t* host, const GridLockStopInfo* info) {
  PluginState* st = (PluginState*)plugin_ctx;
  char badge[64];
  if (st == NULL || host == NULL || info == NULL) return GRIDLOCK_ERR_INVALID_ARG;
  st->stop_events += 1;
  (void)snprintf(badge, sizeof(badge), "%s: %%d", (int)st->stop_events);
  return update_status_segment(st, badge);
}

static GridLockStatus GRIDLOCK_CALL on_session_end(void* plugin_ctx, const gridlock_host_api_t* host) {
  PluginState* st = (PluginState*)plugin_ctx;
  if (st == NULL || host == NULL) return GRIDLOCK_ERR_INVALID_ARG;
  st->session_ranks = 0;
  return GRIDLOCK_OK;
}

static void GRIDLOCK_CALL on_theme_changed(void* plugin_ctx, const GridLockThemeInfo* theme) {
  PluginState* st = (PluginState*)plugin_ctx;
  if (st == NULL || theme == NULL) return;
  st->is_dark_theme = theme->is_dark;
  memcpy(st->accent_hex, theme->accent_hex, sizeof(st->accent_hex));
  st->accent_hex[sizeof(st->accent_hex) - 1] = '\0';
}

static void GRIDLOCK_CALL on_shutdown(void* plugin_ctx, const gridlock_host_api_t* host) {
  if (plugin_ctx != NULL && host != NULL && host->core != NULL && host->core->free_bytes != NULL) {
    host->core->free_bytes(host->host_ctx, plugin_ctx);
  }
}

GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(
    const gridlock_host_api_t* host, gridlock_plugin_descriptor_t* out_desc) {
  PluginState* st = NULL;
  GridLockThemeInfo theme;
  gridlock_command_desc_t cmd;
  GridLockStatus rc = GRIDLOCK_OK;

  if (host == NULL || out_desc == NULL) return GRIDLOCK_ERR_INVALID_ARG;
  if (GRIDLOCK_API_VERSION_MAJOR(host->api_version) != GRIDLOCK_PLUGIN_ABI_MAJOR ||
      host->struct_size < (uint32_t)sizeof(gridlock_host_api_t) ||
      host->core == NULL || host->dbg == NULL) {
    return GRIDLOCK_ERR_ABI_MISMATCH;
  }

  st = (PluginState*)host->core->alloc_bytes(host->host_ctx, sizeof(PluginState));
  if (st == NULL) return GRIDLOCK_ERR_BUFFER_TOO_SMALL;
  memset(st, 0, sizeof(*st));
  st->host = host;
  st->is_dark_theme = 1;
  (void)snprintf(st->accent_hex, sizeof(st->accent_hex), "%%s", "#38bdf8");

  if (host->ui != NULL && host->ui->get_theme_info != NULL) {
    memset(&theme, 0, sizeof(theme));
    theme.struct_size = (uint32_t)sizeof(theme);
    if (host->ui->get_theme_info(host->host_ctx, &theme) == GRIDLOCK_OK) {
      on_theme_changed(st, &theme);
    }
  }

  if (host->keymap != NULL && host->keymap->register_command != NULL) {
    memset(&cmd, 0, sizeof(cmd));
    cmd.struct_size = (uint32_t)sizeof(cmd);
    cmd.command_id_utf8 = "%s.summary";
    cmd.title_utf8 = "%s: Open Summary Buffer";
    cmd.description_utf8 = "Opens a read-only scratch buffer with plugin telemetry.";
    cmd.callback = &on_open_summary;
    cmd.plugin_ctx = st;
    rc = host->keymap->register_command(host->host_ctx, &cmd);
  }
  if (rc == GRIDLOCK_OK && host->dbg->register_variable_action != NULL) {
    rc = host->dbg->register_variable_action(
        host->host_ctx, "%s.inspect_var", "Inspect with %s", ".*", &on_inspect_var, st);
  }
  if (rc == GRIDLOCK_OK) {
    (void)update_status_segment(st, "%s: Ready");
  }
  if (rc != GRIDLOCK_OK) {
    host->core->free_bytes(host->host_ctx, st);
    return rc;
  }

  memset(out_desc, 0, sizeof(*out_desc));
  out_desc->api_version = GRIDLOCK_PLUGIN_API_VERSION;
  out_desc->struct_size = (uint32_t)sizeof(gridlock_plugin_descriptor_t);
  out_desc->plugin_id_utf8 = "%s";
  out_desc->plugin_name_utf8 = "%s";
  out_desc->plugin_version_utf8 = "%s";
  out_desc->description_utf8 = "%s";
  out_desc->plugin_ctx = st;
  out_desc->on_session_start = &on_session_start;
  out_desc->on_rank_stopped = &on_rank_stopped;
  out_desc->on_session_end = &on_session_end;
  out_desc->shutdown = &on_shutdown;
  out_desc->on_theme_changed = &on_theme_changed;
  return GRIDLOCK_OK;
}
]=],
    cfg.c_name, cfg.c_id,
    cfg.c_stem, cfg.c_name,
    cfg.c_stem, cfg.c_name,
    "%s", "%s", cfg.c_name, cfg.c_id,
    cfg.c_name,
    cfg.c_name,
    cfg.c_name,
    cfg.c_stem, cfg.c_name,
    cfg.c_stem, cfg.c_name,
    cfg.c_name,
    cfg.c_id, cfg.c_name, cfg.c_version, cfg.c_desc)
end

local function render_lua_source(cfg)
  return string.format([=[-- %s (%s) - GridLock Tier-2 Lua Plugin (ABI v2.1 gl.* host API)
-- Copy to `<config-dir>/init.lua` or `<config-dir>/plugins/%s/init.lua`.

local state = {
  stops = 0,
  ranks = {},
  buf_id = nil,
  ns_id = nil,
  panel_id = nil,
}

local function refresh_views()
  local lines = {
    "%s (Lua ABI " .. tostring(gl.api.abi_version) .. ")",
    "------------------------------------------------------------",
    "Recorded Stops: " .. tostring(state.stops),
  }
  local rows = {}
  for rank, info in pairs(state.ranks) do
    local loc = (info.file ~= "" and info.line > 0) and (info.file .. ":" .. tostring(info.line)) or "-"
    lines[#lines + 1] = string.format("Rank %%d | %%s | %%s", rank, loc, info.reason)
    rows[#rows + 1] = {
      id = "rank_" .. tostring(rank),
      cells = { tostring(rank), loc, info.reason },
      color = "accent",
    }
  end
  if state.buf_id ~= nil then
    gl.buf.set_lines(state.buf_id, 0, -1, lines)
    if state.ns_id ~= nil then
      gl.buf.clear_namespace(state.buf_id, state.ns_id)
      gl.buf.set_extmark(state.buf_id, state.ns_id, {
        line = 1,
        col = 0,
        sign_text = "GL",
        sign_hl = "accent",
        virt_text = "[" .. tostring(state.stops) .. " stops]",
        virt_text_hl = "info",
      })
    end
  end
  if state.panel_id ~= nil then
    gl.ui.update_panel_rows(state.panel_id, rows)
  end
  gl.ui.set_status_segment("%s.status", "%s: " .. tostring(state.stops), {
    color = "accent",
    tooltip = "%s status segment",
    on_click = function() refresh_views() end,
  })
end

state.buf_id = gl.buf.open_buffer("gridlock://%s-summary", "%s Summary", {
  readonly = true,
  scratch = true,
})
state.ns_id = gl.buf.create_namespace("%s.ns")
state.panel_id = gl.ui.create_panel({
  key = "%s.panel",
  title = "%s",
  kind = "table",
  dock = "bottom",
  columns = { "Rank", "Location", "Reason" },
})

gl.keymap.register_command("%s.refresh", "%s: Refresh Summary", function()
  refresh_views()
  gl.api.log("info", "%s:refreshed")
end, "%s")

gl.keymap.set("normal", "<leader>p r", "%s.refresh", {
  desc = "%s: Refresh Summary",
})

gl.autocmd.create("RankStopped", {
  pattern = "*",
  priority = 10,
  group = "%s",
  callback = function(ev)
    state.stops = state.stops + 1
    state.ranks[ev.rank_id] = {
      file = ev.file or "",
      line = ev.line or 0,
      reason = ev.reason or "stopped",
    }
    refresh_views()
  end,
})

refresh_views()
gl.api.log("info", "%s:initialized")
]=],
    cfg.c_name, cfg.c_id, cfg.slug,
    cfg.c_name,
    cfg.c_stem, cfg.c_name, cfg.c_name,
    cfg.c_stem, cfg.c_name,
    cfg.c_stem,
    cfg.c_stem, cfg.c_name,
    cfg.c_stem, cfg.c_name, cfg.c_stem, cfg.c_desc,
    cfg.c_stem, cfg.c_name,
    cfg.c_stem,
    cfg.c_stem)
end

local function render_meson_files(cfg)
  local meson_lang = (cfg.lang == "c++23") and "cpp" or "c"
  local std_opt = (cfg.lang == "c++23") and "cpp_std=c++23" or "c_std=c99"
  local src_rel = (cfg.lang == "c++23") and "src/plugin.cpp" or "src/plugin.c"
  local extra_arg = (cfg.lang == "c++23") and "cpp_args: ['-fvisibility-inlines-hidden'],\n  " or ""
  local options_txt = "option('gridlock_include_dir',\n  type: 'string',\n  value: '/usr/local/include',\n  description: 'Directory containing gridlock/plugin_api.h')\n"
  local build_txt = string.format([=[project('%s', '%s',
  version: '%s',
  license: '%s',
  default_options: ['%s', 'warning_level=3'])

inc = include_directories(get_option('gridlock_include_dir'))
map_file = meson.current_source_dir() / 'plugin.map'
ld_args = host_machine.system() == 'linux' ? ['-Wl,--version-script=' + map_file] : []

shared_module('%s',
  '%s',
  include_directories: inc,
  %sgnu_symbol_visibility: 'hidden',
  link_args: ld_args,
  name_prefix: 'lib',
  install: true)
]=], cfg.target_name, meson_lang, cfg.version, cfg.license, std_opt, cfg.target_name, src_rel, extra_arg)
  return build_txt, options_txt
end

local function render_cmake_file(cfg)
  local is_cpp = (cfg.lang == "c++23")
  local cmake_lang = is_cpp and "CXX" or "C"
  local src_rel = is_cpp and "src/plugin.cpp" or "src/plugin.c"
  local feat = is_cpp and "cxx_std_23" or "c_std_99"
  local vis = is_cpp and "  CXX_VISIBILITY_PRESET hidden\n  VISIBILITY_INLINES_HIDDEN ON" or "  C_VISIBILITY_PRESET hidden"
  return string.format([=[cmake_minimum_required(VERSION 3.22)
project(%s VERSION %s LANGUAGES %s)

set(GRIDLOCK_INCLUDE_DIR "/usr/local/include" CACHE PATH "Directory containing gridlock/plugin_api.h")

add_library(%s MODULE %s)
target_compile_features(%s PRIVATE %s)
target_include_directories(%s PRIVATE "${GRIDLOCK_INCLUDE_DIR}")
target_compile_options(%s PRIVATE -Wall -Wextra -Wpedantic)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  target_link_options(%s PRIVATE "-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/plugin.map")
endif()

set_target_properties(%s PROPERTIES
%s
  PREFIX "lib"
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
]=], cfg.target_name, cfg.version, cmake_lang, cfg.target_name, src_rel,
    cfg.target_name, feat, cfg.target_name, cfg.target_name, cfg.target_name, cfg.target_name, vis)
end

local function render_makefile(cfg)
  local is_cpp = (cfg.lang == "c++23")
  local compiler_var = is_cpp and "CXX ?= c++" or "CC ?= cc"
  local flags_var = is_cpp
    and "CXXFLAGS ?= -std=c++23 -O2 -Wall -Wextra -Wpedantic -fvisibility=hidden -fvisibility-inlines-hidden -fPIC"
    or "CFLAGS ?= -std=c99 -O2 -Wall -Wextra -Wpedantic -fvisibility=hidden -fPIC"
  local extra_var = is_cpp and "EXTRA_CXXFLAGS" or "EXTRA_CFLAGS"
  local extra_example = is_cpp
    and "# EXTRA_CXXFLAGS += -I/path/to/third_party/include -DMY_FEATURE=1"
    or "# EXTRA_CFLAGS += -I/path/to/third_party/include -DMY_FEATURE=1"
  local invoke = is_cpp and "$(CXX) $(CXXFLAGS) $(EXTRA_CXXFLAGS)" or "$(CC) $(CFLAGS) $(EXTRA_CFLAGS)"
  local src_rel = is_cpp and "src/plugin.cpp" or "src/plugin.c"
  local extra_src_hint = is_cpp and "src/analyzer.cpp" or "src/analyzer.c"
  return string.format([=[# GridLock native plugin Makefile (ABI v2.1)
%s

GRIDLOCK_INCLUDE_DIR ?= /usr/local/include

%s

# Append additional source files here as your plugin grows (e.g. %s):
SRCS := %s

%s
# LDLIBS += -lm

# `plugin.map` hides all symbols except `gridlock_plugin_init` on Linux to
# prevent symbol collisions and `STB_GNU_UNIQUE` pinning during dlopen hot-reload.
UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Darwin)
  SO_EXT := .dylib
  MAP_FLAGS :=
else
  SO_EXT := .so
  MAP_FLAGS := -Wl,--version-script=plugin.map
endif

TARGET := build/lib%s$(SO_EXT)

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(SRCS) plugin.map
	@mkdir -p build
	%s -shared -I"$(GRIDLOCK_INCLUDE_DIR)" $(SRCS) $(MAP_FLAGS) $(LDLIBS) -o $@

clean:
	rm -rf build
]=], compiler_var, flags_var, extra_src_hint, src_rel, extra_example, cfg.target_name, invoke)
end

local function build_commands_for(cfg)
  if cfg.lang == "lua" then
    return {
      "cp init.lua ~/.config/gridlock/init.lua  # or ~/.config/gridlock/plugins/" .. cfg.slug .. "/init.lua",
    }
  end
  local so_path = "build/lib" .. cfg.target_name .. ".so"
  if cfg.build == "meson" then
    return {
      "meson setup build -Dgridlock_include_dir=/path/to/GridLock/include",
      "ninja -C build",
      "gridlock --verify-plugin " .. so_path,
    }
  elseif cfg.build == "cmake" then
    return {
      "cmake -S . -B build -DGRIDLOCK_INCLUDE_DIR=/path/to/GridLock/include",
      "cmake --build build",
      "gridlock --verify-plugin " .. so_path,
    }
  end
  return {
    "make GRIDLOCK_INCLUDE_DIR=/path/to/GridLock/include",
    "gridlock --verify-plugin " .. so_path,
  }
end

local function render_readme(cfg)
  local cmds = build_commands_for(cfg)
  if cfg.lang == "lua" then
    return string.format([=[# %s

%s

* **Plugin ID**: `%s`
* **Version**: `%s`
* **Language**: `lua` (Tier-2 `gl.*` ABI v2.1)
* **License**: `%s`

## Usage

```bash
%s
```
]=], cfg.name, cfg.description, cfg.id, cfg.version, cfg.license, table.concat(cmds, "\n"))
  end
  local src_rel = (cfg.lang == "c++23") and "src/plugin.cpp" or "src/plugin.c"
  local build_files = "Makefile"
  if cfg.build == "meson" then
    build_files = "meson.build`, `meson_options.txt"
  elseif cfg.build == "cmake" then
    build_files = "CMakeLists.txt"
  end
  return string.format([=[# %s

%s

* **Plugin ID**: `%s`
* **Version**: `%s`
* **Language / Build**: `%s` (`%s`, ABI v2.1)
* **License**: `%s`

## Project Structure

| File | Purpose |
| :--- | :--- |
| `%s` | Main plugin source exporting `gridlock_plugin_init` (ABI v2.1). |
| `%s` | Build configuration (`GRIDLOCK_INCLUDE_DIR`). |
| `plugin.map` | GNU/LLVM linker version script exporting only `gridlock_plugin_init`. |

## Building & Verifying Locally

```bash
%s
```
]=], cfg.name, cfg.description, cfg.id, cfg.version, cfg.lang, cfg.build, cfg.license,
    src_rel, build_files, table.concat(cmds, "\n"))
end

local function main(argv)
  local opts = parse_args(argv)
  local git_author = read_cmd_line("git config user.name")
  if git_author == "" then git_author = os.getenv("USER") or "developer" end

  if not opts.yes then
    io.stdout:write("GridLock Plugin Project Generator (ABI v2.1)\n")
    io.stdout:write("--------------------------------------------\n")
  end

  local name = prompt_value(opts.yes, opts.name, "1. Plugin Name", "My Domain Inspector")
  local slug = opts.slug and slugify(opts.slug, "-") or slugify(name, "-")
  local seed_author = slugify((opts.author and trim(opts.author) ~= "") and opts.author or git_author, "")
  local default_id = string.format("io.github.%s.%s", seed_author, slug)
  local plugin_id = prompt_value(opts.yes, opts.id, "2. Plugin Reverse-DNS ID", default_id)
  local version = prompt_value(opts.yes, opts.version, "3. Initial Version", "0.1.0")
  local description = prompt_value(
    opts.yes, opts.description, "4. Description", "Custom MPI domain inspection extension for GridLock.")
  local author = prompt_value(opts.yes, opts.author, "5. Author", git_author)
  local license = prompt_value(
    opts.yes, opts.license, "6. License (MIT / Apache-2.0 / BSD-3-Clause / GPL-3.0-or-later / Unlicense)",
    "MIT", normalize_license)
  local lang = prompt_value(opts.yes, opts.lang, "7. Language (c++23 / c99 / lua)", "c++23", normalize_lang)
  local build = (lang == "lua") and "none"
    or prompt_value(opts.yes, opts.build, "8. Build System (meson / cmake / make)", "meson", normalize_build)
  local out_dir = prompt_value(opts.yes, opts.dir, "9. Output Directory", "./" .. slug)

  local c_stem = slugify(slug, "_")
  local cfg = {
    name = name, slug = slug, c_stem = c_stem, target_name = "gridlock_" .. c_stem,
    id = plugin_id, version = version, description = description,
    author = author, author_slug = slugify(author, ""), license = license,
    lang = lang, build = build, out_dir = out_dir,
    c_name = c_escape(name), c_id = c_escape(plugin_id),
    c_version = c_escape(version), c_desc = c_escape(description),
  }

  local target_dir = (lang == "lua") and out_dir or (out_dir .. "/src")
  if not ensure_dir(target_dir) then
    io.stderr:write("error: failed to create output directory: " .. target_dir .. "\n")
    os.exit(1)
  end

  local created = {}
  local function emit_file(rel_path, content)
    local full = out_dir .. "/" .. rel_path
    write_text_file(full, content)
    created[#created + 1] = full
  end

  if lang == "lua" then
    emit_file("init.lua", render_lua_source(cfg))
  else
    emit_file(lang == "c++23" and "src/plugin.cpp" or "src/plugin.c",
              lang == "c++23" and render_cpp_source(cfg) or render_c99_source(cfg))
    emit_file("plugin.map", render_version_script())
    if build == "meson" then
      local meson_build, meson_opts = render_meson_files(cfg)
      emit_file("meson.build", meson_build)
      emit_file("meson_options.txt", meson_opts)
    elseif build == "cmake" then
      emit_file("CMakeLists.txt", render_cmake_file(cfg))
    else
      emit_file("Makefile", render_makefile(cfg))
    end
  end

  emit_file("README.md", render_readme(cfg))
  emit_file("LICENSE", render_license(license, os.date("%Y") or "2026", author))
  emit_file(".gitignore", render_gitignore())

  io.stdout:write("\nScaffolded GridLock plugin '" .. cfg.name .. "' (" .. cfg.id .. ") in " .. out_dir .. ":\n")
  for _, f in ipairs(created) do io.stdout:write("  + " .. f .. "\n") end
  io.stdout:write("\nNext steps:\n  cd " .. out_dir .. "\n")
  for _, cmd in ipairs(build_commands_for(cfg)) do io.stdout:write("  " .. cmd .. "\n") end
end

main(arg or {})
