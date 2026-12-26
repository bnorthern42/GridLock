/**
 * @file RustCoreRefactors.hpp
 * @brief AST-backed Rust Rename (local, lifetime, shorthand struct, cross-file),
 *        Extract Variable / Constant / Function / Method, and Inline Variable / Function engines.
 */

#pragma once

#include "../RefactorTypes.hpp"
#include "../ast/PatchSet.hpp"
#include "RustParser.hpp"

#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace gridlock::core::refactor::rust {

/** @brief Sibling crate source file supplied for offline cross-file rename / signature / move plans. */
struct RustSiblingFile {
  DocumentId document;
  DocumentRevision revision;
  std::string sourceUtf8;
};

/** @brief Scope-aware single-file Rust rename (locals, params, items, lifetimes, shorthand struct `{ x }`). */
[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planRustRename(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection,
    std::string_view newName);

/** @brief Cross-file Rust rename for `pub` items referenced via `use` across sibling crate files. */
[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planRustCrossFileRename(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection,
    std::string_view newName,
    const std::vector<RustSiblingFile>& siblingFiles);

/** @brief Extracts selected Rust expression to `let [mut] <name> = <expr>;` (optionally all safe occurrences). */
[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planRustExtractVariable(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection,
    std::string_view variableName,
    bool replaceAllOccurrences = false,
    bool forceMutable = false);

/** @brief Extracts compile-time expression to module-level `const <NAME>: <T> = <expr>;`. */
[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planRustExtractConstant(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection,
    std::string_view constantName);

/**
 * @brief Extracts selected Rust statements/expression into a new `fn` or `impl` method with
 *        `ScopeGraph` flow analysis, generics/`where` filtering, `async`/`unsafe`/`?` propagation,
 *        `&mut` mutation detection, tuple multi-outputs, and partial-borrow warnings.
 */
[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planRustExtractFunction(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection,
    std::string_view functionName);

/** @brief Inlines a `let` variable binding at every read with precedence parenthesization and side-effect checks. */
[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planRustInlineVariable(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

/** @brief Inlines a Rust function/method call with temp bindings for multi-use side-effect args and alpha-renaming. */
[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planRustInlineFunction(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

}  // namespace gridlock::core::refactor::rust
