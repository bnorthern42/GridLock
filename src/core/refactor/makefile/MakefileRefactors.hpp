/**
 * @file MakefileRefactors.hpp
 * @brief Structural AST-backed Makefile refactoring planners producing `ast::PatchSet`.
 */

#pragma once

#include "../RefactorTypes.hpp"
#include "../ast/PatchSet.hpp"
#include "../ast/SyntaxSpan.hpp"

#include <expected>
#include <string_view>

namespace gridlock::core::refactor::makefile {

using ast::PatchSet;
using ast::SyntaxSpan;

/** @brief Renames a Make variable, `define` macro, or rule target at @p selection. */
[[nodiscard]] std::expected<PatchSet, RefactorError> planMakefileRename(
    std::string_view sourceUtf8,
    const DocumentId& docId,
    const DocumentRevision& rev,
    SyntaxSpan selection,
    std::string_view newName);

/** @brief Extracts selected text into a new `NAME := <selection>` variable and replaces with `$(NAME)`. */
[[nodiscard]] std::expected<PatchSet, RefactorError> planMakefileExtractVariable(
    std::string_view sourceUtf8,
    const DocumentId& docId,
    const DocumentRevision& rev,
    SyntaxSpan selection,
    std::string_view varName);

/** @brief Extracts selected recipe lines or expression into a `define <name> ... endef` macro and `$(call <name>)`. */
[[nodiscard]] std::expected<PatchSet, RefactorError> planMakefileExtractDefine(
    std::string_view sourceUtf8,
    const DocumentId& docId,
    const DocumentRevision& rev,
    SyntaxSpan selection,
    std::string_view macroName);

/** @brief Extracts selected recipe lines into a new `.PHONY` helper target added as a prerequisite. */
[[nodiscard]] std::expected<PatchSet, RefactorError> planMakefileExtractTarget(
    std::string_view sourceUtf8,
    const DocumentId& docId,
    const DocumentRevision& rev,
    SyntaxSpan selection,
    std::string_view targetName);

/** @brief Inlines a single-assignment variable into all `$(VAR)` / `${VAR}` references and removes its declaration. */
[[nodiscard]] std::expected<PatchSet, RefactorError> planMakefileInlineVariable(
    std::string_view sourceUtf8,
    const DocumentId& docId,
    const DocumentRevision& rev,
    SyntaxSpan selection);

/** @brief Inlines a `define` macro call (`$(call MACRO,args...)`) or all calls from its `define` block. */
[[nodiscard]] std::expected<PatchSet, RefactorError> planMakefileInlineDefine(
    std::string_view sourceUtf8,
    const DocumentId& docId,
    const DocumentRevision& rev,
    SyntaxSpan selection);

/** @brief Converts `=` <-> `:=` assignment flavor on the variable declaration at @p selection. */
[[nodiscard]] std::expected<PatchSet, RefactorError> planMakefileConvertAssignmentFlavor(
    std::string_view sourceUtf8,
    const DocumentId& docId,
    const DocumentRevision& rev,
    SyntaxSpan selection);

/** @brief Inverts an `ifeq`/`ifneq`/`ifdef`/`ifndef` ... `else` ... `endif` block and swaps branches. */
[[nodiscard]] std::expected<PatchSet, RefactorError> planMakefileInvertConditional(
    std::string_view sourceUtf8,
    const DocumentId& docId,
    const DocumentRevision& rev,
    SyntaxSpan selection);

/** @brief Adds the target at @p selection to `.PHONY:` (creating `.PHONY:` if absent). */
[[nodiscard]] std::expected<PatchSet, RefactorError> planMakefileSyncPhony(
    std::string_view sourceUtf8,
    const DocumentId& docId,
    const DocumentRevision& rev,
    SyntaxSpan selection);

/** @brief Converts a single-stem explicit rule (e.g. `foo.o: foo.c`) into a pattern rule (`%.o: %.c`) using `$@`/`$<`. */
[[nodiscard]] std::expected<PatchSet, RefactorError> planMakefileConvertToPatternRule(
    std::string_view sourceUtf8,
    const DocumentId& docId,
    const DocumentRevision& rev,
    SyntaxSpan selection);

/** @brief Deduplicates and sorts `.PHONY` target lists and contiguous `include` blocks. */
[[nodiscard]] std::expected<PatchSet, RefactorError> planMakefileOrganize(
    std::string_view sourceUtf8,
    const DocumentId& docId,
    const DocumentRevision& rev);

}  // namespace gridlock::core::refactor::makefile
