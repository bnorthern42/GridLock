/**
 * @file ScopedRefactorAction.cpp
 * @brief Implementation of `ScopedRefactorAction` shared across language refactoring providers.
 */

#include "ScopedRefactorAction.hpp"
#include "LineCommentAction.hpp"

#include <QByteArray>

#include <utility>

namespace gridlock::core::refactor {

ScopedRefactorAction::ScopedRefactorAction(ActionDescriptor desc,
                                           QString requiredLanguageId,
                                           AvailFn availFn,
                                           PlanFn planFn,
                                           TitleFn titleFn)
    : m_desc(std::move(desc)),
      m_requiredLanguageId(requiredLanguageId.trimmed().toLower()),
      m_availFn(std::move(availFn)),
      m_planFn(std::move(planFn)),
      m_titleFn(std::move(titleFn)) {}

ActionDescriptor ScopedRefactorAction::descriptor() const { return m_desc; }

QString ScopedRefactorAction::displayTitle(const RefactorContext& ctx) const {
  return m_titleFn ? m_titleFn(ctx) : m_desc.title;
}

Availability ScopedRefactorAction::availability(const RefactorContext& ctx) const {
  if (ctx.readOnly) {
    return Availability{AvailabilityState::ReadOnly, QStringLiteral("Document is read-only.")};
  }
  const Availability base = LineCommentAction::validateSelectionContext(ctx);
  if (!base.isAvailable()) return base;

  if (!m_requiredLanguageId.isEmpty()) {
    const QString effectiveLang = !ctx.language.languageId.trimmed().isEmpty()
                                      ? ctx.language.languageId.trimmed().toLower()
                                      : ctx.document.language.languageId.trimmed().toLower();
    if (effectiveLang != m_requiredLanguageId) {
      return Availability{
          AvailabilityState::Unsupported,
          QStringLiteral("Action applies to '%1' documents.").arg(m_requiredLanguageId)};
    }
  }
  return m_availFn ? m_availFn(ctx) : Availability{AvailabilityState::Available, {}};
}

PlanResult ScopedRefactorAction::plan(const RefactorContext& ctx,
                                      const ActionArguments& args,
                                      std::stop_token stop) const {
  if (stop.stop_requested()) {
    return std::unexpected(
        RefactorError{RefactorErrorCode::Cancelled, QStringLiteral("Cancelled.")});
  }
  const Availability av = availability(ctx);
  if (!av.isAvailable()) {
    return std::unexpected(RefactorError{availabilityToErrorCode(av.state), av.reason});
  }
  if (!m_planFn) {
    return std::unexpected(
        RefactorError{RefactorErrorCode::InternalError, QStringLiteral("Action planner is unset.")});
  }
  const QByteArray bytes = ctx.document.materializeUtf8();
  const std::string_view src(bytes.constData(), static_cast<std::size_t>(bytes.size()));
  return m_planFn(src, ctx, args, stop);
}

Availability ScopedRefactorAction::requireNonEmptySelection(const RefactorContext& ctx,
                                                            const QString& reason) {
  if (ctx.selection.isEmpty()) {
    return Availability{AvailabilityState::InvalidSelection, reason};
  }
  return Availability{AvailabilityState::Available, {}};
}

PlanResult ScopedRefactorAction::patchToPlanResult(
    std::expected<ast::PatchSet, RefactorError>&& result) {
  if (!result.has_value()) return std::unexpected(std::move(result.error()));
  return result->toRefactorPlan();
}

}  // namespace gridlock::core::refactor
