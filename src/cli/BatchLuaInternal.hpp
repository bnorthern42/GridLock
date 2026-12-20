/// @file BatchLuaInternal.hpp
/// @brief Shared internal Lua VM context and helper declarations for `BatchLuaRunner`.

#pragma once

#include "BatchLuaRunner.hpp"
#include "BatchLuaSession.hpp"

#include <QByteArray>
#include <QElapsedTimer>
#include <QString>

#include <cstdio>
#include <cstdint>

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

namespace gridlock::cli::detail {

#if defined(GRIDLOCK_HAS_LUA) && GRIDLOCK_HAS_LUA

inline constexpr const char* kBatchCtxKey = "_gridlock_batch_lua_vm_ctx";
inline constexpr const char* kBatchTracebackKey = "_gridlock_batch_lua_traceback";
inline constexpr const char* kStopCtxMetatable = "GridLock.BatchStopCtx";
inline constexpr const char* kExitSentinel = "__GRIDLOCK_BATCH_EXIT_SENTINEL__";
inline constexpr int kWatchdogStep = 4096;

struct BatchVmContext {
  BatchLuaSession* session = nullptr;
  BatchLuaOptions options;
  BatchLuaResult* result = nullptr;
  QElapsedTimer turnTimer;
  int64_t turnInstructions = 0;
  bool watchdogPaused = false;
  bool exitedExplicitly = false;
  int explicitExitCode = 0;
  bool callbackErrored = false;
  QString callbackErrorMsg;

  void resetTurnWatchdog() {
    turnInstructions = 0;
    turnTimer.restart();
  }

  void emitStdout(const QString& text) {
    if (result) result->stdoutText.append(text);
    if (options.stdoutSink) {
      options.stdoutSink(text);
    } else {
      const QByteArray utf8 = text.toUtf8();
      std::fwrite(utf8.constData(), 1, static_cast<size_t>(utf8.size()), stdout);
      std::fflush(stdout);
    }
  }

  void emitStderr(const QString& text) {
    if (result) result->stderrText.append(text);
    if (options.stderrSink) {
      options.stderrSink(text);
    } else {
      const QByteArray utf8 = text.toUtf8();
      std::fwrite(utf8.constData(), 1, static_cast<size_t>(utf8.size()), stderr);
      std::fflush(stderr);
    }
  }
};

struct StopCtxUserdata {
  BatchVmContext* vm = nullptr;
  int activeRank = 0;
  int frame = 0;
  int line = 0;
  QString file;
  QString function;
  QString reason;
  BatchStopAction chosenAction = BatchStopAction::Continue;
  bool actionExplicit = false;
};

struct ScopedWatchdogPause {
  BatchVmContext* vm = nullptr;
  bool prevPaused = false;
  explicit ScopedWatchdogPause(BatchVmContext* ctx) : vm(ctx) {
    if (vm) {
      prevPaused = vm->watchdogPaused;
      vm->watchdogPaused = true;
    }
  }
  ~ScopedWatchdogPause() {
    if (vm) {
      vm->watchdogPaused = prevPaused;
      if (!prevPaused) vm->resetTurnWatchdog();
    }
  }
};

BatchVmContext* getVm(lua_State* L);
QString toQString(lua_State* L, int idx);
void pushQString(lua_State* L, const QString& s);
bool parseActionString(const QString& raw, BatchStopAction* out);

void registerStopCtxMetatable(lua_State* L);
void registerBatchIoFunctions(lua_State* L);

#endif  // GRIDLOCK_HAS_LUA

}  // namespace gridlock::cli::detail
