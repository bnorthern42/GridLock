/**
 * @file PatchSet.cpp
 * @brief Thin structural edit builder delegating preflight validation and UTF-8 edit
 *        application directly to `RefactorValidator` and `RefactorPlan`.
 */

#include "PatchSet.hpp"

#include <utility>

namespace gridlock::core::refactor::ast {

namespace {

[[nodiscard]] DocumentEdit toDocumentEdit(const FileEdit& fe,
                                          const DocumentId& effectiveId,
                                          const DocumentRevision& effectiveExpectedRev) {
  DocumentEdit docEdit;
  docEdit.document = effectiveId;
  docEdit.expectedRevision = effectiveExpectedRev;
  docEdit.edits.reserve(fe.edits.size());
  for (const SpanEdit& se : fe.edits) {
    docEdit.edits.push_back(se.toTextEdit());
  }
  return docEdit;
}

[[nodiscard]] std::expected<std::string, RefactorError> applyFileEditViaValidator(
    std::string_view originalUtf8,
    const FileEdit& fe,
    const DocumentId& fallbackDocId,
    const DocumentRevision& actualRevision) {
  const DocumentId effectiveId =
      fe.document.isValid()
          ? fe.document
          : (fallbackDocId.isValid() ? fallbackDocId
                                     : DocumentId::fromBuffer(1u, QStringLiteral("<memory>")));
  const DocumentRevision effectiveActualRev =
      actualRevision.isEmpty() ? DocumentRevision::fromVersion(1u) : actualRevision;
  const DocumentRevision effectiveExpectedRev =
      fe.expectedRevision.isEmpty() ? effectiveActualRev : fe.expectedRevision;

  const DocumentEdit docEdit = toDocumentEdit(fe, effectiveId, effectiveExpectedRev);
  const DocumentSnapshot snapshot = DocumentSnapshot::fromUtf8(
      effectiveId, effectiveActualRev,
      QByteArray(originalUtf8.data(), static_cast<qsizetype>(originalUtf8.size())));
  const auto applied = RefactorValidator::applyDocumentEdit(docEdit, snapshot);
  if (!applied.has_value()) {
    return std::unexpected(applied.error());
  }
  return std::string(applied->constData(), static_cast<std::size_t>(applied->size()));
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
  return RefactorValidator::validatePlan(toRefactorPlan(), lookup);
}

std::expected<std::string, RefactorError> PatchSet::applyToString(
    std::string_view originalUtf8,
    const DocumentId& docId,
    const DocumentRevision& currentRevision) const {
  std::string working(originalUtf8);
  for (const FileEdit& fe : fileEdits) {
    if (fe.kind != FileEditKind::Modify) continue;
    if (docId.isValid() && fe.document.isValid() && !(fe.document == docId)) continue;
    const auto next = applyFileEditViaValidator(working, fe, docId, currentRevision);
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
    const auto updated =
        applyFileEditViaValidator(it->second.first, fe, fe.document, it->second.second);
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
      plan.documents.push_back(toDocumentEdit(fe, fe.document, fe.expectedRevision));
    }
  }
  return plan;
}

}  // namespace gridlock::core::refactor::ast
