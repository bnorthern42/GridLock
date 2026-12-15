/**
 * @file VimMotionEngine.hpp
 * @brief Pure C++23 UTF-8 Vim motion evaluator over `PieceTable` returning uniform `{target_byte, inclusive, linewise}` spans.
 */

#pragma once

#include "FoldTree.hpp"
#include "PieceTable.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace gridlock::core::editor {

/** @brief Active Vim modal state. */
enum class VimMode : uint8_t {
  Normal = 0,
  Insert = 1,
  Visual = 2,
  VisualLine = 3,
  VisualBlock = 4,
};

/** @brief Direction/stop flavor for `f`/`F`/`t`/`T` character-find motions. */
enum class VimCharFindKind : uint8_t {
  FindForward = 0,   ///< `f<ch>`
  FindBackward = 1,  ///< `F<ch>`
  TillForward = 2,   ///< `t<ch>`
  TillBackward = 3,  ///< `T<ch>`
};

/** @brief Saved last character-find query repeated by `;` and `,`. */
struct VimLastCharFind {
  VimCharFindKind kind = VimCharFindKind::FindForward;
  uint32_t codepoint = 0;
  bool valid = false;
};

/**
 * @struct VimMotionSpan
 * @brief Uniform result descriptor returned by every Vim motion so cursor movement,
 *        Visual selection extension, and Normal operators (`d`, `c`, `y`) compose identically.
 */
struct VimMotionSpan {
  size_t target_byte = 0;
  bool inclusive = false;
  bool linewise = false;
  bool valid = true;

  [[nodiscard]] static constexpr VimMotionSpan exclusive(size_t pos) noexcept {
    return VimMotionSpan{.target_byte = pos, .inclusive = false, .linewise = false, .valid = true};
  }
  [[nodiscard]] static constexpr VimMotionSpan inclusive_at(size_t pos) noexcept {
    return VimMotionSpan{.target_byte = pos, .inclusive = true, .linewise = false, .valid = true};
  }
  [[nodiscard]] static constexpr VimMotionSpan linewise_at(size_t pos) noexcept {
    return VimMotionSpan{.target_byte = pos, .inclusive = false, .linewise = true, .valid = true};
  }
  [[nodiscard]] static constexpr VimMotionSpan invalid(size_t pos) noexcept {
    return VimMotionSpan{.target_byte = pos, .inclusive = false, .linewise = false, .valid = false};
  }
  [[nodiscard]] static constexpr VimMotionSpan invalid_inclusive(size_t pos) noexcept {
    return VimMotionSpan{.target_byte = pos, .inclusive = true, .linewise = false, .valid = false};
  }
};

/**
 * @class VimMotionEngine
 * @brief Stateless UTF-8 motion calculations directly on `PieceTable`.
 */
class VimMotionEngine {
 public:
  /** @brief Clamps `byte_offset` onto a valid Normal-mode character cell inside its line (`[start_byte, last_cp]`). */
  [[nodiscard]] static size_t clamp_normal_cursor_on_line(const PieceTable& table, size_t byte_offset);

  /** @brief Returns the byte offset of the first non-blank (`' '`/`'\t'`) codepoint on 0-based `line`. */
  [[nodiscard]] static size_t first_non_blank_on_line(const PieceTable& table, size_t line);

  /** @brief Horizontal `h` / `l` motions clamped to the current line. */
  [[nodiscard]] static VimMotionSpan motion_h(const PieceTable& table, size_t cursor_byte, size_t count = 1);
  [[nodiscard]] static VimMotionSpan motion_l(const PieceTable& table, size_t cursor_byte, size_t count = 1);

  /** @brief Vertical `j` / `k` linewise motions preserving `preferred_visual_col` when supplied. */
  [[nodiscard]] static VimMotionSpan motion_j(const PieceTable& table, size_t cursor_byte, size_t count = 1,
                                              std::optional<size_t> preferred_visual_col = std::nullopt,
                                              size_t tab_width = 4);
  [[nodiscard]] static VimMotionSpan motion_k(const PieceTable& table, size_t cursor_byte, size_t count = 1,
                                              std::optional<size_t> preferred_visual_col = std::nullopt,
                                              size_t tab_width = 4);

  /** @brief Word & WORD motions (`w`, `W`, `b`, `B`, `e`, `E`). */
  [[nodiscard]] static VimMotionSpan motion_w(const PieceTable& table, size_t cursor_byte, size_t count = 1, bool big_word = false);
  [[nodiscard]] static VimMotionSpan motion_b(const PieceTable& table, size_t cursor_byte, size_t count = 1, bool big_word = false);
  [[nodiscard]] static VimMotionSpan motion_e(const PieceTable& table, size_t cursor_byte, size_t count = 1, bool big_word = false);

  /** @brief Intra-line motions (`0`, `^`, `$`). */
  [[nodiscard]] static VimMotionSpan motion_line_zero(const PieceTable& table, size_t cursor_byte);
  [[nodiscard]] static VimMotionSpan motion_first_non_blank(const PieceTable& table, size_t cursor_byte);
  [[nodiscard]] static VimMotionSpan motion_line_end(const PieceTable& table, size_t cursor_byte, size_t count = 1);

  /** @brief Document line jumps (`gg` and `[count]G`). `explicit_count == std::nullopt` jumps to line 1 for `gg` and EOF line for `G`. */
  [[nodiscard]] static VimMotionSpan motion_gg(const PieceTable& table, std::optional<size_t> explicit_count = std::nullopt);
  [[nodiscard]] static VimMotionSpan motion_G(const PieceTable& table, std::optional<size_t> explicit_count = std::nullopt);

  /** @brief Paragraph motions (`{` backward, `}` forward). */
  [[nodiscard]] static VimMotionSpan motion_paragraph_prev(const PieceTable& table, size_t cursor_byte, size_t count = 1);
  [[nodiscard]] static VimMotionSpan motion_paragraph_next(const PieceTable& table, size_t cursor_byte, size_t count = 1);

  /** @brief Matching bracket pair motion (`%` across `()`, `{}`, `[]`). */
  [[nodiscard]] static VimMotionSpan motion_match_bracket(const PieceTable& table, size_t cursor_byte);

  /** @brief Intra-line character find (`f`, `F`, `t`, `T`) and repeat (`;` / `,`). */
  [[nodiscard]] static VimMotionSpan motion_find_char(const PieceTable& table, size_t cursor_byte,
                                                      VimCharFindKind kind, uint32_t target_cp,
                                                      size_t count = 1, bool is_repeat = false);
  [[nodiscard]] static VimCharFindKind reverse_char_find_kind(VimCharFindKind kind) noexcept;

  /** @brief Extracts the identifier word at or after `cursor_byte` on the same line for `*` / `#`. */
  [[nodiscard]] static std::string word_under_or_after_cursor(const PieceTable& table, size_t cursor_byte);

  /** @brief Searches forward/backward (with wrap-around) for literal or whole-word `pattern`. */
  [[nodiscard]] static VimMotionSpan motion_search(const PieceTable& table, size_t cursor_byte,
                                                   std::string_view pattern, bool forward,
                                                   bool whole_word, size_t count = 1);

  /** @brief Fold-aware vertical `j` / `k` motions stepping over collapsed `FoldTree` intervals. */
  [[nodiscard]] static VimMotionSpan motion_j_visible(
      const PieceTable& table, const FoldTree& fold_tree, size_t cursor_byte, size_t count = 1,
      std::optional<size_t> preferred_visual_col = std::nullopt, size_t tab_width = 4);
  [[nodiscard]] static VimMotionSpan motion_k_visible(
      const PieceTable& table, const FoldTree& fold_tree, size_t cursor_byte, size_t count = 1,
      std::optional<size_t> preferred_visual_col = std::nullopt, size_t tab_width = 4);

  /** @brief Moves downward (`zj`) or upward (`zk`) by `count` visible fold start lines in `fold_tree`. */
  [[nodiscard]] static VimMotionSpan motion_zj(
      const PieceTable& table, const FoldTree& fold_tree, size_t cursor_byte, size_t count = 1);
  [[nodiscard]] static VimMotionSpan motion_zk(
      const PieceTable& table, const FoldTree& fold_tree, size_t cursor_byte, size_t count = 1);
};

}  // namespace gridlock::core::editor
