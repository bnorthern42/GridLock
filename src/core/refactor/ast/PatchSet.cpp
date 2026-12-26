/**
 * @file PatchSet.cpp
 * @brief Implementation of `PatchSet` preflight validation, reverse-offset UTF-8 application,
 *        transactional multi-file rollback, and `RefactorPlan` conversion.
 */

#include "PatchSet.hpp"

#include <algorithm>
#include <utility>

namespace gridlock::core::refactor::ast {

namespace {

[[nodiscard]] bool isUtf8CharBoundary(std::string_view utf8, std::uint64_t offset) noexcept {
  if (offset == 0u || offset == utf8.size()) return true;
  if (offset > utf8.size()) return false;
  const auto byte = static_cast<unsigned char>(utf8[static_cast<std::size_t>(offset)]);
  return (byte & 0xC0u) != 0x80u;
}

[[nodiscard]] std::expected<std::string, RefactorError> validateAndApplySpanEdits(
    std::string_view originalUtf8,
    const std::vector<SpanEdit>& edits) {
  struct IndexedEdit {
    std::uint64_t start = 0;
    std::uint64_t end = 0;
    std::size_t originalIndex = 0;
    std::string_view replacement;
  };

  std::vector<IndexedEdit> sorted;
  sorted.reserve(edits.size());
  for (std::size_t i = 0; i < edits.size(); ++i) {
    const SpanEdit& e = edits[i];
    if (!e.span.isValid()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidEdits,
          QStringLiteral("PatchSet contains reversed edit span [%1, %2).")
              .arg(e.span.start)
              .arg(e.span.end)});
    }
    if (e.span.end > originalUtf8.size()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidEdits,
          QStringLiteral("PatchSet edit span [%1, %2) exceeds buffer length %3.")
              .arg(e.span.start)
              .arg(e.span.end)
              .arg(originalUtf8.size())});
    }
    if (!isUtf8CharBoundary(originalUtf8, e.span.start) ||
        !isUtf8CharBoundary(originalUtf8, e.span.end)) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidEdits,
          QStringLiteral("PatchSet edit span [%1, %2) splits a multi-byte UTF-8 code point.")
              .arg(e.span.start)
              .arg(e.span.end)});
    }
    sorted.push_back(IndexedEdit{e.span.start, e.span.end, i, e.replacementUtf8});
  }

  std::stable_sort(sorted.begin(), sorted.end(), [](const IndexedEdit& a, const IndexedEdit& b) {
    if (a.start != b.start) return a.start < b.start;
    if (a.end != b.end) return a.end < b.end;
    return a.originalIndex < b.originalIndex;
  });

  for (std::size_t i = 1; i < sorted.size(); ++i) {
    if (sorted[i].start < sorted[i - 1].end) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidEdits,
          QStringLiteral("PatchSet contains overlapping spans [%1, %2) and [%3, %4).")
              .arg(sorted[i - 1].start)
              .arg(sorted[i - 1].end)
              .arg(sorted[i].start)
              .arg(sorted[i].end)});
    }
  }

  // Apply in reverse-offset order so earlier byte offsets remain exact.
  std::string out(originalUtf8);
  for (auto it = sorted.rbegin(); it != sorted.rend(); ++it) {
    out.replace(static_cast<std::size_t>(it->start),
                static_cast<std::size_t>(it->end - it->start),
                it->replacement.data(),
                it->replacement.size());
  }
  return out;
}

}  // namespace

QString actionKindCategoryName(ActionKind kind) {
  switch (kind) {
    case ActionKind::Extract:
      return QStringLiteral("Extract");
    case ActionKind::Inline:
      return QStringLiteral("Inline");
    case ActionKind::Signature:
      return QStringLiteral("Change Signature");
    case ActionKind::Move:
      return QStringLiteral("Move");
    case ActionKind::Organize:
      return QStringLiteral("Organize");
    case ActionKind::Convert:
      return QStringLiteral("Convert");
    case ActionKind::Generate:
      return QStringLiteral("Generate");
    case ActionKind::Rename:
      return QStringLiteral("Rename");
  }
  return QStringLiteral("Refactor");
}

bool isStructuredActionCategory(const QString& category) {
  return category == QLatin1String("Extract") || category == QLatin1String("Inline") ||
         category == QLatin1String("Change Signature") || category == QLatin1String("Move") ||
         category == QLatin1String("Organize") || category == QLatin1String("Convert") ||
         category == QLatin1String("Generate") || category == QLatin1String("Rename");
}

std::expected<void, RefactorError> PatchSet::validate(
    const RefactorValidator::SnapshotLookup& lookup) const {
  for (const FileEdit& fe : fileEdits) {
    if (fe.kind == FileEditKind::CreateFile) {
      if (fe.document.filePath.trimmed().isEmpty()) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::InvalidEdits,
            QStringLiteral("CreateFile operation requires a non-empty target path.")});
      }
      continue;
    }
    if (fe.kind == FileEditKind::DeleteFile) {
      if (fe.document.filePath.trimmed().isEmpty()) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::InvalidEdits,
            QStringLiteral("DeleteFile operation requires a non-empty target path.")});
      }
      continue;
    }
    if (fe.kind == FileEditKind::MoveFile) {
      if (fe.document.filePath.trimmed().isEmpty() || fe.newPath.trimmed().isEmpty()) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::InvalidEdits,
            QStringLiteral("MoveFile operation requires non-empty source and destination paths.")});
      }
      continue;
    }

    if (!lookup) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InternalError,
          QStringLiteral("PatchSet::validate requires a SnapshotLookup callback.")});
    }
    const auto snap = lookup(fe.document);
    if (!snap.has_value()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::StaleSnapshot,
          QStringLiteral("Target document '%1' snapshot is unavailable.").arg(fe.document.filePath)});
    }
    if (!fe.expectedRevision.isEmpty() && !fe.expectedRevision.matches(snap->revision)) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::StaleSnapshot,
          QStringLiteral("Revision mismatch for '%1'.").arg(fe.document.filePath)});
    }
    const QByteArray bytes = snap->materializeUtf8();
    const auto applied =
        validateAndApplySpanEdits(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
                                  fe.edits);
    if (!applied.has_value()) return std::unexpected(applied.error());
  }
  return {};
}

std::expected<std::string, RefactorError> PatchSet::applyToString(
    std::string_view originalUtf8,
    const DocumentId& docId,
    const DocumentRevision& currentRevision) const {
  std::string working(originalUtf8);
  for (const FileEdit& fe : fileEdits) {
    if (fe.kind != FileEditKind::Modify) continue;
    if (docId.isValid() && fe.document.isValid() && !(fe.document == docId)) continue;
    if (!fe.expectedRevision.isEmpty() && !fe.expectedRevision.matches(currentRevision)) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::StaleSnapshot,
          QStringLiteral("Stale buffer revision for '%1'.").arg(fe.document.filePath)});
    }
    const auto next = validateAndApplySpanEdits(working, fe.edits);
    if (!next.has_value()) return std::unexpected(next.error());
    working = std::move(*next);
  }
  return working;
}

std::expected<void, RefactorError> PatchSet::applyTransactional(
    std::unordered_map<std::string, std::pair<std::string, DocumentRevision>>& files) const {
  // Stage all operations on a full copy so any error leaves `files` completely untouched.
  auto staged = files;

  for (const FileEdit& fe : fileEdits) {
    const std::string key = fe.document.filePath.toStdString();
    if (fe.kind == FileEditKind::CreateFile) {
      if (key.empty()) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::InvalidEdits,
            QStringLiteral("CreateFile target path is empty.")});
      }
      if (staged.contains(key) && !fe.overwrite) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::SemanticConflict,
            QStringLiteral("CreateFile target '%1' already exists.").arg(fe.document.filePath)});
      }
      const std::string initStr(fe.initialContentUtf8.constData(),
                                static_cast<std::size_t>(fe.initialContentUtf8.size()));
      staged[key] = {initStr, DocumentRevision::fromUtf8Bytes(fe.initialContentUtf8)};
      continue;
    }

    if (fe.kind == FileEditKind::DeleteFile) {
      if (!staged.contains(key)) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::SemanticConflict,
            QStringLiteral("DeleteFile target '%1' does not exist.").arg(fe.document.filePath)});
      }
      staged.erase(key);
      continue;
    }

    if (fe.kind == FileEditKind::MoveFile) {
      const std::string dstKey = fe.newPath.trimmed().toStdString();
      if (key.empty() || dstKey.empty()) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::InvalidEdits,
            QStringLiteral("MoveFile requires non-empty source and destination paths.")});
      }
      const auto srcIt = staged.find(key);
      if (srcIt == staged.end()) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::SemanticConflict,
            QStringLiteral("MoveFile source '%1' does not exist.").arg(fe.document.filePath)});
      }
      if (staged.contains(dstKey) && !fe.overwrite) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::SemanticConflict,
            QStringLiteral("MoveFile destination '%1' already exists.").arg(fe.newPath)});
      }
      auto moved = std::move(srcIt->second);
      staged.erase(srcIt);
      staged[dstKey] = std::move(moved);
      continue;
    }

    const auto it = staged.find(key);
    if (it == staged.end()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::StaleSnapshot,
          QStringLiteral("Modify target '%1' was not found in workspace.").arg(fe.document.filePath)});
    }
    if (!fe.expectedRevision.isEmpty() && !fe.expectedRevision.matches(it->second.second)) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::StaleSnapshot,
          QStringLiteral("Revision mismatch for '%1'.").arg(fe.document.filePath)});
    }
    const auto updated = validateAndApplySpanEdits(it->second.first, fe.edits);
    if (!updated.has_value()) return std::unexpected(updated.error());
    it->second.first = *updated;
    if (it->second.second.hasVersion) {
      it->second.second = DocumentRevision::fromVersion(it->second.second.version + 1u);
    } else {
      it->second.second = DocumentRevision::fromUtf8Bytes(
          QByteArrayView(it->second.first.data(), static_cast<qsizetype>(it->second.first.size())));
    }
  }

  files = std::move(staged);
  return {};
}

RefactorPlan PatchSet::toRefactorPlan() const {
  RefactorPlan plan;
  plan.title = title;
  plan.description = description;
  plan.requiresPreview = requiresPreview || !warnings.empty() || fileEdits.size() > 1u;
  for (const QString& w : warnings) {
    plan.diagnostics.push_back(w);
  }

  for (const FileEdit& fe : fileEdits) {
    if (fe.kind == FileEditKind::CreateFile) {
      plan.requiresPreview = true;
      plan.fileOperations.push_back(FileOperation{
          FileOperationKind::Create,
          fe.document.filePath,
          QString(),
          fe.initialContentUtf8,
          fe.overwrite,
      });
    } else if (fe.kind == FileEditKind::MoveFile) {
      plan.requiresPreview = true;
      plan.fileOperations.push_back(FileOperation{
          FileOperationKind::Rename,
          fe.document.filePath,
          fe.newPath,
          QByteArray(),
          fe.overwrite,
      });
    } else if (fe.kind == FileEditKind::DeleteFile) {
      plan.requiresPreview = true;
      plan.fileOperations.push_back(FileOperation{
          FileOperationKind::Delete,
          fe.document.filePath,
          QString(),
          QByteArray(),
          false,
      });
    } else {
      DocumentEdit docEdit;
      docEdit.document = fe.document;
      docEdit.expectedRevision = fe.expectedRevision;
      docEdit.edits.reserve(fe.edits.size());
      for (const SpanEdit& se : fe.edits) {
        docEdit.edits.push_back(se.toTextEdit());
      }
      plan.documents.push_back(std::move(docEdit));
    }
  }
  return plan;
}

}  // namespace gridlock::core::refactor::ast
