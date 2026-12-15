/**
 * @file CursorJumpHistory.cpp
 * @brief Implementation of cross-file cursor jump-list history (`Ctrl+O` / `Ctrl+I`).
 */

#include "CursorJumpHistory.hpp"

#include <cmath>

namespace gridlock::core::editor {

void CursorJumpHistory::recordJump(CursorJumpEntry entry) {
  if (entry.filePath.empty()) return;

  // Truncate any forward history when recording a new jump from the middle.
  if (m_cursor < m_entries.size()) {
    m_entries.resize(m_cursor);
  }

  // Coalesce consecutive nearby jumps in the same file and pane.
  if (!m_entries.empty()) {
    auto& last = m_entries.back();
    if (last.filePath == entry.filePath && last.splitPaneId == entry.splitPaneId &&
        std::abs(last.line - entry.line) <= kCoalesceLineRadius) {
      last = std::move(entry);
      m_cursor = m_entries.size();
      return;
    }
  }

  m_entries.push_back(std::move(entry));
  if (m_entries.size() > kMaxEntries) {
    m_entries.erase(m_entries.begin());
  }
  m_cursor = m_entries.size();
}

std::optional<CursorJumpEntry> CursorJumpHistory::jumpBack(const CursorJumpEntry& currentLocation) {
  if (m_entries.empty() || m_cursor == 0) return std::nullopt;

  // When stepping back from the tip, save the current location so `Ctrl+I` can return here.
  if (m_cursor == m_entries.size() && !currentLocation.filePath.empty()) {
    const auto& prev = m_entries.back();
    if (prev.filePath != currentLocation.filePath ||
        std::abs(prev.line - currentLocation.line) > 0) {
      m_entries.push_back(currentLocation);
      if (m_entries.size() > kMaxEntries) {
        m_entries.erase(m_entries.begin());
        if (m_cursor > 0) --m_cursor;
      }
    }
  }

  if (m_cursor == 0) return std::nullopt;
  --m_cursor;
  return m_entries[m_cursor];
}

std::optional<CursorJumpEntry> CursorJumpHistory::jumpForward() {
  if (m_entries.empty() || m_cursor + 1 >= m_entries.size()) return std::nullopt;
  ++m_cursor;
  return m_entries[m_cursor];
}

}  // namespace gridlock::core::editor
