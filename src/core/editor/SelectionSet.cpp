/**
 * @file SelectionSet.cpp
 * @brief Sorted, automatically merged multi-cursor selection container and UTF-8 navigation engine.
 */

#include "SelectionSet.hpp"
#include "AstOutline.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace gridlock::core::editor {

namespace {

enum class CharCategory : uint8_t {
  Whitespace = 0,
  Word = 1,
  Punctuation = 2,
};

[[nodiscard]] bool is_word_codepoint(uint32_t cp) noexcept {
  return (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') || (cp >= '0' && cp <= '9') ||
         cp == '_' || cp >= 0x80u;
}

[[nodiscard]] CharCategory classify_codepoint(uint32_t cp) noexcept {
  if (cp == ' ' || cp == '\t' || cp == '\r' || cp == '\n') {
    return CharCategory::Whitespace;
  }
  if (is_word_codepoint(cp)) {
    return CharCategory::Word;
  }
  return CharCategory::Punctuation;
}

[[nodiscard]] uint32_t codepoint_at(const PieceTable& table, size_t offset) {
  if (offset >= table.byte_length()) return 0;
  const std::string sub = table.slice(offset, 4);
  size_t unused = 0;
  return utf8::decode_next(sub, 0, &unused);
}

[[nodiscard]] bool should_merge(const SelectionRange& a, const SelectionRange& b) noexcept {
  if (a.is_caret() && b.is_caret()) {
    return a.start_byte() == b.start_byte();
  }
  if (a.is_caret() || b.is_caret()) {
    return b.start_byte() <= a.end_byte();
  }
  return b.start_byte() < a.end_byte();
}

}  // namespace

SelectionSet::SelectionSet() : m_ranges{SelectionRange::caret(0)}, m_primaryIndex(0) {}

SelectionSet::SelectionSet(SelectionRange single) : m_ranges{single}, m_primaryIndex(0) {}

void SelectionSet::set_single(SelectionRange range) {
  m_ranges.assign(1, range);
  m_primaryIndex = 0;
  m_astHistory.clear();
}

void SelectionSet::set_ranges(std::vector<SelectionRange> ranges, size_t primary_idx) {
  if (ranges.empty()) {
    set_single(SelectionRange::caret(0));
    return;
  }
  m_primaryIndex = std::min(primary_idx, ranges.size() - 1);
  m_ranges = std::move(ranges);
  m_astHistory.clear();
  normalize();
}

void SelectionSet::add_cursor(size_t byte_offset) {
  add_selection(SelectionRange::caret(byte_offset));
}

void SelectionSet::add_selection(SelectionRange range) {
  m_ranges.push_back(range);
  m_primaryIndex = m_ranges.size() - 1;
  normalize();
}

void SelectionSet::clear_secondary() {
  const SelectionRange prim = primary();
  m_ranges.assign(1, prim);
  m_primaryIndex = 0;
}

void SelectionSet::clamp_to_buffer(const PieceTable& table) {
  for (auto& r : m_ranges) {
    r.anchor_byte = table.clamp_to_char_boundary_left(std::min(r.anchor_byte, table.byte_length()));
    r.active_byte = table.clamp_to_char_boundary_left(std::min(r.active_byte, table.byte_length()));
  }
  normalize();
}

void SelectionSet::move_left(const PieceTable& table, bool extend) {
  for (auto& r : m_ranges) {
    r.preferred_visual_col.reset();
    if (!extend && !r.is_caret()) {
      r = SelectionRange::caret(r.start_byte());
    } else {
      const size_t prev = table.prev_codepoint_offset(r.active_byte);
      r.active_byte = prev;
      if (!extend) {
        r.anchor_byte = prev;
      }
    }
  }
  normalize();
}

void SelectionSet::move_right(const PieceTable& table, bool extend) {
  for (auto& r : m_ranges) {
    r.preferred_visual_col.reset();
    if (!extend && !r.is_caret()) {
      r = SelectionRange::caret(r.end_byte());
    } else {
      const size_t next = table.next_codepoint_offset(r.active_byte);
      r.active_byte = next;
      if (!extend) {
        r.anchor_byte = next;
      }
    }
  }
  normalize();
}

void SelectionSet::move_up(const PieceTable& table, bool extend, size_t tab_width) {
  for (auto& r : m_ranges) {
    const size_t base = (!extend && !r.is_caret()) ? r.start_byte() : r.active_byte;
    const TextPoint pt = table.offset_to_point(base);
    const size_t vis_col =
        (!extend && !r.is_caret())
            ? table.visual_column(pt.line, pt.column, tab_width)
            : r.preferred_visual_col.value_or(table.visual_column(pt.line, pt.column, tab_width));

    size_t next_pos = 0;
    if (pt.line > 0) {
      const size_t target_line = pt.line - 1;
      const size_t target_col = table.byte_col_for_visual_column(target_line, vis_col, tab_width);
      next_pos = table.line_range(target_line).start_byte + target_col;
    }
    r.active_byte = next_pos;
    if (!extend) {
      r.anchor_byte = next_pos;
    }
    r.preferred_visual_col = vis_col;
  }
  normalize();
}

void SelectionSet::move_down(const PieceTable& table, bool extend, size_t tab_width) {
  for (auto& r : m_ranges) {
    const size_t base = (!extend && !r.is_caret()) ? r.end_byte() : r.active_byte;
    const TextPoint pt = table.offset_to_point(base);
    const size_t vis_col =
        (!extend && !r.is_caret())
            ? table.visual_column(pt.line, pt.column, tab_width)
            : r.preferred_visual_col.value_or(table.visual_column(pt.line, pt.column, tab_width));

    size_t next_pos = table.byte_length();
    if (pt.line + 1 < table.line_count()) {
      const size_t target_line = pt.line + 1;
      const size_t target_col = table.byte_col_for_visual_column(target_line, vis_col, tab_width);
      next_pos = table.line_range(target_line).start_byte + target_col;
    }
    r.active_byte = next_pos;
    if (!extend) {
      r.anchor_byte = next_pos;
    }
    r.preferred_visual_col = vis_col;
  }
  normalize();
}

void SelectionSet::move_word_left(const PieceTable& table, bool extend) {
  for (auto& r : m_ranges) {
    r.preferred_visual_col.reset();
    size_t pos = r.active_byte;
    while (pos > 0) {
      const size_t prev = table.prev_codepoint_offset(pos);
      if (classify_codepoint(codepoint_at(table, prev)) != CharCategory::Whitespace) {
        break;
      }
      pos = prev;
    }
    if (pos > 0) {
      const size_t first_prev = table.prev_codepoint_offset(pos);
      const CharCategory target_cat = classify_codepoint(codepoint_at(table, first_prev));
      pos = first_prev;
      while (pos > 0) {
        const size_t prev = table.prev_codepoint_offset(pos);
        if (classify_codepoint(codepoint_at(table, prev)) != target_cat) {
          break;
        }
        pos = prev;
      }
    }
    r.active_byte = pos;
    if (!extend) {
      r.anchor_byte = pos;
    }
  }
  normalize();
}

void SelectionSet::move_word_right(const PieceTable& table, bool extend) {
  const size_t len = table.byte_length();
  for (auto& r : m_ranges) {
    r.preferred_visual_col.reset();
    size_t pos = r.active_byte;
    while (pos < len && classify_codepoint(codepoint_at(table, pos)) == CharCategory::Whitespace) {
      pos = table.next_codepoint_offset(pos);
    }
    if (pos < len) {
      const CharCategory target_cat = classify_codepoint(codepoint_at(table, pos));
      while (pos < len && classify_codepoint(codepoint_at(table, pos)) == target_cat) {
        pos = table.next_codepoint_offset(pos);
      }
    }
    r.active_byte = pos;
    if (!extend) {
      r.anchor_byte = pos;
    }
  }
  normalize();
}

void SelectionSet::move_line_start(const PieceTable& table, bool extend) {
  for (auto& r : m_ranges) {
    r.preferred_visual_col.reset();
    const TextPoint pt = table.offset_to_point(r.active_byte);
    const size_t line_start = table.line_range(pt.line).start_byte;
    r.active_byte = line_start;
    if (!extend) {
      r.anchor_byte = line_start;
    }
  }
  normalize();
}

void SelectionSet::move_line_end(const PieceTable& table, bool extend) {
  for (auto& r : m_ranges) {
    r.preferred_visual_col.reset();
    const TextPoint pt = table.offset_to_point(r.active_byte);
    const size_t line_end = table.line_range(pt.line).content_end_byte;
    r.active_byte = line_end;
    if (!extend) {
      r.anchor_byte = line_end;
    }
  }
  normalize();
}

void SelectionSet::select_all(const PieceTable& table) {
  set_single(SelectionRange{0, table.byte_length(), std::nullopt});
}

bool SelectionSet::add_next_occurrence(const PieceTable& table) {
  const SelectionRange prim = primary();
  const size_t total_len = table.byte_length();
  if (total_len == 0) return false;

  if (prim.is_caret()) {
    const size_t pos = std::min(prim.active_byte, total_len);
    const bool right_is_word = (pos < total_len) && is_word_codepoint(codepoint_at(table, pos));
    bool left_is_word = false;
    if (pos > 0) {
      const size_t prev = table.prev_codepoint_offset(pos);
      left_is_word = is_word_codepoint(codepoint_at(table, prev));
    }
    if (!right_is_word && !left_is_word) {
      return false;
    }
    size_t word_start = pos;
    while (word_start > 0) {
      const size_t prev = table.prev_codepoint_offset(word_start);
      if (!is_word_codepoint(codepoint_at(table, prev))) break;
      word_start = prev;
    }
    size_t word_end = pos;
    while (word_end < total_len && is_word_codepoint(codepoint_at(table, word_end))) {
      word_end = table.next_codepoint_offset(word_end);
    }
    if (word_end <= word_start) return false;
    m_ranges[m_primaryIndex] = SelectionRange{word_start, word_end, std::nullopt};
    normalize();
    return true;
  }

  const std::string needle = table.slice(prim.start_byte(), prim.byte_length());
  if (needle.empty()) return false;
  const std::string haystack = table.text();

  auto find_unselected_in = [&](size_t search_from, size_t search_limit) -> std::optional<size_t> {
    size_t cur = search_from;
    while (cur + needle.size() <= search_limit) {
      const size_t match = haystack.find(needle, cur);
      if (match == std::string::npos || match + needle.size() > search_limit) {
        return std::nullopt;
      }
      const size_t match_end = match + needle.size();
      bool overlaps_existing = false;
      size_t skip_to = match + 1;
      for (const auto& existing : m_ranges) {
        if (!existing.is_caret() && match < existing.end_byte() &&
            existing.start_byte() < match_end) {
          overlaps_existing = true;
          skip_to = std::max(skip_to, existing.end_byte());
        }
      }
      if (!overlaps_existing) {
        return match;
      }
      cur = skip_to;
    }
    return std::nullopt;
  };

  std::optional<size_t> found = find_unselected_in(prim.end_byte(), haystack.size());
  if (!found.has_value()) {
    found = find_unselected_in(0, prim.start_byte());
  }
  if (!found.has_value()) {
    return false;
  }
  add_selection(SelectionRange{*found, *found + needle.size(), std::nullopt});
  return true;
}

bool SelectionSet::expand_ast_selection(const PieceTable& table) {
  if (table.byte_length() == 0 || m_ranges.empty()) return false;

  std::vector<SelectionRange> expanded = m_ranges;
  bool anyChanged = false;
  for (auto& r : expanded) {
    const size_t probe = r.is_caret() ? r.active_byte : r.start_byte();
    const auto chain = ast_ancestors_at_byte_offset(table, probe);
    for (const auto& cand : chain) {
      if (cand.start_byte <= r.start_byte() && cand.end_byte >= r.end_byte() &&
          (cand.end_byte - cand.start_byte) > r.byte_length()) {
        r = SelectionRange{cand.start_byte, cand.end_byte, std::nullopt};
        anyChanged = true;
        break;
      }
    }
  }
  if (!anyChanged) return false;

  m_astHistory.push_back(AstSnapshot{m_ranges, m_primaryIndex});
  m_ranges = std::move(expanded);
  normalize();
  return true;
}

bool SelectionSet::shrink_ast_selection() {
  if (m_astHistory.empty()) return false;
  AstSnapshot snap = std::move(m_astHistory.back());
  m_astHistory.pop_back();
  m_ranges = std::move(snap.ranges);
  m_primaryIndex = std::min(snap.primary_index, m_ranges.empty() ? 0 : m_ranges.size() - 1);
  normalize();
  return true;
}

void SelectionSet::normalize() {
  if (m_ranges.empty()) {
    m_ranges.push_back(SelectionRange::caret(0));
    m_primaryIndex = 0;
    return;
  }
  m_primaryIndex = std::min(m_primaryIndex, m_ranges.size() - 1);

  struct TaggedRange {
    SelectionRange range;
    bool is_primary = false;
    size_t order = 0;
  };
  std::vector<TaggedRange> tagged;
  tagged.reserve(m_ranges.size());
  for (size_t i = 0; i < m_ranges.size(); ++i) {
    tagged.push_back(TaggedRange{m_ranges[i], i == m_primaryIndex, i});
  }

  std::sort(tagged.begin(), tagged.end(), [](const TaggedRange& a, const TaggedRange& b) {
    if (a.range.start_byte() != b.range.start_byte()) {
      return a.range.start_byte() < b.range.start_byte();
    }
    if (a.range.end_byte() != b.range.end_byte()) {
      return a.range.end_byte() < b.range.end_byte();
    }
    return a.order < b.order;
  });

  std::vector<TaggedRange> merged;
  merged.reserve(tagged.size());
  for (const auto& item : tagged) {
    if (merged.empty() || !should_merge(merged.back().range, item.range)) {
      merged.push_back(item);
      continue;
    }
    auto& prev = merged.back();
    const size_t new_start = std::min(prev.range.start_byte(), item.range.start_byte());
    const size_t new_end = std::max(prev.range.end_byte(), item.range.end_byte());
    const SelectionRange& dominant =
        item.is_primary
            ? item.range
            : (prev.is_primary ? prev.range : (!item.range.is_caret() ? item.range : prev.range));
    const bool rev = dominant.is_reversed();
    prev.range.anchor_byte = rev ? new_end : new_start;
    prev.range.active_byte = rev ? new_start : new_end;
    prev.range.preferred_visual_col = dominant.preferred_visual_col;
    prev.is_primary = prev.is_primary || item.is_primary;
  }

  m_ranges.clear();
  m_ranges.reserve(merged.size());
  m_primaryIndex = 0;
  for (size_t i = 0; i < merged.size(); ++i) {
    if (merged[i].is_primary) {
      m_primaryIndex = i;
    }
    m_ranges.push_back(merged[i].range);
  }
}

}  // namespace gridlock::core::editor
