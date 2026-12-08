/**
 * @file StickyScopeResolver.hpp
 * @brief Zero-Qt sticky scope header resolver computing enclosing namespace, class/struct,
 *        function, and loop header lines for `EditorViewport` pinned sticky scroll.
 */

#pragma once

#include "PieceTable.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace gridlock::core::editor {

/** @brief Enclosing AST scope category eligible for sticky header pinning. */
enum class StickyScopeKind : uint8_t {
  Namespace = 0,
  Class = 1,
  Struct = 2,
  Function = 3,
  ForLoop = 4,
  WhileLoop = 5,
};

/** @brief Inclusive 0-based line range `[start_line, end_line]` of an enclosing scope. */
struct StickyScopeRange {
  StickyScopeKind kind = StickyScopeKind::Function;
  size_t start_line = 0;  ///< 0-based opening header line.
  size_t end_line = 0;    ///< 0-based closing brace line (inclusive).
  std::string node_kind;  ///< AST node kind (e.g. `function_definition`, `for_statement`).

  bool operator==(const StickyScopeRange&) const noexcept = default;
};

/** @brief Resolved pinned header row to render at the top of `EditorViewport`. */
struct StickyScopeHeader {
  size_t line = 0;  ///< 0-based document line index of the pinned header.
  StickyScopeKind kind = StickyScopeKind::Function;
  std::string text;       ///< Single-line UTF-8 text of the header line.
  std::string node_kind;  ///< AST node kind string.

  bool operator==(const StickyScopeHeader&) const noexcept = default;
};

/**
 * @class StickyScopeResolver
 * @brief Resolves active enclosing sticky scope headers for a given `first_visible_line`.
 */
class StickyScopeResolver {
 public:
  static constexpr size_t kDefaultMaxStickyLines = 4;

  /**
   * @brief Extracts all `namespace_definition`, `class_specifier`, `struct_specifier`,
   *        `function_definition`, `for_statement`, and `while_statement` line ranges.
   */
  [[nodiscard]] static std::vector<StickyScopeRange> extract_scopes(const PieceTable& table);

  /**
   * @brief Returns enclosing scope headers ordered outermost-to-innermost, capped at `max_sticky_lines`.
   *        Excludes scopes whose header is already visible (`start_line >= first_visible_line`)
   *        or already exited (`end_line <= first_visible_line`), and returns empty at line `0`.
   */
  [[nodiscard]] static std::vector<StickyScopeHeader> resolve_from_scopes(
      const PieceTable& table,
      const std::vector<StickyScopeRange>& scopes,
      size_t first_visible_line,
      size_t max_sticky_lines = kDefaultMaxStickyLines);

  [[nodiscard]] static std::vector<StickyScopeHeader> resolve(
      const PieceTable& table,
      size_t first_visible_line,
      size_t max_sticky_lines = kDefaultMaxStickyLines);
};

}  // namespace gridlock::core::editor
