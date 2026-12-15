/**
 * @file FoldTree.cpp
 * @brief Pure C++23 (Qt-free) implementation of `FoldRangeEngine` and hierarchical `FoldTree`.
 */

#include "FoldTree.hpp"

#include "StickyScopeResolver.hpp"

#include <algorithm>
#include <cctype>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace gridlock::core::editor {

namespace {
void normalizeAndComputeDepths(std::vector<FoldSpan>* spans) {
  if (!spans || spans->empty()) return;

  std::unordered_map<size_t, FoldSpan> byStart;
  byStart.reserve(spans->size());
  for (const FoldSpan& s : *spans) {
    if (s.end_line <= s.start_line) continue;
    auto it = byStart.find(s.start_line);
    if (it == byStart.end() || s.end_line > it->second.end_line) {
      if (it != byStart.end()) {
        FoldSpan merged = s;
        merged.collapsed = merged.collapsed || it->second.collapsed;
        it->second = merged;
      } else {
        byStart.emplace(s.start_line, s);
      }
    } else if (s.collapsed) {
      it->second.collapsed = true;
    }
  }

  spans->clear();
  spans->reserve(byStart.size());
  for (auto& [_, sp] : byStart) spans->push_back(sp);

  std::sort(spans->begin(), spans->end(), [](const FoldSpan& a, const FoldSpan& b) {
    if (a.start_line != b.start_line) return a.start_line < b.start_line;
    return a.end_line > b.end_line;
  });

  std::vector<size_t> activeEndStack;
  for (FoldSpan& s : *spans) {
    while (!activeEndStack.empty() && activeEndStack.back() < s.start_line) {
      activeEndStack.pop_back();
    }
    s.depth = activeEndStack.size();
    activeEndStack.push_back(s.end_line);
  }
}

}  // namespace

void FoldTree::set_spans(std::vector<FoldSpan> spans) {
  std::unordered_set<size_t> previouslyCollapsed;
  for (const FoldSpan& old : m_spans) {
    if (old.collapsed) previouslyCollapsed.insert(old.start_line);
  }
  for (FoldSpan& s : spans) {
    if (previouslyCollapsed.contains(s.start_line)) {
      s.collapsed = true;
    }
  }
  m_spans = std::move(spans);
  rebuild_depths_and_hidden();
}

void FoldTree::clear() noexcept {
  m_spans.clear();
  m_hiddenIntervals.clear();
  m_hiddenPrefixSums.clear();
  m_totalHiddenLines = 0;
}

const FoldSpan* FoldTree::span_at(size_t start_line) const noexcept {
  const auto it = std::lower_bound(
      m_spans.begin(), m_spans.end(), start_line,
      [](const FoldSpan& s, size_t ln) { return s.start_line < ln; });
  if (it != m_spans.end() && it->start_line == start_line) return &(*it);
  return nullptr;
}

bool FoldTree::is_collapsed(size_t start_line) const noexcept {
  const FoldSpan* s = span_at(start_line);
  return s != nullptr && s->collapsed;
}

size_t FoldTree::collapsed_line_count(size_t start_line) const noexcept {
  const FoldSpan* s = span_at(start_line);
  if (!s || !s->collapsed || s->end_line <= s->start_line) return 0;
  return s->end_line - s->start_line;
}

bool FoldTree::is_line_hidden(size_t line) const noexcept {
  if (m_hiddenIntervals.empty()) return false;
  const auto it = std::upper_bound(
      m_hiddenIntervals.begin(), m_hiddenIntervals.end(), line,
      [](size_t ln, const std::pair<size_t, size_t>& iv) { return ln < iv.first; });
  if (it == m_hiddenIntervals.begin()) return false;
  const auto prev = std::prev(it);
  return line >= prev->first && line <= prev->second;
}

size_t FoldTree::visible_header_for_line(size_t line) const noexcept {
  if (m_hiddenIntervals.empty()) return line;
  const auto it = std::upper_bound(
      m_hiddenIntervals.begin(), m_hiddenIntervals.end(), line,
      [](size_t ln, const std::pair<size_t, size_t>& iv) { return ln < iv.first; });
  if (it == m_hiddenIntervals.begin()) return line;
  const auto prev = std::prev(it);
  if (line >= prev->first && line <= prev->second) {
    return prev->first > 0 ? (prev->first - 1) : 0;
  }
  return line;
}

size_t FoldTree::hidden_lines_before(size_t line) const noexcept {
  if (m_hiddenIntervals.empty() || line == 0) return 0;
  const auto it = std::upper_bound(
      m_hiddenIntervals.begin(), m_hiddenIntervals.end(), line,
      [](size_t ln, const std::pair<size_t, size_t>& iv) { return ln < iv.first; });
  if (it == m_hiddenIntervals.begin()) return 0;
  const size_t idx = static_cast<size_t>(std::distance(m_hiddenIntervals.begin(), it) - 1);
  const size_t priorSum = (idx > 0) ? m_hiddenPrefixSums[idx - 1] : 0;
  const auto& iv = m_hiddenIntervals[idx];
  if (line > iv.second) {
    return priorSum + (iv.second - iv.first + 1);
  }
  return priorSum + (line - iv.first);
}

size_t FoldTree::nth_visible_buffer_line(size_t visible_index,
                                         size_t total_buffer_lines) const noexcept {
  if (total_buffer_lines == 0) return 0;
  if (m_hiddenIntervals.empty()) {
    return (std::min)(visible_index, total_buffer_lines - 1);
  }
  const size_t maxVisible =
      (total_buffer_lines > m_totalHiddenLines) ? (total_buffer_lines - m_totalHiddenLines) : 1;
  const size_t clampedVis = (std::min)(visible_index, maxVisible - 1);

  size_t hiddenAccum = 0;
  for (const auto& [hStart, hEnd] : m_hiddenIntervals) {
    const size_t candLine = clampedVis + hiddenAccum;
    if (candLine < hStart) {
      return (std::min)(candLine, total_buffer_lines - 1);
    }
    hiddenAccum += (hEnd - hStart + 1);
  }
  return (std::min)(clampedVis + hiddenAccum, total_buffer_lines - 1);
}

size_t FoldTree::step_visible_line(size_t line,
                                   int direction,
                                   size_t count,
                                   size_t total_buffer_lines) const noexcept {
  if (total_buffer_lines == 0) return 0;
  const size_t cur = visible_header_for_line((std::min)(line, total_buffer_lines - 1));
  if (count == 0 || direction == 0) return cur;

  const size_t curVisIdx = cur - hidden_lines_before(cur);
  const size_t maxVisCount =
      (total_buffer_lines > m_totalHiddenLines) ? (total_buffer_lines - m_totalHiddenLines) : 1;
  if (direction > 0) {
    const size_t targetVis = (std::min)(curVisIdx + count, maxVisCount - 1);
    return nth_visible_buffer_line(targetVis, total_buffer_lines);
  }
  const size_t targetVis = (curVisIdx > count) ? (curVisIdx - count) : 0;
  return nth_visible_buffer_line(targetVis, total_buffer_lines);
}

std::optional<size_t> FoldTree::close_fold_at(size_t line, bool recursive) {
  if (m_spans.empty()) return std::nullopt;

  if (recursive) {
    size_t outerIdx = m_spans.size();
    for (size_t i = 0; i < m_spans.size(); ++i) {
      if (m_spans[i].start_line <= line && line <= m_spans[i].end_line) {
        outerIdx = i;
        break;
      }
    }
    if (outerIdx >= m_spans.size()) return std::nullopt;
    const size_t sLn = m_spans[outerIdx].start_line;
    const size_t eLn = m_spans[outerIdx].end_line;
    bool changed = false;
    for (size_t i = outerIdx; i < m_spans.size() && m_spans[i].start_line <= eLn; ++i) {
      if (m_spans[i].end_line <= eLn && !m_spans[i].collapsed) {
        m_spans[i].collapsed = true;
        changed = true;
      }
    }
    if (changed) rebuild_hidden_intervals();
    return sLn;
  }

  size_t bestIdx = m_spans.size();
  size_t bestLen = (std::numeric_limits<size_t>::max)();
  for (size_t i = 0; i < m_spans.size(); ++i) {
    const auto& s = m_spans[i];
    if (s.start_line == line && !s.collapsed) {
      bestIdx = i;
      break;
    }
    if (s.start_line <= line && line <= s.end_line && !s.collapsed) {
      const size_t len = s.end_line - s.start_line;
      if (len <= bestLen) {
        bestLen = len;
        bestIdx = i;
      }
    }
  }
  if (bestIdx >= m_spans.size()) return std::nullopt;
  m_spans[bestIdx].collapsed = true;
  rebuild_hidden_intervals();
  return m_spans[bestIdx].start_line;
}

bool FoldTree::open_fold_at(size_t line, bool recursive) {
  if (m_spans.empty()) return false;

  if (recursive) {
    size_t outerIdx = m_spans.size();
    for (size_t i = 0; i < m_spans.size(); ++i) {
      if (m_spans[i].start_line <= line && line <= m_spans[i].end_line) {
        outerIdx = i;
        break;
      }
    }
    if (outerIdx >= m_spans.size()) return false;
    const size_t eLn = m_spans[outerIdx].end_line;
    bool changed = false;
    for (size_t i = outerIdx; i < m_spans.size() && m_spans[i].start_line <= eLn; ++i) {
      if (m_spans[i].end_line <= eLn && m_spans[i].collapsed) {
        m_spans[i].collapsed = false;
        changed = true;
      }
    }
    if (changed) rebuild_hidden_intervals();
    return changed;
  }

  for (size_t i = 0; i < m_spans.size(); ++i) {
    if (m_spans[i].collapsed && m_spans[i].start_line <= line && line <= m_spans[i].end_line) {
      m_spans[i].collapsed = false;
      rebuild_hidden_intervals();
      return true;
    }
  }
  return false;
}

std::optional<size_t> FoldTree::toggle_fold_at(size_t line, bool recursive) {
  if (m_spans.empty()) return std::nullopt;

  for (size_t i = 0; i < m_spans.size(); ++i) {
    if (m_spans[i].collapsed && m_spans[i].start_line <= line && line <= m_spans[i].end_line) {
      const size_t header = m_spans[i].start_line;
      (void)open_fold_at(line, recursive);
      return header;
    }
  }
  return close_fold_at(line, recursive);
}

bool FoldTree::close_all() {
  bool changed = false;
  for (FoldSpan& s : m_spans) {
    if (!s.collapsed) {
      s.collapsed = true;
      changed = true;
    }
  }
  if (changed) rebuild_hidden_intervals();
  return changed;
}

bool FoldTree::open_all() {
  bool changed = false;
  for (FoldSpan& s : m_spans) {
    if (s.collapsed) {
      s.collapsed = false;
      changed = true;
    }
  }
  if (changed) rebuild_hidden_intervals();
  return changed;
}

bool FoldTree::unfold_containing_line(size_t line) {
  if (m_hiddenIntervals.empty()) return false;
  bool changed = false;
  for (FoldSpan& s : m_spans) {
    if (s.collapsed && s.start_line < line && line <= s.end_line) {
      s.collapsed = false;
      changed = true;
    }
  }
  if (changed) rebuild_hidden_intervals();
  return changed;
}

std::optional<size_t> FoldTree::next_visible_fold_start(size_t after_line) const noexcept {
  for (const FoldSpan& s : m_spans) {
    if (s.start_line > after_line && !is_line_hidden(s.start_line)) {
      return s.start_line;
    }
  }
  return std::nullopt;
}

std::optional<size_t> FoldTree::prev_visible_fold_start(size_t before_line) const noexcept {
  for (auto it = m_spans.rbegin(); it != m_spans.rend(); ++it) {
    if (it->start_line < before_line && !is_line_hidden(it->start_line)) {
      return it->start_line;
    }
  }
  return std::nullopt;
}

void FoldTree::apply_edit(size_t start_line, size_t old_end_line, size_t new_end_line) {
  if (m_spans.empty()) return;
  const int64_t delta =
      static_cast<int64_t>(new_end_line) - static_cast<int64_t>(old_end_line);
  if (delta == 0 && start_line == old_end_line) return;

  std::vector<FoldSpan> updated;
  updated.reserve(m_spans.size());
  for (FoldSpan s : m_spans) {
    if (s.end_line < start_line) {
      updated.push_back(s);
    } else if (s.start_line > old_end_line) {
      const int64_t ns = static_cast<int64_t>(s.start_line) + delta;
      const int64_t ne = static_cast<int64_t>(s.end_line) + delta;
      if (ns >= 0 && ne > ns) {
        s.start_line = static_cast<size_t>(ns);
        s.end_line = static_cast<size_t>(ne);
        updated.push_back(s);
      }
    } else if (s.start_line <= start_line && s.end_line >= old_end_line) {
      const int64_t ne = static_cast<int64_t>(s.end_line) + delta;
      if (ne > static_cast<int64_t>(s.start_line)) {
        s.end_line = static_cast<size_t>(ne);
        updated.push_back(s);
      }
    }
  }
  m_spans = std::move(updated);
  rebuild_depths_and_hidden();
}

void FoldTree::rebuild_depths_and_hidden() {
  normalizeAndComputeDepths(&m_spans);
  rebuild_hidden_intervals();
}

void FoldTree::rebuild_hidden_intervals() {
  m_hiddenIntervals.clear();
  m_hiddenPrefixSums.clear();
  m_totalHiddenLines = 0;

  for (const FoldSpan& s : m_spans) {
    if (!s.collapsed || s.end_line <= s.start_line) continue;
    const size_t hStart = s.start_line + 1;
    const size_t hEnd = s.end_line;
    if (!m_hiddenIntervals.empty() && hStart <= m_hiddenIntervals.back().second + 1) {
      m_hiddenIntervals.back().second = (std::max)(m_hiddenIntervals.back().second, hEnd);
    } else {
      m_hiddenIntervals.emplace_back(hStart, hEnd);
    }
  }

  m_hiddenPrefixSums.reserve(m_hiddenIntervals.size());
  size_t running = 0;
  for (const auto& [hStart, hEnd] : m_hiddenIntervals) {
    running += (hEnd - hStart + 1);
    m_hiddenPrefixSums.push_back(running);
  }
  m_totalHiddenLines = running;
}

}  // namespace gridlock::core::editor
