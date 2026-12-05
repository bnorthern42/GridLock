/**
 * @file SourceCodeEditingHelpers.hpp
 * @brief Smart Return auto-indentation, delimiter auto-close/skip-over, paired backspace,
 *        and balanced bracket matching helpers operating on `BufferEngine`.
 */

#pragma once

#include <QList>
#include <QTextDocument>
#include <QTextEdit>

#include "../../../core/editor/BufferEngine.hpp"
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
 * @brief Stateless editing ergonomics helpers for C/C++ and Fortran `BufferEngine` documents.
 */
class SourceCodeEditingHelpers {
 public:
  /** @brief Inserts a newline with C/C++ brace or Fortran block auto-indentation and `{|}` expansion. */
  static bool handleSmartReturn(core::editor::BufferEngine& engine,
                                bool isFortran,
                                int indentWidth = 4);

  /** @brief Handles single-caret auto-closing `()`, `[]`, `{}`, `""`, `''` and closing skip-over. */
  static bool handleAutoCloseKey(core::editor::BufferEngine& engine,
                                 const QKeyEvent* event,
                                 bool isFortran);

  /** @brief Deletes both characters when pressing Backspace between an empty auto-paired delimiter. */
  static bool handlePairedBackspace(core::editor::BufferEngine& engine);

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
