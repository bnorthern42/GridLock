/**
 * @file RefactorService.cpp
 * @brief Implementation of RefactorService discovery, availability enforcement, cancellation,
 *        and preflight plan validation.
 */

#include "RefactorService.hpp"

#include <QString>

#include <utility>

namespace gridlock::core::refactor {

namespace {

RefactorErrorCode mapAvailabilityError(AvailabilityState state) noexcept {
  switch (state) {
    case AvailabilityState::InvalidSelection:
      return RefactorErrorCode::InvalidSelection;
    case AvailabilityState::MissingBackend:
    case AvailabilityState::Indexing:
      return RefactorErrorCode::BackendUnavailable;
    case AvailabilityState::Unsafe:
    case AvailabilityState::Ambiguous:
      return RefactorErrorCode::SemanticConflict;
    case AvailabilityState::ReadOnly:
    case AvailabilityState::Unsupported:
    case AvailabilityState::Available:
      return RefactorErrorCode::Unsupported;
  }
  return RefactorErrorCode::Unsupported;
}

Availability evaluateWithReadOnlyGuard(const IRefactorAction& action, const RefactorContext& ctx) {
  if (ctx.readOnly) {
    return Availability{AvailabilityState::ReadOnly,
                        QStringLiteral("Document is read-only; refactoring is unavailable.")};
  }
  return action.availability(ctx);
}

}  // namespace

const IRefactorAction* RefactorService::findAction(const RefactorContext& ctx,
                                                   QStringView actionId) const {
  if (!m_registry || actionId.trimmed().isEmpty()) return nullptr;
  const ILanguageRefactorProvider* provider =
      m_registry->providerForContext(ctx.language, ctx.document.id.filePath);
  if (!provider) return nullptr;
  const QString targetId = actionId.trimmed().toString();
  for (const auto& action : provider->actions()) {
    if (action && action->descriptor().id == targetId) {
      return action.get();
    }
  }
  return nullptr;
}

std::vector<ActionStatus> RefactorService::listActions(const RefactorContext& ctx) const {
  std::vector<ActionStatus> out;
  if (!m_registry) return out;
  const ILanguageRefactorProvider* provider =
      m_registry->providerForContext(ctx.language, ctx.document.id.filePath);
  if (!provider) return out;

  const auto actions = provider->actions();
  out.reserve(actions.size());
  for (const auto& action : actions) {
    if (!action) continue;
    out.push_back(ActionStatus{action->descriptor(), evaluateWithReadOnlyGuard(*action, ctx)});
  }
  return out;
}

Availability RefactorService::checkAvailability(const RefactorContext& ctx,
                                                QStringView actionId) const {
  if (!m_registry) {
    return Availability{AvailabilityState::Unsupported,
                        QStringLiteral("RefactorRegistry is unavailable.")};
  }
  const ILanguageRefactorProvider* provider =
      m_registry->providerForContext(ctx.language, ctx.document.id.filePath);
  if (!provider) {
    return Availability{
        AvailabilityState::Unsupported,
        QStringLiteral("No refactoring provider registered for language '%1'.")
            .arg(ctx.language.languageId)};
  }
  const IRefactorAction* action = findAction(ctx, actionId);
  if (!action) {
    return Availability{
        AvailabilityState::Unsupported,
        QStringLiteral("Action '%1' is not supported for language '%2'.")
            .arg(actionId.toString(), provider->languageId())};
  }
  return evaluateWithReadOnlyGuard(*action, ctx);
}

PlanResult RefactorService::planAction(
    const RefactorContext& ctx,
    QStringView actionId,
    const ActionArguments& args,
    std::stop_token stop,
    const RefactorValidator::SnapshotLookup& extraSnapshots) const {
  if (stop.stop_requested()) {
    return std::unexpected(
        RefactorError{RefactorErrorCode::Cancelled, QStringLiteral("Refactoring was cancelled.")});
  }

  const IRefactorAction* action = findAction(ctx, actionId);
  if (!action) {
    const Availability avail = checkAvailability(ctx, actionId);
    return std::unexpected(RefactorError{mapAvailabilityError(avail.state), avail.reason});
  }

  const Availability avail = evaluateWithReadOnlyGuard(*action, ctx);
  if (!avail.isAvailable()) {
    const QString reason =
        avail.reason.isEmpty() ? QStringLiteral("Refactoring action is currently unavailable.")
                               : avail.reason;
    return std::unexpected(RefactorError{mapAvailabilityError(avail.state), reason});
  }

  PlanResult planned = action->plan(ctx, args, stop);
  if (stop.stop_requested()) {
    return std::unexpected(
        RefactorError{RefactorErrorCode::Cancelled, QStringLiteral("Refactoring was cancelled.")});
  }
  if (!planned.has_value()) {
    return planned;
  }

  const auto lookup = [&ctx, &extraSnapshots](
                          const DocumentId& docId) -> std::optional<DocumentSnapshot> {
    if (ctx.document.id.isValid() && docId == ctx.document.id) {
      return ctx.document;
    }
    if (extraSnapshots) {
      return extraSnapshots(docId);
    }
    return std::nullopt;
  };

  auto valid = RefactorValidator::validatePlan(*planned, lookup);
  if (!valid.has_value()) {
    return std::unexpected(std::move(valid.error()));
  }

  return planned;
}

}  // namespace gridlock::core::refactor
