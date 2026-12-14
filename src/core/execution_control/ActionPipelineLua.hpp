/// @file ActionPipelineLua.hpp
/// @brief Hit-time variable/expression argument evaluation, type coercion, and sandboxed Lua execution for `EventActionKind::ExecuteLua`.

#pragma once

#include "EventPointTypes.hpp"

#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <functional>

class IBackendCoordinator;

namespace gridlock::core::execution {

/// @brief Coerced value category for an evaluated `ExecuteLua` argument.
enum class LuaEvaluatedKind : uint8_t {
  Nil = 0,
  Boolean = 1,
  Integer = 2,
  Double = 3,
  String = 4,
  Error = 5,
};

/// @brief Single hit-time evaluated argument ready for injection into Lua `ctx.args`, `args`, `arg`, and `...`.
struct LuaEvaluatedArg {
  /// @brief Optional argument name (`args.<name>`); empty for positional arguments.
  QString name;
  /// @brief Original expression or literal string from `LuaArgSpec`.
  QString expression;
  /// @brief Coerced Lua value kind.
  LuaEvaluatedKind kind = LuaEvaluatedKind::Nil;
  /// @brief Boolean payload when `kind == LuaEvaluatedKind::Boolean`.
  bool boolVal = false;
  /// @brief Signed 64-bit integer payload when `kind == LuaEvaluatedKind::Integer`.
  int64_t intVal = 0;
  /// @brief IEEE-754 double payload when `kind == LuaEvaluatedKind::Double`.
  double doubleVal = 0.0;
  /// @brief String payload (for `String` or error message for `Error`).
  QString strVal;
};

/// @brief Hit metadata injected into the global `ctx` table when running an `ExecuteLua` action.
struct LuaActionContext {
  uint64_t eventId = 0;
  QString displayCode;
  QString target;
  int rank = 0;
  int threadId = 1;
  QString file;
  int line = 0;
  QString function;
  uint64_t hitCount = 0;
  int64_t timestampNs = 0;
};

/// @brief Returns true when `expr` appears to mutate target state (assignments, increments, or GDB `set`/`call` commands).
[[nodiscard]] bool isPotentiallyMutatingActionExpression(const QString& expr);

/// @brief Coerces a raw debugger-evaluated result string into a typed `LuaEvaluatedArg`.
[[nodiscard]] LuaEvaluatedArg coerceEvaluatedLuaArg(const QString& name,
                                                    const QString& expression,
                                                    const QString& rawValue);

/// @brief Evaluates `specs` on `(rank)` using literals, `evalHook`, or bounded synchronous `coordinator` queries.
[[nodiscard]] QVector<LuaEvaluatedArg> evaluateLuaActionArgs(
    const QVector<LuaArgSpec>& specs,
    int rank,
    const std::function<QString(int rank, const QString& expr)>& evalHook,
    IBackendCoordinator* coordinator,
    bool allowSideEffects = false,
    int timeoutMs = 500);

/// @brief Executes an inline Lua snippet or `.lua` script file with `ctx`, `args`, `arg`, and varargs `...` under the instruction watchdog.
[[nodiscard]] bool executeActionLuaRuntime(bool isFile,
                                           const QString& sourceOrPath,
                                           const LuaActionContext& ctx,
                                           const QVector<LuaEvaluatedArg>& args,
                                           QStringList* outOutputLines,
                                           QString* outError);

}  // namespace gridlock::core::execution
