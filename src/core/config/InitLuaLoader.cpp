/// @file InitLuaLoader.cpp
/// @brief Sandboxed, watchdog-guarded `<global_config_dir>/init.lua` loader and `gridlock.*` API.

#include "InitLuaLoader.hpp"

#include "../editor/SnippetRegistry.hpp"
#include "../managers/ConfigManager.hpp"
#include "../managers/ShortcutManager.hpp"
#include "../utils/ErrorLog.hpp"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QKeySequence>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

#if defined(GRIDLOCK_HAS_LUA) && GRIDLOCK_HAS_LUA
extern "C" {
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
#if defined(__has_include)
#if __has_include(<luajit.h>)
#include <luajit.h>
#endif
#endif
}
#endif

namespace gridlock::core::config {

namespace {

#if defined(GRIDLOCK_HAS_LUA) && GRIDLOCK_HAS_LUA

constexpr const char* kCtxRegistryKey = "_gridlock_init_lua_ctx";
constexpr const char* kTracebackRegistryKey = "_gridlock_init_lua_traceback";
constexpr int kWatchdogStepInstructions = 4096;
constexpr int kMaxSettingsTableDepth = 6;

struct InitLuaVmContext {
  QString configDir;
  InitLuaHostHooks hooks;
  InitLuaReport* report = nullptr;
  QElapsedTimer timer;
  int timeoutMs = 1500;
  int64_t maxInstructions = 2'000'000;
  int64_t instructionCount = 0;
};

InitLuaVmContext* getVmContext(lua_State* L) {
  lua_getfield(L, LUA_REGISTRYINDEX, kCtxRegistryKey);
  auto* ctx = static_cast<InitLuaVmContext*>(lua_touserdata(L, -1));
  lua_pop(L, 1);
  return ctx;
}

void addWarning(InitLuaVmContext* ctx, const QString& warning) {
  if (!ctx || !ctx->report || warning.trimmed().isEmpty()) return;
  ctx->report->warnings.append(warning);
  glLogWarn("init.lua", warning);
}

QString toQString(lua_State* L, int idx) {
  size_t len = 0;
  const char* s = lua_tolstring(L, idx, &len);
  if (!s) return {};
  return QString::fromUtf8(s, static_cast<qsizetype>(len));
}

QString resolveRelativePath(const QString& baseDir, const QString& rawPath) {
  const QString trimmed = rawPath.trimmed();
  if (trimmed.isEmpty()) return {};
  if (QDir::isAbsolutePath(trimmed)) return QDir::cleanPath(trimmed);
  return QDir::cleanPath(QDir(baseDir).filePath(trimmed));
}

void initLuaWatchdogHook(lua_State* L, lua_Debug* /*ar*/) {
  auto* ctx = getVmContext(L);
  if (!ctx) return;
  ctx->instructionCount += kWatchdogStepInstructions;
  if (ctx->instructionCount >= ctx->maxInstructions || ctx->timer.elapsed() >= ctx->timeoutMs) {
    if (ctx->report) ctx->report->timedOut = true;
    luaL_error(L, "init.lua watchdog limit exceeded (%lld ms / %lld instructions)",
               static_cast<long long>(ctx->timer.elapsed()),
               static_cast<long long>(ctx->instructionCount));
  }
}

int initLuaErrorHandler(lua_State* L) {
  const char* msg = lua_tostring(L, 1);
  if (!msg) {
    if (luaL_callmeta(L, 1, "__tostring") && lua_type(L, -1) == LUA_TSTRING) {
      return 1;
    }
    msg = "(non-string Lua error object)";
  }
  lua_getfield(L, LUA_REGISTRYINDEX, kTracebackRegistryKey);
  if (lua_isfunction(L, -1)) {
    lua_pushstring(L, msg);
    lua_pushinteger(L, 2);
    if (lua_pcall(L, 2, 1, 0) == 0 && lua_type(L, -1) == LUA_TSTRING) {
      return 1;
    }
    lua_pop(L, 1);
  } else {
    lua_pop(L, 1);
  }
  lua_pushstring(L, msg);
  return 1;
}

int gridlockReadOnlyNewIndex(lua_State* L) {
  const QString field = (lua_type(L, 2) == LUA_TSTRING) ? toQString(L, 2) : QStringLiteral("<field>");
  return luaL_error(L, "gridlock.%s is read-only", field.toUtf8().constData());
}

bool extractLuaValue(lua_State* L, int idx, InitLuaSettingValue* out, QString* warnOut, const QString& key) {
  const int t = lua_type(L, idx);
  if (t == LUA_TBOOLEAN) {
    out->kind = InitLuaSettingValue::Kind::Bool;
    out->boolValue = (lua_toboolean(L, idx) != 0);
    return true;
  }
  if (t == LUA_TNUMBER) {
    const double d = static_cast<double>(lua_tonumber(L, idx));
    if (std::isfinite(d) && std::floor(d) == d &&
        d >= static_cast<double>(std::numeric_limits<int>::min()) &&
        d <= static_cast<double>(std::numeric_limits<int>::max())) {
      out->kind = InitLuaSettingValue::Kind::Int;
      out->intValue = static_cast<int>(d);
    } else {
      out->kind = InitLuaSettingValue::Kind::Double;
      out->doubleValue = d;
    }
    return true;
  }
  if (t == LUA_TSTRING) {
    out->kind = InitLuaSettingValue::Kind::String;
    out->stringValue = toQString(L, idx);
    return true;
  }
  if (warnOut) {
    *warnOut = QStringLiteral("Setting '%1' received unsupported Lua value type '%2'.")
                   .arg(key, QString::fromUtf8(lua_typename(L, t)));
  }
  return false;
}

void applySingleLuaSetting(InitLuaVmContext* ctx, const QString& key, lua_State* L, int valIdx) {
  InitLuaSettingValue val;
  QString warn;
  if (!extractLuaValue(L, valIdx, &val, &warn, key)) {
    addWarning(ctx, warn);
    return;
  }
  if (!applyInitLuaSetting(key, val, &warn)) {
    addWarning(ctx, warn);
    return;
  }
  const QString norm = key.trimmed().toLower();
  if ((norm == QLatin1String("theme") || norm == QLatin1String("appearance.theme")) &&
      val.kind == InitLuaSettingValue::Kind::String) {
    const QString themeName = val.stringValue.trimmed();
    if (ctx && ctx->report) ctx->report->requestedTheme = themeName;
    if (ctx && ctx->hooks.applyTheme) {
      QString themeWarn;
      if (!ctx->hooks.applyTheme(themeName, &themeWarn) && !themeWarn.isEmpty()) {
        addWarning(ctx, themeWarn);
      }
    }
  }
}

void applySettingsTableRecursive(InitLuaVmContext* ctx,
                                 lua_State* L,
                                 int tblIdx,
                                 const QString& prefix,
                                 int depth) {
  if (depth > kMaxSettingsTableDepth) {
    addWarning(ctx, QStringLiteral("gridlock.settings() exceeded max table nesting depth at '%1'.").arg(prefix));
    return;
  }
  if (tblIdx < 0) tblIdx = lua_gettop(L) + tblIdx + 1;
  lua_pushnil(L);
  while (lua_next(L, tblIdx) != 0) {
    if (lua_type(L, -2) != LUA_TSTRING) {
      addWarning(ctx, QStringLiteral("gridlock.settings() ignored non-string key."));
      lua_pop(L, 1);
      continue;
    }
    const QString subKey = toQString(L, -2);
    const QString fullKey = prefix.isEmpty() ? subKey : (prefix + QLatin1Char('.') + subKey);
    if (lua_type(L, -1) == LUA_TTABLE) {
      applySettingsTableRecursive(ctx, L, lua_gettop(L), fullKey, depth + 1);
    } else {
      applySingleLuaSetting(ctx, fullKey, L, lua_gettop(L));
    }
    lua_pop(L, 1);
  }
}

int luaGridlockSet(lua_State* L) {
  auto* ctx = getVmContext(L);
  if (lua_gettop(L) < 2 || lua_type(L, 1) != LUA_TSTRING) {
    addWarning(ctx, QStringLiteral("gridlock.set(key, value) expects a string key and a value."));
    lua_pushboolean(L, 0);
    return 1;
  }
  const QString key = toQString(L, 1);
  const int prevWarnCount = ctx && ctx->report ? static_cast<int>(ctx->report->warnings.size()) : 0;
  applySingleLuaSetting(ctx, key, L, 2);
  const bool ok = !ctx || !ctx->report || static_cast<int>(ctx->report->warnings.size()) == prevWarnCount;
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

int luaGridlockSettings(lua_State* L) {
  auto* ctx = getVmContext(L);
  if (lua_gettop(L) < 1 || lua_type(L, 1) != LUA_TTABLE) {
    addWarning(ctx, QStringLiteral("gridlock.settings(table) expects a Lua table."));
    lua_pushboolean(L, 0);
    return 1;
  }
  applySettingsTableRecursive(ctx, L, 1, QString(), 0);
  lua_pushboolean(L, 1);
  return 1;
}

int luaGridlockTheme(lua_State* L) {
  auto* ctx = getVmContext(L);
  if (lua_gettop(L) < 1 || lua_type(L, 1) != LUA_TSTRING) {
    addWarning(ctx, QStringLiteral("gridlock.theme(name) expects a non-empty theme name string."));
    lua_pushboolean(L, 0);
    return 1;
  }
  const QString name = toQString(L, 1).trimmed();
  if (name.isEmpty()) {
    addWarning(ctx, QStringLiteral("gridlock.theme(name) expects a non-empty theme name string."));
    lua_pushboolean(L, 0);
    return 1;
  }
  ConfigManager::instance().setThemeName(name);
  if (ctx && ctx->report) ctx->report->requestedTheme = name;
  bool applied = true;
  if (ctx && ctx->hooks.applyTheme) {
    QString warn;
    applied = ctx->hooks.applyTheme(name, &warn);
    if (!applied && !warn.isEmpty()) addWarning(ctx, warn);
  }
  lua_pushboolean(L, applied ? 1 : 0);
  return 1;
}

int luaGridlockImportTheme(lua_State* L) {
  auto* ctx = getVmContext(L);
  if (lua_gettop(L) < 1 || lua_type(L, 1) != LUA_TSTRING) {
    addWarning(ctx, QStringLiteral("gridlock.import_theme(path) expects a file path string."));
    lua_pushboolean(L, 0);
    return 1;
  }
  const QString rawPath = toQString(L, 1).trimmed();
  const QString absPath = resolveRelativePath(ctx ? ctx->configDir : QString(), rawPath);
  const QFileInfo fi(absPath);
  if (absPath.isEmpty() || !fi.exists() || !fi.isFile()) {
    addWarning(ctx, QStringLiteral("gridlock.import_theme(): file not found: %1").arg(rawPath));
    lua_pushboolean(L, 0);
    return 1;
  }
  if (ctx && ctx->report && !ctx->report->importedThemePaths.contains(absPath)) {
    ctx->report->importedThemePaths.append(absPath);
  }
  bool ok = true;
  if (ctx && ctx->hooks.importTheme) {
    QString err;
    ok = ctx->hooks.importTheme(absPath, &err);
    if (!ok) {
      addWarning(ctx, err.isEmpty()
                          ? QStringLiteral("Failed to import theme from %1").arg(absPath)
                          : err);
    }
  }
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

int luaGridlockSnippets(lua_State* L) {
  auto* ctx = getVmContext(L);
  if (lua_gettop(L) < 1 || lua_type(L, 1) != LUA_TSTRING) {
    addWarning(ctx, QStringLiteral("gridlock.snippets(path) expects a file or directory path string."));
    lua_pushboolean(L, 0);
    return 1;
  }
  const QString rawPath = toQString(L, 1).trimmed();
  const QString absPath = resolveRelativePath(ctx ? ctx->configDir : QString(), rawPath);
  if (absPath.isEmpty() || !QFileInfo::exists(absPath)) {
    addWarning(ctx, QStringLiteral("gridlock.snippets(): path does not exist: %1").arg(rawPath));
    lua_pushboolean(L, 0);
    return 1;
  }
  const bool registered = editor::SnippetRegistry::registerExtraSnippetPath(absPath);
  if (registered && ctx && ctx->report && !ctx->report->registeredSnippetPaths.contains(absPath)) {
    ctx->report->registeredSnippetPaths.append(absPath);
  }
  lua_pushboolean(L, registered ? 1 : 0);
  return 1;
}

int luaGridlockPlugin(lua_State* L) {
  auto* ctx = getVmContext(L);
  if (lua_gettop(L) < 1 || lua_type(L, 1) != LUA_TSTRING) {
    addWarning(ctx, QStringLiteral("gridlock.plugin(path_or_id, opts) expects a plugin path or ID string."));
    lua_pushboolean(L, 0);
    return 1;
  }
  const QString pathOrId = toQString(L, 1).trimmed();
  if (pathOrId.isEmpty()) {
    addWarning(ctx, QStringLiteral("gridlock.plugin() requires a non-empty path or plugin ID."));
    lua_pushboolean(L, 0);
    return 1;
  }

  bool enabled = true;
  if (lua_gettop(L) >= 2 && !lua_isnil(L, 2)) {
    if (lua_type(L, 2) == LUA_TTABLE) {
      lua_getfield(L, 2, "enabled");
      if (!lua_isnil(L, -1)) {
        if (lua_type(L, -1) == LUA_TBOOLEAN) {
          enabled = (lua_toboolean(L, -1) != 0);
        } else {
          addWarning(ctx, QStringLiteral("gridlock.plugin('%1'): opts.enabled expects a boolean.").arg(pathOrId));
        }
      }
      lua_pop(L, 1);
    } else {
      addWarning(ctx, QStringLiteral("gridlock.plugin('%1'): opts expects a table.").arg(pathOrId));
    }
  }

  InitLuaPluginRequest req;
  req.pathOrId = pathOrId;
  req.enabled = enabled;

  const bool looksLikePath = pathOrId.contains(QLatin1Char('/')) ||
                             pathOrId.contains(QLatin1Char('\\')) ||
                             pathOrId.endsWith(QStringLiteral(".so"), Qt::CaseInsensitive) ||
                             pathOrId.endsWith(QStringLiteral(".dylib"), Qt::CaseInsensitive) ||
                             pathOrId.endsWith(QStringLiteral(".dll"), Qt::CaseInsensitive) ||
                             pathOrId.endsWith(QStringLiteral(".lua"), Qt::CaseInsensitive);
  if (looksLikePath) {
    req.isPath = true;
    const QString direct = resolveRelativePath(ctx ? ctx->configDir : QString(), pathOrId);
    const QString underPlugins =
        resolveRelativePath(QDir(ctx ? ctx->configDir : QString()).filePath(QStringLiteral("plugins")), pathOrId);
    if (QFileInfo::exists(direct)) {
      req.resolvedPath = direct;
    } else if (QFileInfo::exists(underPlugins)) {
      req.resolvedPath = underPlugins;
    } else {
      req.resolvedPath = direct;
      addWarning(ctx, QStringLiteral("gridlock.plugin(): plugin path not found: %1").arg(pathOrId));
    }
  } else {
    ConfigManager::instance().setPluginGloballyEnabled(pathOrId, enabled);
  }

  if (ctx && ctx->report) ctx->report->pluginRequests.append(req);
  bool ok = !req.isPath || QFileInfo::exists(req.resolvedPath);
  if (ctx && ctx->hooks.loadPlugin) {
    QString warn;
    ok = ctx->hooks.loadPlugin(req, &warn);
    if (!ok && !warn.isEmpty()) addWarning(ctx, warn);
  }
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

int luaGridlockKeymap(lua_State* L) {
  auto* ctx = getVmContext(L);
  if (lua_gettop(L) < 3 || lua_type(L, 1) != LUA_TSTRING ||
      lua_type(L, 2) != LUA_TSTRING || lua_type(L, 3) != LUA_TSTRING) {
    addWarning(ctx, QStringLiteral("gridlock.keymap(mode, chord, command_id) expects three strings."));
    lua_pushboolean(L, 0);
    return 1;
  }

  const QString mode = toQString(L, 1).trimmed().toLower();
  const QString chord = toQString(L, 2).trimmed();
  const QString commandId = toQString(L, 3).trimmed();
  if (mode.isEmpty() || chord.isEmpty() || commandId.isEmpty()) {
    addWarning(ctx, QStringLiteral("gridlock.keymap() arguments must be non-empty strings."));
    lua_pushboolean(L, 0);
    return 1;
  }

  static const QStringList kValidModes = {
      QStringLiteral("global"), QStringLiteral("normal"), QStringLiteral("vim"),
      QStringLiteral("leader"), QStringLiteral("emacs"), QStringLiteral("visual"),
      QStringLiteral("insert"), QStringLiteral("all")};
  if (!kValidModes.contains(mode)) {
    addWarning(ctx, QStringLiteral("gridlock.keymap(): unknown mode '%1' (expected global, normal, leader, emacs, visual, insert, or all).").arg(mode));
    lua_pushboolean(L, 0);
    return 1;
  }

  if (ctx && ctx->report) {
    for (const auto& prev : ctx->report->keymapRequests) {
      if (prev.mode == mode && prev.chord == chord && prev.commandId != commandId) {
        addWarning(ctx, QStringLiteral("Keymap conflict in init.lua: (%1, '%2') reassigned from '%3' to '%4'.")
                            .arg(mode, chord, prev.commandId, commandId));
      }
    }
  }

  if (mode == QLatin1String("global") || mode == QLatin1String("all")) {
    const QKeySequence seq = QKeySequence::fromString(chord, QKeySequence::PortableText);
    if (!seq.isEmpty()) {
      auto& sm = ShortcutManager::instance();
      for (const auto& b : sm.registeredBindings()) {
        if (b.id != commandId && !b.currentShortcut.isEmpty() && b.currentShortcut == seq) {
          addWarning(ctx, QStringLiteral("Keymap conflict: shortcut '%1' for '%2' collides with '%3'.")
                              .arg(chord, commandId, b.id));
        }
      }
      (void)sm.setShortcutForAction(commandId, seq, /*persist=*/false);
    }
  }

  InitLuaKeymapRequest req{mode, chord, commandId};
  if (ctx && ctx->report) ctx->report->keymapRequests.append(req);
  bool ok = true;
  if (ctx && ctx->hooks.bindKeymap) {
    QString warn;
    ok = ctx->hooks.bindKeymap(req, &warn);
    if (!ok && !warn.isEmpty()) addWarning(ctx, warn);
  }
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

int luaGridlockLog(lua_State* L) {
  auto* ctx = getVmContext(L);
  QString level = QStringLiteral("info");
  QString msg;
  if (lua_gettop(L) == 1) {
    msg = toQString(L, 1);
  } else if (lua_gettop(L) >= 2) {
    level = toQString(L, 1).trimmed().toLower();
    msg = toQString(L, 2);
  } else {
    return 0;
  }

  if (level == QLatin1String("trace") || level == QLatin1String("debug")) {
    glLogTrace("init.lua", msg);
  } else if (level == QLatin1String("warn") || level == QLatin1String("warning")) {
    glLogWarn("init.lua", msg);
  } else if (level == QLatin1String("error") || level == QLatin1String("err")) {
    glLogError("init.lua", msg);
  } else {
    if (level != QLatin1String("info")) {
      addWarning(ctx, QStringLiteral("gridlock.log(): unknown level '%1', defaulting to info.").arg(level));
      level = QStringLiteral("info");
    }
    glLogInfo("init.lua", msg);
  }

  if (ctx && ctx->report) {
    ctx->report->logs.append(QStringLiteral("[%1] %2").arg(level, msg));
  }
  if (ctx && ctx->hooks.logMessage) {
    ctx->hooks.logMessage(level, msg);
  }
  return 0;
}

int luaSandboxedPrint(lua_State* L) {
  auto* ctx = getVmContext(L);
  const int argc = lua_gettop(L);
  QStringList parts;
  parts.reserve(argc);
  for (int i = 1; i <= argc; ++i) {
    lua_getglobal(L, "tostring");
    lua_pushvalue(L, i);
    if (lua_pcall(L, 1, 1, 0) == 0) {
      parts.append(toQString(L, -1));
    }
    lua_pop(L, 1);
  }
  const QString line = parts.join(QLatin1Char('\t'));
  glLogInfo("init.lua", line);
  if (ctx && ctx->report) {
    ctx->report->logs.append(QStringLiteral("[info] %1").arg(line));
  }
  if (ctx && ctx->hooks.logMessage) {
    ctx->hooks.logMessage(QStringLiteral("info"), line);
  }
  return 0;
}

void configureSandboxAndPackagePath(lua_State* L, const QString& configDir) {
  // Capture debug.traceback into registry before removing global `debug`.
  lua_getglobal(L, "debug");
  if (lua_istable(L, -1)) {
    lua_getfield(L, -1, "traceback");
    lua_setfield(L, LUA_REGISTRYINDEX, kTracebackRegistryKey);
  }
  lua_pop(L, 1);

  // Strip unsafe globals to keep init.lua declarative and safe.
  for (const char* unsafeGlobal : {"os", "io", "debug", "dofile", "loadfile"}) {
    lua_pushnil(L);
    lua_setglobal(L, unsafeGlobal);
  }

  // Scope package.path strictly to <configDir> and <configDir>/lua/, and disable C module loaders.
  const QString cleanDir = QDir::cleanPath(configDir);
  const QString pkgPath = QStringLiteral("%1/?.lua;%1/?/init.lua;%1/lua/?.lua;%1/lua/?/init.lua")
                              .arg(cleanDir);
  lua_getglobal(L, "package");
  if (lua_istable(L, -1)) {
    const QByteArray pathUtf8 = pkgPath.toUtf8();
    lua_pushlstring(L, pathUtf8.constData(), static_cast<size_t>(pathUtf8.size()));
    lua_setfield(L, -2, "path");
    lua_pushliteral(L, "");
    lua_setfield(L, -2, "cpath");

    // Disable C / all-in-one loaders across both LuaJIT (loaders) and Lua 5.4 (searchers).
    for (const char* field : {"loaders", "searchers"}) {
      lua_getfield(L, -1, field);
      if (lua_istable(L, -1)) {
        lua_pushnil(L);
        lua_rawseti(L, -2, 3);
        lua_pushnil(L);
        lua_rawseti(L, -2, 4);
      }
      lua_pop(L, 1);
    }
  }
  lua_pop(L, 1);

  // Route print(...) through GridlockLog.
  lua_pushcfunction(L, &luaSandboxedPrint);
  lua_setglobal(L, "print");
}

void registerGridlockApiTable(lua_State* L, const QString& configDir) {
  // Backing table holds read-only config_dir and API functions.
  lua_newtable(L);
  const QByteArray dirUtf8 = QDir::cleanPath(configDir).toUtf8();
  lua_pushlstring(L, dirUtf8.constData(), static_cast<size_t>(dirUtf8.size()));
  lua_setfield(L, -2, "config_dir");

  lua_pushcfunction(L, &luaGridlockSet);
  lua_setfield(L, -2, "set");
  lua_pushcfunction(L, &luaGridlockSettings);
  lua_setfield(L, -2, "settings");
  lua_pushcfunction(L, &luaGridlockTheme);
  lua_setfield(L, -2, "theme");
  lua_pushcfunction(L, &luaGridlockImportTheme);
  lua_setfield(L, -2, "import_theme");
  lua_pushcfunction(L, &luaGridlockSnippets);
  lua_setfield(L, -2, "snippets");
  lua_pushcfunction(L, &luaGridlockPlugin);
  lua_setfield(L, -2, "plugin");
  lua_pushcfunction(L, &luaGridlockKeymap);
  lua_setfield(L, -2, "keymap");
  lua_pushcfunction(L, &luaGridlockLog);
  lua_setfield(L, -2, "log");

  // Proxy table with read-only metatable so `gridlock.config_dir = ...` fails cleanly.
  lua_newtable(L);  // proxy
  lua_newtable(L);  // metatable
  lua_pushvalue(L, -3);  // backing table
  lua_setfield(L, -2, "__index");
  lua_pushcfunction(L, &gridlockReadOnlyNewIndex);
  lua_setfield(L, -2, "__newindex");
  lua_pushboolean(L, 0);
  lua_setfield(L, -2, "__metatable");
  lua_setmetatable(L, -2);
  lua_setglobal(L, "gridlock");
  lua_pop(L, 1);  // pop backing table
}

#endif  // GRIDLOCK_HAS_LUA

}  // namespace

InitLuaLoader& InitLuaLoader::instance() {
  static InitLuaLoader loader;
  return loader;
}

QString InitLuaLoader::initLuaFilePath() {
  return QDir(ConfigManager::configDirectory()).filePath(QStringLiteral("init.lua"));
}

QString InitLuaLoader::starterTemplateContent() {
  return QStringLiteral(
      "-- GridLock Global Configuration (init.lua)\n"
      "-- Place modular helper files under lua/ (e.g. require(\"keybindings\"))\n"
      "-- Launch with --no-init-lua to bypass this file in safe mode.\n"
      "\n"
      "gridlock.log(\"info\", \"Loading GridLock init.lua from \" .. gridlock.config_dir)\n"
      "\n"
      "-- Activate a built-in or imported theme:\n"
      "-- gridlock.theme(\"gridlock_slate\")\n"
      "-- gridlock.import_theme(\"themes/my_theme.yaml\")\n"
      "\n"
      "-- Declarative settings:\n"
      "gridlock.settings({\n"
      "  editor = {\n"
      "    show_edge_column = true,\n"
      "    edge_column = 100,\n"
      "    lsp_completion_min_chars = 3,\n"
      "  },\n"
      "})\n"
      "\n"
      "-- Extra snippet packs or directories (relative to gridlock.config_dir):\n"
      "-- gridlock.snippets(\"snippets/custom.toml\")\n"
      "\n"
      "-- Plugins (by ID or relative path under gridlock.config_dir/plugins/):\n"
      "-- gridlock.plugin(\"plugins/my_plugin.so\", { enabled = true })\n"
      "\n"
      "-- Custom keymaps (modes: global, normal, leader, emacs):\n"
      "-- gridlock.keymap(\"leader\", \"<leader> r c\", \"actionReloadInitLua\")\n");
}

InitLuaReport InitLuaLoader::markSkipped(const QString& configDir) {
  InitLuaReport report;
  const QString dir = configDir.trimmed().isEmpty() ? ConfigManager::configDirectory()
                                                    : QDir::cleanPath(configDir.trimmed());
  report.configDir = dir;
  report.initFilePath = QDir(dir).filePath(QStringLiteral("init.lua"));
  report.found = QFileInfo::exists(report.initFilePath);
  report.skipped = true;
  report.ok = true;
  m_lastReport = report;
  return report;
}

InitLuaReport InitLuaLoader::load(const InitLuaHostHooks& hooks,
                                  int timeoutMs,
                                  int maxInstructions) {
  return loadFromDirectory(ConfigManager::configDirectory(), hooks, timeoutMs, maxInstructions);
}

InitLuaReport InitLuaLoader::loadFromDirectory(const QString& configDir,
                                               const InitLuaHostHooks& hooks,
                                               int timeoutMs,
                                               int maxInstructions) {
  InitLuaReport report;
  const QString cleanDir = configDir.trimmed().isEmpty() ? ConfigManager::configDirectory()
                                                         : QDir::cleanPath(configDir.trimmed());
  report.configDir = cleanDir;
  report.initFilePath = QDir(cleanDir).filePath(QStringLiteral("init.lua"));

  // Clear previously registered runtime extra snippet paths so reloads are idempotent.
  editor::SnippetRegistry::clearExtraSnippetPaths();

  const QFileInfo initFi(report.initFilePath);
  if (!initFi.exists() || !initFi.isFile()) {
    report.found = false;
    report.ok = true;
    m_lastReport = report;
    return report;
  }
  report.found = true;

#if defined(GRIDLOCK_HAS_LUA) && GRIDLOCK_HAS_LUA
  lua_State* L = luaL_newstate();
  if (!L) {
    report.ok = false;
    report.errorMessage = QStringLiteral("Failed to allocate Lua VM for init.lua.");
    glLogError("init.lua", report.errorMessage, report.initFilePath);
    m_lastReport = report;
    return report;
  }

  luaL_openlibs(L);
#ifdef LUAJIT_VERSION
  // Keep interpreter active so LUA_MASKCOUNT watchdog deterministically interrupts runaway loops.
  luaJIT_setmode(L, 0, LUAJIT_MODE_ENGINE | LUAJIT_MODE_OFF);
#endif

  configureSandboxAndPackagePath(L, cleanDir);
  registerGridlockApiTable(L, cleanDir);

  InitLuaVmContext ctx;
  ctx.configDir = cleanDir;
  ctx.hooks = hooks;
  ctx.report = &report;
  ctx.timeoutMs = std::clamp(timeoutMs, 50, 30000);
  ctx.maxInstructions = std::max<int64_t>(kWatchdogStepInstructions, maxInstructions);
  ctx.timer.start();

  lua_pushlightuserdata(L, &ctx);
  lua_setfield(L, LUA_REGISTRYINDEX, kCtxRegistryKey);

  const QByteArray pathUtf8 = report.initFilePath.toUtf8();
  const int loadRc = luaL_loadfile(L, pathUtf8.constData());
  if (loadRc != 0) {
    const char* err = lua_tostring(L, -1);
    report.ok = false;
    report.errorMessage = err ? QString::fromUtf8(err)
                              : QStringLiteral("Syntax error while loading init.lua.");
    glLogError("init.lua", QStringLiteral("Failed to parse init.lua"), report.errorMessage);
    lua_close(L);
    m_lastReport = report;
    return report;
  }

  lua_pushcfunction(L, &initLuaErrorHandler);
  lua_insert(L, -2);  // place error handler below loaded chunk
  const int errFuncIdx = lua_gettop(L) - 1;

  lua_sethook(L, &initLuaWatchdogHook, LUA_MASKCOUNT, kWatchdogStepInstructions);
  const int callRc = lua_pcall(L, 0, 0, errFuncIdx);
  lua_sethook(L, nullptr, 0, 0);

  if (callRc != 0) {
    const char* err = lua_tostring(L, -1);
    report.ok = false;
    report.errorMessage = err ? QString::fromUtf8(err)
                              : QStringLiteral("Runtime error while executing init.lua.");
    glLogError("init.lua", QStringLiteral("Error executing init.lua"), report.errorMessage);
  } else {
    report.ok = true;
    glLogInfo("init.lua", QStringLiteral("Loaded global init.lua"), report.initFilePath);
  }

  lua_close(L);
  m_lastReport = report;
  return report;
#else
  Q_UNUSED(hooks);
  Q_UNUSED(timeoutMs);
  Q_UNUSED(maxInstructions);
  report.ok = false;
  report.errorMessage = QStringLiteral("Lua runtime is disabled in this build; skipping init.lua.");
  report.warnings.append(report.errorMessage);
  glLogWarn("init.lua", report.errorMessage, report.initFilePath);
  m_lastReport = report;
  return report;
#endif
}

}  // namespace gridlock::core::config
