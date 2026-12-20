/**
 * @file RefactorValidator.hpp
 * @brief Pure preflight validator and deterministic UTF-8 edit applier for refactoring plans.
 */

#pragma once

#include "RefactorTypes.hpp"

#include <QByteArray>
#include <QByteArrayView>

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <vector>

namespace gridlock::core::refactor {

/**
 * @class RefactorValidator
 * @brief Stateless preflight validator verifying document identity, optimistic revisions,
 *        byte bounds, UTF-8 code-point boundaries, and non-overlapping edit ranges.
 */
class RefactorValidator final {
 public:
  using SnapshotLookup = std::function<std::optional<DocumentSnapshot>(const DocumentId&)>;

  /** @brief Returns true if @p offset lies on a valid UTF-8 code-point boundary in @p utf8Bytes. */
  [[nodiscard]] static bool isValidUtf8Boundary(QByteArrayView utf8Bytes,
                                                std::uint64_t offset) noexcept;

  /**
   * @brief Validates @p docEdit against @p snapshot and returns edits sorted deterministically
   *        by ascending `(begin, end, originalIndex)` with stable ordering for equal-offset inserts.
   */
  [[nodiscard]] static std::expected<std::vector<TextEdit>, RefactorError> validateDocumentEdit(
      const DocumentEdit& docEdit,
      const DocumentSnapshot& snapshot);

  /** @brief Validates every DocumentEdit in @p plan against snapshots resolved via @p lookup. */
  [[nodiscard]] static std::expected<void, RefactorError> validatePlan(
      const RefactorPlan& plan,
      const SnapshotLookup& lookup);

  /** @brief Convenience overload resolving snapshots from an in-memory vector. */
  [[nodiscard]] static std::expected<void, RefactorError> validatePlan(
      const RefactorPlan& plan,
      const std::vector<DocumentSnapshot>& snapshots);

  /**
   * @brief Validates and applies a single-document @p docEdit to @p snapshot's UTF-8 bytes,
   *        returning the new byte buffer while preserving CRLF/LF line endings verbatim.
   */
  [[nodiscard]] static std::expected<QByteArray, RefactorError> applyDocumentEdit(
      const DocumentEdit& docEdit,
      const DocumentSnapshot& snapshot);

  /**
   * @brief Transactional buffer helper: validates and stages edits before swapping into
   *        @p inOutUtf8, guaranteeing zero partial mutation on any validation failure.
   */
  [[nodiscard]] static std::expected<void, RefactorError> applyDocumentEditTransactional(
      const DocumentEdit& docEdit,
      QByteArray& inOutUtf8,
      const DocumentId& documentId,
      const DocumentRevision& currentRevision);
};

}  // namespace gridlock::core::refactor
