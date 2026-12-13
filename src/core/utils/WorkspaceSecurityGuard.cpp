/**
 * @file WorkspaceSecurityGuard.cpp
 * @brief Implementation of POSIX shell quoting, bidi detection, and ANSI/OSC stripping.
 */

#include "WorkspaceSecurityGuard.hpp"

namespace gridlock::core::utils {
namespace {

QString bidiControlDescription(char32_t cp) {
  switch (cp) {
    case 0x202Au: return QStringLiteral("LRE (Left-to-Right Embedding)");
    case 0x202Bu: return QStringLiteral("RLE (Right-to-Left Embedding)");
    case 0x202Cu: return QStringLiteral("PDF (Pop Directional Formatting)");
    case 0x202Du: return QStringLiteral("LRO (Left-to-Right Override)");
    case 0x202Eu: return QStringLiteral("RLO (Right-to-Left Override)");
    case 0x2066u: return QStringLiteral("LRI (Left-to-Right Isolate)");
    case 0x2067u: return QStringLiteral("RLI (Right-to-Left Isolate)");
    case 0x2068u: return QStringLiteral("FSI (First Strong Isolate)");
    case 0x2069u: return QStringLiteral("PDI (Pop Directional Isolate)");
    default: return QStringLiteral("Bidirectional Control");
  }
}

bool isBidiOverrideOrIsolate(char32_t cp) noexcept {
  return (cp >= 0x202Au && cp <= 0x202Eu) || (cp >= 0x2066u && cp <= 0x2069u);
}

}  // namespace

QString WorkspaceSecurityGuard::shellQuotePosix(const QString& arg) {
  QString out;
  out.reserve(arg.size() + 4);
  out.append(QLatin1Char('\''));
  for (qsizetype i = 0; i < arg.size(); ++i) {
    const char16_t ch = arg.at(i).unicode();
    if (ch == u'\'') {
      out.append(QStringLiteral("'\\''"));
    } else {
      out.append(QChar(ch));
    }
  }
  out.append(QLatin1Char('\''));
  return out;
}

QVector<BidiControlMatch> WorkspaceSecurityGuard::detectBidiControls(QStringView text) {
  QVector<BidiControlMatch> matches;
  int line = 1;
  int col = 0;
  for (qsizetype i = 0; i < text.size(); ++i) {
    const char16_t ch = text.at(i).unicode();
    if (ch == u'\n') {
      ++line;
      col = 0;
      continue;
    }
    const char32_t cp = ch;
    if (isBidiOverrideOrIsolate(cp)) {
      BidiControlMatch m;
      m.line = line;
      m.column = col;
      m.codePoint = cp;
      m.codePointHex = QStringLiteral("U+%1").arg(static_cast<uint>(cp), 4, 16, QLatin1Char('0')).toUpper();
      m.description = bidiControlDescription(cp);
      matches.append(std::move(m));
    }
    ++col;
  }
  return matches;
}

QString WorkspaceSecurityGuard::sanitizeProcessOutput(const QString& raw) {
  QString out;
  out.reserve(raw.size());
  const qsizetype n = raw.size();
  for (qsizetype i = 0; i < n; ++i) {
    const char16_t u = raw.at(i).unicode();
    if (u == 0x1Bu) {
      // Handle ESC sequences: CSI (ESC [), OSC (ESC ]), DCS (ESC P), APC (ESC _), PM (ESC ^), SOS (ESC X).
      if (i + 1 >= n) break;
      const ushort next = raw.at(i + 1).unicode();
      if (next == '[') {
        i += 2;
        while (i < n) {
          const ushort c = raw.at(i).unicode();
          if (c >= 0x40u && c <= 0x7Eu) break;
          ++i;
        }
        continue;
      }
      if (next == ']' || next == 'P' || next == '_' || next == '^' || next == 'X') {
        i += 2;
        while (i < n) {
          const ushort c = raw.at(i).unicode();
          if (c == 0x07u) break;  // BEL terminator
          if (c == 0x1Bu && i + 1 < n && raw.at(i + 1).unicode() == '\\') {
            ++i;  // ST terminator (ESC \)
            break;
          }
          ++i;
        }
        continue;
      }
      // Single-character ESC sequence (e.g. ESC c, ESC M).
      ++i;
      continue;
    }
    if (u < 0x20u && u != '\t' && u != '\n' && u != '\r') {
      continue;
    }
    if (u == 0x7Fu) continue;
    out.append(raw.at(i));
  }
  return out;
}

}  // namespace gridlock::core::utils
