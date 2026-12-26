/**
 * @file OdinRefactorProvider.cpp
 * @brief Full AST-backed Odin `ILanguageRefactorProvider` implementation and `ols`
 *        action deduplication bridge.
 */

#include "OdinRefactorProvider.hpp"

#include "../ast/PatchSet.hpp"
#include "../languages/BlockCommentAction.hpp"
#include "../languages/LineCommentAction.hpp"
#include "../languages/PolyglotRefactorProvider.hpp"
#include "OdinCoreRefactors.hpp"
#include "OdinStructuralRefactors.hpp"

#include <QSet>

#include <functional>

namespace gridlock::core::refactor::odin {

using namespace gridlock::core::refactor::ast;

namespace {

[[nodiscard]] SyntaxSpan toSpan(const ByteRange& r) noexcept {
  return SyntaxSpan::fromByteRange(r);
}

[[nodiscard]] PlanResult patchToPlanResult(std::expected<PatchSet, RefactorError>&& res) {
  if (!res.has_value()) return std::unexpected(res.error());
  return res->toRefactorPlan();
}

class OdinLambdaAction final : public IRefactorAction {
 public:
  using AvailFn = std::function<Availability(const RefactorContext&)>;
  using PlanFn = std::function<PlanResult(const RefactorContext&, const ActionArguments&)>;

  OdinLambdaAction(ActionDescriptor desc, AvailFn availFn, PlanFn planFn)
      : m_desc(std::move(desc)), m_avail(std::move(availFn)), m_plan(std::move(planFn)) {}

  [[nodiscard]] ActionDescriptor descriptor() const override { return m_desc; }

  [[nodiscard]] Availability availability(const RefactorContext& ctx) const override {
    if (ctx.readOnly) {
      return Availability{AvailabilityState::ReadOnly,
                          QStringLiteral("Document is read-only.")};
    }
    if (ctx.language.languageId != QLatin1String("odin")) {
      return Availability{AvailabilityState::Unsupported,
                          QStringLiteral("Action applies to Odin (.odin) files.")};
    }
    return m_avail ? m_avail(ctx) : Availability{AvailabilityState::Available, {}};
  }

  [[nodiscard]] PlanResult plan(const RefactorContext& ctx,
                                const ActionArguments& args,
                                std::stop_token stop) const override {
    if (stop.stop_requested()) {
      return std::unexpected(
          RefactorError{RefactorErrorCode::Cancelled, QStringLiteral("Cancelled.")});
    }
    const Availability av = availability(ctx);
    if (!av.isAvailable()) {
      const RefactorErrorCode code =
          (av.state == AvailabilityState::InvalidSelection) ? RefactorErrorCode::InvalidSelection
          : (av.state == AvailabilityState::Ambiguous || av.state == AvailabilityState::Unsafe)
              ? RefactorErrorCode::SemanticConflict
              : RefactorErrorCode::Unsupported;
      return std::unexpected(RefactorError{code, av.reason});
    }
    return m_plan(ctx, args);
  }

 private:
  ActionDescriptor m_desc;
  AvailFn m_avail;
  PlanFn m_plan;
};

[[nodiscard]] QString canonicalOdinActionIntent(const QString& idOrTitle) {
  QString s = idOrTitle.toLower().trimmed();
  if (s.startsWith(QStringLiteral("[lsp] "))) s = s.mid(6);
  if (s.startsWith(QStringLiteral("[ast] "))) s = s.mid(6);
  if (s.contains(QStringLiteral("invert_if")) || s.contains(QStringLiteral("invert if")) ||
      s.contains(QStringLiteral("invert `if`"))) {
    return QStringLiteral("invert_if");
  }
  if (s.contains(QStringLiteral("rename"))) return QStringLiteral("rename");
  if (s.contains(QStringLiteral("extract_function")) || s.contains(QStringLiteral("extract proc"))) {
    return QStringLiteral("extract_proc");
  }
  if (s.contains(QStringLiteral("extract_constant"))) return QStringLiteral("extract_constant");
  if (s.contains(QStringLiteral("extract_variable"))) return QStringLiteral("extract_variable");
  if (s.contains(QStringLiteral("organize")) && s.contains(QStringLiteral("import"))) {
    return QStringLiteral("organize_imports");
  }
  return s;
}

}  // namespace

OdinRefactorProvider::OdinRefactorProvider() {
  // Preserve Prompt 654 line (`//`) and nested block (`/* */`) comment toggles.
  m_actions.push_back(std::make_shared<LineCommentAction>(QByteArrayLiteral("//")));
  m_actions.push_back(std::make_shared<BlockCommentAction>(
      QByteArrayLiteral("/*"), QByteArrayLiteral("*/"), /*allowNested=*/true));

  auto requireNonEmptySelection = [](const RefactorContext& ctx) -> Availability {
    if (ctx.selection.isEmpty()) {
      return Availability{AvailabilityState::InvalidSelection,
                          QStringLiteral("Select an Odin expression or block first.")};
    }
    return Availability{AvailabilityState::Available, {}};
  };

  auto add = [&](QString id, QString title, QString category, bool multiFile,
                 OdinLambdaAction::AvailFn avail, OdinLambdaAction::PlanFn planner) {
    m_actions.push_back(std::make_shared<OdinLambdaAction>(
        ActionDescriptor{std::move(id), std::move(title), std::move(category),
                         AnalysisRequirement::SyntaxTree, multiFile},
        std::move(avail), std::move(planner)));
  };

  // Rename (preserving `refactor.rename_local` backward-compatible ID).
  add(QString(PolyglotRefactorProvider::kRenameLocalActionId),
      QStringLiteral("Rename Symbol (AST)..."), actionKindCategoryName(ActionKind::Rename), true,
      nullptr, [](const RefactorContext& ctx, const ActionArguments& args) -> PlanResult {
        const auto* r = std::get_if<RenameArgs>(&args);
        if (!r || r->newName.trimmed().isEmpty()) {
          return std::unexpected(RefactorError{RefactorErrorCode::InvalidArguments,
                                               QStringLiteral("Rename requires a new Odin identifier.")});
        }
        const QByteArray bytes = ctx.document.materializeUtf8();
        const QByteArray newUtf8 = r->newName.trimmed().toUtf8();
        return patchToPlanResult(planOdinRename(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection),
            std::string_view(newUtf8.constData(), static_cast<std::size_t>(newUtf8.size()))));
      });

  // Extract Variable (`:=`), Extract Package Constant (`::`), Extract Procedure (`proc`).
  add(QString(PolyglotRefactorProvider::kExtractVariableActionId),
      QStringLiteral("Extract Variable (`:=`)..."), actionKindCategoryName(ActionKind::Extract),
      false, requireNonEmptySelection,
      [](const RefactorContext& ctx, const ActionArguments& args) -> PlanResult {
        const auto* e = std::get_if<ExtractVariableArgs>(&args);
        const QString name =
            (e && !e->variableName.trimmed().isEmpty()) ? e->variableName.trimmed() : QStringLiteral("extracted");
        const QByteArray bytes = ctx.document.materializeUtf8();
        const QByteArray nameUtf8 = name.toUtf8();
        return patchToPlanResult(planOdinExtractVariable(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection),
            std::string_view(nameUtf8.constData(), static_cast<std::size_t>(nameUtf8.size())), false));
      });

  add(QString(kExtractConstantActionId), QStringLiteral("Extract Package Constant (`::`)..."),
      actionKindCategoryName(ActionKind::Extract), false, requireNonEmptySelection,
      [](const RefactorContext& ctx, const ActionArguments& args) -> PlanResult {
        const auto* e = std::get_if<ExtractVariableArgs>(&args);
        const QString name =
            (e && !e->variableName.trimmed().isEmpty()) ? e->variableName.trimmed() : QStringLiteral("CONST_VAL");
        const QByteArray bytes = ctx.document.materializeUtf8();
        const QByteArray nameUtf8 = name.toUtf8();
        return patchToPlanResult(planOdinExtractConstant(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection),
            std::string_view(nameUtf8.constData(), static_cast<std::size_t>(nameUtf8.size()))));
      });

  add(QString(PolyglotRefactorProvider::kExtractFunctionActionId),
      QStringLiteral("Extract Procedure (`proc`)..."), actionKindCategoryName(ActionKind::Extract),
      false, requireNonEmptySelection,
      [](const RefactorContext& ctx, const ActionArguments& args) -> PlanResult {
        const auto* e = std::get_if<ExtractFunctionArgs>(&args);
        const QString name =
            (e && !e->functionName.trimmed().isEmpty()) ? e->functionName.trimmed() : QStringLiteral("extracted");
        const QByteArray bytes = ctx.document.materializeUtf8();
        const QByteArray nameUtf8 = name.toUtf8();
        return patchToPlanResult(planOdinExtractProc(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection),
            std::string_view(nameUtf8.constData(), static_cast<std::size_t>(nameUtf8.size()))));
      });

  // Inline Variable & Inline Procedure.
  add(QString(kInlineVariableActionId), QStringLiteral("Inline Local Variable"),
      actionKindCategoryName(ActionKind::Inline), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planOdinInlineVariable(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kInlineProcActionId), QStringLiteral("Inline Procedure Call"),
      actionKindCategoryName(ActionKind::Inline), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planOdinInlineProc(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  // Move declarations.
  add(QString(kMoveDeclUpActionId), QStringLiteral("Move Declaration Up"),
      actionKindCategoryName(ActionKind::Move), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planOdinMoveDeclUpDown(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection), true));
      });

  add(QString(kMoveDeclDownActionId), QStringLiteral("Move Declaration Down"),
      actionKindCategoryName(ActionKind::Move), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planOdinMoveDeclUpDown(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection), false));
      });

  add(QString(kMoveDeclToFileActionId), QStringLiteral("Move Declaration to Package `.odin` File..."),
      actionKindCategoryName(ActionKind::Move), true, nullptr,
      [](const RefactorContext& ctx, const ActionArguments& args) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        QString stem = QStringLiteral("helpers");
        if (const auto* c = std::get_if<CustomActionArgs>(&args); c && !c->payload.trimmed().isEmpty()) {
          stem = c->payload.trimmed();
        }
        return patchToPlanResult(planOdinMoveDeclToFile(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection), stem));
      });

  // Organize `import`s.
  add(QString(kOrganizeImportsActionId), QStringLiteral("Organize & Prune `import`s"),
      actionKindCategoryName(ActionKind::Organize), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planOdinOrganizeImports(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision));
      });

  // Convert & control-flow actions.
  add(QString(kInvertIfActionId), QStringLiteral("Invert `if` Condition"),
      actionKindCategoryName(ActionKind::Convert), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planOdinInvertIf(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kConvertIfSwitchActionId), QStringLiteral("Convert `if`/`else if` <-> `switch`"),
      actionKindCategoryName(ActionKind::Convert), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planOdinConvertIfSwitch(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kTogglePartialSwitchActionId), QStringLiteral("Toggle `#partial switch`"),
      actionKindCategoryName(ActionKind::Convert), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planOdinTogglePartialSwitch(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kExpandUsingActionId), QStringLiteral("Expand / Remove `using`"),
      actionKindCategoryName(ActionKind::Convert), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planOdinExpandUsing(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kToggleNamedArgsActionId), QStringLiteral("Toggle Positional <-> Named Arguments"),
      actionKindCategoryName(ActionKind::Convert), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planOdinToggleNamedArgs(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kIfNotOkToOrReturnActionId), QStringLiteral("Convert `if !ok` to `or_return`"),
      actionKindCategoryName(ActionKind::Convert), false, requireNonEmptySelection,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planOdinConvertIfNotOkToOrReturn(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kWrapSelectionActionId), QStringLiteral("Wrap Selection in `defer` / Control Block"),
      actionKindCategoryName(ActionKind::Convert), false, requireNonEmptySelection,
      [](const RefactorContext& ctx, const ActionArguments& args) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        std::string kind = "defer";
        if (const auto* c = std::get_if<CustomActionArgs>(&args); c && !c->payload.trimmed().isEmpty()) {
          kind = c->payload.trimmed().toStdString();
        }
        return patchToPlanResult(planOdinWrapSelection(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection), kind));
      });

  add(QString(kUnwrapSelectionActionId), QStringLiteral("Unwrap Odin Expression"),
      actionKindCategoryName(ActionKind::Convert), false, requireNonEmptySelection,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planOdinUnwrapSelection(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kToggleMultilineListActionId), QStringLiteral("Toggle Multi-Line / Single-Line List"),
      actionKindCategoryName(ActionKind::Convert), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planOdinToggleMultilineList(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  // Generate actions.
  add(QString(kFillMissingActionId), QStringLiteral("Fill Missing `switch` Cases / Struct Fields"),
      actionKindCategoryName(ActionKind::Generate), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planOdinFillMissingCasesOrFields(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kGenerateTestStubActionId), QStringLiteral("Generate `@(test)` Procedure Stub"),
      actionKindCategoryName(ActionKind::Generate), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planOdinGenerateTestStub(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });
}

QString OdinRefactorProvider::languageId() const { return QStringLiteral("odin"); }

QStringList OdinRefactorProvider::supportedExtensions() const { return {QStringLiteral("odin")}; }

std::span<const std::shared_ptr<const IRefactorAction>> OdinRefactorProvider::actions() const {
  return m_actions;
}

QVector<core::LspCodeActionItem> mergeAndDeduplicateOdinActions(
    const QVector<core::LspCodeActionItem>& lspActions,
    const std::vector<ActionDescriptor>& astActions) {
  QVector<core::LspCodeActionItem> out;
  QSet<QString> claimedIntents;

  for (core::LspCodeActionItem item : lspActions) {
    const QString intent = canonicalOdinActionIntent(item.title);
    claimedIntents.insert(intent);
    if (!item.title.startsWith(QStringLiteral("[LSP] ")) &&
        !item.title.startsWith(QStringLiteral("[AST] "))) {
      item.title = QStringLiteral("[LSP] ") + item.title;
    }
    out.append(std::move(item));
  }

  for (const ActionDescriptor& desc : astActions) {
    const QString intentById = canonicalOdinActionIntent(desc.id);
    const QString intentByTitle = canonicalOdinActionIntent(desc.title);
    if (claimedIntents.contains(intentById) || claimedIntents.contains(intentByTitle)) {
      continue;
    }
    claimedIntents.insert(intentById);
    core::LspCodeActionItem astItem;
    astItem.title = QStringLiteral("[AST] ") + desc.title;
    astItem.kind = QStringLiteral("refactor");
    astItem.category = core::LspCodeActionCategory::Refactor;
    astItem.commandId = desc.id;
    out.append(std::move(astItem));
  }
  return out;
}

}  // namespace gridlock::core::refactor::odin
