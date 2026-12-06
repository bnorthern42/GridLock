/**
 * @file AstOutline.hpp
 * @brief Zero-Qt AST symbol outline extractor and incremental byte-range ancestor walker
 *        operating directly on `PieceTable` UTF-8 byte spans.
 */

#pragma once

#include "PieceTable.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace gridlock::core::editor {

/** @brief High-level symbol category for the `Ctrl+Shift+O` / `@` symbol outline. */
enum class AstSymbolKind : uint8_t {
  Function = 0,
  Method = 1,
  Class = 2,
  Struct = 3,
  Namespace = 4,
};

/** @brief Extracted symbol declaration with 0-based line number and UTF-8 byte span. */
struct AstSymbol {
  std::string name;
  AstSymbolKind kind = AstSymbolKind::Function;
  size_t line = 0;        ///< 0-based line index of the declaration.
  size_t start_byte = 0;  ///< Inclusive UTF-8 byte offset of declaration start.
  size_t end_byte = 0;    ///< Exclusive UTF-8 byte offset of declaration/body end.

  bool operator==(const AstSymbol&) const noexcept = default;
};

/** @brief Enclosing syntactic UTF-8 byte range `[start_byte, end_byte)` for incremental selection. */
struct AstByteRange {
  size_t start_byte = 0;
  size_t end_byte = 0;
  std::string node_kind;

  bool operator==(const AstByteRange&) const noexcept = default;
};

/**
 * @brief Extracts top-level and scoped symbols (namespaces, classes, structs, methods, functions)
 *        directly from `table` with exact 0-based line numbers and UTF-8 byte spans.
 */
[[nodiscard]] std::vector<AstSymbol> extract_ast_symbols(const PieceTable& table);

/**
 * @brief Returns strictly monotonically expanding syntactic UTF-8 byte ranges enclosing `byte_offset`,
 *        ordered from innermost (`identifier`) to outermost (`translation_unit`).
 */
[[nodiscard]] std::vector<AstByteRange> ast_ancestors_at_byte_offset(const PieceTable& table,
                                                                     size_t byte_offset);

}  // namespace gridlock::core::editor
