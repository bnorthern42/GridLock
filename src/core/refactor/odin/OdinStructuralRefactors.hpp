/**
 * @file OdinStructuralRefactors.hpp
 * @brief AST-backed Odin Change Signature, Move Decl Up/Down & Same-Package File Move,
 *        Organize/Prune Imports, Invert `if` (with `init;` clause), `if`/`else if` <-> `switch`,
 *        Fill Missing Enum Cases / Struct Fields, `#partial switch` toggle, Expand `using`,
 *        Positional <-> Named Arguments, `if !ok` -> `or_return`, Wrap/Unwrap, `@(test)` Stub,
 *        and Multi-Line List Toggle.
 */

#pragma once

#include "OdinCoreRefactors.hpp"

#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gridlock::core::refactor::odin {

enum class OdinVisibility : std::uint8_t {
  Exported,
  Private,
  PrivateFile,
};

struct OdinParamSpec {
  int originalIndex = -1;
  std::string name;
  std::string typeText;
  std::string defaultValueText;  // Written in signature (`scale: int = 1`).
  std::string defaultCallArg;    // Inserted at call sites when originalIndex == -1.
};

struct OdinSignatureChange {
  std::optional<std::string> newName;
  std::optional<OdinVisibility> visibility;
  std::optional<std::vector<std::string>> newReturns;
  std::vector<OdinParamSpec> newParams;
};

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planOdinChangeSignature(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection,
    const OdinSignatureChange& change);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planOdinMoveDeclUpDown(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection,
    bool moveUp);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planOdinMoveDeclToFile(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection,
    const QString& targetFileStem);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planOdinOrganizeImports(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planOdinInvertIf(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planOdinConvertIfSwitch(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planOdinFillMissingCasesOrFields(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planOdinTogglePartialSwitch(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planOdinExpandUsing(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planOdinToggleNamedArgs(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planOdinConvertIfNotOkToOrReturn(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planOdinWrapSelection(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection,
    std::string_view wrapperKind);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planOdinUnwrapSelection(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planOdinGenerateTestStub(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planOdinToggleMultilineList(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const ast::SyntaxSpan& selection);

}  // namespace gridlock::core::refactor::odin
