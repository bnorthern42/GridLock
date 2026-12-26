/**
 * @file OdinParser.hpp
 * @brief Zero-regex structural Odin parser into `ast::AstArena` + `ast::ScopeGraph`
 *        with package, import, proc (grouped/default/using/poly params, named/multi returns,
 *        calling conventions, attributes), struct/enum/union, local, and directive metadata.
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

namespace gridlock::core::refactor::odin {

struct OdinImportInfo {
  ast::NodeId nodeId = ast::kInvalidNodeId;
  std::string alias;          // Empty if unaliased.
  std::string rawPath;        // e.g. "core:fmt", "base:runtime", "shared:foo"
  std::string effectiveName;  // alias if present, else last path segment after `:` or `/`.
  std::string collection;     // "base", "core", "vendor", custom collection, or "".
  ast::SyntaxSpan fullSpan;
  ast::SyntaxSpan aliasSpan;
  ast::SyntaxSpan pathSpan;
};

struct OdinParamInfo {
  std::string name;
  std::string typeText;
  std::string defaultValueText;
  ast::SyntaxSpan span;
  ast::SyntaxSpan nameSpan;
  ast::SyntaxSpan typeSpan;
  bool isUsing = false;
  bool isPoly = false;
  bool isVariadic = false;
};

struct OdinReturnInfo {
  std::string name;  // Empty if unnamed return.
  std::string typeText;
  ast::SyntaxSpan nameSpan;
};

struct OdinProcInfo {
  ast::NodeId nodeId = ast::kInvalidNodeId;
  ast::NodeId bodyNodeId = ast::kInvalidNodeId;
  std::string name;
  std::string callingConv;  // "", "c", "contextless", etc.
  ast::SyntaxSpan fullSpan;
  ast::SyntaxSpan attrsSpan;
  ast::SyntaxSpan nameSpan;
  ast::SyntaxSpan paramsSpan;
  ast::SyntaxSpan returnSpan;
  ast::SyntaxSpan bodySpan;
  bool isPrivate = false;
  bool isPrivateFile = false;
  bool isTest = false;
  std::vector<OdinParamInfo> params;
  std::vector<OdinReturnInfo> returns;
};

struct OdinFieldInfo {
  std::string name;
  std::string typeText;
  ast::SyntaxSpan fullSpan;
  ast::SyntaxSpan nameSpan;
  bool isUsing = false;
};

struct OdinTypeDeclInfo {
  ast::NodeId nodeId = ast::kInvalidNodeId;
  ast::AstNodeKind kind = ast::AstNodeKind::StructDecl;  // StructDecl or EnumDecl
  std::string name;
  std::string keyword;  // "struct", "enum", "union"
  ast::SyntaxSpan fullSpan;
  ast::SyntaxSpan attrsSpan;
  ast::SyntaxSpan nameSpan;
  ast::SyntaxSpan bodySpan;
  std::vector<OdinFieldInfo> fields;
  std::vector<std::string> enumVariants;
};

struct OdinDeclInfo {
  ast::NodeId nodeId = ast::kInvalidNodeId;
  ast::AstNodeKind kind = ast::AstNodeKind::Unknown;
  std::string name;
  ast::SyntaxSpan fullSpan;
  ast::SyntaxSpan attrsSpan;
  ast::SyntaxSpan nameSpan;
  bool isPrivate = false;
  bool isPrivateFile = false;
};

struct OdinLocalInfo {
  ast::NodeId nodeId = ast::kInvalidNodeId;
  std::size_t enclosingProcIndex = static_cast<std::size_t>(-1);
  std::string name;
  ast::SyntaxSpan stmtSpan;
  ast::SyntaxSpan nameSpan;
  ast::SyntaxSpan typeSpan;
  ast::SyntaxSpan initSpan;
  bool isConst = false;
  bool isUsing = false;
};

struct OdinParsedFile {
  ast::AstArena arena;
  ast::TokenStream tokens;
  ast::ScopeGraph scopeGraph;
  ast::NodeId moduleNode = ast::kInvalidNodeId;

  std::string packageName;
  ast::SyntaxSpan packageSpan;
  std::vector<OdinImportInfo> imports;
  std::vector<OdinProcInfo> procs;
  std::vector<OdinTypeDeclInfo> structs;
  std::vector<OdinDeclInfo> decls;
  std::vector<OdinLocalInfo> locals;

  [[nodiscard]] std::optional<std::size_t> enclosingProcIndex(
      std::uint64_t byteOffset) const noexcept;
  [[nodiscard]] std::optional<std::size_t> declIndexAtOffset(
      std::uint64_t byteOffset) const noexcept;
  [[nodiscard]] std::uint64_t packageItemInsertionOffset() const noexcept;
};

[[nodiscard]] const std::vector<std::string_view>& odinKeywords();
[[nodiscard]] bool isOdinKeyword(std::string_view word) noexcept;
[[nodiscard]] bool isValidOdinIdentifier(std::string_view name) noexcept;
/** @brief Returns the capability-based `SyntaxLexProfile` preset for Odin source files. */
[[nodiscard]] constexpr ast::SyntaxLexProfile odinLexProfile() noexcept {
  return ast::SyntaxLexProfile{
      .blockComments = ast::BlockCommentStyle::Nested,
      .rawStrings = ast::RawStringStyle::BacktickLiteral,
      .singleQuotes = ast::SingleQuoteRole::CharLiteral,
      .atIdentifiers = ast::AtIdentifierStyle::None,
      .rawHashIdentifiers = false,
      .bytePrefixQuotes = true,
  };
}

[[nodiscard]] OdinParsedFile parseOdinFile(std::string_view sourceUtf8);

}  // namespace gridlock::core::refactor::odin
