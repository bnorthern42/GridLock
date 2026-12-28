/**
 * @file GdbOutputColorizer.cpp
 * @brief Implementation of linear-time ANSI SGR + semantic GDB console output colorization.
 */

#include "GdbOutputColorizer.hpp"

#include <QFont>
#include <QTextCursor>

#include "../../../core/text/AnsiColorParser.hpp"

namespace gridlock::ui {

namespace {

constexpr bool isHexDigit(QChar c) noexcept {
  const char16_t u = c.unicode();
  return (u >= u'0' && u <= u'9') || (u >= u'a' && u <= u'f') || (u >= u'A' && u <= u'F');
}

constexpr bool isIdentChar(QChar c) noexcept {
  const char16_t u = c.unicode();
  return (u >= u'a' && u <= u'z') || (u >= u'A' && u <= u'Z') || (u >= u'0' && u <= u'9') ||
         u == u'_' || u == u':' || u == u'.' || u == u'~';
}

QTextCharFormat makeFmt(const QTextCharFormat& base, const QColor& fg, bool bold = false) {
  QTextCharFormat f = base;
  if (fg.isValid()) f.setForeground(fg);
  if (bold) f.setFontWeight(QFont::DemiBold);
  return f;
}

bool isWholeLineError(QStringView trimmed) {
  return (trimmed.startsWith(u"[Rank ") && trimmed.contains(u" ERR]")) ||
         trimmed.startsWith(u"Error:", Qt::CaseInsensitive) ||
         trimmed.startsWith(u"Fatal", Qt::CaseInsensitive) ||
         trimmed.startsWith(u"Cannot ", Qt::CaseInsensitive) ||
         trimmed.startsWith(u"No symbol ", Qt::CaseInsensitive) ||
         trimmed.startsWith(u"Program received signal SIGSEGV") ||
         trimmed.startsWith(u"Program received signal SIGABRT") ||
         trimmed.startsWith(u"Program received signal SIGFPE") ||
         trimmed.startsWith(u"Program received signal SIGBUS") ||
         trimmed.startsWith(u"Program terminated with signal");
}

bool isWholeLineWarning(QStringView trimmed) {
  return trimmed.startsWith(u"warning:", Qt::CaseInsensitive) ||
         trimmed.startsWith(u"Warning:", Qt::CaseInsensitive);
}

struct CachedGdbSemanticColors {
  bool initialized = false;
  bool isDark = false;
  QString canvasHex;
  QString textHex;
  QString errorHex;
  QString warningHex;
  QString accentHex;
  QString infoHex;
  QString successHex;
  QColor textCol;
  QColor errCol;
  QColor warnCol;
  QColor accCol;
  QColor infoCol;
  QColor okCol;
  QColor fnCol;
};

const CachedGdbSemanticColors& resolveCachedGdbColors(
    const core::managers::ThemeManager::ThemePalette& pal) {
  thread_local CachedGdbSemanticColors cache;
  if (!cache.initialized || cache.isDark != pal.isDark || cache.canvasHex != pal.canvasHex ||
      cache.textHex != pal.textHex || cache.errorHex != pal.errorHex ||
      cache.warningHex != pal.warningHex || cache.accentHex != pal.accentHex ||
      cache.infoHex != pal.infoHex || cache.successHex != pal.successHex) {
    cache.initialized = true;
    cache.isDark = pal.isDark;
    cache.canvasHex = pal.canvasHex;
    cache.textHex = pal.textHex;
    cache.errorHex = pal.errorHex;
    cache.warningHex = pal.warningHex;
    cache.accentHex = pal.accentHex;
    cache.infoHex = pal.infoHex;
    cache.successHex = pal.successHex;
    const QColor bgRef(pal.canvasHex);
    cache.textCol = QColor(pal.textHex);
    cache.errCol = core::text::ensureContrastOnBackground(QColor(pal.errorHex), bgRef, pal.isDark, 4.5);
    cache.warnCol = core::text::ensureContrastOnBackground(QColor(pal.warningHex), bgRef, pal.isDark, 4.5);
    cache.accCol = core::text::ensureContrastOnBackground(QColor(pal.accentHex), bgRef, pal.isDark, 4.5);
    cache.infoCol = core::text::ensureContrastOnBackground(QColor(pal.infoHex), bgRef, pal.isDark, 4.5);
    cache.okCol = core::text::ensureContrastOnBackground(QColor(pal.successHex), bgRef, pal.isDark, 4.5);
    const auto semPal = core::managers::ThemeManager::semanticTokenPaletteForPolarity(pal.isDark);
    cache.fnCol = core::text::ensureContrastOnBackground(semPal.functionColor, bgRef, pal.isDark, 4.5);
  }
  return cache;
}

void appendSemanticGdbLine(QTextCursor& cursor,
                           QStringView line,
                           bool isErrorLine,
                           const core::managers::ThemeManager::ThemePalette& pal,
                           const QTextCharFormat& baseFormat) {
  const auto& c = resolveCachedGdbColors(pal);
  const QColor& textCol = c.textCol;
  const QColor& errCol = c.errCol;
  const QColor& warnCol = c.warnCol;
  const QColor& accCol = c.accCol;
  const QColor& infoCol = c.infoCol;
  const QColor& okCol = c.okCol;
  const QColor& fnCol = c.fnCol;

  const QTextCharFormat plainFmt = makeFmt(baseFormat, textCol, false);
  const QStringView trimmed = line.trimmed();
  if (isErrorLine || isWholeLineError(trimmed)) {
    cursor.insertText(line.toString(), makeFmt(baseFormat, errCol, true));
    return;
  }
  if (isWholeLineWarning(trimmed)) {
    cursor.insertText(line.toString(), makeFmt(baseFormat, warnCol, true));
    return;
  }

  const qsizetype n = line.size();
  qsizetype pos = 0;
  auto emitPlain = [&](qsizetype end) {
    if (end > pos) {
      cursor.insertText(line.mid(pos, end - pos).toString(), plainFmt);
      pos = end;
    }
  };

  // Optional leading prefix: `(gdb)`, `[Rank N]`, `[GDB IN Rank N]:`, `[GDB OUT Rank N]:`.
  qsizetype scan = 0;
  while (scan < n && line.at(scan).isSpace()) ++scan;
  if (line.mid(scan).startsWith(u"(gdb)")) {
    emitPlain(scan);
    cursor.insertText(line.mid(scan, 5).toString(), makeFmt(baseFormat, accCol, true));
    pos = scan + 5;
  } else if (scan < n && line.at(scan) == u'[') {
    const qsizetype close = line.indexOf(u']', scan + 1);
    if (close > scan && close - scan <= 32) {
      const QStringView tag = line.mid(scan, close - scan + 1);
      if (tag.startsWith(u"[Rank ") || tag.startsWith(u"[GDB IN ") || tag.startsWith(u"[GDB OUT ")) {
        emitPlain(scan);
        qsizetype tagEnd = close + 1;
        if (tagEnd < n && line.at(tagEnd) == u':') ++tagEnd;
        cursor.insertText(line.mid(scan, tagEnd - scan).toString(), makeFmt(baseFormat, accCol, true));
        pos = tagEnd;
      }
    }
  }

  // Re-check leading token after optional prefix (e.g., `#0`, `Breakpoint 1`, `$1 =`).
  qsizetype bodyStart = pos;
  while (bodyStart < n && line.at(bodyStart).isSpace()) ++bodyStart;

  bool isFrameHeader = false;
  if (bodyStart + 1 < n && line.at(bodyStart) == u'#' && line.at(bodyStart + 1).isDigit()) {
    qsizetype endDigits = bodyStart + 1;
    while (endDigits < n && line.at(endDigits).isDigit()) ++endDigits;
    emitPlain(bodyStart);
    cursor.insertText(line.mid(bodyStart, endDigits - bodyStart).toString(), makeFmt(baseFormat, accCol, true));
    pos = endDigits;
    isFrameHeader = true;
  } else {
    static constexpr QStringView kBpPrefixes[] = {
        u"Temporary breakpoint ",
        u"Hardware watchpoint ",
        u"Hardware read watchpoint ",
        u"Hardware access (read/write) watchpoint ",
        u"Breakpoint ",
        u"Watchpoint ",
        u"Catchpoint ",
    };
    for (QStringView pref : kBpPrefixes) {
      if (line.mid(bodyStart).startsWith(pref)) {
        qsizetype end = bodyStart + pref.size();
        while (end < n && line.at(end).isDigit()) ++end;
        emitPlain(bodyStart);
        cursor.insertText(line.mid(bodyStart, end - bodyStart).toString(), makeFmt(baseFormat, warnCol, true));
        pos = end;
        break;
      }
    }
  }

  // Linear single-pass scan over the rest of the line for addresses, `$N =`, frame functions, `at file:line`, and strings.
  qsizetype i = pos;
  bool highlightedFrameFunc = false;
  while (i < n) {
    const QChar ch = line.at(i);

    // Hex address: `0x[0-9a-fA-F]+`
    if (ch == u'0' && i + 2 < n && (line.at(i + 1) == u'x' || line.at(i + 1) == u'X') &&
        isHexDigit(line.at(i + 2)) && (i == 0 || !isIdentChar(line.at(i - 1)))) {
      emitPlain(i);
      qsizetype end = i + 2;
      while (end < n && isHexDigit(line.at(end))) ++end;
      cursor.insertText(line.mid(i, end - i).toString(), makeFmt(baseFormat, infoCol, false));
      pos = i = end;
      continue;
    }

    // GDB value history `$1 =`
    if (ch == u'$' && i + 1 < n && line.at(i + 1).isDigit() &&
        (i == 0 || line.at(i - 1).isSpace())) {
      qsizetype end = i + 1;
      while (end < n && line.at(end).isDigit()) ++end;
      qsizetype eq = end;
      while (eq < n && line.at(eq) == u' ') ++eq;
      if (eq < n && line.at(eq) == u'=') {
        emitPlain(i);
        cursor.insertText(line.mid(i, eq + 1 - i).toString(), makeFmt(baseFormat, okCol, true));
        pos = i = eq + 1;
        continue;
      }
    }

    // Double-quoted string literal
    if (ch == u'"') {
      emitPlain(i);
      qsizetype end = i + 1;
      bool escaped = false;
      while (end < n) {
        if (escaped) {
          escaped = false;
        } else if (line.at(end) == u'\\') {
          escaped = true;
        } else if (line.at(end) == u'"') {
          ++end;
          break;
        }
        ++end;
      }
      cursor.insertText(line.mid(i, end - i).toString(), makeFmt(baseFormat, okCol, false));
      pos = i = end;
      continue;
    }

    // Frame header: highlight function name (before `(` or ` at `) and `at file:line` location.
    if (isFrameHeader) {
      if (!highlightedFrameFunc && ch.isLetter() && (i == 0 || line.at(i - 1).isSpace())) {
        qsizetype end = i;
        while (end < n && isIdentChar(line.at(end))) ++end;
        const QStringView ident = line.mid(i, end - i);
        if (ident != u"in" && ident != u"at" && ident != u"from") {
          emitPlain(i);
          cursor.insertText(ident.toString(), makeFmt(baseFormat, fnCol, true));
          pos = i = end;
          highlightedFrameFunc = true;
          continue;
        }
      }
      if (line.mid(i).startsWith(u" at ") && i + 4 < n) {
        emitPlain(i + 4);
        qsizetype end = i + 4;
        while (end < n && !line.at(end).isSpace()) ++end;
        cursor.insertText(line.mid(i + 4, end - (i + 4)).toString(), makeFmt(baseFormat, infoCol, false));
        pos = i = end;
        continue;
      }
    }

    ++i;
  }

  emitPlain(n);
}

}  // namespace

void appendColorizedGdbText(QTextCursor& cursor,
                            QStringView text,
                            bool colorize,
                            bool isErrorLine,
                            const core::managers::ThemeManager::ThemePalette& pal,
                            const QTextCharFormat& baseFormat) {
  if (text.isEmpty()) return;
  if (!colorize) {
    core::text::appendAnsiFormattedText(cursor, text, false, pal, baseFormat);
    return;
  }

  const QTextCharFormat plainBase = [&]() {
    QTextCharFormat f = baseFormat;
    if (!f.hasProperty(QTextFormat::ForegroundBrush)) {
      f.setForeground(QColor(pal.textHex));
    }
    return f;
  }();

  const qsizetype n = text.size();
  qsizetype lineStart = 0;
  while (lineStart <= n) {
    const qsizetype nl = text.indexOf(u'\n', lineStart);
    const qsizetype lineEnd = (nl >= 0) ? nl : n;
    const QStringView line = text.mid(lineStart, lineEnd - lineStart);
    if (!line.isEmpty()) {
      if (line.contains(QChar(0x1Bu))) {
        core::text::appendAnsiFormattedText(cursor, line, true, pal, plainBase);
      } else {
        appendSemanticGdbLine(cursor, line, isErrorLine, pal, plainBase);
      }
    }
    if (nl < 0) break;
    cursor.insertText(QStringLiteral("\n"), plainBase);
    lineStart = nl + 1;
  }
}

}  // namespace gridlock::ui
