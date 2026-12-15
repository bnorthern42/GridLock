/**
 * @file FoldTree.hpp
 * @brief Qt-free C++23 AST, preprocessor, comment, and LSP-fallback fold range extraction
 *        (`FoldRangeEngine`) plus per-buffer hierarchical `FoldTree` with incremental
 *        `PieceTable` edit tracking, visual-to-buffer projection helpers, and auto-unfold.
 */

#pragma once

#include "PieceTable.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace gridlock::core::editor {

/** @brief Source language classification for Qt-free `FoldRangeEngine`. */
enum class FoldSourceLanguage : uint8_t {
  Auto = 0,
  Cpp = 1,
  Fortran = 2,
  PlainText = 3,
};

/** @brief Syntactic/semantic kind of a foldable span (matches `utils::FoldRegionKind` 1:1). */
enum class FoldSpanKind : uint8_t {
  Block = 0,
  Function = 1,
  ClassOrStruct = 2,
  Namespace = 3,
  ControlFlow = 4,
  Comment = 5,
  Region = 6,
  Preprocessor = 7,
  Imports = 8,
};

/** @brief 0-based inclusive foldable span `[start_line, end_line]` (`end_line > start_line`). */
struct FoldSpan {
  size_t start_line = 0;  ///< 0-based header line that remains visible when collapsed.
  size_t end_line = 0;    ///< 0-based last line hidden when collapsed.
  size_t depth = 0;       ///< 0-based hierarchical nesting depth.
  FoldSpanKind kind = FoldSpanKind::Block;
  bool collapsed = false;

  bool operator==(const FoldSpan&) const noexcept = default;
};

/**
 * @class FoldRangeEngine
 * @brief Pure C++23 fold range extractor combining AST scopes (`StickyScopeResolver`),
 *        C/C++/Fortran structural blocks, `#if`/`#endif` & `#pragma region` directives,
 *        multi-line comments, and optional LSP `textDocument/foldingRange` fallback spans.
 */
class FoldRangeEngine {
 public:
  /** @brief Extracts sorted, deduplicated 0-based `FoldSpan`s from `table` for `language`. */
  [[nodiscard]] static std::vector<FoldSpan> extract(
      const PieceTable& table,
      FoldSourceLanguage language = FoldSourceLanguage::Cpp);

  /** @brief Extracts sorted, deduplicated 0-based `FoldSpan`s from raw UTF-8 `text`. */
  [[nodiscard]] static std::vector<FoldSpan> extract_from_text(
      std::string_view text,
      FoldSourceLanguage language = FoldSourceLanguage::Cpp);

  /** @brief Merges LSP `textDocument/foldingRange` fallback spans for uncovered start lines. */
  [[nodiscard]] static std::vector<FoldSpan> merge_lsp_fallback(
      std::vector<FoldSpan> primary,
      const std::vector<FoldSpan>& lsp_spans);
};

/**
 * @class FoldTree
 * @brief Per-buffer hierarchical fold state tracking collapsed spans, disjoint hidden line intervals,
 *        incremental `PieceTable` line shifts, Vim fold operations, and debugger/jump auto-unfolding.
 */
class FoldTree {
 public:
  FoldTree() = default;

  /** @brief Replaces foldable spans while preserving `collapsed` state on matching `start_line`s. */
  void set_spans(std::vector<FoldSpan> spans);

  /** @brief Clears all spans and collapsed intervals. */
  void clear() noexcept;

  [[nodiscard]] bool empty() const noexcept { return m_spans.empty(); }
  [[nodiscard]] bool has_collapsed() const noexcept { return !m_hiddenIntervals.empty(); }
  [[nodiscard]] const std::vector<FoldSpan>& spans() const noexcept { return m_spans; }

  /** @brief Returns the `FoldSpan` starting at 0-based `start_line`, or `nullptr`. */
  [[nodiscard]] const FoldSpan* span_at(size_t start_line) const noexcept;
  [[nodiscard]] bool has_fold_at(size_t start_line) const noexcept { return span_at(start_line) != nullptr; }
  [[nodiscard]] bool is_collapsed(size_t start_line) const noexcept;

  /** @brief Returns the number of hidden lines (`end_line - start_line`) when `start_line` is collapsed, else `0`. */
  [[nodiscard]] size_t collapsed_line_count(size_t start_line) const noexcept;

  /** @brief Returns true if 0-based `line` is currently hidden inside an outer collapsed fold (`start < line <= end`). */
  [[nodiscard]] bool is_line_hidden(size_t line) const noexcept;

  /** @brief If `line` is hidden inside a collapsed fold, returns that fold's visible `start_line`; otherwise returns `line`. */
  [[nodiscard]] size_t visible_header_for_line(size_t line) const noexcept;

  /** @brief Returns disjoint sorted inclusive `[hide_start, hide_end]` hidden line intervals. */
  [[nodiscard]] const std::vector<std::pair<size_t, size_t>>& hidden_intervals() const noexcept {
    return m_hiddenIntervals;
  }

  /** @brief Total number of currently hidden buffer lines across all collapsed folds. */
  [[nodiscard]] size_t total_hidden_lines() const noexcept { return m_totalHiddenLines; }

  /** @brief Number of hidden buffer lines strictly `< line` (`O(log H)`). */
  [[nodiscard]] size_t hidden_lines_before(size_t line) const noexcept;

  /** @brief Maps the `k`-th visible buffer line (`0 .. visible_line_count - 1`) to its 0-based buffer line. */
  [[nodiscard]] size_t nth_visible_buffer_line(size_t visible_index, size_t total_buffer_lines) const noexcept;

  /** @brief Steps `count` visible buffer lines forward (`+1`) or backward (`-1`) from `line`, skipping hidden lines. */
  [[nodiscard]] size_t step_visible_line(size_t line, int direction, size_t count, size_t total_buffer_lines) const noexcept;

  /// @name Vim & Gutter Fold Commands
  /// @{

  /** @brief Closes one fold (`zc`) or all enclosing/nested folds (`zC`) containing `line`. Returns folded header line. */
  std::optional<size_t> close_fold_at(size_t line, bool recursive = false);

  /** @brief Opens one fold level (`zo`) or recursively all nested folds (`zO`) at/containing `line`. */
  bool open_fold_at(size_t line, bool recursive = false);

  /** @brief Toggles fold at/containing `line` (`za` / `zA` / gutter click). Returns affected header line if changed. */
  std::optional<size_t> toggle_fold_at(size_t line, bool recursive = false);

  /** @brief Closes every foldable span in the buffer (`zM`). */
  bool close_all();

  /** @brief Opens every collapsed span in the buffer (`zR`). */
  bool open_all();

  /** @brief Unfolds every collapsed span strictly hiding `line` (`start_line < line <= end_line`) for debugger stops & jumps. */
  bool unfold_containing_line(size_t line);

  /** @brief Returns the next visible fold `start_line > after_line` (`zj`), or `std::nullopt`. */
  [[nodiscard]] std::optional<size_t> next_visible_fold_start(size_t after_line) const noexcept;

  /** @brief Returns the previous visible fold `start_line < before_line` (`zk`), or `std::nullopt`. */
  [[nodiscard]] std::optional<size_t> prev_visible_fold_start(size_t before_line) const noexcept;

  /// @}

  /** @brief Incrementally shifts/resizes fold spans after a `PieceTable` edit replacing `[start_line..old_end_line]` with `[start_line..new_end_line]`. */
  void apply_edit(size_t start_line, size_t old_end_line, size_t new_end_line);

 private:
  void rebuild_depths_and_hidden();
  void rebuild_hidden_intervals();

  std::vector<FoldSpan> m_spans;
  std::vector<std::pair<size_t, size_t>> m_hiddenIntervals;
  std::vector<size_t> m_hiddenPrefixSums;
  size_t m_totalHiddenLines = 0;
};

}  // namespace gridlock::core::editor
