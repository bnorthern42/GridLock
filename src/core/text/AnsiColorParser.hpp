/**
 * @file AnsiColorParser.hpp
 * @brief Linear-time ANSI SGR escape sequence parser, stripper, and ThemeManager-aware QTextCharFormat renderer.
 */

#pragma once

#include <cstdint>

#include <QColor>
#include <QString>
#include <QStringView>
#include <QTextCharFormat>
#include <QVector>

#include "../managers/ThemeManager.hpp"

class QTextCursor;

namespace gridlock::core::text {

/// @brief Parsed ANSI foreground or background color specification.
struct AnsiColorSpec {
  enum class Kind : uint8_t {
    Default = 0,
    Indexed16 = 1,
    Indexed256 = 2,
    Rgb = 3,
  };

  Kind kind = Kind::Default;
  uint8_t index = 0;
  uint8_t r = 0;
  uint8_t g = 0;
  uint8_t b = 0;

  bool operator==(const AnsiColorSpec& other) const noexcept = default;
};

/// @brief Active ANSI SGR styling attributes across text spans.
struct AnsiStyle {
  AnsiColorSpec fg;
  AnsiColorSpec bg;
  bool bold = false;
  bool dim = false;
  bool italic = false;
  bool underline = false;
  bool inverse = false;
  bool strikeout = false;

  void reset() noexcept { *this = AnsiStyle{}; }
  bool isDefault() const noexcept { return *this == AnsiStyle{}; }
  bool operator==(const AnsiStyle& other) const noexcept = default;
};

/// @brief Contiguous plain-text run paired with its resolved ANSI SGR style.
struct AnsiSpan {
  QString text;
  AnsiStyle style;
};

/// @brief Strips all ANSI CSI/OSC/DCS/APC/PM/SOS escapes, 2-char ESC codes, C0 controls (except `\t`, `\n`, `\r`), and DEL in O(N) time.
[[nodiscard]] QString stripAnsi(QStringView raw);

/// @brief Sanitizes control characters while keeping CSI SGR (`ESC[...m`) sequences intact for later rendering.
[[nodiscard]] QString sanitizePreservingAnsiSgr(QStringView raw);

/// @brief Parses @p raw into styled plain-text spans in O(N) time, stripping non-SGR escape sequences and unsafe controls.
[[nodiscard]] QVector<AnsiSpan> parseAnsiRuns(QStringView raw, AnsiStyle* carryState = nullptr);

/// @brief Adjusts @p fg luminance toward high-contrast ink if its WCAG contrast ratio on @p bg falls below @p minRatio.
[[nodiscard]] QColor ensureContrastOnBackground(const QColor& fg,
                                                const QColor& bg,
                                                bool isDarkBg,
                                                double minRatio = 4.5);

/// @brief Maps an @ref AnsiColorSpec onto contrast-safe colors derived from @p pal.
[[nodiscard]] QColor resolveAnsiColor(const AnsiColorSpec& spec,
                                      const managers::ThemeManager::ThemePalette& pal,
                                      bool isForeground);

/// @brief Builds a `QTextCharFormat` for @p style layered over @p baseFormat using @p pal.
[[nodiscard]] QTextCharFormat buildTextCharFormat(const AnsiStyle& style,
                                                  const managers::ThemeManager::ThemePalette& pal,
                                                  const QTextCharFormat& baseFormat = {});

/// @brief Inserts @p text into @p cursor using `QTextCursor::insertText` (never HTML), applying ANSI SGR formats when @p colorize is true.
void appendAnsiFormattedText(QTextCursor& cursor,
                             QStringView text,
                             bool colorize,
                             const managers::ThemeManager::ThemePalette& pal,
                             const QTextCharFormat& baseFormat = {},
                             AnsiStyle* carryState = nullptr);

/// @brief Returns true if the standard `NO_COLOR` environment variable is set to a non-empty value.
[[nodiscard]] bool isNoColorEnvironmentSet();

}  // namespace gridlock::core::text
