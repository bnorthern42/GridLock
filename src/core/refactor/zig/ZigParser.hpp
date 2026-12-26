/**
 * @file ZigParser.hpp
 * @brief Zero-regex structural Zig parser into `ast::AstArena` + `ast::ScopeGraph`
 *        with rich import, container (struct/enum/union), function/method, local, label,
 *        and test metadata for IDE-grade Zig refactorings.
 */

#pragma once

#include "../ast/AstArena.hpp"
#include "../ast/ScopeGraph.hpp"
#include "../ast/SyntaxSpan.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gridlock::core::refactor::zig {

struct ZigImportInfo {
  ast::NodeId nodeId = ast::kInvalidNodeId;
  std::string alias;
  std::string targetPath;
  ast::SyntaxSpan fullSpan;
  ast::SyntaxSpan visSpan;
  ast::SyntaxSpan aliasSpan;
  ast::SyntaxSpan pathSpan;
  bool isPub = false;
};

struct ZigParamInfo {
  std::string name;
  std::string typeText;
  ast::SyntaxSpan span;
  ast::SyntaxSpan nameSpan;
  ast::SyntaxSpan typeSpan;
  bool isComptime = false;
  bool isNoalias = false;
  bool isAnytype = false;
  bool isSelf = false;
};

struct ZigFnInfo {
  ast::NodeId nodeId = ast::kInvalidNodeId;
  ast::NodeId bodyNodeId = ast::kInvalidNodeId;
  std::size_t enclosingContainerIndex = static_cast<std::size_t>(-1);
  ast::NodeId enclosingContainerNode = ast::kInvalidNodeId;
  std::string name;
  ast::SyntaxSpan fullSpan;
  ast::SyntaxSpan visSpan;
  ast::SyntaxSpan fnKwSpan;
  ast::SyntaxSpan nameSpan;
  ast::SyntaxSpan paramsSpan;
  ast::SyntaxSpan returnTypeSpan;
  ast::SyntaxSpan bodySpan;
  bool isPub = false;
  bool isExport = false;
  bool isExtern = false;
  bool isInline = false;
  bool isMethod = false;
  bool returnsErrorUnion = false;
  bool returnsOptional = false;
  std::vector<ZigParamInfo> params;
};

struct ZigFieldInfo {
  std::string name;
  std::string typeText;
  ast::SyntaxSpan fullSpan;
  ast::SyntaxSpan nameSpan;
  bool hasDefault = false;
};

struct ZigContainerInfo {
  ast::NodeId nodeId = ast::kInvalidNodeId;
  ast::AstNodeKind kind = ast::AstNodeKind::StructDecl;  // StructDecl or EnumDecl
  std::string name;
  std::string containerKeyword;  // "struct", "enum", "union"
  ast::SyntaxSpan fullSpan;
  ast::SyntaxSpan visSpan;
  ast::SyntaxSpan nameSpan;
  ast::SyntaxSpan bodySpan;
  bool isPub = false;
  std::vector<ZigFieldInfo> fields;
  std::vector<std::string> enumVariants;
  std::vector<std::size_t> methodIndices;
};

struct ZigDeclInfo {
  ast::NodeId nodeId = ast::kInvalidNodeId;
  ast::AstNodeKind kind = ast::AstNodeKind::Unknown;
  std::string name;
  ast::SyntaxSpan fullSpan;
  ast::SyntaxSpan visSpan;
  ast::SyntaxSpan nameSpan;
  ast::SyntaxSpan keywordSpan;
  bool isPub = false;
};

struct ZigLocalInfo {
  ast::NodeId nodeId = ast::kInvalidNodeId;
  std::size_t enclosingFnIndex = static_cast<std::size_t>(-1);
  std::string name;
  ast::SyntaxSpan stmtSpan;
  ast::SyntaxSpan keywordSpan;
  ast::SyntaxSpan nameSpan;
  ast::SyntaxSpan typeSpan;
  ast::SyntaxSpan initSpan;
  bool isVar = false;
};

struct ZigLabelInfo {
  std::string name;
  std::size_t enclosingFnIndex = static_cast<std::size_t>(-1);
  ast::SyntaxSpan declSpan;
  std::vector<ast::SyntaxSpan> refSpans;
};

struct ZigTestInfo {
  ast::NodeId nodeId = ast::kInvalidNodeId;
  std::string name;
  ast::SyntaxSpan fullSpan;
  ast::SyntaxSpan bodySpan;
};

struct ZigParsedFile {
  ast::AstArena arena;
  ast::TokenStream tokens;
  ast::ScopeGraph scopeGraph;
  ast::NodeId moduleNode = ast::kInvalidNodeId;

  std::vector<ZigImportInfo> imports;
  std::vector<ZigFnInfo> functions;
  std::vector<ZigContainerInfo> containers;
  std::vector<ZigDeclInfo> decls;
  std::vector<ZigLocalInfo> locals;
  std::vector<ZigLabelInfo> labels;
  std::vector<ZigTestInfo> tests;

  [[nodiscard]] std::optional<std::size_t> enclosingFunctionIndex(
      std::uint64_t byteOffset) const noexcept;
  [[nodiscard]] std::optional<std::size_t> enclosingContainerIndex(
      std::uint64_t byteOffset) const noexcept;
  [[nodiscard]] std::optional<std::size_t> declIndexAtOffset(
      std::uint64_t byteOffset) const noexcept;
  [[nodiscard]] std::uint64_t containerItemInsertionOffset() const noexcept;
};

[[nodiscard]] const std::vector<std::string_view>& zigKeywords();
[[nodiscard]] bool isZigKeyword(std::string_view word) noexcept;
[[nodiscard]] bool isValidZigIdentifier(std::string_view name) noexcept;
/** @brief Returns the capability-based `SyntaxLexProfile` preset for Zig source files. */
[[nodiscard]] constexpr ast::SyntaxLexProfile zigLexProfile() noexcept {
  return ast::SyntaxLexProfile{
      .blockComments = ast::BlockCommentStyle::None,
      .rawStrings = ast::RawStringStyle::LinePrefixBackslash,
      .singleQuotes = ast::SingleQuoteRole::CharLiteral,
      .atIdentifiers = ast::AtIdentifierStyle::QuotedOrBuiltin,
      .rawHashIdentifiers = false,
      .bytePrefixQuotes = true,
  };
}

[[nodiscard]] ZigParsedFile parseZigFile(std::string_view sourceUtf8);

}  // namespace gridlock::core::refactor::zig
