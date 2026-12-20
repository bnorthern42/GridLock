/**
 * @file WorkspaceEditTransaction.hpp
 * @brief Atomic, revision-verified, single-undo-step applier for validated RefactorPlans
 *        targeting open BufferEngine / PieceTable documents and optional unopened disk files.
 */

#pragma once

#include "RefactorTypes.hpp"
#include "RefactorValidator.hpp"

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <expected>
#include <functional>
#include <optional>

namespace gridlock::core::refactor {

/** @brief Resolved open buffer handle for transactional RefactorPlan application. */
struct TransactionBufferTarget {
  editor::BufferEngine* engine = nullptr;
  DocumentId documentId;
};

/** @brief Outcome summary returned by WorkspaceEditTransaction::apply(). */
struct TransactionResult {
  QStringList modifiedDocuments;
  QStringList modifiedDiskFiles;
  int appliedEditCount = 0;
};

/**
 * @class WorkspaceEditTransaction
 * @brief Preflights every DocumentEdit against live revisions before mutating any buffer,
 *        applies all edits to each open BufferEngine inside a single ScopedUndoGroup so one
 *        `undo()` restores the original bytes verbatim, and rolls back open buffers if any
 *        disk write fails.
 */
class WorkspaceEditTransaction final {
 public:
  using BufferLookup = std::function<std::optional<TransactionBufferTarget>(const DocumentId&)>;

  /**
   * @brief Applies @p plan atomically across buffers resolved by @p lookup (falling back to
   *        WorkspaceEditApplier's registered open buffers and unopened disk files).
   *
   * Re-verifies every DocumentEdit's expectedRevision against the live BufferEngine/file right
   * before mutating. On any stale revision or validation failure, aborts with zero partial edits.
   */
  [[nodiscard]] static std::expected<TransactionResult, RefactorError> apply(
      const RefactorPlan& plan,
      const BufferLookup& lookup = {});

  /**
   * @brief Convenience helper applying a single-document (or primary-buffer) plan directly onto
   *        @p engine as one logical undoable step.
   */
  [[nodiscard]] static std::expected<TransactionResult, RefactorError> applyToBuffer(
      const RefactorPlan& plan,
      const DocumentId& documentId,
      editor::BufferEngine& engine);
};

}  // namespace gridlock::core::refactor
