/**
 * @file AsmRefactorEngine.hpp
 * @brief Public API and canonical action IDs for GridLock's AST/CFG-backed Assembly
 *        refactoring engine (NASM, GAS x86-64 AT&T/Intel, GAS AArch64, GAS ARM32).
 */

#pragma once

#include "../ast/PatchSet.hpp"
#include "AsmCfgLiveness.hpp"

#include <QString>
#include <QStringView>

#include <expected>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace gridlock::core::refactor::asm_engine {

// New AST/CFG-backed Assembly action IDs (keeping Prompt 655's `refactor.rename_label`
// and `refactor.extract_equate` backward compatible).
inline constexpr QStringView kAsmInlineEquateActionId = u"asm.inline_equate";
inline constexpr QStringView kAsmConvertDataWidthActionId = u"asm.convert_data_width";
inline constexpr QStringView kAsmExtractRodataActionId = u"asm.extract_rodata";
inline constexpr QStringView kAsmOrganizeDirectivesActionId = u"asm.organize_directives";
inline constexpr QStringView kAsmMoveRoutineToFileActionId = u"asm.move_routine_to_file";
inline constexpr QStringView kAsmExtractSubroutineActionId = u"asm.extract_subroutine";
inline constexpr QStringView kAsmInlineSubroutineActionId = u"asm.inline_subroutine";
inline constexpr QStringView kAsmInvertBranchActionId = u"asm.invert_branch";
inline constexpr QStringView kAsmRenameRegisterActionId = u"asm.rename_register";
inline constexpr QStringView kAsmGeneratePrologueEpilogueActionId = u"asm.generate_prologue_epilogue";
inline constexpr QStringView kAsmExtractStackSlotAliasActionId = u"asm.extract_stack_slot_alias";
inline constexpr QStringView kAsmExtractMacroActionId = u"asm.extract_macro";
inline constexpr QStringView kAsmInlineMacroActionId = u"asm.inline_macro";
inline constexpr QStringView kAsmConvertAttIntelActionId = u"asm.convert_att_intel";
inline constexpr QStringView kAsmFormatAlignActionId = u"asm.format_align";

using SiblingFilesMap = std::unordered_map<std::string, std::pair<std::string, DocumentRevision>>;

// --- Rename, Equates, Data, Directives & Move (`AsmRefactorRenameData.cpp`) ---

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planAsmRenameSymbolOrLabel(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection,
    std::string_view newName,
    const SiblingFilesMap* siblingFiles = nullptr);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planAsmExtractEquate(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection,
    std::string_view constName,
    bool replaceAllDuplicates = false);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planAsmInlineEquate(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planAsmConvertDataWidth(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection,
    std::string_view targetDirective = {});

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planAsmExtractToRodata(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection,
    std::string_view labelName = {});

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planAsmOrganizeDirectives(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planAsmMoveRoutineToFile(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection,
    const QString& targetFileStem);

// --- Subroutine, Branch, Register, ABI & Macro (`AsmRefactorControlAbi.cpp`) ---

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planAsmExtractSubroutine(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection,
    std::string_view subroutineName);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planAsmInlineSubroutine(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planAsmInvertBranch(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planAsmRenameRegister(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection,
    std::string_view targetRegName);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planAsmGeneratePrologueEpilogue(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planAsmExtractStackSlotAlias(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection,
    std::string_view aliasName);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planAsmExtractMacro(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection,
    std::string_view macroName);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planAsmInlineMacro(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection);

// --- AT&T <-> Intel & Column Alignment (`AsmRefactorSyntaxAndFormat.cpp`) ---

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planAsmConvertAttIntel(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection,
    bool toIntel);

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> planAsmFormatAlign(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed);

}  // namespace gridlock::core::refactor::asm_engine
