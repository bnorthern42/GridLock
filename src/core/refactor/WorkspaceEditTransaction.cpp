/**
 * @file WorkspaceEditTransaction.cpp
 * @brief Implementation of atomic, revision-verified, single-undo-step RefactorPlan execution.
 */

#include "WorkspaceEditTransaction.hpp"

#include "../lsp/WorkspaceEditApplier.hpp"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

#include <string_view>
#include <vector>

namespace gridlock::core::refactor {

namespace {

DocumentSnapshot buildLiveEngineSnapshot(const DocumentId& docId,
                                         const editor::BufferEngine& engine,
                                         bool includeContentHash) {
  DocumentSnapshot snap = DocumentSnapshot::fromPieceTable(docId, engine);
  if (includeContentHash) {
    const std::string utf8 = engine.text();
    const QByteArray hash = QCryptographicHash::hash(
        QByteArrayView(utf8.data(), static_cast<qsizetype>(utf8.size())),
        QCryptographicHash::Sha256);
    snap.revision = DocumentRevision::fromVersionAndHash(engine.revision(), hash);
  }
  return snap;
}

QString displayDocLabel(const DocumentId& id) {
  if (!id.filePath.isEmpty()) return id.filePath;
  return QStringLiteral("buffer:%1").arg(id.bufferId);
}

struct StagedOpenBufferPlan {
  editor::BufferEngine* engine = nullptr;
  DocumentId documentId;
  std::vector<TextEdit> sortedEdits;
};

struct StagedDiskFilePlan {
  QString filePath;
  QByteArray transformedUtf8;
  int editCount = 0;
};

}  // namespace

std::expected<TransactionResult, RefactorError> WorkspaceEditTransaction::apply(
    const RefactorPlan& plan,
    const BufferLookup& lookup) {
  TransactionResult result;
  if (plan.documents.empty()) {
    return result;
  }

  std::vector<StagedOpenBufferPlan> stagedBuffers;
  std::vector<StagedDiskFilePlan> stagedDiskFiles;
  stagedBuffers.reserve(plan.documents.size());

  // Phase 1: Strictly read-only preflight validation and live revision verification across every
  // document in the plan before mutating any byte.
  for (const DocumentEdit& docEdit : plan.documents) {
    if (!docEdit.document.isValid()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidEdits,
          QStringLiteral("RefactorPlan contains a DocumentEdit with an invalid DocumentId.")});
    }

    editor::BufferEngine* engine = nullptr;
    DocumentId resolvedId = docEdit.document;
    if (lookup) {
      if (auto found = lookup(docEdit.document); found.has_value() && found->engine != nullptr) {
        engine = found->engine;
        if (found->documentId.isValid()) resolvedId = found->documentId;
      }
    }
    if (!engine && !docEdit.document.filePath.isEmpty()) {
      engine = WorkspaceEditApplier::registeredOpenBuffer(docEdit.document.filePath);
    }

    if (engine != nullptr) {
      const bool needHash = !docEdit.expectedRevision.contentHash.isEmpty();
      const DocumentSnapshot liveSnap = buildLiveEngineSnapshot(resolvedId, *engine, needHash);
      auto validated = RefactorValidator::validateDocumentEdit(docEdit, liveSnap);
      if (!validated.has_value()) {
        return std::unexpected(std::move(validated.error()));
      }
      stagedBuffers.push_back(StagedOpenBufferPlan{
          .engine = engine,
          .documentId = resolvedId,
          .sortedEdits = std::move(*validated),
      });
      continue;
    }

    if (docEdit.document.filePath.isEmpty() || !QFileInfo::exists(docEdit.document.filePath)) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::StaleSnapshot,
          QStringLiteral("Target document '%1' is no longer open or readable on disk.")
              .arg(displayDocLabel(docEdit.document))});
    }

    QFile file(docEdit.document.filePath);
    if (!file.open(QIODevice::ReadOnly)) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InternalError,
          QStringLiteral("Failed to read '%1' before applying refactor: %2")
              .arg(docEdit.document.filePath, file.errorString())});
    }
    const QByteArray diskBytes = file.readAll();
    file.close();

    const DocumentSnapshot diskSnap = DocumentSnapshot::fromUtf8(
        docEdit.document, DocumentRevision::fromUtf8Bytes(diskBytes), diskBytes);
    auto transformed = RefactorValidator::applyDocumentEdit(docEdit, diskSnap);
    if (!transformed.has_value()) {
      return std::unexpected(std::move(transformed.error()));
    }
    stagedDiskFiles.push_back(StagedDiskFilePlan{
        .filePath = docEdit.document.filePath,
        .transformedUtf8 = std::move(*transformed),
        .editCount = static_cast<int>(docEdit.edits.size()),
    });
  }

  // Phase 2: Commit open BufferEngines (each inside one ScopedUndoGroup so one undo() reverts all
  // edits to that buffer verbatim).
  std::vector<editor::BufferEngine*> mutatedEngines;
  mutatedEngines.reserve(stagedBuffers.size());
  for (const auto& staged : stagedBuffers) {
    if (staged.sortedEdits.empty()) continue;
    {
      editor::BufferEngine::ScopedUndoGroup undoGroup(*staged.engine, /*breakPriorCoalesce=*/true);
      for (auto it = staged.sortedEdits.rbegin(); it != staged.sortedEdits.rend(); ++it) {
        const auto startByte = static_cast<size_t>(it->range.begin.value);
        const auto byteLen = static_cast<size_t>(it->range.length());
        const std::string_view repl(it->replacementUtf8.constData(),
                                    static_cast<size_t>(it->replacementUtf8.size()));
        staged.engine->replace_range(startByte, byteLen, repl);
      }
    }
    mutatedEngines.push_back(staged.engine);
    result.modifiedDocuments.append(displayDocLabel(staged.documentId));
    result.appliedEditCount += static_cast<int>(staged.sortedEdits.size());
  }

  // Phase 3: Commit unopened disk files atomically via QSaveFile; roll back open buffers on error.
  for (const auto& disk : stagedDiskFiles) {
    QSaveFile saver(disk.filePath);
    if (!saver.open(QIODevice::WriteOnly) ||
        saver.write(disk.transformedUtf8) != disk.transformedUtf8.size() || !saver.commit()) {
      const QString errMsg = QStringLiteral("Failed to write '%1': %2")
                                 .arg(disk.filePath, saver.errorString());
      for (auto it = mutatedEngines.rbegin(); it != mutatedEngines.rend(); ++it) {
        if (*it && (*it)->can_undo()) (void)(*it)->undo();
      }
      return std::unexpected(RefactorError{RefactorErrorCode::InternalError, errMsg});
    }
    result.modifiedDiskFiles.append(disk.filePath);
    result.modifiedDocuments.append(disk.filePath);
    result.appliedEditCount += disk.editCount;
  }

  return result;
}

std::expected<TransactionResult, RefactorError> WorkspaceEditTransaction::applyToBuffer(
    const RefactorPlan& plan,
    const DocumentId& documentId,
    editor::BufferEngine& engine) {
  const auto lookup = [&documentId, &engine](
                          const DocumentId& requested) -> std::optional<TransactionBufferTarget> {
    if (requested == documentId) {
      return TransactionBufferTarget{&engine, documentId};
    }
    return std::nullopt;
  };
  return apply(plan, lookup);
}

}  // namespace gridlock::core::refactor
