/**
 * @file AsmRefactorActions.cpp
 * @brief Dialect-aware Assembly Rename Label, Extract Constant/Equate, and GAS Block Comment
 *        actions backed by `src/core/refactor/asm/` AST/CFG planners.
 */

#include "AsmRefactorActions.hpp"
#include "AsmRefactorProvider.hpp"
#include "BlockCommentAction.hpp"
#include "LineCommentAction.hpp"
#include "../asm/AsmDialectProfile.hpp"
#include "../asm/AsmRefactorEngine.hpp"

#include <QFileInfo>

namespace gridlock::core::refactor {

namespace {

[[nodiscard]] LanguageContext effectiveAsmLanguage(const RefactorContext& ctx) {
  LanguageContext lang = ctx.language;
  if (lang.dialect.trimmed().isEmpty() && !ctx.document.language.dialect.trimmed().isEmpty()) {
    lang.dialect = ctx.document.language.dialect;
  }
  if (lang.targetTriple.trimmed().isEmpty() &&
      !ctx.document.language.targetTriple.trimmed().isEmpty()) {
    lang.targetTriple = ctx.document.language.targetTriple;
  }
  if (lang.languageId.trimmed().isEmpty()) {
    lang.languageId = ctx.document.language.languageId;
  }
  if (!lang.preprocessed && ctx.document.language.preprocessed) {
    lang.preprocessed = true;
  }
  return lang;
}

[[nodiscard]] bool isPreprocessedAsm(const RefactorContext& ctx, const LanguageContext& lang) {
  return lang.preprocessed || QFileInfo(ctx.document.id.filePath).suffix() == QLatin1String("S");
}

[[nodiscard]] PlanResult patchToPlan(std::expected<ast::PatchSet, RefactorError>&& res) {
  if (!res.has_value()) return std::unexpected(res.error());
  return res->toRefactorPlan();
}

class AsmToggleBlockCommentAction final : public IRefactorAction {
 public:
  AsmToggleBlockCommentAction()
      : m_gasBlock(std::make_shared<BlockCommentAction>(
            QByteArrayLiteral("/*"), QByteArrayLiteral("*/"), false)) {}

  [[nodiscard]] ActionDescriptor descriptor() const override { return m_gasBlock->descriptor(); }

  [[nodiscard]] Availability availability(const RefactorContext& ctx) const override {
    const Availability base = LineCommentAction::validateSelectionContext(ctx);
    if (!base.isAvailable()) return base;
    const AsmDialect dialect =
        AsmRefactorProvider::resolveDialect(effectiveAsmLanguage(ctx), ctx.document.id.filePath);
    const asm_engine::IAsmDialectProfile* profile =
        asm_engine::IAsmDialectProfile::forDialect(dialect);
    if (!profile) {
      return Availability{AvailabilityState::Ambiguous,
                          QStringLiteral("Assembly dialect is ambiguous; block comment unavailable.")};
    }
    if (!profile->supportsBlockComments()) {
      return Availability{AvailabilityState::Unsupported,
                          QStringLiteral("NASM uses ';' line comments only; C block comments are unsupported.")};
    }
    return m_gasBlock->availability(ctx);
  }

  [[nodiscard]] PlanResult plan(const RefactorContext& ctx,
                                const ActionArguments& args,
                                std::stop_token stop = {}) const override {
    const Availability avail = availability(ctx);
    if (!avail.isAvailable()) {
      return std::unexpected(RefactorError{availabilityToErrorCode(avail.state), avail.reason});
    }
    return m_gasBlock->plan(ctx, args, stop);
  }

 private:
  std::shared_ptr<const BlockCommentAction> m_gasBlock;
};

class AsmRenameLabelAction final : public IRefactorAction {
 public:
  [[nodiscard]] ActionDescriptor descriptor() const override {
    return ActionDescriptor{
        .id = kAsmRenameLabelActionId.toString(),
        .title = QStringLiteral("Rename Label / Symbol..."),
        .category = ast::actionKindCategoryName(ast::ActionKind::Rename),
        .requirement = AnalysisRequirement::SyntaxTree,
        .supportsMultiFile = true,
        .inputSpec = ActionInputSpec{ActionInputKind::RenameSymbol,
                                     QStringLiteral("Rename Label / Symbol..."),
                                     QStringLiteral("New symbol name:"), {},
                                     QStringLiteral("refactorRenamePromptDialog"), false, true},
    };
  }

  [[nodiscard]] Availability availability(const RefactorContext& ctx) const override {
    const Availability base = LineCommentAction::validateSelectionContext(ctx);
    if (!base.isAvailable()) return base;
    const LanguageContext lang = effectiveAsmLanguage(ctx);
    const AsmDialect dialect = AsmRefactorProvider::resolveDialect(lang, ctx.document.id.filePath);
    if (!asm_engine::IAsmDialectProfile::forDialect(dialect)) {
      return Availability{AvailabilityState::Ambiguous,
                          QStringLiteral("Assembly dialect is ambiguous; cannot safely rename labels.")};
    }
    const QByteArray bytes = ctx.document.materializeUtf8();
    const asm_engine::AsmProgram prog = asm_engine::parseAsm(
        std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
        dialect, isPreprocessedAsm(ctx, lang));
    for (const asm_engine::AsmSymbolOccurrence& occ : prog.occurrences) {
      std::uint64_t hitEnd = occ.span.end;
      if (occ.role == asm_engine::AsmSymbolRole::LabelDef &&
          hitEnd < static_cast<std::uint64_t>(bytes.size()) &&
          bytes[static_cast<qsizetype>(hitEnd)] == ':') {
        hitEnd += 1;
      }
      const bool hit = ctx.selection.isEmpty()
                           ? (ctx.selection.begin.value >= occ.span.start &&
                              ctx.selection.begin.value <= hitEnd)
                           : (ctx.selection.begin.value >= occ.span.start &&
                              ctx.selection.end.value <= hitEnd);
      if (hit) return Availability{AvailabilityState::Available, {}};
    }
    return Availability{AvailabilityState::InvalidSelection,
                        QStringLiteral("Place cursor on an assembly label or symbol.")};
  }

  [[nodiscard]] PlanResult plan(const RefactorContext& ctx,
                                const ActionArguments& args,
                                std::stop_token stop = {}) const override {
    if (stop.stop_requested()) {
      return std::unexpected(RefactorError{RefactorErrorCode::Cancelled, QStringLiteral("Rename cancelled.")});
    }
    const auto* rArgs = std::get_if<RenameArgs>(&args);
    if (!rArgs) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidArguments, QStringLiteral("Rename Label requires RenameArgs.")});
    }
    const Availability avail = availability(ctx);
    if (!avail.isAvailable()) {
      return std::unexpected(RefactorError{availabilityToErrorCode(avail.state), avail.reason});
    }
    const LanguageContext lang = effectiveAsmLanguage(ctx);
    const AsmDialect dialect = AsmRefactorProvider::resolveDialect(lang, ctx.document.id.filePath);
    const QByteArray bytes = ctx.document.materializeUtf8();
    const QByteArray newBytes = rArgs->newName.trimmed().toUtf8();
    return patchToPlan(asm_engine::planAsmRenameSymbolOrLabel(
        std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
        ctx.document.id, ctx.document.revision, dialect, isPreprocessedAsm(ctx, lang),
        ast::SyntaxSpan::fromByteRange(ctx.selection),
        std::string_view(newBytes.constData(), static_cast<std::size_t>(newBytes.size()))));
  }
};

class AsmExtractEquateAction final : public IRefactorAction {
 public:
  [[nodiscard]] ActionDescriptor descriptor() const override {
    return ActionDescriptor{
        .id = kAsmExtractEquateActionId.toString(),
        .title = QStringLiteral("Extract Constant / Equate..."),
        .category = ast::actionKindCategoryName(ast::ActionKind::Extract),
        .requirement = AnalysisRequirement::SyntaxTree,
        .supportsMultiFile = false,
        .inputSpec = ActionInputSpec{ActionInputKind::ExtractVariable,
                                     QStringLiteral("Extract Constant / Equate..."),
                                     QStringLiteral("New constant / variable name:"),
                                     QStringLiteral("CONST_VAL"),
                                     QStringLiteral("refactorExtractVarPromptDialog")},
    };
  }

  [[nodiscard]] Availability availability(const RefactorContext& ctx) const override {
    const Availability base = LineCommentAction::validateSelectionContext(ctx);
    if (!base.isAvailable()) return base;
    const AsmDialect dialect =
        AsmRefactorProvider::resolveDialect(effectiveAsmLanguage(ctx), ctx.document.id.filePath);
    if (!asm_engine::IAsmDialectProfile::forDialect(dialect)) {
      return Availability{AvailabilityState::Ambiguous,
                          QStringLiteral("Assembly dialect is ambiguous; cannot extract equate.")};
    }
    if (ctx.selection.isEmpty()) {
      return Availability{AvailabilityState::InvalidSelection,
                          QStringLiteral("Select a constant value on a single line to extract.")};
    }
    const QByteArray bytes = ctx.document.materializeUtf8();
    const QByteArray sel = bytes.mid(static_cast<qsizetype>(ctx.selection.begin.value),
                                     static_cast<qsizetype>(ctx.selection.length()));
    if (sel.trimmed().isEmpty() || sel.contains('\n') || sel.contains('\r')) {
      return Availability{AvailabilityState::InvalidSelection,
                          QStringLiteral("Equate selection must be a non-empty single-line constant.")};
    }
    return Availability{AvailabilityState::Available, {}};
  }

  [[nodiscard]] PlanResult plan(const RefactorContext& ctx,
                                const ActionArguments& args,
                                std::stop_token stop = {}) const override {
    if (stop.stop_requested()) {
      return std::unexpected(RefactorError{RefactorErrorCode::Cancelled, QStringLiteral("Extract cancelled.")});
    }
    QString constName = QStringLiteral("CONST_VAL");
    if (const auto* vArgs = std::get_if<ExtractVariableArgs>(&args)) {
      constName = vArgs->variableName.trimmed();
    } else if (!std::holds_alternative<NoArgs>(args)) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidArguments,
          QStringLiteral("Extract Equate expects ExtractVariableArgs or NoArgs.")});
    }
    const Availability avail = availability(ctx);
    if (!avail.isAvailable()) {
      return std::unexpected(RefactorError{availabilityToErrorCode(avail.state), avail.reason});
    }
    const LanguageContext lang = effectiveAsmLanguage(ctx);
    const AsmDialect dialect = AsmRefactorProvider::resolveDialect(lang, ctx.document.id.filePath);
    const QByteArray bytes = ctx.document.materializeUtf8();
    const QByteArray nameBytes = constName.toUtf8();
    return patchToPlan(asm_engine::planAsmExtractEquate(
        std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
        ctx.document.id, ctx.document.revision, dialect, isPreprocessedAsm(ctx, lang),
        ast::SyntaxSpan::fromByteRange(ctx.selection),
        std::string_view(nameBytes.constData(), static_cast<std::size_t>(nameBytes.size()))));
  }
};

}  // namespace

std::shared_ptr<const IRefactorAction> createAsmBlockCommentAction() {
  return std::make_shared<AsmToggleBlockCommentAction>();
}

std::shared_ptr<const IRefactorAction> createAsmRenameLabelAction() {
  return std::make_shared<AsmRenameLabelAction>();
}

std::shared_ptr<const IRefactorAction> createAsmExtractEquateAction() {
  return std::make_shared<AsmExtractEquateAction>();
}

}  // namespace gridlock::core::refactor
