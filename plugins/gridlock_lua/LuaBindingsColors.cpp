/**
 * @file LuaBindingsColors.cpp
 * @brief Lua `gl.colors.*` bindings exposing FileColorHighlightService
 *        (is_enabled, get, set, clear, reset_all, list, on_changed, off_changed)
 *        with safe cross-module QObject invocation and automatic cleanup on plugin unload/reload.
 */

#include "LuaBindingHelpers.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantMap>

#include <cstdint>
#include <functional>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

namespace gridlock::lua_host {

namespace {

class LuaColorChangeRelay final : public QObject {
  Q_OBJECT

 public:
  explicit LuaColorChangeRelay(LuaVmRuntime* rt, QObject* parent = nullptr)
      : QObject(parent), m_rt(rt) {}

  void setCallback(std::function<void(LuaVmRuntime*)> fn) { m_onChanged = std::move(fn); }

 public slots:
  void onServiceColorsChanged() {
    if (m_onChanged && m_rt) {
      m_onChanged(m_rt);
    }
  }

 private:
  LuaVmRuntime* m_rt = nullptr;
  std::function<void(LuaVmRuntime*)> m_onChanged;
};

struct ColorChangeListener {
  uint64_t token = 0;
  void* cbHandle = nullptr;
};

struct RuntimeColorsContext {
  QPointer<QObject> connectedService;
  QMetaObject::Connection conn;
  std::unique_ptr<LuaColorChangeRelay> relay;
  std::vector<ColorChangeListener> listeners;
  uint64_t nextToken = 1;
  int dispatchDepth = 0;
};

std::unordered_map<LuaVmRuntime*, std::unique_ptr<RuntimeColorsContext>>& runtimeColorsContexts() {
  static std::unordered_map<LuaVmRuntime*, std::unique_ptr<RuntimeColorsContext>> s_map;
  return s_map;
}

QObject* hostColorService() {
  QCoreApplication* app = QCoreApplication::instance();
  if (!app) return nullptr;
  return app->property("_gridlock_file_color_highlight_service").value<QObject*>();
}

bool invokeBoolNoArgs(QObject* svc, const char* method, bool fallback = false) {
  if (!svc) return fallback;
  bool result = fallback;
  const bool ok = QMetaObject::invokeMethod(svc, method, Qt::DirectConnection, Q_RETURN_ARG(bool, result));
  return ok ? result : fallback;
}

bool invokeBoolStringArg(QObject* svc, const char* method, const QString& arg, bool fallback = false) {
  if (!svc) return fallback;
  bool result = fallback;
  const bool ok = QMetaObject::invokeMethod(
      svc, method, Qt::DirectConnection, Q_RETURN_ARG(bool, result), Q_ARG(QString, arg));
  return ok ? result : fallback;
}

bool fallbackIsValidHexColor(const QString& colorStr) {
  static const QRegularExpression kHexRe(
      QStringLiteral("^#([0-9A-Fa-f]{3}|[0-9A-Fa-f]{6}|[0-9A-Fa-f]{8})$"));
  return kHexRe.match(colorStr.trimmed()).hasMatch();
}

bool fallbackIsValidPath(const QString& path) {
  const QString trimmed = path.trimmed();
  if (trimmed.isEmpty() || trimmed == QStringLiteral(".")) return false;
  const QString unified = QDir::fromNativeSeparators(trimmed);
  for (const QString& seg : unified.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
    if (seg == QStringLiteral("..")) return false;
  }
  return true;
}

QString requireNonEmptyStringArg(lua_State* L, int idx, const char* fnName, const char* argName) {
  if (!lua_isstring(L, idx)) {
    luaL_error(L, "%s: argument '%s' must be a non-empty string", fnName, argName);
    return QString();
  }
  size_t len = 0;
  const char* raw = lua_tolstring(L, idx, &len);
  const QString val = QString::fromUtf8(raw, static_cast<qsizetype>(len)).trimmed();
  if (val.isEmpty()) {
    luaL_error(L, "%s: argument '%s' must be a non-empty string", fnName, argName);
    return QString();
  }
  return val;
}

void dispatchColorChangedForRuntime(LuaVmRuntime* rt) {
  if (!rt) return;
  auto& map = runtimeColorsContexts();
  auto it = map.find(rt);
  if (it == map.end() || !it->second) return;
  RuntimeColorsContext* ctx = it->second.get();
  if (ctx->dispatchDepth >= 8 || ctx->listeners.empty()) return;

  // Snapshot handles before invoking Lua in case a callback modifies listeners or unloads the plugin.
  std::vector<void*> handles;
  handles.reserve(ctx->listeners.size());
  for (const auto& entry : ctx->listeners) {
    if (entry.cbHandle) handles.push_back(entry.cbHandle);
  }

  ++ctx->dispatchDepth;
  for (void* cbHandle : handles) {
    const auto resolved = LuaVmRuntime::resolveCallback(cbHandle);
    if (!resolved.has_value()) continue;
    LuaVmRuntime* targetRt = resolved->runtime;
    lua_State* L = resolved->state;
    if (!targetRt || !L || !targetRt->isStateActive(L, resolved->generation)) continue;
    lua_rawgeti(L, LUA_REGISTRYINDEX, resolved->luaFuncRef);
    if (!lua_isfunction(L, -1)) {
      lua_pop(L, 1);
      continue;
    }
    (void)targetRt->runProtectedCall(0, 0, "gl.colors.on_changed callback");
  }

  auto afterIt = map.find(rt);
  if (afterIt != map.end() && afterIt->second && afterIt->second->dispatchDepth > 0) {
    --afterIt->second->dispatchDepth;
  }
}

int lColorsIsEnabled(lua_State* L) {
  QObject* svc = hostColorService();
  const bool enabled = invokeBoolNoArgs(svc, "luaIsEnabled", false);
  lua_pushboolean(L, enabled ? 1 : 0);
  return 1;
}

int lColorsGet(lua_State* L) {
  const QString path = requireNonEmptyStringArg(L, 1, "gl.colors.get", "path");
  QObject* svc = hostColorService();
  if (!svc || !invokeBoolNoArgs(svc, "luaHasProjectRoot", false)) {
    lua_pushnil(L);
    lua_pushliteral(L, "No project is currently open");
    return 2;
  }
  const bool validPath = invokeBoolStringArg(svc, "luaIsValidPath", path, false);
  if (!validPath) {
    return luaL_error(L, "gl.colors.get: invalid project-relative path '%s'", path.toUtf8().constData());
  }

  QString hex;
  (void)QMetaObject::invokeMethod(
      svc, "luaGetColorHex", Qt::DirectConnection, Q_RETURN_ARG(QString, hex), Q_ARG(QString, path));
  if (hex.isEmpty()) {
    lua_pushnil(L);
    return 1;
  }
  const QByteArray utf8 = hex.toUtf8();
  lua_pushlstring(L, utf8.constData(), static_cast<size_t>(utf8.size()));
  return 1;
}

int lColorsSet(lua_State* L) {
  const QString path = requireNonEmptyStringArg(L, 1, "gl.colors.set", "path");
  const QString hexColor = requireNonEmptyStringArg(L, 2, "gl.colors.set", "hex_color");
  QObject* svc = hostColorService();

  const bool validPath = svc ? invokeBoolStringArg(svc, "luaIsValidPath", path, false)
                             : fallbackIsValidPath(path);
  if (!validPath) {
    return luaL_error(L, "gl.colors.set: invalid project-relative path '%s'", path.toUtf8().constData());
  }

  const bool validColor = svc ? invokeBoolStringArg(svc, "luaIsValidColor", hexColor, false)
                              : fallbackIsValidHexColor(hexColor);
  if (!validColor) {
    return luaL_error(L, "gl.colors.set: invalid color '%s'", hexColor.toUtf8().constData());
  }

  if (!svc || !invokeBoolNoArgs(svc, "luaHasProjectRoot", false)) {
    lua_pushboolean(L, 0);
    lua_pushliteral(L, "No project is currently open");
    return 2;
  }

  bool ok = false;
  (void)QMetaObject::invokeMethod(
      svc, "luaSetColorHex", Qt::DirectConnection, Q_RETURN_ARG(bool, ok),
      Q_ARG(QString, path), Q_ARG(QString, hexColor));
  if (!ok) {
    lua_pushboolean(L, 0);
    lua_pushliteral(L, "Failed to assign highlight color");
    return 2;
  }
  lua_pushboolean(L, 1);
  return 1;
}

int lColorsClear(lua_State* L) {
  const QString path = requireNonEmptyStringArg(L, 1, "gl.colors.clear", "path");
  QObject* svc = hostColorService();

  const bool validPath = svc ? invokeBoolStringArg(svc, "luaIsValidPath", path, false)
                             : fallbackIsValidPath(path);
  if (!validPath) {
    return luaL_error(L, "gl.colors.clear: invalid project-relative path '%s'", path.toUtf8().constData());
  }

  if (!svc || !invokeBoolNoArgs(svc, "luaHasProjectRoot", false)) {
    lua_pushboolean(L, 0);
    lua_pushliteral(L, "No project is currently open");
    return 2;
  }

  const bool removed = invokeBoolStringArg(svc, "luaClearColor", path, false);
  lua_pushboolean(L, removed ? 1 : 0);
  return 1;
}

int lColorsResetAll(lua_State* L) {
  QObject* svc = hostColorService();
  if (!svc || !invokeBoolNoArgs(svc, "luaHasProjectRoot", false)) {
    lua_pushboolean(L, 0);
    lua_pushliteral(L, "No project is currently open");
    return 2;
  }
  const bool ok = invokeBoolNoArgs(svc, "luaResetAll", false);
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

int lColorsList(lua_State* L) {
  QObject* svc = hostColorService();
  if (!svc || !invokeBoolNoArgs(svc, "luaHasProjectRoot", false)) {
    lua_pushnil(L);
    lua_pushliteral(L, "No project is currently open");
    return 2;
  }

  QVariantMap rules;
  (void)QMetaObject::invokeMethod(
      svc, "luaListRules", Qt::DirectConnection, Q_RETURN_ARG(QVariantMap, rules));
  lua_newtable(L);
  for (auto it = rules.constBegin(); it != rules.constEnd(); ++it) {
    const QByteArray kUtf8 = it.key().toUtf8();
    const QByteArray vUtf8 = it.value().toString().toUtf8();
    lua_pushlstring(L, kUtf8.constData(), static_cast<size_t>(kUtf8.size()));
    lua_pushlstring(L, vUtf8.constData(), static_cast<size_t>(vUtf8.size()));
    lua_rawset(L, -3);
  }
  return 1;
}

int lColorsOnChanged(lua_State* L) {
  luaL_checktype(L, 1, LUA_TFUNCTION);
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt) {
    return luaL_error(L, "gl.colors.on_changed: Lua runtime unavailable");
  }
  QObject* svc = hostColorService();
  if (!svc) {
    lua_pushnil(L);
    lua_pushliteral(L, "FileColorHighlightService is unavailable");
    return 2;
  }

  auto& map = runtimeColorsContexts();
  auto& ctxPtr = map[rt];
  if (!ctxPtr) {
    ctxPtr = std::make_unique<RuntimeColorsContext>();
    ctxPtr->relay = std::make_unique<LuaColorChangeRelay>(rt);
    ctxPtr->relay->setCallback(&dispatchColorChangedForRuntime);
  }
  if (ctxPtr->connectedService.data() != svc) {
    if (ctxPtr->conn) QObject::disconnect(ctxPtr->conn);
    ctxPtr->connectedService = svc;
    ctxPtr->conn = QObject::connect(
        svc, SIGNAL(colorsChanged()), ctxPtr->relay.get(), SLOT(onServiceColorsChanged()));
  }

  void* cbHandle = rt->retainCallback(1, "colors.on_changed");
  if (!cbHandle) {
    return luaL_error(L, "gl.colors.on_changed: failed to register callback");
  }
  const uint64_t token = ctxPtr->nextToken++;
  ctxPtr->listeners.push_back(ColorChangeListener{token, cbHandle});
  lua_pushinteger(L, static_cast<lua_Integer>(token));
  return 1;
}

int lColorsOffChanged(lua_State* L) {
  const lua_Integer rawToken = luaL_checkinteger(L, 1);
  if (rawToken <= 0) {
    lua_pushboolean(L, 0);
    return 1;
  }
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt) {
    lua_pushboolean(L, 0);
    return 1;
  }
  auto& map = runtimeColorsContexts();
  auto it = map.find(rt);
  if (it == map.end() || !it->second) {
    lua_pushboolean(L, 0);
    return 1;
  }
  auto& listeners = it->second->listeners;
  const uint64_t token = static_cast<uint64_t>(rawToken);
  for (auto lit = listeners.begin(); lit != listeners.end(); ++lit) {
    if (lit->token == token) {
      if (lit->cbHandle) LuaVmRuntime::releaseCallbackHandle(lit->cbHandle);
      listeners.erase(lit);
      lua_pushboolean(L, 1);
      return 1;
    }
  }
  lua_pushboolean(L, 0);
  return 1;
}

}  // namespace

void registerLuaColorsBindings(lua_State* L, LuaVmRuntime* /*rt*/, int glTableIdx) {
  static const luaL_Reg kColorFuncs[] = {
      {"is_enabled", lColorsIsEnabled},
      {"get", lColorsGet},
      {"set", lColorsSet},
      {"clear", lColorsClear},
      {"reset_all", lColorsResetAll},
      {"list", lColorsList},
      {"on_changed", lColorsOnChanged},
      {"off_changed", lColorsOffChanged},
      {nullptr, nullptr},
  };
  lua_newtable(L);
  glLuaSetFuncs(L, kColorFuncs, 0);
  lua_setfield(L, glTableIdx, "colors");
}

void cleanupLuaColorsBindings(LuaVmRuntime* rt) noexcept {
  if (!rt) return;
  auto& map = runtimeColorsContexts();
  auto it = map.find(rt);
  if (it == map.end()) return;
  if (it->second) {
    if (it->second->conn) QObject::disconnect(it->second->conn);
    for (const auto& entry : it->second->listeners) {
      if (entry.cbHandle) LuaVmRuntime::releaseCallbackHandle(entry.cbHandle);
    }
    it->second->listeners.clear();
    it->second->relay.reset();
  }
  map.erase(it);
}

}  // namespace gridlock::lua_host

#include "LuaBindingsColors.moc"
