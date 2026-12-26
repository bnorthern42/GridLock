/**
 * @file ZigCoreRefactors.hpp
 * @brief AST-backed Zig Rename (local, quoted @"...", block labels, cross-file),
 *        Extract Const/Var/Top-Level Const, Extract Function/Method (`!T`, `*T`, `self`,
 *        multi-output struct, `defer` warnings), and Inline Const/Var/Function engines.
 */

#pragma once

#include "ZigParser.hpp"

#include "../RefactorTypes.hpp"
#include "../ast/PatchSet.hpp"

#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace gridlock::core::refactor::zig {

struct ZigSiblingFile {
  DocumentId document;
  DocumentRevision revision;
  std::string sourceUtf8;
};

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planZigRename(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection,
    std::string_view newName);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planZigCrossFileRename(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection,
    std::string_view newName,
    const std::vector<ZigSiblingFile>& siblingFiles);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planZigExtractVariable(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection,
    std::string_view variableName,
    bool replaceAllOccurrences = false,
    bool forceMutable = false);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planZigExtractConstant(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection,
    std::string_view constantName);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planZigExtractFunction(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection,
    std::string_view functionName);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planZigInlineVariable(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planZigInlineFunction(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

}  // namespace gridlock::core::refactor::zig
