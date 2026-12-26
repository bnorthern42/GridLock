/**
 * @file RustParserInternal.hpp
 * @brief Internal parser implementation class shared across Rust parser translation units.
 */

#pragma once

#include "RustParser.hpp"

#include "../ast/AstTextUtils.hpp"
#include "../ast/TokenCursor.hpp"

#include <cstddef>
#include <string_view>
#include <utility>

namespace gridlock::core::refactor::rust::detail {

using ast::trimSv;

class RustParserImpl : protected ast::TokenCursorMixin<RustParserImpl> {
  friend class ast::TokenCursorMixin<RustParserImpl>;

 public:
  explicit RustParserImpl(std::string_view src);
  RustParsedFile run();

 private:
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
