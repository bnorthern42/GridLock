/**
 * @file LuaBindingsCanvas.cpp
 * @brief Binds `gl.ui.create_canvas`, `canvas_draw`, `canvas_heatmap`, `canvas_blit`,
 *        and `canvas_on_click` onto GridLock's pure-C99 v2.0 `gridlock_ui_api_t`.
 */

#include "LuaVmRuntime.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <string>
#include <vector>

namespace gridlock::lua_host {

namespace {

std::string toLowerCopy(const char* raw) {
  if (!raw) return {};
  std::string out(raw);
  std::transform(out.begin(), out.end(), out.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return out;
}

const char* optFieldString(lua_State* L, int tableIdx, const char* key, std::string& storage) {
  lua_getfield(L, tableIdx, key);
  if (lua_isstring(L, -1)) {
    size_t len = 0u;
    const char* s = lua_tolstring(L, -1, &len);
    storage.assign(s, len);
    lua_pop(L, 1);
    return storage.c_str();
  }
  lua_pop(L, 1);
  return nullptr;
}

lua_Integer optFieldInt(lua_State* L, int tableIdx, const char* key, lua_Integer fallback) {
  lua_getfield(L, tableIdx, key);
  lua_Integer val = lua_isnumber(L, -1) ? lua_tointeger(L, -1) : fallback;
  lua_pop(L, 1);
  return val;
}

bool optFieldBool(lua_State* L, int tableIdx, const char* key, bool fallback) {
  lua_getfield(L, tableIdx, key);
  bool val = lua_isnil(L, -1) ? fallback : (lua_toboolean(L, -1) != 0);
  lua_pop(L, 1);
  return val;
}

float optFieldFloat(lua_State* L, int tableIdx, const char* key, float fallback) {
  lua_getfield(L, tableIdx, key);
  float val = lua_isnumber(L, -1) ? static_cast<float>(lua_tonumber(L, -1)) : fallback;
  lua_pop(L, 1);
  return val;
}

bool hasField(lua_State* L, int tableIdx, const char* key) {
  lua_getfield(L, tableIdx, key);
  const bool present = !lua_isnil(L, -1);
  lua_pop(L, 1);
  return present;
}

uint32_t parseRgbaValue(lua_State* L, int idx) {
  if (lua_isnumber(L, idx)) {
    return static_cast<uint32_t>(lua_tonumber(L, idx));
  }
  if (lua_isstring(L, idx)) {
    const char* raw = lua_tostring(L, idx);
    if (!raw || raw[0] == '\0') return 0u;
    if (raw[0] == '#') ++raw;
    const size_t len = std::char_traits<char>::length(raw);
    if (len == 6u || len == 8u) {
      char* end = nullptr;
      const unsigned long parsed = std::strtoul(raw, &end, 16);
      if (end && *end == '\0') {
        return (len == 6u) ? ((static_cast<uint32_t>(parsed) << 8) | 0xFFu)
                           : static_cast<uint32_t>(parsed);
      }
    }
  }
  return 0u;
}

uint32_t optFieldColor(lua_State* L, int tableIdx, const char* key) {
  lua_getfield(L, tableIdx, key);
  const uint32_t c = parseRgbaValue(L, -1);
  lua_pop(L, 1);
  return c;
}

std::string sanitizeCanvasKey(const char* rawTitle) {
  std::string out = "lua.canvas.";
  if (!rawTitle || rawTitle[0] == '\0') return out + "default";
  for (const unsigned char* p = reinterpret_cast<const unsigned char*>(rawTitle); *p; ++p) {
    if (std::isalnum(*p)) out.push_back(static_cast<char>(std::tolower(*p)));
    else if (out.back() != '_') out.push_back('_');
  }
  return out;
}

GridLockPanelDockArea parseDockArea(const char* s) {
  const std::string lo = toLowerCopy(s);
  if (lo == "right") return GRIDLOCK_PANEL_DOCK_RIGHT;
  if (lo == "popup" || lo == "floating") return GRIDLOCK_PANEL_DOCK_POPUP;
  return GRIDLOCK_PANEL_DOCK_BOTTOM;
}

gridlock_draw_op_t parseDrawOp(lua_State* L, int tableIdx) {
  lua_getfield(L, tableIdx, "op");
  if (lua_isnil(L, -1)) {
    lua_pop(L, 1);
    lua_getfield(L, tableIdx, "type");
  }
  gridlock_draw_op_t op = GRIDLOCK_DRAW_CLEAR;
  if (lua_isnumber(L, -1)) {
    op = static_cast<gridlock_draw_op_t>(lua_tointeger(L, -1));
  } else if (lua_isstring(L, -1)) {
    const std::string lo = toLowerCopy(lua_tostring(L, -1));
    if (lo == "line") op = GRIDLOCK_DRAW_LINE;
    else if (lo == "polyline") op = GRIDLOCK_DRAW_POLYLINE;
    else if (lo == "rect") op = GRIDLOCK_DRAW_RECT;
    else if (lo == "circle") op = GRIDLOCK_DRAW_CIRCLE;
    else if (lo == "text") op = GRIDLOCK_DRAW_TEXT;
    else op = GRIDLOCK_DRAW_CLEAR;
  }
  lua_pop(L, 1);
  return op;
}

gridlock_colormap_t parseColormap(const char* s) {
  const std::string lo = toLowerCopy(s);
  if (lo == "plasma") return GRIDLOCK_CMAP_PLASMA;
  if (lo == "coolwarm") return GRIDLOCK_CMAP_COOLWARM;
  if (lo == "grayscale" || lo == "gray" || lo == "grey") return GRIDLOCK_CMAP_GRAYSCALE;
  return GRIDLOCK_CMAP_VIRIDIS;
}

void GRIDLOCK_CALL trampolineCanvasClickFn(void* userData,
                                           gridlock_panel_id_t panelId,
                                           float worldX,
                                           float worldY,
                                           int32_t gridRow,
                                           int32_t gridCol,
                                           int32_t button) noexcept {
  auto* slot = static_cast<LuaCallbackSlot*>(userData);
  if (!slot || !slot->runtime || !slot->runtime->state() || slot->luaFuncRef == LUA_NOREF) return;
  LuaVmRuntime* rt = slot->runtime;
  lua_State* L = rt->state();
  lua_rawgeti(L, LUA_REGISTRYINDEX, slot->luaFuncRef);
  lua_createtable(L, 0, 6);
  lua_pushnumber(L, static_cast<lua_Number>(worldX));
  lua_setfield(L, -2, "x");
  lua_pushnumber(L, static_cast<lua_Number>(worldY));
  lua_setfield(L, -2, "y");
  lua_pushinteger(L, gridRow);
  lua_setfield(L, -2, "row");
  lua_pushinteger(L, gridCol);
  lua_setfield(L, -2, "col");
  lua_pushinteger(L, button);
  lua_setfield(L, -2, "button");
  lua_pushinteger(L, static_cast<lua_Integer>(panelId));
  lua_setfield(L, -2, "panel_id");
  (void)rt->runProtectedCall(1, 0, "gl.ui.canvas_on_click");
}

void GRIDLOCK_CALL trampolineCanvasKeyFn(void* userData,
                                         gridlock_panel_id_t panelId,
                                         const char* keyUtf8,
                                         int32_t qtKey,
                                         uint32_t modifiers) noexcept {
  auto* slot = static_cast<LuaCallbackSlot*>(userData);
  if (!slot || !slot->runtime || !slot->runtime->state() || slot->luaFuncRef == LUA_NOREF) return;
  LuaVmRuntime* rt = slot->runtime;
  lua_State* L = rt->state();
  lua_rawgeti(L, LUA_REGISTRYINDEX, slot->luaFuncRef);
  lua_createtable(L, 0, 7);
  lua_pushstring(L, keyUtf8 ? keyUtf8 : "");
  lua_setfield(L, -2, "key");
  lua_pushinteger(L, qtKey);
  lua_setfield(L, -2, "code");
  lua_pushinteger(L, static_cast<lua_Integer>(modifiers));
  lua_setfield(L, -2, "modifiers");
  lua_pushboolean(L, (modifiers & 1u) != 0u ? 1 : 0);
  lua_setfield(L, -2, "shift");
  lua_pushboolean(L, (modifiers & 2u) != 0u ? 1 : 0);
  lua_setfield(L, -2, "ctrl");
  lua_pushboolean(L, (modifiers & 4u) != 0u ? 1 : 0);
  lua_setfield(L, -2, "alt");
  lua_pushinteger(L, static_cast<lua_Integer>(panelId));
  lua_setfield(L, -2, "panel_id");
  (void)rt->runProtectedCall(1, 0, "gl.ui.canvas_on_key");
}

int l_ui_create_canvas(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->create_panel) return 0;
  std::string key, title, locStr;
  if (lua_istable(L, 1)) {
    const char* k = optFieldString(L, 1, "key", key);
    const char* t = optFieldString(L, 1, "title", title);
    if (!optFieldString(L, 1, "location", locStr)) (void)optFieldString(L, 1, "dock", locStr);
    if (!t) title = k ? k : "Canvas";
    if (!k) key = sanitizeCanvasKey(title.c_str());
  } else {
    title = luaL_checkstring(L, 1);
    locStr = luaL_optstring(L, 2, "bottom");
    key = lua_isstring(L, 3) ? std::string(lua_tostring(L, 3)) : sanitizeCanvasKey(title.c_str());
  }
  gridlock_panel_desc_t desc{};
  desc.struct_size = static_cast<uint32_t>(sizeof(desc));
  desc.panel_key_utf8 = key.c_str();
  desc.title_utf8 = title.c_str();
  desc.kind = GRIDLOCK_PANEL_CANVAS;
  desc.dock_area = parseDockArea(locStr.c_str());
  gridlock_panel_id_t pid = GRIDLOCK_INVALID_PANEL_ID;
  if (rt->host()->ui->create_panel(rt->host()->host_ctx, &desc, &pid) != GRIDLOCK_OK) {
    lua_pushnil(L);
    return 1;
  }
  rt->trackPanel(pid);
  lua_pushinteger(L, static_cast<lua_Integer>(pid));
  return 1;
}

int l_ui_canvas_draw(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->canvas_submit_commands) return 0;
  const auto pid = static_cast<gridlock_panel_id_t>(luaL_checkinteger(L, 1));
  luaL_checktype(L, 2, LUA_TTABLE);
  const size_t n = std::min<size_t>(glLuaRawLen(L, 2), 65536u);
  std::vector<gridlock_draw_cmd_t> cmds(n);
  std::vector<std::vector<gridlock_point_f_t>> polyStorage(n);
  std::vector<std::string> textStorage(n);

  for (size_t i = 0u; i < n; ++i) {
    lua_rawgeti(L, 2, static_cast<int>(i + 1u));
    auto& c = cmds[i];
    c.struct_size = static_cast<uint32_t>(sizeof(gridlock_draw_cmd_t));
    if (lua_istable(L, -1)) {
      const int idx = lua_gettop(L);
      c.op = parseDrawOp(L, idx);
      const bool hasX0 = hasField(L, idx, "x0");
      const bool hasY0 = hasField(L, idx, "y0");
      c.x = hasX0 ? optFieldFloat(L, idx, "x0", 0.0f)
                  : (hasField(L, idx, "x1") ? optFieldFloat(L, idx, "x1", 0.0f) : optFieldFloat(L, idx, "x", 0.0f));
      c.y = hasY0 ? optFieldFloat(L, idx, "y0", 0.0f)
                  : (hasField(L, idx, "y1") ? optFieldFloat(L, idx, "y1", 0.0f) : optFieldFloat(L, idx, "y", 0.0f));
      if (hasField(L, idx, "w")) {
        c.w = optFieldFloat(L, idx, "w", 0.0f);
      } else if (hasField(L, idx, "x2")) {
        c.w = optFieldFloat(L, idx, "x2", 0.0f);
      } else if (hasX0 && hasField(L, idx, "x1")) {
        const float x1Val = optFieldFloat(L, idx, "x1", 0.0f);
        c.w = (c.op == GRIDLOCK_DRAW_RECT) ? (x1Val - c.x) : x1Val;
      } else {
        c.w = 0.0f;
      }
      if (hasField(L, idx, "h")) {
        c.h = optFieldFloat(L, idx, "h", 0.0f);
      } else if (hasField(L, idx, "y2")) {
        c.h = optFieldFloat(L, idx, "y2", 0.0f);
      } else if (hasY0 && hasField(L, idx, "y1")) {
        const float y1Val = optFieldFloat(L, idx, "y1", 0.0f);
        c.h = (c.op == GRIDLOCK_DRAW_RECT) ? (y1Val - c.y) : y1Val;
      } else {
        c.h = 0.0f;
      }
      c.radius = hasField(L, idx, "r") ? optFieldFloat(L, idx, "r", 0.0f) : optFieldFloat(L, idx, "radius", 0.0f);
      c.stroke_width = optFieldFloat(L, idx, "width", optFieldFloat(L, idx, "stroke_width", 1.5f));
      uint32_t col = optFieldColor(L, idx, "color");
      if (col == 0u) col = optFieldColor(L, idx, "rgba");
      c.rgba_stroke = optFieldColor(L, idx, "stroke");
      if (c.rgba_stroke == 0u && c.op != GRIDLOCK_DRAW_CLEAR) c.rgba_stroke = col;
      c.rgba_fill = optFieldColor(L, idx, "fill");
      if (c.rgba_fill == 0u && (c.op == GRIDLOCK_DRAW_CLEAR || optFieldBool(L, idx, "filled", false))) {
        c.rgba_fill = (col != 0u) ? col : c.rgba_stroke;
      }
      c.font_pt = optFieldFloat(L, idx, "font_pt", 9.0f);
      c.text_utf8 = optFieldString(L, idx, "text", textStorage[i]);

      lua_getfield(L, idx, "points");
      if (lua_istable(L, -1)) {
        const int pIdx = lua_gettop(L);
        const size_t pn = std::min<size_t>(glLuaRawLen(L, pIdx), 65536u);
        polyStorage[i].reserve(pn);
        for (size_t j = 1u; j <= pn; ++j) {
          lua_rawgeti(L, pIdx, static_cast<int>(j));
          if (lua_istable(L, -1)) {
            const int ptIdx = lua_gettop(L);
            float px = 0.0f, py = 0.0f;
            if (hasField(L, ptIdx, "x")) {
              px = optFieldFloat(L, ptIdx, "x", 0.0f);
              py = optFieldFloat(L, ptIdx, "y", 0.0f);
            } else {
              lua_rawgeti(L, ptIdx, 1); px = static_cast<float>(lua_tonumber(L, -1)); lua_pop(L, 1);
              lua_rawgeti(L, ptIdx, 2); py = static_cast<float>(lua_tonumber(L, -1)); lua_pop(L, 1);
            }
            polyStorage[i].push_back(gridlock_point_f_t{px, py});
          }
          lua_pop(L, 1);
        }
        c.points = polyStorage[i].empty() ? nullptr : polyStorage[i].data();
        c.point_count = static_cast<uint32_t>(polyStorage[i].size());
      }
      lua_pop(L, 1);
    }
    lua_pop(L, 1);
  }
  const GridLockStatus st = rt->host()->ui->canvas_submit_commands(
      rt->host()->host_ctx, pid, cmds.empty() ? nullptr : cmds.data(), static_cast<uint32_t>(cmds.size()));
  lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_ui_canvas_heatmap(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->canvas_blit_scalar_grid) return 0;
  const auto pid = static_cast<gridlock_panel_id_t>(luaL_checkinteger(L, 1));
  luaL_checktype(L, 2, LUA_TTABLE);

  uint32_t rows = 0u, cols = 0u;
  std::vector<float> flat;
  const size_t outerN = glLuaRawLen(L, 2);
  if (outerN == 0u) { lua_pushboolean(L, 0); return 1; }

  lua_rawgeti(L, 2, 1);
  const bool is2d = lua_istable(L, -1);
  lua_pop(L, 1);
  if (is2d) {
    rows = static_cast<uint32_t>(std::min<size_t>(outerN, 4096u));
    lua_rawgeti(L, 2, 1);
    cols = static_cast<uint32_t>(std::min<size_t>(glLuaRawLen(L, -1), 4096u));
    lua_pop(L, 1);
    if (rows == 0u || cols == 0u) { lua_pushboolean(L, 0); return 1; }
    flat.assign(static_cast<size_t>(rows) * cols, 0.0f);
    for (uint32_t r = 0u; r < rows; ++r) {
      lua_rawgeti(L, 2, static_cast<int>(r + 1u));
      if (lua_istable(L, -1)) {
        const int rIdx = lua_gettop(L);
        const uint32_t rn = static_cast<uint32_t>(std::min<size_t>(glLuaRawLen(L, rIdx), cols));
        for (uint32_t c = 0u; c < rn; ++c) {
          lua_rawgeti(L, rIdx, static_cast<int>(c + 1u));
          flat[static_cast<size_t>(r) * cols + c] = static_cast<float>(lua_tonumber(L, -1));
          lua_pop(L, 1);
        }
      }
      lua_pop(L, 1);
    }
  } else if (lua_istable(L, 3)) {
    rows = static_cast<uint32_t>(std::max<lua_Integer>(0, optFieldInt(L, 3, "rows", 0)));
    cols = static_cast<uint32_t>(std::max<lua_Integer>(0, optFieldInt(L, 3, "cols", 0)));
    if (rows == 0u || cols == 0u || static_cast<size_t>(rows) * cols > outerN) {
      lua_pushboolean(L, 0); return 1;
    }
    flat.resize(static_cast<size_t>(rows) * cols);
    for (size_t i = 0u; i < flat.size(); ++i) {
      lua_rawgeti(L, 2, static_cast<int>(i + 1u));
      flat[i] = static_cast<float>(lua_tonumber(L, -1));
      lua_pop(L, 1);
    }
  } else {
    lua_pushboolean(L, 0);
    return 1;
  }

  float autoMin = std::numeric_limits<float>::max(), autoMax = std::numeric_limits<float>::lowest();
  for (float v : flat) {
    if (std::isfinite(v)) { autoMin = std::min(autoMin, v); autoMax = std::max(autoMax, v); }
  }
  if (autoMin > autoMax) { autoMin = 0.0f; autoMax = 1.0f; }

  float vmin = autoMin, vmax = autoMax;
  gridlock_colormap_t cmap = GRIDLOCK_CMAP_VIRIDIS;
  if (lua_istable(L, 3)) {
    vmin = optFieldFloat(L, 3, "vmin", autoMin);
    vmax = optFieldFloat(L, 3, "vmax", autoMax);
    std::string cmapStr;
    if (const char* cm = optFieldString(L, 3, "colormap", cmapStr); cm) cmap = parseColormap(cm);
    else if (const char* cm2 = optFieldString(L, 3, "cmap", cmapStr); cm2) cmap = parseColormap(cm2);
  }
  const GridLockStatus st = rt->host()->ui->canvas_blit_scalar_grid(
      rt->host()->host_ctx, pid, flat.data(), rows, cols, vmin, vmax, cmap);
  lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_ui_canvas_blit(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->canvas_blit_rgba) return 0;
  const auto pid = static_cast<gridlock_panel_id_t>(luaL_checkinteger(L, 1));
  const auto w = static_cast<uint32_t>(std::max<lua_Integer>(0, luaL_checkinteger(L, 3)));
  const auto h = static_cast<uint32_t>(std::max<lua_Integer>(0, luaL_checkinteger(L, 4)));
  if (w == 0u || h == 0u || w > 4096u || h > 4096u) { lua_pushboolean(L, 0); return 1; }
  const size_t needBytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;

  std::vector<uint8_t> bytes;
  const uint8_t* ptr = nullptr;
  if (lua_isstring(L, 2)) {
    size_t len = 0u;
    const char* raw = lua_tolstring(L, 2, &len);
    if (!raw || len < needBytes) { lua_pushboolean(L, 0); return 1; }
    ptr = reinterpret_cast<const uint8_t*>(raw);
  } else if (lua_istable(L, 2)) {
    if (glLuaRawLen(L, 2) < needBytes) { lua_pushboolean(L, 0); return 1; }
    bytes.resize(needBytes);
    for (size_t i = 0u; i < needBytes; ++i) {
      lua_rawgeti(L, 2, static_cast<int>(i + 1u));
      bytes[i] = static_cast<uint8_t>(std::clamp<lua_Integer>(lua_tointeger(L, -1), 0, 255));
      lua_pop(L, 1);
    }
    ptr = bytes.data();
  } else {
    lua_pushboolean(L, 0);
    return 1;
  }
  const GridLockStatus st = rt->host()->ui->canvas_blit_rgba(rt->host()->host_ctx, pid, ptr, w, h);
  lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_ui_canvas_on_click(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->canvas_set_click_handler) return 0;
  const auto pid = static_cast<gridlock_panel_id_t>(luaL_checkinteger(L, 1));
  if (lua_isnil(L, 2)) {
    const GridLockStatus st = rt->host()->ui->canvas_set_click_handler(rt->host()->host_ctx, pid, nullptr, nullptr);
    lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
    return 1;
  }
  luaL_checktype(L, 2, LUA_TFUNCTION);
  LuaCallbackSlot* slot = rt->retainCallback(2);
  const GridLockStatus st = rt->host()->ui->canvas_set_click_handler(
      rt->host()->host_ctx, pid, &trampolineCanvasClickFn, slot);
  if (st != GRIDLOCK_OK) rt->releaseCallbackSlot(slot);
  lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_ui_canvas_on_key(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->canvas_set_key_handler) return 0;
  const auto pid = static_cast<gridlock_panel_id_t>(luaL_checkinteger(L, 1));
  if (lua_isnil(L, 2)) {
    const GridLockStatus st = rt->host()->ui->canvas_set_key_handler(rt->host()->host_ctx, pid, nullptr, nullptr);
    lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
    return 1;
  }
  luaL_checktype(L, 2, LUA_TFUNCTION);
  LuaCallbackSlot* slot = rt->retainCallback(2);
  const GridLockStatus st = rt->host()->ui->canvas_set_key_handler(
      rt->host()->host_ctx, pid, &trampolineCanvasKeyFn, slot);
  if (st != GRIDLOCK_OK) rt->releaseCallbackSlot(slot);
  lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

}  // namespace

void registerLuaCanvasBindings(lua_State* L, int uiTableIdx) {
  static constexpr luaL_Reg kCanvasFuncs[] = {
      {"create_canvas", &l_ui_create_canvas},
      {"canvas_draw", &l_ui_canvas_draw},
      {"canvas_heatmap", &l_ui_canvas_heatmap},
      {"canvas_blit", &l_ui_canvas_blit},
      {"canvas_on_click", &l_ui_canvas_on_click},
      {"canvas_on_key", &l_ui_canvas_on_key},
      {nullptr, nullptr},
  };
  lua_pushvalue(L, uiTableIdx);
  glLuaSetFuncs(L, kCanvasFuncs, 0);
  lua_pop(L, 1);
}

}  // namespace gridlock::lua_host
