/**
 * @file ZigRefactorProvider.cpp
 * @brief Full AST-backed Zig `ILanguageRefactorProvider` using shared `ScopedRefactorAction`
 *        and canonical LSP/AST intent normalization. Zig supports `//` line comments ONLY.
 */

#include "ZigRefactorProvider.hpp"

#include "../ast/PatchSet.hpp"
#include "../languages/LineCommentAction.hpp"
#include "../languages/ScopedRefactorAction.hpp"
#include "ZigCoreRefactors.hpp"
#include "ZigStructuralRefactors.hpp"

#include <string>
#include <string_view>
#include <utility>

namespace gridlock::core::refactor::zig {

using namespace gridlock::core::refactor::ast;

namespace {

[[nodiscard]] SyntaxSpan toSpan(const ByteRange& r) noexcept {
  return SyntaxSpan{r.begin.value, r.end.value, 0, 0};
}

[[nodiscard]] Availability requireZigSelection(const RefactorContext& ctx) {
  return ScopedRefactorAction::requireNonEmptySelection(
      ctx, QStringLiteral("Select a Zig expression or block first."));
}

[[nodiscard]] ZigSignatureChange toZigSignatureChange(std::string_view src,
                                                      const SyntaxSpan& sel,
                                                      const ChangeSignatureArgs& args) {
  ZigSignatureChange out;
  if (args.newName.has_value()) out.newName = args.newName->toStdString();
  out.makePublic = args.makePublic;
  out.wrapErrorUnion = args.wrapErrorUnion;
  const ZigParsedFile parsed = parseZigFile(src);
  const auto fnIdx = parsed.enclosingFunctionIndex(sel.start);
  out.newParams.reserve(args.newParams.size());
  for (const ChangeSignatureParamSpec& p : args.newParams) {
    ZigParamSpec spec;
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

ZigRefactorProvider::ZigRefactorProvider() {
  // Zig supports `//` line comments ONLY (strictly zero `/* */` block comments!).
  m_actions.push_back(std::make_shared<LineCommentAction>(QByteArrayLiteral("//")));

  auto add = [&](QString id, QString title, QString category, bool multiFile,
                 ActionInputSpec inputSpec, ScopedRefactorAction::AvailFn avail,
                 ScopedRefactorAction::PlanFn planner) {
    m_actions.push_back(std::make_shared<ScopedRefactorAction>(
        ActionDescriptor{std::move(id), std::move(title), std::move(category),
                         AnalysisRequirement::SyntaxTree, multiFile, std::move(inputSpec)},
        QStringLiteral("zig"), std::move(avail), std::move(planner)));
  };

  // Rename (preserving `refactor.rename_local` backward-compatible ID).
  add(QString(StandardActionIds::kRenameLocalActionId),
      QStringLiteral("Rename Symbol (AST)..."), actionKindCategoryName(ActionKind::Rename), false,
      ActionInputSpec{ActionInputKind::RenameSymbol, QStringLiteral("Rename Symbol (AST)..."),
                      QStringLiteral("New symbol name:"), {},
                      QStringLiteral("refactorRenamePromptDialog"), false, true},
      nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token) -> PlanResult {
        const auto* r = std::get_if<RenameArgs>(&args);
        if (!r || r->newName.trimmed().isEmpty()) {
          return std::unexpected(RefactorError{RefactorErrorCode::InvalidArguments,
                                               QStringLiteral("Rename requires a new Zig identifier.")});
        }
        const QByteArray newUtf8 = r->newName.trimmed().toUtf8();
        return ScopedRefactorAction::patchToPlanResult(planZigRename(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection),
            std::string_view(newUtf8.constData(), static_cast<std::size_t>(newUtf8.size()))));
      });

  // Extract `const`, Extract `var`, Extract Top-Level `const`, Extract `fn`.
  add(QString(StandardActionIds::kExtractVariableActionId),
      QStringLiteral("Extract Constant (`const`)..."), actionKindCategoryName(ActionKind::Extract),
      false,
      ActionInputSpec{ActionInputKind::ExtractVariable,
                      QStringLiteral("Extract Constant (`const`)..."),
                      QStringLiteral("New constant / variable name:"), QStringLiteral("extracted"),
                      QStringLiteral("refactorExtractVarPromptDialog")},
      requireZigSelection,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token) -> PlanResult {
        const auto* e = std::get_if<ExtractVariableArgs>(&args);
        const QString name = (e && !e->variableName.trimmed().isEmpty())
                                 ? e->variableName.trimmed()
                                 : QStringLiteral("extracted");
        const QByteArray nameUtf8 = name.toUtf8();
        return ScopedRefactorAction::patchToPlanResult(planZigExtractVariable(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection),
            std::string_view(nameUtf8.constData(), static_cast<std::size_t>(nameUtf8.size())),
            false, false));
      });

  add(QString(kExtractVarActionId), QStringLiteral("Extract Mutable Variable (`var`)..."),
      actionKindCategoryName(ActionKind::Extract), false,
      ActionInputSpec{ActionInputKind::ExtractVariable,
                      QStringLiteral("Extract Mutable Variable (`var`)..."),
                      QStringLiteral("New constant / variable name:"), QStringLiteral("extracted"),
                      QStringLiteral("refactorExtractVarPromptDialog")},
      requireZigSelection,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token) -> PlanResult {
        const auto* e = std::get_if<ExtractVariableArgs>(&args);
        const QString name = (e && !e->variableName.trimmed().isEmpty())
                                 ? e->variableName.trimmed()
                                 : QStringLiteral("extracted");
        const QByteArray nameUtf8 = name.toUtf8();
        return ScopedRefactorAction::patchToPlanResult(planZigExtractVariable(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection),
            std::string_view(nameUtf8.constData(), static_cast<std::size_t>(nameUtf8.size())),
            false, true));
      });

  add(QString(kExtractConstantActionId), QStringLiteral("Extract Top-Level Constant..."),
      actionKindCategoryName(ActionKind::Extract), false,
      ActionInputSpec{ActionInputKind::ExtractVariable,
                      QStringLiteral("Extract Top-Level Constant..."),
                      QStringLiteral("New constant / variable name:"), QStringLiteral("const_val"),
                      QStringLiteral("refactorExtractVarPromptDialog")},
      requireZigSelection,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token) -> PlanResult {
        const auto* e = std::get_if<ExtractVariableArgs>(&args);
        const QString name = (e && !e->variableName.trimmed().isEmpty())
                                 ? e->variableName.trimmed()
                                 : QStringLiteral("const_val");
        const QByteArray nameUtf8 = name.toUtf8();
        return ScopedRefactorAction::patchToPlanResult(planZigExtractConstant(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection),
            std::string_view(nameUtf8.constData(), static_cast<std::size_t>(nameUtf8.size()))));
      });

  add(QString(StandardActionIds::kExtractFunctionActionId),
      QStringLiteral("Extract Function / Method..."), actionKindCategoryName(ActionKind::Extract),
      false,
      ActionInputSpec{ActionInputKind::ExtractFunction,
                      QStringLiteral("Extract Function / Method..."),
                      QStringLiteral("New function / subroutine name:"), QStringLiteral("extracted"),
                      QStringLiteral("refactorExtractFnPromptDialog")},
      requireZigSelection,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token) -> PlanResult {
        const auto* e = std::get_if<ExtractFunctionArgs>(&args);
        const QString name = (e && !e->functionName.trimmed().isEmpty())
                                 ? e->functionName.trimmed()
                                 : QStringLiteral("extracted");
        const QByteArray nameUtf8 = name.toUtf8();
        return ScopedRefactorAction::patchToPlanResult(planZigExtractFunction(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection),
            std::string_view(nameUtf8.constData(), static_cast<std::size_t>(nameUtf8.size()))));
      });

  // Inline `const`/`var` & Inline `fn`.
  add(QString(kInlineVariableActionId), QStringLiteral("Inline Local (`const`/`var`)"),
      actionKindCategoryName(ActionKind::Inline), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(
            planZigInlineVariable(src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kInlineFunctionActionId), QStringLiteral("Inline Function Call"),
      actionKindCategoryName(ActionKind::Inline), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(
            planZigInlineFunction(src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  // Change Signature.
  add(QString(kChangeSignatureActionId), QStringLiteral("Change Function Signature..."),
      actionKindCategoryName(ActionKind::Signature), false,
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
        return ScopedRefactorAction::patchToPlanResult(planZigChangeSignature(
            src, ctx.document.id, ctx.document.revision, sel,
            toZigSignatureChange(src, sel, *sigArgs)));
      });

  // Move declarations.
  add(QString(kMoveDeclUpActionId), QStringLiteral("Move Declaration Up"),
      actionKindCategoryName(ActionKind::Move), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planZigMoveDeclUpDown(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection), true));
      });

  add(QString(kMoveDeclDownActionId), QStringLiteral("Move Declaration Down"),
      actionKindCategoryName(ActionKind::Move), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planZigMoveDeclUpDown(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection), false));
      });

  add(QString(kMoveDeclToFileActionId), QStringLiteral("Move Declaration to Sibling `.zig` File..."),
      actionKindCategoryName(ActionKind::Move), true,
      ActionInputSpec{ActionInputKind::TargetFilePath,
                      QStringLiteral("Move Declaration to Sibling `.zig` File..."),
                      QStringLiteral("Target sibling module / file stem:"),
                      QStringLiteral("helpers"), QStringLiteral("refactorMoveModulePromptDialog")},
      nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token) -> PlanResult {
        QString mod = QStringLiteral("helpers");
        if (const auto* c = std::get_if<CustomActionArgs>(&args); c && !c->payload.trimmed().isEmpty()) {
          mod = c->payload.trimmed();
        }
        return ScopedRefactorAction::patchToPlanResult(planZigMoveDeclToFile(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection), mod));
      });

  // Organize `@import`s.
  add(QString(kOrganizeImportsActionId), QStringLiteral("Organize & Prune `@import`s"),
      actionKindCategoryName(ActionKind::Organize), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(
            planZigOrganizeImports(src, ctx.document.id, ctx.document.revision));
      });

  // Convert actions.
  add(QString(kConvertFnMethodActionId), QStringLiteral("Convert Free `fn` <-> Container Method"),
      actionKindCategoryName(ActionKind::Convert), true, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(
            planZigConvertFnMethod(src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kToggleConstVarActionId), QStringLiteral("Toggle `const` <-> `var`"),
      actionKindCategoryName(ActionKind::Convert), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(
            planZigToggleConstVar(src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kInvertIfActionId), QStringLiteral("Invert `if` Condition"),
      actionKindCategoryName(ActionKind::Convert), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(
            planZigInvertIf(src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kConvertIfSwitchActionId), QStringLiteral("Convert `if`/`else if` <-> `switch`"),
      actionKindCategoryName(ActionKind::Convert), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(
            planZigConvertIfSwitch(src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kToggleCatchTryActionId), QStringLiteral("Convert `catch unreachable` <-> `try`"),
      actionKindCategoryName(ActionKind::Convert), false, {}, requireZigSelection,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(
            planZigToggleCatchTry(src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kWrapSelectionActionId), QStringLiteral("Wrap Selection in `try` / Block"),
      actionKindCategoryName(ActionKind::Convert), false, {}, requireZigSelection,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token) -> PlanResult {
        std::string kind = "try";
        if (const auto* c = std::get_if<CustomActionArgs>(&args); c && !c->payload.trimmed().isEmpty()) {
          kind = c->payload.trimmed().toStdString();
        }
        return ScopedRefactorAction::patchToPlanResult(planZigWrapSelection(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection), kind));
      });

  add(QString(kUnwrapSelectionActionId), QStringLiteral("Unwrap Zig Expression"),
      actionKindCategoryName(ActionKind::Convert), false, {}, requireZigSelection,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(
            planZigUnwrapSelection(src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kToggleMultilineListActionId), QStringLiteral("Toggle Multi-Line / Single-Line List"),
      actionKindCategoryName(ActionKind::Convert), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planZigToggleMultilineList(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  // Generate actions.
  add(QString(kFillMissingActionId), QStringLiteral("Fill Missing Struct Fields / `switch` Prongs"),
      actionKindCategoryName(ActionKind::Generate), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planZigFillMissingFieldsOrProngs(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kGenerateTestStubActionId), QStringLiteral("Generate `test` Stub"),
      actionKindCategoryName(ActionKind::Generate), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planZigGenerateTestStub(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });
}

QString ZigRefactorProvider::languageId() const { return QStringLiteral("zig"); }

QStringList ZigRefactorProvider::supportedExtensions() const {
  return {QStringLiteral("zig"), QStringLiteral("zon")};
}

std::span<const std::shared_ptr<const IRefactorAction>> ZigRefactorProvider::actions() const {
  return m_actions;
}

QString ZigRefactorProvider::canonicalActionIntent(QStringView idOrTitle,
                                                   QStringView lspKind) const {
  const QString k = lspKind.toString().toLower().trimmed();
  if (k == QLatin1String("source.organizeimports")) return QStringLiteral("organize_imports");
  if (k == QLatin1String("source.fixall")) return QStringLiteral("fix_all");

  QString s = idOrTitle.toString().toLower().trimmed();
  if (s.startsWith(QLatin1String("[lsp] ")) || s.startsWith(QLatin1String("[ast] "))) {
    s.remove(0, 6);
  }
  if (s.contains(QLatin1String("organize")) && s.contains(QLatin1String("import"))) {
    return QStringLiteral("organize_imports");
  }
  if (s.contains(QLatin1String("fix all")) || s.contains(QLatin1String("fixall"))) {
    return QStringLiteral("fix_all");
  }
  if (s.contains(QLatin1String("rename"))) return QStringLiteral("rename");
  if (s.contains(QLatin1String("change_signature")) ||
      s.contains(QLatin1String("change signature"))) {
    return QStringLiteral("change_signature");
  }
  if (s.contains(QLatin1String("extract_function")) ||
      s.contains(QLatin1String("extract function"))) {
    return QStringLiteral("extract_function");
  }
  if (s.contains(QLatin1String("extract_constant")) ||
      s.contains(QLatin1String("top-level const"))) {
    return QStringLiteral("extract_constant");
  }
  if (s.contains(QLatin1String("extract_variable")) ||
      s.contains(QLatin1String("extract const"))) {
    return QStringLiteral("extract_variable");
  }
  if (s.contains(QLatin1String("invert_if")) || s.contains(QLatin1String("invert if")) ||
      s.contains(QLatin1String("invert `if`"))) {
    return QStringLiteral("invert_if");
  }
  return s;
}

}  // namespace gridlock::core::refactor::zig
