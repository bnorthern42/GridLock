/**
 * @file OdinParserInternal.hpp
 * @brief Internal parser implementation class shared across Odin parser translation units.
 */

#pragma once

#include "OdinParser.hpp"

#include "../ast/AstTextUtils.hpp"
#include "../ast/TokenCursor.hpp"

#include <cstddef>
#include <string_view>
#include <utility>

namespace gridlock::core::refactor::odin::detail {

using ast::trimSv;

class OdinParserImpl : protected ast::TokenCursorMixin<OdinParserImpl> {
  friend class ast::TokenCursorMixin<OdinParserImpl>;

 public:
  explicit OdinParserImpl(std::string_view src);
  OdinParsedFile run();

 private:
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
