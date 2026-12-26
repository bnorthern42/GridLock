/**
 * @file ZigParserInternal.hpp
 * @brief Internal parser implementation class shared across Zig parser translation units.
 */

#pragma once

#include "ZigParser.hpp"

#include "../ast/AstTextUtils.hpp"
#include "../ast/TokenCursor.hpp"

#include <cstddef>
#include <string_view>

namespace gridlock::core::refactor::zig::detail {

using ast::trimSv;

class ZigParserImpl : protected ast::TokenCursorMixin<ZigParserImpl> {
  friend class ast::TokenCursorMixin<ZigParserImpl>;

 public:
  explicit ZigParserImpl(std::string_view src);
  ZigParsedFile run();

 private:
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
