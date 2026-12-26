/**
 * @file ZigParserInternal.hpp
 * @brief Internal parser implementation class shared across Zig parser translation units.
 */

#pragma once

#include "ZigParser.hpp"

#include <cstddef>
#include <string_view>

namespace gridlock::core::refactor::zig::detail {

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

class ZigParserImpl {
 public:
  explicit ZigParserImpl(std::string_view src);
  ZigParsedFile run();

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

  [[nodiscard]] bool isBuiltin(std::size_t i, std::size_t end, std::string_view b) const noexcept {
    return i < end && tok(i).kind == ast::TriviaTokenKind::Builtin && text(i) == b;
  }

  void parseContainerMembers(std::size_t start,
                             std::size_t end,
                             ast::NodeId parentNode,
                             std::size_t enclosingContainerIdx);
  std::size_t parseConstOrVarDecl(std::size_t itemStartIdx,
                                  ast::SyntaxSpan visSpan,
                                  std::size_t kwIdx,
                                  std::size_t end,
                                  ast::NodeId parentNode,
                                  std::size_t enclosingContainerIdx);
  void parseContainerFieldsAndMethods(std::size_t openBrace,
                                      std::size_t closeBrace,
                                      ast::NodeId containerNode,
                                      std::size_t containerIdx);
  void parseParamList(std::size_t openParen,
                      std::size_t closeParen,
                      ast::NodeId fnNode,
                      ZigFnInfo& fnInfo);
  std::size_t parseFnDecl(std::size_t itemStartIdx,
                          ast::SyntaxSpan visSpan,
                          std::size_t fnKwIdx,
                          std::size_t end,
                          ast::NodeId parentNode,
                          std::size_t enclosingContainerIdx,
                          bool isExport,
                          bool isExtern,
                          bool isInline);
  std::size_t parseTestDecl(std::size_t kwIdx, std::size_t end, ast::NodeId parentNode);

  // Implemented in ZigParserBodies.cpp.
  std::size_t parsePayloadCaptures(std::size_t start,
                                   std::size_t end,
                                   ast::NodeId parentNode);
  void recordLabelDecl(std::string_view name, std::size_t fnIdx, ast::SyntaxSpan span);
  void recordLabelRef(std::string_view name, std::size_t fnIdx, ast::SyntaxSpan span);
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
  ZigParsedFile m_out;
};

}  // namespace gridlock::core::refactor::zig::detail
