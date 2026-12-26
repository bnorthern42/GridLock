/**
 * @file RustParserInternal.hpp
 * @brief Internal parser implementation class shared across Rust parser translation units.
 */

#pragma once

#include "RustParser.hpp"

#include <cstddef>
#include <string_view>
#include <utility>

namespace gridlock::core::refactor::rust::detail {

[[nodiscard]] inline std::string_view trimSv(std::string_view s) noexcept {
  while (!s.empty() &&
         (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
    s.remove_prefix(1);
  }
  while (!s.empty() &&
         (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
    s.remove_suffix(1);
  }
  return s;
}

class RustParserImpl {
 public:
  explicit RustParserImpl(std::string_view src);
  RustParsedFile run();

 private:
  [[nodiscard]] std::size_t codeTokenCount() const noexcept {
    if (m_out.tokens.tokens.empty()) return 0;
    const std::size_t n = m_out.tokens.tokens.size();
    return (m_out.tokens.tokens.back().kind == ast::TriviaTokenKind::Eof) ? (n - 1) : n;
  }

  [[nodiscard]] const ast::TriviaPreservingToken& tok(std::size_t i) const noexcept {
    return m_out.tokens.tokens[i];
  }

  [[nodiscard]] std::string_view text(std::size_t i) const noexcept {
    return tok(i).text(m_src);
  }

  [[nodiscard]] bool isWord(std::size_t i, std::size_t end, std::string_view w) const noexcept {
    return i < end && tok(i).kind == ast::TriviaTokenKind::Identifier && text(i) == w;
  }

  [[nodiscard]] bool isOp(std::size_t i, std::size_t end, std::string_view op) const noexcept {
    return i < end && tok(i).kind == ast::TriviaTokenKind::Operator && text(i) == op;
  }

  [[nodiscard]] std::size_t skipAngleGroup(std::size_t start, std::size_t end) const noexcept;
  std::pair<ast::SyntaxSpan, std::size_t> skipOuterAttributes(std::size_t start, std::size_t end);
  std::pair<ast::SyntaxSpan, std::size_t> skipVisibility(std::size_t start, std::size_t end);

  void parseItemList(std::size_t start,
                     std::size_t end,
                     ast::NodeId parentNode,
                     std::size_t enclosingImplIdx);
  std::size_t parseUseItem(std::size_t itemStartIdx,
                           ast::SyntaxSpan visSpan,
                           std::size_t kwIdx,
                           std::size_t end,
                           ast::NodeId parentNode);
  void parseParamList(std::size_t openParenIdx,
                      std::size_t closeParenIdx,
                      ast::NodeId fnNode,
                      RustFnInfo& fnInfo);
  std::size_t parseFnItem(std::size_t itemStartIdx,
                          ast::SyntaxSpan attrsSpan,
                          ast::SyntaxSpan visSpan,
                          std::size_t fnKwIdx,
                          std::size_t end,
                          ast::NodeId parentNode,
                          std::size_t enclosingImplIdx,
                          bool isAsync,
                          bool isUnsafe,
                          bool isConst);
  std::size_t parseStructItem(std::size_t itemStartIdx,
                              ast::SyntaxSpan attrsSpan,
                              ast::SyntaxSpan visSpan,
                              std::size_t kwIdx,
                              std::size_t end,
                              ast::NodeId parentNode);
  std::size_t parseImplItem(std::size_t itemStartIdx,
                            ast::SyntaxSpan attrsSpan,
                            std::size_t kwIdx,
                            std::size_t end,
                            ast::NodeId parentNode);
  std::size_t parseGenericNamedItem(std::size_t itemStartIdx,
                                    ast::SyntaxSpan attrsSpan,
                                    ast::SyntaxSpan visSpan,
                                    std::size_t kwIdx,
                                    std::size_t end,
                                    ast::NodeId parentNode);

  // Implemented in RustParserBodies.cpp.
  void parseBlockStatements(std::size_t start,
                            std::size_t end,
                            ast::NodeId parentBlock,
                            std::size_t fnIdx,
                            int depth);
  void parseExpressionTokens(std::size_t start,
                             std::size_t end,
                             ast::NodeId parentNode,
                             std::size_t fnIdx,
                             int depth);

  std::string_view m_src;
  RustParsedFile m_out;
};

}  // namespace gridlock::core::refactor::rust::detail
