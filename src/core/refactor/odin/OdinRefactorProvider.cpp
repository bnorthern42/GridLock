/**
 * @file OdinRefactorProvider.cpp
 * @brief Full AST-backed Odin `ILanguageRefactorProvider` using shared `ScopedRefactorAction`
 *        and canonical LSP/AST intent normalization.
 */

#include "OdinRefactorProvider.hpp"

#include "../ast/PatchSet.hpp"
#include "../languages/BlockCommentAction.hpp"
#include "../languages/LineCommentAction.hpp"
#include "../languages/ScopedRefactorAction.hpp"
#include "OdinCoreRefactors.hpp"
#include "OdinStructuralRefactors.hpp"

#include <string>
#include <string_view>
#include <utility>

namespace gridlock::core::refactor::odin {

using namespace gridlock::core::refactor::ast;

namespace {

[[nodiscard]] SyntaxSpan toSpan(const ByteRange& r) noexcept {
  return SyntaxSpan::fromByteRange(r);
}

[[nodiscard]] Availability requireOdinSelection(const RefactorContext& ctx) {
  return ScopedRefactorAction::requireNonEmptySelection(
      ctx, QStringLiteral("Select an Odin expression or block first."));
}

[[nodiscard]] OdinSignatureChange toOdinSignatureChange(std::string_view src,
                                                        const SyntaxSpan& sel,
                                                        const ChangeSignatureArgs& args) {
  OdinSignatureChange out;
  if (args.newName.has_value()) out.newName = args.newName->toStdString();
  if (args.visibility.has_value()) {
    const QString v = args.visibility->trimmed().toLower();
    if (v == QLatin1String("private_file") || v == QLatin1String("file")) {
      out.visibility = OdinVisibility::PrivateFile;
    } else if (v == QLatin1String("private")) {
      out.visibility = OdinVisibility::Private;
    } else {
      out.visibility = OdinVisibility::Exported;
    }
  } else if (args.makePublic.has_value()) {
    out.visibility = *args.makePublic ? OdinVisibility::Exported : OdinVisibility::Private;
  }
  if (args.newReturnType.has_value()) {
    std::vector<std::string> rets;
    for (const QString& part : args.newReturnType->split(QLatin1Char(','), Qt::SkipEmptyParts)) {
      const QString tr = part.trimmed();
      if (!tr.isEmpty()) rets.push_back(tr.toStdString());
    }
    out.newReturns = std::move(rets);
  }
  const OdinParsedFile parsed = parseOdinFile(src);
  const auto procIdx = parsed.enclosingProcIndex(sel.start);
  out.newParams.reserve(args.newParams.size());
  for (const ChangeSignatureParamSpec& p : args.newParams) {
    OdinParamSpec spec;
    spec.originalIndex = p.originalIndex;
    spec.name = p.name.trimmed().toStdString();
    spec.typeText = p.typeText.trimmed().toStdString();
    spec.defaultValueText = p.defaultValueText.trimmed().toStdString();
    spec.defaultCallArg = p.defaultCallArg.trimmed().toStdString();
    if (spec.originalIndex == -2 && procIdx.has_value()) {
      spec.originalIndex = -1;
      const auto& origParams = parsed.procs[*procIdx].params;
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

OdinRefactorProvider::OdinRefactorProvider() {
  // Preserve line (`//`) and nested block (`/* */`) comment toggles.
  m_actions.push_back(std::make_shared<LineCommentAction>(QByteArrayLiteral("//")));
  m_actions.push_back(std::make_shared<BlockCommentAction>(
      QByteArrayLiteral("/*"), QByteArrayLiteral("*/"), /*allowNested=*/true));

  auto add = [&](QString id, QString title, QString category, bool multiFile,
                 ActionInputSpec inputSpec, ScopedRefactorAction::AvailFn avail,
                 ScopedRefactorAction::PlanFn planner) {
    m_actions.push_back(std::make_shared<ScopedRefactorAction>(
        ActionDescriptor{std::move(id), std::move(title), std::move(category),
                         AnalysisRequirement::SyntaxTree, multiFile, std::move(inputSpec)},
        QStringLiteral("odin"), std::move(avail), std::move(planner)));
  };

  // Rename (preserving `refactor.rename_local` backward-compatible ID).
  add(QString(StandardActionIds::kRenameLocalActionId),
      QStringLiteral("Rename Symbol (AST)..."), actionKindCategoryName(ActionKind::Rename), true,
      ActionInputSpec{ActionInputKind::RenameSymbol, QStringLiteral("Rename Symbol (AST)..."),
                      QStringLiteral("New symbol name:"), {},
                      QStringLiteral("refactorRenamePromptDialog"), false, true},
      nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token) -> PlanResult {
        const auto* r = std::get_if<RenameArgs>(&args);
        if (!r || r->newName.trimmed().isEmpty()) {
          return std::unexpected(RefactorError{RefactorErrorCode::InvalidArguments,
                                               QStringLiteral("Rename requires a new Odin identifier.")});
        }
        const QByteArray newUtf8 = r->newName.trimmed().toUtf8();
        return ScopedRefactorAction::patchToPlanResult(planOdinRename(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection),
            std::string_view(newUtf8.constData(), static_cast<std::size_t>(newUtf8.size()))));
      });

  // Extract Variable (`:=`), Extract Package Constant (`::`), Extract Procedure (`proc`).
  add(QString(StandardActionIds::kExtractVariableActionId),
      QStringLiteral("Extract Variable (`:=`)..."), actionKindCategoryName(ActionKind::Extract),
      false,
      ActionInputSpec{ActionInputKind::ExtractVariable,
                      QStringLiteral("Extract Variable (`:=`)..."),
                      QStringLiteral("New constant / variable name:"), QStringLiteral("extracted"),
                      QStringLiteral("refactorExtractVarPromptDialog")},
      requireOdinSelection,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token) -> PlanResult {
        const auto* e = std::get_if<ExtractVariableArgs>(&args);
        const QString name = (e && !e->variableName.trimmed().isEmpty())
                                 ? e->variableName.trimmed()
                                 : QStringLiteral("extracted");
        const QByteArray nameUtf8 = name.toUtf8();
        return ScopedRefactorAction::patchToPlanResult(planOdinExtractVariable(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection),
            std::string_view(nameUtf8.constData(), static_cast<std::size_t>(nameUtf8.size())), false));
      });

  add(QString(kExtractConstantActionId), QStringLiteral("Extract Package Constant (`::`)..."),
      actionKindCategoryName(ActionKind::Extract), false,
      ActionInputSpec{ActionInputKind::ExtractVariable,
                      QStringLiteral("Extract Package Constant (`::`)..."),
                      QStringLiteral("New constant / variable name:"), QStringLiteral("CONST_VAL"),
                      QStringLiteral("refactorExtractVarPromptDialog")},
      requireOdinSelection,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token) -> PlanResult {
        const auto* e = std::get_if<ExtractVariableArgs>(&args);
        const QString name = (e && !e->variableName.trimmed().isEmpty())
                                 ? e->variableName.trimmed()
                                 : QStringLiteral("CONST_VAL");
        const QByteArray nameUtf8 = name.toUtf8();
        return ScopedRefactorAction::patchToPlanResult(planOdinExtractConstant(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection),
            std::string_view(nameUtf8.constData(), static_cast<std::size_t>(nameUtf8.size()))));
      });

  add(QString(StandardActionIds::kExtractFunctionActionId),
      QStringLiteral("Extract Procedure (`proc`)..."), actionKindCategoryName(ActionKind::Extract),
      false,
      ActionInputSpec{ActionInputKind::ExtractFunction,
                      QStringLiteral("Extract Procedure (`proc`)..."),
                      QStringLiteral("New function / subroutine name:"), QStringLiteral("extracted"),
                      QStringLiteral("refactorExtractFnPromptDialog")},
      requireOdinSelection,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token) -> PlanResult {
        const auto* e = std::get_if<ExtractFunctionArgs>(&args);
        const QString name = (e && !e->functionName.trimmed().isEmpty())
                                 ? e->functionName.trimmed()
                                 : QStringLiteral("extracted");
        const QByteArray nameUtf8 = name.toUtf8();
        return ScopedRefactorAction::patchToPlanResult(planOdinExtractProc(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection),
            std::string_view(nameUtf8.constData(), static_cast<std::size_t>(nameUtf8.size()))));
      });

  // Inline Variable & Inline Procedure.
  add(QString(kInlineVariableActionId), QStringLiteral("Inline Local Variable"),
      actionKindCategoryName(ActionKind::Inline), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(
            planOdinInlineVariable(src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kInlineProcActionId), QStringLiteral("Inline Procedure Call"),
      actionKindCategoryName(ActionKind::Inline), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(
            planOdinInlineProc(src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  // Change Signature.
  add(QString(kChangeSignatureActionId), QStringLiteral("Change Procedure Signature..."),
      actionKindCategoryName(ActionKind::Signature), false,
      ActionInputSpec{ActionInputKind::ChangeSignature,
                      QStringLiteral("Change Procedure Signature..."),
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
        return ScopedRefactorAction::patchToPlanResult(planOdinChangeSignature(
            src, ctx.document.id, ctx.document.revision, sel,
            toOdinSignatureChange(src, sel, *sigArgs)));
      });

  // Move declarations.
  add(QString(kMoveDeclUpActionId), QStringLiteral("Move Declaration Up"),
      actionKindCategoryName(ActionKind::Move), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planOdinMoveDeclUpDown(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection), true));
      });

  add(QString(kMoveDeclDownActionId), QStringLiteral("Move Declaration Down"),
      actionKindCategoryName(ActionKind::Move), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planOdinMoveDeclUpDown(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection), false));
      });

  add(QString(kMoveDeclToFileActionId), QStringLiteral("Move Declaration to Package `.odin` File..."),
      actionKindCategoryName(ActionKind::Move), true,
      ActionInputSpec{ActionInputKind::TargetFilePath,
                      QStringLiteral("Move Declaration to Package `.odin` File..."),
                      QStringLiteral("Target sibling module / file stem:"),
                      QStringLiteral("helpers"), QStringLiteral("refactorMoveModulePromptDialog")},
      nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token) -> PlanResult {
        QString stem = QStringLiteral("helpers");
        if (const auto* c = std::get_if<CustomActionArgs>(&args); c && !c->payload.trimmed().isEmpty()) {
          stem = c->payload.trimmed();
        }
        return ScopedRefactorAction::patchToPlanResult(planOdinMoveDeclToFile(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection), stem));
      });

  // Organize `import`s.
  add(QString(kOrganizeImportsActionId), QStringLiteral("Organize & Prune `import`s"),
      actionKindCategoryName(ActionKind::Organize), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(
            planOdinOrganizeImports(src, ctx.document.id, ctx.document.revision));
      });

  // Convert & control-flow actions.
  add(QString(kInvertIfActionId), QStringLiteral("Invert `if` Condition"),
      actionKindCategoryName(ActionKind::Convert), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(
            planOdinInvertIf(src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kConvertIfSwitchActionId), QStringLiteral("Convert `if`/`else if` <-> `switch`"),
      actionKindCategoryName(ActionKind::Convert), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(
            planOdinConvertIfSwitch(src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kTogglePartialSwitchActionId), QStringLiteral("Toggle `#partial switch`"),
      actionKindCategoryName(ActionKind::Convert), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planOdinTogglePartialSwitch(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kExpandUsingActionId), QStringLiteral("Expand / Remove `using`"),
      actionKindCategoryName(ActionKind::Convert), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(
            planOdinExpandUsing(src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kToggleNamedArgsActionId), QStringLiteral("Toggle Positional <-> Named Arguments"),
      actionKindCategoryName(ActionKind::Convert), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(
            planOdinToggleNamedArgs(src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kIfNotOkToOrReturnActionId), QStringLiteral("Convert `if !ok` to `or_return`"),
      actionKindCategoryName(ActionKind::Convert), false, {}, requireOdinSelection,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planOdinConvertIfNotOkToOrReturn(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kWrapSelectionActionId), QStringLiteral("Wrap Selection in `defer` / Control Block"),
      actionKindCategoryName(ActionKind::Convert), false, {}, requireOdinSelection,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments& args,
         std::stop_token) -> PlanResult {
        std::string kind = "defer";
        if (const auto* c = std::get_if<CustomActionArgs>(&args); c && !c->payload.trimmed().isEmpty()) {
          kind = c->payload.trimmed().toStdString();
        }
        return ScopedRefactorAction::patchToPlanResult(planOdinWrapSelection(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection), kind));
      });

  add(QString(kUnwrapSelectionActionId), QStringLiteral("Unwrap Odin Expression"),
      actionKindCategoryName(ActionKind::Convert), false, {}, requireOdinSelection,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(
            planOdinUnwrapSelection(src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kToggleMultilineListActionId), QStringLiteral("Toggle Multi-Line / Single-Line List"),
      actionKindCategoryName(ActionKind::Convert), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planOdinToggleMultilineList(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  // Generate actions.
  add(QString(kFillMissingActionId), QStringLiteral("Fill Missing `switch` Cases / Struct Fields"),
      actionKindCategoryName(ActionKind::Generate), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planOdinFillMissingCasesOrFields(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kGenerateTestStubActionId), QStringLiteral("Generate `@(test)` Procedure Stub"),
      actionKindCategoryName(ActionKind::Generate), false, {}, nullptr,
      [](std::string_view src, const RefactorContext& ctx, const ActionArguments&,
         std::stop_token) -> PlanResult {
        return ScopedRefactorAction::patchToPlanResult(planOdinGenerateTestStub(
            src, ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });
}

QString OdinRefactorProvider::languageId() const { return QStringLiteral("odin"); }

QStringList OdinRefactorProvider::supportedExtensions() const { return {QStringLiteral("odin")}; }

std::span<const std::shared_ptr<const IRefactorAction>> OdinRefactorProvider::actions() const {
  return m_actions;
}

QString OdinRefactorProvider::canonicalActionIntent(QStringView idOrTitle,
                                                    QStringView lspKind) const {
  (void)lspKind;
  QString s = idOrTitle.toString().toLower().trimmed();
  if (s.startsWith(QLatin1String("[lsp] ")) || s.startsWith(QLatin1String("[ast] "))) {
    s.remove(0, 6);
  }
  if (s.contains(QLatin1String("invert_if")) || s.contains(QLatin1String("invert if")) ||
      s.contains(QLatin1String("invert `if`"))) {
    return QStringLiteral("invert_if");
  }
  if (s.contains(QLatin1String("rename"))) return QStringLiteral("rename");
  if (s.contains(QLatin1String("change_signature")) ||
      s.contains(QLatin1String("change signature"))) {
    return QStringLiteral("change_signature");
  }
  if (s.contains(QLatin1String("extract_function")) || s.contains(QLatin1String("extract proc"))) {
    return QStringLiteral("extract_proc");
  }
  if (s.contains(QLatin1String("extract_constant"))) return QStringLiteral("extract_constant");
  if (s.contains(QLatin1String("extract_variable"))) return QStringLiteral("extract_variable");
  if (s.contains(QLatin1String("organize")) && s.contains(QLatin1String("import"))) {
    return QStringLiteral("organize_imports");
  }
  return s;
}

}  // namespace gridlock::core::refactor::odin
