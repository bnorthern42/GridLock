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
 * @struct VirtualTextChunk
 * @brief Single styled text segment within a virtual line (`{ text, hl_group }`).
 */
struct VirtualTextChunk {
  std::string text;      ///< UTF-8 text segment rendered verbatim.
  std::string hl_group;  ///< Optional highlight group or color token (e.g., "Comment", "Keyword", "#6c7086").

  bool operator==(const VirtualTextChunk&) const noexcept = default;
};

using VirtualLine = std::vector<VirtualTextChunk>;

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
  std::vector<VirtualLine> virt_lines;           ///< Optional multi-line virtual text block rendered below this line.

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

  /** @brief Registers an `AnchorCategory::Extmark` multi-line virtual block without mutating `PieceTable`. */
  [[nodiscard]] AnchorId insert_virtual_lines(size_t byte_offset,
                                              std::vector<VirtualLine> virt_lines,
                                              Gravity gravity = Gravity::Right,
                                              uint64_t tag = 0);

  /** @brief Updates inline `virt_text` and highlight token on an existing anchor. */
  bool set_anchor_virtual_text(AnchorId id, std::string virt_text, std::string virt_text_hl = {});

  /** @brief Updates multi-line `virt_lines` on an existing anchor and maintains total virtual line count. */
  bool set_anchor_virtual_lines(AnchorId id, std::vector<VirtualLine> virt_lines);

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

  /** @brief Returns the total number of virtual lines across all active anchors. */
  [[nodiscard]] size_t total_virtual_lines() const noexcept { return m_totalVirtualLines; }

  /** @brief O(1) fast-path check for whether any anchor carries multi-line `virt_lines`. */
  [[nodiscard]] bool has_virtual_lines() const noexcept { return m_totalVirtualLines > 0; }

  /** @brief Queries the current byte offset of `id`, or `std::nullopt` if `id` is not present. */
  [[nodiscard]] std::optional<size_t> resolve(AnchorId id) const noexcept;

  /** @brief Queries the full `AnchorRecord` for `id`, or `std::nullopt` if not present. */
  [[nodiscard]] std::optional<AnchorRecord> get(AnchorId id) const noexcept;

  /** @brief Returns all active anchors sorted by `(byte_offset, id)`. */
  [[nodiscard]] std::vector<AnchorRecord> all_sorted() const;

  /** @brief Returns all active anchors in `category` sorted by `(byte_offset, id)`. */
  [[nodiscard]] std::vector<AnchorRecord> by_category(AnchorCategory category) const;

  /** @brief Returns all active anchors with non-empty `virt_lines` sorted by `(byte_offset, id)`. */
  [[nodiscard]] std::vector<AnchorRecord> with_virtual_lines() const;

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
  size_t m_totalVirtualLines = 0;
  std::unordered_map<AnchorId, AnchorRecord> m_anchors;
};

}  // namespace gridlock::core::editor
