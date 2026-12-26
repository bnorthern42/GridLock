/**
 * @file ActionPipelineLua.cpp
 * @brief Hit-time argument parsing, safe expression evaluation, type coercion, and watchdog-guarded Lua execution.
 */

#include "ActionPipelineLua.hpp"

#include "../hpc/IBackendCoordinator.hpp"
#include "../hpc/gdb/MiSanitizer.hpp"

#include <QEventLoop>
#include <QPointer>
#include <QRegularExpression>
#include <QTimer>

#include <charconv>
#include <cmath>
#include <limits>
#include <string>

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

namespace gridlock::core::execution {

namespace {

constexpr int kMaxCapturedLuaLines = 256;
constexpr qsizetype kMaxCapturedLuaChars = 64 * 1024;

[[nodiscard]] bool isValidLuaIdentifier(const QString& s) {
  if (s.isEmpty()) return false;
  const QChar first = s.at(0);
  if (!(first.isLetter() || first == QLatin1Char('_'))) return false;
  for (qsizetype i = 1; i < s.size(); ++i) {
    const QChar ch = s.at(i);
    if (!(ch.isLetterOrNumber() || ch == QLatin1Char('_'))) return false;
  }
  return true;
}

[[nodiscard]] qsizetype findTopLevelAssignment(const QString& item) {
  int parenDepth = 0;
  int bracketDepth = 0;
  int braceDepth = 0;
  QChar quoteChar;
  bool escaped = false;
  for (qsizetype i = 0; i < item.size(); ++i) {
    const QChar ch = item.at(i);
    if (escaped) {
      escaped = false;
      continue;
    }
    if (!quoteChar.isNull()) {
      if (ch == QLatin1Char('\\')) escaped = true;
      else if (ch == quoteChar) quoteChar = QChar();
      continue;
    }
    if (ch == QLatin1Char('"') || ch == QLatin1Char('\'')) {
      quoteChar = ch;
    } else if (ch == QLatin1Char('(')) {
      ++parenDepth;
    } else if (ch == QLatin1Char(')')) {
      if (parenDepth > 0) --parenDepth;
    } else if (ch == QLatin1Char('[')) {
      ++bracketDepth;
    } else if (ch == QLatin1Char(']')) {
      if (bracketDepth > 0) --bracketDepth;
    } else if (ch == QLatin1Char('{')) {
      ++braceDepth;
    } else if (ch == QLatin1Char('}')) {
      if (braceDepth > 0) --braceDepth;
    } else if (ch == QLatin1Char('=') && parenDepth == 0 && bracketDepth == 0 && braceDepth == 0) {
      const QChar prev = (i > 0) ? item.at(i - 1) : QChar();
      const QChar next = (i + 1 < item.size()) ? item.at(i + 1) : QChar();
      if (prev != QLatin1Char('=') && prev != QLatin1Char('!') &&
          prev != QLatin1Char('<') && prev != QLatin1Char('>') &&
          next != QLatin1Char('=')) {
        return i;
      }
    }
  }
  return -1;
}

[[nodiscard]] bool tryParseLiteral(const QString& name,
                                   const QString& expr,
                                   LuaEvaluatedArg* out) {
  const QString trimmed = expr.trimmed();
  if (trimmed.isEmpty()) return false;

  // Quoted string literal: "..." or '...'
  if (trimmed.size() >= 2 &&
      ((trimmed.front() == QLatin1Char('"') && trimmed.back() == QLatin1Char('"')) ||
       (trimmed.front() == QLatin1Char('\'') && trimmed.back() == QLatin1Char('\'')))) {
    const QChar q = trimmed.front();
    QString unescaped;
    unescaped.reserve(trimmed.size() - 2);
    bool validClosed = true;
    for (qsizetype i = 1; i < trimmed.size() - 1; ++i) {
      const QChar ch = trimmed.at(i);
      if (ch == QLatin1Char('\\') && i + 1 < trimmed.size() - 1) {
        const QChar nxt = trimmed.at(++i);
        if (nxt == QLatin1Char('n')) unescaped.append(QLatin1Char('\n'));
        else if (nxt == QLatin1Char('t')) unescaped.append(QLatin1Char('\t'));
        else if (nxt == QLatin1Char('r')) unescaped.append(QLatin1Char('\r'));
        else unescaped.append(nxt);
      } else if (ch == q) {
        validClosed = false;
        break;
      } else {
        unescaped.append(ch);
      }
    }
    if (validClosed) {
      out->name = name;
      out->expression = expr;
      out->kind = LuaEvaluatedKind::String;
      out->strVal = unescaped;
      return true;
    }
  }

  if (trimmed == QLatin1String("true") || trimmed == QLatin1String(".TRUE.") ||
      trimmed == QLatin1String(".true.")) {
    out->name = name;
    out->expression = expr;
    out->kind = LuaEvaluatedKind::Boolean;
    out->boolVal = true;
    return true;
  }
  if (trimmed == QLatin1String("false") || trimmed == QLatin1String(".FALSE.") ||
      trimmed == QLatin1String(".false.")) {
    out->name = name;
    out->expression = expr;
    out->kind = LuaEvaluatedKind::Boolean;
    out->boolVal = false;
    return true;
  }
  if (trimmed == QLatin1String("nil")) {
    out->name = name;
    out->expression = expr;
    out->kind = LuaEvaluatedKind::Nil;
    return true;
  }

  // Decimal integer literal
  const std::string utf8 = trimmed.toStdString();
  int64_t intVal = 0;
  const auto [ptr, ec] = std::from_chars(utf8.data(), utf8.data() + utf8.size(), intVal, 10);
  if (ec == std::errc{} && ptr == utf8.data() + utf8.size()) {
    out->name = name;
    out->expression = expr;
    out->kind = LuaEvaluatedKind::Integer;
    out->intVal = intVal;
    return true;
  }

  // Floating-point literal (requires '.' or 'e'/'E')
  if (trimmed.contains(QLatin1Char('.')) || trimmed.contains(QLatin1Char('e')) ||
      trimmed.contains(QLatin1Char('E'))) {
    bool ok = false;
    const double dVal = trimmed.toDouble(&ok);
    if (ok && std::isfinite(dVal)) {
      out->name = name;
      out->expression = expr;
      out->kind = LuaEvaluatedKind::Double;
      out->doubleVal = dVal;
      return true;
    }
  }

  return false;
}

#if defined(GRIDLOCK_HAS_LUA) && GRIDLOCK_HAS_LUA
constexpr int kActionLuaMaxInstructions = 1'000'000;

void actionLuaWatchdogHook(lua_State* L, lua_Debug* /*ar*/) {
  lua_sethook(L, &actionLuaWatchdogHook, LUA_MASKCOUNT, 1);
  luaL_error(L, "ActionPipeline Lua script exceeded instruction limit (%d)",
             kActionLuaMaxInstructions);
}

struct LuaOutputBuffer {
  QStringList* lines = nullptr;
  qsizetype totalChars = 0;
};

int actionLuaPrintOverride(lua_State* L) {
  auto* buf = static_cast<LuaOutputBuffer*>(lua_touserdata(L, lua_upvalueindex(1)));
  if (!buf || !buf->lines) return 0;
  if (buf->lines->size() >= kMaxCapturedLuaLines || buf->totalChars >= kMaxCapturedLuaChars) {
    return 0;
  }
  const int n = lua_gettop(L);
  QStringList parts;
  parts.reserve(n);
  lua_getglobal(L, "tostring");
  for (int i = 1; i <= n; ++i) {
    lua_pushvalue(L, -1);
    lua_pushvalue(L, i);
    if (lua_pcall(L, 1, 1, 0) == 0) {
      size_t len = 0;
      const char* s = lua_tolstring(L, -1, &len);
      parts.append(s ? QString::fromUtf8(s, static_cast<qsizetype>(len)) : QStringLiteral("nil"));
      lua_pop(L, 1);
    } else {
      lua_pop(L, 1);
      parts.append(QStringLiteral("<tostring error>"));
    }
  }
  lua_pop(L, 1);  // pop tostring
  const QString line = parts.join(QLatin1Char('\t'));
  buf->totalChars += line.size();
  buf->lines->append(line);
  return 0;
}

void pushEvaluatedArgToLua(lua_State* L, const LuaEvaluatedArg& arg) {
  switch (arg.kind) {
    case LuaEvaluatedKind::Nil:
      lua_pushnil(L);
      break;
    case LuaEvaluatedKind::Boolean:
      lua_pushboolean(L, arg.boolVal ? 1 : 0);
      break;
    case LuaEvaluatedKind::Integer:
      lua_pushinteger(L, static_cast<lua_Integer>(arg.intVal));
      break;
    case LuaEvaluatedKind::Double:
      lua_pushnumber(L, static_cast<lua_Number>(arg.doubleVal));
      break;
    case LuaEvaluatedKind::String: {
      const QByteArray u8 = arg.strVal.toUtf8();
      lua_pushlstring(L, u8.constData(), static_cast<size_t>(u8.size()));
      break;
    }
    case LuaEvaluatedKind::Error: {
      lua_createtable(L, 0, 1);
      const QByteArray u8 = arg.strVal.toUtf8();
      lua_pushlstring(L, u8.constData(), static_cast<size_t>(u8.size()));
      lua_setfield(L, -2, "error");
      break;
    }
  }
}
#endif

}  // namespace

QVector<LuaArgSpec> LuaArgSpec::parseArgList(const QString& specText) {
  QVector<LuaArgSpec> out;
  const QString trimmedAll = specText.trimmed();
  if (trimmedAll.isEmpty()) return out;

  QStringList tokens;
  QString current;
  int parenDepth = 0;
  int bracketDepth = 0;
  int braceDepth = 0;
  QChar quoteChar;
  bool escaped = false;

  for (qsizetype i = 0; i < trimmedAll.size(); ++i) {
    const QChar ch = trimmedAll.at(i);
    if (escaped) {
      current.append(ch);
      escaped = false;
      continue;
    }
    if (!quoteChar.isNull()) {
      current.append(ch);
      if (ch == QLatin1Char('\\')) escaped = true;
      else if (ch == quoteChar) quoteChar = QChar();
      continue;
    }
    if (ch == QLatin1Char('"') || ch == QLatin1Char('\'')) {
      quoteChar = ch;
      current.append(ch);
    } else if (ch == QLatin1Char('(')) {
      ++parenDepth;
      current.append(ch);
    } else if (ch == QLatin1Char(')')) {
      if (parenDepth > 0) --parenDepth;
      current.append(ch);
    } else if (ch == QLatin1Char('[')) {
      ++bracketDepth;
      current.append(ch);
    } else if (ch == QLatin1Char(']')) {
      if (bracketDepth > 0) --bracketDepth;
      current.append(ch);
    } else if (ch == QLatin1Char('{')) {
      ++braceDepth;
      current.append(ch);
    } else if (ch == QLatin1Char('}')) {
      if (braceDepth > 0) --braceDepth;
      current.append(ch);
    } else if ((ch == QLatin1Char(',') || ch == QLatin1Char(';')) &&
               parenDepth == 0 && bracketDepth == 0 && braceDepth == 0) {
      const QString tok = current.trimmed();
      if (!tok.isEmpty()) tokens.append(tok);
      current.clear();
    } else {
      current.append(ch);
    }
  }
  const QString tail = current.trimmed();
  if (!tail.isEmpty()) tokens.append(tail);

  out.reserve(tokens.size());
  for (const QString& tok : tokens) {
    const qsizetype eqPos = findTopLevelAssignment(tok);
    if (eqPos > 0) {
      const QString lhs = tok.left(eqPos).trimmed();
      const QString rhs = tok.mid(eqPos + 1).trimmed();
      if (isValidLuaIdentifier(lhs) && !rhs.isEmpty()) {
        out.append(LuaArgSpec{lhs, rhs});
        continue;
      }
    }
    out.append(LuaArgSpec{QString(), tok});
  }
  return out;
}

QString LuaArgSpec::formatArgList(const QVector<LuaArgSpec>& args) {
  QStringList parts;
  parts.reserve(args.size());
  for (const auto& a : args) {
    const QString expr = a.expression.trimmed();
    if (expr.isEmpty()) continue;
    const QString nm = a.name.trimmed();
    if (!nm.isEmpty()) {
      parts.append(QStringLiteral("%1=%2").arg(nm, expr));
    } else {
      parts.append(expr);
    }
  }
  return parts.join(QStringLiteral(", "));
}

bool isPotentiallyMutatingActionExpression(const QString& expr) {
  const QString trimmed = expr.trimmed();
  if (trimmed.isEmpty()) return false;
  if (trimmed.startsWith(QStringLiteral("set "), Qt::CaseInsensitive) ||
      trimmed.startsWith(QStringLiteral("call "), Qt::CaseInsensitive)) {
    return true;
  }
  if (trimmed.contains(QStringLiteral("++")) || trimmed.contains(QStringLiteral("--")) ||
      trimmed.contains(QStringLiteral("+=")) || trimmed.contains(QStringLiteral("-=")) ||
      trimmed.contains(QStringLiteral("*=")) || trimmed.contains(QStringLiteral("/=")) ||
      trimmed.contains(QStringLiteral("%=")) || trimmed.contains(QStringLiteral("|=")) ||
      trimmed.contains(QStringLiteral("&=")) || trimmed.contains(QStringLiteral("^="))) {
    return true;
  }
  return findTopLevelAssignment(trimmed) >= 0;
}

LuaEvaluatedArg coerceEvaluatedLuaArg(const QString& name,
                                      const QString& expression,
                                      const QString& rawValue) {
  LuaEvaluatedArg out;
  out.name = name;
  out.expression = expression;
  const QString trimmed = rawValue.trimmed();

  if (trimmed.isEmpty()) {
    out.kind = LuaEvaluatedKind::Error;
    out.strVal = QStringLiteral("Empty evaluation result for '%1'").arg(expression);
    return out;
  }

  // Error heuristics from GDB/LLDB/sanitizer
  if (trimmed.startsWith(QStringLiteral("Error"), Qt::CaseInsensitive) ||
      trimmed.startsWith(QStringLiteral("Cannot "), Qt::CaseInsensitive) ||
      trimmed.startsWith(QStringLiteral("No symbol "), Qt::CaseInsensitive) ||
      trimmed.startsWith(QStringLiteral("Unable to "), Qt::CaseInsensitive) ||
      trimmed.startsWith(QStringLiteral("<error"), Qt::CaseInsensitive) ||
      trimmed == QStringLiteral("<optimized out>") ||
      trimmed.startsWith(QStringLiteral("Timeout"), Qt::CaseInsensitive)) {
    out.kind = LuaEvaluatedKind::Error;
    out.strVal = trimmed;
    return out;
  }

  // GDB C-string pointer format: 0x555555556004 "hello"
  static const QRegularExpression kGdbAddrStringRe(
      QStringLiteral(R"re(^(?:\([^)]+\)\s*)?0x[0-9a-fA-F]+\s+"((?:[^"\\]|\\.)*)"$)re"));
  if (const auto m = kGdbAddrStringRe.match(trimmed); m.hasMatch()) {
    out.kind = LuaEvaluatedKind::String;
    out.strVal = m.captured(1);
    return out;
  }

  // Pointer address format: (double *) 0x7fffffffd8a0 or 0x7fffffffd8a0
  static const QRegularExpression kPtrAddrRe(
      QStringLiteral(R"re(^(?:\([^)]+\)\s*)?(0x[0-9a-fA-F]+)$)re"));
  if (const auto m = kPtrAddrRe.match(trimmed); m.hasMatch()) {
    out.kind = LuaEvaluatedKind::String;
    out.strVal = m.captured(1);
    return out;
  }

  // Direct literal coercion (quoted string, true/false/.TRUE./.FALSE., nil, int64, double)
  if (tryParseLiteral(name, trimmed, &out)) {
    return out;
  }

  // Fallback: preserve structured/arbitrary value as string
  out.kind = LuaEvaluatedKind::String;
  out.strVal = trimmed;
  return out;
}

QVector<LuaEvaluatedArg> evaluateLuaActionArgs(
    const QVector<LuaArgSpec>& specs,
    int rank,
    const std::function<QString(int rank, const QString& expr)>& evalHook,
    IBackendCoordinator* coordinator,
    bool allowSideEffects,
    int timeoutMs) {
  QVector<LuaEvaluatedArg> results;
  results.reserve(specs.size());

  const QPointer<IBackendCoordinator> safeCoord(coordinator);

  for (const auto& spec : specs) {
    const QString expr = spec.expression.trimmed();
    if (expr.isEmpty()) continue;

    LuaEvaluatedArg lit;
    if (tryParseLiteral(spec.name, expr, &lit)) {
      results.append(std::move(lit));
      continue;
    }

    // Security & read-only guard on inferior expressions (permits $reg and &var while blocking shell escapes)
    static const QRegularExpression kShellPrefixRe(
        QStringLiteral("^(?:!|shell(?:\\s|$)|pipe(?:\\s|\\||$)|make(?:\\s|$))"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression kBenignRegAddrRe(
        QStringLiteral("\\$(?=[A-Za-z0-9_])|&(?=[A-Za-z0-9_(])"));
    bool safeExpr = !expr.contains(QChar('\0')) && !expr.contains(QLatin1Char('\n')) &&
                    !expr.contains(QLatin1Char('\r')) && !kShellPrefixRe.match(expr).hasMatch() &&
                    !expr.contains(QStringLiteral("$(")) && !expr.contains(QStringLiteral("${")) &&
                    !expr.contains(QStringLiteral("&&")) && !expr.contains(QStringLiteral("||"));
    if (safeExpr) {
      QString masked = expr;
      masked.replace(kBenignRegAddrRe, QStringLiteral("_GL_OP_"));
      const std::string maskedUtf8 = masked.toStdString();
      const auto san = MiSanitizer::sanitize(maskedUtf8);
      safeExpr = MiSanitizer::isSafeUserInput(maskedUtf8) && !san.dropped &&
                 !san.depthExceeded && !san.wasTruncated;
    }
    if (!safeExpr) {
      LuaEvaluatedArg err;
      err.name = spec.name;
      err.expression = expr;
      err.kind = LuaEvaluatedKind::Error;
      err.strVal = QStringLiteral("Expression rejected by MiSanitizer security policy: %1").arg(expr);
      results.append(std::move(err));
      continue;
    }
    if (!allowSideEffects && isPotentiallyMutatingActionExpression(expr)) {
      LuaEvaluatedArg err;
      err.name = spec.name;
      err.expression = expr;
      err.kind = LuaEvaluatedKind::Error;
      err.strVal = QStringLiteral("Read-only guard blocked potentially mutating expression: %1").arg(expr);
      results.append(std::move(err));
      continue;
    }

    QString rawVal;
    if (evalHook) {
      rawVal = evalHook(rank, expr);
    } else if (safeCoord) {
      // Capture synchronous expressionEvaluated emissions without spinning a re-entrant nested QEventLoop.
      (void)timeoutMs;
      bool received = false;
      const QMetaObject::Connection conn = QObject::connect(
          safeCoord.data(), &IBackendCoordinator::expressionEvaluated, safeCoord.data(),
          [&](int rId, const QString& evalExpr, const QString& res) {
            if (rId != rank) return;
            if (!evalExpr.trimmed().isEmpty() && evalExpr.trimmed() != expr) return;
            rawVal = res;
            received = true;
          },
          Qt::DirectConnection);
      safeCoord->evaluateExpression(rank, expr);
      QObject::disconnect(conn);
      if (!received) {
        rawVal = QStringLiteral("Error: Async evaluation of '%1' on rank %2 skipped to avoid nested event-loop re-entrancy")
                     .arg(expr)
                     .arg(rank);
      }
    } else {
      rawVal = QStringLiteral("Error: no expression evaluator available for '%1'").arg(expr);
    }

    results.append(coerceEvaluatedLuaArg(spec.name, expr, rawVal));
  }
  return results;
}

bool executeActionLuaRuntime(bool isFile,
                             const QString& sourceOrPath,
                             const LuaActionContext& ctx,
                             const QVector<LuaEvaluatedArg>& args,
                             QStringList* outOutputLines,
                             QString* outError) {
#if defined(GRIDLOCK_HAS_LUA) && GRIDLOCK_HAS_LUA
  lua_State* L = luaL_newstate();
  if (!L) {
    if (outError) *outError = QStringLiteral("Failed to allocate Lua state.");
    return false;
  }
  luaL_openlibs(L);
#ifdef LUAJIT_VERSION
  // Keep interpreter active so LUA_MASKCOUNT watchdog deterministically aborts runaway loops.
  luaJIT_setmode(L, 0, LUAJIT_MODE_ENGINE | LUAJIT_MODE_OFF);
#endif

  LuaOutputBuffer outBuf{outOutputLines, 0};
  if (outOutputLines) {
    lua_pushlightuserdata(L, &outBuf);
    lua_pushcclosure(L, &actionLuaPrintOverride, 1);
    lua_setglobal(L, "print");
  }

  // Legacy top-level globals preserved for backward compatibility
  lua_pushinteger(L, static_cast<lua_Integer>(ctx.rank));
  lua_setglobal(L, "rank");
  lua_pushinteger(L, static_cast<lua_Integer>(ctx.eventId));
  lua_setglobal(L, "event_point_id");
  const QByteArray targetUtf8 = ctx.target.toUtf8();
  lua_pushlstring(L, targetUtf8.constData(), static_cast<size_t>(targetUtf8.size()));
  lua_setglobal(L, "target");
  lua_pushinteger(L, static_cast<lua_Integer>(ctx.hitCount));
  lua_setglobal(L, "hit_number");

  // Build shared `args` table (named keys + 1..N positional keys)
  lua_newtable(L);
  int positionalIndex = 0;
  for (const auto& a : args) {
    if (!a.name.isEmpty()) {
      pushEvaluatedArgToLua(L, a);
      const QByteArray keyUtf8 = a.name.toUtf8();
      lua_setfield(L, -2, keyUtf8.constData());
    } else {
      ++positionalIndex;
      pushEvaluatedArgToLua(L, a);
      lua_rawseti(L, -2, positionalIndex);
    }
  }
  // Set global `args`
  lua_pushvalue(L, -1);
  lua_setglobal(L, "args");

  // Build `ctx` table with hit metadata + `ctx.args` pointing to the same `args` table
  lua_createtable(L, 0, 10);
  lua_pushinteger(L, static_cast<lua_Integer>(ctx.eventId));
  lua_setfield(L, -2, "event_id");
  const QByteArray codeUtf8 = ctx.displayCode.toUtf8();
  lua_pushlstring(L, codeUtf8.constData(), static_cast<size_t>(codeUtf8.size()));
  lua_setfield(L, -2, "code");
  lua_pushinteger(L, static_cast<lua_Integer>(ctx.rank));
  lua_setfield(L, -2, "rank");
  lua_pushinteger(L, static_cast<lua_Integer>(ctx.threadId));
  lua_setfield(L, -2, "thread_id");
  const QByteArray fileUtf8 = ctx.file.toUtf8();
  lua_pushlstring(L, fileUtf8.constData(), static_cast<size_t>(fileUtf8.size()));
  lua_setfield(L, -2, "file");
  lua_pushinteger(L, static_cast<lua_Integer>(ctx.line));
  lua_setfield(L, -2, "line");
  const QByteArray fnUtf8 = ctx.function.toUtf8();
  lua_pushlstring(L, fnUtf8.constData(), static_cast<size_t>(fnUtf8.size()));
  lua_setfield(L, -2, "function");
  lua_pushinteger(L, static_cast<lua_Integer>(ctx.hitCount));
  lua_setfield(L, -2, "hit_count");
  lua_pushnumber(L, static_cast<lua_Number>(ctx.timestampNs));
  lua_setfield(L, -2, "timestamp_ns");
  // Move `args` table copy into ctx.args
  lua_pushvalue(L, -2);
  lua_setfield(L, -2, "args");
  lua_setglobal(L, "ctx");
  lua_pop(L, 1);  // pop original `args` table

  // Build standard Lua `arg` table (`arg[0]` = script/inline, `arg[1..N]` = positional args)
  lua_createtable(L, positionalIndex, 1);
  const QByteArray arg0Utf8 = isFile ? sourceOrPath.toUtf8() : QByteArrayLiteral("<inline>");
  lua_pushlstring(L, arg0Utf8.constData(), static_cast<size_t>(arg0Utf8.size()));
  lua_rawseti(L, -2, 0);
  int argIdx = 0;
  for (const auto& a : args) {
    if (a.name.isEmpty()) {
      ++argIdx;
      pushEvaluatedArgToLua(L, a);
      lua_rawseti(L, -2, argIdx);
    }
  }
  lua_setglobal(L, "arg");

  // Load chunk
  const QByteArray srcUtf8 = sourceOrPath.toUtf8();
  const int loadRc = isFile
      ? luaL_loadfile(L, srcUtf8.constData())
      : luaL_loadbuffer(L, srcUtf8.constData(), static_cast<size_t>(srcUtf8.size()), "=<eventpoint>");
  if (loadRc != 0) {
    const char* err = lua_tostring(L, -1);
    if (outError) {
      *outError = err ? QString::fromUtf8(err) : QStringLiteral("Lua load failed.");
    }
    lua_close(L);
    return false;
  }

  // Push positional arguments for varargs `...`
  int pushedVarargs = 0;
  for (const auto& a : args) {
    if (a.name.isEmpty()) {
      pushEvaluatedArgToLua(L, a);
      ++pushedVarargs;
    }
  }

  lua_sethook(L, &actionLuaWatchdogHook, LUA_MASKCOUNT, kActionLuaMaxInstructions);
  const int callRc = lua_pcall(L, pushedVarargs, 1, 0);
  lua_sethook(L, nullptr, 0, 0);

  if (callRc != 0) {
    const char* err = lua_tostring(L, -1);
    if (outError) {
      *outError = err ? QString::fromUtf8(err) : QStringLiteral("Lua execution failed.");
    }
    lua_close(L);
    return false;
  }

  // Capture non-nil return value as an output line
  if (outOutputLines && !lua_isnil(L, -1) &&
      outOutputLines->size() < kMaxCapturedLuaLines &&
      outBuf.totalChars < kMaxCapturedLuaChars) {
    lua_getglobal(L, "tostring");
    lua_pushvalue(L, -2);
    if (lua_pcall(L, 1, 1, 0) == 0) {
      size_t len = 0;
      const char* s = lua_tolstring(L, -1, &len);
      if (s && len > 0) {
        outOutputLines->append(QString::fromUtf8(s, static_cast<qsizetype>(len)));
      }
      lua_pop(L, 1);
    } else {
      lua_pop(L, 1);
    }
  }

  lua_close(L);
  return true;
#else
  Q_UNUSED(isFile);
  Q_UNUSED(sourceOrPath);
  Q_UNUSED(ctx);
  Q_UNUSED(args);
  Q_UNUSED(outOutputLines);
  if (outError) *outError = QStringLiteral("Lua runtime is not compiled in.");
  return false;
#endif
}

}  // namespace gridlock::core::execution
