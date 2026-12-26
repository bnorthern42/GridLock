/**
 * @file RefactorValidator.cpp
 * @brief Implementation of RefactorValidator preflight checks and deterministic UTF-8 edit application.
 */

#include "RefactorValidator.hpp"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <utility>

namespace gridlock::core::refactor {

namespace {

struct IndexedEdit {
  std::size_t originalIndex = 0;
  const TextEdit* edit = nullptr;
};

RefactorError makeError(RefactorErrorCode code, QString msg) {
  return RefactorError{code, std::move(msg)};
}

}  // namespace

bool RefactorValidator::isValidUtf8Boundary(QByteArrayView utf8Bytes,
                                            std::uint64_t offset) noexcept {
  const auto len = static_cast<std::uint64_t>(utf8Bytes.size());
  if (offset == 0 || offset == len) return true;
  if (offset > len) return false;
  const auto byte = static_cast<unsigned char>(utf8Bytes.at(static_cast<qsizetype>(offset)));
  return (byte & 0xC0u) != 0x80u;
}

std::expected<std::vector<TextEdit>, RefactorError> RefactorValidator::validateDocumentEdit(
    const DocumentEdit& docEdit,
    const DocumentSnapshot& snapshot) {
  if (!docEdit.document.isValid()) {
    return std::unexpected(
        makeError(RefactorErrorCode::InvalidEdits, QStringLiteral("DocumentEdit has invalid DocumentId.")));
  }
  if (!snapshot.id.isValid() || !(docEdit.document == snapshot.id)) {
    return std::unexpected(makeError(
        RefactorErrorCode::InvalidEdits,
        QStringLiteral("DocumentEdit target '%1' does not match snapshot '%2'.")
            .arg(docEdit.document.filePath, snapshot.id.filePath)));
  }
  if (!docEdit.expectedRevision.matches(snapshot.revision)) {
    return std::unexpected(makeError(
        RefactorErrorCode::StaleSnapshot,
        QStringLiteral("Snapshot revision mismatch for '%1'.").arg(docEdit.document.filePath)));
  }

  const std::uint64_t docSize = snapshot.byteSize();
  std::vector<IndexedEdit> indexed;
  indexed.reserve(docEdit.edits.size());

  for (std::size_t i = 0; i < docEdit.edits.size(); ++i) {
    const TextEdit& e = docEdit.edits[i];
    if (!e.range.isOrdered()) {
      return std::unexpected(makeError(
          RefactorErrorCode::InvalidEdits,
          QStringLiteral("Edit %1 has inverted byte range [%2, %3).")
              .arg(i)
              .arg(e.range.begin.value)
              .arg(e.range.end.value)));
    }
    if (e.range.end.value > docSize) {
      return std::unexpected(makeError(
          RefactorErrorCode::InvalidEdits,
          QStringLiteral("Edit %1 end offset %2 exceeds document byte length %3.")
              .arg(i)
              .arg(e.range.end.value)
              .arg(docSize)));
    }
    if (!snapshot.isCharBoundary(e.range.begin.value)) {
      return std::unexpected(makeError(
          RefactorErrorCode::InvalidEdits,
          QStringLiteral("Edit %1 begin offset %2 splits a multi-byte UTF-8 code point.")
              .arg(i)
              .arg(e.range.begin.value)));
    }
    if (!snapshot.isCharBoundary(e.range.end.value)) {
      return std::unexpected(makeError(
          RefactorErrorCode::InvalidEdits,
          QStringLiteral("Edit %1 end offset %2 splits a multi-byte UTF-8 code point.")
              .arg(i)
              .arg(e.range.end.value)));
    }
    indexed.push_back(IndexedEdit{i, &e});
  }

  std::sort(indexed.begin(), indexed.end(), [](const IndexedEdit& a, const IndexedEdit& b) {
    if (a.edit->range.begin.value != b.edit->range.begin.value) {
      return a.edit->range.begin.value < b.edit->range.begin.value;
    }
    if (a.edit->range.end.value != b.edit->range.end.value) {
      return a.edit->range.end.value < b.edit->range.end.value;
    }
    return a.originalIndex < b.originalIndex;
  });

  for (std::size_t i = 1; i < indexed.size(); ++i) {
    const ByteRange& prev = indexed[i - 1].edit->range;
    const ByteRange& cur = indexed[i].edit->range;
    if (cur.begin.value < prev.end.value) {
      return std::unexpected(makeError(
          RefactorErrorCode::InvalidEdits,
          QStringLiteral("Overlapping edit ranges [%1, %2) and [%3, %4).")
              .arg(prev.begin.value)
              .arg(prev.end.value)
              .arg(cur.begin.value)
              .arg(cur.end.value)));
    }
  }

  std::vector<TextEdit> sortedEdits;
  sortedEdits.reserve(indexed.size());
  for (const IndexedEdit& item : indexed) {
    sortedEdits.push_back(*item.edit);
  }
  return sortedEdits;
}

std::expected<void, RefactorError> RefactorValidator::validatePlan(
    const RefactorPlan& plan,
    const SnapshotLookup& lookup) {
  for (const FileOperation& op : plan.fileOperations) {
    if (op.path.trimmed().isEmpty()) {
      return std::unexpected(makeError(
          RefactorErrorCode::InvalidEdits,
          QStringLiteral("RefactorPlan file operation requires a non-empty target path.")));
    }
    if (op.kind == FileOperationKind::Rename && op.newPath.trimmed().isEmpty()) {
      return std::unexpected(makeError(
          RefactorErrorCode::InvalidEdits,
          QStringLiteral("RefactorPlan Rename operation requires a non-empty destination path.")));
    }
  }

  if (plan.documents.empty()) {
    return {};
  }
  if (!lookup) {
    return std::unexpected(makeError(
        RefactorErrorCode::InternalError, QStringLiteral("Snapshot lookup callback is empty.")));
  }

  std::vector<DocumentId> seenDocs;
  seenDocs.reserve(plan.documents.size());

  for (const DocumentEdit& docEdit : plan.documents) {
    if (!docEdit.document.isValid()) {
      return std::unexpected(makeError(
          RefactorErrorCode::InvalidEdits, QStringLiteral("RefactorPlan contains an invalid DocumentId.")));
    }
    for (const DocumentId& prev : seenDocs) {
      if (prev == docEdit.document) {
        return std::unexpected(makeError(
            RefactorErrorCode::InvalidEdits,
            QStringLiteral("RefactorPlan contains duplicate DocumentEdit entries for '%1'.")
                .arg(docEdit.document.filePath)));
      }
    }
    seenDocs.push_back(docEdit.document);

    const std::optional<DocumentSnapshot> snap = lookup(docEdit.document);
    if (!snap.has_value()) {
      return std::unexpected(makeError(
          RefactorErrorCode::StaleSnapshot,
          QStringLiteral("Current snapshot unavailable for '%1'.").arg(docEdit.document.filePath)));
    }

    auto validated = validateDocumentEdit(docEdit, *snap);
    if (!validated.has_value()) {
      return std::unexpected(std::move(validated.error()));
    }
  }
  return {};
}

std::expected<void, RefactorError> RefactorValidator::validatePlan(
    const RefactorPlan& plan,
    const std::vector<DocumentSnapshot>& snapshots) {
  return validatePlan(plan, [&snapshots](const DocumentId& id) -> std::optional<DocumentSnapshot> {
    for (const DocumentSnapshot& snap : snapshots) {
      if (snap.id == id) return snap;
    }
    return std::nullopt;
  });
}

std::expected<QByteArray, RefactorError> RefactorValidator::applyDocumentEdit(
    const DocumentEdit& docEdit,
    const DocumentSnapshot& snapshot) {
  auto sortedRes = validateDocumentEdit(docEdit, snapshot);
  if (!sortedRes.has_value()) {
    return std::unexpected(std::move(sortedRes.error()));
  }

  const QByteArray original = snapshot.materializeUtf8();
  const auto& sorted = *sortedRes;
  if (sorted.empty()) {
    return original;
  }

  // Compute exact result capacity safely to avoid reallocations and overflow.
  std::uint64_t finalSize = static_cast<std::uint64_t>(original.size());
  for (const TextEdit& e : sorted) {
    finalSize -= e.range.length();
    const auto insLen = static_cast<std::uint64_t>(e.replacementUtf8.size());
    if (finalSize > static_cast<std::uint64_t>((std::numeric_limits<qsizetype>::max)()) - insLen) {
      return std::unexpected(makeError(
          RefactorErrorCode::InternalError, QStringLiteral("Resulting buffer exceeds maximum size.")));
    }
    finalSize += insLen;
  }

  QByteArray output;
  output.reserve(static_cast<qsizetype>(finalSize));

  std::uint64_t cursor = 0;
  for (const TextEdit& e : sorted) {
    if (e.range.begin.value > cursor) {
      const auto span = static_cast<qsizetype>(e.range.begin.value - cursor);
      output.append(original.constData() + static_cast<qsizetype>(cursor), span);
    }
    if (!e.replacementUtf8.isEmpty()) {
      output.append(e.replacementUtf8);
    }
    cursor = e.range.end.value;
  }
  if (cursor < static_cast<std::uint64_t>(original.size())) {
    const auto tail = static_cast<qsizetype>(static_cast<std::uint64_t>(original.size()) - cursor);
    output.append(original.constData() + static_cast<qsizetype>(cursor), tail);
  }
  return output;
}

std::expected<void, RefactorError> RefactorValidator::applyDocumentEditTransactional(
    const DocumentEdit& docEdit,
    QByteArray& inOutUtf8,
    const DocumentId& documentId,
    const DocumentRevision& currentRevision) {
  const DocumentSnapshot snapshot = DocumentSnapshot::fromUtf8(documentId, currentRevision, inOutUtf8);
  auto applied = applyDocumentEdit(docEdit, snapshot);
  if (!applied.has_value()) {
    return std::unexpected(std::move(applied.error()));
  }
  inOutUtf8 = std::move(*applied);
  return {};
}

}  // namespace gridlock::core::refactor
