/**
 * @file GdbMiParser.hpp
 * @brief Quote- and escape-aware balanced-delimiter scanner for GDB/MI3 tuples, lists, and fields.
 *
 * Provides linear-time, bounds-safe helpers for extracting nested `{...}` tuples,
 * `[...]` lists, and top-level `key="value"` fields from GDB/MI3 records without
 * flat-brace regular expressions that break on pretty-printed containers or multi-arg frames.
 */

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

/** @brief Maximum permitted nested `{...}` / `[...]` delimiter depth in GDB/MI payloads. */
inline constexpr int kMaxMiNestingDepth = 64;

/**
 * @brief Unescapes a GDB/MI C-style quoted string body in a single linear pass.
 */
inline QString unescapeMiString(const QString& raw) {
  QString out;
  out.reserve(raw.size());
  for (int i = 0; i < raw.size(); ++i) {
    const QChar ch = raw.at(i);
    if (ch == QLatin1Char('\\') && i + 1 < raw.size()) {
      const QChar next = raw.at(++i);
      switch (next.unicode()) {
        case 'n': out.append(QLatin1Char('\n')); break;
        case 't': out.append(QLatin1Char('\t')); break;
        case 'r': out.append(QLatin1Char('\r')); break;
        case '"': out.append(QLatin1Char('"')); break;
        case '\\': out.append(QLatin1Char('\\')); break;
        default: out.append(next); break;
      }
    } else {
      out.append(ch);
    }
  }
  return out;
}

/**
 * @brief Finds @p needle in @p text strictly outside double-quoted string literals.
 * @return Starting character index of @p needle, or `-1` if not found.
 */
inline int findOutsideQuotes(const QString& text, const QString& needle, int from = 0) {
  if (needle.isEmpty() || from < 0 || from >= text.size()) return -1;
  bool inQuotes = false;
  bool escaped = false;
  const int limit = text.size() - needle.size();
  for (int i = 0; i < text.size(); ++i) {
    const QChar ch = text.at(i);
    if (inQuotes) {
      if (escaped) { escaped = false; continue; }
      if (ch == QLatin1Char('\\')) escaped = true;
      else if (ch == QLatin1Char('"')) inQuotes = false;
      continue;
    }
    if (ch == QLatin1Char('"')) {
      inQuotes = true;
      continue;
    }
    if (i >= from && i <= limit && QStringView(text).mid(i, needle.size()) == QStringView(needle)) {
      return i;
    }
  }
  return -1;
}

/**
 * @brief Extracts the interior between matching @p openCh at @p openPos and @p closeCh,
 *        ignoring delimiters inside double-quoted strings with backslash escapes.
 *
 * Returns an empty string and sets @p *outFound = `false` if @p openPos is invalid
 * or if the delimiter is unclosed (terminating safely in linear time).
 */
inline QString extractBalancedInterior(const QString& text,
                                       int openPos,
                                       QChar openCh,
                                       QChar closeCh,
                                       bool* outFound = nullptr,
                                       int* outClosePos = nullptr) {
  if (outFound) *outFound = false;
  if (outClosePos) *outClosePos = -1;
  if (openPos < 0 || openPos >= text.size() || text.at(openPos) != openCh) return QString();

  bool inQuotes = false;
  bool escaped = false;
  int depth = 1;
  for (int i = openPos + 1; i < text.size(); ++i) {
    const QChar ch = text.at(i);
    if (inQuotes) {
      if (escaped) { escaped = false; continue; }
      if (ch == QLatin1Char('\\')) escaped = true;
      else if (ch == QLatin1Char('"')) inQuotes = false;
      continue;
    }
    if (ch == QLatin1Char('"')) {
      inQuotes = true;
    } else if (ch == openCh) {
      if (++depth > kMaxMiNestingDepth) return QString();
    } else if (ch == closeCh) {
      if (--depth == 0) {
        if (outFound) *outFound = true;
        if (outClosePos) *outClosePos = i;
        return text.mid(openPos + 1, i - openPos - 1);
      }
    }
  }
  return QString();
}

/**
 * @brief Extracts the balanced `{...}` body immediately following @p keyPrefix (e.g., `"frame={"`).
 */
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

/**
 * @brief Extracts the balanced `[...]` body immediately following @p keyPrefix (e.g., `"variables=["`).
 */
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

/**
 * @brief Extracts every complete top-level `{...}` tuple interior from an MI list body.
 *
 * Braces inside double-quoted string literals (`value="{1, 2}"`) and nested tuples
 * are ignored. Unclosed tuples or strings terminate cleanly without out-of-bounds reads.
 */
inline QVector<QString> extractTopLevelMiTuples(const QString& listBody) {
  QVector<QString> tuples;
  bool inQuotes = false;
  bool escaped = false;
  int braceDepth = 0;
  int tupleStart = -1;
  for (int i = 0; i < listBody.size(); ++i) {
    const QChar ch = listBody.at(i);
    if (inQuotes) {
      if (escaped) { escaped = false; continue; }
      if (ch == QLatin1Char('\\')) escaped = true;
      else if (ch == QLatin1Char('"')) inQuotes = false;
      continue;
    }
    if (ch == QLatin1Char('"')) {
      inQuotes = true;
    } else if (ch == QLatin1Char('{')) {
      if (braceDepth == 0) tupleStart = i + 1;
      if (++braceDepth > kMaxMiNestingDepth) return {};
    } else if (ch == QLatin1Char('}')) {
      if (braceDepth > 0 && --braceDepth == 0 && tupleStart >= 0) {
        tuples.append(listBody.mid(tupleStart, i - tupleStart));
        tupleStart = -1;
      }
    }
  }
  return tuples;
}

/**
 * @brief Parses top-level `key="value"` string fields from a `{...}` MI tuple interior,
 *        skipping nested `{...}` tuples and `[...]` lists without leaking inner keys.
 */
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
      // Advance past unexpected token or nested block to guarantee linear progress.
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
    ++i;  // skip '='
    while (i < n && tupleBody.at(i).isSpace()) ++i;
    if (i >= n) break;

    const QChar valStart = tupleBody.at(i);
    if (valStart == QLatin1Char('"')) {
      ++i;  // skip opening '"'
      const int strStart = i;
      bool escaped = false;
      bool closed = false;
      while (i < n) {
        const QChar ch = tupleBody.at(i);
        if (escaped) { escaped = false; ++i; continue; }
        if (ch == QLatin1Char('\\')) { escaped = true; ++i; continue; }
        if (ch == QLatin1Char('"')) { closed = true; break; }
        ++i;
      }
      if (!closed) break;  // Unterminated string literal: stop safely.
      if (!key.isEmpty()) fields.insert(key, unescapeMiString(tupleBody.mid(strStart, i - strStart)));
      ++i;  // skip closing '"'
    } else if (valStart == QLatin1Char('{')) {
      int closePos = -1;
      extractBalancedInterior(tupleBody, i, QLatin1Char('{'), QLatin1Char('}'), nullptr, &closePos);
      i = (closePos >= 0) ? (closePos + 1) : n;
    } else if (valStart == QLatin1Char('[')) {
      int closePos = -1;
      extractBalancedInterior(tupleBody, i, QLatin1Char('['), QLatin1Char(']'), nullptr, &closePos);
      i = (closePos >= 0) ? (closePos + 1) : n;
    } else {
      while (i < n && tupleBody.at(i) != QLatin1Char(',')) ++i;
    }
  }
  return fields;
}

/**
 * @brief Returns true when a stopped frame has no usable source file path
 *        (empty or `"??"`) and should fall back to `DisassemblyView` at `addr`.
 */
inline bool isMissingSourceFile(const QString& filePath) {
  const QString trimmed = filePath.trimmed();
  return trimmed.isEmpty() || trimmed == QLatin1String("??");
}

/**
 * @brief Returns true for OpenMP outlined worker frames, Fortran runtime/entry
 *        frames, and Odin/Zig runtime frames that must never be auto-continued
 *        when DWARF line tables are absent.
 */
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

/**
 * @brief Returns true when a GDB/MI `*stopped` reason represents a user-requested,
 *        breakpoint, watchpoint, signal, exception, stepping, or exit stop that must
 *        never be auto-continued merely because DWARF line info is missing.
 */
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

/**
 * @brief Decides whether a `*stopped` event should auto-continue instead of pausing.
 *
 * Only internal shared-library load trampoline stops (`solib-event`) with missing
 * source info auto-continue when @p skipUnmappedSolibEvents is enabled and the frame
 * is not an initial attach stop or a protected OpenMP / Fortran / Odin / Zig symbol.
 */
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

/**
 * @brief Parsed frame metadata and pause/disassembly routing decision for a GDB/MI `*stopped` record.
 */
struct StopFrameEvaluation {
  bool hasFrameTuple = false;
  QString reason;
  QString resolvedFile;
  QString rawFile;
  QString func;
  QString addr;
  QString arch;
  int line = -1;
  int threadId = -1;
  int laneId = -1;
  uint64_t pc = 0;
  bool hasPc = false;
  bool missingSourceFile = true;
  bool shouldAutoContinue = false;
  bool requiresDisassemblyFallback = false;
};

/**
 * @brief Parses a GDB/MI `*stopped` or `^connected` line and computes its stop/auto-continue policy.
 */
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

/** @brief Structured GDB/MI `-var-create` result record fields. */
struct MiVarCreateRecord {
  QString varobjName;
  QString symbolName;
  QString type;
  QString value;
  int numChildren = 0;
};

/** @brief Parses `-stack-list-variables` (`^done,variables=[...]`) into deduplicated non-`@entry` symbol names. */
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

/** @brief Parses a `-var-create` (`^done,name="var_...",...`) result record into @p out. */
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

/** @brief Parses a `-var-list-children` (`^done,numchild=...,children=[...]`) result record. */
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

/** @brief Parses a tokenized address evaluation record (`<token>^done,value="0x..."`). */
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
