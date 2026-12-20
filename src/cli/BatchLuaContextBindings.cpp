/// @file BatchLuaContextBindings.cpp
/// @brief Lua `ctx:*` breakpoint inspection methods and `batch.*` output/file/JSON/report helpers.

#include "BatchLuaInternal.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QSaveFile>

#include <algorithm>
#include <cmath>

namespace gridlock::cli::detail {

#if defined(GRIDLOCK_HAS_LUA) && GRIDLOCK_HAS_LUA

namespace {

constexpr int kMaxJsonDepth = 32;

QString formatLuaArgsLine(lua_State* L) {
  const int argc = lua_gettop(L);
  QStringList parts;
  parts.reserve(argc);
  for (int i = 1; i <= argc; ++i) {
    lua_getglobal(L, "tostring");
    lua_pushvalue(L, i);
    if (lua_pcall(L, 1, 1, 0) == 0) {
      parts.append(toQString(L, -1));
    } else {
      parts.append(QStringLiteral("<unprintable>"));
    }
    lua_pop(L, 1);
  }
  return parts.join(QLatin1Char('\t')) + QLatin1Char('\n');
}

bool luaToJsonValue(lua_State* L, int idx, int depth, QJsonValue* out, QString* errOut) {
  if (depth > kMaxJsonDepth) {
    if (errOut) *errOut = QStringLiteral("JSON nesting depth exceeded %1 (possible cyclic table).").arg(kMaxJsonDepth);
    return false;
  }
  if (idx < 0) idx = lua_gettop(L) + idx + 1;
  switch (lua_type(L, idx)) {
    case LUA_TNIL:
      *out = QJsonValue(QJsonValue::Null);
      return true;
    case LUA_TBOOLEAN:
      *out = QJsonValue(lua_toboolean(L, idx) != 0);
      return true;
    case LUA_TNUMBER: {
      const double d = static_cast<double>(lua_tonumber(L, idx));
      if (!std::isfinite(d)) {
        *out = QJsonValue(QJsonValue::Null);
      } else if (std::floor(d) == d && d >= -9007199254740991.0 && d <= 9007199254740991.0) {
        *out = QJsonValue(static_cast<qint64>(d));
      } else {
        *out = QJsonValue(d);
      }
      return true;
    }
    case LUA_TSTRING:
      *out = QJsonValue(toQString(L, idx));
      return true;
    case LUA_TTABLE: {
      bool isArray = true;
      int maxIndex = 0;
      int keyCount = 0;
      lua_pushnil(L);
      while (lua_next(L, idx) != 0) {
        ++keyCount;
        if (lua_type(L, -2) == LUA_TNUMBER) {
          const double k = static_cast<double>(lua_tonumber(L, -2));
          if (std::floor(k) == k && k >= 1.0 && k <= 1000000.0) {
            maxIndex = std::max(maxIndex, static_cast<int>(k));
          } else {
            isArray = false;
          }
        } else {
          isArray = false;
        }
        lua_pop(L, 1);
      }

      if (keyCount == 0) {
        *out = QJsonObject{};
        return true;
      }
      if (isArray && maxIndex == keyCount) {
        QJsonArray arr;
        for (int i = 1; i <= maxIndex; ++i) {
          lua_rawgeti(L, idx, i);
          QJsonValue elem;
          const bool ok = luaToJsonValue(L, lua_gettop(L), depth + 1, &elem, errOut);
          lua_pop(L, 1);
          if (!ok) return false;
          arr.append(elem);
        }
        *out = arr;
        return true;
      }

      QJsonObject obj;
      lua_pushnil(L);
      while (lua_next(L, idx) != 0) {
        QString key;
        if (lua_type(L, -2) == LUA_TSTRING) {
          key = toQString(L, -2);
        } else if (lua_type(L, -2) == LUA_TNUMBER) {
          key = QString::number(static_cast<double>(lua_tonumber(L, -2)));
        } else {
          lua_pop(L, 1);
          continue;
        }
        QJsonValue val;
        const bool ok = luaToJsonValue(L, lua_gettop(L), depth + 1, &val, errOut);
        lua_pop(L, 1);
        if (!ok) return false;
        obj.insert(key, val);
      }
      *out = obj;
      return true;
    }
    default:
      if (errOut) {
        *errOut = QStringLiteral("Unsupported Lua type '%1' for JSON serialization.")
                      .arg(QString::fromUtf8(lua_typename(L, lua_type(L, idx))));
      }
      return false;
  }
}

StopCtxUserdata* checkStopCtx(lua_State* L) {
  return static_cast<StopCtxUserdata*>(luaL_checkudata(L, 1, kStopCtxMetatable));
}

int stopCtxGc(lua_State* L) {
  if (auto* u = static_cast<StopCtxUserdata*>(luaL_checkudata(L, 1, kStopCtxMetatable))) {
    u->~StopCtxUserdata();
  }
  return 0;
}

int stopCtxEval(lua_State* L) {
  auto* u = checkStopCtx(L);
  if (lua_gettop(L) < 2 || lua_type(L, 2) != LUA_TSTRING) {
    lua_pushnil(L);
    pushQString(L, QStringLiteral("ctx:eval(expr) requires a string expression."));
    return 2;
  }
  const QString expr = toQString(L, 2);
  ScopedWatchdogPause pause(u->vm);
  QString val, err;
  if (!u->vm || !u->vm->session || !u->vm->session->evalExpression(u->activeRank, expr, &val, &err)) {
    lua_pushnil(L);
    pushQString(L, err.isEmpty() ? QStringLiteral("Expression evaluation failed.") : err);
    return 2;
  }
  pushQString(L, val);
  return 1;
}

int stopCtxLocals(lua_State* L) {
  auto* u = checkStopCtx(L);
  ScopedWatchdogPause pause(u->vm);
  const QJsonArray locals = (u->vm && u->vm->session) ? u->vm->session->queryLocals(u->activeRank) : QJsonArray{};
  lua_newtable(L);
  for (const QJsonValue& item : locals) {
    const QJsonObject obj = item.toObject();
    const QString name = obj.value(QStringLiteral("name")).toString();
    const QString val = obj.value(QStringLiteral("value")).toString();
    if (!name.isEmpty()) {
      pushQString(L, name);
      pushQString(L, val);
      lua_settable(L, -3);
    }
  }
  return 1;
}

int stopCtxBacktrace(lua_State* L) {
  auto* u = checkStopCtx(L);
  const int maxDepth = (lua_gettop(L) >= 2 && lua_type(L, 2) == LUA_TNUMBER)
                           ? std::max(1, static_cast<int>(lua_tointeger(L, 2)))
                           : 64;
  ScopedWatchdogPause pause(u->vm);
  const auto frames = (u->vm && u->vm->session)
                          ? u->vm->session->queryBacktrace(u->activeRank, maxDepth)
                          : QVector<StackFrameEntry>{};
  lua_createtable(L, static_cast<int>(frames.size()), 0);
  int idx = 1;
  for (const auto& fr : frames) {
    lua_createtable(L, 0, 5);
    pushQString(L, fr.file);
    lua_setfield(L, -2, "file");
    lua_pushinteger(L, fr.line);
    lua_setfield(L, -2, "line");
    pushQString(L, fr.function);
    lua_setfield(L, -2, "function");
    pushQString(L, QStringLiteral("0x%1").arg(fr.address, 0, 16));
    lua_setfield(L, -2, "address");
    lua_pushinteger(L, fr.level);
    lua_setfield(L, -2, "level");
    lua_rawseti(L, -2, idx++);
  }
  return 1;
}

int stopCtxRegisters(lua_State* L) {
  auto* u = checkStopCtx(L);
  ScopedWatchdogPause pause(u->vm);
  const QJsonArray regs = (u->vm && u->vm->session) ? u->vm->session->queryRegisters(u->activeRank) : QJsonArray{};
  lua_newtable(L);
  for (const QJsonValue& item : regs) {
    const QJsonObject obj = item.toObject();
    const QString name = obj.value(QStringLiteral("name")).toString();
    const QString val = obj.value(QStringLiteral("value")).toString();
    if (!name.isEmpty()) {
      pushQString(L, name);
      pushQString(L, val);
      lua_settable(L, -3);
    }
  }
  return 1;
}

int stopCtxReadMem(lua_State* L) {
  auto* u = checkStopCtx(L);
  if (lua_gettop(L) < 3) {
    lua_pushnil(L);
    pushQString(L, QStringLiteral("ctx:read_mem(addr, len) requires address and length."));
    return 2;
  }
  uint64_t addr = 0;
  bool addrOk = false;
  if (lua_type(L, 2) == LUA_TNUMBER) {
    const double d = static_cast<double>(lua_tonumber(L, 2));
    if (std::isfinite(d) && d >= 0.0) {
      addr = static_cast<uint64_t>(d);
      addrOk = true;
    }
  } else if (lua_type(L, 2) == LUA_TSTRING) {
    addr = toQString(L, 2).trimmed().toULongLong(&addrOk, 0);
  }
  const int len = (lua_type(L, 3) == LUA_TNUMBER) ? static_cast<int>(lua_tointeger(L, 3)) : -1;
  if (!addrOk) {
    lua_pushnil(L);
    pushQString(L, QStringLiteral("Invalid memory address argument."));
    return 2;
  }

  ScopedWatchdogPause pause(u->vm);
  QByteArray bytes;
  QString err;
  if (!u->vm || !u->vm->session || !u->vm->session->readMemoryBytes(u->activeRank, addr, len, &bytes, &err)) {
    lua_pushnil(L);
    pushQString(L, err.isEmpty() ? QStringLiteral("Memory read failed.") : err);
    return 2;
  }
  lua_pushlstring(L, bytes.constData(), static_cast<size_t>(bytes.size()));
  return 1;
}

int stopCtxFocusRank(lua_State* L) {
  auto* u = checkStopCtx(L);
  if (lua_gettop(L) < 2 || lua_type(L, 2) != LUA_TNUMBER) {
    lua_pushboolean(L, 0);
    pushQString(L, QStringLiteral("ctx:focus_rank(rank) requires an integer rank."));
    return 2;
  }
  const int targetRank = static_cast<int>(lua_tointeger(L, 2));
  const int maxRanks = (u->vm && u->vm->session) ? u->vm->session->rankCount() : 1;
  if (targetRank < 0 || targetRank >= maxRanks) {
    lua_pushboolean(L, 0);
    pushQString(L, QStringLiteral("Rank %1 out of range (0..%2).").arg(targetRank).arg(maxRanks - 1));
    return 2;
  }
  u->activeRank = targetRank;
  lua_pushboolean(L, 1);
  return 1;
}

int stopCtxAction(lua_State* L) {
  auto* u = checkStopCtx(L);
  if (lua_gettop(L) < 2 || lua_type(L, 2) != LUA_TSTRING) {
    lua_pushboolean(L, 0);
    pushQString(L, QStringLiteral("ctx:action(...) expects 'continue', 'step', or 'stop'."));
    return 2;
  }
  BatchStopAction act = BatchStopAction::Continue;
  if (!parseActionString(toQString(L, 2), &act)) {
    lua_pushboolean(L, 0);
    pushQString(L, QStringLiteral("Unknown action '%1' (expected continue, step, or stop).").arg(toQString(L, 2)));
    return 2;
  }
  u->chosenAction = act;
  u->actionExplicit = true;
  lua_pushboolean(L, 1);
  return 1;
}

int stopCtxIndex(lua_State* L) {
  auto* u = checkStopCtx(L);
  const QString key = toQString(L, 2);
  if (key == QLatin1String("rank")) { lua_pushinteger(L, u->activeRank); return 1; }
  if (key == QLatin1String("file")) { pushQString(L, u->file); return 1; }
  if (key == QLatin1String("line")) { lua_pushinteger(L, u->line); return 1; }
  if (key == QLatin1String("function")) { pushQString(L, u->function); return 1; }
  if (key == QLatin1String("reason")) { pushQString(L, u->reason); return 1; }
  if (key == QLatin1String("frame")) { lua_pushinteger(L, u->frame); return 1; }
  if (key == QLatin1String("eval")) { lua_pushcfunction(L, &stopCtxEval); return 1; }
  if (key == QLatin1String("locals")) { lua_pushcfunction(L, &stopCtxLocals); return 1; }
  if (key == QLatin1String("backtrace")) { lua_pushcfunction(L, &stopCtxBacktrace); return 1; }
  if (key == QLatin1String("registers")) { lua_pushcfunction(L, &stopCtxRegisters); return 1; }
  if (key == QLatin1String("read_mem")) { lua_pushcfunction(L, &stopCtxReadMem); return 1; }
  if (key == QLatin1String("focus_rank")) { lua_pushcfunction(L, &stopCtxFocusRank); return 1; }
  if (key == QLatin1String("action")) { lua_pushcfunction(L, &stopCtxAction); return 1; }
  lua_pushnil(L);
  return 1;
}

int luaBatchPrint(lua_State* L) {
  if (auto* vm = getVm(L)) vm->emitStdout(formatLuaArgsLine(L));
  return 0;
}

int luaBatchEprint(lua_State* L) {
  if (auto* vm = getVm(L)) vm->emitStderr(formatLuaArgsLine(L));
  return 0;
}

int luaBatchWriteFileImpl(lua_State* L, bool append) {
  if (lua_gettop(L) < 2 || lua_type(L, 1) != LUA_TSTRING || lua_type(L, 2) != LUA_TSTRING) {
    lua_pushboolean(L, 0);
    pushQString(L, QStringLiteral("Expected (path, content) string arguments."));
    return 2;
  }
  const QString path = toQString(L, 1);
  size_t len = 0;
  const char* raw = lua_tolstring(L, 2, &len);
  const QByteArray data(raw ? raw : "", static_cast<qsizetype>(len));

  const QFileInfo fi(path);
  if (!fi.absolutePath().isEmpty() && !QDir().mkpath(fi.absolutePath())) {
    lua_pushboolean(L, 0);
    pushQString(L, QStringLiteral("Failed to create parent directory for '%1'.").arg(path));
    return 2;
  }

  if (append) {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Append) || f.write(data) != data.size()) {
      lua_pushboolean(L, 0);
      pushQString(L, f.errorString());
      return 2;
    }
    f.close();
  } else {
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
        f.write(data) != data.size() || !f.commit()) {
      lua_pushboolean(L, 0);
      pushQString(L, f.errorString());
      return 2;
    }
  }
  lua_pushboolean(L, 1);
  return 1;
}

int luaBatchWriteFile(lua_State* L) { return luaBatchWriteFileImpl(L, false); }
int luaBatchAppendFile(lua_State* L) { return luaBatchWriteFileImpl(L, true); }

int luaBatchWriteJson(lua_State* L) {
  if (lua_gettop(L) < 2 || lua_type(L, 1) != LUA_TSTRING) {
    lua_pushboolean(L, 0);
    pushQString(L, QStringLiteral("batch.write_json(path, value) requires a file path and value."));
    return 2;
  }
  const QString path = toQString(L, 1);
  QJsonValue jval;
  QString convErr;
  if (!luaToJsonValue(L, 2, 0, &jval, &convErr)) {
    lua_pushboolean(L, 0);
    pushQString(L, convErr);
    return 2;
  }

  QByteArray jsonBytes;
  if (jval.isObject()) {
    jsonBytes = QJsonDocument(jval.toObject()).toJson(QJsonDocument::Indented);
  } else if (jval.isArray()) {
    jsonBytes = QJsonDocument(jval.toArray()).toJson(QJsonDocument::Indented);
  } else {
    QJsonArray wrap{jval};
    const QByteArray arrBytes = QJsonDocument(wrap).toJson(QJsonDocument::Compact);
    jsonBytes = arrBytes.mid(1, std::max<qsizetype>(0, arrBytes.size() - 2)) + '\n';
  }

  const QFileInfo fi(path);
  if (!fi.absolutePath().isEmpty() && !QDir().mkpath(fi.absolutePath())) {
    lua_pushboolean(L, 0);
    pushQString(L, QStringLiteral("Failed to create parent directory for '%1'.").arg(path));
    return 2;
  }
  QSaveFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
      f.write(jsonBytes) != jsonBytes.size() || !f.commit()) {
    lua_pushboolean(L, 0);
    pushQString(L, f.errorString());
    return 2;
  }
  lua_pushboolean(L, 1);
  return 1;
}

int luaBatchExportReport(lua_State* L) {
  auto* vm = getVm(L);
  if (!vm || !vm->session || lua_gettop(L) < 1 || lua_type(L, 1) != LUA_TSTRING) {
    lua_pushboolean(L, 0);
    pushQString(L, QStringLiteral("batch.export_report(path [, format]) requires an output path."));
    return 2;
  }
  const QString path = toQString(L, 1);
  const QString fmt = (lua_gettop(L) >= 2 && lua_type(L, 2) == LUA_TSTRING)
                          ? toQString(L, 2)
                          : QStringLiteral("json");
  QString err;
  if (!vm->session->exportReport(path, fmt, &err)) {
    lua_pushboolean(L, 0);
    pushQString(L, err);
    return 2;
  }
  lua_pushboolean(L, 1);
  return 1;
}

}  // namespace

void registerStopCtxMetatable(lua_State* L) {
  luaL_newmetatable(L, kStopCtxMetatable);
  lua_pushcfunction(L, &stopCtxIndex);
  lua_setfield(L, -2, "__index");
  lua_pushcfunction(L, &stopCtxGc);
  lua_setfield(L, -2, "__gc");
  lua_pop(L, 1);
}

void registerBatchIoFunctions(lua_State* L) {
  // Expects global `batch` table on top of stack.
  lua_pushcfunction(L, &luaBatchPrint);
  lua_setfield(L, -2, "print");
  lua_pushcfunction(L, &luaBatchEprint);
  lua_setfield(L, -2, "eprint");
  lua_pushcfunction(L, &luaBatchWriteFile);
  lua_setfield(L, -2, "write_file");
  lua_pushcfunction(L, &luaBatchAppendFile);
  lua_setfield(L, -2, "append_file");
  lua_pushcfunction(L, &luaBatchWriteJson);
  lua_setfield(L, -2, "write_json");
  lua_pushcfunction(L, &luaBatchExportReport);
  lua_setfield(L, -2, "export_report");

  // Also route Lua print(...) through flushed stdout.
  lua_pushcfunction(L, &luaBatchPrint);
  lua_setglobal(L, "print");
}

#endif  // GRIDLOCK_HAS_LUA

}  // namespace gridlock::cli::detail
