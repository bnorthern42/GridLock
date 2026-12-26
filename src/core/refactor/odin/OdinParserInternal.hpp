/**
 * @file OdinParserInternal.hpp
 * @brief Internal parser implementation class shared across Odin parser translation units.
 */

#pragma once

#include "OdinParser.hpp"

#include <cstddef>
#include <string_view>
#include <utility>

namespace gridlock::core::refactor::odin::detail {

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

class OdinParserImpl {
 public:
  explicit OdinParserImpl(std::string_view src);
  OdinParsedFile run();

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

  [[nodiscard]] bool sameLine(std::size_t a, std::size_t b) const noexcept {
    return tok(a).span.line == tok(b).span.line;
  }

  [[nodiscard]] std::size_t findStatementEnd(std::size_t start, std::size_t end) const noexcept;
  std::pair<ast::SyntaxSpan, std::size_t> skipAttributes(std::size_t start,
                                                         std::size_t end,
                                                         bool* outPrivate,
                                                         bool* outPrivateFile,
                                                         bool* outTest);
  void parseTopLevel(std::size_t start, std::size_t end, ast::NodeId parentNode);
  std::size_t parseImport(std::size_t kwIdx, std::size_t end, ast::NodeId parentNode);
  void parseParamList(std::size_t openParen,
                      std::size_t closeParen,
                      ast::NodeId procNode,
                      OdinProcInfo& procInfo);
  void parseReturnSpec(std::size_t retStart,
                       std::size_t retEnd,
                       ast::NodeId procNode,
                       OdinProcInfo& procInfo);
  std::size_t parseNamedDecl(std::size_t itemStartIdx,
                             ast::SyntaxSpan attrsSpan,
                             bool isPrivate,
                             bool isPrivateFile,
                             bool isTest,
                             std::size_t nameIdx,
                             std::size_t end,
                             ast::NodeId parentNode);

  // Implemented in OdinParserBodies.cpp.
  void parseBlockStatements(std::size_t start,
                            std::size_t end,
                            ast::NodeId parentBlock,
                            std::size_t procIdx,
                            int depth);
  void parseExpressionTokens(std::size_t start,
                             std::size_t end,
                             ast::NodeId parentNode,
                             std::size_t procIdx,
                             int depth);

  std::string_view m_src;
  OdinParsedFile m_out;
};

}  // namespace gridlock::core::refactor::odin::detail
