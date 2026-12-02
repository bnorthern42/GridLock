/**
 * @file SourceCodeEditingHelpers.cpp
 * @brief Implementation of smart auto-indent, delimiter auto-closing, and balanced bracket highlighting.
 */

#include "SourceCodeEditingHelpers.hpp"

#include <algorithm>

#include <QColor>
#include <QKeyEvent>
#include <QRegularExpression>
#include <QTextBlock>
#include <QTextCursor>

namespace gridlock::ui {
namespace {

bool isOpeningDelimiter(QChar ch) noexcept {
  return ch == QLatin1Char('(') || ch == QLatin1Char('[') || ch == QLatin1Char('{');
}

bool isClosingDelimiter(QChar ch) noexcept {
  return ch == QLatin1Char(')') || ch == QLatin1Char(']') || ch == QLatin1Char('}');
}

QChar matchingDelimiterFor(QChar ch) noexcept {
  switch (ch.unicode()) {
    case '(': return QLatin1Char(')');
    case '[': return QLatin1Char(']');
    case '{': return QLatin1Char('}');
    case ')': return QLatin1Char('(');
    case ']': return QLatin1Char('[');
    case '}': return QLatin1Char('{');
    case '"': return QLatin1Char('"');
    case '\'': return QLatin1Char('\'');
    default: return QChar();
  }
}

bool isAutoPaired(QChar prev, QChar next) noexcept {
  return (prev == QLatin1Char('(') && next == QLatin1Char(')')) ||
         (prev == QLatin1Char('[') && next == QLatin1Char(']')) ||
         (prev == QLatin1Char('{') && next == QLatin1Char('}')) ||
         (prev == QLatin1Char('"') && next == QLatin1Char('"')) ||
         (prev == QLatin1Char('\'') && next == QLatin1Char('\''));
}

bool isInsideFortranComment(const QString& lineText, int col) {
  bool inSingle = false;
  bool inDouble = false;
  const int limit = std::min(col, static_cast<int>(lineText.size()));
  for (int i = 0; i < limit; ++i) {
    const QChar c = lineText.at(i);
    if (c == QLatin1Char('\'') && !inDouble) {
      inSingle = !inSingle;
    } else if (c == QLatin1Char('"') && !inSingle) {
      inDouble = !inDouble;
    } else if (c == QLatin1Char('!') && !inSingle && !inDouble) {
      return true;
    }
  }
  return false;
}

bool shouldIndentFortranLine(const QString& rawLeft) {
  QString stripped;
  stripped.reserve(rawLeft.size());
  bool inSingle = false;
  bool inDouble = false;
  for (QChar c : rawLeft) {
    if (c == QLatin1Char('\'') && !inDouble) inSingle = !inSingle;
    else if (c == QLatin1Char('"') && !inSingle) inDouble = !inDouble;
    else if (c == QLatin1Char('!') && !inSingle && !inDouble) break;
    stripped.append(c);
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

bool SourceCodeEditingHelpers::handleSmartReturn(QPlainTextEdit* editor, bool isFortran, int indentWidth) {
  if (!editor || !editor->document() || editor->isReadOnly()) return false;

  QTextCursor cur = editor->textCursor();
  const int safeIndent = std::clamp(indentWidth, 1, 16);
  const QString unitIndent(safeIndent, QLatin1Char(' '));

  cur.beginEditBlock();
  if (cur.hasSelection()) {
    cur.removeSelectedText();
  }

  const QTextBlock block = cur.block();
  const QString lineText = block.text();
  const int col = std::clamp(cur.positionInBlock(), 0, static_cast<int>(lineText.size()));

  int wsLen = 0;
  while (wsLen < lineText.size() && (lineText.at(wsLen) == QLatin1Char(' ') || lineText.at(wsLen) == QLatin1Char('\t'))) {
    ++wsLen;
  }
  const QString baseIndent = lineText.left(wsLen);
  const QString leftTrimmed = lineText.left(col).trimmed();
  const QString rightTrimmed = lineText.mid(col).trimmed();

  if (!isFortran && leftTrimmed.endsWith(QLatin1Char('{')) && rightTrimmed.startsWith(QLatin1Char('}'))) {
    const QString inner = baseIndent + unitIndent;
    cur.insertText(QLatin1Char('\n') + inner + QLatin1Char('\n') + baseIndent);
    cur.movePosition(QTextCursor::Up);
    cur.movePosition(QTextCursor::EndOfLine);
    cur.endEditBlock();
    editor->setTextCursor(cur);
    editor->ensureCursorVisible();
    return true;
  }

  const bool increase = isFortran
                            ? shouldIndentFortranLine(lineText.left(col))
                            : (leftTrimmed.endsWith(QLatin1Char('{')) || leftTrimmed.endsWith(QLatin1Char(':')));
  cur.insertText(QLatin1Char('\n') + baseIndent + (increase ? unitIndent : QString()));
  cur.endEditBlock();
  editor->setTextCursor(cur);
  editor->ensureCursorVisible();
  return true;
}

bool SourceCodeEditingHelpers::handleAutoCloseKey(QPlainTextEdit* editor, const QKeyEvent* event, bool isFortran) {
  if (!editor || !event || !editor->document() || editor->isReadOnly()) return false;
  const Qt::KeyboardModifiers badMods =
      event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
  if (badMods != Qt::NoModifier) return false;
  const QString txt = event->text();
  if (txt.size() != 1) return false;

  const QChar ch = txt.at(0);
  QTextCursor cur = editor->textCursor();
  if (cur.hasSelection()) return false;

  const QTextDocument* doc = editor->document();
  const int pos = cur.position();
  const QChar nextChar = (pos >= 0 && pos < doc->characterCount() - 1) ? doc->characterAt(pos) : QChar();
  const QChar prevChar = (pos > 0) ? doc->characterAt(pos - 1) : QChar();

  // Skip over an immediately following closing delimiter or matching quote.
  if ((isClosingDelimiter(ch) || ch == QLatin1Char('"') || ch == QLatin1Char('\'')) && nextChar == ch) {
    if (prevChar == QLatin1Char('\\')) return false;
    cur.movePosition(QTextCursor::Right);
    editor->setTextCursor(cur);
    return true;
  }

  const bool isOpen = isOpeningDelimiter(ch) || ch == QLatin1Char('"') || ch == QLatin1Char('\'');
  if (!isOpen) return false;

  if (ch == QLatin1Char('\'')) {
    if (isFortran && isInsideFortranComment(cur.block().text(), cur.positionInBlock())) {
      return false;
    }
    if (!isFortran && (prevChar.isLetterOrNumber() || prevChar == QLatin1Char('_'))) {
      return false;
    }
  }
  if ((ch == QLatin1Char('"') || ch == QLatin1Char('\'')) && prevChar == QLatin1Char('\\')) {
    return false;
  }

  const QChar closing = matchingDelimiterFor(ch);
  if (closing.isNull()) return false;

  cur.beginEditBlock();
  cur.insertText(QString(ch) + QString(closing));
  cur.movePosition(QTextCursor::Left);
  cur.endEditBlock();
  editor->setTextCursor(cur);
  return true;
}

bool SourceCodeEditingHelpers::handlePairedBackspace(QPlainTextEdit* editor) {
  if (!editor || !editor->document() || editor->isReadOnly()) return false;
  QTextCursor cur = editor->textCursor();
  if (cur.hasSelection()) return false;

  const QTextDocument* doc = editor->document();
  const int pos = cur.position();
  if (pos <= 0 || pos >= doc->characterCount() - 1) return false;

  const QChar prev = doc->characterAt(pos - 1);
  const QChar next = doc->characterAt(pos);
  if (!isAutoPaired(prev, next)) return false;

  cur.beginEditBlock();
  cur.deletePreviousChar();
  cur.deleteChar();
  cur.endEditBlock();
  editor->setTextCursor(cur);
  return true;
}

BracketMatchResult SourceCodeEditingHelpers::findMatchingBracket(const QTextDocument* doc, int cursorPos, bool isFortran) {
  BracketMatchResult res;
  if (!doc) return res;
  const int totalChars = doc->characterCount();
  if (totalChars <= 1) return res;

  auto bracketAt = [&](int p) -> QChar {
    if (p < 0 || p >= totalChars - 1) return QChar();
    const QChar c = doc->characterAt(p);
    return (isOpeningDelimiter(c) || isClosingDelimiter(c)) ? c : QChar();
  };

  int anchorPos = -1;
  QChar anchorChar = bracketAt(cursorPos);
  if (!anchorChar.isNull()) {
    anchorPos = cursorPos;
  } else {
    anchorChar = bracketAt(cursorPos - 1);
    if (!anchorChar.isNull()) anchorPos = cursorPos - 1;
  }
  if (anchorPos < 0) return res;

  const QChar targetChar = matchingDelimiterFor(anchorChar);
  const bool forward = isOpeningDelimiter(anchorChar);
  const QString text = doc->toPlainText();
  if (anchorPos >= text.size()) return res;

  auto isCommentOrStringAt = [&](int idx) -> bool {
    // Simple local line scan for string literals and line comments.
    int lineStart = text.lastIndexOf(QLatin1Char('\n'), idx);
    lineStart = (lineStart < 0) ? 0 : lineStart + 1;
    bool inSingle = false;
    bool inDouble = false;
    for (int i = lineStart; i <= idx && i < text.size(); ++i) {
      const QChar c = text.at(i);
      const QChar prev = (i > lineStart) ? text.at(i - 1) : QChar();
      if (c == QLatin1Char('"') && !inSingle && prev != QLatin1Char('\\')) {
        if (i == idx) return true;
        inDouble = !inDouble;
      } else if (c == QLatin1Char('\'') && !inDouble && prev != QLatin1Char('\\')) {
        if (i == idx) return true;
        inSingle = !inSingle;
      } else if (!inSingle && !inDouble) {
        if (isFortran && c == QLatin1Char('!')) return true;
        if (!isFortran && c == QLatin1Char('/') && i + 1 < text.size() && text.at(i + 1) == QLatin1Char('/')) {
          return true;
        }
      }
    }
    return inSingle || inDouble;
  };

  if (isCommentOrStringAt(anchorPos)) return res;

  int depth = 1;
  if (forward) {
    for (int i = anchorPos + 1; i < text.size(); ++i) {
      const QChar c = text.at(i);
      if (c != anchorChar && c != targetChar) continue;
      if (isCommentOrStringAt(i)) continue;
      if (c == anchorChar) ++depth;
      else if (c == targetChar) --depth;
      if (depth == 0) {
        res.openPos = anchorPos;
        res.closePos = i;
        return res;
      }
    }
  } else {
    for (int i = anchorPos - 1; i >= 0; --i) {
      const QChar c = text.at(i);
      if (c != anchorChar && c != targetChar) continue;
      if (isCommentOrStringAt(i)) continue;
      if (c == anchorChar) ++depth;
      else if (c == targetChar) --depth;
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

QList<QTextEdit::ExtraSelection> SourceCodeEditingHelpers::bracketSelections(
    const QTextDocument* doc,
    int cursorPos,
    bool isFortran,
    const core::managers::ThemeManager::ThemePalette& palette,
    bool* hasUnmatchedOut) {
  QList<QTextEdit::ExtraSelection> out;
  const BracketMatchResult m = findMatchingBracket(doc, cursorPos, isFortran);
  if (hasUnmatchedOut) *hasUnmatchedOut = m.hasUnmatched();
  if (!doc) return out;

  auto makeSel = [&](int pos, const QColor& bg, const QColor& fg) {
    QTextEdit::ExtraSelection sel;
    QTextCursor c(const_cast<QTextDocument*>(doc));
    c.setPosition(pos);
    c.setPosition(pos + 1, QTextCursor::KeepAnchor);
    sel.cursor = c;
    sel.format.setBackground(bg);
    sel.format.setForeground(fg);
    sel.format.setFontWeight(QFont::Bold);
    return sel;
  };

  if (m.hasMatch()) {
    QColor bg(palette.accentHex);
    bg.setAlpha(palette.isDark ? 70 : 55);
    const QColor fg(palette.accentHex);
    out.append(makeSel(m.openPos, bg, fg));
    out.append(makeSel(m.closePos, bg, fg));
  } else if (m.hasUnmatched()) {
    QColor bg(palette.errorBgHex.isEmpty() ? palette.errorHex : palette.errorBgHex);
    bg.setAlpha(palette.isDark ? 120 : 85);
    const QColor fg(palette.errorHex);
    out.append(makeSel(m.unmatchedPos, bg, fg));
  }
  return out;
}

}  // namespace gridlock::ui
