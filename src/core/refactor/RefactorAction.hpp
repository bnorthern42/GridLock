/**
 * @file RefactorAction.hpp
 * @brief Polymorphic refactoring action interface, strongly typed argument payloads, and context.
 */

#pragma once

#include "RefactorTypes.hpp"

#include <QString>
#include <QStringView>

#include <cstdint>
#include <stop_token>
#include <variant>

namespace gridlock::core::refactor {

/** @brief Canonical shared action IDs reused across multi-language refactoring providers. */
namespace StandardActionIds {
inline constexpr QStringView kRenameLocalActionId = u"refactor.rename_local";
inline constexpr QStringView kExtractVariableActionId = u"refactor.extract_variable";
inline constexpr QStringView kExtractFunctionActionId = u"refactor.extract_function";
}  // namespace StandardActionIds

/** @brief Minimum level of code analysis required to plan a refactoring action. */
enum class AnalysisRequirement : std::uint8_t {
  Text,
  SyntaxTree,
  SemanticModel,
  WorkspaceIndex,
  LanguageServer,
};

/** @brief Static metadata describing a single polymorphic refactoring operation. */
struct ActionDescriptor {
  QString id;
  QString title;
  QString category;
  AnalysisRequirement requirement = AnalysisRequirement::Text;
  bool supportsMultiFile = false;

  bool operator==(const ActionDescriptor&) const noexcept = default;
};

/** @brief Immutable per-request snapshot and cursor/selection context passed to actions. */
struct RefactorContext {
  DocumentSnapshot document;
  LanguageContext language;
  ByteRange selection;
  bool readOnly = false;
};

/** @brief Empty argument payload for actions requiring no extra user input. */
struct NoArgs {
  bool operator==(const NoArgs&) const noexcept = default;
};

/** @brief Arguments for comment-toggling actions. */
struct ToggleCommentArgs {
  bool operator==(const ToggleCommentArgs&) const noexcept = default;
};

/** @brief Arguments for symbol rename actions. */
struct RenameArgs {
  QString newName;

  bool operator==(const RenameArgs&) const noexcept = default;
};

/** @brief Arguments for extract-function actions. */
struct ExtractFunctionArgs {
  QString functionName;

  bool operator==(const ExtractFunctionArgs&) const noexcept = default;
};

/** @brief Arguments for extract-variable actions. */
struct ExtractVariableArgs {
  QString variableName;

  bool operator==(const ExtractVariableArgs&) const noexcept = default;
};

/** @brief Extensible payload for custom or plugin-defined actions. */
struct CustomActionArgs {
  QString payload;

  bool operator==(const CustomActionArgs&) const noexcept = default;
};

/** @brief Strongly typed variant carrying operation-specific arguments without editor coupling. */
using ActionArguments = std::variant<NoArgs,
                                     ToggleCommentArgs,
                                     RenameArgs,
                                     ExtractFunctionArgs,
                                     ExtractVariableArgs,
                                     CustomActionArgs>;

/**
 * @class IRefactorAction
 * @brief Pure polymorphic planner representing one refactoring operation.
 *        Actions inspect immutable snapshots and return a RefactorPlan without mutating buffers.
 */
class IRefactorAction {
 public:
  virtual ~IRefactorAction() = default;

  IRefactorAction(const IRefactorAction&) = delete;
  IRefactorAction& operator=(const IRefactorAction&) = delete;
  IRefactorAction(IRefactorAction&&) = delete;
  IRefactorAction& operator=(IRefactorAction&&) = delete;

  /** @brief Returns static identity, UI title, category, and analysis requirements. */
  [[nodiscard]] virtual ActionDescriptor descriptor() const = 0;

  /** @brief Evaluates whether this action is currently available for @p ctx. */
  [[nodiscard]] virtual Availability availability(const RefactorContext& ctx) const = 0;

  /**
   * @brief Computes a pure RefactorPlan for @p ctx and @p args, honoring cooperative cancellation.
   */
  [[nodiscard]] virtual PlanResult plan(const RefactorContext& ctx,
                                        const ActionArguments& args,
                                        std::stop_token stop = {}) const = 0;

 protected:
  IRefactorAction() = default;
};

}  // namespace gridlock::core::refactor
