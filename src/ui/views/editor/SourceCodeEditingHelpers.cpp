/**
 * @file SourceCodeEditingHelpers.cpp
 * @brief Implementation of smart auto-indent, delimiter auto-closing, and balanced bracket highlighting
 *        backed by `core::editor::BufferEngine`.
 */

#include "SourceCodeEditingHelpers.hpp"

#include <algorithm>
#include <string>

#include <QColor>
#include <QKeyEvent>
#include <QRegularExpression>

namespace gridlock::ui {
namespace {

bool isOpeningDelimiter(char ch) noexcept { return ch == '(' || ch == '[' || ch == '{'; }
bool isClosingDelimiter(char ch) noexcept { return ch == ')' || ch == ']' || ch == '}'; }

char matchingDelimiterChar(char ch) noexcept {
  switch (ch) {
    case '(': return ')';
    case '[': return ']';
    case '{': return '}';
    case ')': return '(';
    case ']': return '[';
    case '}': return '{';
    case '"': return '"';
    case '\'': return '\'';
    default: return '\0';
  }
}

bool isAutoPaired(char prev, char next) noexcept {
  return (prev == '(' && next == ')') || (prev == '[' && next == ']') ||
         (prev == '{' && next == '}') || (prev == '"' && next == '"') ||
         (prev == '\'' && next == '\'');
}

bool isInsideFortranComment(const QString& lineText, int col) {
  bool inSingle = false, inDouble = false;
  const int limit = (std::min)(col, static_cast<int>(lineText.size()));
  for (int i = 0; i < limit; ++i) {
    const char16_t c = lineText.at(i).unicode();
    if (c == u'\'' && !inDouble) inSingle = !inSingle;
    else if (c == u'"' && !inSingle) inDouble = !inDouble;
    else if (c == u'!' && !inSingle && !inDouble) return true;
  }
  return false;
}

bool shouldIndentFortranLine(const QString& rawLeft) {
  QString stripped;
  stripped.reserve(rawLeft.size());
  bool inSingle = false, inDouble = false;
  for (qsizetype i = 0; i < rawLeft.size(); ++i) {
    const char16_t c = rawLeft.at(i).unicode();
    if (c == u'\'' && !inDouble) inSingle = !inSingle;
    else if (c == u'"' && !inSingle) inDouble = !inDouble;
    else if (c == u'!' && !inSingle && !inDouble) break;
    stripped.append(QChar(c));
  }
  const QString low = stripped.trimmed().toLower();
  if (low.isEmpty()) return false;
  static const QRegularExpression blockStartRe(QStringLiteral(
      "^(?:(?:recursive|pure|elemental|impure)\\s+)*(?:program|subroutine|function)\\b"
      "|^module\\s+(?!procedure\\b)\\w+"
      "|^do(?:\\s+.*)?$"
      "|^select\\s+case\\b"
      "|^case\\b"
      "|^else(?:\\s+if\\b.*\\bthen)?$"
      "|^contains$"
      "|^if\\b.*\\bthen$"));
  return blockStartRe.match(low).hasMatch();
}

}  // namespace

bool SourceCodeEditingHelpers::handleSmartReturn(core::editor::BufferEngine& engine,
                                                 bool isFortran,
                                                 int indentWidth) {
  if (engine.selections().is_multi_cursor()) {
    engine.newline_with_autoindent();
    return true;
  }

  const auto prim = engine.selections().primary();
  const int safeIndent = std::clamp(indentWidth, 1, 16);
  const std::string unitIndent(static_cast<size_t>(safeIndent), ' ');

  const auto startPt = engine.offset_to_point(prim.start_byte());
  const auto lr = engine.line_range(startPt.line);
  const std::string lineUtf8 = engine.line_text(startPt.line);
  const size_t colByte = (std::min)(prim.start_byte() - lr.start_byte, lineUtf8.size());
  const size_t endColByte =
      (engine.offset_to_point(prim.end_byte()).line == startPt.line)
          ? (std::min)(prim.end_byte() - lr.start_byte, lineUtf8.size())
          : lineUtf8.size();

  size_t wsLen = 0;
  while (wsLen < lineUtf8.size() && (lineUtf8[wsLen] == ' ' || lineUtf8[wsLen] == '\t')) ++wsLen;
  const std::string baseIndent = lineUtf8.substr(0, wsLen);
  const QString leftQ = QString::fromUtf8(lineUtf8.data(), static_cast<qsizetype>(colByte));
  const QString leftTrim = leftQ.trimmed();
  const QString rightTrim =
      QString::fromUtf8(lineUtf8.data() + endColByte,
                        static_cast<qsizetype>(lineUtf8.size() - endColByte))
          .trimmed();

  engine.begin_undo_group();
  if (!isFortran && leftTrim.endsWith(QLatin1Char('{')) && rightTrim.startsWith(QLatin1Char('}'))) {
    const std::string inner = baseIndent + unitIndent;
    const std::string rep = "\n" + inner + "\n" + baseIndent;
    engine.replace_range(prim.start_byte(), prim.byte_length(), rep);
    engine.set_cursor(prim.start_byte() + 1 + inner.size());
    engine.end_undo_group();
    return true;
  }

  const bool increase =
      isFortran ? shouldIndentFortranLine(leftQ)
                : (leftTrim.endsWith(QLatin1Char('{')) || leftTrim.endsWith(QLatin1Char(':')));
  const std::string rep = "\n" + baseIndent + (increase ? unitIndent : std::string{});
  engine.replace_range(prim.start_byte(), prim.byte_length(), rep);
  engine.set_cursor(prim.start_byte() + rep.size());
  engine.end_undo_group();
  return true;
}

bool SourceCodeEditingHelpers::handleAutoCloseKey(core::editor::BufferEngine& engine,
                                                  const QKeyEvent* event,
                                                  bool isFortran) {
  if (!event || engine.selections().is_multi_cursor()) return false;
  const Qt::KeyboardModifiers badMods =
      event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
  if (badMods != Qt::NoModifier) return false;
  const QString txt = event->text();
  if (txt.size() != 1 || txt.at(0).unicode() >= 0x80u) return false;

  const auto prim = engine.selections().primary();
  if (!prim.is_caret()) return false;

  const char ch = static_cast<char>(txt.at(0).unicode());
  const size_t pos = prim.active_byte;
  const size_t total = engine.byte_length();
  const char nextChar = (pos < total) ? engine.piece_table().byte_at(pos) : '\0';
  const char prevChar = (pos > 0) ? engine.piece_table().byte_at(pos - 1) : '\0';

  if ((isClosingDelimiter(ch) || ch == '"' || ch == '\'') && nextChar == ch) {
    if (prevChar == '\\') return false;
    engine.set_cursor(pos + 1);
    return true;
  }

  if (!(isOpeningDelimiter(ch) || ch == '"' || ch == '\'')) return false;
  if (ch == '\'') {
    const auto pt = engine.offset_to_point(pos);
    const QString lineQ = QString::fromStdString(engine.line_text(pt.line));
    if (isFortran && isInsideFortranComment(lineQ, static_cast<int>(pt.column))) return false;
    if (!isFortran && (QChar::fromLatin1(prevChar).isLetterOrNumber() || prevChar == '_')) {
      return false;
    }
  }
  if ((ch == '"' || ch == '\'') && prevChar == '\\') return false;

  const char closing = matchingDelimiterChar(ch);
  if (closing == '\0') return false;

  const char pairStr[3] = {ch, closing, '\0'};
  engine.begin_undo_group();
  engine.insert_text(std::string_view(pairStr, 2));
  engine.set_cursor(pos + 1);
  engine.end_undo_group();
  return true;
}

bool SourceCodeEditingHelpers::handlePairedBackspace(core::editor::BufferEngine& engine) {
  if (engine.selections().is_multi_cursor()) return false;
  const auto prim = engine.selections().primary();
  if (!prim.is_caret()) return false;

  const size_t pos = prim.active_byte;
  if (pos == 0 || pos >= engine.byte_length()) return false;
  const char prev = engine.piece_table().byte_at(pos - 1);
  const char next = engine.piece_table().byte_at(pos);
  if (!isAutoPaired(prev, next)) return false;

  engine.begin_undo_group();
  engine.replace_range(pos - 1, 2, "");
  engine.set_cursor(pos - 1);
  engine.end_undo_group();
  return true;
}

BracketMatchResult SourceCodeEditingHelpers::findMatchingBracket(
    const core::editor::BufferEngine& engine,
    size_t byteOffset,
    bool isFortran) {
  BracketMatchResult res;
  const size_t totalBytes = engine.byte_length();
  if (totalBytes == 0) return res;
  const auto& pt = engine.piece_table();
  const size_t clampedOffset = (std::min)(byteOffset, totalBytes);
  auto probeDelimiter = [&](size_t pos) -> char {
    if (pos >= totalBytes) return '\0';
    const unsigned char u = static_cast<unsigned char>(pt.byte_at(pos));
    if (u >= 0x80u) return '\0';
    const char c = static_cast<char>(u);
    return (isOpeningDelimiter(c) || isClosingDelimiter(c)) ? c : '\0';
  };

  int anchorPos = -1;
  char anchorChar = probeDelimiter(clampedOffset);
  if (anchorChar != '\0') {
    anchorPos = static_cast<int>(clampedOffset);
  } else if (clampedOffset > 0 && (anchorChar = probeDelimiter(clampedOffset - 1)) != '\0') {
    anchorPos = static_cast<int>(clampedOffset - 1);
  }
  if (anchorPos < 0) return res;

  const std::string text = engine.text();
  const int n = static_cast<int>(text.size());
  if (anchorPos >= n) return res;

  const char targetChar = matchingDelimiterChar(anchorChar);
  const bool forward = isOpeningDelimiter(anchorChar);

  auto isCommentOrStringAt = [&](int idx) -> bool {
    int lineStart = idx;
    while (lineStart > 0 && text[static_cast<size_t>(lineStart - 1)] != '\n') --lineStart;
    bool inSingle = false, inDouble = false;
    for (int i = lineStart; i <= idx && i < n; ++i) {
      const char c = text[static_cast<size_t>(i)];
      const char prev = (i > lineStart) ? text[static_cast<size_t>(i - 1)] : '\0';
      if (c == '"' && !inSingle && prev != '\\') {
        if (i == idx) return true;
        inDouble = !inDouble;
      } else if (c == '\'' && !inDouble && prev != '\\') {
        if (i == idx) return true;
        inSingle = !inSingle;
      } else if (!inSingle && !inDouble) {
        if (isFortran && c == '!') return true;
        if (!isFortran && c == '/' && i + 1 < n && text[static_cast<size_t>(i) + 1u] == '/') {
          return true;
        }
      }
    }
    return inSingle || inDouble;
  };
  if (isCommentOrStringAt(anchorPos)) return res;

  int depth = 1;
  if (forward) {
    for (int i = anchorPos + 1; i < n; ++i) {
      const char c = text[static_cast<size_t>(i)];
      if ((c != anchorChar && c != targetChar) || isCommentOrStringAt(i)) continue;
      depth += (c == anchorChar) ? 1 : -1;
      if (depth == 0) {
        res.openPos = anchorPos;
        res.closePos = i;
        return res;
      }
    }
  } else {
    for (int i = anchorPos - 1; i >= 0; --i) {
      const char c = text[static_cast<size_t>(i)];
      if ((c != anchorChar && c != targetChar) || isCommentOrStringAt(i)) continue;
      depth += (c == anchorChar) ? 1 : -1;
      if (depth == 0) {
        res.openPos = i;
        res.closePos = anchorPos;
        return res;
      }
    }
  }
  res.unmatchedPos = anchorPos;
  return res;
}

}  // namespace gridlock::ui
