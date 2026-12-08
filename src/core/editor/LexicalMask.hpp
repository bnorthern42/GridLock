/**
 * @file LexicalMask.hpp
 * @brief Shared single-pass lexical comment/string-literal byte mask for C/C++ editor analyzers.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace gridlock::core::editor {

/**
 * @brief Returns a byte mask where `mask[i] == 1` inside line/block comments or string/char literals.
 * @param text UTF-8 source buffer text.
 * @param stop_literal_at_newline When true, unterminated string/char literals terminate at `\n`.
 */
[[nodiscard]] inline std::vector<uint8_t> build_non_code_mask(std::string_view text,
                                                              bool stop_literal_at_newline = false) {
  const size_t n = text.size();
  std::vector<uint8_t> mask(n, 0);
  size_t i = 0;
  while (i < n) {
    const char c = text[i];
    if (c == '/' && i + 1 < n && text[i + 1] == '/') {
      while (i < n && text[i] != '\n') mask[i++] = 1;
      continue;
    }
    if (c == '/' && i + 1 < n && text[i + 1] == '*') {
      mask[i++] = 1;
      mask[i++] = 1;
      while (i < n) {
        if (text[i] == '*' && i + 1 < n && text[i + 1] == '/') {
          mask[i++] = 1;
          mask[i++] = 1;
          break;
        }
        mask[i++] = 1;
      }
      continue;
    }
    if (c == '"' || c == '\'') {
      const char quote = c;
      mask[i++] = 1;
      while (i < n && (!stop_literal_at_newline || text[i] != '\n')) {
        if (text[i] == '\\' && i + 1 < n) {
          mask[i++] = 1;
          mask[i++] = 1;
          continue;
        }
        const char ch = text[i];
        mask[i++] = 1;
        if (ch == quote) break;
      }
      continue;
    }
    ++i;
  }
  return mask;
}

}  // namespace gridlock::core::editor
