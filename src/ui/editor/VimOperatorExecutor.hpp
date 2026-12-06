/**
 * @file VimOperatorExecutor.hpp
 * @brief Atomic `BufferEngine` execution helpers for Vim operators (`d`, `c`, `y`, `>`, `<`, `gU`, `gu`, `~`),
 *        shorthands (`x`, `X`, `D`, `C`, `Y`, `J`, `r`), and register paste (`p`, `P`).
 */

#pragma once

#include "VimRegisterBank.hpp"
#include "core/editor/BufferEngine.hpp"
#include "core/editor/VimMotionEngine.hpp"
#include "core/editor/VimTextObjectResolver.hpp"

#include <cstddef>
#include <cstdint>

namespace gridlock::ui::editor {

/** @brief Active pending Vim operator waiting for a `[count2][motion | text-object]` target. */
enum class VimOperatorKind : uint8_t {
  None = 0,
  Delete = 1,     ///< `d`
  Change = 2,     ///< `c`
  Yank = 3,       ///< `y`
  Indent = 4,     ///< `>`
  Dedent = 5,     ///< `<`
  Uppercase = 6,  ///< `gU`
  Lowercase = 7,  ///< `gu`
  ToggleCase = 8, ///< `g~` / Visual `~`
};

class VimOperatorExecutor {
 public:
  /** @brief Converts a `VimMotionSpan` from `anchor_byte` into a concrete `[start_byte, end_byte)` `VimByteSpan`. */
  [[nodiscard]] static core::editor::VimByteSpan motion_to_byte_span(
      const core::editor::PieceTable& table,
      size_t anchor_byte,
      const core::editor::VimMotionSpan& motion);

  /** @brief Computes the linewise `[start_byte, end_byte)` span covering `line_count` lines from `cursor_byte`. */
  [[nodiscard]] static core::editor::VimByteSpan linewise_count_span(
      const core::editor::PieceTable& table,
      size_t cursor_byte,
      size_t line_count);

  /**
   * @brief Applies `op` over `span` as a single `EditHistory` transaction.
   * @param out_enter_insert Set to true when `op == Change` prepared the buffer for `Insert` mode.
   */
  static bool apply_operator(VimOperatorKind op,
                             const core::editor::VimByteSpan& span,
                             char explicit_reg,
                             core::editor::BufferEngine& engine,
                             VimRegisterBank& registers,
                             bool* out_enter_insert = nullptr);

  /** @brief Executes `[count]~` case toggle on the current line in Normal mode. */
  static void toggle_case_at_cursor(core::editor::BufferEngine& engine, size_t count);

  /** @brief Executes `[count]r<replacement_cp>` on the current line in Normal mode. */
  static void replace_chars_at_cursor(core::editor::BufferEngine& engine, uint32_t replacement_cp, size_t count);

  /** @brief Executes `[count]J` line join in Normal mode as one `EditHistory` transaction. */
  static void join_lines(core::editor::BufferEngine& engine, size_t count);

  /** @brief Executes `["reg][count]p` (`after == true`) or `P` (`after == false`) as one transaction. */
  static void paste_register(core::editor::BufferEngine& engine,
                             const VimRegisterBank& registers,
                             char explicit_reg,
                             bool after,
                             size_t count);
};

}  // namespace gridlock::ui::editor
