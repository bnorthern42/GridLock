/**
 * @file OdinCoreRefactors.hpp
 * @brief AST-backed Odin Rename (local, param + named-arg call labels, package-level),
 *        Extract Variable (`:=`), Extract Package Constant (`::`), Extract Procedure
 *        (multi-return `-> (T1, T2)`, `^T` pointer mutation, `or_return`, `defer` & calling-conv
 *        warnings), and Inline Variable/Procedure (named args, defaults, multi-return, safety).
 */

#pragma once

#include "OdinParser.hpp"

#include "../RefactorTypes.hpp"
#include "../ast/PatchSet.hpp"

#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace gridlock::core::refactor::odin {

struct OdinSiblingFile {
  DocumentId document;
  DocumentRevision revision;
  std::string sourceUtf8;
};

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planOdinRename(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection,
    std::string_view newName);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planOdinPackageRename(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection,
    std::string_view newName,
    const std::vector<OdinSiblingFile>& siblingFiles);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planOdinExtractVariable(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection,
    std::string_view variableName,
    bool replaceAllOccurrences = false);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planOdinExtractConstant(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection,
    std::string_view constantName);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planOdinExtractProc(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection,
    std::string_view procName);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planOdinInlineVariable(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planOdinInlineProc(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

}  // namespace gridlock::core::refactor::odin
