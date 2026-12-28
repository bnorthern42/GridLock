/**
 * @file OrgActions.hpp
 * @brief Pure-core interactive Org-mode editing actions: TODO cycling, checkbox toggling
 *        with hierarchical progress-cookie propagation, UTF-8-aware pipe table alignment,
 *        heading navigation, and safe link classification/resolution.
 *
 * Security invariant: strictly static text edits & safe navigation -- NEVER executes
 * `#+begin_src` blocks, `#+TBLFM:` formulas, `shell:` links, `elisp:` links, or `javascript:` links.
 */

#pragma once

#include "OrgDocumentParser.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gridlock::core::org {

/// @brief Contiguous 0-based inclusive line replacement patch.
struct OrgLineEdit {
  size_t startLine = 0;
  size_t endLine = 0;
  std::vector<std::string> replacementLines;
};

/// @brief Minimal, atomic set of non-overlapping line patches produced by an Org action.
struct OrgEditPlan {
  bool changed = false;
  std::vector<OrgLineEdit> edits;
  size_t newCursorLine = 0;
  size_t newCursorCol = 0;
};

/// @brief Classification of an Org-mode link under the cursor.
enum class OrgLinkKind : uint8_t {
  None = 0,
  InternalHeading = 1,
  CustomId = 2,
  LocalFile = 3,
  WebHttp = 4,
  BlockedShell = 5,
  BlockedElisp = 6,
  BlockedUnsafe = 7,
};

/// @brief Parsed Org-mode link metadata at a cursor byte column.
struct OrgLinkInfo {
  OrgLinkKind kind = OrgLinkKind::None;
  std::string target;
  std::string displayText;
  size_t startByte = 0;
  size_t endByte = 0;
  int optionalLineNumber = 0;  ///< Optional `::42` line jump on `file:` links (1-based, 0 if absent).
};

/// @brief Splits UTF-8 text into `\n`-separated lines (stripping trailing `\r`).
[[nodiscard]] std::vector<std::string> splitOrgLines(std::string_view utf8Text);

/// @brief Applies an `OrgEditPlan` to `lines` in place (useful for pure-core unit tests).
void applyOrgEditPlanToLines(std::vector<std::string>& lines, const OrgEditPlan& plan);

/// @brief Computes UTF-8 display column width of @p utf8 (never raw byte length).
[[nodiscard]] size_t utf8DisplayWidth(std::string_view utf8) noexcept;

/// @brief Cycles the TODO keyword on the Org heading at @p cursorLine (forward or backward).
///        Respects document-local `#+TODO:` / `#+SEQ_TODO:` / `#+TYP_TODO:` workflows, preserves
///        stars, priority, title, and `:tags:`, and ignores lines inside `#+begin_*` blocks.
[[nodiscard]] OrgEditPlan cycleTodoAtLine(const std::vector<std::string>& lines,
                                          size_t cursorLine,
                                          bool forward = true);

/// @brief Toggles the checkbox on @p cursorLine (`[ ]` / `[-]` <-> `[X]`), propagates parent
///        checkbox states (`[ ]` / `[-]` / `[X]`), and recalculates `[n/m]` and `[n%]` progress
///        cookies on ancestor list items and the enclosing heading.
[[nodiscard]] OrgEditPlan toggleCheckboxAtLine(const std::vector<std::string>& lines,
                                               size_t cursorLine);

/// @brief Formats and aligns the contiguous Org pipe table containing @p cursorLine using UTF-8
///        column widths, padding uneven rows, respecting escaped `\|`, and leaving `#+TBLFM:` inert.
[[nodiscard]] OrgEditPlan alignPipeTableAtLine(const std::vector<std::string>& lines,
                                               size_t cursorLine);

/// @brief Classifies any Org link (`[[target][desc]]`, `[[target]]`, or bare scheme) covering
///        UTF-8 byte offset @p byteCol within @p lineText.
[[nodiscard]] OrgLinkInfo classifyOrgLinkAtColumn(std::string_view lineText, size_t byteCol);

/// @brief Finds the 0-based line of the next or previous heading relative to @p cursorLine.
[[nodiscard]] std::optional<size_t> findNextHeadingLine(const OrgDocument& doc,
                                                        size_t cursorLine,
                                                        bool forward);

/// @brief Finds the 0-based line of a heading matching @p headingTitle (case-insensitive, trimmed).
[[nodiscard]] std::optional<size_t> findHeadingLineByTitle(const OrgDocument& doc,
                                                           std::string_view headingTitle);

/// @brief Finds the 0-based enclosing heading line (or property line) matching `:CUSTOM_ID: <id>`.
[[nodiscard]] std::optional<size_t> findCustomIdLine(const std::vector<std::string>& lines,
                                                     std::string_view customId);

/// @brief Standard non-blocking status message emitted when blocked Org execution is attempted.
inline constexpr std::string_view kOrgExecutionBlockedNotice =
    "Org execution disabled by default for security (shell:/elisp:/code blocks/formulas are never auto-run).";

}  // namespace gridlock::core::org
