/**
 * @file SourceCodeEditingHelpers.hpp
 * @brief Smart Return auto-indentation, delimiter auto-close/skip-over, paired backspace,
 *        and balanced bracket matching helpers for SourceCodeView.
 */

#pragma once

#include <QList>
#include <QPlainTextEdit>
#include <QTextDocument>
#include <QTextEdit>

#include "../../../core/managers/ThemeManager.hpp"

class QKeyEvent;

namespace gridlock::ui {

/**
 * @struct BracketMatchResult
 * @brief Result of scanning for a matching delimiter adjacent to the editor cursor.
 */
struct BracketMatchResult {
  int openPos = -1;
  int closePos = -1;
  int unmatchedPos = -1;

  bool hasMatch() const noexcept { return openPos >= 0 && closePos >= 0; }
  bool hasUnmatched() const noexcept { return unmatchedPos >= 0; }
};

/**
 * @class SourceCodeEditingHelpers
 * @brief Stateless editing ergonomics helpers for C/C++ and Fortran source buffers.
 */
class SourceCodeEditingHelpers {
 public:
  /** @brief Inserts a newline with C/C++ brace or Fortran block auto-indentation and `{|}` expansion. */
  static bool handleSmartReturn(QPlainTextEdit* editor, bool isFortran, int indentWidth = 4);

  /** @brief Handles auto-closing `()`, `[]`, `{}`, `""`, `''` and closing-delimiter skip-over. */
  static bool handleAutoCloseKey(QPlainTextEdit* editor, const QKeyEvent* event, bool isFortran);

  /** @brief Deletes both characters when pressing Backspace between an empty auto-paired delimiter. */
  static bool handlePairedBackspace(QPlainTextEdit* editor);

  /** @brief Finds a matching (or unmatched) delimiter adjacent to @p cursorPos while skipping comments/strings. */
  static BracketMatchResult findMatchingBracket(const QTextDocument* doc, int cursorPos, bool isFortran);

  /** @brief Builds `ExtraSelection` highlights for matching or unmatched brackets near @p cursorPos. */
  static QList<QTextEdit::ExtraSelection> bracketSelections(
      const QTextDocument* doc,
      int cursorPos,
      bool isFortran,
      const core::managers::ThemeManager::ThemePalette& palette,
      bool* hasUnmatchedOut = nullptr);
};

}  // namespace gridlock::ui
