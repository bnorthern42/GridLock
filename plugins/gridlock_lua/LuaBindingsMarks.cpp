/**
 * @file LuaBindingsMarks.cpp
 * @brief LuaJIT bindings for `gl.marks` (`set`, `get`, `del`, `clear`) and multi-line `virt_lines`.
 *
 * Pure C++23 + Lua C API + `include/gridlock/plugin_api.h` (zero Qt headers).
 */

#include "LuaVmRuntime.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <string>
#include <vector>

namespace gridlock::lua_host {

namespace {

const char* optFieldStr(lua_State* L, int tblIdx, const char* key, std::string& storage) {
  lua_getfield(L, tblIdx, key);
  const char* res = nullptr;
  if (lua_isstring(L, -1)) {
    size_t len = 0;
    const char* s = lua_tolstring(L, -1, &len);
    storage.assign(s, len);
    res = storage.c_str();
  }
  lua_pop(L, 1);
  return res;
}

lua_Integer optFieldIntVal(lua_State* L, int tblIdx, const char* key, lua_Integer defVal) {
  lua_getfield(L, tblIdx, key);
  const lua_Integer v = lua_isnumber(L, -1) ? lua_tointeger(L, -1) : defVal;
  lua_pop(L, 1);
  return v;
}

bool ensureMarksNamespace(LuaVmRuntime* rt, uint32_t& outNsId) {
  if (!rt || !rt->host()->buf || !rt->host()->buf->create_namespace) return false;
  outNsId = 0u;
  return rt->host()->buf->create_namespace(rt->host()->host_ctx, "gl.marks", &outNsId) ==
             GRIDLOCK_OK &&
         outNsId != 0u;
}

bool hasVirtLinesAbi(const gridlock_buf_api_t* buf) noexcept {
  return buf != nullptr &&
         buf->struct_size >= offsetof(gridlock_buf_api_t, set_extmark_virt_lines) + sizeof(void*) &&
         buf->set_extmark_virt_lines != nullptr;
}

bool hasGetVirtLinesAbi(const gridlock_buf_api_t* buf) noexcept {
  return buf != nullptr &&
         buf->struct_size >= offsetof(gridlock_buf_api_t, get_extmark_virt_lines) + sizeof(void*) &&
         buf->get_extmark_virt_lines != nullptr;
}

// Minimal JSON string unescaper for `get_extmark_virt_lines` compact JSON output.
std::string parseJsonString(const std::string& s, size_t& pos) {
  std::string out;
  if (pos >= s.size() || s[pos] != '"') return out;
  ++pos;
  while (pos < s.size() && s[pos] != '"') {
    if (s[pos] == '\\' && pos + 1 < s.size()) {
      ++pos;
      switch (s[pos]) {
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case '"': out.push_back('"'); break;
        case '\\': out.push_back('\\'); break;
        default: out.push_back(s[pos]); break;
      }
    } else {
      out.push_back(s[pos]);
    }
    ++pos;
  }
  if (pos < s.size() && s[pos] == '"') ++pos;
  return out;
}

void pushVirtLinesJsonAsLuaTable(lua_State* L, const std::string& json) {
  lua_newtable(L);
  size_t pos = 0;
  auto skipWs = [&]() {
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\n' || json[pos] == '\r')) {
      ++pos;
    }
  };
  skipWs();
  if (pos >= json.size() || json[pos] != '[') return;
  ++pos;
  int lineIdx = 1;
  while (pos < json.size()) {
    skipWs();
    if (pos >= json.size() || json[pos] == ']') break;
    if (json[pos] == ',') { ++pos; continue; }
    if (json[pos] != '[') break;
    ++pos;
    lua_newtable(L);
    int chunkIdx = 1;
    while (pos < json.size()) {
      skipWs();
      if (pos >= json.size() || json[pos] == ']') { if (pos < json.size()) ++pos; break; }
      if (json[pos] == ',') { ++pos; continue; }
      if (json[pos] != '{') break;
      ++pos;
      std::string text, hl;
      while (pos < json.size()) {
        skipWs();
        if (pos >= json.size() || json[pos] == '}') { if (pos < json.size()) ++pos; break; }
        if (json[pos] == ',') { ++pos; continue; }
        const std::string key = parseJsonString(json, pos);
        skipWs();
        if (pos < json.size() && json[pos] == ':') ++pos;
        skipWs();
        const std::string val = parseJsonString(json, pos);
        if (key == "text") text = val;
        else if (key == "hl") hl = val;
      }
      lua_newtable(L);
      lua_pushlstring(L, text.data(), text.size());
      lua_rawseti(L, -2, 1);
      lua_pushlstring(L, hl.data(), hl.size());
      lua_rawseti(L, -2, 2);
      lua_rawseti(L, -2, chunkIdx++);
    }
    lua_rawseti(L, -2, lineIdx++);
  }
}

int l_marks_set(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt) return 0;

  // Form 2: gl.marks.set(buf_id, line, col, opts) -> extmark_id
  if (lua_type(L, 1) == LUA_TNUMBER) {
    if (!rt->host()->buf || !rt->host()->buf->set_extmark) return 0;
    const auto bid = static_cast<gridlock_buf_id_t>(luaL_checkinteger(L, 1));
    const auto line = static_cast<uint32_t>(std::max<lua_Integer>(1, luaL_checkinteger(L, 2)));
    const auto col = static_cast<uint32_t>(std::max<lua_Integer>(0, luaL_optinteger(L, 3, 0)));
    uint32_t nsId = 0u;
    if (!ensureMarksNamespace(rt, nsId)) {
      lua_pushnil(L);
      return 1;
    }
    std::string virtText, virtHl, signText, signHl, lineHl;
    gridlock_extmark_desc_t desc = {};
    desc.struct_size = static_cast<uint32_t>(sizeof(desc));
    desc.line = line;
    desc.col = col;
    desc.virt_text_pos = GRIDLOCK_VIRT_TEXT_EOL;
    if (lua_istable(L, 4)) {
      desc.id = static_cast<uint32_t>(std::max<lua_Integer>(0, optFieldIntVal(L, 4, "id", 0)));
      desc.virt_text_utf8 = optFieldStr(L, 4, "virt_text", virtText);
      desc.virt_text_hl_token_utf8 = optFieldStr(L, 4, "virt_text_hl", virtHl);
      desc.sign_text_utf8 = optFieldStr(L, 4, "sign_text", signText);
      desc.sign_hl_token_utf8 = optFieldStr(L, 4, "sign_hl", signHl);
      desc.line_hl_token_utf8 = optFieldStr(L, 4, "line_hl", lineHl);
    }
    uint32_t outId = 0u;
    if (rt->host()->buf->set_extmark(rt->host()->host_ctx, bid, nsId, &desc, &outId) != GRIDLOCK_OK) {
      lua_pushnil(L);
      return 1;
    }
    if (lua_istable(L, 4)) {
      (void)applyLuaVirtLinesOpt(L, rt, bid, nsId, outId, 4);
    }
    lua_pushinteger(L, static_cast<lua_Integer>(outId));
    return 1;
  }

  // Form 1: gl.marks.set(mark_char, buf_id, line, col, [opts]) -> bool
  if (!rt->host()->marks_regs || !rt->host()->marks_regs->set_mark) return 0;
  const char* m = luaL_checkstring(L, 1);
  const auto bid = static_cast<gridlock_buf_id_t>(luaL_checkinteger(L, 2));
  const auto line = static_cast<uint32_t>(std::max<lua_Integer>(1, luaL_checkinteger(L, 3)));
  const auto col = static_cast<uint32_t>(std::max<lua_Integer>(0, luaL_optinteger(L, 4, 0)));
  const bool ok =
      (rt->host()->marks_regs->set_mark(rt->host()->host_ctx, m[0], bid, line, col) == GRIDLOCK_OK);
  if (ok && lua_istable(L, 5) && rt->host()->buf && rt->host()->buf->set_extmark) {
    std::string virtText, virtHl;
    const char* vt = optFieldStr(L, 5, "virt_text", virtText);
    const char* vh = optFieldStr(L, 5, "virt_text_hl", virtHl);
    lua_getfield(L, 5, "virt_lines");
    const bool hasVl = lua_istable(L, -1);
    lua_pop(L, 1);
    uint32_t nsId = 0u;
    if (((vt && vt[0] != '\0') || hasVl) && ensureMarksNamespace(rt, nsId)) {
      gridlock_extmark_desc_t desc = {};
      desc.struct_size = static_cast<uint32_t>(sizeof(desc));
      desc.line = line;
      desc.col = col;
      desc.virt_text_utf8 = vt;
      desc.virt_text_hl_token_utf8 = vh;
      desc.virt_text_pos = GRIDLOCK_VIRT_TEXT_EOL;
      uint32_t outId = 0u;
      if (rt->host()->buf->set_extmark(rt->host()->host_ctx, bid, nsId, &desc, &outId) ==
              GRIDLOCK_OK &&
          hasVl) {
        (void)applyLuaVirtLinesOpt(L, rt, bid, nsId, outId, 5);
      }
    }
  }
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

int l_marks_get(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt) return 0;

  // Form 2: gl.marks.get(buf_id, extmark_id) -> { id, virt_lines }
  if (lua_type(L, 1) == LUA_TNUMBER) {
    uint32_t nsId = 0u;
    if (!hasGetVirtLinesAbi(rt->host()->buf) || !ensureMarksNamespace(rt, nsId)) {
      lua_pushnil(L);
      return 1;
    }
    const auto bid = static_cast<gridlock_buf_id_t>(luaL_checkinteger(L, 1));
    const auto extId = static_cast<uint32_t>(luaL_checkinteger(L, 2));
    std::string buf(512u, '\0');
    size_t outLen = 0u;
    GridLockStatus st = rt->host()->buf->get_extmark_virt_lines(
        rt->host()->host_ctx, bid, nsId, extId, buf.data(), buf.size(), &outLen);
    if (st == GRIDLOCK_ERR_BUFFER_TOO_SMALL && outLen > 0u) {
      buf.resize(outLen + 1u);
      st = rt->host()->buf->get_extmark_virt_lines(
          rt->host()->host_ctx, bid, nsId, extId, buf.data(), buf.size(), &outLen);
    }
    if (st != GRIDLOCK_OK) {
      lua_pushnil(L);
      return 1;
    }
    buf.resize(outLen);
    lua_newtable(L);
    lua_pushinteger(L, static_cast<lua_Integer>(extId));
    lua_setfield(L, -2, "id");
    pushVirtLinesJsonAsLuaTable(L, buf);
    lua_setfield(L, -2, "virt_lines");
    return 1;
  }

  // Form 1: gl.marks.get(mark_char) -> { buffer_id, line, col, file }
  if (!rt->host()->marks_regs || !rt->host()->marks_regs->get_mark) return 0;
  const char* m = luaL_checkstring(L, 1);
  gridlock_mark_info_t info = {};
  info.struct_size = static_cast<uint32_t>(sizeof(info));
  if (rt->host()->marks_regs->get_mark(rt->host()->host_ctx, m[0], &info) != GRIDLOCK_OK) {
    lua_pushnil(L);
    return 1;
  }
  lua_newtable(L);
  lua_pushinteger(L, static_cast<lua_Integer>(info.buffer_id));
  lua_setfield(L, -2, "buffer_id");
  lua_pushinteger(L, static_cast<lua_Integer>(info.line));
  lua_setfield(L, -2, "line");
  lua_pushinteger(L, static_cast<lua_Integer>(info.col));
  lua_setfield(L, -2, "col");
  lua_pushstring(L, info.file_or_uri_utf8);
  lua_setfield(L, -2, "file");
  return 1;
}

int l_marks_del(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt) return 0;

  // Form 2: gl.marks.del(buf_id, extmark_id) -> bool
  if (lua_type(L, 1) == LUA_TNUMBER) {
    uint32_t nsId = 0u;
    if (!rt->host()->buf || !rt->host()->buf->del_extmark || !ensureMarksNamespace(rt, nsId)) {
      lua_pushboolean(L, 0);
      return 1;
    }
    const auto bid = static_cast<gridlock_buf_id_t>(luaL_checkinteger(L, 1));
    const auto extId = static_cast<uint32_t>(luaL_checkinteger(L, 2));
    const bool ok =
        rt->host()->buf->del_extmark(rt->host()->host_ctx, bid, nsId, extId) == GRIDLOCK_OK;
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
  }

  // Form 1: gl.marks.del(mark_char) -> bool
  if (!rt->host()->marks_regs || !rt->host()->marks_regs->del_mark) return 0;
  const char* m = luaL_checkstring(L, 1);
  lua_pushboolean(
      L, rt->host()->marks_regs->del_mark(rt->host()->host_ctx, m[0]) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_marks_clear(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  uint32_t nsId = 0u;
  if (!rt || !rt->host()->buf || !rt->host()->buf->clear_namespace ||
      !ensureMarksNamespace(rt, nsId)) {
    lua_pushboolean(L, 0);
    return 1;
  }
  const auto bid = static_cast<gridlock_buf_id_t>(luaL_optinteger(L, 1, 0));
  const bool ok =
      rt->host()->buf->clear_namespace(rt->host()->host_ctx, bid, nsId) == GRIDLOCK_OK;
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

}  // namespace

bool applyLuaVirtLinesOpt(lua_State* L,
                          LuaVmRuntime* rt,
                          gridlock_buf_id_t bid,
                          uint32_t nsId,
                          uint32_t extmarkId,
                          int optsIdx) {
  if (!rt || !hasVirtLinesAbi(rt->host()->buf) || !lua_istable(L, optsIdx)) {
    return false;
  }
  lua_getfield(L, optsIdx, "virt_lines");
  if (!lua_istable(L, -1)) {
    lua_pop(L, 1);
    return false;
  }

  const int vlTblIdx = lua_gettop(L);
  const size_t lineCount = glLuaRawLen(L, vlTblIdx);
  struct OwnedChunk {
    std::string text;
    std::string hl;
  };
  std::vector<std::vector<OwnedChunk>> ownedLines;
  ownedLines.reserve(lineCount);

  for (size_t i = 1; i <= lineCount; ++i) {
    lua_rawgeti(L, vlTblIdx, static_cast<int>(i));
    std::vector<OwnedChunk> chunks;
    if (lua_isstring(L, -1)) {
      size_t len = 0;
      const char* s = lua_tolstring(L, -1, &len);
      chunks.push_back(OwnedChunk{std::string(s, len), "Comment"});
    } else if (lua_istable(L, -1)) {
      const int lineTblIdx = lua_gettop(L);
      const size_t chunkCount = glLuaRawLen(L, lineTblIdx);
      chunks.reserve(chunkCount);
      for (size_t c = 1; c <= chunkCount; ++c) {
        lua_rawgeti(L, lineTblIdx, static_cast<int>(c));
        if (lua_isstring(L, -1)) {
          size_t len = 0;
          const char* s = lua_tolstring(L, -1, &len);
          chunks.push_back(OwnedChunk{std::string(s, len), "Comment"});
        } else if (lua_istable(L, -1)) {
          OwnedChunk oc;
          lua_rawgeti(L, -1, 1);
          if (lua_isstring(L, -1)) {
            size_t len = 0;
            const char* s = lua_tolstring(L, -1, &len);
            oc.text.assign(s, len);
          }
          lua_pop(L, 1);
          lua_rawgeti(L, -1, 2);
          if (lua_isstring(L, -1)) {
            size_t len = 0;
            const char* s = lua_tolstring(L, -1, &len);
            oc.hl.assign(s, len);
          }
          lua_pop(L, 1);
          chunks.push_back(std::move(oc));
        }
        lua_pop(L, 1);
      }
    }
    lua_pop(L, 1);
    ownedLines.push_back(std::move(chunks));
  }
  lua_pop(L, 1);  // pop virt_lines table

  std::vector<std::vector<gridlock_virt_chunk_t>> cChunks(ownedLines.size());
  std::vector<gridlock_virt_line_t> cLines(ownedLines.size());
  for (size_t i = 0; i < ownedLines.size(); ++i) {
    cChunks[i].reserve(ownedLines[i].size());
    for (const auto& oc : ownedLines[i]) {
      cChunks[i].push_back(gridlock_virt_chunk_t{oc.text.c_str(), oc.hl.c_str()});
    }
    cLines[i].chunks = cChunks[i].empty() ? nullptr : cChunks[i].data();
    cLines[i].chunk_count = cChunks[i].size();
  }

  return rt->host()->buf->set_extmark_virt_lines(
             rt->host()->host_ctx, bid, nsId, extmarkId,
             cLines.empty() ? nullptr : cLines.data(), cLines.size()) == GRIDLOCK_OK;
}

void registerLuaMarksBindings(lua_State* L, int glTableIdx) {
  static constexpr luaL_Reg kMarksFuncs[] = {
      {"set", &l_marks_set},
      {"get", &l_marks_get},
      {"del", &l_marks_del},
      {"clear", &l_marks_clear},
      {nullptr, nullptr},
  };
  lua_newtable(L);
  glLuaSetFuncs(L, kMarksFuncs, 0);
  lua_setfield(L, glTableIdx, "marks");
}

}  // namespace gridlock::lua_host
