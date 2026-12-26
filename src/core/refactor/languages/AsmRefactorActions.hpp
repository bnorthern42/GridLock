/**
 * @file AsmRefactorActions.hpp
 * @brief Dialect-safe Assembly refactoring actions (Rename Label, Extract Equate, GAS Block Comment).
 */

#pragma once

#include "../RefactorAction.hpp"

#include <QStringView>

#include <memory>

namespace gridlock::core::refactor {

/** @brief Canonical action IDs for Assembly refactoring operations. */
inline constexpr QStringView kAsmRenameLabelActionId = u"refactor.rename_label";
inline constexpr QStringView kAsmExtractEquateActionId = u"refactor.extract_equate";

/** @brief Creates dialect-aware C-style block comment action (GAS only; NASM unsupported). */
[[nodiscard]] std::shared_ptr<const IRefactorAction> createAsmBlockCommentAction();

/** @brief Creates dialect-aware label rename action (NASM local `.loop` scoped to global label block). */
[[nodiscard]] std::shared_ptr<const IRefactorAction> createAsmRenameLabelAction();

/** @brief Creates dialect-aware constant/equate extraction (`equ` for NASM, `.equ` for GAS). */
[[nodiscard]] std::shared_ptr<const IRefactorAction> createAsmExtractEquateAction();

}  // namespace gridlock::core::refactor
