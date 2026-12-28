/**
 * @file AnsiColorParser.cpp
 * @brief Linear-time ANSI SGR escape sequence parser, stripper, and ThemeManager-aware QTextCharFormat renderer.
 */

#include "AnsiColorParser.hpp"

#include <algorithm>
#include <cmath>

#include <QFont>
#include <QTextCursor>

namespace gridlock::core::text {

namespace {

constexpr bool isCsiFinalByte(char16_t c) noexcept { return c >= 0x40u && c <= 0x7Eu; }

constexpr bool isCsiParamOrInterByte(char16_t c) noexcept { return c >= 0x20u && c <= 0x3Fu; }

constexpr bool isSafeWhitespace(char16_t c) noexcept { return c == u'\t' || c == u'\n' || c == u'\r'; }

qsizetype consumeOscOrStringEscape(QStringView raw, qsizetype startAfterIntroducer) noexcept {
  const qsizetype n = raw.size();
  qsizetype i = startAfterIntroducer;
  while (i < n) {
    const char16_t c = raw.at(i).unicode();
    if (c == 0x07u) {
      return i + 1;  // BEL terminator
    }
    if (c == 0x1Bu && i + 1 < n && raw.at(i + 1).unicode() == u'\\') {
      return i + 2;  // ST terminator (ESC \)
    }
    ++i;
  }
  return n;
}

QColor xterm256ToRgb(uint8_t idx) noexcept {
  if (idx >= 16 && idx <= 231) {
    const int v = static_cast<int>(idx) - 16;
    const int r = v / 36;
    const int g = (v / 6) % 6;
    const int b = v % 6;
    auto comp = [](int c) noexcept -> int { return (c == 0) ? 0 : (55 + c * 40); };
    return QColor(comp(r), comp(g), comp(b));
  }
  if (idx >= 232) {
    const int level = 8 + (static_cast<int>(idx) - 232) * 10;
    return QColor(level, level, level);
  }
  return QColor();
}

QColor resolveIndexed16(uint8_t idx,
                        const managers::ThemeManager::ThemePalette& pal,
                        bool isForeground) {
  const bool dark = pal.isDark;
  const QColor bgRef(pal.canvasHex);
  const QColor textRef(pal.textHex);
  const QColor mutedRef(pal.mutedTextHex);
  const QColor errRef(pal.errorHex);
  const QColor okRef(pal.successHex);
  const QColor warnRef(pal.warningHex);
  const QColor accRef(pal.accentHex);
  const QColor infoRef(pal.infoHex);
  const QColor magentaStd = dark ? QColor(0xC0, 0x84, 0xFC) : QColor(0x8B, 0x2F, 0xC9);
  const QColor magentaBright = dark ? QColor(0xD8, 0xB4, 0xFE) : QColor(0x7E, 0x22, 0xCE);

  auto liftBright = [dark](const QColor& c) -> QColor {
    if (!c.isValid()) return c;
    return dark ? c.lighter(115) : c.darker(112);
  };

  QColor resolved;
  switch (idx & 0x0Fu) {
    case 0:  // Black
      resolved = isForeground ? (dark ? mutedRef : textRef) : QColor(pal.headerHex);
      break;
    case 1:  // Red
      resolved = errRef;
      break;
    case 2:  // Green
      resolved = okRef;
      break;
    case 3:  // Yellow
      resolved = warnRef;
      break;
    case 4:  // Blue
      resolved = accRef;
      break;
    case 5:  // Magenta
      resolved = magentaStd;
      break;
    case 6:  // Cyan
      resolved = infoRef;
      break;
    case 7:  // White
      resolved = isForeground ? textRef : QColor(pal.surfaceHex);
      break;
    case 8:  // Bright Black (Gray)
      resolved = mutedRef;
      break;
    case 9:  // Bright Red
      resolved = liftBright(errRef);
      break;
    case 10:  // Bright Green
      resolved = liftBright(okRef);
      break;
    case 11:  // Bright Yellow
      resolved = liftBright(warnRef);
      break;
    case 12:  // Bright Blue
      resolved = liftBright(accRef);
      break;
    case 13:  // Bright Magenta
      resolved = magentaBright;
      break;
    case 14:  // Bright Cyan
      resolved = liftBright(infoRef);
      break;
    case 15:  // Bright White
    default:
      resolved = isForeground ? textRef : QColor(pal.surfaceHex);
      break;
  }

  if (isForeground && resolved.isValid() && bgRef.isValid()) {
    return ensureContrastOnBackground(resolved, bgRef, dark, 4.5);
  }
  return resolved;
}

void applySgrParameters(QStringView params, AnsiStyle& style) {
  if (params.isEmpty()) {
    style.reset();
    return;
  }

  // Parse semicolon- or colon-delimited integer parameters without heap-heavy regexes.
  QVector<int> codes;
  codes.reserve(8);
  int current = 0;
  bool hasDigit = false;
  for (qsizetype i = 0; i < params.size(); ++i) {
    const char16_t ch = params.at(i).unicode();
    if (ch >= u'0' && ch <= u'9') {
      if (current < 100000) current = current * 10 + static_cast<int>(ch - u'0');
      hasDigit = true;
    } else if (ch == u';' || ch == u':') {
      codes.append(hasDigit ? current : 0);
      current = 0;
      hasDigit = false;
    } else {
      // Ignore private/unknown parameter bytes cleanly.
      return;
    }
  }
  codes.append(hasDigit ? current : 0);

  for (int i = 0; i < codes.size(); ++i) {
    const int code = codes.at(i);
    if (code == 0) {
      style.reset();
    } else if (code == 1) {
      style.bold = true;
    } else if (code == 2) {
      style.dim = true;
    } else if (code == 3) {
      style.italic = true;
    } else if (code == 4) {
      style.underline = true;
    } else if (code == 7) {
      style.inverse = true;
    } else if (code == 9) {
      style.strikeout = true;
    } else if (code == 21 || code == 22) {
      style.bold = false;
      style.dim = false;
    } else if (code == 23) {
      style.italic = false;
    } else if (code == 24) {
      style.underline = false;
    } else if (code == 27) {
      style.inverse = false;
    } else if (code == 29) {
      style.strikeout = false;
    } else if (code >= 30 && code <= 37) {
      style.fg = {AnsiColorSpec::Kind::Indexed16, static_cast<uint8_t>(code - 30), 0, 0, 0};
    } else if (code == 39) {
      style.fg = {};
    } else if (code >= 40 && code <= 47) {
      style.bg = {AnsiColorSpec::Kind::Indexed16, static_cast<uint8_t>(code - 40), 0, 0, 0};
    } else if (code == 49) {
      style.bg = {};
    } else if (code >= 90 && code <= 97) {
      style.fg = {AnsiColorSpec::Kind::Indexed16, static_cast<uint8_t>(8 + (code - 90)), 0, 0, 0};
    } else if (code >= 100 && code <= 107) {
      style.bg = {AnsiColorSpec::Kind::Indexed16, static_cast<uint8_t>(8 + (code - 100)), 0, 0, 0};
    } else if (code == 38 || code == 48) {
      const bool isFg = (code == 38);
      if (i + 1 >= codes.size()) break;
      const int mode = codes.at(i + 1);
      if (mode == 5 && i + 2 < codes.size()) {
        const uint8_t idx = static_cast<uint8_t>(std::clamp(codes.at(i + 2), 0, 255));
        const AnsiColorSpec spec{AnsiColorSpec::Kind::Indexed256, idx, 0, 0, 0};
        if (isFg) style.fg = spec;
        else style.bg = spec;
        i += 2;
      } else if (mode == 2) {
        // Handle both standard `38;2;r;g;b` and ITU T.416 `38:2:cs:r:g:b`.
        int rgbStart = i + 2;
        if (rgbStart + 3 < codes.size() && params.contains(u':') && codes.at(rgbStart) == 0) {
          ++rgbStart;
        }
        if (rgbStart + 2 < codes.size()) {
          const uint8_t r = static_cast<uint8_t>(std::clamp(codes.at(rgbStart), 0, 255));
          const uint8_t g = static_cast<uint8_t>(std::clamp(codes.at(rgbStart + 1), 0, 255));
          const uint8_t b = static_cast<uint8_t>(std::clamp(codes.at(rgbStart + 2), 0, 255));
          const AnsiColorSpec spec{AnsiColorSpec::Kind::Rgb, 0, r, g, b};
          if (isFg) style.fg = spec;
          else style.bg = spec;
          i = rgbStart + 2;
        }
      }
    }
  }
}

}  // namespace

QString stripAnsi(QStringView raw) {
  QString out;
  out.reserve(raw.size());
  const qsizetype n = raw.size();
  for (qsizetype i = 0; i < n; ++i) {
    const char16_t u = raw.at(i).unicode();
    if (u == 0x1Bu) {
      if (i + 1 >= n) break;
      const char16_t next = raw.at(i + 1).unicode();
      if (next == u'[') {
        i += 2;
        while (i < n && !isCsiFinalByte(raw.at(i).unicode())) ++i;
        continue;
      }
      if (next == u']' || next == u'P' || next == u'_' || next == u'^' || next == u'X') {
        i = consumeOscOrStringEscape(raw, i + 2) - 1;
        continue;
      }
      ++i;  // 2-byte ESC sequence
      continue;
    }
    if ((u < 0x20u && !isSafeWhitespace(u)) || u == 0x7Fu) {
      continue;
    }
    out.append(raw.at(i));
  }
  return out;
}

QString sanitizePreservingAnsiSgr(QStringView raw) {
  QString out;
  out.reserve(raw.size());
  const qsizetype n = raw.size();
  for (qsizetype i = 0; i < n; ++i) {
    const char16_t u = raw.at(i).unicode();
    if (u == 0x1Bu) {
      if (i + 1 >= n) break;
      const char16_t next = raw.at(i + 1).unicode();
      if (next == u'[') {
        qsizetype j = i + 2;
        while (j < n && isCsiParamOrInterByte(raw.at(j).unicode())) ++j;
        if (j < n && raw.at(j).unicode() == u'm') {
          out.append(raw.mid(i, j - i + 1));
          i = j;
        } else {
          // Strip non-SGR CSI sequence.
          while (j < n && !isCsiFinalByte(raw.at(j).unicode())) ++j;
          i = (j < n) ? j : (n - 1);
        }
        continue;
      }
      if (next == u']' || next == u'P' || next == u'_' || next == u'^' || next == u'X') {
        i = consumeOscOrStringEscape(raw, i + 2) - 1;
        continue;
      }
      ++i;
      continue;
    }
    if ((u < 0x20u && !isSafeWhitespace(u)) || u == 0x7Fu) {
      continue;
    }
    out.append(raw.at(i));
  }
  return out;
}

QVector<AnsiSpan> parseAnsiRuns(QStringView raw, AnsiStyle* carryState) {
  QVector<AnsiSpan> runs;
  AnsiStyle state = carryState ? *carryState : AnsiStyle{};
  QString currentText;
  currentText.reserve(raw.size());

  auto flush = [&]() {
    if (!currentText.isEmpty()) {
      runs.append(AnsiSpan{std::move(currentText), state});
      currentText.clear();
    }
  };

  const qsizetype n = raw.size();
  for (qsizetype i = 0; i < n; ++i) {
    const char16_t u = raw.at(i).unicode();
    if (u == 0x1Bu) {
      if (i + 1 >= n) break;
      const char16_t next = raw.at(i + 1).unicode();
      if (next == u'[') {
        const qsizetype paramStart = i + 2;
        qsizetype j = paramStart;
        while (j < n && isCsiParamOrInterByte(raw.at(j).unicode())) ++j;
        if (j < n && raw.at(j).unicode() == u'm') {
          AnsiStyle nextState = state;
          applySgrParameters(raw.mid(paramStart, j - paramStart), nextState);
          if (nextState != state) {
            flush();
            state = nextState;
          }
          i = j;
        } else {
          while (j < n && !isCsiFinalByte(raw.at(j).unicode())) ++j;
          i = (j < n) ? j : (n - 1);
        }
        continue;
      }
      if (next == u']' || next == u'P' || next == u'_' || next == u'^' || next == u'X') {
        i = consumeOscOrStringEscape(raw, i + 2) - 1;
        continue;
      }
      ++i;
      continue;
    }
    if ((u < 0x20u && !isSafeWhitespace(u)) || u == 0x7Fu) {
      continue;
    }
    currentText.append(raw.at(i));
  }
  flush();
  if (carryState) *carryState = state;
  return runs;
}

QColor ensureContrastOnBackground(const QColor& fg,
                                  const QColor& bg,
                                  bool isDarkBg,
                                  double minRatio) {
  if (!fg.isValid() || !bg.isValid()) return fg;
  using Palette = managers::ThemeManager::ThemePalette;
  if (Palette::wcagContrastRatio(fg, bg) >= minRatio) {
    return fg;
  }

  const QColor target = isDarkBg ? QColor(0xF8, 0xFA, 0xFC) : QColor(0x0F, 0x17, 0x2A);
  // Binary search blend factor t in [0, 1] preserving hue while reaching target contrast.
  double lo = 0.0;
  double hi = 1.0;
  QColor best = target;
  for (int iter = 0; iter < 10; ++iter) {
    const double mid = 0.5 * (lo + hi);
    const QColor cand(
        std::clamp(static_cast<int>(std::lround(fg.red() + (target.red() - fg.red()) * mid)), 0, 255),
        std::clamp(static_cast<int>(std::lround(fg.green() + (target.green() - fg.green()) * mid)), 0, 255),
        std::clamp(static_cast<int>(std::lround(fg.blue() + (target.blue() - fg.blue()) * mid)), 0, 255));
    if (Palette::wcagContrastRatio(cand, bg) >= minRatio) {
      best = cand;
      hi = mid;
    } else {
      lo = mid;
    }
  }
  return best;
}

QColor resolveAnsiColor(const AnsiColorSpec& spec,
                        const managers::ThemeManager::ThemePalette& pal,
                        bool isForeground) {
  if (spec.kind == AnsiColorSpec::Kind::Default) return QColor();
  if (spec.kind == AnsiColorSpec::Kind::Indexed16) {
    return resolveIndexed16(spec.index, pal, isForeground);
  }
  if (spec.kind == AnsiColorSpec::Kind::Indexed256) {
    if (spec.index < 16) {
      return resolveIndexed16(spec.index, pal, isForeground);
    }
    const QColor c = xterm256ToRgb(spec.index);
    return isForeground ? ensureContrastOnBackground(c, QColor(pal.canvasHex), pal.isDark, 4.5) : c;
  }
  const QColor rgb(spec.r, spec.g, spec.b);
  return isForeground ? ensureContrastOnBackground(rgb, QColor(pal.canvasHex), pal.isDark, 4.5) : rgb;
}

QTextCharFormat buildTextCharFormat(const AnsiStyle& style,
                                    const managers::ThemeManager::ThemePalette& pal,
                                    const QTextCharFormat& baseFormat) {
  QTextCharFormat fmt = baseFormat;
  QColor fg = resolveAnsiColor(style.fg, pal, true);
  QColor bg = resolveAnsiColor(style.bg, pal, false);
  const QColor defaultFg(pal.textHex);
  const QColor defaultBg(pal.canvasHex);

  if (style.inverse) {
    const QColor invFg = bg.isValid() ? bg : defaultBg;
    const QColor invBg = fg.isValid() ? fg : defaultFg;
    fg = ensureContrastOnBackground(invFg, invBg,
                                    managers::ThemeManager::ThemePalette::wcagRelativeLuminance(invBg) <= 0.179,
                                    4.5);
    bg = invBg;
  } else if (style.dim) {
    const QColor base = fg.isValid() ? fg : defaultFg;
    const QColor muted(pal.mutedTextHex);
    const QColor effBg = bg.isValid() ? bg : defaultBg;
    fg = QColor((base.red() + muted.red()) / 2,
                (base.green() + muted.green()) / 2,
                (base.blue() + muted.blue()) / 2);
    fg = ensureContrastOnBackground(
        fg, effBg, managers::ThemeManager::ThemePalette::wcagRelativeLuminance(effBg) <= 0.179, 3.5);
  } else if (fg.isValid() && bg.isValid()) {
    fg = ensureContrastOnBackground(fg, bg,
                                    managers::ThemeManager::ThemePalette::wcagRelativeLuminance(bg) <= 0.179,
                                    4.5);
  }

  if (fg.isValid()) {
    fmt.setForeground(fg);
  } else if (!fmt.hasProperty(QTextFormat::ForegroundBrush) && defaultFg.isValid()) {
    fmt.setForeground(defaultFg);
  }
  if (bg.isValid()) {
    fmt.setBackground(bg);
  }
  if (style.bold) fmt.setFontWeight(QFont::DemiBold);
  if (style.italic) fmt.setFontItalic(true);
  if (style.underline) fmt.setFontUnderline(true);
  if (style.strikeout) fmt.setFontStrikeOut(true);
  return fmt;
}

void appendAnsiFormattedText(QTextCursor& cursor,
                             QStringView text,
                             bool colorize,
                             const managers::ThemeManager::ThemePalette& pal,
                             const QTextCharFormat& baseFormat,
                             AnsiStyle* carryState) {
  if (text.isEmpty()) return;
  if (!colorize) {
    const QString plain = stripAnsi(text);
    if (!plain.isEmpty()) {
      QTextCharFormat fmt = baseFormat;
      if (!fmt.hasProperty(QTextFormat::ForegroundBrush)) {
        fmt.setForeground(QColor(pal.textHex));
      }
      cursor.insertText(plain, fmt);
    }
    return;
  }

  const QVector<AnsiSpan> runs = parseAnsiRuns(text, carryState);
  for (const AnsiSpan& span : runs) {
    if (span.text.isEmpty()) continue;
    const QTextCharFormat fmt = buildTextCharFormat(span.style, pal, baseFormat);
    cursor.insertText(span.text, fmt);
  }
}

bool isNoColorEnvironmentSet() {
  return qEnvironmentVariableIsSet("NO_COLOR") && !qEnvironmentVariable("NO_COLOR").isEmpty();
}

}  // namespace gridlock::core::text
