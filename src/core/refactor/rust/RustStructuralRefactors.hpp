/**
 * @file RustStructuralRefactors.hpp
 * @brief AST-backed Rust Change Signature, Move Item / Module, Free `fn` <-> `impl` Method,
 *        Organize `use` Imports, Path Qualification, Visibility Cycling, and Idiom/Control-Flow Rewrites.
 */

#pragma once

#include "../RefactorTypes.hpp"
#include "../ast/PatchSet.hpp"
#include "RustCoreRefactors.hpp"
#include "RustParser.hpp"

#include <QString>

#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gridlock::core::refactor::rust {

/** @brief Single parameter entry in a `RustSignatureChange` plan. */
struct RustParamSpec {
  int originalIndex = -1;  ///< `>= 0` reuses/moves/renames existing param; `< 0` adds a new param.
  std::string name;
  std::string typeText;
  std::string defaultCallArg;  ///< Argument inserted at call sites for newly added parameters.
};

/** @brief Declarative signature transformation for `planRustChangeSignature`. */
struct RustSignatureChange {
  std::vector<RustParamSpec> newParams;
  std::optional<bool> makePublic;      ///< `true` adds `pub`, `false` strips `pub(...)`.
  std::optional<std::string> newReturnType;
};

/** @brief Rewrites a Rust function signature (add/remove/reorder/rename params, visibility) and call sites. */
[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planRustChangeSignature(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection,
    const RustSignatureChange& change,
    const std::vector<RustSiblingFile>& siblingFiles = {});

/** @brief Swaps the selected top-level item with its preceding (`moveUp=true`) or following sibling item. */
[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planRustMoveItemUpDown(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection,
    bool moveUp);

/**
 * @brief Moves the top-level item at @p selection into sibling module `<moduleName>.rs`,
 *        auto-inserting `mod <moduleName>;`, adjusting private items to `pub(crate)`, and
 *        adding `use <moduleName>::<Item>;` in the originating file.
 */
[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planRustMoveItemToModule(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection,
    const QString& moduleName,
    std::optional<std::string> existingTargetModuleContent = std::nullopt);

/** @brief Converts a free `fn f(x: &T, ...)` <-> `impl T { fn f(&self, ...) }` and updates call sites. */
[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planRustConvertFnMethod(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

/** @brief Sorts, groups (`std`/external/`crate`), merges nested `{a, b}`, and drops unused single-file `use` imports. */
[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planRustOrganizeUses(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision);

/** @brief Replaces a qualified path (`std::collections::HashMap`) with short name + top-level `use`. */
[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planRustReplacePathWithUse(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

/** @brief Cycles item visibility: private -> `pub(crate)` -> `pub(super)` -> `pub` -> private. */
[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planRustCycleVisibility(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

/** @brief Inverts `if cond { A } else { B }` with comparison flipping / De Morgan and branch swap. */
[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planRustInvertIf(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

/** @brief Converts `if let Pat = expr { A } else { B }` <-> `match expr { Pat => A, _ => B }`. */
[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planRustConvertIfLetMatch(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

/** @brief Toggles a `match` arm body between single expression (`Pat => expr,`) and block (`Pat => { expr }`). */
[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planRustToggleMatchArmBlock(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

/** @brief Fills missing struct literal fields with `field: todo!()` from struct definitions in file/workspace. */
[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planRustFillStructFields(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

/** @brief Wraps selection in `if`, `match`, `loop`, `unsafe`, `Some`, `Ok`, or `Err`. */
[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planRustWrapSelection(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection,
    std::string_view wrapperKind);

/** @brief Unwraps single-expression `Some(x)`, `Ok(x)`, `Err(x)`, or `{ x }` at @p selection. */
[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planRustUnwrapSelection(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

/** @brief Converts `let x = match expr { Some(v) => v, None => diverge };` -> `let Some(x) = expr else { diverge };`. */
[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planRustConvertMatchToLetElse(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

/** @brief Adds or toggles a `#[derive(Debug, Clone)]` attribute on a struct/enum item. */
[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planRustToggleDerive(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection,
    std::string_view deriveTrait = "Debug");

/** @brief Toggles a parenthesized parameter or argument list between single-line and multi-line formatting. */
[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planRustToggleMultilineList(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

/** @brief Converts `expr.unwrap()` -> `expr?` when the enclosing function returns `Result` or `Option`. */
[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planRustUnwrapToQuestionMark(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

/** @brief Toggles a tail expression `expr` <-> `return expr;` inside a Rust function body. */
[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planRustToggleExplicitReturn(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

}  // namespace gridlock::core::refactor::rust
