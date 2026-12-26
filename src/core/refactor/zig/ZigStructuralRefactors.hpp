/**
 * @file ZigStructuralRefactors.hpp
 * @brief AST-backed Zig Change Signature, Move Decl, Free `fn` <-> Container Method,
 *        Organize/Prune `@import`, Toggle `const`/`var`, Invert `if`, `if`/`else if` <-> `switch`,
 *        Fill Missing Struct Fields / Enum Switch Prongs, `catch unreachable` <-> `try`,
 *        Wrap/Unwrap, Test Stub Generator, and Multi-Line Trailing-Comma List Toggle.
 */

#pragma once

#include "ZigCoreRefactors.hpp"

#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gridlock::core::refactor::zig {

struct ZigParamSpec {
  int originalIndex = -1;  // >= 0 maps existing param; -1 inserts new param.
  std::string name;
  std::string typeText;
  std::string defaultCallArg;  // Inserted at call sites when originalIndex == -1.
};

struct ZigSignatureChange {
  std::optional<std::string> newName;
  std::optional<bool> makePublic;
  std::optional<bool> wrapErrorUnion;  // true -> ensure `!` return; false -> strip leading `!`.
  std::vector<ZigParamSpec> newParams;
};

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planZigChangeSignature(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection,
    const ZigSignatureChange& change);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planZigMoveDeclUpDown(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection,
    bool moveUp);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planZigMoveDeclToFile(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection,
    const QString& targetModuleName);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planZigConvertFnMethod(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planZigOrganizeImports(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planZigToggleConstVar(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planZigInvertIf(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planZigConvertIfSwitch(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planZigFillMissingFieldsOrProngs(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planZigToggleCatchTry(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planZigWrapSelection(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection,
    std::string_view wrapperKind);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planZigUnwrapSelection(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planZigGenerateTestStub(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planZigToggleMultilineList(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

}  // namespace gridlock::core::refactor::zig
