/**
 * @file VimMotionEngine.cpp
 * @brief Pure C++23 UTF-8 Vim motion evaluator over `PieceTable`.
 */

#include "VimMotionEngine.hpp"

#include <algorithm>
#include <vector>

namespace gridlock::core::editor {

namespace {

[[nodiscard]] bool is_word_cp(uint32_t cp) noexcept {
  return (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') ||
         (cp >= '0' && cp <= '9') || cp == '_' || cp >= 0x80u;
}

[[nodiscard]] bool is_space_cp(uint32_t cp) noexcept {
  return cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r';
}

[[nodiscard]] int cp_class(uint32_t cp, bool big_word) noexcept {
  if (is_space_cp(cp)) return 0;
  if (big_word) return 1;
  return is_word_cp(cp) ? 1 : 2;
}

[[nodiscard]] uint32_t decode_cp_at(const PieceTable& table, size_t offset, size_t* out_next = nullptr) {
  if (offset >= table.byte_length()) {
    if (out_next) *out_next = table.byte_length();
    return 0;
  }
  const std::string sub = table.slice(offset, 4);
  size_t rel_next = 0;
  const uint32_t cp = utf8::decode_next(sub, 0, &rel_next);
  if (out_next) *out_next = offset + std::max<size_t>(1, rel_next);
  return cp;
}

[[nodiscard]] size_t last_valid_doc_cp(const PieceTable& table) {
  if (table.empty()) return 0;
  return table.prev_codepoint_offset(table.byte_length());
}

[[nodiscard]] bool is_blank_line(const PieceTable& table, size_t line) {
  const std::string txt = table.line_text(line);
  for (char ch : txt) {
    if (ch != ' ' && ch != '\t' && ch != '\r') return false;
  }
  return true;
}

struct LineCp {
  size_t byte_off = 0;
  uint32_t cp = 0;
};

[[nodiscard]] std::vector<LineCp> decode_line_cps(const PieceTable& table, const LineRange& lr) {
  std::vector<LineCp> out;
  if (lr.content_end_byte <= lr.start_byte) return out;
  const std::string text = table.slice(lr.start_byte, lr.content_end_byte - lr.start_byte);
  size_t pos = 0;
  while (pos < text.size()) {
    size_t next = pos;
    const uint32_t cp = utf8::decode_next(text, pos, &next);
    if (next <= pos) next = pos + 1;
    out.push_back({lr.start_byte + pos, cp});
    pos = next;
  }
  return out;
}

}  // namespace

size_t VimMotionEngine::clamp_normal_cursor_on_line(const PieceTable& table, size_t byte_offset) {
  const size_t clamped_doc = (std::min)(byte_offset, table.byte_length());
  const TextPoint pt = table.offset_to_point(clamped_doc);
  const LineRange lr = table.line_range(pt.line);
  if (lr.content_end_byte <= lr.start_byte) return lr.start_byte;
  const size_t last_cp = (std::max)(lr.start_byte, table.prev_codepoint_offset(lr.content_end_byte));
  return table.clamp_to_char_boundary_left(std::clamp(clamped_doc, lr.start_byte, last_cp));
}

size_t VimMotionEngine::first_non_blank_on_line(const PieceTable& table, size_t line) {
  if (table.line_count() == 0) return 0;
  const size_t ln = (std::min)(line, table.line_count() - 1);
  const LineRange lr = table.line_range(ln);
  if (lr.content_end_byte <= lr.start_byte) return lr.start_byte;
  const std::string txt = table.slice(lr.start_byte, lr.content_end_byte - lr.start_byte);
  size_t rel = 0;
  while (rel < txt.size() && (txt[rel] == ' ' || txt[rel] == '\t')) ++rel;
  if (rel >= txt.size()) return clamp_normal_cursor_on_line(table, lr.content_end_byte);
  return lr.start_byte + rel;
}

VimMotionSpan VimMotionEngine::motion_h(const PieceTable& table, size_t cursor_byte, size_t count) {
  size_t pos = clamp_normal_cursor_on_line(table, cursor_byte);
  const LineRange lr = table.line_range(table.offset_to_point(pos).line);
  const size_t n = std::max<size_t>(1, count);
  for (size_t i = 0; i < n && pos > lr.start_byte; ++i) {
    pos = (std::max)(lr.start_byte, table.prev_codepoint_offset(pos));
  }
  return VimMotionSpan::exclusive(pos);
}

VimMotionSpan VimMotionEngine::motion_l(const PieceTable& table, size_t cursor_byte, size_t count) {
  size_t pos = clamp_normal_cursor_on_line(table, cursor_byte);
  const LineRange lr = table.line_range(table.offset_to_point(pos).line);
  if (lr.content_end_byte <= lr.start_byte) return VimMotionSpan::exclusive(lr.start_byte);
  const size_t last_cp = (std::max)(lr.start_byte, table.prev_codepoint_offset(lr.content_end_byte));
  const size_t n = std::max<size_t>(1, count);
  for (size_t i = 0; i < n && pos < last_cp; ++i) {
    pos = (std::min)(last_cp, table.next_codepoint_offset(pos));
  }
  return VimMotionSpan::exclusive(pos);
}

VimMotionSpan VimMotionEngine::motion_j(const PieceTable& table, size_t cursor_byte, size_t count,
                                        std::optional<size_t> preferred_visual_col,
                                        size_t tab_width) {
  const size_t cur = clamp_normal_cursor_on_line(table, cursor_byte);
  const TextPoint pt = table.offset_to_point(cur);
  const size_t vis_col = preferred_visual_col.value_or(table.visual_column(pt.line, pt.column, tab_width));
  const size_t max_ln = table.line_count() > 0 ? (table.line_count() - 1) : 0;
  const size_t dst_ln = (std::min)(pt.line + std::max<size_t>(1, count), max_ln);
  const size_t dst_col = table.byte_col_for_visual_column(dst_ln, vis_col, tab_width);
  const size_t dst_byte = clamp_normal_cursor_on_line(table, table.line_range(dst_ln).start_byte + dst_col);
  return VimMotionSpan::linewise_at(dst_byte);
}

VimMotionSpan VimMotionEngine::motion_k(const PieceTable& table, size_t cursor_byte, size_t count,
                                        std::optional<size_t> preferred_visual_col,
                                        size_t tab_width) {
  const size_t cur = clamp_normal_cursor_on_line(table, cursor_byte);
  const TextPoint pt = table.offset_to_point(cur);
  const size_t vis_col = preferred_visual_col.value_or(table.visual_column(pt.line, pt.column, tab_width));
  const size_t step = std::max<size_t>(1, count);
  const size_t dst_ln = (pt.line > step) ? (pt.line - step) : 0;
  const size_t dst_col = table.byte_col_for_visual_column(dst_ln, vis_col, tab_width);
  const size_t dst_byte = clamp_normal_cursor_on_line(table, table.line_range(dst_ln).start_byte + dst_col);
  return VimMotionSpan::linewise_at(dst_byte);
}

VimMotionSpan VimMotionEngine::motion_w(const PieceTable& table, size_t cursor_byte, size_t count,
                                        bool big_word) {
  if (table.empty()) return VimMotionSpan::exclusive(0);
  size_t pos = (std::min)(cursor_byte, table.byte_length() - 1);
  pos = table.clamp_to_char_boundary_left(pos);
  const size_t total = table.byte_length();
  const size_t n = std::max<size_t>(1, count);

  for (size_t step = 0; step < n && pos < total; ++step) {
    size_t next = pos;
    const int start_cls = cp_class(decode_cp_at(table, pos, &next), big_word);
    if (start_cls != 0) {
      while (pos < total) {
        size_t nxt = pos;
        const uint32_t cp = decode_cp_at(table, pos, &nxt);
        if (cp_class(cp, big_word) != start_cls) break;
        pos = nxt;
      }
    }
    while (pos < total) {
      size_t nxt = pos;
      const uint32_t cp = decode_cp_at(table, pos, &nxt);
      if (cp_class(cp, big_word) != 0) break;
      pos = nxt;
    }
  }
  if (pos >= total) pos = last_valid_doc_cp(table);
  return VimMotionSpan::exclusive(clamp_normal_cursor_on_line(table, pos));
}

VimMotionSpan VimMotionEngine::motion_b(const PieceTable& table, size_t cursor_byte, size_t count,
                                        bool big_word) {
  if (table.empty()) return VimMotionSpan::exclusive(0);
  size_t pos = (std::min)(cursor_byte, table.byte_length());
  pos = table.clamp_to_char_boundary_left(pos);
  const size_t n = std::max<size_t>(1, count);

  for (size_t step = 0; step < n && pos > 0; ++step) {
    pos = table.prev_codepoint_offset(pos);
    while (pos > 0 && cp_class(decode_cp_at(table, pos), big_word) == 0) {
      pos = table.prev_codepoint_offset(pos);
    }
    const int target_cls = cp_class(decode_cp_at(table, pos), big_word);
    if (target_cls != 0) {
      while (pos > 0) {
        const size_t prev = table.prev_codepoint_offset(pos);
        if (cp_class(decode_cp_at(table, prev), big_word) != target_cls) break;
        pos = prev;
      }
    }
  }
  return VimMotionSpan::exclusive(clamp_normal_cursor_on_line(table, pos));
}

VimMotionSpan VimMotionEngine::motion_e(const PieceTable& table, size_t cursor_byte, size_t count,
                                        bool big_word) {
  if (table.empty()) return VimMotionSpan::inclusive_at(0);
  size_t pos = (std::min)(cursor_byte, table.byte_length() - 1);
  pos = table.clamp_to_char_boundary_left(pos);
  const size_t total = table.byte_length();
  const size_t n = std::max<size_t>(1, count);

  for (size_t step = 0; step < n; ++step) {
    const size_t stepped = table.next_codepoint_offset(pos);
    if (stepped >= total) {
      pos = last_valid_doc_cp(table);
      break;
    }
    pos = stepped;
    while (pos < total && cp_class(decode_cp_at(table, pos), big_word) == 0) {
      pos = table.next_codepoint_offset(pos);
    }
    if (pos >= total) {
      pos = last_valid_doc_cp(table);
      break;
    }
    const int target_cls = cp_class(decode_cp_at(table, pos), big_word);
    while (true) {
      const size_t nxt = table.next_codepoint_offset(pos);
      if (nxt >= total || cp_class(decode_cp_at(table, nxt), big_word) != target_cls) break;
      pos = nxt;
    }
  }
  return VimMotionSpan::inclusive_at(clamp_normal_cursor_on_line(table, pos));
}

VimMotionSpan VimMotionEngine::motion_line_zero(const PieceTable& table, size_t cursor_byte) {
  const TextPoint pt = table.offset_to_point((std::min)(cursor_byte, table.byte_length()));
  return VimMotionSpan::exclusive(table.line_range(pt.line).start_byte);
}

VimMotionSpan VimMotionEngine::motion_first_non_blank(const PieceTable& table, size_t cursor_byte) {
  const TextPoint pt = table.offset_to_point((std::min)(cursor_byte, table.byte_length()));
  return VimMotionSpan::exclusive(first_non_blank_on_line(table, pt.line));
}

VimMotionSpan VimMotionEngine::motion_line_end(const PieceTable& table, size_t cursor_byte, size_t count) {
  const TextPoint pt = table.offset_to_point((std::min)(cursor_byte, table.byte_length()));
  const size_t extra = (count > 1) ? (count - 1) : 0;
  const size_t max_ln = table.line_count() > 0 ? (table.line_count() - 1) : 0;
  const size_t dst_ln = (std::min)(pt.line + extra, max_ln);
  const LineRange lr = table.line_range(dst_ln);
  return VimMotionSpan::inclusive_at(clamp_normal_cursor_on_line(table, lr.content_end_byte));
}

VimMotionSpan VimMotionEngine::motion_gg(const PieceTable& table, std::optional<size_t> explicit_count) {
  const size_t max_ln = table.line_count() > 0 ? (table.line_count() - 1) : 0;
  const size_t dst_ln = explicit_count.has_value()
                            ? (std::min)(explicit_count.value() > 0 ? explicit_count.value() - 1 : 0, max_ln)
                            : 0;
  return VimMotionSpan::linewise_at(first_non_blank_on_line(table, dst_ln));
}

VimMotionSpan VimMotionEngine::motion_G(const PieceTable& table, std::optional<size_t> explicit_count) {
  const size_t max_ln = table.line_count() > 0 ? (table.line_count() - 1) : 0;
  const size_t dst_ln = explicit_count.has_value()
                            ? (std::min)(explicit_count.value() > 0 ? explicit_count.value() - 1 : 0, max_ln)
                            : max_ln;
  return VimMotionSpan::linewise_at(first_non_blank_on_line(table, dst_ln));
}

VimMotionSpan VimMotionEngine::motion_paragraph_prev(const PieceTable& table, size_t cursor_byte, size_t count) {
  size_t ln = table.offset_to_point((std::min)(cursor_byte, table.byte_length())).line;
  const size_t n = std::max<size_t>(1, count);
  for (size_t i = 0; i < n && ln > 0; ++i) {
    while (ln > 0 && is_blank_line(table, ln)) --ln;
    while (ln > 0 && !is_blank_line(table, ln)) --ln;
  }
  return VimMotionSpan::exclusive(table.line_range(ln).start_byte);
}

VimMotionSpan VimMotionEngine::motion_paragraph_next(const PieceTable& table, size_t cursor_byte, size_t count) {
  const size_t max_ln = table.line_count() > 0 ? (table.line_count() - 1) : 0;
  size_t ln = table.offset_to_point((std::min)(cursor_byte, table.byte_length())).line;
  const size_t n = std::max<size_t>(1, count);
  for (size_t i = 0; i < n && ln < max_ln; ++i) {
    while (ln < max_ln && is_blank_line(table, ln)) ++ln;
    while (ln < max_ln && !is_blank_line(table, ln)) ++ln;
  }
  const LineRange lr = table.line_range(ln);
  const size_t target = (ln == max_ln && !is_blank_line(table, ln))
                            ? clamp_normal_cursor_on_line(table, lr.content_end_byte)
                            : lr.start_byte;
  return VimMotionSpan::exclusive(target);
}

VimMotionSpan VimMotionEngine::motion_match_bracket(const PieceTable& table, size_t cursor_byte) {
  if (table.empty()) return VimMotionSpan::invalid_inclusive(0);
  const size_t start = (std::min)(cursor_byte, table.byte_length() - 1);
  const LineRange lr = table.line_range(table.offset_to_point(start).line);

  size_t bracket_pos = table.byte_length();
  char br = '\0';
  for (size_t p = start; p < lr.content_end_byte; ++p) {
    const char c = table.byte_at(p);
    if (c == '(' || c == ')' || c == '[' || c == ']' || c == '{' || c == '}') {
      bracket_pos = p;
      br = c;
      break;
    }
  }
  if (bracket_pos >= table.byte_length()) return VimMotionSpan::invalid_inclusive(cursor_byte);

  char open_ch = '(';
  char close_ch = ')';
  bool forward = true;
  switch (br) {
    case '(': open_ch = '('; close_ch = ')'; forward = true; break;
    case ')': open_ch = '('; close_ch = ')'; forward = false; break;
    case '[': open_ch = '['; close_ch = ']'; forward = true; break;
    case ']': open_ch = '['; close_ch = ']'; forward = false; break;
    case '{': open_ch = '{'; close_ch = '}'; forward = true; break;
    case '}': open_ch = '{'; close_ch = '}'; forward = false; break;
    default: return VimMotionSpan::invalid_inclusive(cursor_byte);
  }

  constexpr size_t kChunk = 4096;
  int depth = 1;
  if (forward) {
    size_t pos = bracket_pos + 1;
    while (pos < table.byte_length()) {
      const std::string chunk = table.slice(pos, kChunk);
      for (size_t i = 0; i < chunk.size(); ++i) {
        if (chunk[i] == open_ch) ++depth;
        else if (chunk[i] == close_ch && --depth == 0) return VimMotionSpan::inclusive_at(pos + i);
      }
      pos += chunk.size();
    }
  } else {
    size_t end_excl = bracket_pos;
    while (end_excl > 0) {
      const size_t blk_start = (end_excl > kChunk) ? (end_excl - kChunk) : 0;
      const std::string chunk = table.slice(blk_start, end_excl - blk_start);
      for (size_t i = chunk.size(); i > 0; --i) {
        const char c = chunk[i - 1];
        if (c == close_ch) ++depth;
        else if (c == open_ch && --depth == 0) return VimMotionSpan::inclusive_at(blk_start + (i - 1));
      }
      end_excl = blk_start;
    }
  }
  return VimMotionSpan::invalid_inclusive(cursor_byte);
}

VimCharFindKind VimMotionEngine::reverse_char_find_kind(VimCharFindKind kind) noexcept {
  switch (kind) {
    case VimCharFindKind::FindForward: return VimCharFindKind::FindBackward;
    case VimCharFindKind::FindBackward: return VimCharFindKind::FindForward;
    case VimCharFindKind::TillForward: return VimCharFindKind::TillBackward;
    case VimCharFindKind::TillBackward: return VimCharFindKind::TillForward;
  }
  return VimCharFindKind::FindForward;
}

VimMotionSpan VimMotionEngine::motion_find_char(const PieceTable& table, size_t cursor_byte,
                                                VimCharFindKind kind, uint32_t target_cp,
                                                size_t count, bool is_repeat) {
  const bool incl = (kind == VimCharFindKind::FindForward || kind == VimCharFindKind::TillForward);
  if (target_cp == 0 || table.empty()) return {cursor_byte, incl, false, false};

  const size_t cur = clamp_normal_cursor_on_line(table, cursor_byte);
  const LineRange lr = table.line_range(table.offset_to_point(cur).line);
  const std::vector<LineCp> cps = decode_line_cps(table, lr);
  if (cps.empty()) return {cur, incl, false, false};

  size_t cur_idx = 0;
  for (size_t i = 0; i < cps.size(); ++i) {
    if (cps[i].byte_off <= cur) cur_idx = i;
    else break;
  }

  const size_t needed = std::max<size_t>(1, count);
  size_t seen = 0;
  if (kind == VimCharFindKind::FindForward || kind == VimCharFindKind::TillForward) {
    size_t start_i = cur_idx + 1;
    if (kind == VimCharFindKind::TillForward && is_repeat && needed == 1 &&
        start_i < cps.size() && cps[start_i].cp == target_cp) {
      ++start_i;
    }
    for (size_t i = start_i; i < cps.size(); ++i) {
      if (cps[i].cp == target_cp && ++seen == needed) {
        const size_t dst_i = (kind == VimCharFindKind::FindForward) ? i : (i - 1);
        return VimMotionSpan::inclusive_at(cps[dst_i].byte_off);
      }
    }
  } else {
    if (cur_idx == 0) return VimMotionSpan::invalid(cur);
    size_t i = cur_idx;
    if (kind == VimCharFindKind::TillBackward && is_repeat && needed == 1 &&
        cps[cur_idx - 1].cp == target_cp) {
      if (cur_idx <= 1) return VimMotionSpan::invalid(cur);
      --i;
    }
    while (i > 0) {
      --i;
      if (cps[i].cp == target_cp && ++seen == needed) {
        const size_t dst_i = (kind == VimCharFindKind::FindBackward) ? i : (i + 1);
        return VimMotionSpan::exclusive(cps[dst_i].byte_off);
      }
    }
  }
  return incl ? VimMotionSpan::invalid_inclusive(cur) : VimMotionSpan::invalid(cur);
}

std::string VimMotionEngine::word_under_or_after_cursor(const PieceTable& table, size_t cursor_byte) {
  if (table.empty()) return {};
  const size_t cur = clamp_normal_cursor_on_line(table, cursor_byte);
  const LineRange lr = table.line_range(table.offset_to_point(cur).line);
  const std::vector<LineCp> cps = decode_line_cps(table, lr);
  if (cps.empty()) return {};

  size_t idx = 0;
  for (size_t i = 0; i < cps.size(); ++i) {
    if (cps[i].byte_off <= cur) idx = i;
    else break;
  }
  while (idx < cps.size() && !is_word_cp(cps[idx].cp)) ++idx;
  if (idx >= cps.size()) return {};

  size_t lo = idx;
  while (lo > 0 && is_word_cp(cps[lo - 1].cp)) --lo;
  size_t hi = idx;
  while (hi + 1 < cps.size() && is_word_cp(cps[hi + 1].cp)) ++hi;

  const size_t start_b = cps[lo].byte_off;
  const size_t end_b = (hi + 1 < cps.size()) ? cps[hi + 1].byte_off : lr.content_end_byte;
  return table.slice(start_b, end_b - start_b);
}

VimMotionSpan VimMotionEngine::motion_search(const PieceTable& table, size_t cursor_byte,
                                             std::string_view pattern, bool forward,
                                             bool whole_word, size_t count) {
  if (pattern.empty() || table.empty()) return VimMotionSpan::invalid(cursor_byte);
  const std::string hay = table.text();
  std::vector<size_t> matches;

  size_t pos = 0;
  while ((pos = hay.find(pattern, pos)) != std::string::npos) {
    bool ok = true;
    if (whole_word) {
      if (pos > 0) {
        const size_t prev_off = table.prev_codepoint_offset(pos);
        if (is_word_cp(decode_cp_at(table, prev_off))) ok = false;
      }
      const size_t after = pos + pattern.size();
      if (ok && after < hay.size() && is_word_cp(decode_cp_at(table, after))) ok = false;
    }
    if (ok) matches.push_back(pos);
    pos += std::max<size_t>(1, pattern.size());
  }
  if (matches.empty()) return VimMotionSpan::invalid(cursor_byte);

  const size_t cur = (std::min)(cursor_byte, hay.size());
  const size_t steps = std::max<size_t>(1, count);
  size_t chosen_idx = 0;
  if (forward) {
    auto it = std::upper_bound(matches.begin(), matches.end(), cur);
    const size_t first_idx = (it == matches.end()) ? 0 : static_cast<size_t>(it - matches.begin());
    chosen_idx = (first_idx + (steps - 1)) % matches.size();
  } else {
    auto it = std::lower_bound(matches.begin(), matches.end(), cur);
    const size_t first_idx = (it == matches.begin())
                                 ? (matches.size() - 1)
                                 : static_cast<size_t>((it - matches.begin()) - 1);
    const size_t back_mod = (steps - 1) % matches.size();
    chosen_idx = (first_idx + matches.size() - back_mod) % matches.size();
  }
  return VimMotionSpan::exclusive(matches[chosen_idx]);
}

VimMotionSpan VimMotionEngine::motion_j_visible(
    const PieceTable& table, const FoldTree& fold_tree, size_t cursor_byte, size_t count,
    std::optional<size_t> preferred_visual_col, size_t tab_width) {
  if (!fold_tree.has_collapsed()) {
    return motion_j(table, cursor_byte, count, preferred_visual_col, tab_width);
  }
  const size_t total_lines = table.line_count();
  if (total_lines == 0) return VimMotionSpan::invalid(0);
  const TextPoint pt = table.offset_to_point((std::min)(cursor_byte, table.byte_length()));
  const size_t vis_col = preferred_visual_col.value_or(table.visual_column(pt.line, pt.column, tab_width));
  const size_t dst_line = fold_tree.step_visible_line(pt.line, +1, std::max<size_t>(1, count), total_lines);
  if (dst_line == pt.line) return VimMotionSpan::invalid(cursor_byte);
  const size_t dst_col = table.byte_col_for_visual_column(dst_line, vis_col, tab_width);
  const size_t raw_target = table.point_to_offset(TextPoint{dst_line, dst_col});
  return VimMotionSpan::linewise_at(clamp_normal_cursor_on_line(table, raw_target));
}

VimMotionSpan VimMotionEngine::motion_k_visible(
    const PieceTable& table, const FoldTree& fold_tree, size_t cursor_byte, size_t count,
    std::optional<size_t> preferred_visual_col, size_t tab_width) {
  if (!fold_tree.has_collapsed()) {
    return motion_k(table, cursor_byte, count, preferred_visual_col, tab_width);
  }
  const size_t total_lines = table.line_count();
  if (total_lines == 0) return VimMotionSpan::invalid(0);
  const TextPoint pt = table.offset_to_point((std::min)(cursor_byte, table.byte_length()));
  const size_t vis_col = preferred_visual_col.value_or(table.visual_column(pt.line, pt.column, tab_width));
  const size_t dst_line = fold_tree.step_visible_line(pt.line, -1, std::max<size_t>(1, count), total_lines);
  if (dst_line == pt.line) return VimMotionSpan::invalid(cursor_byte);
  const size_t dst_col = table.byte_col_for_visual_column(dst_line, vis_col, tab_width);
  const size_t raw_target = table.point_to_offset(TextPoint{dst_line, dst_col});
  return VimMotionSpan::linewise_at(clamp_normal_cursor_on_line(table, raw_target));
}

VimMotionSpan VimMotionEngine::motion_zj(
    const PieceTable& table, const FoldTree& fold_tree, size_t cursor_byte, size_t count) {
  if (table.empty() || fold_tree.empty()) return VimMotionSpan::invalid(cursor_byte);
  size_t cur_line = table.offset_to_point((std::min)(cursor_byte, table.byte_length())).line;
  const size_t steps = std::max<size_t>(1, count);
  bool moved = false;
  for (size_t i = 0; i < steps; ++i) {
    const auto nxt = fold_tree.next_visible_fold_start(cur_line);
    if (!nxt.has_value()) break;
    cur_line = *nxt;
    moved = true;
  }
  if (!moved) return VimMotionSpan::invalid(cursor_byte);
  return VimMotionSpan::linewise_at(
      clamp_normal_cursor_on_line(table, first_non_blank_on_line(table, cur_line)));
}

VimMotionSpan VimMotionEngine::motion_zk(
    const PieceTable& table, const FoldTree& fold_tree, size_t cursor_byte, size_t count) {
  if (table.empty() || fold_tree.empty()) return VimMotionSpan::invalid(cursor_byte);
  size_t cur_line = table.offset_to_point((std::min)(cursor_byte, table.byte_length())).line;
  const size_t steps = std::max<size_t>(1, count);
  bool moved = false;
  for (size_t i = 0; i < steps; ++i) {
    const auto prv = fold_tree.prev_visible_fold_start(cur_line);
    if (!prv.has_value()) break;
    cur_line = *prv;
    moved = true;
  }
  if (!moved) return VimMotionSpan::invalid(cursor_byte);
  return VimMotionSpan::linewise_at(
      clamp_normal_cursor_on_line(table, first_non_blank_on_line(table, cur_line)));
}

}  // namespace gridlock::core::editor
