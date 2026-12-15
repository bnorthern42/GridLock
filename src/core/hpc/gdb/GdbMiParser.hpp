/// @file GdbMiParser.hpp
/// @brief Quote- and escape-aware balanced-delimiter scanner for GDB/MI3 tuples, lists, result records, and `*stopped` async notifications.
/// @par Complexity & Safety
/// Provides linear-time `O(N)` helpers bounded by `kMaxMiNestingDepth` to parse nested `{...}`
/// tuples, `[...]` lists, and top-level `key="value"` fields without regex backtracking or
/// premature matching on pretty-printed container braces.

#pragma once

#include <cstdint>

#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>

namespace gridlock::mi {

/// @brief Maximum permitted nested `{...}` or `[...]` delimiter depth in GDB/MI payloads; deeper adversarial records abort safely in linear time.
inline constexpr int kMaxMiNestingDepth = 64;

/// @brief Unescapes a GDB/MI C-style quoted string body (`\n`, `\t`, `\r`, `\"`, `\\`) in a single linear pass.
inline QString unescapeMiString(const QString& raw) {
  QString out;
  out.reserve(raw.size());
  for (int i = 0; i < raw.size(); ++i) {
    const char16_t ch = raw.at(i).unicode();
    if (ch == u'\\' && i + 1 < raw.size()) {
      const char16_t next = raw.at(++i).unicode();
      switch (next) {
        case u'n': out.append(QLatin1Char('\n')); break;
        case u't': out.append(QLatin1Char('\t')); break;
        case u'r': out.append(QLatin1Char('\r')); break;
        case u'"': out.append(QLatin1Char('"')); break;
        case u'\\': out.append(QLatin1Char('\\')); break;
        default: out.append(QChar(next)); break;
      }
    } else {
      out.append(QChar(ch));
    }
  }
  return out;
}

/// @brief Finds the first index `>= from` of `needle` in `text` strictly outside double-quoted string literals, returning `-1` if absent.
inline int findOutsideQuotes(const QString& text, const QString& needle, int from = 0) {
  if (needle.isEmpty() || from < 0 || from >= text.size()) return -1;
  bool inQuotes = false;
  bool escaped = false;
  const int limit = text.size() - needle.size();
  for (int i = 0; i < text.size(); ++i) {
    const char16_t ch = text.at(i).unicode();
    if (inQuotes) {
      if (escaped) { escaped = false; continue; }
      if (ch == u'\\') escaped = true;
      else if (ch == u'"') inQuotes = false;
      continue;
    }
    if (ch == u'"') {
      inQuotes = true;
      continue;
    }
    if (i >= from && i <= limit && QStringView(text).mid(i, needle.size()) == QStringView(needle)) {
      return i;
    }
  }
  return -1;
}

/// @brief Extracts the substring between matching `openCh` at `openPos` and `closeCh`, ignoring delimiters inside escaped double-quoted strings and aborting if nesting exceeds `kMaxMiNestingDepth` or the delimiter is unclosed.
inline QString extractBalancedInterior(const QString& text,
                                       int openPos,
                                       QLatin1Char openCh,
                                       QLatin1Char closeCh,
                                       bool* outFound = nullptr,
                                       int* outClosePos = nullptr) {
  if (outFound) *outFound = false;
  if (outClosePos) *outClosePos = -1;
  if (openPos < 0 || openPos >= text.size() || text.at(openPos) != openCh) return QString();

  bool inQuotes = false;
  bool escaped = false;
  int depth = 1;
  for (int i = openPos + 1; i < text.size(); ++i) {
    const char16_t ch = text.at(i).unicode();
    if (inQuotes) {
      if (escaped) { escaped = false; continue; }
      if (ch == u'\\') escaped = true;
      else if (ch == u'"') inQuotes = false;
      continue;
    }
    if (ch == u'"') {
      inQuotes = true;
    } else if (ch == openCh.unicode()) {
      if (++depth > kMaxMiNestingDepth) return QString();
    } else if (ch == closeCh.unicode()) {
      if (--depth == 0) {
        if (outFound) *outFound = true;
        if (outClosePos) *outClosePos = i;
        return text.mid(openPos + 1, i - openPos - 1);
      }
    }
  }
  return QString();
}

/// @brief Extracts the balanced `{...}` interior following `keyPrefix` (for example `"frame={"`).
inline QString extractMiTupleBody(const QString& line,
                                  const QString& keyPrefix,
                                  bool* outFound = nullptr) {
  if (outFound) *outFound = false;
  if (!keyPrefix.endsWith(QLatin1Char('{'))) return QString();
  const int pos = findOutsideQuotes(line, keyPrefix);
  if (pos < 0) return QString();
  const int bracePos = pos + keyPrefix.size() - 1;
  return extractBalancedInterior(line, bracePos, QLatin1Char('{'), QLatin1Char('}'), outFound);
}

/// @brief Extracts the balanced `[...]` interior following `keyPrefix` (for example `"variables=["`).
inline QString extractMiListBody(const QString& line,
                                 const QString& keyPrefix,
                                 bool* outFound = nullptr) {
  if (outFound) *outFound = false;
  if (!keyPrefix.endsWith(QLatin1Char('['))) return QString();
  const int pos = findOutsideQuotes(line, keyPrefix);
  if (pos < 0) return QString();
  const int bracketPos = pos + keyPrefix.size() - 1;
  return extractBalancedInterior(line, bracketPos, QLatin1Char('['), QLatin1Char(']'), outFound);
}

/// @brief Extracts every complete top-level `{...}` tuple interior from `listBody`, ignoring quoted braces and aborting cleanly on nesting overflow or unclosed records.
inline QVector<QString> extractTopLevelMiTuples(const QString& listBody) {
  QVector<QString> tuples;
  bool inQuotes = false;
  bool escaped = false;
  int braceDepth = 0;
  int tupleStart = -1;
  for (int i = 0; i < listBody.size(); ++i) {
    const char16_t ch = listBody.at(i).unicode();
    if (inQuotes) {
      if (escaped) { escaped = false; continue; }
      if (ch == u'\\') escaped = true;
      else if (ch == u'"') inQuotes = false;
      continue;
    }
    if (ch == u'"') {
      inQuotes = true;
    } else if (ch == u'{') {
      if (braceDepth == 0) tupleStart = i + 1;
      if (++braceDepth > kMaxMiNestingDepth) return {};
    } else if (ch == u'}') {
      if (braceDepth > 0 && --braceDepth == 0 && tupleStart >= 0) {
        tuples.append(listBody.mid(tupleStart, i - tupleStart));
        tupleStart = -1;
      }
    }
  }
  return tuples;
}

/// @brief Parses top-level `key="value"` string fields from a `{...}` MI tuple body, skipping nested `{...}` and `[...]` values so inner keys never overwrite outer fields.
inline QHash<QString, QString> parseMiTupleFields(const QString& tupleBody) {
  QHash<QString, QString> fields;
  const int n = tupleBody.size();
  int i = 0;
  while (i < n) {
    while (i < n && (tupleBody.at(i).isSpace() || tupleBody.at(i) == QLatin1Char(','))) ++i;
    if (i >= n) break;

    const int keyStart = i;
    while (i < n && tupleBody.at(i) != QLatin1Char('=') && tupleBody.at(i) != QLatin1Char(',') &&
           tupleBody.at(i) != QLatin1Char('{') && tupleBody.at(i) != QLatin1Char('[')) {
      ++i;
    }
    if (i >= n || tupleBody.at(i) != QLatin1Char('=')) {
      if (i < n && tupleBody.at(i) == QLatin1Char('{')) {
        int closePos = -1;
        extractBalancedInterior(tupleBody, i, QLatin1Char('{'), QLatin1Char('}'), nullptr, &closePos);
        i = (closePos >= 0) ? (closePos + 1) : n;
      } else if (i < n && tupleBody.at(i) == QLatin1Char('[')) {
        int closePos = -1;
        extractBalancedInterior(tupleBody, i, QLatin1Char('['), QLatin1Char(']'), nullptr, &closePos);
        i = (closePos >= 0) ? (closePos + 1) : n;
      } else {
        ++i;
      }
      continue;
    }

    const QString key = tupleBody.mid(keyStart, i - keyStart).trimmed();
    ++i;
    while (i < n && tupleBody.at(i).isSpace()) ++i;
    if (i >= n) break;

    const char16_t valStart = tupleBody.at(i).unicode();
    if (valStart == u'"') {
      ++i;
      const int strStart = i;
      bool escaped = false;
      bool closed = false;
      while (i < n) {
        const char16_t ch = tupleBody.at(i).unicode();
        if (escaped) { escaped = false; ++i; continue; }
        if (ch == u'\\') { escaped = true; ++i; continue; }
        if (ch == u'"') { closed = true; break; }
        ++i;
      }
      if (!closed) break;
      if (!key.isEmpty()) fields.insert(key, unescapeMiString(tupleBody.mid(strStart, i - strStart)));
      ++i;
    } else if (valStart == u'{') {
      int closePos = -1;
      extractBalancedInterior(tupleBody, i, QLatin1Char('{'), QLatin1Char('}'), nullptr, &closePos);
      i = (closePos >= 0) ? (closePos + 1) : n;
    } else if (valStart == u'[') {
      int closePos = -1;
      extractBalancedInterior(tupleBody, i, QLatin1Char('['), QLatin1Char(']'), nullptr, &closePos);
      i = (closePos >= 0) ? (closePos + 1) : n;
    } else {
      while (i < n && tupleBody.at(i) != QLatin1Char(',')) ++i;
    }
  }
  return fields;
}

/// @brief Returns true when `filePath` is empty or `"??"`, indicating a sourceless frame requiring disassembly fallback.
inline bool isMissingSourceFile(const QString& filePath) {
  const QString trimmed = filePath.trimmed();
  return trimmed.isEmpty() || trimmed == QLatin1String("??");
}

/// @brief Returns true for OpenMP outlined worker routines, Fortran entry/runtime frames, and Odin/Zig runtime frames that must never auto-continue even when DWARF line info is absent.
inline bool isProtectedRuntimeOrOutlinedFunction(const QString& funcName) {
  const QString fn = funcName.trimmed();
  if (fn.isEmpty()) return false;
  return fn.contains(QStringLiteral("_omp_fn.")) ||
         fn.contains(QStringLiteral("._omp_fn")) ||
         fn.startsWith(QStringLiteral("GOMP_")) ||
         fn.startsWith(QStringLiteral("__kmpc_")) ||
         fn == QLatin1String("MAIN__") ||
         fn.startsWith(QStringLiteral("_gfortran_")) ||
         fn == QLatin1String("main.main") ||
         fn.startsWith(QStringLiteral("__zig_")) ||
         fn.startsWith(QStringLiteral("runtime."));
}

/// @brief Returns true when a GDB/MI `*stopped` `reason` is an explicit pause (breakpoint, watchpoint, signal, exception, step completion, or exit) that must never be auto-continued merely because DWARF source info is missing.
inline bool isExplicitPauseStopReason(const QString& reason) {
  const QString r = reason.trimmed();
  if (r.isEmpty()) return false;
  if (r.startsWith(QStringLiteral("exited"))) return true;
  return r == QLatin1String("breakpoint-hit") ||
         r == QLatin1String("watchpoint-trigger") ||
         r == QLatin1String("read-watchpoint-trigger") ||
         r == QLatin1String("access-watchpoint-trigger") ||
         r == QLatin1String("watchpoint-scope") ||
         r == QLatin1String("signal-received") ||
         r == QLatin1String("exception-received") ||
         r == QLatin1String("end-stepping-range") ||
         r == QLatin1String("function-finished") ||
         r == QLatin1String("location-reached") ||
         r == QLatin1String("no-history-boundary");
}

/// @brief Determines whether a `*stopped` async record should auto-continue instead of halting the rank.
/// @par Routing Policy
/// Only unmapped shared-library loader trampoline stops (`solib-event`) with missing source info
/// auto-continue when `skipUnmappedSolibEvents` is true and the stop is neither an initial
/// attach/connect record nor a protected OpenMP, Fortran, Odin, or Zig runtime symbol.
inline bool shouldAutoContinueStop(const QString& reason,
                                   const QString& resolvedFile,
                                   const QString& funcName,
                                   bool isInitialAttachStop = false,
                                   bool isConnectedRecord = false,
                                   bool skipUnmappedSolibEvents = true) {
  if (isInitialAttachStop || isConnectedRecord) return false;
  if (isExplicitPauseStopReason(reason)) return false;
  if (isProtectedRuntimeOrOutlinedFunction(funcName)) return false;
  if (!isMissingSourceFile(resolvedFile)) return false;
  return skipUnmappedSolibEvents && reason.trimmed() == QLatin1String("solib-event");
}

/// @brief Parsed frame metadata and pause versus disassembly routing decision for a GDB/MI `*stopped` or `^connected` record.
struct StopFrameEvaluation {
  /// @brief MI `reason="..."` stop classification.
  QString reason;
  /// @brief Resolved `fullname` path (empty when missing or `"??"`).
  QString resolvedFile;
  /// @brief Raw `file="..."` basename from GDB/MI.
  QString rawFile;
  /// @brief Active function or symbol name.
  QString func;
  /// @brief Hex instruction address string (`"0x..."`).
  QString addr;
  /// @brief Target architecture token reported by GDB/MI (`arch="..."`).
  QString arch;
  /// @brief Parsed numeric program counter (`0` when `hasPc` is false).
  uint64_t pc = 0;
  /// @brief 1-based source line (`-1` when unavailable).
  int line = -1;
  /// @brief 1-based debugger thread ID (`-1` when absent).
  int threadId = -1;
  /// @brief GPU/SIMD lane ID when reported (`-1` when absent).
  int laneId = -1;
  /// @brief True when a balanced `frame={...}` tuple was extracted.
  bool hasFrameTuple = false;
  /// @brief True when `addr` parsed as a valid hexadecimal value.
  bool hasPc = false;
  /// @brief True when `resolvedFile` is empty or `"??"`.
  bool missingSourceFile = true;
  /// @brief True when the coordinator should immediately issue `-exec-continue`.
  bool shouldAutoContinue = false;
  /// @brief True when the rank paused without source info and should focus `DisassemblyView` at `addr`.
  bool requiresDisassemblyFallback = false;
};

/// @brief Parses a GDB/MI `*stopped` async record or `^connected` result record and evaluates its auto-continue and disassembly-fallback routing policy.
inline StopFrameEvaluation evaluateStoppedMiRecord(const QString& line,
                                                   bool isInitialAttachStop = false,
                                                   bool skipUnmappedSolibEvents = true) {
  StopFrameEvaluation out;
  const QString frameBody = extractMiTupleBody(line, QStringLiteral("frame={"), &out.hasFrameTuple);
  const QHash<QString, QString> frameFields = out.hasFrameTuple ? parseMiTupleFields(frameBody) : QHash<QString, QString>{};
  const int firstComma = line.indexOf(QLatin1Char(','));
  const QHash<QString, QString> stopFields =
      (firstComma >= 0) ? parseMiTupleFields(line.mid(firstComma + 1)) : QHash<QString, QString>{};

  out.reason = stopFields.value(QStringLiteral("reason")).trimmed();
  out.rawFile = frameFields.value(QStringLiteral("file")).trimmed();
  const QString fullname = !frameFields.value(QStringLiteral("fullname")).isEmpty()
                               ? frameFields.value(QStringLiteral("fullname")).trimmed()
                               : stopFields.value(QStringLiteral("fullname")).trimmed();
  out.resolvedFile = isMissingSourceFile(fullname) ? QString() : fullname;
  out.func = frameFields.value(QStringLiteral("func")).trimmed();
  out.addr = frameFields.value(QStringLiteral("addr")).trimmed();
  out.arch = !frameFields.value(QStringLiteral("arch")).isEmpty()
                 ? frameFields.value(QStringLiteral("arch")).trimmed()
                 : stopFields.value(QStringLiteral("arch")).trimmed();

  bool lineOk = false;
  const int parsedLine = frameFields.value(QStringLiteral("line")).toInt(&lineOk);
  out.line = (lineOk && parsedLine > 0) ? parsedLine : -1;

  bool tidOk = false;
  const int parsedTid = stopFields.value(QStringLiteral("thread-id")).toInt(&tidOk);
  if (tidOk) out.threadId = parsedTid;

  bool laneOk = false;
  const int parsedLane = stopFields.value(QStringLiteral("lane-id")).toInt(&laneOk);
  if (laneOk) out.laneId = parsedLane;

  if (out.addr.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)) {
    bool pcOk = false;
    const uint64_t val = out.addr.mid(2).toULongLong(&pcOk, 16);
    if (pcOk) {
      out.pc = val;
      out.hasPc = true;
    }
  }

  out.missingSourceFile = isMissingSourceFile(out.resolvedFile);
  const bool isConnected = line.startsWith(QLatin1String("^connected"));
  out.shouldAutoContinue = shouldAutoContinueStop(
      out.reason, out.resolvedFile, out.func, isInitialAttachStop, isConnected, skipUnmappedSolibEvents);
  out.requiresDisassemblyFallback = !out.shouldAutoContinue && out.missingSourceFile && !out.addr.isEmpty();
  return out;
}

/// @brief Structured fields extracted from a GDB/MI `-var-create` result record.
struct MiVarCreateRecord {
  /// @brief Internal GDB variable object handle (`"var_..."`).
  QString varobjName;
  /// @brief Unprefixed source symbol identifier.
  QString symbolName;
  /// @brief Evaluated C/C++/Fortran type string.
  QString type;
  /// @brief Formatted scalar or aggregate value string.
  QString value;
  /// @brief Reported child element count.
  int numChildren = 0;
};

/// @brief Parses `-stack-list-variables` (`^done,variables=[...]`) into deduplicated symbol names, excluding DWARF `@entry` pseudo-variables.
inline QStringList parseStackListVariableNames(const QString& miLine) {
  QStringList names;
  QSet<QString> seen;
  const QString listBody = extractMiListBody(miLine, QStringLiteral("variables=["));
  for (const QString& tuple : extractTopLevelMiTuples(listBody)) {
    const auto fields = parseMiTupleFields(tuple);
    const QString name = fields.value(QStringLiteral("name"));
    if (name.isEmpty() || name.contains(QStringLiteral("@entry")) || seen.contains(name)) continue;
    seen.insert(name);
    names.append(name);
  }
  return names;
}

/// @brief Parses a `-var-create` (`^done,name="var_...",...`) result record into `out`.
inline bool parseVarCreateRecord(const QString& miLine, MiVarCreateRecord* out) {
  if (!out || !miLine.contains(QStringLiteral("^done,name=\"var_"))) return false;
  const int donePos = miLine.indexOf(QStringLiteral("^done,"));
  const auto fields = parseMiTupleFields(donePos >= 0 ? miLine.mid(donePos + 6) : miLine);
  const QString varobjName = fields.value(QStringLiteral("name"));
  if (!varobjName.startsWith(QLatin1String("var_"))) return false;
  QString symbolName = varobjName;
  const int firstUnderscore = symbolName.indexOf(QLatin1Char('_'));
  const int secondUnderscore = symbolName.indexOf(QLatin1Char('_'), firstUnderscore + 1);
  if (secondUnderscore != -1) symbolName = symbolName.mid(secondUnderscore + 1);
  if (symbolName.isEmpty() || symbolName.contains(QStringLiteral("@entry"))) return false;
  out->varobjName = varobjName;
  out->symbolName = symbolName;
  out->numChildren = fields.value(QStringLiteral("numchild")).toInt();
  out->type = fields.value(QStringLiteral("type"));
  out->value = fields.value(QStringLiteral("value"));
  return true;
}

/// @brief Parses a `-var-list-children` (`^done,numchild=...,children=[...]`) result record, stripping synthetic C++ visibility pseudo-nodes (`public`, `private`, `protected`) and writing the parent handle and child list to `outParentVarobj` and `outChildren`.
inline bool parseVarListChildrenRecord(const QString& miLine, QString* outParentVarobj, QVariantList* outChildren) {
  if (!outParentVarobj || !outChildren || !miLine.contains(QStringLiteral("^done,numchild=")) ||
      !miLine.contains(QStringLiteral("children=["))) {
    return false;
  }
  const QString childrenBody = extractMiListBody(miLine, QStringLiteral("children=["));
  const QVector<QString> childTuples = extractTopLevelMiTuples(childrenBody);
  if (childTuples.isEmpty()) return false;
  const auto firstFields = parseMiTupleFields(childTuples.first());
  const QString firstChildName = firstFields.value(QStringLiteral("name"));
  const int lastDotIndex = firstChildName.lastIndexOf(QLatin1Char('.'));
  if (lastDotIndex == -1) return false;
  *outParentVarobj = firstChildName.left(lastDotIndex);
  outChildren->clear();
  for (const QString& tuple : childTuples) {
    const auto f = parseMiTupleFields(tuple);
    const QString exp = f.value(QStringLiteral("exp"));
    if (exp.isEmpty() || exp == QLatin1String("public") || exp == QLatin1String("private") ||
        exp == QLatin1String("protected")) {
      continue;
    }
    QVariantMap m;
    m.insert(QStringLiteral("varobjName"), f.value(QStringLiteral("name")));
    m.insert(QStringLiteral("exp"), exp);
    m.insert(QStringLiteral("numchild"), f.value(QStringLiteral("numchild")).toInt());
    m.insert(QStringLiteral("value"), f.value(QStringLiteral("value")));
    m.insert(QStringLiteral("type"), f.value(QStringLiteral("type")));
    outChildren->append(m);
  }
  return true;
}

/// @brief Parses a tokenized address evaluation result (`<token>^done,value="0x..."`) into `outToken` and `outHexAddress`.
inline bool parseTokenizedEvalAddressRecord(const QString& miLine, int* outToken, QString* outHexAddress) {
  if (!outToken || !outHexAddress) return false;
  static const QRegularExpression evalRe(QStringLiteral("^(\\d+)\\^done,value=\"((?:\\\\.|[^\"])+)\""));
  const QRegularExpressionMatch match = evalRe.match(miLine);
  if (!match.hasMatch()) return false;
  *outToken = match.captured(1).toInt();
  QString result = unescapeMiString(match.captured(2)).trimmed();
  if (result.contains(QLatin1Char(' '))) result = result.split(QLatin1Char(' ')).first();
  *outHexAddress = result;
  return true;
}

}  // namespace gridlock::mi
