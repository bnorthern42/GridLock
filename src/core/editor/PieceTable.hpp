/**
 * @file PieceTable.hpp
 * @brief Persistent, tree-indexed C++23 piece table with O(log N) byte/line lookup and immutable snapshots.
 *
 * Stores an immutable `original` buffer alongside append-only `add` chunks indexed by a persistent
 * balanced binary tree (`Node`) tracking subtree byte counts and newline counts. Calling `snapshot()`
 * freezes the active append chunk and returns a lightweight, lock-free immutable `Snapshot` safe to
 * read concurrently from background syntax-parsing threads while the main buffer continues editing.
 */

#pragma once

#include "EditorTypes.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace gridlock::core::editor {

/**
 * @class PieceTable
 * @brief UTF-8 aware piece table supporting O(log N) byte and 0-based line indexing plus O(1) snapshots.
 */
class PieceTable {
 public:
  struct BufferChunk;
  struct Node;

  /**
   * @struct MappedBuffer
   * @brief Zero-copy read-only view of an external backing buffer (e.g. `QFile::map` or `QByteArray`)
   *        kept alive for the lifetime of the original `BufferChunk` via `owner`.
   */
  struct MappedBuffer {
    const char* data = nullptr;
    size_t size = 0;
    std::shared_ptr<const void> owner;
    bool is_memory_mapped = false;
  };

  /**
   * @class Snapshot
   * @brief Lightweight, immutable, thread-safe read-only view of a `PieceTable` at a point in time.
   */
  class Snapshot {
   public:
    Snapshot() = default;

    /** @brief Returns total UTF-8 byte length of the snapshotted document. */
    [[nodiscard]] size_t byte_length() const noexcept { return m_totalBytes; }

    /** @brief Returns true when the snapshotted document contains zero bytes. */
    [[nodiscard]] bool empty() const noexcept { return m_totalBytes == 0; }

    /** @brief Returns the number of 0-based lines (`>= 1`, equal to `1 + newline_count`). */
    [[nodiscard]] size_t line_count() const noexcept { return m_totalNewlines + 1; }

    /** @brief Returns the number of piece descriptors in the snapshot tree. */
    [[nodiscard]] size_t piece_count() const noexcept { return m_pieceCount; }

    /** @brief Materializes the entire snapshotted document as a contiguous UTF-8 string. */
    [[nodiscard]] std::string text() const;

    /** @brief Extracts a UTF-8 byte substring `[byte_offset, byte_offset + byte_len)` (clamped to bounds). */
    [[nodiscard]] std::string slice(size_t byte_offset, size_t byte_len) const;

    /** @brief Returns the single byte at `byte_offset` (precondition: `byte_offset < byte_length()`). */
    [[nodiscard]] char byte_at(size_t byte_offset) const;

    /** @brief Computes the byte span (`start_byte`, `content_end_byte`, `end_byte`) for 0-based `line`. */
    [[nodiscard]] LineRange line_range(size_t line) const;

    /** @brief Returns the UTF-8 content of 0-based `line` without any trailing `\r\n` or `\n`. */
    [[nodiscard]] std::string line_text(size_t line) const;

    /** @brief Converts a UTF-8 `byte_offset` into a 0-based `(line, column)` `TextPoint`. */
    [[nodiscard]] TextPoint offset_to_point(size_t byte_offset) const;

    /** @brief Converts a 0-based `(line, column)` `TextPoint` into a clamped UTF-8 byte offset. */
    [[nodiscard]] size_t point_to_offset(TextPoint point) const;

    /** @brief Returns true if `byte_offset` lies on a valid UTF-8 codepoint boundary (`0` and `byte_length()` included). */
    [[nodiscard]] bool is_char_boundary(size_t byte_offset) const;

    /** @brief Clamps `byte_offset` left (downward) onto a valid UTF-8 codepoint boundary. */
    [[nodiscard]] size_t clamp_to_char_boundary_left(size_t byte_offset) const;

    /** @brief Clamps `byte_offset` right (upward) onto a valid UTF-8 codepoint boundary. */
    [[nodiscard]] size_t clamp_to_char_boundary_right(size_t byte_offset) const;

    /** @brief Steps one codepoint (or atomic `\r\n` newline pair) backward from `byte_offset`. */
    [[nodiscard]] size_t prev_codepoint_offset(size_t byte_offset) const;

    /** @brief Steps one codepoint (or atomic `\r\n` newline pair) forward from `byte_offset`. */
    [[nodiscard]] size_t next_codepoint_offset(size_t byte_offset) const;

   private:
    friend class PieceTable;
    Snapshot(std::shared_ptr<const Node> root,
             size_t total_bytes,
             size_t total_newlines,
             size_t piece_count) noexcept;

    std::shared_ptr<const Node> m_root;
    size_t m_totalBytes = 0;
    size_t m_totalNewlines = 0;
    size_t m_pieceCount = 0;
  };

  /** @brief Constructs an empty `PieceTable` (`0` bytes, `1` empty line). */
  PieceTable();

  /** @brief Constructs a `PieceTable` initialized with immutable `initial_utf8` text. */
  explicit PieceTable(std::string_view initial_utf8);

  /** @brief Replaces the entire table contents with a fresh immutable `original` buffer. */
  void reset(std::string_view initial_utf8);

  /** @brief Replaces the entire table contents with a zero-copy external `MappedBuffer` (e.g. `QFile::map`). */
  void reset_mapped(MappedBuffer mapped);

  /** @brief Returns true when the immutable `original` buffer is backed by a zero-copy memory mapping. */
  [[nodiscard]] bool is_mapped_original() const noexcept;

  /**
   * @brief Inserts `utf8` at `byte_offset` (clamped onto a valid UTF-8 codepoint boundary).
   * @param byte_offset Target byte offset in `[0, byte_length()]`.
   * @param utf8 UTF-8 bytes to insert (no-op if empty).
   */
  void insert(size_t byte_offset, std::string_view utf8);

  /** @brief Single non-overlapping replacement descriptor for `apply_batch()`. */
  struct BatchEdit {
    size_t start_byte = 0;
    size_t delete_len = 0;
    std::string_view insert_utf8;
  };

  /**
   * @brief Applies many sorted, non-overlapping replacements in a single O(P + K) pass
   *        followed by an O(M) balanced AVL rebuild (avoids per-edit tree split/join churn).
   */
  void apply_batch(const std::vector<BatchEdit>& sorted_asc_edits);

  /** @brief Erases `byte_len` bytes starting at `byte_offset` (clamped onto valid UTF-8 boundaries). */
  void erase(size_t byte_offset, size_t byte_len);

  /** @brief Returns total UTF-8 byte length of the buffer. */
  [[nodiscard]] size_t byte_length() const noexcept { return m_totalBytes; }

  /** @brief Returns true when `byte_length() == 0`. */
  [[nodiscard]] bool empty() const noexcept { return m_totalBytes == 0; }

  /** @brief Returns total number of 0-based lines (`>= 1`). */
  [[nodiscard]] size_t line_count() const noexcept { return m_totalNewlines + 1; }

  /** @brief Returns the current number of pieces in the balanced piece tree. */
  [[nodiscard]] size_t piece_count() const noexcept { return m_pieceCount; }

  /** @brief Materializes the entire buffer as a `std::string`. */
  [[nodiscard]] std::string text() const;

  /** @brief Extracts `[byte_offset, byte_offset + byte_len)` as a `std::string`. */
  [[nodiscard]] std::string slice(size_t byte_offset, size_t byte_len) const;

  /** @brief Returns the single byte at `byte_offset`. */
  [[nodiscard]] char byte_at(size_t byte_offset) const;

  /** @brief Computes byte offsets (`start_byte`, `content_end_byte`, `end_byte`) for 0-based `line`. */
  [[nodiscard]] LineRange line_range(size_t line) const;

  /** @brief Returns the UTF-8 content of 0-based `line` excluding trailing `\r\n` or `\n`. */
  [[nodiscard]] std::string line_text(size_t line) const;

  /** @brief Maps a UTF-8 `byte_offset` to its 0-based `(line, column)` `TextPoint`. */
  [[nodiscard]] TextPoint offset_to_point(size_t byte_offset) const;

  /** @brief Maps a 0-based `(line, column)` `TextPoint` to a clamped UTF-8 byte offset. */
  [[nodiscard]] size_t point_to_offset(TextPoint point) const;

  /** @brief Returns true if `byte_offset` is a valid UTF-8 codepoint boundary. */
  [[nodiscard]] bool is_char_boundary(size_t byte_offset) const;

  /** @brief Clamps `byte_offset` downward to a UTF-8 codepoint boundary. */
  [[nodiscard]] size_t clamp_to_char_boundary_left(size_t byte_offset) const;

  /** @brief Clamps `byte_offset` upward to a UTF-8 codepoint boundary. */
  [[nodiscard]] size_t clamp_to_char_boundary_right(size_t byte_offset) const;

  /** @brief Steps backward by one UTF-8 codepoint (or atomic `\r\n`). */
  [[nodiscard]] size_t prev_codepoint_offset(size_t byte_offset) const;

  /** @brief Steps forward by one UTF-8 codepoint (or atomic `\r\n`). */
  [[nodiscard]] size_t next_codepoint_offset(size_t byte_offset) const;

  /** @brief Computes visual column (counting codepoints and expanding `\t` to `tab_width`) on `line`. */
  [[nodiscard]] size_t visual_column(size_t line, size_t byte_col, size_t tab_width = 4) const;

  /** @brief Maps a target visual column on `line` back to the closest valid UTF-8 byte column. */
  [[nodiscard]] size_t byte_col_for_visual_column(size_t line,
                                                  size_t target_visual_col,
                                                  size_t tab_width = 4) const;

  /**
   * @brief Freezes the active append chunk and returns an O(1) immutable `Snapshot` safe for worker threads.
   */
  [[nodiscard]] Snapshot snapshot() const;

 private:
  std::shared_ptr<const BufferChunk> m_original;
  mutable std::shared_ptr<BufferChunk> m_activeAddChunk;
  std::shared_ptr<const Node> m_root;
  size_t m_totalBytes = 0;
  size_t m_totalNewlines = 0;
  size_t m_pieceCount = 0;
};

}  // namespace gridlock::core::editor
