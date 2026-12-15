/**
 * @file CursorJumpHistory.hpp
 * @brief Cross-file cursor jump-list history (`Ctrl+O` back / `Ctrl+I` forward) with nearby-edit coalescing.
 */

#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace gridlock::core::editor {

struct CursorJumpEntry {
  std::string filePath;
  int line = 1;       ///< 1-based line number.
  int column = 0;     ///< 0-based column offset.
  int splitPaneId = 0;  ///< 0 = Primary, 1 = Secondary.

  bool operator==(const CursorJumpEntry& other) const noexcept = default;
};

class CursorJumpHistory {
 public:
  static constexpr size_t kMaxEntries = 200;
  static constexpr int kCoalesceLineRadius = 3;

  /// @brief Records a jump origin, coalescing consecutive nearby locations in the same file.
  void recordJump(CursorJumpEntry entry);

  /// @brief Steps backward (`Ctrl+O`), saving `currentLocation` at the tip if currently at the end.
  [[nodiscard]] std::optional<CursorJumpEntry> jumpBack(const CursorJumpEntry& currentLocation);

  /// @brief Steps forward (`Ctrl+I`) through previously backed-out jump entries.
  [[nodiscard]] std::optional<CursorJumpEntry> jumpForward();

  [[nodiscard]] bool canJumpBack() const noexcept { return m_cursor > 0 && !m_entries.empty(); }
  [[nodiscard]] bool canJumpForward() const noexcept {
    return !m_entries.empty() && m_cursor + 1 < m_entries.size();
  }
  [[nodiscard]] size_t size() const noexcept { return m_entries.size(); }
  [[nodiscard]] size_t currentIndex() const noexcept { return m_cursor; }
  void clear() noexcept {
    m_entries.clear();
    m_cursor = 0;
  }

 private:
  std::vector<CursorJumpEntry> m_entries;
  size_t m_cursor = 0;  ///< Index of the current position in `m_entries` (or `m_entries.size()` when at tip).
};

}  // namespace gridlock::core::editor
