/**
 * @file AnchorStore.hpp
 * @brief Persistent byte-offset anchor tracker with Left/Right insertion gravity.
 *
 * Maintains stable `AnchorId` handles whose byte offsets automatically shift across
 * document insertions, deletions, and undo/redo transactions (used for breakpoints,
 * active rank program-counter markers, and plugin extmarks/marks).
 */

#pragma once

#include "EditorTypes.hpp"

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace gridlock::core::editor {

/**
 * @enum AnchorCategory
 * @brief Typed annotation category for unified `AnchorStore` tracking.
 */
enum class AnchorCategory : uint8_t {
  Generic = 0,
  Breakpoint = 1,
  RankPC = 2,
  Diagnostic = 3,
  GitDiff = 4,
  Extmark = 5,
};

/**
 * @struct AnchorRecord
 * @brief Snapshot of an active anchor's identifier, current byte offset, gravity, and category.
 */
struct AnchorRecord {
  AnchorId id = kInvalidAnchorId;                ///< Unique anchor handle.
  size_t byte_offset = 0;                        ///< Current UTF-8 byte offset in the buffer.
  Gravity gravity = Gravity::Left;               ///< Behavior when text is inserted at `byte_offset`.
  AnchorCategory category = AnchorCategory::Generic;  ///< Typed annotation category.
  uint64_t tag = 0;                              ///< Category-specific payload (rank ID, git state, extmark ID, etc.).
  std::string virt_text;                         ///< Optional end-of-line virtual text (does not modify PieceTable).
  std::string virt_text_hl;                      ///< Optional highlight color/token for `virt_text`.

  bool operator==(const AnchorRecord&) const noexcept = default;
};

/**
 * @struct SavedAnchorOffset
 * @brief Pre-edit byte offset recorded for anchors touched by an edit so `undo()` restores exact positions.
 */
struct SavedAnchorOffset {
  AnchorId id = kInvalidAnchorId;
  size_t byte_offset = 0;

  constexpr bool operator==(const SavedAnchorOffset&) const noexcept = default;
};

/**
 * @class AnchorStore
 * @brief Tracks persistent `AnchorId` entries and updates their offsets across buffer edits.
 */
class AnchorStore {
 public:
  AnchorStore() = default;

  /**
   * @brief Registers a new anchor at `byte_offset` with `gravity`, `category`, and optional `tag`.
   * @return Newly allocated non-zero `AnchorId`.
   */
  [[nodiscard]] AnchorId insert_anchor(size_t byte_offset,
                                       Gravity gravity = Gravity::Left,
                                       AnchorCategory category = AnchorCategory::Generic,
                                       uint64_t tag = 0);

  /** @brief Registers an `AnchorCategory::Extmark` virtual-text anchor without mutating `PieceTable`. */
  [[nodiscard]] AnchorId insert_virtual_text(size_t byte_offset,
                                             std::string virt_text,
                                             std::string virt_text_hl = {},
                                             Gravity gravity = Gravity::Right,
                                             uint64_t tag = 0);

  /** @brief Removes `id` from the store; returns true if `id` existed. */
  bool remove_anchor(AnchorId id);

  /** @brief Removes all anchors matching `category`. */
  void clear_category(AnchorCategory category);

  /** @brief Removes all anchors matching `category` and `tag` (`tag == 0` clears entire category). */
  void clear_by_tag(AnchorCategory category, uint64_t tag);

  /** @brief Removes all anchors from the store. */
  void clear();

  /** @brief Returns the number of tracked anchors. */
  [[nodiscard]] size_t size() const noexcept { return m_anchors.size(); }

  /** @brief Returns true if no anchors are tracked. */
  [[nodiscard]] bool empty() const noexcept { return m_anchors.empty(); }

  /** @brief Queries the current byte offset of `id`, or `std::nullopt` if `id` is not present. */
  [[nodiscard]] std::optional<size_t> resolve(AnchorId id) const noexcept;

  /** @brief Queries the full `AnchorRecord` for `id`, or `std::nullopt` if not present. */
  [[nodiscard]] std::optional<AnchorRecord> get(AnchorId id) const noexcept;

  /** @brief Returns all active anchors sorted by `(byte_offset, id)`. */
  [[nodiscard]] std::vector<AnchorRecord> all_sorted() const;

  /** @brief Returns all active anchors in `category` sorted by `(byte_offset, id)`. */
  [[nodiscard]] std::vector<AnchorRecord> by_category(AnchorCategory category) const;

  /**
   * @brief Updates all tracked anchors for an atomic replacement of `[offset, offset + deleted_len)`
   *        with `inserted_len` bytes, optionally recording pre-edit positions of touched anchors.
   */
  void apply_edit(size_t offset,
                  size_t deleted_len,
                  size_t inserted_len,
                  std::vector<SavedAnchorOffset>* touched_out = nullptr);

  /** @brief Restores exact saved offsets recorded prior to an edit (used during `EditHistory::undo`). */
  void restore_saved_offsets(std::span<const SavedAnchorOffset> saved);

  /** @brief Clamps all anchors to `[0, max_byte_offset]`. */
  void clamp_all(size_t max_byte_offset) noexcept;

 private:
  AnchorId m_nextId = 1;
  std::unordered_map<AnchorId, AnchorRecord> m_anchors;
};

}  // namespace gridlock::core::editor
