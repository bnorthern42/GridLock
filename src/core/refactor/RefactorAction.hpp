/**
 * @file RefactorAction.hpp
 * @brief Polymorphic refactoring action interface, strongly typed argument payloads, and context.
 */

#pragma once

#include "RefactorTypes.hpp"

#include <QString>
#include <QStringView>

#include <cstdint>
#include <optional>
#include <stop_token>
#include <variant>
#include <vector>

namespace gridlock::core::refactor {

/** @brief Canonical shared action IDs reused across multi-language refactoring providers. */
namespace StandardActionIds {
inline constexpr QStringView kRenameLocalActionId = u"refactor.rename_local";
inline constexpr QStringView kExtractVariableActionId = u"refactor.extract_variable";
inline constexpr QStringView kExtractFunctionActionId = u"refactor.extract_function";
inline constexpr QStringView kGenerateConstructorActionId = u"refactor.generate_constructor";
inline constexpr QStringView kGenerateSpecialMembersActionId = u"refactor.generate_special_members";
inline constexpr QStringView kGenerateComparisonActionId = u"refactor.generate_comparison";
inline constexpr QStringView kMoveHeaderSourceActionId = u"refactor.move_header_source";
}  // namespace StandardActionIds

/** @brief Minimum level of code analysis required to plan a refactoring action. */
enum class AnalysisRequirement : std::uint8_t {
  Text,
  SyntaxTree,
  SemanticModel,
  WorkspaceIndex,
  LanguageServer,
};

/** @brief Declarative UI input prompt category attached to an `ActionDescriptor`. */
enum class ActionInputKind : std::uint8_t {
  None,
  RenameSymbol,
  ExtractVariable,
  ExtractFunction,
  CustomIdentifier,
  TargetFilePath,
  ChangeSignature,
  ExtractFunctionDialog,
  ConstructorPicker,
  SpecialMembersPicker,
  ComparisonPicker,
};

/** @brief Declarative prompt metadata allowing UI controllers to prompt without action-ID switches. */
struct ActionInputSpec {
  ActionInputKind kind = ActionInputKind::None;
  QString promptTitle;
  QString promptLabel;
  QString defaultValue;
  QString dialogObjectName;
  bool allowEmpty = false;
  bool seedFromSelection = false;

  [[nodiscard]] constexpr bool requiresPrompt() const noexcept {
    return kind != ActionInputKind::None;
  }

  bool operator==(const ActionInputSpec&) const noexcept = default;
};

/** @brief Static metadata describing a single polymorphic refactoring operation. */
struct ActionDescriptor {
  QString id;
  QString title;
  QString category;
  AnalysisRequirement requirement = AnalysisRequirement::Text;
  bool supportsMultiFile = false;
  ActionInputSpec inputSpec = {};
  QString menuObjectName = {};
  QString accessibleName = {};
  QString defaultShortcut = {};

  bool operator==(const ActionDescriptor&) const noexcept = default;
};

/** @brief Immutable per-request snapshot and cursor/selection context passed to actions. */
struct RefactorContext {
  DocumentSnapshot document;
  LanguageContext language;
  ByteRange selection;
  bool readOnly = false;
  /** @brief Optional read-only paired file snapshot (for example `.hpp` <-> `.cpp` moves). */
  std::optional<DocumentSnapshot> companionDocument = std::nullopt;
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
  /** @brief Optional placement override (0=Auto, 1=FreeFunction, 2=InlineMethod, 3=OutOfLineMethod). */
  std::optional<std::uint8_t> placement = std::nullopt;

  bool operator==(const ExtractFunctionArgs&) const noexcept = default;
};

/** @brief Arguments for C++ constructor generation actions. */
struct GenerateConstructorArgs {
  std::vector<QString> selectedFieldNames;
  std::optional<bool> markExplicit = std::nullopt;

  bool operator==(const GenerateConstructorArgs&) const noexcept = default;
};

/** @brief Arguments for C++ Rule of 5 special member generation actions. */
struct GenerateSpecialMembersArgs {
  std::vector<QString> memberIds;  ///< `"destructor"`, `"copy_ctor"`, `"copy_assign"`, `"move_ctor"`, `"move_assign"`.
  QString mode = QStringLiteral("default");  ///< `"default"`, `"delete"`, or `"stub"`.
  bool virtualDestructor = false;
  bool noexceptMoves = true;

  bool operator==(const GenerateSpecialMembersArgs&) const noexcept = default;
};

/** @brief Arguments for C++ comparison operator generation actions. */
struct GenerateComparisonArgs {
  std::vector<QString> operatorIds;  ///< `"spaceship"`, `"equal"`, `"not_equal"`.
  std::vector<QString> selectedFieldNames;
  bool preferDefaulted = true;
  std::optional<bool> cpp20Override = std::nullopt;

  bool operator==(const GenerateComparisonArgs&) const noexcept = default;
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

/** @brief Single parameter entry in a language-agnostic `ChangeSignatureArgs` payload. */
struct ChangeSignatureParamSpec {
  int originalIndex = -1;     ///< `>= 0` reuses/reorders/renames existing param; `-1` adds new; `-2` auto-matches by name.
  QString name;
  QString typeText;
  QString defaultValueText;   ///< Optional signature default value (e.g., Odin `scale: int = 1`).
  QString defaultCallArg;     ///< Argument inserted at call sites for newly added parameters.

  bool operator==(const ChangeSignatureParamSpec&) const noexcept = default;
};

/** @brief Structured payload for language-agnostic Change Signature refactorings. */
struct ChangeSignatureArgs {
  std::optional<QString> newName;
  std::optional<bool> makePublic;
  std::optional<bool> wrapErrorUnion;
  std::optional<QString> visibility;     ///< Optional language-specific visibility token (e.g., `"private_file"`).
  std::optional<QString> newReturnType;
  std::vector<ChangeSignatureParamSpec> newParams;

  bool operator==(const ChangeSignatureArgs&) const noexcept = default;
};

/** @brief Strongly typed variant carrying operation-specific arguments without editor coupling. */
using ActionArguments = std::variant<NoArgs,
                                     ToggleCommentArgs,
                                     RenameArgs,
                                     ExtractFunctionArgs,
                                     ExtractVariableArgs,
                                     CustomActionArgs,
                                     ChangeSignatureArgs,
                                     GenerateConstructorArgs,
                                     GenerateSpecialMembersArgs,
                                     GenerateComparisonArgs>;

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

  /** @brief Returns an optional context-sensitive display title (defaults to `descriptor().title`). */
  [[nodiscard]] virtual QString displayTitle(const RefactorContext& ctx) const {
    (void)ctx;
    return descriptor().title;
  }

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
