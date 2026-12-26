/**
 * @file RustRefactorProvider.hpp
 * @brief Full AST-backed `ILanguageRefactorProvider` for Rust (`.rs`) with canonical
 *        LSP/AST action-intent normalization (zero LSP header coupling).
 */

#pragma once

#include "../ILanguageRefactorProvider.hpp"

#include <QString>
#include <QStringList>
#include <QStringView>

#include <memory>
#include <span>
#include <vector>

namespace gridlock::core::refactor::rust {

/**
 * @class RustRefactorProvider
 * @brief Registers the full suite of offline AST-backed Rust refactoring actions (Rename,
 *        Extract Variable/Constant/Function/Method, Inline Variable/Function, Change Signature,
 *        Move Item/Module, Free `fn` <-> `impl` Method, Organize `use`, Path Import, Visibility,
 *        Control-Flow/Idiom Rewrites, and Line/Block Comment Toggles).
 */
class RustRefactorProvider final : public ILanguageRefactorProvider {
 public:
  static constexpr QStringView kExtractConstantActionId = u"rust.extract_constant";
  static constexpr QStringView kInlineVariableActionId = u"rust.inline_variable";
  static constexpr QStringView kInlineFunctionActionId = u"rust.inline_function";
  static constexpr QStringView kChangeSignatureActionId = u"rust.change_signature";
  static constexpr QStringView kMoveItemUpActionId = u"rust.move_item_up";
  static constexpr QStringView kMoveItemDownActionId = u"rust.move_item_down";
  static constexpr QStringView kMoveItemToModuleActionId = u"rust.move_item_to_module";
  static constexpr QStringView kConvertFnMethodActionId = u"rust.convert_fn_method";
  static constexpr QStringView kOrganizeUsesActionId = u"rust.organize_uses";
  static constexpr QStringView kReplacePathWithUseActionId = u"rust.replace_path_with_use";
  static constexpr QStringView kCycleVisibilityActionId = u"rust.cycle_visibility";
  static constexpr QStringView kInvertIfActionId = u"rust.invert_if";
  static constexpr QStringView kConvertIfLetMatchActionId = u"rust.convert_if_let_match";
  static constexpr QStringView kToggleMatchArmBlockActionId = u"rust.toggle_match_arm_block";
  static constexpr QStringView kFillStructFieldsActionId = u"rust.fill_struct_fields";
  static constexpr QStringView kWrapSelectionActionId = u"rust.wrap_selection";
  static constexpr QStringView kUnwrapSelectionActionId = u"rust.unwrap_selection";
  static constexpr QStringView kConvertMatchToLetElseActionId = u"rust.convert_match_to_let_else";
  static constexpr QStringView kToggleDeriveActionId = u"rust.toggle_derive";
  static constexpr QStringView kToggleMultilineListActionId = u"rust.toggle_multiline_list";
  static constexpr QStringView kUnwrapToQuestionMarkActionId = u"rust.unwrap_to_question_mark";
  static constexpr QStringView kToggleExplicitReturnActionId = u"rust.toggle_explicit_return";

  RustRefactorProvider();
  ~RustRefactorProvider() override = default;

  [[nodiscard]] QString languageId() const override;
  [[nodiscard]] QStringList supportedExtensions() const override;
  [[nodiscard]] std::span<const std::shared_ptr<const IRefactorAction>> actions() const override;
  [[nodiscard]] QString canonicalActionIntent(QStringView idOrTitle,
                                              QStringView lspKind = {}) const override;

 private:
  std::vector<std::shared_ptr<const IRefactorAction>> m_actions;
};

}  // namespace gridlock::core::refactor::rust
