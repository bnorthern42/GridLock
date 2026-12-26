/**
 * @file ZigRefactorProvider.hpp
 * @brief Full AST-backed Zig (`ILanguageRefactorProvider`) delivering offline & `zls`-synergized
 *        code manipulation (strictly `//` line comments only, zero block comments).
 */

#pragma once

#include "../../lsp/WorkspaceEditApplier.hpp"
#include "../ILanguageRefactorProvider.hpp"
#include "../RefactorAction.hpp"

#include <QVector>

#include <memory>
#include <string_view>
#include <vector>

namespace gridlock::core::refactor::zig {

/**
 * @brief Full IDE-grade AST-backed Zig refactoring provider filling the `zls` refactoring gap.
 */
class ZigRefactorProvider final : public ILanguageRefactorProvider {
 public:
  static constexpr std::u16string_view kExtractVarActionId = u"zig.extract_var";
  static constexpr std::u16string_view kExtractConstantActionId = u"zig.extract_constant";
  static constexpr std::u16string_view kInlineVariableActionId = u"zig.inline_variable";
  static constexpr std::u16string_view kInlineFunctionActionId = u"zig.inline_function";
  static constexpr std::u16string_view kMoveDeclUpActionId = u"zig.move_decl_up";
  static constexpr std::u16string_view kMoveDeclDownActionId = u"zig.move_decl_down";
  static constexpr std::u16string_view kMoveDeclToFileActionId = u"zig.move_decl_to_file";
  static constexpr std::u16string_view kOrganizeImportsActionId = u"zig.organize_imports";
  static constexpr std::u16string_view kConvertFnMethodActionId = u"zig.convert_fn_method";
  static constexpr std::u16string_view kToggleConstVarActionId = u"zig.toggle_const_var";
  static constexpr std::u16string_view kInvertIfActionId = u"zig.invert_if";
  static constexpr std::u16string_view kConvertIfSwitchActionId = u"zig.convert_if_switch";
  static constexpr std::u16string_view kFillMissingActionId = u"zig.fill_missing_fields_or_prongs";
  static constexpr std::u16string_view kToggleCatchTryActionId = u"zig.toggle_catch_try";
  static constexpr std::u16string_view kWrapSelectionActionId = u"zig.wrap_selection";
  static constexpr std::u16string_view kUnwrapSelectionActionId = u"zig.unwrap_selection";
  static constexpr std::u16string_view kGenerateTestStubActionId = u"zig.generate_test_stub";
  static constexpr std::u16string_view kToggleMultilineListActionId = u"zig.toggle_multiline_list";

  ZigRefactorProvider();

  [[nodiscard]] QString languageId() const override;
  [[nodiscard]] QStringList supportedExtensions() const override;
  [[nodiscard]] std::span<const std::shared_ptr<const IRefactorAction>> actions() const override;

 private:
  std::vector<std::shared_ptr<const IRefactorAction>> m_actions;
};

/**
 * @brief Merges live `zls` LSP code actions with GridLock's AST Zig actions,
 *        keeping `[LSP]` authoritative for `zls`-covered intents (`source.organizeImports`,
 *        `source.fixAll`, `rename`) while exposing all unique AST extractions/inlines/rewrites
 *        tagged `[AST]`.
 */
[[nodiscard]] QVector<core::LspCodeActionItem> mergeAndDeduplicateZigActions(
    const QVector<core::LspCodeActionItem>& lspActions,
    const std::vector<ActionDescriptor>& astActions);

}  // namespace gridlock::core::refactor::zig
