/**
 * @file RustRefactorProvider.cpp
 * @brief `IRefactorAction` wrappers for GridLock's AST-backed Rust refactoring suite and
 *        `rust-analyzer` LSP action deduplication helper.
 */

#include "RustRefactorProvider.hpp"

#include "../ast/PatchSet.hpp"
#include "../languages/BlockCommentAction.hpp"
#include "../languages/LineCommentAction.hpp"
#include "../languages/PolyglotRefactorProvider.hpp"
#include "RustCoreRefactors.hpp"
#include "RustStructuralRefactors.hpp"

#include <QSet>

#include <functional>
#include <string>
#include <string_view>
#include <utility>

namespace gridlock::core::refactor::rust {

using namespace gridlock::core::refactor::ast;

namespace {

[[nodiscard]] SyntaxSpan toSpan(const ByteRange& r) noexcept {
  return SyntaxSpan::fromByteRange(r);
}

[[nodiscard]] PlanResult patchToPlanResult(std::expected<PatchSet, RefactorError>&& res) {
  if (!res.has_value()) return std::unexpected(res.error());
  return res->toRefactorPlan();
}

/** @brief Lightweight lambda-backed `IRefactorAction` adapter keeping provider wrappers concise. */
class RustFnAction final : public IRefactorAction {
 public:
  using AvailFn = std::function<Availability(const RefactorContext&)>;
  using PlanFn = std::function<PlanResult(const RefactorContext&, const ActionArguments&)>;

  RustFnAction(ActionDescriptor desc, AvailFn availFn, PlanFn planFn)
      : m_desc(std::move(desc)), m_avail(std::move(availFn)), m_plan(std::move(planFn)) {}

  [[nodiscard]] ActionDescriptor descriptor() const override { return m_desc; }

  [[nodiscard]] Availability availability(const RefactorContext& ctx) const override {
    if (ctx.readOnly) {
      return Availability{AvailabilityState::ReadOnly,
                          QStringLiteral("Document is read-only.")};
    }
    if (ctx.language.languageId != QLatin1String("rust")) {
      return Availability{AvailabilityState::Unsupported,
                          QStringLiteral("Action applies to Rust (.rs) files.")};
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

[[nodiscard]] Availability requireNonEmptySelection(const RefactorContext& ctx) {
  if (ctx.selection.isEmpty()) {
    return Availability{AvailabilityState::InvalidSelection,
                        QStringLiteral("Select a Rust expression or statement first.")};
  }
  return Availability{AvailabilityState::Available, {}};
}

[[nodiscard]] QString canonicalRustActionIntent(const QString& titleOrId) {
  const QString s = titleOrId.trimmed().toLower();
  if (s.contains(QStringLiteral("extract_function")) ||
      s.contains(QStringLiteral("extract into function")) ||
      s.contains(QStringLiteral("extract function"))) {
    return QStringLiteral("extract_function");
  }
  if (s.contains(QStringLiteral("extract_variable")) ||
      s.contains(QStringLiteral("extract into variable")) ||
      s.contains(QStringLiteral("extract variable"))) {
    return QStringLiteral("extract_variable");
  }
  if (s.contains(QStringLiteral("extract_constant")) ||
      s.contains(QStringLiteral("extract into constant")) ||
      s.contains(QStringLiteral("extract constant"))) {
    return QStringLiteral("extract_constant");
  }
  if (s.contains(QStringLiteral("inline_variable")) ||
      s.contains(QStringLiteral("inline local")) ||
      s.contains(QStringLiteral("inline variable"))) {
    return QStringLiteral("inline_variable");
  }
  if (s.contains(QStringLiteral("inline_function")) ||
      s.contains(QStringLiteral("inline call")) ||
      s.contains(QStringLiteral("inline function"))) {
    return QStringLiteral("inline_function");
  }
  if (s.contains(QStringLiteral("invert_if")) || s.contains(QStringLiteral("invert if"))) {
    return QStringLiteral("invert_if");
  }
  if (s.contains(QStringLiteral("if_let")) || s.contains(QStringLiteral("if let"))) {
    return QStringLiteral("convert_if_let_match");
  }
  if (s.contains(QStringLiteral("let_else")) || s.contains(QStringLiteral("let else")) ||
      s.contains(QStringLiteral("let ... else"))) {
    return QStringLiteral("convert_match_to_let_else");
  }
  if (s.contains(QStringLiteral("fill_struct")) || s.contains(QStringLiteral("fill struct"))) {
    return QStringLiteral("fill_struct_fields");
  }
  if (s.contains(QStringLiteral("organize_uses")) || s.contains(QStringLiteral("organize import")) ||
      s.contains(QStringLiteral("organize `use`"))) {
    return QStringLiteral("organize_uses");
  }
  if (s.contains(QStringLiteral("unwrap_to_question")) ||
      (s.contains(QStringLiteral("unwrap")) && s.contains(QLatin1Char('?')))) {
    return QStringLiteral("unwrap_to_question_mark");
  }
  if (s.contains(QStringLiteral("rename_local")) || s.contains(QStringLiteral("rename symbol"))) {
    return QStringLiteral("rename_symbol");
  }
  return s;
}

}  // namespace

RustRefactorProvider::RustRefactorProvider() {
  auto add = [&](QString id, QString title, QString category, bool multiFile,
                 RustFnAction::AvailFn avail, RustFnAction::PlanFn plan) {
    m_actions.push_back(std::make_shared<RustFnAction>(
        ActionDescriptor{std::move(id), std::move(title), std::move(category),
                         AnalysisRequirement::SyntaxTree, multiFile},
        std::move(avail), std::move(plan)));
  };

  // Source comments (preserving Prompt 654/655 IDs verbatim).
  m_actions.push_back(std::make_shared<LineCommentAction>(QByteArrayLiteral("//")));
  m_actions.push_back(std::make_shared<BlockCommentAction>(
      QByteArrayLiteral("/*"), QByteArrayLiteral("*/"), /*allowNested=*/true));

  // Rename (preserving `refactor.rename_local` ID).
  add(QString(PolyglotRefactorProvider::kRenameLocalActionId),
      QStringLiteral("Rename Symbol (AST)..."), actionKindCategoryName(ActionKind::Rename), true,
      [](const RefactorContext&) { return Availability{AvailabilityState::Available, {}}; },
      [](const RefactorContext& ctx, const ActionArguments& args) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        QString newName;
        if (const auto* r = std::get_if<RenameArgs>(&args)) newName = r->newName.trimmed();
        else if (const auto* c = std::get_if<CustomActionArgs>(&args)) newName = c->payload.trimmed();
        const std::string utf8Name = newName.toStdString();
        return patchToPlanResult(planRustRename(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection), utf8Name));
      });

  // Extract Variable (preserving `refactor.extract_variable` ID).
  add(QString(PolyglotRefactorProvider::kExtractVariableActionId),
      QStringLiteral("Extract Local Variable (`let`)..."),
      actionKindCategoryName(ActionKind::Extract), false, requireNonEmptySelection,
      [](const RefactorContext& ctx, const ActionArguments& args) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        QString name = QStringLiteral("extracted");
        if (const auto* e = std::get_if<ExtractVariableArgs>(&args); e && !e->variableName.trimmed().isEmpty()) {
          name = e->variableName.trimmed();
        }
        const std::string utf8Name = name.toStdString();
        return patchToPlanResult(planRustExtractVariable(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection), utf8Name, false, false));
      });

  // Extract Constant.
  add(QString(kExtractConstantActionId), QStringLiteral("Extract Constant (`const`)..."),
      actionKindCategoryName(ActionKind::Extract), false, requireNonEmptySelection,
      [](const RefactorContext& ctx, const ActionArguments& args) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        QString name = QStringLiteral("EXTRACTED_CONST");
        if (const auto* e = std::get_if<ExtractVariableArgs>(&args); e && !e->variableName.trimmed().isEmpty()) {
          name = e->variableName.trimmed();
        } else if (const auto* c = std::get_if<CustomActionArgs>(&args); c && !c->payload.trimmed().isEmpty()) {
          name = c->payload.trimmed();
        }
        return patchToPlanResult(planRustExtractConstant(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection), name.toStdString()));
      });

  // Extract Function / Method (preserving `refactor.extract_function` ID).
  add(QString(PolyglotRefactorProvider::kExtractFunctionActionId),
      QStringLiteral("Extract Function / Method..."),
      actionKindCategoryName(ActionKind::Extract), false, requireNonEmptySelection,
      [](const RefactorContext& ctx, const ActionArguments& args) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        QString name = QStringLiteral("extracted");
        if (const auto* e = std::get_if<ExtractFunctionArgs>(&args); e && !e->functionName.trimmed().isEmpty()) {
          name = e->functionName.trimmed();
        }
        return patchToPlanResult(planRustExtractFunction(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection), name.toStdString()));
      });

  // Inline Variable & Inline Function.
  add(QString(kInlineVariableActionId), QStringLiteral("Inline Variable"),
      actionKindCategoryName(ActionKind::Inline), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planRustInlineVariable(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kInlineFunctionActionId), QStringLiteral("Inline Function / Method"),
      actionKindCategoryName(ActionKind::Inline), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planRustInlineFunction(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  // Move Item Up / Down / To Sibling Module.
  add(QString(kMoveItemUpActionId), QStringLiteral("Move Item Up"),
      actionKindCategoryName(ActionKind::Move), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planRustMoveItemUpDown(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection), true));
      });

  add(QString(kMoveItemDownActionId), QStringLiteral("Move Item Down"),
      actionKindCategoryName(ActionKind::Move), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planRustMoveItemUpDown(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection), false));
      });

  add(QString(kMoveItemToModuleActionId), QStringLiteral("Move Item to Sibling Module..."),
      actionKindCategoryName(ActionKind::Move), true, nullptr,
      [](const RefactorContext& ctx, const ActionArguments& args) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        QString mod = QStringLiteral("extracted_mod");
        if (const auto* c = std::get_if<CustomActionArgs>(&args); c && !c->payload.trimmed().isEmpty()) {
          mod = c->payload.trimmed();
        }
        return patchToPlanResult(planRustMoveItemToModule(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection), mod));
      });

  // Organize `use` Imports & Replace Path with `use`.
  add(QString(kOrganizeUsesActionId), QStringLiteral("Organize `use` Imports"),
      actionKindCategoryName(ActionKind::Organize), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planRustOrganizeUses(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision));
      });

  add(QString(kReplacePathWithUseActionId), QStringLiteral("Replace Qualified Path with `use`"),
      actionKindCategoryName(ActionKind::Organize), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planRustReplacePathWithUse(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  // Convert & Idiom Rewrites.
  add(QString(kConvertFnMethodActionId), QStringLiteral("Convert Free `fn` <-> `impl` Method"),
      actionKindCategoryName(ActionKind::Convert), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planRustConvertFnMethod(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kCycleVisibilityActionId), QStringLiteral("Cycle Visibility"),
      actionKindCategoryName(ActionKind::Convert), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planRustCycleVisibility(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kInvertIfActionId), QStringLiteral("Invert `if` Condition"),
      actionKindCategoryName(ActionKind::Convert), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planRustInvertIf(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kConvertIfLetMatchActionId), QStringLiteral("Convert `if let` <-> `match`"),
      actionKindCategoryName(ActionKind::Convert), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planRustConvertIfLetMatch(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kToggleMatchArmBlockActionId), QStringLiteral("Toggle `match` Arm Block"),
      actionKindCategoryName(ActionKind::Convert), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planRustToggleMatchArmBlock(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kConvertMatchToLetElseActionId), QStringLiteral("Convert `match` to `let ... else`"),
      actionKindCategoryName(ActionKind::Convert), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planRustConvertMatchToLetElse(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kUnwrapToQuestionMarkActionId), QStringLiteral("Convert `.unwrap()` to `?`"),
      actionKindCategoryName(ActionKind::Convert), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planRustUnwrapToQuestionMark(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kToggleExplicitReturnActionId), QStringLiteral("Toggle Explicit `return`"),
      actionKindCategoryName(ActionKind::Convert), false, requireNonEmptySelection,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planRustToggleExplicitReturn(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kToggleMultilineListActionId), QStringLiteral("Toggle Multi-Line / Single-Line List"),
      actionKindCategoryName(ActionKind::Convert), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planRustToggleMultilineList(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kWrapSelectionActionId), QStringLiteral("Wrap Selection in `Some(...)`"),
      actionKindCategoryName(ActionKind::Convert), false, requireNonEmptySelection,
      [](const RefactorContext& ctx, const ActionArguments& args) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        std::string kind = "Some";
        if (const auto* c = std::get_if<CustomActionArgs>(&args); c && !c->payload.trimmed().isEmpty()) {
          kind = c->payload.trimmed().toStdString();
        }
        return patchToPlanResult(planRustWrapSelection(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection), kind));
      });

  add(QString(kUnwrapSelectionActionId), QStringLiteral("Unwrap Wrapper Expression"),
      actionKindCategoryName(ActionKind::Convert), false, requireNonEmptySelection,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planRustUnwrapSelection(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  // Generate actions.
  add(QString(kFillStructFieldsActionId), QStringLiteral("Fill Missing Struct Fields"),
      actionKindCategoryName(ActionKind::Generate), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments&) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        return patchToPlanResult(planRustFillStructFields(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection)));
      });

  add(QString(kToggleDeriveActionId), QStringLiteral("Toggle `#[derive(Debug)]`"),
      actionKindCategoryName(ActionKind::Generate), false, nullptr,
      [](const RefactorContext& ctx, const ActionArguments& args) -> PlanResult {
        const QByteArray bytes = ctx.document.materializeUtf8();
        std::string trName = "Debug";
        if (const auto* c = std::get_if<CustomActionArgs>(&args); c && !c->payload.trimmed().isEmpty()) {
          trName = c->payload.trimmed().toStdString();
        }
        return patchToPlanResult(planRustToggleDerive(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
            ctx.document.id, ctx.document.revision, toSpan(ctx.selection), trName));
      });
}

QString RustRefactorProvider::languageId() const { return QStringLiteral("rust"); }

QStringList RustRefactorProvider::supportedExtensions() const { return {QStringLiteral("rs")}; }

std::span<const std::shared_ptr<const IRefactorAction>> RustRefactorProvider::actions() const {
  return m_actions;
}

QVector<core::LspCodeActionItem> mergeAndDeduplicateRustActions(
    const QVector<core::LspCodeActionItem>& lspActions,
    const std::vector<ActionDescriptor>& astActions) {
  QVector<core::LspCodeActionItem> out;
  QSet<QString> claimedIntents;

  for (core::LspCodeActionItem item : lspActions) {
    const QString intent = canonicalRustActionIntent(item.title);
    claimedIntents.insert(intent);
    if (!item.title.startsWith(QStringLiteral("[LSP] ")) &&
        !item.title.startsWith(QStringLiteral("[AST] "))) {
      item.title = QStringLiteral("[LSP] ") + item.title;
    }
    out.append(std::move(item));
  }

  for (const ActionDescriptor& desc : astActions) {
    const QString intentById = canonicalRustActionIntent(desc.id);
    const QString intentByTitle = canonicalRustActionIntent(desc.title);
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

}  // namespace gridlock::core::refactor::rust
