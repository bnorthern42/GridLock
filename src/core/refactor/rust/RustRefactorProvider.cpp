/**
 * @file RustRefactorProvider.cpp
 * @brief `ScopedRefactorAction` wrappers for GridLock's AST-backed Rust refactoring suite
 *        and canonical LSP/AST intent normalization.
 */

#include "RustRefactorProvider.hpp"

#include "../ast/PatchSet.hpp"
#include "../languages/BlockCommentAction.hpp"
#include "../languages/LineCommentAction.hpp"
#include "../languages/ScopedRefactorAction.hpp"
#include "RustCoreRefactors.hpp"
#include "RustStructuralRefactors.hpp"

#include <string>
#include <string_view>
#include <utility>

namespace gridlock::core::refactor::rust {

using namespace gridlock::core::refactor::ast;

namespace {

[[nodiscard]] SyntaxSpan toSpan(const ByteRange& r) noexcept {
  return SyntaxSpan::fromByteRange(r);
}

[[nodiscard]] Availability requireRustSelection(const RefactorContext& ctx) {
  return ScopedRefactorAction::requireNonEmptySelection(
      ctx, QStringLiteral("Select a Rust expression or statement first."));
}

[[nodiscard]] RustSignatureChange toRustSignatureChange(std::string_view src,
                                                        const SyntaxSpan& sel,
                                                        const ChangeSignatureArgs& args) {
  RustSignatureChange out;
  out.makePublic = args.makePublic;
  if (args.newReturnType.has_value()) {
    out.newReturnType = args.newReturnType->toStdString();
  }
  const RustParsedFile parsed = parseRustFile(src);
  const auto fnIdx = parsed.enclosingFunctionIndex(sel.start);
  out.newParams.reserve(args.newParams.size());
  for (const ChangeSignatureParamSpec& p : args.newParams) {
    RustParamSpec spec;
    spec.originalIndex = p.originalIndex;
    spec.name = p.name.trimmed().toStdString();
    spec.typeText = p.typeText.trimmed().toStdString();
    spec.defaultCallArg = p.defaultCallArg.trimmed().toStdString();
    if (spec.originalIndex == -2 && fnIdx.has_value()) {
      spec.originalIndex = -1;
      const auto& origParams = parsed.functions[*fnIdx].params;
      for (std::size_t idx = 0; idx < origParams.size(); ++idx) {
        if (origParams[idx].name == spec.name) {
          spec.originalIndex = static_cast<int>(idx);
          break;
        }
      }
    }
    out.newParams.push_back(std::move(spec));
  }
  return out;
}

}  // namespace

RustRefactorProvider::RustRefactorProvider() {
  auto add = [&](QString id, QString title, QString category, bool multiFile,
                 ActionInputSpec inputSpec, ScopedRefactorAction::AvailFn avail,
                 ScopedRefactorAction::PlanFn plan) {
    m_actions.push_back(std::make_shared<ScopedRefactorAction>(
        ActionDescriptor{std::move(id), std::move(title), std::move(category),
                         AnalysisRequirement::SyntaxTree, multiFile, std::move(inputSpec)},
        QStringLiteral("rust"), std::move(avail), std::move(plan)));
  };

  m_actions.push_back(std::make_shared<LineCommentAction>(QByteArrayLiteral("//")));
  m_actions.push_back(std::make_shared<BlockCommentAction>(
      QByteArrayLiteral("/*"), QByteArrayLiteral("*/"), /*allowNested=*/true));

  // Rename (preserving `refactor.rename_local` ID).
  add(QString(StandardActionIds::kRenameLocalActionId),
      QStringLiteral("Rename Symbol (AST)..."), actionKindCategoryName(ActionKind::Rename), true,
      ActionInputSpec{ActionInputKind::RenameSymbol, QStringLiteral("Rename Symbol (AST)..."),
                      QStringLiteral("New symbol name:"), {},
                      QStringLiteral("refactorRenamePromptDialog"), false, true},
      nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token) -> PlanResult {
        QString newName;
        if (const auto* r = std::get_if<RenameArgs>(&args)) newName = r->newName.trimmed();
        else if (const auto* c = std::get_if<CustomActionArgs>(&args)) newName = c->payload.trimmed();
        return ScopedRefactorAction::patchToPlanResult(
            planRustRename(src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection),
                           newName.toStdString()));
      });

  // Extract Variable (preserving `refactor.extract_variable` ID).
  add(QString(StandardActionIds::kExtractVariableActionId),
      QStringLiteral("Extract Local Variable (`let`)..."),
      actionKindCategoryName(ActionKind::Extract), false,
      ActionInputSpec{ActionInputKind::ExtractVariable,
                      QStringLiteral("Extract Local Variable (`let`)..."),
                      QStringLiteral("New constant / variable name:"), QStringLiteral("extracted"),
                      QStringLiteral("refactorExtractVarPromptDialog")},
      requireRustSelection,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token) -> PlanResult {
        QString name = QStringLiteral("extracted");
        if (const auto* e = std::get_if<ExtractVariableArgs>(&args);
            e && !e->variableName.trimmed().isEmpty()) {
          name = e->variableName.trimmed();
        }
        return ScopedRefactorAction::patchToPlanResult(planRustExtractVariable(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection), name.toStdString(),
            false, false));
      });

  // Extract Constant.
  add(QString(kExtractConstantActionId), QStringLiteral("Extract Constant (`const`)..."),
      actionKindCategoryName(ActionKind::Extract), false,
      ActionInputSpec{ActionInputKind::ExtractVariable,
                      QStringLiteral("Extract Constant (`const`)..."),
                      QStringLiteral("New constant / variable name:"), QStringLiteral("CONST_VAL"),
                      QStringLiteral("refactorExtractVarPromptDialog")},
      requireRustSelection,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token) -> PlanResult {
        QString name = QStringLiteral("EXTRACTED_CONST");
        if (const auto* e = std::get_if<ExtractVariableArgs>(&args);
            e && !e->variableName.trimmed().isEmpty()) {
          name = e->variableName.trimmed();
        } else if (const auto* c = std::get_if<CustomActionArgs>(&args);
                   c && !c->payload.trimmed().isEmpty()) {
          name = c->payload.trimmed();
        }
        return ScopedRefactorAction::patchToPlanResult(planRustExtractConstant(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection), name.toStdString()));
      });

  // Extract Function / Method (preserving `refactor.extract_function` ID).
  add(QString(StandardActionIds::kExtractFunctionActionId),
      QStringLiteral("Extract Function / Method..."),
      actionKindCategoryName(ActionKind::Extract), false,
      ActionInputSpec{ActionInputKind::ExtractFunction,
                      QStringLiteral("Extract Function / Method..."),
                      QStringLiteral("New function / subroutine name:"), QStringLiteral("extracted"),
                      QStringLiteral("refactorExtractFnPromptDialog")},
      requireRustSelection,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token) -> PlanResult {
        QString name = QStringLiteral("extracted");
        if (const auto* e = std::get_if<ExtractFunctionArgs>(&args);
            e && !e->functionName.trimmed().isEmpty()) {
          name = e->functionName.trimmed();
        }
        return ScopedRefactorAction::patchToPlanResult(planRustExtractFunction(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection), name.toStdString()));
      });

  // Inline Variable & Inline Function.
  add(QString(kInlineVariableActionId), QStringLiteral("Inline Variable"),
      actionKindCategoryName(ActionKind::Inline), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(
            planRustInlineVariable(src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kInlineFunctionActionId), QStringLiteral("Inline Function / Method"),
      actionKindCategoryName(ActionKind::Inline), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(
            planRustInlineFunction(src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  // Change Signature.
  add(QString(kChangeSignatureActionId), QStringLiteral("Change Function Signature..."),
      actionKindCategoryName(ActionKind::Signature), true,
      ActionInputSpec{ActionInputKind::ChangeSignature,
                      QStringLiteral("Change Function Signature..."),
                      QStringLiteral("Parameters (name: type [= default], comma-separated):"), {},
                      QStringLiteral("refactorChangeSignaturePromptDialog"), true, false},
      nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token) -> PlanResult {
        const auto* sigArgs = std::get_if<ChangeSignatureArgs>(&args);
        if (!sigArgs) {
          return std::unexpected(RefactorError{
              RefactorErrorCode::InvalidArguments,
              QStringLiteral("Change Signature requires ChangeSignatureArgs.")});
        }
        const SyntaxSpan sel = toSpan(ctx.selection);
        return ScopedRefactorAction::patchToPlanResult(planRustChangeSignature(
            src, ctx.document.id, ctx.document.revision, sel,
            toRustSignatureChange(src, sel, *sigArgs)));
      });

  // Move Item Up / Down / To Sibling Module.
  add(QString(kMoveItemUpActionId), QStringLiteral("Move Item Up"),
      actionKindCategoryName(ActionKind::Move), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planRustMoveItemUpDown(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection), true));
      });

  add(QString(kMoveItemDownActionId), QStringLiteral("Move Item Down"),
      actionKindCategoryName(ActionKind::Move), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planRustMoveItemUpDown(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection), false));
      });

  add(QString(kMoveItemToModuleActionId), QStringLiteral("Move Item to Sibling Module..."),
      actionKindCategoryName(ActionKind::Move), true,
      ActionInputSpec{ActionInputKind::TargetFilePath,
                      QStringLiteral("Move Item to Sibling Module..."),
                      QStringLiteral("Target sibling module / file stem:"),
                      QStringLiteral("helpers"), QStringLiteral("refactorMoveModulePromptDialog")},
      nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token) -> PlanResult {
        QString mod = QStringLiteral("extracted_mod");
        if (const auto* c = std::get_if<CustomActionArgs>(&args); c && !c->payload.trimmed().isEmpty()) {
          mod = c->payload.trimmed();
        }
        return ScopedRefactorAction::patchToPlanResult(planRustMoveItemToModule(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection), mod));
      });

  // Organize `use` Imports & Replace Path with `use`.
  add(QString(kOrganizeUsesActionId), QStringLiteral("Organize `use` Imports"),
      actionKindCategoryName(ActionKind::Organize), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(
            planRustOrganizeUses(src, ctx.document.id, ctx.document.revision));
      });

  add(QString(kReplacePathWithUseActionId), QStringLiteral("Replace Qualified Path with `use`"),
      actionKindCategoryName(ActionKind::Organize), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planRustReplacePathWithUse(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  // Convert & Idiom Rewrites.
  add(QString(kConvertFnMethodActionId), QStringLiteral("Convert Free `fn` <-> `impl` Method"),
      actionKindCategoryName(ActionKind::Convert), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planRustConvertFnMethod(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kCycleVisibilityActionId), QStringLiteral("Cycle Visibility"),
      actionKindCategoryName(ActionKind::Convert), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planRustCycleVisibility(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kInvertIfActionId), QStringLiteral("Invert `if` Condition"),
      actionKindCategoryName(ActionKind::Convert), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(
            planRustInvertIf(src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kConvertIfLetMatchActionId), QStringLiteral("Convert `if let` <-> `match`"),
      actionKindCategoryName(ActionKind::Convert), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planRustConvertIfLetMatch(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kToggleMatchArmBlockActionId), QStringLiteral("Toggle `match` Arm Block"),
      actionKindCategoryName(ActionKind::Convert), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planRustToggleMatchArmBlock(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kConvertMatchToLetElseActionId), QStringLiteral("Convert `match` to `let ... else`"),
      actionKindCategoryName(ActionKind::Convert), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planRustConvertMatchToLetElse(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kUnwrapToQuestionMarkActionId), QStringLiteral("Convert `.unwrap()` to `?`"),
      actionKindCategoryName(ActionKind::Convert), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planRustUnwrapToQuestionMark(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kToggleExplicitReturnActionId), QStringLiteral("Toggle Explicit `return`"),
      actionKindCategoryName(ActionKind::Convert), false, {}, requireRustSelection,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planRustToggleExplicitReturn(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kToggleMultilineListActionId), QStringLiteral("Toggle Multi-Line / Single-Line List"),
      actionKindCategoryName(ActionKind::Convert), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planRustToggleMultilineList(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kWrapSelectionActionId), QStringLiteral("Wrap Selection in `Some(...)`"),
      actionKindCategoryName(ActionKind::Convert), false, {}, requireRustSelection,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token) -> PlanResult {
        std::string kind = "Some";
        if (const auto* c = std::get_if<CustomActionArgs>(&args); c && !c->payload.trimmed().isEmpty()) {
          kind = c->payload.trimmed().toStdString();
        }
        return ScopedRefactorAction::patchToPlanResult(planRustWrapSelection(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection), kind));
      });

  add(QString(kUnwrapSelectionActionId), QStringLiteral("Unwrap Wrapper Expression"),
      actionKindCategoryName(ActionKind::Convert), false, {}, requireRustSelection,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planRustUnwrapSelection(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  // Generate actions.
  add(QString(kFillStructFieldsActionId), QStringLiteral("Fill Missing Struct Fields"),
      actionKindCategoryName(ActionKind::Generate), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planRustFillStructFields(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kToggleDeriveActionId), QStringLiteral("Toggle `#[derive(Debug)]`"),
      actionKindCategoryName(ActionKind::Generate), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token) -> PlanResult {
        std::string trName = "Debug";
        if (const auto* c = std::get_if<CustomActionArgs>(&args); c && !c->payload.trimmed().isEmpty()) {
          trName = c->payload.trimmed().toStdString();
        }
        return ScopedRefactorAction::patchToPlanResult(planRustToggleDerive(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection), trName));
      });
}

QString RustRefactorProvider::languageId() const { return QStringLiteral("rust"); }

QStringList RustRefactorProvider::supportedExtensions() const { return {QStringLiteral("rs")}; }

std::span<const std::shared_ptr<const IRefactorAction>> RustRefactorProvider::actions() const {
  return m_actions;
}

QString RustRefactorProvider::canonicalActionIntent(QStringView idOrTitle,
                                                    QStringView lspKind) const {
  (void)lspKind;
  QString s = idOrTitle.toString().trimmed().toLower();
  if (s.startsWith(QLatin1String("[lsp] ")) || s.startsWith(QLatin1String("[ast] "))) {
    s.remove(0, 6);
  }
  if (s.contains(QLatin1String("extract_function")) ||
      s.contains(QLatin1String("extract into function")) ||
      s.contains(QLatin1String("extract function"))) {
    return QStringLiteral("extract_function");
  }
  if (s.contains(QLatin1String("extract_variable")) ||
      s.contains(QLatin1String("extract into variable")) ||
      s.contains(QLatin1String("extract variable"))) {
    return QStringLiteral("extract_variable");
  }
  if (s.contains(QLatin1String("extract_constant")) ||
      s.contains(QLatin1String("extract into constant")) ||
      s.contains(QLatin1String("extract constant"))) {
    return QStringLiteral("extract_constant");
  }
  if (s.contains(QLatin1String("inline_variable")) ||
      s.contains(QLatin1String("inline local")) ||
      s.contains(QLatin1String("inline variable"))) {
    return QStringLiteral("inline_variable");
  }
  if (s.contains(QLatin1String("inline_function")) ||
      s.contains(QLatin1String("inline call")) ||
      s.contains(QLatin1String("inline function"))) {
    return QStringLiteral("inline_function");
  }
  if (s.contains(QLatin1String("change_signature")) ||
      s.contains(QLatin1String("change signature"))) {
    return QStringLiteral("change_signature");
  }
  if (s.contains(QLatin1String("invert_if")) || s.contains(QLatin1String("invert if"))) {
    return QStringLiteral("invert_if");
  }
  if (s.contains(QLatin1String("if_let")) || s.contains(QLatin1String("if let"))) {
    return QStringLiteral("convert_if_let_match");
  }
  if (s.contains(QLatin1String("let_else")) || s.contains(QLatin1String("let else")) ||
      s.contains(QLatin1String("let ... else"))) {
    return QStringLiteral("convert_match_to_let_else");
  }
  if (s.contains(QLatin1String("fill_struct")) || s.contains(QLatin1String("fill struct"))) {
    return QStringLiteral("fill_struct_fields");
  }
  if (s.contains(QLatin1String("organize_uses")) ||
      s.contains(QLatin1String("organize import")) ||
      s.contains(QLatin1String("organize `use`"))) {
    return QStringLiteral("organize_uses");
  }
  if (s.contains(QLatin1String("unwrap_to_question")) ||
      (s.contains(QLatin1String("unwrap")) && s.contains(QLatin1Char('?')))) {
    return QStringLiteral("unwrap_to_question_mark");
  }
  if (s.contains(QLatin1String("rename_local")) || s.contains(QLatin1String("rename symbol"))) {
    return QStringLiteral("rename_symbol");
  }
  return s;
}

}  // namespace gridlock::core::refactor::rust
