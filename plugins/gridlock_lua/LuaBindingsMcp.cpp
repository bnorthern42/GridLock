/**
 * @file LuaBindingsMcp.cpp
 * @brief Lua `gl.mcp.*` bindings mirroring GridLock's C99 ABI v2.0 `host->mcp` vtable.
 *
 * Pure C++23 + Lua C API + `include/gridlock/plugin_api.h` (zero Qt headers).
 * Executes all Lua tool and resource callbacks under `LuaVmRuntime`'s instruction-count
 * watchdog and enforces the host's 256 KiB output buffer cap.
 */

#include "LuaBindingHelpers.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

namespace gridlock::lua_host {

namespace {

constexpr int kMaxJsonDepth = 16;

void appendJsonEscapedString(std::string& out, std::string_view sv) {
  out.push_back('"');
  for (unsigned char c : sv) {
    switch (c) {
      case '"':  out.append("\\\""); break;
      case '\\': out.append("\\\\"); break;
      case '\b': out.append("\\b"); break;
      case '\f': out.append("\\f"); break;
      case '\n': out.append("\\n"); break;
      case '\r': out.append("\\r"); break;
      case '\t': out.append("\\t"); break;
      default:
        if (c < 0x20u) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
          out.append(buf);
        } else {
          out.push_back(static_cast<char>(c));
        }
        break;
    }
  }
  out.push_back('"');
}

bool serializeLuaValueToJson(lua_State* L, int idx, int depth, std::string& out) {
  if (depth > kMaxJsonDepth || out.size() > GRIDLOCK_MCP_MAX_OUTPUT_BYTES + 16u) return false;
  const int absIdx = (idx < 0) ? (lua_gettop(L) + idx + 1) : idx;
  switch (lua_type(L, absIdx)) {
    case LUA_TNIL:
      out.append("null");
      return true;
    case LUA_TBOOLEAN:
      out.append(lua_toboolean(L, absIdx) ? "true" : "false");
      return true;
    case LUA_TNUMBER: {
      const double n = static_cast<double>(lua_tonumber(L, absIdx));
      if (!std::isfinite(n)) {
        out.append("null");
        return true;
      }
      char numBuf[64];
      const double truncVal = std::trunc(n);
      if (truncVal == n && n >= -9007199254740992.0 && n <= 9007199254740992.0) {
        std::snprintf(numBuf, sizeof(numBuf), "%lld", static_cast<long long>(n));
      } else {
        std::snprintf(numBuf, sizeof(numBuf), "%.17g", n);
      }
      out.append(numBuf);
      return true;
    }
    case LUA_TSTRING: {
      size_t len = 0u;
      const char* s = lua_tolstring(L, absIdx, &len);
      appendJsonEscapedString(out, std::string_view(s ? s : "", len));
      return true;
    }
    case LUA_TTABLE: {
      // Determine whether table is a pure 1..N array.
      size_t maxArrayKey = 0u;
      size_t totalKeys = 0u;
      bool allPositiveIntKeys = true;
      lua_pushnil(L);
      while (lua_next(L, absIdx) != 0) {
        ++totalKeys;
        if (lua_type(L, -2) == LUA_TNUMBER) {
          const double k = static_cast<double>(lua_tonumber(L, -2));
          if (k >= 1.0 && std::trunc(k) == k && k <= 1048576.0) {
            const auto ki = static_cast<size_t>(k);
            if (ki > maxArrayKey) maxArrayKey = ki;
          } else {
            allPositiveIntKeys = false;
          }
        } else {
          allPositiveIntKeys = false;
        }
        lua_pop(L, 1);
      }

      if (totalKeys > 0u && allPositiveIntKeys && maxArrayKey == totalKeys) {
        out.push_back('[');
        for (size_t i = 1u; i <= maxArrayKey; ++i) {
          if (i > 1u) out.push_back(',');
          lua_rawgeti(L, absIdx, static_cast<int>(i));
          const bool ok = serializeLuaValueToJson(L, -1, depth + 1, out);
          lua_pop(L, 1);
          if (!ok) return false;
        }
        out.push_back(']');
        return true;
      }

      out.push_back('{');
      bool first = true;
      lua_pushnil(L);
      while (lua_next(L, absIdx) != 0) {
        std::string keyStr;
        if (lua_type(L, -2) == LUA_TSTRING) {
          size_t klen = 0u;
          const char* ks = lua_tolstring(L, -2, &klen);
          keyStr.assign(ks ? ks : "", klen);
        } else if (lua_type(L, -2) == LUA_TNUMBER) {
          char kbuf[64];
          std::snprintf(kbuf, sizeof(kbuf), "%.17g", static_cast<double>(lua_tonumber(L, -2)));
          keyStr.assign(kbuf);
        } else {
          lua_pop(L, 1);
          continue;
        }
        if (!first) out.push_back(',');
        first = false;
        appendJsonEscapedString(out, keyStr);
        out.push_back(':');
        const bool ok = serializeLuaValueToJson(L, -1, depth + 1, out);
        lua_pop(L, 1);
        if (!ok) {
          lua_pop(L, 1);
          return false;
        }
      }
      out.push_back('}');
      return true;
    }
    default:
      out.append("null");
      return true;
  }
}

class MiniJsonParser {
 public:
  explicit MiniJsonParser(std::string_view input) : m_in(input) {}

  bool pushValue(lua_State* L, int depth = 0) {
    if (depth > kMaxJsonDepth) return false;
    skipWs();
    if (m_pos >= m_in.size()) return false;
    const char c = m_in[m_pos];
    if (c == '{') return parseObject(L, depth);
    if (c == '[') return parseArray(L, depth);
    if (c == '"') {
      std::string s;
      if (!parseString(s)) return false;
      lua_pushlstring(L, s.data(), s.size());
      return true;
    }
    if (c == 't' && m_in.substr(m_pos, 4) == "true") {
      m_pos += 4;
      lua_pushboolean(L, 1);
      return true;
    }
    if (c == 'f' && m_in.substr(m_pos, 5) == "false") {
      m_pos += 5;
      lua_pushboolean(L, 0);
      return true;
    }
    if (c == 'n' && m_in.substr(m_pos, 4) == "null") {
      m_pos += 4;
      lua_pushnil(L);
      return true;
    }
    return parseNumber(L);
  }

 private:
  void skipWs() {
    while (m_pos < m_in.size() &&
           (m_in[m_pos] == ' ' || m_in[m_pos] == '\t' || m_in[m_pos] == '\r' || m_in[m_pos] == '\n')) {
      ++m_pos;
    }
  }

  bool parseString(std::string& out) {
    if (m_pos >= m_in.size() || m_in[m_pos] != '"') return false;
    ++m_pos;
    while (m_pos < m_in.size()) {
      const char c = m_in[m_pos++];
      if (c == '"') return true;
      if (c == '\\') {
        if (m_pos >= m_in.size()) return false;
        const char e = m_in[m_pos++];
        switch (e) {
          case '"':  out.push_back('"'); break;
          case '\\': out.push_back('\\'); break;
          case '/':  out.push_back('/'); break;
          case 'b':  out.push_back('\b'); break;
          case 'f':  out.push_back('\f'); break;
          case 'n':  out.push_back('\n'); break;
          case 'r':  out.push_back('\r'); break;
          case 't':  out.push_back('\t'); break;
          case 'u':
            if (m_pos + 4 > m_in.size()) return false;
            m_pos += 4;
            out.push_back('?');
            break;
          default: return false;
        }
      } else {
        out.push_back(c);
      }
    }
    return false;
  }

  bool parseNumber(lua_State* L) {
    const size_t start = m_pos;
    if (m_pos < m_in.size() && m_in[m_pos] == '-') ++m_pos;
    while (m_pos < m_in.size() && (std::isdigit(static_cast<unsigned char>(m_in[m_pos])) ||
                                   m_in[m_pos] == '.' || m_in[m_pos] == 'e' || m_in[m_pos] == 'E' ||
                                   m_in[m_pos] == '+' || m_in[m_pos] == '-')) {
      ++m_pos;
    }
    if (m_pos == start) return false;
    std::string tok(m_in.substr(start, m_pos - start));
    char* endp = nullptr;
    const double v = std::strtod(tok.c_str(), &endp);
    if (!endp || *endp != '\0') return false;
    lua_pushnumber(L, static_cast<lua_Number>(v));
    return true;
  }

  bool parseObject(lua_State* L, int depth) {
    ++m_pos;  // '{'
    lua_newtable(L);
    skipWs();
    if (m_pos < m_in.size() && m_in[m_pos] == '}') {
      ++m_pos;
      return true;
    }
    while (m_pos < m_in.size()) {
      skipWs();
      std::string key;
      if (!parseString(key)) { lua_pop(L, 1); return false; }
      skipWs();
      if (m_pos >= m_in.size() || m_in[m_pos] != ':') { lua_pop(L, 1); return false; }
      ++m_pos;
      if (!pushValue(L, depth + 1)) { lua_pop(L, 1); return false; }
      lua_setfield(L, -2, key.c_str());
      skipWs();
      if (m_pos < m_in.size() && m_in[m_pos] == ',') { ++m_pos; continue; }
      if (m_pos < m_in.size() && m_in[m_pos] == '}') { ++m_pos; return true; }
      lua_pop(L, 1);
      return false;
    }
    lua_pop(L, 1);
    return false;
  }

  bool parseArray(lua_State* L, int depth) {
    ++m_pos;  // '['
    lua_newtable(L);
    skipWs();
    if (m_pos < m_in.size() && m_in[m_pos] == ']') {
      ++m_pos;
      return true;
    }
    int idx = 1;
    while (m_pos < m_in.size()) {
      if (!pushValue(L, depth + 1)) { lua_pop(L, 1); return false; }
      lua_rawseti(L, -2, idx++);
      skipWs();
      if (m_pos < m_in.size() && m_in[m_pos] == ',') { ++m_pos; continue; }
      if (m_pos < m_in.size() && m_in[m_pos] == ']') { ++m_pos; return true; }
      lua_pop(L, 1);
      return false;
    }
    lua_pop(L, 1);
    return false;
  }

  std::string_view m_in;
  size_t m_pos = 0u;
};

int copyOutputToBuffer(const std::string& payload, char* outBuf, size_t cap, size_t* outLen) {
  if (outLen) *outLen = payload.size();
  if (payload.size() > cap) {
    return GRIDLOCK_ERR_BUFFER_TOO_SMALL;
  }
  if (outBuf && cap > 0u) {
    if (!payload.empty()) std::memcpy(outBuf, payload.data(), payload.size());
    outBuf[payload.size()] = '\0';
  }
  return GRIDLOCK_OK;
}

int GRIDLOCK_CALL cbLuaMcpTool(const char* argsJson,
                               char* outJsonBuf,
                               size_t outJsonBufCap,
                               size_t* outWrittenLen,
                               void* userData) noexcept {
  try {
    const auto resolved = LuaVmRuntime::resolveCallback(userData);
    if (!resolved.has_value() || !resolved->runtime || !resolved->state) {
      return GRIDLOCK_ERR_CANCELLED;
    }
    lua_State* L = resolved->state;
    const int baseTop = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, resolved->luaFuncRef);
    if (!lua_isfunction(L, -1)) {
      lua_settop(L, baseTop);
      return GRIDLOCK_ERR_NOT_FOUND;
    }

    const std::string_view rawArgs(argsJson ? argsJson : "{}");
    MiniJsonParser parser(rawArgs);
    if (!parser.pushValue(L)) {
      lua_newtable(L);
    }

    std::string errMsg;
    if (!resolved->runtime->runProtectedCall(1, 1, "gl.mcp.tool", &errMsg)) {
      lua_settop(L, baseTop);
      return resolved->runtime->timedOutFlag() ? GRIDLOCK_ERR_TIMEOUT : GRIDLOCK_ERR_EVAL_FAILED;
    }

    std::string payload;
    if (lua_isstring(L, -1)) {
      size_t len = 0u;
      const char* s = lua_tolstring(L, -1, &len);
      payload.assign(s ? s : "", len);
    } else if (!serializeLuaValueToJson(L, -1, 0, payload)) {
      lua_settop(L, baseTop);
      return GRIDLOCK_ERR_BUFFER_TOO_SMALL;
    }
    lua_settop(L, baseTop);
    return copyOutputToBuffer(payload, outJsonBuf, outJsonBufCap, outWrittenLen);
  } catch (...) {
    return GRIDLOCK_ERR_EVAL_FAILED;
  }
}

int GRIDLOCK_CALL cbLuaMcpResource(char* outBuf,
                                   size_t outBufCap,
                                   size_t* outWrittenLen,
                                   void* userData) noexcept {
  try {
    const auto resolved = LuaVmRuntime::resolveCallback(userData);
    if (!resolved.has_value() || !resolved->runtime || !resolved->state) {
      return GRIDLOCK_ERR_CANCELLED;
    }
    lua_State* L = resolved->state;
    const int baseTop = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, resolved->luaFuncRef);
    if (!lua_isfunction(L, -1)) {
      lua_settop(L, baseTop);
      return GRIDLOCK_ERR_NOT_FOUND;
    }

    std::string errMsg;
    if (!resolved->runtime->runProtectedCall(0, 1, "gl.mcp.resource", &errMsg)) {
      lua_settop(L, baseTop);
      return resolved->runtime->timedOutFlag() ? GRIDLOCK_ERR_TIMEOUT : GRIDLOCK_ERR_EVAL_FAILED;
    }

    std::string payload;
    if (lua_isstring(L, -1)) {
      size_t len = 0u;
      const char* s = lua_tolstring(L, -1, &len);
      payload.assign(s ? s : "", len);
    } else if (!serializeLuaValueToJson(L, -1, 0, payload)) {
      lua_settop(L, baseTop);
      return GRIDLOCK_ERR_BUFFER_TOO_SMALL;
    }
    lua_settop(L, baseTop);
    return copyOutputToBuffer(payload, outBuf, outBufCap, outWrittenLen);
  } catch (...) {
    return GRIDLOCK_ERR_EVAL_FAILED;
  }
}

int luaMcpStatus(lua_State* L) {
  auto* rt = LuaVmRuntime::fromLua(L);
  const gridlock_mcp_api_t* mcp = (rt && rt->host()) ? rt->host()->mcp : nullptr;
  lua_newtable(L);
  lua_pushboolean(L, mcp != nullptr ? 1 : 0);
  lua_setfield(L, -2, "available");
  lua_pushboolean(L, (mcp && mcp->is_enabled && mcp->is_enabled() != 0) ? 1 : 0);
  lua_setfield(L, -2, "enabled");
  lua_pushboolean(L, (mcp && mcp->is_read_write_enabled && mcp->is_read_write_enabled() != 0) ? 1 : 0);
  lua_setfield(L, -2, "read_write");
  return 1;
}

int luaMcpRegisterTool(lua_State* L) {
  auto* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host() || !rt->host()->mcp || !rt->host()->mcp->register_tool) {
    lua_pushboolean(L, 0);
    lua_pushliteral(L, "host->mcp is unavailable");
    return 2;
  }
  luaL_checktype(L, 1, LUA_TTABLE);
  luaL_checktype(L, 2, LUA_TFUNCTION);

  std::string nameStr;
  std::string descStr;
  std::string schemaStr;
  const char* namePtr = optFieldString(L, 1, "name", nameStr);
  if (!namePtr || nameStr.empty()) {
    lua_pushboolean(L, 0);
    lua_pushliteral(L, "spec.name is required");
    return 2;
  }
  const char* descPtr = optFieldString(L, 1, "description", descStr);
  const char* schemaPtr = optFieldString(L, 1, "input_schema_json", schemaStr);
  if (!schemaPtr) {
    lua_getfield(L, 1, "input_schema");
    if (lua_istable(L, -1)) {
      if (serializeLuaValueToJson(L, -1, 0, schemaStr)) {
        schemaPtr = schemaStr.c_str();
      }
    } else if (lua_isstring(L, -1)) {
      size_t len = 0u;
      const char* s = lua_tolstring(L, -1, &len);
      schemaStr.assign(s ? s : "", len);
      schemaPtr = schemaStr.c_str();
    }
    lua_pop(L, 1);
  }
  const bool readOnly = optFieldBool(L, 1, "read_only", true);

  void* cbHandle = rt->retainCallback(2, nameStr);
  if (!cbHandle) {
    lua_pushboolean(L, 0);
    lua_pushliteral(L, "failed to retain Lua callback");
    return 2;
  }

  gridlock_mcp_tool_spec_t spec{};
  spec.struct_size = static_cast<uint32_t>(sizeof(spec));
  spec.name = namePtr;
  spec.description = descPtr ? descPtr : "";
  spec.input_schema_json = schemaPtr;
  spec.read_only = readOnly ? 1 : 0;

  const int rc = rt->host()->mcp->register_tool(&spec, &cbLuaMcpTool, cbHandle);
  if (rc != GRIDLOCK_OK) {
    rt->releaseCallbackSlot(cbHandle);
    lua_pushboolean(L, 0);
    lua_pushinteger(L, rc);
    return 2;
  }
  rt->trackMcpTool(nameStr, cbHandle);
  lua_pushboolean(L, 1);
  return 1;
}

int luaMcpUnregisterTool(lua_State* L) {
  auto* rt = LuaVmRuntime::fromLua(L);
  const char* name = luaL_checkstring(L, 1);
  if (!rt || !rt->host() || !rt->host()->mcp || !rt->host()->mcp->unregister_tool) {
    lua_pushboolean(L, 0);
    return 1;
  }
  const int rc = rt->host()->mcp->unregister_tool(name);
  rt->untrackMcpTool(name);
  lua_pushboolean(L, rc == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int luaMcpRegisterResource(lua_State* L) {
  auto* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host() || !rt->host()->mcp || !rt->host()->mcp->register_resource) {
    lua_pushboolean(L, 0);
    lua_pushliteral(L, "host->mcp is unavailable");
    return 2;
  }
  luaL_checktype(L, 1, LUA_TTABLE);
  luaL_checktype(L, 2, LUA_TFUNCTION);

  std::string suffixStr;
  std::string nameStr;
  std::string descStr;
  std::string mimeStr;
  const char* suffixPtr = optFieldString(L, 1, "uri_suffix", suffixStr);
  if (!suffixPtr || suffixStr.empty()) {
    suffixPtr = optFieldString(L, 1, "uri", suffixStr);
  }
  if (!suffixPtr || suffixStr.empty()) {
    lua_pushboolean(L, 0);
    lua_pushliteral(L, "spec.uri_suffix is required");
    return 2;
  }
  const char* namePtr = optFieldString(L, 1, "name", nameStr);
  const char* descPtr = optFieldString(L, 1, "description", descStr);
  const char* mimePtr = optFieldString(L, 1, "mime_type", mimeStr);

  void* cbHandle = rt->retainCallback(2, suffixStr);
  if (!cbHandle) {
    lua_pushboolean(L, 0);
    lua_pushliteral(L, "failed to retain Lua callback");
    return 2;
  }

  gridlock_mcp_resource_spec_t spec{};
  spec.struct_size = static_cast<uint32_t>(sizeof(spec));
  spec.uri_suffix = suffixPtr;
  spec.name = namePtr ? namePtr : suffixPtr;
  spec.description = descPtr ? descPtr : "";
  spec.mime_type = mimePtr;

  const int rc = rt->host()->mcp->register_resource(&spec, &cbLuaMcpResource, cbHandle);
  if (rc != GRIDLOCK_OK) {
    rt->releaseCallbackSlot(cbHandle);
    lua_pushboolean(L, 0);
    lua_pushinteger(L, rc);
    return 2;
  }
  rt->trackMcpResource(suffixStr, cbHandle);
  lua_pushboolean(L, 1);
  return 1;
}

int luaMcpUnregisterResource(lua_State* L) {
  auto* rt = LuaVmRuntime::fromLua(L);
  const char* suffix = luaL_checkstring(L, 1);
  if (!rt || !rt->host() || !rt->host()->mcp || !rt->host()->mcp->unregister_resource) {
    lua_pushboolean(L, 0);
    return 1;
  }
  const int rc = rt->host()->mcp->unregister_resource(suffix);
  rt->untrackMcpResource(suffix);
  lua_pushboolean(L, rc == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

}  // namespace

void registerLuaMcpBindings(lua_State* L, int glTableIdx) {
  static const luaL_Reg kMcpFuncs[] = {
      {"status", &luaMcpStatus},
      {"register_tool", &luaMcpRegisterTool},
      {"unregister_tool", &luaMcpUnregisterTool},
      {"register_resource", &luaMcpRegisterResource},
      {"unregister_resource", &luaMcpUnregisterResource},
      {nullptr, nullptr},
  };
  lua_newtable(L);
  glLuaSetFuncs(L, kMcpFuncs, 0);
  lua_setfield(L, glTableIdx, "mcp");
}

}  // namespace gridlock::lua_host
