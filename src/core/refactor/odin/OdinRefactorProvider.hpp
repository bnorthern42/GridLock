/**
 * @file OdinRefactorProvider.hpp
 * @brief Full AST-backed Odin (`ILanguageRefactorProvider`) delivering offline & `ols`-synergized
 *        code manipulation with line (`//`) and nested block comment toggles.
 */

#pragma once

#include "../../lsp/WorkspaceEditApplier.hpp"
#include "../ILanguageRefactorProvider.hpp"
#include "../RefactorAction.hpp"

#include <QVector>

#include <memory>
#include <string_view>
#include <vector>

namespace gridlock::core::refactor::odin {

/**
 * @brief Full IDE-grade AST-backed Odin refactoring provider filling the `ols` refactoring gap.
 */
class OdinRefactorProvider final : public ILanguageRefactorProvider {
 public:
  static constexpr std::u16string_view kExtractConstantActionId = u"odin.extract_constant";
  static constexpr std::u16string_view kInlineVariableActionId = u"odin.inline_variable";
  static constexpr std::u16string_view kInlineProcActionId = u"odin.inline_proc";
  static constexpr std::u16string_view kMoveDeclUpActionId = u"odin.move_decl_up";
  static constexpr std::u16string_view kMoveDeclDownActionId = u"odin.move_decl_down";
  static constexpr std::u16string_view kMoveDeclToFileActionId = u"odin.move_decl_to_file";
  static constexpr std::u16string_view kOrganizeImportsActionId = u"odin.organize_imports";
  static constexpr std::u16string_view kInvertIfActionId = u"odin.invert_if";
  static constexpr std::u16string_view kConvertIfSwitchActionId = u"odin.convert_if_switch";
  static constexpr std::u16string_view kFillMissingActionId = u"odin.fill_missing_cases_or_fields";
  static constexpr std::u16string_view kTogglePartialSwitchActionId = u"odin.toggle_partial_switch";
  static constexpr std::u16string_view kExpandUsingActionId = u"odin.expand_using";
  static constexpr std::u16string_view kToggleNamedArgsActionId = u"odin.toggle_named_args";
  static constexpr std::u16string_view kIfNotOkToOrReturnActionId = u"odin.if_not_ok_to_or_return";
  static constexpr std::u16string_view kWrapSelectionActionId = u"odin.wrap_selection";
  static constexpr std::u16string_view kUnwrapSelectionActionId = u"odin.unwrap_selection";
  static constexpr std::u16string_view kGenerateTestStubActionId = u"odin.generate_test_stub";
  static constexpr std::u16string_view kToggleMultilineListActionId = u"odin.toggle_multiline_list";

  OdinRefactorProvider();

  [[nodiscard]] QString languageId() const override;
  [[nodiscard]] QStringList supportedExtensions() const override;
  [[nodiscard]] std::span<const std::shared_ptr<const IRefactorAction>> actions() const override;

 private:
  std::vector<std::shared_ptr<const IRefactorAction>> m_actions;
};

/**
 * @brief Merges live `ols` LSP code actions with GridLock's AST Odin actions,
 *        keeping `[LSP]` authoritative for `ols`-covered intents (e.g. `invert_if`, `rename`)
 *        while exposing all unique AST extractions/inlines/rewrites tagged `[AST]`.
 */
[[nodiscard]] QVector<core::LspCodeActionItem> mergeAndDeduplicateOdinActions(
    const QVector<core::LspCodeActionItem>& lspActions,
    const std::vector<ActionDescriptor>& astActions);

}  // namespace gridlock::core::refactor::odin
