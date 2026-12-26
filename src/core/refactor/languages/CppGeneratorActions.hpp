/**
 * @file CppGeneratorActions.hpp
 * @brief Polymorphic `IRefactorAction` factories wrapping C/C++ constructor, Rule of 5 special
 *        members, comparison operators, and paired header/source definition moves.
 */

#pragma once

#include "../RefactorAction.hpp"

#include <QString>

#include <memory>

namespace gridlock::core::refactor {

/** @brief Returns a pure `IRefactorAction` for C++ Constructor generation. */
[[nodiscard]] std::shared_ptr<const IRefactorAction> makeGenerateConstructorAction();

/** @brief Returns a pure `IRefactorAction` for C++ Rule of 5 Special Members generation. */
[[nodiscard]] std::shared_ptr<const IRefactorAction> makeGenerateSpecialMembersAction();

/** @brief Returns a pure `IRefactorAction` for C++ Comparison Operators generation. */
[[nodiscard]] std::shared_ptr<const IRefactorAction> makeGenerateComparisonAction();

/**
 * @brief Returns a pure multi-file `IRefactorAction` moving C/C++ definitions between paired
 *        header and source snapshots via `RefactorContext::companionDocument`.
 */
[[nodiscard]] std::shared_ptr<const IRefactorAction> makeMoveHeaderSourceAction(
    QString requiredLanguageId);

}  // namespace gridlock::core::refactor
