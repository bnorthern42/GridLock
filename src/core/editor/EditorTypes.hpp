/**
 * @file EditorTypes.hpp
 * @brief Foundational Qt-free value types and UTF-8 utilities for the headless editor engine.
 *
 * Defines 0-based line/byte-column coordinates (`TextPoint`), half-open byte line spans
 * (`LineRange`), persistent anchor gravity (`Gravity`), and incremental edit delta records
 * (`BufferEditDelta`) compatible with syntax-tree incremental re-parsing and LSP notifications.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace gridlock::core::editor {

/**
 * @struct TextPoint
 * @brief Zero-based `(line, column)` coordinate where `column` is a UTF-8 byte offset within `line`.
 */
struct TextPoint {
  size_t line = 0;    ///< Zero-based line index.
  size_t column = 0;  ///< Zero-based UTF-8 byte offset from the start of `line`.

  constexpr auto operator<=>(const TextPoint&) const noexcept = default;
};

/**
 * @struct LineRange
 * @brief Half-open byte offsets `[start_byte, end_byte)` and `[start_byte, content_end_byte)` for a line.
 */
struct LineRange {
  size_t start_byte = 0;        ///< Inclusive starting UTF-8 byte offset of the line.
  size_t content_end_byte = 0;  ///< Exclusive byte offset before any trailing `\r\n` or `\n`.
  size_t end_byte = 0;          ///< Exclusive byte offset including any trailing `\r\n` or `\n`.

  /** @brief Returns the byte length of the line excluding any trailing `\r\n` or `\n`. */
  [[nodiscard]] constexpr size_t content_length() const noexcept {
    return content_end_byte - start_byte;
  }

  /** @brief Returns the full byte length of the line including any line terminator. */
  [[nodiscard]] constexpr size_t full_length() const noexcept {
    return end_byte - start_byte;
  }

  constexpr bool operator==(const LineRange&) const noexcept = default;
};

/** @brief Unique monotonic identifier for a tracked byte anchor in `AnchorStore`. */
using AnchorId = uint64_t;

/** @brief Sentinel value representing an unassigned or invalid `AnchorId`. */
inline constexpr AnchorId kInvalidAnchorId = 0;

/**
 * @enum Gravity
 * @brief Controls whether an anchor stays left or shifts right when text is inserted at its exact offset.
 */
enum class Gravity : uint8_t {
  Left = 0,   ///< Stays prior to text inserted at the exact anchor offset.
  Right = 1,  ///< Shifts past text inserted at the exact anchor offset.
};

/**
 * @struct BufferEditDelta
 * @brief Describes a single byte-range edit in both byte offsets and 0-based `(line, column)` coordinates.
 */
struct BufferEditDelta {
  size_t start_byte = 0;       ///< Start byte offset of the edit in the document at the moment of application.
  size_t old_end_byte = 0;     ///< Exclusive end byte offset of the replaced range prior to the edit.
  size_t new_end_byte = 0;     ///< Exclusive end byte offset of the newly inserted text after the edit.
  TextPoint start_point = {};     ///< `(line, column)` corresponding to `start_byte`.
  TextPoint old_end_point = {};   ///< `(line, column)` corresponding to `old_end_byte` prior to the edit.
  TextPoint new_end_point = {};   ///< `(line, column)` corresponding to `new_end_byte` after the edit.

  constexpr bool operator==(const BufferEditDelta&) const noexcept = default;
};

/**
 * @struct BufferChangeEvent
 * @brief Payload delivered to `BufferEngine` change listeners after an atomic edit, undo, redo, or reload.
 */
struct BufferChangeEvent {
  uint64_t revision = 0;                     ///< New monotonic document revision after the change.
  std::span<const BufferEditDelta> deltas;   ///< Ordered sequence of incremental byte/point deltas applied.
};

namespace utf8 {

/** @brief Returns true if `byte` is a UTF-8 continuation byte (`10xxxxxx`). */
[[nodiscard]] constexpr bool is_continuation_byte(uint8_t byte) noexcept {
  return (byte & 0xC0u) == 0x80u;
}

/** @brief Returns the expected UTF-8 sequence byte length (`1..4`) from a leading byte, or `1` if invalid. */
[[nodiscard]] constexpr size_t sequence_length_from_lead(uint8_t lead) noexcept {
  if ((lead & 0x80u) == 0x00u) return 1;
  if ((lead & 0xE0u) == 0xC0u) return 2;
  if ((lead & 0xF0u) == 0xE0u) return 3;
  if ((lead & 0xF8u) == 0xF0u) return 4;
  return 1;
}

/** @brief Decodes one UTF-8 codepoint starting at `text[offset]` and advances `*next_offset`. */
[[nodiscard]] constexpr uint32_t decode_next(std::string_view text,
                                             size_t offset,
                                             size_t* next_offset) noexcept {
  if (offset >= text.size()) {
    if (next_offset) *next_offset = text.size();
    return 0;
  }
  const auto b0 = static_cast<uint8_t>(text[offset]);
  const size_t len = sequence_length_from_lead(b0);
  if (offset + len > text.size()) {
    if (next_offset) *next_offset = offset + 1;
    return 0xFFFDu;
  }
  for (size_t i = 1; i < len; ++i) {
    if (!is_continuation_byte(static_cast<uint8_t>(text[offset + i]))) {
      if (next_offset) *next_offset = offset + 1;
      return 0xFFFDu;
    }
  }
  if (next_offset) *next_offset = offset + len;
  if (len == 1) return b0;
  if (len == 2) {
    return ((static_cast<uint32_t>(b0 & 0x1Fu) << 6) |
            static_cast<uint32_t>(static_cast<uint8_t>(text[offset + 1]) & 0x3Fu));
  }
  if (len == 3) {
    return ((static_cast<uint32_t>(b0 & 0x0Fu) << 12) |
            (static_cast<uint32_t>(static_cast<uint8_t>(text[offset + 1]) & 0x3Fu) << 6) |
            static_cast<uint32_t>(static_cast<uint8_t>(text[offset + 2]) & 0x3Fu));
  }
  return ((static_cast<uint32_t>(b0 & 0x07u) << 18) |
          (static_cast<uint32_t>(static_cast<uint8_t>(text[offset + 1]) & 0x3Fu) << 12) |
          (static_cast<uint32_t>(static_cast<uint8_t>(text[offset + 2]) & 0x3Fu) << 6) |
          static_cast<uint32_t>(static_cast<uint8_t>(text[offset + 3]) & 0x3Fu));
}

/** @brief Returns true if `utf8` consists of exactly one valid non-empty UTF-8 codepoint. */
[[nodiscard]] constexpr bool is_single_codepoint(std::string_view utf8) noexcept {
  if (utf8.empty()) return false;
  size_t next = 0;
  (void)decode_next(utf8, 0, &next);
  return next == utf8.size();
}

}  // namespace utf8

}  // namespace gridlock::core::editor
