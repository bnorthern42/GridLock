/**
 * @file VimTextObjectResolver.hpp
 * @brief Standard (`iw/aw`, quotes, balanced `()[]{}<>`) and AST-aware (`if/af`, `ic/ac`, `il/al`)
 *        UTF-8 text-object byte-span resolver over `PieceTable`.
 */

#pragma once

#include "AstOutline.hpp"
#include "PieceTable.hpp"

#include <cstddef>
#include <functional>
#include <vector>

namespace gridlock::core::editor {

/** @brief Half-open UTF-8 byte span `[start_byte, end_byte)` resolved by a text object or motion. */
struct VimByteSpan {
  size_t start_byte = 0;
  size_t end_byte = 0;
  bool linewise = false;
  bool valid = false;
};

/**
 * @class VimTextObjectResolver
 * @brief Stateless resolver for `[i | a]<obj>` text objects with nested delimiter balancing
 *        and pluggable `TreeSitterService::ancestorsAtByteOffset` AST lookup.
 */
class VimTextObjectResolver {
 public:
  using AstAncestorFn = std::function<std::vector<AstByteRange>(const PieceTable&, size_t)>;

  /**
   * @brief Resolves `[count][i | a]<object_char>` around `cursor_byte` in `table`.
   * @param inner True for `i<obj>` (inner), false for `a<obj>` (around).
   * @param object_char Target object (`w`, `W`, `"`, `'`, `` ` ``, `(`, `)`, `b`, `[`, `]`, `{`, `}`, `B`, `<`, `>`, `f`, `c`, `l`).
   * @param count Multiplicity / nesting depth (`>= 1`).
   * @param ast_fn Optional AST ancestor callback (defaults to `ast_ancestors_at_byte_offset`).
   */
  [[nodiscard]] static VimByteSpan resolve(const PieceTable& table,
                                           size_t cursor_byte,
                                           bool inner,
                                           char object_char,
                                           size_t count = 1,
                                           const AstAncestorFn& ast_fn = {});
};

}  // namespace gridlock::core::editor
