/// @file BatchLuaRunner.cpp
/// @brief Sandboxed, watchdog-guarded Lua VM lifecycle and `batch.*` execution control bindings.

#include "BatchLuaInternal.hpp"

#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QScopeGuard>

#include <algorithm>
#include <cstdio>
#include <string_view>

namespace gridlock::cli {

#if defined(GRIDLOCK_HAS_LUA) && GRIDLOCK_HAS_LUA

namespace detail {

BatchVmContext* getVm(lua_State* L) {
  lua_getfield(L, LUA_REGISTRYINDEX, kBatchCtxKey);
  auto* ctx = static_cast<BatchVmContext*>(lua_touserdata(L, -1));
  lua_pop(L, 1);
  return ctx;
}

QString toQString(lua_State* L, int idx) {
  size_t len = 0;
  const char* s = lua_tolstring(L, idx, &len);
  return s ? QString::fromUtf8(s, static_cast<qsizetype>(len)) : QString();
}

void pushQString(lua_State* L, const QString& s) {
  const QByteArray utf8 = s.toUtf8();
  lua_pushlstring(L, utf8.constData(), static_cast<size_t>(utf8.size()));
}

bool parseActionString(const QString& raw, BatchStopAction* out) {
  const QString s = raw.trimmed().toLower();
  if (s == QLatin1String("continue") || s == QLatin1String("cont")) {
    *out = BatchStopAction::Continue;
    return true;
  }
  if (s == QLatin1String("step") || s == QLatin1String("next")) {
    *out = BatchStopAction::Step;
    return true;
  }
  if (s == QLatin1String("stop") || s == QLatin1String("halt") || s == QLatin1String("pause")) {
    *out = BatchStopAction::Stop;
    return true;
  }
  return false;
}

}  // namespace detail

namespace {

using namespace detail;

void batchWatchdogHook(lua_State* L, lua_Debug* /*ar*/) {
  auto* vm = getVm(L);
  if (!vm || vm->watchdogPaused) return;
  if (vm->session && vm->session->isCancelled()) {
    lua_sethook(L, &batchWatchdogHook, LUA_MASKCOUNT, 1);
    luaL_error(L, "batch script cancelled");
  }
  vm->turnInstructions += kWatchdogStep;
  if (vm->turnInstructions >= vm->options.maxInstructionsPerTurn ||
      vm->turnTimer.elapsed() >= vm->options.watchdogTimeoutMs) {
    if (vm->result) vm->result->timedOut = true;
    // Re-arm at instruction count 1 so nested pcall() cannot trap and keep spinning.
    lua_sethook(L, &batchWatchdogHook, LUA_MASKCOUNT, 1);
    luaL_error(L, "batch script watchdog limit exceeded (%lld ms / %lld instructions)",
               static_cast<long long>(vm->turnTimer.elapsed()),
               static_cast<long long>(vm->turnInstructions));
  }
}

void openBatchSafeLib(lua_State* L, const char* name, lua_CFunction fn) {
#if LUA_VERSION_NUM >= 502
  luaL_requiref(L, name, fn, 1);
  lua_pop(L, 1);
#else
  lua_pushcfunction(L, fn);
  lua_pushstring(L, name);
  lua_call(L, 1, 0);
#endif
}

void openRestrictedBatchStdlib(lua_State* L) {
#if LUA_VERSION_NUM >= 502
  openBatchSafeLib(L, "_G", &luaopen_base);
#else
  openBatchSafeLib(L, "", &luaopen_base);
#endif
  openBatchSafeLib(L, LUA_TABLIBNAME, &luaopen_table);
  openBatchSafeLib(L, LUA_STRLIBNAME, &luaopen_string);
  openBatchSafeLib(L, LUA_MATHLIBNAME, &luaopen_math);
#if defined(LUA_UTF8LIBNAME)
  openBatchSafeLib(L, LUA_UTF8LIBNAME, &luaopen_utf8);
#endif
#if defined(LUAJIT_VERSION) && defined(LUA_BITLIBNAME)
  openBatchSafeLib(L, LUA_BITLIBNAME, &luaopen_bit);
#elif LUA_VERSION_NUM == 502 && defined(LUA_BITLIBNAME)
  openBatchSafeLib(L, LUA_BITLIBNAME, &luaopen_bit32);
#endif

  // Strip unsafe code-loading, GC, environment, and privileged stdlib globals.
  for (const char* blocked : {"dofile", "loadfile", "load", "loadstring", "collectgarbage",
                              "getfenv", "setfenv", "module", "newproxy", "require",
                              "os", "io", "package", "debug", "jit", "ffi"}) {
    lua_pushnil(L);
    lua_setglobal(L, blocked);
  }

  // Strip string.dump and seal the string metatable against tampering.
  lua_getglobal(L, "string");
  if (lua_istable(L, -1)) {
    lua_pushnil(L);
    lua_setfield(L, -2, "dump");
  }
  lua_pop(L, 1);
  lua_pushliteral(L, "");
  if (lua_getmetatable(L, -1)) {
    lua_pushboolean(L, 0);
    lua_setfield(L, -2, "__metatable");
    lua_pop(L, 1);
  }
  lua_pop(L, 1);
}

int batchErrorHandler(lua_State* L) {
  const char* msg = lua_tostring(L, 1);
  if (msg && std::string_view(msg).find(kExitSentinel) != std::string_view::npos) {
    lua_pushvalue(L, 1);
    return 1;
  }
  if (!msg) {
    if (luaL_callmeta(L, 1, "__tostring") && lua_type(L, -1) == LUA_TSTRING) return 1;
    msg = "(non-string Lua error object)";
  }
  luaL_traceback(L, L, msg, 1);
  return 1;
}

QStringList readStringArrayField(lua_State* L, int tblIdx, const char* field) {
  QStringList out;
  lua_getfield(L, tblIdx, field);
  if (lua_type(L, -1) == LUA_TSTRING) {
    out = QProcess::splitCommand(toQString(L, -1));
  } else if (lua_type(L, -1) == LUA_TTABLE) {
    int idx = 1;
    while (true) {
      lua_rawgeti(L, -1, idx);
      if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        break;
      }
      if (lua_type(L, -1) == LUA_TSTRING || lua_type(L, -1) == LUA_TNUMBER) {
        out.append(toQString(L, -1));
      }
      lua_pop(L, 1);
      ++idx;
    }
  }
  lua_pop(L, 1);
  return out;
}

QHash<QString, QString> readEnvTableField(lua_State* L, int tblIdx, const char* field) {
  QHash<QString, QString> env;
  lua_getfield(L, tblIdx, field);
  if (lua_type(L, -1) == LUA_TTABLE) {
    const int envIdx = lua_gettop(L);
    lua_pushnil(L);
    while (lua_next(L, envIdx) != 0) {
      if (lua_type(L, -2) == LUA_TSTRING &&
          (lua_type(L, -1) == LUA_TSTRING || lua_type(L, -1) == LUA_TNUMBER)) {
        env.insert(toQString(L, -2), toQString(L, -1));
      }
      lua_pop(L, 1);
    }
  }
  lua_pop(L, 1);
  return env;
}

void pushRunStatusTable(lua_State* L, const BatchRunStatus& st) {
  lua_createtable(L, 0, 8);
  lua_pushboolean(L, st.ok ? 1 : 0);
  lua_setfield(L, -2, "ok");
  lua_pushboolean(L, st.exited ? 1 : 0);
  lua_setfield(L, -2, "exited");
  lua_pushboolean(L, st.timedOut ? 1 : 0);
  lua_setfield(L, -2, "timed_out");
  lua_pushboolean(L, st.stoppedByScript ? 1 : 0);
  lua_setfield(L, -2, "stopped");
  lua_pushinteger(L, st.targetExitCode);
  lua_setfield(L, -2, "exit_code");
  pushQString(L, st.stdoutText);
  lua_setfield(L, -2, "stdout");
  pushQString(L, st.stderrText);
  lua_setfield(L, -2, "stderr");
  if (!st.errorMessage.isEmpty()) {
    pushQString(L, st.errorMessage);
    lua_setfield(L, -2, "error");
  }
}

int luaBatchBuild(lua_State* L) {
  auto* vm = getVm(L);
  QString dir, command, profile;
  QStringList args;
  QHash<QString, QString> env;
  int timeoutMs = 60000;

  if (lua_gettop(L) >= 1 && lua_type(L, 1) == LUA_TTABLE) {
    lua_getfield(L, 1, "dir");
    if (lua_type(L, -1) == LUA_TSTRING) dir = toQString(L, -1);
    lua_pop(L, 1);
    lua_getfield(L, 1, "command");
    if (lua_type(L, -1) == LUA_TSTRING) command = toQString(L, -1);
    lua_pop(L, 1);
    lua_getfield(L, 1, "profile");
    if (lua_type(L, -1) == LUA_TSTRING) profile = toQString(L, -1);
    lua_pop(L, 1);
    lua_getfield(L, 1, "timeout_ms");
    if (lua_type(L, -1) == LUA_TNUMBER) timeoutMs = static_cast<int>(lua_tointeger(L, -1));
    lua_pop(L, 1);
    args = readStringArrayField(L, 1, "args");
    env = readEnvTableField(L, 1, "env");
  } else if (lua_gettop(L) >= 1 && lua_type(L, 1) == LUA_TSTRING) {
    command = toQString(L, 1);
  }

  BatchBuildResult res;
  {
    ScopedWatchdogPause pause(vm);
    if (vm && vm->session) {
      res = vm->session->runBuild(dir, command, profile, args, env, timeoutMs);
    }
  }

  lua_createtable(L, 0, 5);
  lua_pushboolean(L, res.ok ? 1 : 0);
  lua_setfield(L, -2, "ok");
  lua_pushinteger(L, res.exitCode);
  lua_setfield(L, -2, "exit_code");
  pushQString(L, res.stdoutText);
  lua_setfield(L, -2, "stdout");
  pushQString(L, res.stderrText);
  lua_setfield(L, -2, "stderr");
  if (!res.errorMessage.isEmpty()) {
    pushQString(L, res.errorMessage);
    lua_setfield(L, -2, "error");
  }
  return 1;
}

int luaBatchLaunch(lua_State* L) {
  auto* vm = getVm(L);
  if (!vm || !vm->session || lua_gettop(L) < 1 || lua_type(L, 1) != LUA_TTABLE) {
    lua_createtable(L, 0, 2);
    lua_pushboolean(L, 0);
    lua_setfield(L, -2, "ok");
    pushQString(L, QStringLiteral("batch.launch(opts) expects a table with 'program'."));
    lua_setfield(L, -2, "error");
    return 1;
  }

  BatchLaunchSpec spec;
  spec.timeoutMs = vm->options.defaultTimeoutMs;
  lua_getfield(L, 1, "program");
  if (lua_type(L, -1) == LUA_TSTRING) spec.program = toQString(L, -1);
  lua_pop(L, 1);
  lua_getfield(L, 1, "cwd");
  if (lua_type(L, -1) == LUA_TSTRING) spec.workingDir = toQString(L, -1);
  lua_pop(L, 1);
  lua_getfield(L, 1, "ranks");
  if (lua_type(L, -1) == LUA_TNUMBER) spec.ranks = static_cast<int>(lua_tointeger(L, -1));
  lua_pop(L, 1);
  lua_getfield(L, 1, "timeout_ms");
  if (lua_type(L, -1) == LUA_TNUMBER) spec.timeoutMs = static_cast<int>(lua_tointeger(L, -1));
  lua_pop(L, 1);
  lua_getfield(L, 1, "trap_fpe");
  if (lua_type(L, -1) == LUA_TBOOLEAN) spec.trapFpe = (lua_toboolean(L, -1) != 0);
  lua_pop(L, 1);
  spec.args = readStringArrayField(L, 1, "args");
  spec.envVars = readEnvTableField(L, 1, "env");

  QString err;
  const bool ok = vm->session->configureLaunch(spec, &err);
  lua_createtable(L, 0, 2);
  lua_pushboolean(L, ok ? 1 : 0);
  lua_setfield(L, -2, "ok");
  if (!ok) {
    pushQString(L, err);
    lua_setfield(L, -2, "error");
  }
  return 1;
}

int luaBatchOnBreak(lua_State* L) {
  auto* vm = getVm(L);
  if (!vm || !vm->session || lua_gettop(L) < 2 ||
      lua_type(L, 1) != LUA_TSTRING || !lua_isfunction(L, 2)) {
    return luaL_error(L, "batch.on_break(location, callback [, opts]) expects a string location and function callback");
  }

  BatchBreakpointRule rule;
  rule.location = toQString(L, 1);
  if (lua_gettop(L) >= 3 && lua_type(L, 3) == LUA_TTABLE) {
    lua_getfield(L, 3, "condition");
    if (lua_type(L, -1) == LUA_TSTRING) rule.condition = toQString(L, -1);
    lua_pop(L, 1);
    lua_getfield(L, 3, "once");
    if (lua_type(L, -1) == LUA_TBOOLEAN) rule.once = (lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);
    lua_getfield(L, 3, "rank");
    if (lua_type(L, -1) == LUA_TNUMBER) {
      rule.rankFilter.insert(static_cast<int>(lua_tointeger(L, -1)));
    } else if (lua_type(L, -1) == LUA_TTABLE) {
      int idx = 1;
      while (true) {
        lua_rawgeti(L, -1, idx++);
        if (lua_isnil(L, -1)) {
          lua_pop(L, 1);
          break;
        }
        if (lua_type(L, -1) == LUA_TNUMBER) {
          rule.rankFilter.insert(static_cast<int>(lua_tointeger(L, -1)));
        }
        lua_pop(L, 1);
      }
    }
    lua_pop(L, 1);
  }

  lua_pushvalue(L, 2);
  rule.luaCallbackRef = luaL_ref(L, LUA_REGISTRYINDEX);
  const int id = vm->session->addBreakpointRule(std::move(rule));
  lua_pushinteger(L, id);
  return 1;
}

int runBatchLoopHelper(lua_State* L, bool resumeExisting) {
  auto* vm = getVm(L);
  if (!vm || !vm->session) {
    return luaL_error(L, "batch session unavailable");
  }

  BatchRunStatus status;
  {
    ScopedWatchdogPause pause(vm);
    status = vm->session->runOrContinue(
        resumeExisting,
        [L, vm](const BatchStopEvent& ev, const QVector<int>& matchedIndices, bool* outAbort) -> BatchStopAction {
          BatchStopAction chosen = BatchStopAction::Continue;
          for (const int ruleIdx : matchedIndices) {
            const auto& rules = vm->session->breakpointRules();
            if (ruleIdx < 0 || ruleIdx >= rules.size()) continue;
            const int cbRef = rules[ruleIdx].luaCallbackRef;
            if (cbRef == LUA_NOREF || cbRef < 0) continue;

            vm->watchdogPaused = false;
            vm->resetTurnWatchdog();

            lua_pushcfunction(L, &batchErrorHandler);
            const int errFuncIdx = lua_gettop(L);
            lua_rawgeti(L, LUA_REGISTRYINDEX, cbRef);

            void* mem = lua_newuserdata(L, sizeof(StopCtxUserdata));
            auto* ctxUd = new (mem) StopCtxUserdata();
            ctxUd->vm = vm;
            ctxUd->activeRank = ev.rank;
            ctxUd->frame = 0;
            ctxUd->line = ev.line;
            ctxUd->file = ev.file;
            ctxUd->function = ev.function;
            ctxUd->reason = ev.reason;
            luaL_getmetatable(L, kStopCtxMetatable);
            lua_setmetatable(L, -2);

            const int callRc = lua_pcall(L, 1, 1, errFuncIdx);
            vm->watchdogPaused = true;

            if (callRc != 0) {
              const QString errMsg = toQString(L, -1);
              lua_pop(L, 2);
              if (vm->exitedExplicitly || errMsg.contains(QLatin1String(kExitSentinel))) {
                if (outAbort) *outAbort = true;
                return BatchStopAction::Stop;
              }
              vm->callbackErrored = true;
              vm->callbackErrorMsg = errMsg;
              if (outAbort) *outAbort = true;
              return BatchStopAction::Stop;
            }

            if (lua_type(L, -1) == LUA_TSTRING) {
              BatchStopAction retAct = BatchStopAction::Continue;
              if (parseActionString(toQString(L, -1), &retAct)) chosen = retAct;
            } else if (ctxUd->actionExplicit) {
              chosen = ctxUd->chosenAction;
            }
            lua_pop(L, 2);
            if (chosen == BatchStopAction::Stop) break;
          }
          return chosen;
        });
  }

  if (vm->exitedExplicitly) return luaL_error(L, "%s", kExitSentinel);
  if (vm->callbackErrored) {
    const QByteArray msgUtf8 = vm->callbackErrorMsg.toUtf8();
    return luaL_error(L, "%s", msgUtf8.constData());
  }

  pushRunStatusTable(L, status);
  return 1;
}

int luaBatchRun(lua_State* L) { return runBatchLoopHelper(L, false); }
int luaBatchContinue(lua_State* L) { return runBatchLoopHelper(L, true); }

int luaBatchStop(lua_State* L) {
  auto* vm = getVm(L);
  if (vm && vm->session) vm->session->stopSession();
  lua_pushboolean(L, 1);
  return 1;
}

int luaBatchExit(lua_State* L) {
  auto* vm = getVm(L);
  const int code = (lua_gettop(L) >= 1 && lua_type(L, 1) == LUA_TNUMBER)
                       ? static_cast<int>(lua_tointeger(L, 1))
                       : 0;
  if (vm) {
    vm->exitedExplicitly = true;
    vm->explicitExitCode = code;
    if (vm->session) vm->session->stopSession();
  }
  return luaL_error(L, "%s", kExitSentinel);
}

void registerBatchApi(lua_State* L) {
  registerStopCtxMetatable(L);
  lua_newtable(L);
  lua_pushcfunction(L, &luaBatchBuild);
  lua_setfield(L, -2, "build");
  lua_pushcfunction(L, &luaBatchLaunch);
  lua_setfield(L, -2, "launch");
  lua_pushcfunction(L, &luaBatchRun);
  lua_setfield(L, -2, "run");
  lua_pushcfunction(L, &luaBatchContinue);
  lua_setfield(L, -2, "continue");
  lua_pushcfunction(L, &luaBatchStop);
  lua_setfield(L, -2, "stop");
  lua_pushcfunction(L, &luaBatchExit);
  lua_setfield(L, -2, "exit");
  lua_pushcfunction(L, &luaBatchOnBreak);
  lua_setfield(L, -2, "on_break");
  registerBatchIoFunctions(L);
  lua_setglobal(L, "batch");
}

}  // namespace

#endif  // GRIDLOCK_HAS_LUA

BatchLuaRunner::BatchLuaRunner(QObject* parent) : QObject(parent) {}

BatchLuaRunner::~BatchLuaRunner() { requestCancel(); }

void BatchLuaRunner::requestCancel() {
  m_cancelRequested = true;
  if (m_activeSession) m_activeSession->requestCancel();
}

BatchLuaResult BatchLuaRunner::run(const BatchLuaOptions& options) {
  BatchLuaResult result;
  m_cancelRequested = false;

  auto emitErr = [&](const QString& line) {
    const QString full = line.endsWith(QLatin1Char('\n')) ? line : (line + QLatin1Char('\n'));
    result.stderrText.append(full);
    if (options.stderrSink) {
      options.stderrSink(full);
    } else {
      const QByteArray utf8 = full.toUtf8();
      std::fwrite(utf8.constData(), 1, static_cast<size_t>(utf8.size()), stderr);
      std::fflush(stderr);
    }
  };

  const QString rawPath = options.scriptPath.trimmed();
  const QFileInfo scriptInfo(rawPath);
  if (rawPath.isEmpty() || !scriptInfo.exists() || !scriptInfo.isFile() || !scriptInfo.isReadable()) {
    result.ok = false;
    result.exitCode = 1;
    result.errorMessage = QStringLiteral("Batch script does not exist or is not readable: %1").arg(rawPath);
    emitErr(QStringLiteral("gridlock: ") + result.errorMessage);
    return result;
  }

#if defined(GRIDLOCK_HAS_LUA) && GRIDLOCK_HAS_LUA
  BatchLuaSession session;
  m_activeSession = &session;
  auto sessionCleanup = qScopeGuard([&]() {
    session.stopSession();
    m_activeSession = nullptr;
  });

  lua_State* L = luaL_newstate();
  if (!L) {
    result.ok = false;
    result.exitCode = 1;
    result.errorMessage = QStringLiteral("Failed to allocate Lua VM for batch script.");
    emitErr(QStringLiteral("gridlock: ") + result.errorMessage);
    return result;
  }
  auto luaCleanup = qScopeGuard([L]() { lua_close(L); });

  openRestrictedBatchStdlib(L);
#ifdef LUAJIT_VERSION
  // Keep interpreter active so LUA_MASKCOUNT watchdog deterministically interrupts tight loops.
  luaJIT_setmode(L, 0, LUAJIT_MODE_ENGINE | LUAJIT_MODE_OFF);
#endif

  detail::BatchVmContext vm;
  vm.session = &session;
  vm.options = options;
  vm.options.watchdogTimeoutMs = std::clamp(options.watchdogTimeoutMs, 50, 300000);
  vm.options.maxInstructionsPerTurn = std::max(detail::kWatchdogStep, options.maxInstructionsPerTurn);
  vm.result = &result;
  vm.resetTurnWatchdog();

  lua_pushlightuserdata(L, &vm);
  lua_setfield(L, LUA_REGISTRYINDEX, detail::kBatchCtxKey);

  lua_createtable(L, static_cast<int>(options.scriptArgs.size()), 1);
  detail::pushQString(L, scriptInfo.absoluteFilePath());
  lua_rawseti(L, -2, 0);
  for (int i = 0; i < options.scriptArgs.size(); ++i) {
    detail::pushQString(L, options.scriptArgs[i]);
    lua_rawseti(L, -2, i + 1);
  }
  lua_setglobal(L, "arg");

  registerBatchApi(L);

  QFile scriptFile(scriptInfo.absoluteFilePath());
  constexpr qint64 kMaxBatchScriptBytes = 8LL * 1024 * 1024;
  if (!scriptFile.open(QIODevice::ReadOnly)) {
    result.ok = false;
    result.exitCode = 1;
    result.errorMessage = QStringLiteral("Failed to open batch script: %1").arg(scriptInfo.absoluteFilePath());
    emitErr(QStringLiteral("gridlock: ") + result.errorMessage);
    result.report = session.report();
    return result;
  }
  if (scriptFile.size() > kMaxBatchScriptBytes) {
    result.ok = false;
    result.exitCode = 1;
    result.errorMessage = QStringLiteral("Batch script exceeds 8 MiB size limit: %1").arg(scriptInfo.absoluteFilePath());
    emitErr(QStringLiteral("gridlock: ") + result.errorMessage);
    result.report = session.report();
    return result;
  }
  const QByteArray scriptBytes = scriptFile.readAll();
  scriptFile.close();
  if (!scriptBytes.isEmpty() && static_cast<unsigned char>(scriptBytes.at(0)) == 0x1Bu) {
    result.ok = false;
    result.exitCode = 1;
    result.errorMessage = QStringLiteral("Refusing binary Lua bytecode chunk in batch script: %1")
                              .arg(scriptInfo.absoluteFilePath());
    emitErr(QStringLiteral("gridlock: ") + result.errorMessage);
    result.report = session.report();
    return result;
  }

  const QByteArray chunkName = QByteArrayLiteral("@") + scriptInfo.absoluteFilePath().toUtf8();
  const int loadRc = luaL_loadbuffer(L, scriptBytes.constData(), static_cast<size_t>(scriptBytes.size()),
                                     chunkName.constData());
  if (loadRc != 0) {
    result.ok = false;
    result.exitCode = 1;
    result.errorMessage = detail::toQString(L, -1);
    if (result.errorMessage.isEmpty()) result.errorMessage = QStringLiteral("Lua syntax error.");
    emitErr(QStringLiteral("gridlock: batch script load error:\n") + result.errorMessage);
    result.report = session.report();
    return result;
  }

  lua_pushcfunction(L, &batchErrorHandler);
  lua_insert(L, -2);
  const int errFuncIdx = lua_gettop(L) - 1;

  lua_sethook(L, &batchWatchdogHook, LUA_MASKCOUNT, detail::kWatchdogStep);
  const int callRc = lua_pcall(L, 0, 0, errFuncIdx);
  lua_sethook(L, nullptr, 0, 0);

  session.stopSession();
  result.report = session.report();

  if (vm.exitedExplicitly) {
    result.exitedExplicitly = true;
    result.exitCode = vm.explicitExitCode;
    result.ok = (vm.explicitExitCode == 0);
    return result;
  }

  if (callRc != 0) {
    result.ok = false;
    result.exitCode = 1;
    result.errorMessage = detail::toQString(L, -1);
    if (result.errorMessage.isEmpty()) result.errorMessage = QStringLiteral("Lua runtime error.");
    emitErr(QStringLiteral("gridlock: batch script error:\n") + result.errorMessage);
    return result;
  }

  result.ok = true;
  result.exitCode = 0;
  return result;
#else
  result.ok = false;
  result.exitCode = 1;
  result.errorMessage = QStringLiteral("Lua scripting support is disabled in this build of GridLock (GRIDLOCK_HAS_LUA=0).");
  emitErr(QStringLiteral("gridlock: ") + result.errorMessage);
  return result;
#endif
}

}  // namespace gridlock::cli
