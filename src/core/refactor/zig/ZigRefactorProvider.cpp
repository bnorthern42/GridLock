/**
 * @file ZigRefactorProvider.cpp
 * @brief Full AST-backed Zig `ILanguageRefactorProvider` implementation and `zls`
 *        action deduplication bridge. Zig supports `//` line comments ONLY (no block comments).
 */

#include "ZigRefactorProvider.hpp"

#include "../ast/PatchSet.hpp"
#include "../languages/LineCommentAction.hpp"
#include "../languages/PolyglotRefactorProvider.hpp"
#include "ZigCoreRefactors.hpp"
#include "ZigStructuralRefactors.hpp"

#include <QSet>

#include <functional>

namespace gridlock::core::refactor::zig {

using namespace gridlock::core::refactor::ast;

namespace {

[[nodiscard]] SyntaxSpan toSpan(const ByteRange& r) noexcept {
  return SyntaxSpan{r.begin.value, r.end.value, 0, 0};
}

[[nodiscard]] PlanResult patchToPlanResult(std::expected<PatchSet, RefactorError>&& res) {
  if (!res.has_value()) return std::unexpected(res.error());
  return res->toRefactorPlan();
}

class ZigLambdaAction final : public IRefactorAction {
 public:
  using AvailFn = std::function<Availability(const RefactorContext&)>;
  using PlanFn = std::function<PlanResult(const RefactorContext&, const ActionArguments&)>;

  ZigLambdaAction(ActionDescriptor desc, AvailFn availFn, PlanFn planFn)
      : m_desc(std::move(desc)), m_avail(std::move(availFn)), m_plan(std::move(planFn)) {}

  [[nodiscard]] ActionDescriptor descriptor() const override { return m_desc; }

  [[nodiscard]] Availability availability(const RefactorContext& ctx) const override {
    if (ctx.readOnly) {
      return Availability{AvailabilityState::ReadOnly,
                          QStringLiteral("Document is read-only.")};
    }
    if (ctx.language.languageId != QLatin1String("zig")) {
      return Availability{AvailabilityState::Unsupported,
                          QStringLiteral("Action applies to Zig (.zig/.zon) files.")};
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

[[nodiscard]] QString canonicalZigActionIntent(const QString& idOrTitle, const QString& kind = {}) {
  const QString k = kind.toLower().trimmed();
  if (k == QStringLiteral("source.organizeimports")) return QStringLiteral("organize_imports");
  if (k == QStringLiteral("source.fixall")) return QStringLiteral("fix_all");

  QString s = idOrTitle.toLower().trimmed();
  if (s.startsWith(QStringLiteral("[lsp] "))) s = s.mid(6);
  if (s.startsWith(QStringLiteral("[ast] "))) s = s.mid(6);
  if (s.contains(QStringLiteral("organize")) && s.contains(QStringLiteral("import"))) {
    return QStringLiteral("organize_imports");
  }
  if (s.contains(QStringLiteral("fix all")) || s.contains(QStringLiteral("fixall"))) {
    return QStringLiteral("fix_all");
  }
  if (s.contains(QStringLiteral("rename"))) return QStringLiteral("rename");
  if (s.contains(QStringLiteral("extract_function")) || s.contains(QStringLiteral("extract function"))) {
    return QStringLiteral("extract_function");
  }
  if (s.contains(QStringLiteral("extract_constant")) || s.contains(QStringLiteral("top-level const"))) {
    return QStringLiteral("extract_constant");
  }
  if (s.contains(QStringLiteral("extract_variable")) || s.contains(QStringLiteral("extract const"))) {
    return QStringLiteral("extract_variable");
  }
  if (s.contains(QStringLiteral("invert_if")) || s.contains(QStringLiteral("invert if")) ||
      s.contains(QStringLiteral("invert `if`"))) {
    return QStringLiteral("invert_if");
  }
  return s;
}

}  // namespace

ZigRefactorProvider::ZigRefactorProvider() {
  // Zig supports `//` line comments ONLY (strictly zero `/* */` block comments!).
  m_actions.push_back(std::make_shared<LineCommentAction>(QByteArrayLiteral("//")));

  auto requireNonEmptySelection = [](const RefactorContext& ctx) -> Availability {
    if (ctx.selection.isEmpty()) {
      return Availability{AvailabilityState::InvalidSelection,
                          QStringLiteral("Select a Zig expression or block first.")};
    }
    return Availability{AvailabilityState::Available, {}};
  };

  auto add = [&](QString id, QString title, QString category, bool multiFile,
                 ZigLambdaAction::AvailFn avail, ZigLambdaAction::PlanFn planner) {
    m_actions.push_back(std::make_shared<ZigLambdaAction>(
        ActionDescriptor{std::move(id), std::move(title), std::move(category),
                         AnalysisRequirement::SyntaxTree, multiFile},
        std::move(avail), std::move(planner)));
  };

  // Rename (preserving `refactor.rename_local` backward-compatible ID).
  add(QString(PolyglotRefactorProvider::kRenameLocalActionId),
      QStringLiteral("Rename Symbol (AST)..."), actionKindCategoryName(ActionKind::Rename), false,
      nullptr, [](const RefactorContext& ctx, const ActionArguments& args) -> PlanResult {
        const auto* r = std::get_if<RenameArgs>(&args);
        if (!r || r->newName.trimmed().isEmpty()) {
          return std::unexpected(RefactorError{RefactorErrorCode::InvalidArguments,
                                               QStringLiteral("Rename requires a new Zig identifier.")});
        }
        const QByteArray bytes = ctx.document.materializeUtf8();
        const QByteArray newUtf8 = r->newName.trimmed().toUtf8();
        return patchToPlanResult(planZigRename(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection),
            std::string_view(newUtf8.constData(), static_cast<std::size_t>(newUtf8.size()))));
      });

  // Extract `const` (preserving `refactor.extract_variable`), Extract `var`, Extract Top-Level `const`, Extract `fn`.
  add(QString(PolyglotRefactorProvider::kExtractVariableActionId),
      QStringLiteral("Extract Constant (`const`)..."), actionKindCategoryName(ActionKind::Extract),
      false, requireNonEmptySelection,
      [](const RefactorContext& ctx, const ActionArguments& args) -> PlanResult {
        const auto* e = std::get_if<ExtractVariableArgs>(&args);
        const QString name =
            (e && !e->variableName.trimmed().isEmpty()) ? e->variableName.trimmed() : QStringLiteral("extracted");
        const QByteArray bytes = ctx.document.materializeUtf8();
        const QByteArray nameUtf8 = name.toUtf8();
        return patchToPlanResult(planZigExtractVariable(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection),
            std::string_view(nameUtf8.constData(), static_cast<std::size_t>(nameUtf8.size())),
            false, false));
      });

  add(QString(kExtractVarActionId), QStringLiteral("Extract Mutable Variable (`var`)..."),
      actionKindCategoryName(ActionKind::Extract), false, requireNonEmptySelection,
      [](const RefactorContext& ctx, const ActionArguments& args) -> PlanResult {
        const auto* e = std::get_if<ExtractVariableArgs>(&args);
        const QString name =
            (e && !e->variableName.trimmed().isEmpty()) ? e->variableName.trimmed() : QStringLiteral("extracted");
        const QByteArray bytes = ctx.document.materializeUtf8();
        const QByteArray nameUtf8 = name.toUtf8();
        return patchToPlanResult(planZigExtractVariable(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection),
            std::string_view(nameUtf8.constData(), static_cast<std::size_t>(nameUtf8.size())),
            false, true));
      });

  add(QString(kExtractConstantActionId), QStringLiteral("Extract Top-Level Constant..."),
      actionKindCategoryName(ActionKind::Extract), false, requireNonEmptySelection,
      [](const RefactorContext& ctx, const ActionArguments& args) -> PlanResult {
        const auto* e = std::get_if<ExtractVariableArgs>(&args);
        const QString name =
            (e && !e->variableName.trimmed().isEmpty()) ? e->variableName.trimmed() : QStringLiteral("const_val");
        const QByteArray bytes = ctx.document.materializeUtf8();
        const QByteArray nameUtf8 = name.toUtf8();
        return patchToPlanResult(planZigExtractConstant(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection),
            std::string_view(nameUtf8.constData(), static_cast<std::size_t>(nameUtf8.size()))));
      });

  add(QString(PolyglotRefactorProvider::kExtractFunctionActionId),
      QStringLiteral("Extract Function / Method..."), actionKindCategoryName(ActionKind::Extract),
      false, requireNonEmptySelection,
      [](const RefactorContext& ctx, const ActionArguments& args) -> PlanResult {
        const auto* e = std::get_if<ExtractFunctionArgs>(&args);
        const QString name =
            (e && !e->functionName.trimmed().isEmpty()) ? e->functionName.trimmed() : QStringLiteral("extracted");
        const QByteArray bytes = ctx.document.materializeUtf8();
        const QByteArray nameUtf8 = name.toUtf8();
        return patchToPlanResult(planZigExtractFunction(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection),
            std::string_view(nameUtf8.constData(), static_cast<std::size_t>(nameUtf8.size()))));
      });

  // Inline `const`/`var` & Inline `fn`.
  add(QString(kInlineVariableActionId), QStringLiteral("Inline Local (`const`/`var`)"),
      actionKindCategoryName(ActionKind::Inline), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planZigInlineVariable(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kInlineFunctionActionId), QStringLiteral("Inline Function Call"),
      actionKindCategoryName(ActionKind::Inline), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planZigInlineFunction(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  // Move declarations.
  add(QString(kMoveDeclUpActionId), QStringLiteral("Move Declaration Up"),
      actionKindCategoryName(ActionKind::Move), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planZigMoveDeclUpDown(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection), true));
      });

  add(QString(kMoveDeclDownActionId), QStringLiteral("Move Declaration Down"),
      actionKindCategoryName(ActionKind::Move), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planZigMoveDeclUpDown(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection), false));
      });

  add(QString(kMoveDeclToFileActionId), QStringLiteral("Move Declaration to Sibling `.zig` File..."),
      actionKindCategoryName(ActionKind::Move), true, nullptr,
      [](const RefactorContext& ctx, const ActionArguments& args) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        QString mod = QStringLiteral("helpers");
        if (const auto* c = std::get_if<CustomActionArgs>(&args); c && !c->payload.trimmed().isEmpty()) {
          mod = c->payload.trimmed();
        }
        return patchToPlanResult(planZigMoveDeclToFile(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection), mod));
      });

  // Organize `@import`s.
  add(QString(kOrganizeImportsActionId), QStringLiteral("Organize & Prune `@import`s"),
      actionKindCategoryName(ActionKind::Organize), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planZigOrganizeImports(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision));
      });

  // Convert actions.
  add(QString(kConvertFnMethodActionId), QStringLiteral("Convert Free `fn` <-> Container Method"),
      actionKindCategoryName(ActionKind::Convert), true, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planZigConvertFnMethod(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kToggleConstVarActionId), QStringLiteral("Toggle `const` <-> `var`"),
      actionKindCategoryName(ActionKind::Convert), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planZigToggleConstVar(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kInvertIfActionId), QStringLiteral("Invert `if` Condition"),
      actionKindCategoryName(ActionKind::Convert), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planZigInvertIf(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kConvertIfSwitchActionId), QStringLiteral("Convert `if`/`else if` <-> `switch`"),
      actionKindCategoryName(ActionKind::Convert), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planZigConvertIfSwitch(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kToggleCatchTryActionId), QStringLiteral("Convert `catch unreachable` <-> `try`"),
      actionKindCategoryName(ActionKind::Convert), false, requireNonEmptySelection,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planZigToggleCatchTry(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kWrapSelectionActionId), QStringLiteral("Wrap Selection in `try` / Block"),
      actionKindCategoryName(ActionKind::Convert), false, requireNonEmptySelection,
      [](const RefactorContext& ctx, const ActionArguments& args) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        std::string kind = "try";
        if (const auto* c = std::get_if<CustomActionArgs>(&args); c && !c->payload.trimmed().isEmpty()) {
          kind = c->payload.trimmed().toStdString();
        }
        return patchToPlanResult(planZigWrapSelection(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection), kind));
      });

  add(QString(kUnwrapSelectionActionId), QStringLiteral("Unwrap Zig Expression"),
      actionKindCategoryName(ActionKind::Convert), false, requireNonEmptySelection,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planZigUnwrapSelection(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kToggleMultilineListActionId), QStringLiteral("Toggle Multi-Line / Single-Line List"),
      actionKindCategoryName(ActionKind::Convert), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planZigToggleMultilineList(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  // Generate actions.
  add(QString(kFillMissingActionId), QStringLiteral("Fill Missing Struct Fields / `switch` Prongs"),
      actionKindCategoryName(ActionKind::Generate), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planZigFillMissingFieldsOrProngs(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kGenerateTestStubActionId), QStringLiteral("Generate `test` Stub"),
      actionKindCategoryName(ActionKind::Generate), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planZigGenerateTestStub(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });
}

QString ZigRefactorProvider::languageId() const { return QStringLiteral("zig"); }

QStringList ZigRefactorProvider::supportedExtensions() const {
  return {QStringLiteral("zig"), QStringLiteral("zon")};
}

std::span<const std::shared_ptr<const IRefactorAction>> ZigRefactorProvider::actions() const {
  return m_actions;
}

QVector<core::LspCodeActionItem> mergeAndDeduplicateZigActions(
    const QVector<core::LspCodeActionItem>& lspActions,
    const std::vector<ActionDescriptor>& astActions) {
  QVector<core::LspCodeActionItem> out;
  QSet<QString> claimedIntents;

  for (core::LspCodeActionItem item : lspActions) {
    const QString intent = canonicalZigActionIntent(item.title, item.kind);
    claimedIntents.insert(intent);
    if (!item.title.startsWith(QStringLiteral("[LSP] ")) &&
        !item.title.startsWith(QStringLiteral("[AST] "))) {
      item.title = QStringLiteral("[LSP] ") + item.title;
    }
    out.append(std::move(item));
  }

  for (const ActionDescriptor& desc : astActions) {
    const QString intentById = canonicalZigActionIntent(desc.id);
    const QString intentByTitle = canonicalZigActionIntent(desc.title);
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

}  // namespace gridlock::core::refactor::zig
