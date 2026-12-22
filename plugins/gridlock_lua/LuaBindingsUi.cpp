/**
 * @file LuaBindingsUi.cpp
 * @brief Binds `gl.ui` panels, popups, status segments, prompts, panes, and menu items onto GridLock's pure-C99 v2.0 `gridlock_ui_api_t` vtable.
 */

#include "LuaBindingHelpers.hpp"
#include "LuaVmRuntime.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <string>
#include <vector>

namespace gridlock::lua_host {

namespace {

std::string sanitizePanelKey(const char* rawTitle) {
  std::string out = "lua.panel.";
  if (!rawTitle || rawTitle[0] == '\0') return out + "default";
  for (const unsigned char* p = reinterpret_cast<const unsigned char*>(rawTitle); *p; ++p) {
    if (std::isalnum(*p)) out.push_back(static_cast<char>(std::tolower(*p)));
    else if (out.back() != '_') out.push_back('_');
  }
  return out;
}

GridLockPanelKind parsePanelKind(const char* s) {
  const std::string lo = toLowerCopy(s);
  if (lo == "tree") return GRIDLOCK_PANEL_TREE;
  if (lo == "text") return GRIDLOCK_PANEL_TEXT;
  if (lo == "custom_buffer") return GRIDLOCK_PANEL_CUSTOM_BUFFER;
  if (lo == "canvas") return GRIDLOCK_PANEL_CANVAS;
  return GRIDLOCK_PANEL_TABLE;
}

GridLockPanelDockArea parseDockArea(const char* s) {
  const std::string lo = toLowerCopy(s);
  if (lo == "right") return GRIDLOCK_PANEL_DOCK_RIGHT;
  if (lo == "popup" || lo == "floating") return GRIDLOCK_PANEL_DOCK_POPUP;
  return GRIDLOCK_PANEL_DOCK_BOTTOM;
}

GridLockStatus GRIDLOCK_CALL trampolineStatusClickFn(void* pluginCtx,
                                                     const gridlock_host_api_t* /*host*/,
                                                     const char* itemIdUtf8) noexcept {
  try {
    const auto cb = LuaVmRuntime::resolveCallback(pluginCtx);
    if (!cb.has_value()) return GRIDLOCK_ERR_INVALID_ARG;
    lua_State* L = cb->state;
    lua_rawgeti(L, LUA_REGISTRYINDEX, cb->luaFuncRef);
    lua_pushstring(L, itemIdUtf8 ? itemIdUtf8 : "");
    return cb->runtime->runProtectedCall(1, 0, "gl.ui.status_segment_click") ? GRIDLOCK_OK : GRIDLOCK_ERR_EVAL_FAILED;
  } catch (...) {
    return GRIDLOCK_ERR_EVAL_FAILED;
  }
}

void GRIDLOCK_CALL trampolinePromptReplyFn(void* userData,
                                           bool accepted,
                                           const char* valueUtf8) noexcept {
  try {
    const auto cb = LuaVmRuntime::resolveCallback(userData);
    if (!cb.has_value()) return;
    lua_State* L = cb->state;
    lua_rawgeti(L, LUA_REGISTRYINDEX, cb->luaFuncRef);
    lua_pushboolean(L, accepted ? 1 : 0);
    lua_pushstring(L, valueUtf8 ? valueUtf8 : "");
    (void)cb->runtime->runProtectedCall(2, 0, "gl.ui.prompt_input");
    LuaVmRuntime::releaseCallbackHandle(userData);
  } catch (...) {
    LuaVmRuntime::releaseCallbackHandle(userData);
  }
}

int l_ui_create_panel(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->create_panel) return 0;
  const bool argIsString = lua_isstring(L, 1) != 0;
  const char* arg2Dock = argIsString ? luaL_optstring(L, 2, "bottom") : nullptr;
  const char* arg3Kind = argIsString ? luaL_optstring(L, 3, "table") : nullptr;
  if (!argIsString) {
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_getfield(L, 1, "key");
    const bool hasKey = lua_isstring(L, -1) != 0;
    lua_pop(L, 1);
    lua_getfield(L, 1, "title");
    const bool hasTitle = lua_isstring(L, -1) != 0;
    lua_pop(L, 1);
    if (!hasKey && !hasTitle) return luaL_error(L, "gl.ui.create_panel requires 'key' or 'title'");
  }
  std::string key, title, kindStr, dockStr;
  std::vector<std::string> colStorage;
  std::vector<const char*> colPtrs;
  uint64_t customBufId = 0u;
  uint32_t faIconCode = 0u;

  if (argIsString) {
    title = lua_tostring(L, 1);
    key = sanitizePanelKey(title.c_str());
    dockStr = arg2Dock ? arg2Dock : "bottom";
    kindStr = arg3Kind ? arg3Kind : "table";
  } else {
    const char* keyRaw = optFieldString(L, 1, "key", key);
    const char* titleRaw = optFieldString(L, 1, "title", title);
    (void)optFieldString(L, 1, "kind", kindStr);
    if (!optFieldString(L, 1, "dock", dockStr)) (void)optFieldString(L, 1, "location", dockStr);
    if (!keyRaw) key = sanitizePanelKey(titleRaw ? titleRaw : "");
    if (!titleRaw) title = key;
    lua_getfield(L, 1, "columns");
    if (lua_istable(L, -1)) {
      const int cIdx = lua_gettop(L);
      const size_t n = glLuaRawLen(L, cIdx);
      colStorage.reserve(n);
      for (size_t i = 1u; i <= n; ++i) {
        lua_rawgeti(L, cIdx, static_cast<int>(i));
        colStorage.emplace_back(lua_tostring(L, -1) ? lua_tostring(L, -1) : "");
        lua_pop(L, 1);
      }
      for (const auto& s : colStorage) colPtrs.push_back(s.c_str());
    }
    lua_pop(L, 1);
    customBufId = static_cast<uint64_t>(std::max<lua_Integer>(0, optFieldInt(L, 1, "custom_buffer_id", 0)));
    faIconCode = static_cast<uint32_t>(std::max<lua_Integer>(0, optFieldInt(L, 1, "fa_icon", 0)));
  }

  gridlock_panel_desc_t desc = {};
  desc.struct_size = static_cast<uint32_t>(sizeof(desc));
  desc.fa_icon_code = faIconCode;
  desc.panel_key_utf8 = key.c_str();
  desc.title_utf8 = title.c_str();
  desc.kind = parsePanelKind(kindStr.c_str());
  desc.dock_area = parseDockArea(dockStr.c_str());
  desc.column_headers_utf8 = colPtrs.empty() ? nullptr : colPtrs.data();
  desc.column_count = colPtrs.size();
  desc.custom_buffer_id = customBufId;

  gridlock_panel_id_t pid = GRIDLOCK_INVALID_PANEL_ID;
  if (rt->host()->ui->create_panel(rt->host()->host_ctx, &desc, &pid) != GRIDLOCK_OK) {
    lua_pushnil(L);
    return 1;
  }
  rt->trackPanel(pid);
  lua_pushinteger(L, static_cast<lua_Integer>(pid));
  return 1;
}

int l_ui_update_panel_rows(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->update_panel_rows) return 0;
  const auto pid = static_cast<gridlock_panel_id_t>(luaL_checkinteger(L, 1));
  luaL_checktype(L, 2, LUA_TTABLE);
  const size_t n = glLuaRawLen(L, 2);

  struct RowStorage {
    std::string id;
    std::string parentId;
    std::string color;
    std::string tooltip;
    std::vector<std::string> cells;
    std::vector<const char*> cellPtrs;
  };
  std::vector<RowStorage> store(n);
  std::vector<gridlock_panel_row_t> rows(n);

  for (size_t i = 0u; i < n; ++i) {
    lua_rawgeti(L, 2, static_cast<int>(i + 1u));
    if (lua_istable(L, -1)) {
      const int rIdx = lua_gettop(L);
      rows[i].struct_size = static_cast<uint32_t>(sizeof(gridlock_panel_row_t));
      rows[i].row_id_utf8 = optFieldString(L, rIdx, "id", store[i].id);
      rows[i].parent_row_id_utf8 = optFieldString(L, rIdx, "parent_id", store[i].parentId);
      rows[i].color_token_utf8 = optFieldString(L, rIdx, "color", store[i].color);
      rows[i].tooltip_utf8 = optFieldString(L, rIdx, "tooltip", store[i].tooltip);
      lua_getfield(L, rIdx, "cells");
      if (lua_istable(L, -1)) {
        const int cIdx = lua_gettop(L);
        const size_t cn = glLuaRawLen(L, cIdx);
        store[i].cells.reserve(cn);
        for (size_t j = 1u; j <= cn; ++j) {
          lua_rawgeti(L, cIdx, static_cast<int>(j));
          store[i].cells.emplace_back(lua_tostring(L, -1) ? lua_tostring(L, -1) : "");
          lua_pop(L, 1);
        }
        for (const auto& cs : store[i].cells) store[i].cellPtrs.push_back(cs.c_str());
        rows[i].cells_utf8 = store[i].cellPtrs.empty() ? nullptr : store[i].cellPtrs.data();
        rows[i].cell_count = store[i].cellPtrs.size();
      }
      lua_pop(L, 1);
    }
    lua_pop(L, 1);
  }

  const GridLockStatus st = rt->host()->ui->update_panel_rows(
      rt->host()->host_ctx, pid, rows.empty() ? nullptr : rows.data(), rows.size());
  lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_ui_close_panel(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->close_panel) return 0;
  const auto pid = static_cast<gridlock_panel_id_t>(luaL_checkinteger(L, 1));
  lua_pushboolean(L, rt->host()->ui->close_panel(rt->host()->host_ctx, pid) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_ui_open_popup(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->open_popup) return 0;
  luaL_checktype(L, 1, LUA_TTABLE);
  std::string title, body;
  gridlock_popup_desc_t desc = {};
  desc.struct_size = static_cast<uint32_t>(sizeof(desc));
  desc.title_utf8 = optFieldString(L, 1, "title", title);
  desc.body_utf8 = optFieldString(L, 1, "body", body);
  desc.anchor_buffer_id = static_cast<uint64_t>(std::max<lua_Integer>(0, optFieldInt(L, 1, "buffer_id", 0)));
  desc.anchor_line = static_cast<uint32_t>(std::max<lua_Integer>(1, optFieldInt(L, 1, "line", 1)));
  desc.anchor_col = static_cast<uint32_t>(std::max<lua_Integer>(0, optFieldInt(L, 1, "col", 0)));
  desc.width_px = static_cast<uint32_t>(std::max<lua_Integer>(120, optFieldInt(L, 1, "width", 280)));
  desc.height_px = static_cast<uint32_t>(std::max<lua_Integer>(48, optFieldInt(L, 1, "height", 96)));
  desc.border = optFieldBool(L, 1, "border", true);
  desc.focusable = optFieldBool(L, 1, "focusable", false);
  gridlock_popup_id_t popId = GRIDLOCK_INVALID_POPUP_ID;
  if (rt->host()->ui->open_popup(rt->host()->host_ctx, &desc, &popId) != GRIDLOCK_OK) {
    lua_pushnil(L);
    return 1;
  }
  rt->trackPopup(popId);
  lua_pushinteger(L, static_cast<lua_Integer>(popId));
  return 1;
}

int l_ui_close_popup(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->close_popup) return 0;
  const auto popId = static_cast<gridlock_popup_id_t>(luaL_checkinteger(L, 1));
  lua_pushboolean(L, rt->host()->ui->close_popup(rt->host()->host_ctx, popId) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_ui_set_status_segment(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->set_status_segment) return 0;
  const char* segId = luaL_checkstring(L, 1);
  const char* text = luaL_checkstring(L, 2);
  std::string tip, color;
  gridlock_status_segment_desc_t desc = {};
  desc.struct_size = static_cast<uint32_t>(sizeof(desc));
  desc.segment_id_utf8 = segId;
  desc.text_utf8 = text;
  void* slot = nullptr;
  if (lua_istable(L, 3)) {
    desc.tooltip_utf8 = optFieldString(L, 3, "tooltip", tip);
    desc.color_token_utf8 = optFieldString(L, 3, "color", color);
    desc.priority = static_cast<int32_t>(optFieldInt(L, 3, "priority", 0));
    desc.fa_icon_code = static_cast<uint32_t>(std::max<lua_Integer>(0, optFieldInt(L, 3, "fa_icon", 0)));
    lua_getfield(L, 3, "on_click");
    if (lua_isfunction(L, -1)) {
      slot = rt->retainCallback(-1, segId);
      desc.on_click = &trampolineStatusClickFn;
      desc.plugin_ctx = slot;
    }
    lua_pop(L, 1);
  }
  const GridLockStatus st = rt->host()->ui->set_status_segment(rt->host()->host_ctx, &desc);
  if (st == GRIDLOCK_OK) rt->trackStatusSegment(segId);
  else if (slot) rt->releaseCallbackSlot(slot);
  lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_ui_remove_status_segment(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->remove_status_segment) return 0;
  const char* segId = luaL_checkstring(L, 1);
  lua_pushboolean(L, rt->host()->ui->remove_status_segment(rt->host()->host_ctx, segId) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_ui_prompt_input(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->prompt_input) return 0;
  luaL_checktype(L, 1, LUA_TTABLE);
  luaL_checktype(L, 2, LUA_TFUNCTION);
  std::string title, label, defVal, ph;
  gridlock_prompt_desc_t desc = {};
  desc.struct_size = static_cast<uint32_t>(sizeof(desc));
  desc.title_utf8 = optFieldString(L, 1, "title", title);
  desc.label_utf8 = optFieldString(L, 1, "label", label);
  desc.default_value_utf8 = optFieldString(L, 1, "default", defVal);
  desc.placeholder_utf8 = optFieldString(L, 1, "placeholder", ph);
  void* slot = rt->retainCallback(2);
  const GridLockStatus st = rt->host()->ui->prompt_input(rt->host()->host_ctx, &desc, &trampolinePromptReplyFn, slot);
  if (st != GRIDLOCK_OK) rt->releaseCallbackSlot(slot);
  lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_ui_get_active_pane(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->get_active_pane_id) return 0;
  lua_pushinteger(L, static_cast<lua_Integer>(rt->host()->ui->get_active_pane_id(rt->host()->host_ctx)));
  return 1;
}

int l_ui_split_pane(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->split_pane) return 0;
  int32_t ori = GRIDLOCK_SPLIT_VERTICAL;
  if (lua_isnumber(L, 1)) {
    ori = static_cast<int32_t>(lua_tointeger(L, 1));
  } else if (lua_isstring(L, 1)) {
    const std::string lo = toLowerCopy(lua_tostring(L, 1));
    ori = (lo == "horizontal" || lo == "h" || lo == "sp") ? GRIDLOCK_SPLIT_HORIZONTAL
                                                          : GRIDLOCK_SPLIT_VERTICAL;
  }
  const char* filePath = luaL_optstring(L, 2, nullptr);
  const uint64_t newPane = rt->host()->ui->split_pane(rt->host()->host_ctx, ori, filePath);
  if (newPane == 0u) lua_pushnil(L);
  else lua_pushinteger(L, static_cast<lua_Integer>(newPane));
  return 1;
}

int l_ui_focus_pane(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->focus_pane) return 0;
  const auto pid = static_cast<uint64_t>(luaL_checkinteger(L, 1));
  lua_pushboolean(L, rt->host()->ui->focus_pane(rt->host()->host_ctx, pid) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_ui_close_pane(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->close_pane) return 0;
  const auto pid = static_cast<uint64_t>(luaL_checkinteger(L, 1));
  lua_pushboolean(L, rt->host()->ui->close_pane(rt->host()->host_ctx, pid) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

GridLockStatus GRIDLOCK_CALL trampolineUiMenuCommandFn(void* pluginCtx,
                                                       const char* commandIdUtf8,
                                                       const char* argsUtf8) noexcept {
  try {
    const auto cb = LuaVmRuntime::resolveCallback(pluginCtx);
    if (!cb.has_value()) return GRIDLOCK_ERR_INVALID_ARG;
    lua_State* L = cb->state;
    lua_rawgeti(L, LUA_REGISTRYINDEX, cb->luaFuncRef);
    lua_pushstring(L, argsUtf8 ? argsUtf8 : "");
    lua_pushstring(L, commandIdUtf8 ? commandIdUtf8 : "");
    (void)cb->runtime->runProtectedCall(2, 0, "gl.ui.add_menu_item");
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL trampolineUiMenuSepFn(void*, const char*, const char*) noexcept {
  return GRIDLOCK_OK;
}

bool registerUiMenuSeparator(LuaVmRuntime* rt, const std::string& menuPath) {
  if (!rt || !rt->host()->keymap || !rt->host()->keymap->register_command) return false;
  static std::atomic<uint64_t> s_uiSepSeq{100000u};
  const std::string sepId = "lua.menu_sep_" + std::to_string(s_uiSepSeq.fetch_add(1u, std::memory_order_relaxed));
  const std::string encodedDesc = "__gl_menu__:" + menuPath;
  gridlock_command_desc_t desc = {};
  desc.struct_size = static_cast<uint32_t>(sizeof(desc));
  desc.command_id_utf8 = sepId.c_str();
  desc.title_utf8 = "__gridlock_menu_separator__";
  desc.description_utf8 = encodedDesc.c_str();
  desc.callback = &trampolineUiMenuSepFn;
  desc.plugin_ctx = nullptr;
  const GridLockStatus st = rt->host()->keymap->register_command(rt->host()->host_ctx, &desc);
  if (st == GRIDLOCK_OK) {
    rt->trackCommand(sepId);
    return true;
  }
  return false;
}

int l_ui_add_menu_separator(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt) return 0;
  std::string menuPath;
  if (lua_isstring(L, 1)) {
    menuPath = lua_tostring(L, 1);
  } else if (lua_istable(L, 1)) {
    if (!optFieldString(L, 1, "menu", menuPath)) {
      (void)optFieldString(L, 1, "menu_path", menuPath);
    }
  }
  lua_pushboolean(L, registerUiMenuSeparator(rt, menuPath) ? 1 : 0);
  return 1;
}

int l_ui_add_menu_item(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->keymap || !rt->host()->keymap->register_command) return 0;

  std::string menuPath;
  std::string title;
  std::string cmdId;
  std::string descText;
  uint32_t faIcon = 0u;
  int fnStackIdx = 0;

  if (lua_istable(L, 1)) {
    if (!optFieldString(L, 1, "menu", menuPath)) {
      (void)optFieldString(L, 1, "menu_path", menuPath);
    }
    std::string typeStr;
    if (optFieldBool(L, 1, "separator", false) ||
        (optFieldString(L, 1, "type", typeStr) && toLowerCopy(typeStr.c_str()) == "separator")) {
      lua_pushboolean(L, registerUiMenuSeparator(rt, menuPath) ? 1 : 0);
      return 1;
    }
    if (!optFieldString(L, 1, "title", title)) {
      (void)optFieldString(L, 1, "label", title);
    }
    (void)optFieldString(L, 1, "id", cmdId);
    (void)optFieldString(L, 1, "desc", descText);
    faIcon = static_cast<uint32_t>(std::max<lua_Integer>(0, optFieldInt(L, 1, "fa_icon", 0)));
    lua_getfield(L, 1, "callback");
    if (!lua_isfunction(L, -1)) {
      lua_pop(L, 1);
      lua_getfield(L, 1, "on_click");
    }
    if (!lua_isfunction(L, -1)) {
      lua_pop(L, 1);
      return luaL_error(L, "gl.ui.add_menu_item: descriptor requires 'callback' function or separator=true");
    }
    fnStackIdx = lua_gettop(L);
  } else {
    menuPath = luaL_checkstring(L, 1);
    if (lua_istable(L, 2)) {
      std::string typeStr;
      if (optFieldBool(L, 2, "separator", false) ||
          (optFieldString(L, 2, "type", typeStr) && toLowerCopy(typeStr.c_str()) == "separator")) {
        lua_pushboolean(L, registerUiMenuSeparator(rt, menuPath) ? 1 : 0);
        return 1;
      }
      return luaL_error(L, "gl.ui.add_menu_item: expected title string or {separator=true}");
    }
    title = luaL_checkstring(L, 2);
    luaL_checktype(L, 3, LUA_TFUNCTION);
    fnStackIdx = 3;
    if (lua_istable(L, 4)) {
      (void)optFieldString(L, 4, "id", cmdId);
      (void)optFieldString(L, 4, "desc", descText);
      faIcon = static_cast<uint32_t>(std::max<lua_Integer>(0, optFieldInt(L, 4, "fa_icon", 0)));
    }
  }

  if (title.empty()) {
    return luaL_error(L, "gl.ui.add_menu_item: non-empty title required");
  }
  if (cmdId.empty()) {
    static std::atomic<uint64_t> s_uiMenuItemSeq{1u};
    cmdId = "lua.menu_item_" + std::to_string(s_uiMenuItemSeq.fetch_add(1u, std::memory_order_relaxed));
  }
  const std::string encodedDesc = "__gl_menu__:" + menuPath + "\n" + descText;
  void* slot = rt->retainCallback(fnStackIdx, cmdId);
  gridlock_command_desc_t desc = {};
  desc.struct_size = static_cast<uint32_t>(sizeof(desc));
  desc.fa_icon_code = faIcon;
  desc.command_id_utf8 = cmdId.c_str();
  desc.title_utf8 = title.c_str();
  desc.description_utf8 = encodedDesc.c_str();
  desc.callback = &trampolineUiMenuCommandFn;
  desc.plugin_ctx = slot;
  const GridLockStatus st = rt->host()->keymap->register_command(rt->host()->host_ctx, &desc);
  if (st == GRIDLOCK_OK) rt->trackCommand(cmdId);
  else rt->releaseCallbackSlot(slot);
  lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

}  // namespace

void registerLuaUiBindings(lua_State* L, LuaVmRuntime* /*rt*/, int glTableIdx) {
  static constexpr luaL_Reg kUiFuncs[] = {
      {"create_panel", &l_ui_create_panel},
      {"update_panel_rows", &l_ui_update_panel_rows},
      {"close_panel", &l_ui_close_panel},
      {"open_popup", &l_ui_open_popup},
      {"close_popup", &l_ui_close_popup},
      {"set_status_segment", &l_ui_set_status_segment},
      {"remove_status_segment", &l_ui_remove_status_segment},
      {"prompt_input", &l_ui_prompt_input},
      {"get_active_pane", &l_ui_get_active_pane},
      {"split_pane", &l_ui_split_pane},
      {"focus_pane", &l_ui_focus_pane},
      {"close_pane", &l_ui_close_pane},
      {"add_menu_item", &l_ui_add_menu_item},
      {"add_menu_separator", &l_ui_add_menu_separator},
      {nullptr, nullptr},
  };
  lua_newtable(L);
  glLuaSetFuncs(L, kUiFuncs, 0);
  registerLuaCanvasBindings(L, lua_gettop(L));
  lua_setfield(L, glTableIdx, "ui");
}

}  // namespace gridlock::lua_host
