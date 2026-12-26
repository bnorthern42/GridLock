/**
 * @file RustParser.hpp
 * @brief Dedicated zero-regex Rust structural parser populating `ast::AstArena`,
 *        `ast::TokenStream`, `ast::ScopeGraph`, and rich item/function/struct/impl metadata.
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

namespace gridlock::core::refactor::rust {

/** @brief Parsed parameter descriptor inside a Rust `fn` signature. */
struct RustParamInfo {
  std::string name;
  std::string typeText;
  ast::SyntaxSpan span;
  ast::SyntaxSpan nameSpan;
  ast::SyntaxSpan typeSpan;
  bool isMut = false;
  bool isSelf = false;
};

/** @brief Parsed Rust function or `impl` method signature and body metadata. */
struct RustFnInfo {
  ast::NodeId nodeId = ast::kInvalidNodeId;
  ast::NodeId bodyNodeId = ast::kInvalidNodeId;
  ast::NodeId enclosingImplNode = ast::kInvalidNodeId;
  std::size_t enclosingImplIndex = static_cast<std::size_t>(-1);
  std::string name;
  std::string receiverText;
  ast::SyntaxSpan fullSpan;
  ast::SyntaxSpan attrsSpan;
  ast::SyntaxSpan visSpan;
  ast::SyntaxSpan nameSpan;
  ast::SyntaxSpan genericsSpan;
  ast::SyntaxSpan paramsSpan;
  ast::SyntaxSpan returnTypeSpan;
  ast::SyntaxSpan whereSpan;
  ast::SyntaxSpan bodySpan;
  std::vector<RustParamInfo> params;
  bool isAsync = false;
  bool isUnsafe = false;
  bool isConst = false;
  bool isMethod = false;
};

/** @brief Parsed Rust `use` import item. */
struct RustUseInfo {
  ast::NodeId nodeId = ast::kInvalidNodeId;
  ast::SyntaxSpan span;
  ast::SyntaxSpan visSpan;
  ast::SyntaxSpan pathSpan;
  std::string rawPath;
  bool isPub = false;
};

/** @brief Parsed named field of a Rust `struct`. */
struct RustFieldInfo {
  std::string name;
  std::string typeText;
  ast::SyntaxSpan span;
  ast::SyntaxSpan nameSpan;
  ast::SyntaxSpan visSpan;
};

/** @brief Parsed Rust `struct` definition. */
struct RustStructInfo {
  ast::NodeId nodeId = ast::kInvalidNodeId;
  std::string name;
  ast::SyntaxSpan fullSpan;
  ast::SyntaxSpan attrsSpan;
  ast::SyntaxSpan visSpan;
  ast::SyntaxSpan nameSpan;
  ast::SyntaxSpan bodySpan;
  std::vector<RustFieldInfo> fields;
};

/** @brief Parsed Rust inherent or trait `impl` block. */
struct RustImplInfo {
  ast::NodeId nodeId = ast::kInvalidNodeId;
  std::string targetTypeName;
  std::string traitName;
  ast::SyntaxSpan fullSpan;
  ast::SyntaxSpan genericsSpan;
  ast::SyntaxSpan traitSpan;
  ast::SyntaxSpan targetTypeSpan;
  ast::SyntaxSpan bodySpan;
  std::vector<std::size_t> methodIndices;
};

/** @brief Parsed top-level or module item (`fn`, `struct`, `enum`, `trait`, `impl`, `const`, `static`, `type`, `mod`). */
struct RustItemInfo {
  ast::NodeId nodeId = ast::kInvalidNodeId;
  ast::AstNodeKind kind = ast::AstNodeKind::Unknown;
  std::string name;
  ast::SyntaxSpan fullSpan;
  ast::SyntaxSpan attrsSpan;
  ast::SyntaxSpan visSpan;
  ast::SyntaxSpan nameSpan;
  ast::SyntaxSpan keywordSpan;
};

/** @brief Parsed `let` binding inside a function or block body. */
struct RustLetInfo {
  ast::NodeId nodeId = ast::kInvalidNodeId;
  std::size_t enclosingFnIndex = static_cast<std::size_t>(-1);
  std::string name;
  ast::SyntaxSpan stmtSpan;
  ast::SyntaxSpan nameSpan;
  ast::SyntaxSpan typeSpan;
  ast::SyntaxSpan initSpan;
  bool isMut = false;
  bool isLetElse = false;
};

/** @brief Complete structural parse artifact for a Rust source file. */
struct RustParsedFile {
  ast::AstArena arena;
  ast::TokenStream tokens;
  ast::ScopeGraph scopeGraph;
  ast::NodeId moduleNode = ast::kInvalidNodeId;

  std::vector<RustFnInfo> functions;
  std::vector<RustUseInfo> uses;
  std::vector<RustStructInfo> structs;
  std::vector<RustImplInfo> impls;
  std::vector<RustItemInfo> items;
  std::vector<RustLetInfo> lets;

  /** @brief Returns index into `functions` of the innermost function enclosing @p byteOffset. */
  [[nodiscard]] std::optional<std::size_t> enclosingFunctionIndex(std::uint64_t byteOffset) const noexcept;

  /** @brief Returns index into `impls` enclosing @p byteOffset, if any. */
  [[nodiscard]] std::optional<std::size_t> enclosingImplIndex(std::uint64_t byteOffset) const noexcept;

  /** @brief Returns index into `items` containing @p byteOffset, if any. */
  [[nodiscard]] std::optional<std::size_t> itemIndexAtOffset(std::uint64_t byteOffset) const noexcept;

  /** @brief Returns safe module insertion offset strictly after inner `#![...]` attrs and top-level `use` items. */
  [[nodiscard]] std::uint64_t moduleItemInsertionOffset() const noexcept;
};

/** @brief Returns true if @p word is a Rust strict or reserved keyword (excluding `r#` raw identifiers). */
[[nodiscard]] bool isRustKeyword(std::string_view word) noexcept;

/** @brief Returns true if @p name is a valid Rust identifier (including `r#<ident>`). */
[[nodiscard]] bool isValidRustIdentifier(std::string_view name) noexcept;

/** @brief Returns true if @p name is a valid Rust lifetime (`'a`, `'static`, etc.). */
[[nodiscard]] bool isValidRustLifetime(std::string_view name) noexcept;

/** @brief Returns the list of Rust keywords for fresh-name / conflict checks. */
[[nodiscard]] const std::vector<std::string_view>& rustKeywords();

/** @brief Returns the capability-based `SyntaxLexProfile` preset for Rust source files. */
[[nodiscard]] constexpr ast::SyntaxLexProfile rustLexProfile() noexcept {
  return ast::SyntaxLexProfile{
      .blockComments = ast::BlockCommentStyle::Nested,
      .rawStrings = ast::RawStringStyle::HashDelimited,
      .singleQuotes = ast::SingleQuoteRole::CharOrLifetimeTick,
      .atIdentifiers = ast::AtIdentifierStyle::None,
      .rawHashIdentifiers = true,
      .bytePrefixQuotes = true,
  };
}

/** @brief Parses @p sourceUtf8 into a full `RustParsedFile` without regexes or crashes on malformed EOF. */
[[nodiscard]] RustParsedFile parseRustFile(std::string_view sourceUtf8);

}  // namespace gridlock::core::refactor::rust
