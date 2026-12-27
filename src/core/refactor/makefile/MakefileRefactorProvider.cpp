/**
 * @file MakefileRefactorProvider.cpp
 * @brief Full AST-backed Makefile `ILanguageRefactorProvider` using `ScopedRefactorAction`.
 */

#include "MakefileRefactorProvider.hpp"

#include "../ast/PatchSet.hpp"
#include "../languages/LineCommentAction.hpp"
#include "../languages/ScopedRefactorAction.hpp"
#include "MakefileRefactors.hpp"

namespace gridlock::core::refactor::makefile {

using namespace gridlock::core::refactor::ast;

namespace {

[[nodiscard]] SyntaxSpan toSpan(const ByteRange& r) noexcept {
  return SyntaxSpan{r.begin.value, r.end.value, 0, 0};
}

[[nodiscard]] Availability requireSelection(const RefactorContext& ctx) {
  return ScopedRefactorAction::requireNonEmptySelection(
      ctx, QStringLiteral("Select a Makefile expression or recipe block first."));
}

}  // namespace

MakefileRefactorProvider::MakefileRefactorProvider() {
  m_actions.push_back(std::make_shared<LineCommentAction>(QByteArrayLiteral("#")));

  auto add = [&](QString id, QString title, QString category, ActionInputSpec inputSpec,
                 ScopedRefactorAction::AvailFn avail, ScopedRefactorAction::PlanFn planner) {
    m_actions.push_back(std::make_shared<ScopedRefactorAction>(
        ActionDescriptor{std::move(id), std::move(title), std::move(category),
                         AnalysisRequirement::SyntaxTree, false, std::move(inputSpec)},
        QStringLiteral("makefile"), std::move(avail), std::move(planner)));
  };

  add(QString(StandardActionIds::kRenameLocalActionId),
      QStringLiteral("Rename Variable / Target / Macro..."),
      actionKindCategoryName(ActionKind::Rename),
      ActionInputSpec{ActionInputKind::RenameSymbol,
                      QStringLiteral("Rename Makefile Symbol"),
                      QStringLiteral("New symbol name:"), {},
                      QStringLiteral("refactorRenamePromptDialog"), false, true},
      nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token) -> PlanResult {
        const auto* r = std::get_if<RenameArgs>(&args);
        if (!r || r->newName.trimmed().isEmpty()) {
          return std::unexpected(RefactorError{RefactorErrorCode::InvalidArguments,
                                               QStringLiteral("Rename requires a new symbol name.")});
        }
        const QByteArray utf8 = r->newName.trimmed().toUtf8();
        return ScopedRefactorAction::patchToPlanResult(planMakefileRename(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection),
            std::string_view(utf8.constData(), static_cast<std::size_t>(utf8.size()))));
      });

  add(QString(StandardActionIds::kExtractVariableActionId),
      QStringLiteral("Extract Variable (:=)..."),
      actionKindCategoryName(ActionKind::Extract),
      ActionInputSpec{ActionInputKind::ExtractVariable,
                      QStringLiteral("Extract Makefile Variable"),
                      QStringLiteral("New variable name:"), QStringLiteral("EXTRACTED_VAR"),
                      QStringLiteral("refactorExtractVarPromptDialog")},
      requireSelection,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token) -> PlanResult {
        const auto* e = std::get_if<ExtractVariableArgs>(&args);
        const QString name = (e && !e->variableName.trimmed().isEmpty())
                                 ? e->variableName.trimmed()
                                 : QStringLiteral("EXTRACTED_VAR");
        const QByteArray utf8 = name.toUtf8();
        return ScopedRefactorAction::patchToPlanResult(planMakefileExtractVariable(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection),
            std::string_view(utf8.constData(), static_cast<std::size_t>(utf8.size()))));
      });

  add(QString(StandardActionIds::kExtractFunctionActionId),
      QStringLiteral("Extract Function (define / $(call))..."),
      actionKindCategoryName(ActionKind::Extract),
      ActionInputSpec{ActionInputKind::ExtractFunction,
                      QStringLiteral("Extract Makefile Function (define)"),
                      QStringLiteral("New define macro name:"), QStringLiteral("helper_macro"),
                      QStringLiteral("refactorExtractFnPromptDialog")},
      requireSelection,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token) -> PlanResult {
        const auto* e = std::get_if<ExtractFunctionArgs>(&args);
        const QString name = (e && !e->functionName.trimmed().isEmpty())
                                 ? e->functionName.trimmed()
                                 : QStringLiteral("helper_macro");
        const QByteArray utf8 = name.toUtf8();
        return ScopedRefactorAction::patchToPlanResult(planMakefileExtractDefine(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection),
            std::string_view(utf8.constData(), static_cast<std::size_t>(utf8.size()))));
      });

  add(QStringLiteral("makefile.extract_target"),
      QStringLiteral("Extract Recipe to Helper Target..."),
      actionKindCategoryName(ActionKind::Extract),
      ActionInputSpec{ActionInputKind::CustomIdentifier,
                      QStringLiteral("Extract Helper Target"),
                      QStringLiteral("New target name:"), QStringLiteral("helper_target"),
                      QStringLiteral("refactorCustomIdPromptDialog")},
      requireSelection,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token) -> PlanResult {
        const auto* c = std::get_if<CustomActionArgs>(&args);
        const QString name = (c && !c->payload.trimmed().isEmpty())
                                 ? c->payload.trimmed()
                                 : QStringLiteral("helper_target");
        const QByteArray utf8 = name.toUtf8();
        return ScopedRefactorAction::patchToPlanResult(planMakefileExtractTarget(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection),
            std::string_view(utf8.constData(), static_cast<std::size_t>(utf8.size()))));
      });

  add(QStringLiteral("makefile.inline_variable"),
      QStringLiteral("Inline Variable"),
      actionKindCategoryName(ActionKind::Inline), {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planMakefileInlineVariable(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QStringLiteral("makefile.inline_define"),
      QStringLiteral("Inline Function (define / $(call))"),
      actionKindCategoryName(ActionKind::Inline), {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planMakefileInlineDefine(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QStringLiteral("makefile.convert_assignment_flavor"),
      QStringLiteral("Convert Assignment (= <-> :=)"),
      actionKindCategoryName(ActionKind::Convert), {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planMakefileConvertAssignmentFlavor(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QStringLiteral("makefile.invert_conditional"),
      QStringLiteral("Invert Conditional (ifeq/ifneq/ifdef/ifndef)"),
      actionKindCategoryName(ActionKind::Convert), {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planMakefileInvertConditional(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QStringLiteral("makefile.convert_to_pattern_rule"),
      QStringLiteral("Convert Rule to Pattern Rule (% + $@/$<)"),
      actionKindCategoryName(ActionKind::Convert), {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planMakefileConvertToPatternRule(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QStringLiteral("makefile.sync_phony"),
      QStringLiteral("Add Target to .PHONY"),
      actionKindCategoryName(ActionKind::Generate), {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planMakefileSyncPhony(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QStringLiteral("makefile.organize_makefile"),
      QStringLiteral("Organize .PHONY & Includes"),
      actionKindCategoryName(ActionKind::Organize), {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(
            planMakefileOrganize(src, ctx.document.id, ctx.document.revision));
      });
}

QString MakefileRefactorProvider::languageId() const { return QStringLiteral("makefile"); }

QStringList MakefileRefactorProvider::supportedExtensions() const {
  return {QStringLiteral(".mk"), QStringLiteral(".mak"), QStringLiteral(".make")};
}

std::span<const std::shared_ptr<const IRefactorAction>> MakefileRefactorProvider::actions() const {
  return m_actions;
}

}  // namespace gridlock::core::refactor::makefile
