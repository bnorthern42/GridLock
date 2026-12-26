/**
 * @file BlockCommentAction.cpp
 * @brief Implementation of BlockCommentAction byte-offset block-comment wrapping and unwrapping.
 */

#include "BlockCommentAction.hpp"
#include "LineCommentAction.hpp"

#include <cstdint>
#include <utility>

namespace gridlock::core::refactor {

namespace {

bool isAsciiWs(char c) noexcept {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

bool isSingleOuterBlockComment(QByteArrayView trimmed,
                               QByteArrayView openTok,
                               QByteArrayView closeTok,
                               bool supportsNesting) noexcept {
  if (trimmed.size() < openTok.size() + closeTok.size()) return false;
  if (!trimmed.startsWith(openTok) || !trimmed.endsWith(closeTok)) return false;

  // Verify the opening delimiter matches the final closing delimiter rather than two adjacent comments.
  int depth = 1;
  qsizetype i = openTok.size();
  const qsizetype lastCloseStart = trimmed.size() - closeTok.size();
  while (i < lastCloseStart) {
    if (supportsNesting && i + openTok.size() <= lastCloseStart &&
        trimmed.sliced(i, openTok.size()) == openTok) {
      ++depth;
      i += openTok.size();
      continue;
    }
    if (i + closeTok.size() <= lastCloseStart &&
        trimmed.sliced(i, closeTok.size()) == closeTok) {
      --depth;
      if (depth == 0) return false;
      i += closeTok.size();
      continue;
    }
    ++i;
  }
  return depth == 1;
}

}  // namespace

BlockCommentAction::BlockCommentAction(QByteArray openToken,
                                       QByteArray closeToken,
                                       bool supportsNesting,
                                       QString title)
    : m_openToken(std::move(openToken)),
      m_closeToken(std::move(closeToken)),
      m_supportsNesting(supportsNesting),
      m_title(std::move(title)) {}

ActionDescriptor BlockCommentAction::descriptor() const {
  return ActionDescriptor{
      .id = kActionId.toString(),
      .title = m_title,
      .category = QStringLiteral("Source"),
      .requirement = AnalysisRequirement::Text,
      .supportsMultiFile = false,
  };
}

Availability BlockCommentAction::availability(const RefactorContext& ctx) const {
  const Availability base = LineCommentAction::validateSelectionContext(ctx);
  if (!base.isAvailable()) return base;
  if (m_openToken.isEmpty() || m_closeToken.isEmpty()) {
    return Availability{AvailabilityState::Unsupported,
                        QStringLiteral("Block comments are not supported for this language.")};
  }
  if (ctx.selection.isEmpty()) {
    return Availability{AvailabilityState::InvalidSelection,
                        QStringLiteral("Select code to toggle a block comment.")};
  }
  return Availability{AvailabilityState::Available, {}};
}

PlanResult BlockCommentAction::plan(const RefactorContext& ctx,
                                    const ActionArguments& args,
                                    std::stop_token stop) const {
  if (stop.stop_requested()) {
    return std::unexpected(
        RefactorError{RefactorErrorCode::Cancelled, QStringLiteral("Block comment toggle was cancelled.")});
  }
  if (!std::holds_alternative<NoArgs>(args) && !std::holds_alternative<ToggleCommentArgs>(args)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidArguments,
        QStringLiteral("Toggle block comment expects NoArgs or ToggleCommentArgs.")});
  }

  const Availability avail = availability(ctx);
  if (!avail.isAvailable()) {
    const RefactorErrorCode code =
        (avail.state == AvailabilityState::InvalidSelection) ? RefactorErrorCode::InvalidSelection
                                                             : RefactorErrorCode::Unsupported;
    return std::unexpected(RefactorError{code, avail.reason});
  }

  const QByteArray bytes = ctx.document.materializeUtf8();
  const auto selStart = ctx.selection.begin.value;
  const auto selEnd = ctx.selection.end.value;

  std::uint64_t ts = selStart;
  std::uint64_t te = selEnd;
  while (ts < te && isAsciiWs(bytes.at(static_cast<qsizetype>(ts)))) ++ts;
  while (te > ts && isAsciiWs(bytes.at(static_cast<qsizetype>(te - 1)))) --te;
  if (ts >= te) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Selection contains only whitespace.")});
  }

  const QByteArrayView trimmedView(bytes.constData() + ts, static_cast<qsizetype>(te - ts));
  std::vector<TextEdit> edits;

  if (isSingleOuterBlockComment(trimmedView, m_openToken, m_closeToken, m_supportsNesting)) {
    std::uint64_t openRemoveEnd = ts + static_cast<std::uint64_t>(m_openToken.size());
    if (openRemoveEnd < te && bytes.at(static_cast<qsizetype>(openRemoveEnd)) == ' ') {
      ++openRemoveEnd;
    }
    std::uint64_t closeRemoveStart = te - static_cast<std::uint64_t>(m_closeToken.size());
    if (closeRemoveStart > openRemoveEnd && bytes.at(static_cast<qsizetype>(closeRemoveStart - 1)) == ' ') {
      --closeRemoveStart;
    }
    edits.push_back(TextEdit{ByteRange{ByteOffset{ts}, ByteOffset{openRemoveEnd}}, {}});
    edits.push_back(TextEdit{ByteRange{ByteOffset{closeRemoveStart}, ByteOffset{te}}, {}});
  } else {
    if (!m_supportsNesting && trimmedView.contains(m_closeToken)) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::SemanticConflict,
          QStringLiteral("Selection already contains '%1' and this language does not support nested block comments.")
              .arg(QString::fromUtf8(m_closeToken))});
    }
    QByteArray openIns = m_openToken;
    openIns.append(' ');
    QByteArray closeIns = QByteArrayLiteral(" ");
    closeIns.append(m_closeToken);
    edits.push_back(TextEdit{ByteRange{ByteOffset{ts}, ByteOffset{ts}}, std::move(openIns)});
    edits.push_back(TextEdit{ByteRange{ByteOffset{te}, ByteOffset{te}}, std::move(closeIns)});
  }

  RefactorPlan plan;
  plan.title = m_title;
  plan.description = QStringLiteral("Toggle '%1 ... %2' block comment.")
                         .arg(QString::fromUtf8(m_openToken), QString::fromUtf8(m_closeToken));
  plan.requiresPreview = false;
  plan.documents.push_back(DocumentEdit{
      .document = ctx.document.id,
      .expectedRevision = ctx.document.revision,
      .edits = std::move(edits),
  });
  return plan;
}

}  // namespace gridlock::core::refactor
