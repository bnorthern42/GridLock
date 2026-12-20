/**
 * @file HeaderSourceMover.hpp
 * @brief Moves C/C++ method and function definitions between `.hpp`/`.h` and `.cpp`/`.cc`/`.cxx`
 *        documents while keeping signatures, qualifiers, and default arguments synchronized in a
 *        single validated multi-document RefactorPlan.
 */

#pragma once

#include "RefactorTypes.hpp"

#include <expected>
#include <optional>

namespace gridlock::core::refactor {

/** @brief Direction of a synchronized header/source definition move. */
enum class MoveDirection : std::uint8_t {
  HeaderToSource,  ///< Move an inline definition from header out-of-line into the paired source.
  SourceToHeader,  ///< Inline an out-of-line definition from source back into the header declaration.
};

/** @brief Parameters for a multi-document header/source move request. */
struct HeaderSourceMoveRequest {
  DocumentSnapshot headerDocument;
  DocumentSnapshot sourceDocument;
  MoveDirection direction = MoveDirection::HeaderToSource;
  /** @brief UTF-8 byte offset inside the originating document (header for HeaderToSource, source for SourceToHeader). */
  ByteOffset cursorOffset{0};
  /** @brief When true, rejects the move with `RefactorErrorCode::Unsupported`. */
  bool readOnly = false;
  /** @brief Optional expected header revision to guard against stale snapshots before planning. */
  std::optional<DocumentRevision> expectedHeaderRevision;
  /** @brief Optional expected source revision to guard against stale snapshots before planning. */
  std::optional<DocumentRevision> expectedSourceRevision;
};

/**
 * @class HeaderSourceMover
 * @brief Stateless planner moving C/C++ function/method definitions between paired header and
 *        source snapshots while preserving qualifiers, default arguments, indentation, and
 *        CRLF/LF line endings across both documents.
 */
class HeaderSourceMover final {
 public:
  /** @brief Moves the inline definition at @p headerCursor from @p headerDocument to @p sourceDocument. */
  [[nodiscard]] static PlanResult moveToSource(const DocumentSnapshot& headerDocument,
                                               const DocumentSnapshot& sourceDocument,
                                               ByteOffset headerCursor,
                                               bool readOnly = false);

  /** @brief Moves the out-of-line definition at @p sourceCursor from @p sourceDocument into @p headerDocument. */
  [[nodiscard]] static PlanResult moveToHeader(const DocumentSnapshot& headerDocument,
                                               const DocumentSnapshot& sourceDocument,
                                               ByteOffset sourceCursor,
                                               bool readOnly = false);

  /** @brief Plans and preflight-validates a synchronized two-document move in either direction. */
  [[nodiscard]] static PlanResult move(const HeaderSourceMoveRequest& request);
};

}  // namespace gridlock::core::refactor
