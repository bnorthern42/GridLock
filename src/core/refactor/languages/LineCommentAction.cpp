/**
 * @file LineCommentAction.cpp
 * @brief Implementation of LineCommentAction byte-offset line-range comment toggling.
 */

#include "LineCommentAction.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace gridlock::core::refactor {

namespace {

struct LineSpan {
  std::uint64_t lineStart = 0;
  std::uint64_t contentEnd = 0;
  std::uint64_t firstNonWs = 0;
  bool isBlank = true;
};

bool isAsciiIndent(char ch) noexcept { return ch == ' ' || ch == '\t'; }

std::uint64_t findLineStart(const QByteArray& bytes, std::uint64_t offset) noexcept {
  std::uint64_t pos = offset;
  while (pos > 0 && bytes.at(static_cast<qsizetype>(pos - 1)) != '\n') {
    --pos;
  }
  return pos;
}

std::uint64_t findLineContentEnd(const QByteArray& bytes, std::uint64_t lineStart) noexcept {
  const auto total = static_cast<std::uint64_t>(bytes.size());
  std::uint64_t pos = lineStart;
  while (pos < total && bytes.at(static_cast<qsizetype>(pos)) != '\n') {
    ++pos;
  }
  if (pos > lineStart && bytes.at(static_cast<qsizetype>(pos - 1)) == '\r') {
    --pos;
  }
  return pos;
}

std::vector<LineSpan> collectSelectedLines(const QByteArray& bytes, const ByteRange& selection) {
  std::vector<LineSpan> lines;
  const auto total = static_cast<std::uint64_t>(bytes.size());

  const std::uint64_t firstStart = findLineStart(bytes, selection.begin.value);
  std::uint64_t lastAnchor = selection.begin.value;
  if (!selection.isEmpty()) {
    lastAnchor = selection.end.value - 1;
    // If selection ends immediately after a newline, stop at that preceding line.
    if (bytes.at(static_cast<qsizetype>(lastAnchor)) == '\n' && lastAnchor > selection.begin.value) {
      --lastAnchor;
    }
  }
  const std::uint64_t lastStart = findLineStart(bytes, lastAnchor);

  std::uint64_t cursor = firstStart;
  while (true) {
    const std::uint64_t contentEnd = findLineContentEnd(bytes, cursor);
    std::uint64_t firstNonWs = cursor;
    while (firstNonWs < contentEnd && isAsciiIndent(bytes.at(static_cast<qsizetype>(firstNonWs)))) {
      ++firstNonWs;
    }
    const bool isBlank = (firstNonWs == contentEnd);
    lines.push_back(LineSpan{cursor, contentEnd, firstNonWs, isBlank});

    if (cursor >= lastStart) {
      break;
    }
    std::uint64_t nextLine = contentEnd;
    if (nextLine < total && bytes.at(static_cast<qsizetype>(nextLine)) == '\r') {
      ++nextLine;
    }
    if (nextLine < total && bytes.at(static_cast<qsizetype>(nextLine)) == '\n') {
      ++nextLine;
    } else {
      break;
    }
    cursor = nextLine;
  }
  return lines;
}

bool startsWithAt(const QByteArray& bytes,
                  std::uint64_t offset,
                  std::uint64_t contentEnd,
                  const QByteArray& prefix) noexcept {
  const auto prefixLen = static_cast<std::uint64_t>(prefix.size());
  if (prefixLen == 0 || offset + prefixLen > contentEnd) {
    return false;
  }
  for (std::uint64_t i = 0; i < prefixLen; ++i) {
    if (bytes.at(static_cast<qsizetype>(offset + i)) != prefix.at(static_cast<qsizetype>(i))) {
      return false;
    }
  }
  return true;
}

bool isAcceptedCommentArgs(const ActionArguments& args) noexcept {
  return std::holds_alternative<NoArgs>(args) || std::holds_alternative<ToggleCommentArgs>(args);
}

}  // namespace

LineCommentAction::LineCommentAction(QByteArray commentPrefix,
                                     bool insertSpaceAfterPrefix,
                                     QString title)
    : m_commentPrefix(std::move(commentPrefix)),
      m_insertSpaceAfterPrefix(insertSpaceAfterPrefix),
      m_title(std::move(title)) {}

ActionDescriptor LineCommentAction::descriptor() const {
  return ActionDescriptor{
      .id = kActionId.toString(),
      .title = m_title,
      .category = QStringLiteral("Source"),
      .requirement = AnalysisRequirement::Text,
      .supportsMultiFile = false,
      .inputSpec = {},
      .menuObjectName = {},
      .accessibleName = m_title,
      .defaultShortcut = QStringLiteral("Ctrl+/"),
  };
}

Availability LineCommentAction::validateSelectionContext(const RefactorContext& ctx) {
  if (ctx.readOnly) {
    return Availability{AvailabilityState::ReadOnly,
                        QStringLiteral("Document is read-only; comments cannot be modified.")};
  }
  const std::uint64_t totalBytes = ctx.document.byteSize();
  if (!ctx.selection.isOrdered() || ctx.selection.end.value > totalBytes) {
    return Availability{AvailabilityState::InvalidSelection,
                        QStringLiteral("Selection range is out of document bounds.")};
  }
  if (!ctx.document.isCharBoundary(ctx.selection.begin.value) ||
      !ctx.document.isCharBoundary(ctx.selection.end.value)) {
    return Availability{AvailabilityState::InvalidSelection,
                        QStringLiteral("Selection does not lie on valid UTF-8 code-point boundaries.")};
  }
  return Availability{AvailabilityState::Available, {}};
}

Availability LineCommentAction::availability(const RefactorContext& ctx) const {
  const Availability base = validateSelectionContext(ctx);
  if (!base.isAvailable()) {
    return base;
  }
  if (m_commentPrefix.isEmpty()) {
    return Availability{AvailabilityState::Unsupported,
                        QStringLiteral("Comment prefix is not configured for this language.")};
  }
  return Availability{AvailabilityState::Available, {}};
}

PlanResult LineCommentAction::plan(const RefactorContext& ctx,
                                   const ActionArguments& args,
                                   std::stop_token stop) const {
  if (stop.stop_requested()) {
    return std::unexpected(
        RefactorError{RefactorErrorCode::Cancelled, QStringLiteral("Comment toggle was cancelled.")});
  }
  if (!isAcceptedCommentArgs(args)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidArguments,
        QStringLiteral("Toggle line comment expects NoArgs or ToggleCommentArgs.")});
  }

  const Availability avail = availability(ctx);
  if (!avail.isAvailable()) {
    const RefactorErrorCode code =
        (avail.state == AvailabilityState::InvalidSelection) ? RefactorErrorCode::InvalidSelection
                                                             : RefactorErrorCode::Unsupported;
    return std::unexpected(RefactorError{code, avail.reason});
  }

  const QByteArray bytes = ctx.document.materializeUtf8();
  const std::vector<LineSpan> lines = collectSelectedLines(bytes, ctx.selection);
  if (lines.empty()) {
    return std::unexpected(RefactorError{RefactorErrorCode::InvalidSelection,
                                         QStringLiteral("No lines covered by selection.")});
  }

  bool anyNonBlank = false;
  bool allNonBlankCommented = true;
  std::uint64_t minIndent = std::numeric_limits<std::uint64_t>::max();

  for (const LineSpan& line : lines) {
    if (line.isBlank) continue;
    anyNonBlank = true;
    minIndent = std::min(minIndent, line.firstNonWs - line.lineStart);
    if (!startsWithAt(bytes, line.firstNonWs, line.contentEnd, m_commentPrefix)) {
      allNonBlankCommented = false;
    }
  }

  std::vector<TextEdit> edits;
  edits.reserve(lines.size());

  const auto prefixLen = static_cast<std::uint64_t>(m_commentPrefix.size());
  QByteArray insertText = m_commentPrefix;
  if (m_insertSpaceAfterPrefix) {
    insertText.append(' ');
  }

  if (anyNonBlank && allNonBlankCommented) {
    for (const LineSpan& line : lines) {
      if (stop.stop_requested()) {
        return std::unexpected(RefactorError{RefactorErrorCode::Cancelled,
                                             QStringLiteral("Comment toggle was cancelled.")});
      }
      if (line.isBlank) continue;
      std::uint64_t removeEnd = line.firstNonWs + prefixLen;
      if (m_insertSpaceAfterPrefix && removeEnd < line.contentEnd &&
          bytes.at(static_cast<qsizetype>(removeEnd)) == ' ') {
        ++removeEnd;
      }
      edits.push_back(TextEdit{
          .range = ByteRange{ByteOffset{line.firstNonWs}, ByteOffset{removeEnd}},
          .replacementUtf8 = {},
      });
    }
  } else if (anyNonBlank) {
    for (const LineSpan& line : lines) {
      if (stop.stop_requested()) {
        return std::unexpected(RefactorError{RefactorErrorCode::Cancelled,
                                             QStringLiteral("Comment toggle was cancelled.")});
      }
      if (line.isBlank) continue;
      const std::uint64_t insertPos = line.lineStart + minIndent;
      edits.push_back(TextEdit{
          .range = ByteRange{ByteOffset{insertPos}, ByteOffset{insertPos}},
          .replacementUtf8 = insertText,
      });
    }
  } else {
    // Every selected line is blank: insert the prefix at line start so toggling on an empty line works.
    for (const LineSpan& line : lines) {
      if (stop.stop_requested()) {
        return std::unexpected(RefactorError{RefactorErrorCode::Cancelled,
                                             QStringLiteral("Comment toggle was cancelled.")});
      }
      edits.push_back(TextEdit{
          .range = ByteRange{ByteOffset{line.lineStart}, ByteOffset{line.lineStart}},
          .replacementUtf8 = m_commentPrefix,
      });
    }
  }

  RefactorPlan plan;
  plan.title = m_title;
  plan.description = QStringLiteral("Toggle '%1' line comments across %2 line(s).")
                         .arg(QString::fromUtf8(m_commentPrefix))
                         .arg(edits.size());
  plan.requiresPreview = false;
  plan.documents.push_back(DocumentEdit{
      .document = ctx.document.id,
      .expectedRevision = ctx.document.revision,
      .edits = std::move(edits),
  });
  return plan;
}

}  // namespace gridlock::core::refactor
