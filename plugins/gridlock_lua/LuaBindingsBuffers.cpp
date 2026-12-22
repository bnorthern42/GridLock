/**
 * @file LuaBindingsBuffers.cpp
 * @brief Binds `gl.buf`, `gl.marks` (delegated), `gl.regs`, and `gl.diag`
 *        onto GridLock's pure-C99 v2.0 `gridlock_host_api_t` vtable.
 */

#include "LuaBindingHelpers.hpp"
#include "LuaVmRuntime.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace gridlock::lua_host {

namespace {

int32_t parseDiagSeverity(lua_State* L, int tableIdx) {
  lua_getfield(L, tableIdx, "severity");
  int32_t sev = GRIDLOCK_DIAG_WARNING;
  if (lua_isnumber(L, -1)) {
    sev = static_cast<int32_t>(lua_tointeger(L, -1));
  } else if (lua_isstring(L, -1)) {
    const std::string lo = toLowerCopy(lua_tostring(L, -1));
    if (lo == "hint") sev = GRIDLOCK_DIAG_HINT;
    else if (lo == "info") sev = GRIDLOCK_DIAG_INFO;
    else if (lo == "error" || lo == "err") sev = GRIDLOCK_DIAG_ERROR;
    else sev = GRIDLOCK_DIAG_WARNING;
  }
  lua_pop(L, 1);
  return sev;
}

// --- gl.buf ---

int l_buf_open_buffer(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->open_virtual) return 0;
  const char* uri = luaL_checkstring(L, 1);
  const char* title = luaL_optstring(L, 2, uri);
  uint32_t flags = GRIDLOCK_BUF_FLAG_FOCUS_TAB;
  if (lua_istable(L, 3)) {
    flags = GRIDLOCK_BUF_FLAG_NONE;
    if (optFieldBool(L, 3, "readonly", false)) flags |= GRIDLOCK_BUF_FLAG_READONLY;
    if (optFieldBool(L, 3, "scratch", false)) flags |= GRIDLOCK_BUF_FLAG_SCRATCH;
    if (optFieldBool(L, 3, "focus", true)) flags |= GRIDLOCK_BUF_FLAG_FOCUS_TAB;
  } else if (lua_isnumber(L, 3)) {
    flags = static_cast<uint32_t>(lua_tointeger(L, 3));
  }
  gridlock_buf_id_t bid = GRIDLOCK_INVALID_BUF_ID;
  if (rt->host()->buf->open_virtual(rt->host()->host_ctx, uri, title, flags, &bid) != GRIDLOCK_OK) {
    lua_pushnil(L);
    return 1;
  }
  rt->trackBuffer(bid);
  lua_pushinteger(L, static_cast<lua_Integer>(bid));
  return 1;
}

int l_buf_close_buffer(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->close_buffer) return 0;
  const auto bid = static_cast<gridlock_buf_id_t>(luaL_checkinteger(L, 1));
  lua_pushboolean(L, rt->host()->buf->close_buffer(rt->host()->host_ctx, bid) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_buf_active(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->get_active_buffer) return 0;
  gridlock_buf_id_t bid = GRIDLOCK_INVALID_BUF_ID;
  (void)rt->host()->buf->get_active_buffer(rt->host()->host_ctx, &bid);
  lua_pushinteger(L, static_cast<lua_Integer>(bid));
  return 1;
}

int l_buf_line_count(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->get_line_count) return 0;
  const auto bid = static_cast<gridlock_buf_id_t>(luaL_checkinteger(L, 1));
  uint32_t count = 0u;
  if (rt->host()->buf->get_line_count(rt->host()->host_ctx, bid, &count) != GRIDLOCK_OK) {
    lua_pushinteger(L, 0);
    return 1;
  }
  lua_pushinteger(L, static_cast<lua_Integer>(count));
  return 1;
}

int l_buf_get_lines(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->get_lines) return 0;
  const auto bid = static_cast<gridlock_buf_id_t>(luaL_checkinteger(L, 1));
  const auto startLine = static_cast<int32_t>(luaL_optinteger(L, 2, 0));
  const auto endLine = static_cast<int32_t>(luaL_optinteger(L, 3, -1));
  size_t need = 0u;
  std::string text(4096u, '\0');
  GridLockStatus st = rt->host()->buf->get_lines(rt->host()->host_ctx, bid, startLine, endLine,
                                                 text.data(), text.size(), &need);
  if (st == GRIDLOCK_ERR_BUFFER_TOO_SMALL && need > 0u) {
    text.resize(need + 1u);
    st = rt->host()->buf->get_lines(rt->host()->host_ctx, bid, startLine, endLine,
                                    text.data(), text.size(), &need);
  }
  if (st != GRIDLOCK_OK) {
    lua_newtable(L);
    return 1;
  }
  text.resize(need);
  lua_newtable(L);
  int idx = 1;
  size_t pos = 0u;
  while (pos <= text.size()) {
    const size_t nl = text.find('\n', pos);
    const std::string line = (nl == std::string::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
    lua_pushlstring(L, line.data(), line.size());
    lua_rawseti(L, -2, idx++);
    if (nl == std::string::npos) break;
    pos = nl + 1u;
  }
  return 1;
}

int l_buf_set_lines(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->set_lines) return 0;
  const auto bid = static_cast<gridlock_buf_id_t>(luaL_checkinteger(L, 1));
  const auto startLine = static_cast<int32_t>(luaL_checkinteger(L, 2));
  const auto endLine = static_cast<int32_t>(luaL_checkinteger(L, 3));
  luaL_checktype(L, 4, LUA_TTABLE);
  const size_t n = glLuaRawLen(L, 4);
  std::vector<std::string> owned;
  std::vector<const char*> ptrs;
  owned.reserve(n);
  ptrs.reserve(n);
  for (size_t i = 1u; i <= n; ++i) {
    lua_rawgeti(L, 4, static_cast<int>(i));
    size_t len = 0u;
    const char* s = lua_tolstring(L, -1, &len);
    owned.emplace_back(s ? s : "", s ? len : 0u);
    lua_pop(L, 1);
  }
  for (const auto& s : owned) ptrs.push_back(s.c_str());
  const GridLockStatus st = rt->host()->buf->set_lines(rt->host()->host_ctx, bid, startLine, endLine,
                                                       ptrs.empty() ? nullptr : ptrs.data(), ptrs.size());
  lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_buf_get_cursor(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->get_cursor) return 0;
  const auto bid = static_cast<gridlock_buf_id_t>(luaL_checkinteger(L, 1));
  uint32_t line = 1u, col = 0u;
  (void)rt->host()->buf->get_cursor(rt->host()->host_ctx, bid, &line, &col);
  lua_pushinteger(L, static_cast<lua_Integer>(line));
  lua_pushinteger(L, static_cast<lua_Integer>(col));
  return 2;
}

int l_buf_set_cursor(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->set_cursor) return 0;
  const auto bid = static_cast<gridlock_buf_id_t>(luaL_checkinteger(L, 1));
  const auto line = static_cast<uint32_t>(std::max<lua_Integer>(1, luaL_checkinteger(L, 2)));
  const auto col = static_cast<uint32_t>(std::max<lua_Integer>(0, luaL_optinteger(L, 3, 0)));
  lua_pushboolean(L, rt->host()->buf->set_cursor(rt->host()->host_ctx, bid, line, col) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_buf_create_namespace(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->create_namespace) return 0;
  const char* name = luaL_checkstring(L, 1);
  uint32_t nsId = 0u;
  if (rt->host()->buf->create_namespace(rt->host()->host_ctx, name, &nsId) != GRIDLOCK_OK) {
    lua_pushnil(L);
    return 1;
  }
  lua_pushinteger(L, static_cast<lua_Integer>(nsId));
  return 1;
}

int l_buf_set_extmark(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->set_extmark) return 0;
  const auto bid = static_cast<gridlock_buf_id_t>(luaL_checkinteger(L, 1));
  const auto nsId = static_cast<uint32_t>(luaL_checkinteger(L, 2));
  luaL_checktype(L, 3, LUA_TTABLE);
  std::string signText, signHl, virtText, virtHl, lineHl, posStr;
  gridlock_extmark_desc_t desc = {};
  desc.struct_size = static_cast<uint32_t>(sizeof(desc));
  desc.id = static_cast<uint32_t>(std::max<lua_Integer>(0, optFieldInt(L, 3, "id", 0)));
  desc.line = static_cast<uint32_t>(std::max<lua_Integer>(1, optFieldInt(L, 3, "line", 1)));
  desc.col = static_cast<uint32_t>(std::max<lua_Integer>(0, optFieldInt(L, 3, "col", 0)));
  desc.sign_text_utf8 = optFieldString(L, 3, "sign_text", signText);
  desc.sign_hl_token_utf8 = optFieldString(L, 3, "sign_hl", signHl);
  desc.virt_text_utf8 = optFieldString(L, 3, "virt_text", virtText);
  desc.virt_text_hl_token_utf8 = optFieldString(L, 3, "virt_text_hl", virtHl);
  desc.line_hl_token_utf8 = optFieldString(L, 3, "line_hl", lineHl);
  const char* posRaw = optFieldString(L, 3, "virt_text_pos", posStr);
  desc.virt_text_pos = (posRaw && toLowerCopy(posRaw) == "overlay") ? GRIDLOCK_VIRT_TEXT_OVERLAY
                                                                     : GRIDLOCK_VIRT_TEXT_EOL;
  uint32_t outId = 0u;
  if (rt->host()->buf->set_extmark(rt->host()->host_ctx, bid, nsId, &desc, &outId) != GRIDLOCK_OK) {
    lua_pushnil(L);
    return 1;
  }
  (void)applyLuaVirtLinesOpt(L, rt, bid, nsId, outId, 3);
  lua_pushinteger(L, static_cast<lua_Integer>(outId));
  return 1;
}

int l_buf_clear_namespace(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->clear_namespace) return 0;
  const auto bid = static_cast<gridlock_buf_id_t>(luaL_checkinteger(L, 1));
  const auto nsId = static_cast<uint32_t>(luaL_checkinteger(L, 2));
  lua_pushboolean(L, rt->host()->buf->clear_namespace(rt->host()->host_ctx, bid, nsId) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_buf_set_fold(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->set_fold_state) return 0;
  const auto bid = static_cast<uint64_t>(luaL_checkinteger(L, 1));
  const auto startLine = static_cast<uint64_t>(luaL_checkinteger(L, 2));
  const auto endLine = static_cast<uint64_t>(luaL_checkinteger(L, 3));
  const bool folded = lua_isnoneornil(L, 4) ? true : (lua_toboolean(L, 4) != 0);
  lua_pushboolean(L, rt->host()->buf->set_fold_state(rt->host()->host_ctx, bid, startLine, endLine, folded) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_buf_toggle_fold(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->toggle_fold_at) return 0;
  const auto bid = static_cast<uint64_t>(luaL_checkinteger(L, 1));
  const auto line = static_cast<uint64_t>(luaL_checkinteger(L, 2));
  lua_pushboolean(L, rt->host()->buf->toggle_fold_at(rt->host()->host_ctx, bid, line) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_buf_add_inlay_hint(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->add_inlay_hint) return 0;
  const auto bid = static_cast<uint64_t>(luaL_checkinteger(L, 1));
  luaL_checktype(L, 2, LUA_TTABLE);
  std::string label, tooltip, kindStr;
  const char* labelPtr = optFieldString(L, 2, "label", label);
  if (!labelPtr || labelPtr[0] == '\0') return luaL_error(L, "gl.buf.add_inlay_hint requires 'label'");
  gridlock_inlay_hint_desc_t desc = {};
  desc.struct_size = static_cast<uint32_t>(sizeof(desc));
  desc.line_one_based = static_cast<uint64_t>(std::max<lua_Integer>(1, optFieldInt(L, 2, "line", 1)));
  desc.column_zero_based = static_cast<uint64_t>(std::max<lua_Integer>(0, optFieldInt(L, 2, "col", optFieldInt(L, 2, "column", 0))));
  desc.label_utf8 = labelPtr;
  desc.tooltip_utf8 = optFieldString(L, 2, "tooltip", tooltip);
  desc.padding_left = optFieldBool(L, 2, "padding_left", false) ? 1u : 0u;
  desc.padding_right = optFieldBool(L, 2, "padding_right", false) ? 1u : 0u;
  lua_getfield(L, 2, "kind");
  if (lua_isnumber(L, -1)) {
    desc.kind = static_cast<uint32_t>(lua_tointeger(L, -1));
  } else if (lua_isstring(L, -1)) {
    const std::string lo = toLowerCopy(lua_tostring(L, -1));
    desc.kind = (lo == "parameter" || lo == "param") ? GRIDLOCK_INLAY_HINT_PARAMETER : GRIDLOCK_INLAY_HINT_TYPE;
  } else {
    desc.kind = GRIDLOCK_INLAY_HINT_TYPE;
  }
  lua_pop(L, 1);
  const uint64_t hid = rt->host()->buf->add_inlay_hint(rt->host()->host_ctx, bid, &desc);
  if (hid == 0u) lua_pushnil(L);
  else lua_pushinteger(L, static_cast<lua_Integer>(hid));
  return 1;
}

int l_buf_clear_inlay_hints(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->clear_inlay_hints) return 0;
  const auto bid = static_cast<uint64_t>(luaL_checkinteger(L, 1));
  const auto hid = static_cast<uint64_t>(std::max<lua_Integer>(0, luaL_optinteger(L, 2, 0)));
  lua_pushboolean(L, rt->host()->buf->clear_inlay_hints(rt->host()->host_ctx, bid, hid) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_buf_insert_snippet(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->insert_snippet) return 0;
  const auto bid = static_cast<uint64_t>(luaL_checkinteger(L, 1));
  const auto line = static_cast<uint64_t>(luaL_checkinteger(L, 2));
  const auto col = static_cast<uint64_t>(luaL_checkinteger(L, 3));
  const char* snippet = luaL_checkstring(L, 4);
  lua_pushboolean(L, rt->host()->buf->insert_snippet(rt->host()->host_ctx, bid, line, col, snippet) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_buf_format(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->format_buffer) return 0;
  const auto bid = static_cast<uint64_t>(luaL_checkinteger(L, 1));
  const auto startLine = static_cast<uint64_t>(std::max<lua_Integer>(0, luaL_optinteger(L, 2, 0)));
  const auto endLine = static_cast<uint64_t>(std::max<lua_Integer>(0, luaL_optinteger(L, 3, 0)));
  lua_pushboolean(L, rt->host()->buf->format_buffer(rt->host()->host_ctx, bid, startLine, endLine) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

// --- gl.regs, gl.diag ---

int l_regs_get(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->marks_regs || !rt->host()->marks_regs->get_register) return 0;
  const char* r = luaL_checkstring(L, 1);
  std::string buf(512u, '\0');
  size_t len = 0u;
  GridLockStatus st = rt->host()->marks_regs->get_register(rt->host()->host_ctx, r[0], buf.data(), buf.size(), &len);
  if (st == GRIDLOCK_ERR_BUFFER_TOO_SMALL && len > 0u) {
    buf.resize(len + 1u);
    st = rt->host()->marks_regs->get_register(rt->host()->host_ctx, r[0], buf.data(), buf.size(), &len);
  }
  if (st != GRIDLOCK_OK) {
    lua_pushnil(L);
    return 1;
  }
  lua_pushlstring(L, buf.data(), len);
  return 1;
}

int l_regs_set(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->marks_regs || !rt->host()->marks_regs->set_register) return 0;
  const char* r = luaL_checkstring(L, 1);
  const char* val = luaL_checkstring(L, 2);
  lua_pushboolean(L, rt->host()->marks_regs->set_register(rt->host()->host_ctx, r[0], val) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_diag_set(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->diag || !rt->host()->diag->set_diagnostics) return 0;
  const auto bid = static_cast<gridlock_buf_id_t>(luaL_checkinteger(L, 1));
  const auto nsId = static_cast<uint32_t>(luaL_checkinteger(L, 2));
  luaL_checktype(L, 3, LUA_TTABLE);
  const size_t n = glLuaRawLen(L, 3);
  std::vector<std::string> codes(n), msgs(n);
  std::vector<gridlock_diagnostic_item_t> items(n);
  for (size_t i = 0u; i < n; ++i) {
    lua_rawgeti(L, 3, static_cast<int>(i + 1u));
    if (lua_istable(L, -1)) {
      const int idx = lua_gettop(L);
      items[i].struct_size = static_cast<uint32_t>(sizeof(gridlock_diagnostic_item_t));
      items[i].line = static_cast<uint32_t>(std::max<lua_Integer>(1, optFieldInt(L, idx, "line", 1)));
      items[i].col = static_cast<uint32_t>(std::max<lua_Integer>(0, optFieldInt(L, idx, "col", 0)));
      items[i].end_col = static_cast<uint32_t>(std::max<lua_Integer>(0, optFieldInt(L, idx, "end_col", 0)));
      items[i].severity = parseDiagSeverity(L, idx);
      items[i].code_utf8 = optFieldString(L, idx, "code", codes[i]);
      items[i].message_utf8 = optFieldString(L, idx, "message", msgs[i]);
    }
    lua_pop(L, 1);
  }
  const GridLockStatus st = rt->host()->diag->set_diagnostics(
      rt->host()->host_ctx, bid, nsId, items.empty() ? nullptr : items.data(), items.size());
  lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_diag_clear(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->diag || !rt->host()->diag->clear_diagnostics) return 0;
  const auto bid = static_cast<gridlock_buf_id_t>(luaL_optinteger(L, 1, 0));
  const auto nsId = static_cast<uint32_t>(luaL_optinteger(L, 2, 0));
  lua_pushboolean(L, rt->host()->diag->clear_diagnostics(rt->host()->host_ctx, bid, nsId) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

}  // namespace

void registerLuaBufferBindings(lua_State* L, LuaVmRuntime* /*rt*/, int glTableIdx) {
  static constexpr luaL_Reg kBufFuncs[] = {
      {"open_buffer", &l_buf_open_buffer},
      {"open_virtual", &l_buf_open_buffer},
      {"close_buffer", &l_buf_close_buffer},
      {"active", &l_buf_active},
      {"line_count", &l_buf_line_count},
      {"get_lines", &l_buf_get_lines},
      {"set_lines", &l_buf_set_lines},
      {"get_cursor", &l_buf_get_cursor},
      {"set_cursor", &l_buf_set_cursor},
      {"create_namespace", &l_buf_create_namespace},
      {"set_extmark", &l_buf_set_extmark},
      {"clear_namespace", &l_buf_clear_namespace},
      {"set_fold", &l_buf_set_fold},
      {"toggle_fold", &l_buf_toggle_fold},
      {"add_inlay_hint", &l_buf_add_inlay_hint},
      {"clear_inlay_hints", &l_buf_clear_inlay_hints},
      {"insert_snippet", &l_buf_insert_snippet},
      {"format", &l_buf_format},
      {nullptr, nullptr},
  };
  lua_newtable(L);
  glLuaSetFuncs(L, kBufFuncs, 0);
  lua_setfield(L, glTableIdx, "buf");

  registerLuaMarksBindings(L, glTableIdx);

  static constexpr luaL_Reg kRegsFuncs[] = {
      {"get", &l_regs_get},
      {"set", &l_regs_set},
      {nullptr, nullptr},
  };
  lua_newtable(L);
  glLuaSetFuncs(L, kRegsFuncs, 0);
  lua_setfield(L, glTableIdx, "regs");

  static constexpr luaL_Reg kDiagFuncs[] = {
      {"set", &l_diag_set},
      {"clear", &l_diag_clear},
      {nullptr, nullptr},
  };
  lua_newtable(L);
  glLuaSetFuncs(L, kDiagFuncs, 0);
  lua_setfield(L, glTableIdx, "diag");
}

}  // namespace gridlock::lua_host
