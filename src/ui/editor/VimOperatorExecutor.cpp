/**
 * @file VimOperatorExecutor.cpp
 * @brief Atomic `BufferEngine` execution helpers for Vim operators (`d`, `c`, `y`, `>`, `<`, `gU`, `gu`, `~`),
 *        shorthands (`x`, `X`, `D`, `C`, `Y`, `J`, `r`), and register paste (`p`, `P`).
 */

#include "VimOperatorExecutor.hpp"

#include <algorithm>
#include <cctype>
#include <string>

namespace gridlock::ui::editor {

namespace {

using core::editor::BufferEngine;
using core::editor::LineRange;
using core::editor::PieceTable;
using core::editor::VimByteSpan;
using core::editor::VimMotionEngine;
using core::editor::VimMotionSpan;

[[nodiscard]] char ascii_toggle_case(char c) noexcept {
  const auto uc = static_cast<unsigned char>(c);
  if (std::islower(uc) != 0) return static_cast<char>(std::toupper(uc));
  if (std::isupper(uc) != 0) return static_cast<char>(std::tolower(uc));
  return c;
}

[[nodiscard]] std::string transform_ascii_case(std::string_view src, VimOperatorKind op) {
  std::string out(src);
  for (char& ch : out) {
    const auto uc = static_cast<unsigned char>(ch);
    if (op == VimOperatorKind::Uppercase) {
      ch = static_cast<char>(std::toupper(uc));
    } else if (op == VimOperatorKind::Lowercase) {
      ch = static_cast<char>(std::tolower(uc));
    } else {
      ch = ascii_toggle_case(ch);
    }
  }
  return out;
}

[[nodiscard]] std::string encode_utf8_cp(uint32_t cp) {
  std::string out;
  if (cp <= 0x7Fu) {
    out.push_back(static_cast<char>(cp));
  } else if (cp <= 0x7FFu) {
    out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
  } else if (cp <= 0xFFFFu) {
    out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
  } else {
    out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
  }
  return out;
}

}  // namespace

VimByteSpan VimOperatorExecutor::motion_to_byte_span(const PieceTable& table,
                                                     size_t anchor_byte,
                                                     const VimMotionSpan& motion) {
  if (!motion.valid || table.empty()) return {};
  const size_t total = table.byte_length();
  const size_t a = (std::min)(anchor_byte, total);
  const size_t b = (std::min)(motion.target_byte, total);

  if (motion.linewise) {
    const size_t ln_a = table.offset_to_point(a).line;
    const size_t ln_b = table.offset_to_point(b).line;
    const size_t lo = (std::min)(ln_a, ln_b);
    const size_t hi = (std::max)(ln_a, ln_b);
    return VimByteSpan{table.line_range(lo).start_byte, table.line_range(hi).end_byte, true, true};
  }

  if (b >= a) {
    size_t end_b = b;
    if (motion.inclusive && b < total) {
      const LineRange lr = table.line_range(table.offset_to_point(b).line);
      if (b < lr.content_end_byte) {
        end_b = (std::min)(lr.content_end_byte, table.next_codepoint_offset(b));
      }
    }
    return VimByteSpan{a, end_b, false, true};
  }

  // Backward motion: `[b, a)` (or `[b, next_cp(a))` when inclusive).
  size_t end_a = a;
  if (motion.inclusive && a < total) {
    const LineRange lr = table.line_range(table.offset_to_point(a).line);
    if (a < lr.content_end_byte) {
      end_a = (std::min)(lr.content_end_byte, table.next_codepoint_offset(a));
    }
  }
  return VimByteSpan{b, end_a, false, true};
}

VimByteSpan VimOperatorExecutor::linewise_count_span(const PieceTable& table,
                                                     size_t cursor_byte,
                                                     size_t line_count) {
  if (table.line_count() == 0) return {0, 0, true, true};
  const size_t total_lines = table.line_count();
  size_t max_real_line = total_lines - 1;
  if (max_real_line > 0 && table.byte_length() > 0 &&
      table.byte_at(table.byte_length() - 1) == '\n' &&
      table.line_range(max_real_line).start_byte == table.byte_length()) {
    --max_real_line;
  }
  const size_t start_ln = (std::min)(table.offset_to_point((std::min)(cursor_byte, table.byte_length())).line,
                                   max_real_line);
  const size_t cnt = std::max<size_t>(1, line_count);
  const size_t end_ln = (std::min)(start_ln + cnt - 1, max_real_line);
  return VimByteSpan{table.line_range(start_ln).start_byte, table.line_range(end_ln).end_byte, true, true};
}

bool VimOperatorExecutor::apply_operator(VimOperatorKind op,
                                         const VimByteSpan& span,
                                         char explicit_reg,
                                         BufferEngine& engine,
                                         VimRegisterBank& registers,
                                         bool* out_enter_insert) {
  if (out_enter_insert) *out_enter_insert = false;
  if (!span.valid || op == VimOperatorKind::None) return false;

  const PieceTable& pt = engine.piece_table();
  const size_t start_b = (std::min)(span.start_byte, pt.byte_length());
  const size_t end_b = (std::min)((std::max)(start_b, span.end_byte), pt.byte_length());

  const VimRegisterShape reg_shape =
      span.linewise ? VimRegisterShape::Linewise : VimRegisterShape::Characterwise;

  if (op == VimOperatorKind::Yank) {
    registers.store(explicit_reg, engine.slice(start_b, end_b - start_b), reg_shape, VimRegisterOp::Yank);
    engine.set_cursor(VimMotionEngine::clamp_normal_cursor_on_line(engine.piece_table(), start_b));
    return true;
  }

  if (op == VimOperatorKind::Delete) {
    registers.store(explicit_reg, engine.slice(start_b, end_b - start_b), reg_shape, VimRegisterOp::Delete);
    size_t del_start = start_b;
    size_t del_end = end_b;
    // When deleting the final line(s) of a non-newline-terminated file, also remove the preceding `\n`.
    if (span.linewise && del_end == pt.byte_length() && del_start > 0 &&
        (del_end == del_start || pt.byte_at(del_end - 1) != '\n') &&
        pt.byte_at(del_start - 1) == '\n') {
      --del_start;
    }
    engine.begin_undo_group();
    engine.replace_range(del_start, del_end - del_start, {});
    engine.end_undo_group();
    engine.seal_undo_coalescing();

    const PieceTable& after_pt = engine.piece_table();
    const size_t clamped_pos = (std::min)(del_start, after_pt.byte_length());
    if (span.linewise) {
      size_t dst_ln = after_pt.offset_to_point(clamped_pos).line;
      if (dst_ln > 0 && after_pt.byte_length() > 0 &&
          after_pt.byte_at(after_pt.byte_length() - 1) == '\n' &&
          after_pt.line_range(dst_ln).start_byte == after_pt.byte_length()) {
        --dst_ln;
      }
      engine.set_cursor(VimMotionEngine::first_non_blank_on_line(after_pt, dst_ln));
    } else {
      engine.set_cursor(VimMotionEngine::clamp_normal_cursor_on_line(after_pt, clamped_pos));
    }
    return true;
  }

  if (op == VimOperatorKind::Change) {
    registers.store(explicit_reg, engine.slice(start_b, end_b - start_b), reg_shape, VimRegisterOp::Delete);
    if (out_enter_insert) *out_enter_insert = true;
    // Caller closes `end_undo_group()` when leaving `Insert` mode so `cw...<Esc>` undoes in one `u`!
    engine.begin_undo_group();
    if (span.linewise) {
      const size_t first_ln = pt.offset_to_point(start_b).line;
      const std::string first_txt = pt.line_text(first_ln);
      size_t indent_len = 0;
      while (indent_len < first_txt.size() &&
             (first_txt[indent_len] == ' ' || first_txt[indent_len] == '\t')) {
        ++indent_len;
      }
      const std::string indent = first_txt.substr(0, indent_len);
      const bool had_trailing_nl = (end_b > start_b && pt.byte_at(end_b - 1) == '\n');
      const std::string repl = had_trailing_nl ? (indent + "\n") : indent;
      engine.replace_range(start_b, end_b - start_b, repl);
      engine.set_cursor(start_b + indent.size());
    } else {
      engine.replace_range(start_b, end_b - start_b, {});
      engine.set_cursor(start_b);
    }
    return true;
  }

  if (op == VimOperatorKind::Uppercase || op == VimOperatorKind::Lowercase ||
      op == VimOperatorKind::ToggleCase) {
    if (end_b > start_b) {
      const std::string converted = transform_ascii_case(engine.slice(start_b, end_b - start_b), op);
      engine.begin_undo_group();
      engine.replace_range(start_b, end_b - start_b, converted);
      engine.end_undo_group();
      engine.seal_undo_coalescing();
    }
    engine.set_cursor(VimMotionEngine::clamp_normal_cursor_on_line(engine.piece_table(), start_b));
    return true;
  }

  if (op == VimOperatorKind::Indent || op == VimOperatorKind::Dedent) {
    if (pt.line_count() == 0) return true;
    const size_t start_ln = pt.offset_to_point(start_b).line;
    const size_t end_probe = (end_b > start_b && pt.byte_at(end_b - 1) == '\n') ? (end_b - 1) : end_b;
    const size_t end_ln = pt.offset_to_point((std::min)(end_probe, pt.byte_length())).line;
    const size_t shift_w = std::max<size_t>(1, engine.tab_width());
    const std::string pad = engine.indent_with_spaces() ? std::string(shift_w, ' ') : std::string("\t");

    engine.begin_undo_group();
    for (size_t ln = end_ln + 1; ln-- > start_ln;) {
      const LineRange lr = engine.line_range(ln);
      if (op == VimOperatorKind::Indent) {
        if (lr.content_end_byte > lr.start_byte) {
          engine.replace_range(lr.start_byte, 0, pad);
        }
      } else {
        const std::string line_str = engine.slice(lr.start_byte, lr.content_end_byte - lr.start_byte);
        size_t rem = 0;
        if (!line_str.empty() && line_str[0] == '\t') {
          rem = 1;
        } else {
          while (rem < shift_w && rem < line_str.size() && line_str[rem] == ' ') {
            ++rem;
          }
        }
        if (rem > 0) {
          engine.replace_range(lr.start_byte, rem, {});
        }
      }
    }
    engine.end_undo_group();
    engine.seal_undo_coalescing();
    engine.set_cursor(VimMotionEngine::first_non_blank_on_line(engine.piece_table(), start_ln));
    return true;
  }

  return false;
}

void VimOperatorExecutor::toggle_case_at_cursor(BufferEngine& engine, size_t count) {
  const PieceTable& pt = engine.piece_table();
  if (pt.empty()) return;
  const size_t cur = VimMotionEngine::clamp_normal_cursor_on_line(
      pt, engine.selections().primary().active_byte);
  const LineRange lr = pt.line_range(pt.offset_to_point(cur).line);
  if (cur >= lr.content_end_byte) return;

  size_t end_b = cur;
  const size_t n = std::max<size_t>(1, count);
  for (size_t i = 0; i < n && end_b < lr.content_end_byte; ++i) {
    end_b = (std::min)(lr.content_end_byte, pt.next_codepoint_offset(end_b));
  }
  const std::string toggled = transform_ascii_case(engine.slice(cur, end_b - cur), VimOperatorKind::ToggleCase);
  engine.begin_undo_group();
  engine.replace_range(cur, end_b - cur, toggled);
  engine.end_undo_group();
  engine.seal_undo_coalescing();
  engine.set_cursor(VimMotionEngine::clamp_normal_cursor_on_line(engine.piece_table(), end_b));
}

void VimOperatorExecutor::replace_chars_at_cursor(BufferEngine& engine,
                                                  uint32_t replacement_cp,
                                                  size_t count) {
  const PieceTable& pt = engine.piece_table();
  if (pt.empty()) return;
  const size_t cur = VimMotionEngine::clamp_normal_cursor_on_line(
      pt, engine.selections().primary().active_byte);
  const LineRange lr = pt.line_range(pt.offset_to_point(cur).line);
  if (cur >= lr.content_end_byte) return;

  const size_t n = std::max<size_t>(1, count);
  size_t end_b = cur;
  size_t avail = 0;
  while (avail < n && end_b < lr.content_end_byte) {
    end_b = (std::min)(lr.content_end_byte, pt.next_codepoint_offset(end_b));
    ++avail;
  }
  if (avail < n) return;  // Vim aborts `[count]r<ch>` when fewer than `count` chars remain on the line.

  const std::string one_cp = encode_utf8_cp(replacement_cp);
  std::string repl;
  repl.reserve(one_cp.size() * n);
  for (size_t i = 0; i < n; ++i) repl.append(one_cp);

  engine.begin_undo_group();
  engine.replace_range(cur, end_b - cur, repl);
  engine.end_undo_group();
  engine.seal_undo_coalescing();
  const size_t last_cp_pos = cur + one_cp.size() * (n - 1);
  engine.set_cursor(VimMotionEngine::clamp_normal_cursor_on_line(engine.piece_table(), last_cp_pos));
}

void VimOperatorExecutor::join_lines(BufferEngine& engine, size_t count) {
  if (engine.line_count() < 2) return;
  const size_t joins = std::max<size_t>(1, count > 1 ? count - 1 : 1);
  size_t last_join_caret = engine.selections().primary().active_byte;

  engine.begin_undo_group();
  for (size_t step = 0; step < joins; ++step) {
    const PieceTable& pt = engine.piece_table();
    const size_t cur_ln = pt.offset_to_point(
                              (std::min)(last_join_caret, pt.byte_length()))
                              .line;
    if (cur_ln + 1 >= pt.line_count()) break;
    const LineRange lr0 = pt.line_range(cur_ln);
    const LineRange lr1 = pt.line_range(cur_ln + 1);
    if (lr1.start_byte == pt.byte_length() && lr1.content_end_byte == lr1.start_byte) {
      break;  // Nothing after trailing final newline.
    }

    const std::string next_txt = engine.slice(lr1.start_byte, lr1.content_end_byte - lr1.start_byte);
    size_t ws = 0;
    while (ws < next_txt.size() && (next_txt[ws] == ' ' || next_txt[ws] == '\t')) ++ws;

    const bool cur_empty = (lr0.content_end_byte == lr0.start_byte);
    const bool cur_ends_space =
        !cur_empty && (pt.byte_at(lr0.content_end_byte - 1) == ' ' ||
                       pt.byte_at(lr0.content_end_byte - 1) == '\t');
    const bool next_empty = (ws >= next_txt.size());
    const bool next_close_paren = (!next_empty && next_txt[ws] == ')');
    const std::string sep = (cur_empty || cur_ends_space || next_empty || next_close_paren)
                                ? std::string{}
                                : std::string(" ");

    last_join_caret = lr0.content_end_byte;
    engine.replace_range(lr0.content_end_byte, (lr1.start_byte + ws) - lr0.content_end_byte, sep);
  }
  engine.end_undo_group();
  engine.seal_undo_coalescing();
  engine.set_cursor(VimMotionEngine::clamp_normal_cursor_on_line(engine.piece_table(), last_join_caret));
}

void VimOperatorExecutor::paste_register(BufferEngine& engine,
                                         const VimRegisterBank& registers,
                                         char explicit_reg,
                                         bool after,
                                         size_t count) {
  const VimRegisterValue val = registers.load(explicit_reg);
  if (val.text.empty()) return;

  const size_t mult = std::max<size_t>(1, count);
  const PieceTable& pt = engine.piece_table();
  const size_t cur = VimMotionEngine::clamp_normal_cursor_on_line(
      pt, engine.selections().primary().active_byte);
  const size_t cur_ln = pt.offset_to_point(cur).line;
  const LineRange lr = pt.line_range(cur_ln);

  engine.begin_undo_group();
  if (val.linewise) {
    std::string unit = val.text;
    if (unit.back() != '\n') unit.push_back('\n');
    std::string payload;
    payload.reserve(unit.size() * mult);
    for (size_t i = 0; i < mult; ++i) payload.append(unit);

    if (!after) {
      engine.replace_range(lr.start_byte, 0, payload);
      engine.end_undo_group();
      engine.seal_undo_coalescing();
      engine.set_cursor(VimMotionEngine::first_non_blank_on_line(engine.piece_table(), cur_ln));
    } else {
      if (lr.end_byte > lr.content_end_byte) {
        engine.replace_range(lr.end_byte, 0, payload);
        engine.end_undo_group();
        engine.seal_undo_coalescing();
        engine.set_cursor(VimMotionEngine::first_non_blank_on_line(engine.piece_table(), cur_ln + 1));
      } else {
        if (!payload.empty() && payload.back() == '\n') payload.pop_back();
        engine.replace_range(lr.end_byte, 0, "\n" + payload);
        engine.end_undo_group();
        engine.seal_undo_coalescing();
        engine.set_cursor(VimMotionEngine::first_non_blank_on_line(engine.piece_table(), cur_ln + 1));
      }
    }
    return;
  }

  std::string payload;
  payload.reserve(val.text.size() * mult);
  for (size_t i = 0; i < mult; ++i) payload.append(val.text);

  const size_t ins_pos = after
                             ? ((cur < lr.content_end_byte)
                                    ? (std::min)(lr.content_end_byte, pt.next_codepoint_offset(cur))
                                    : lr.content_end_byte)
                             : cur;
  engine.replace_range(ins_pos, 0, payload);
  engine.end_undo_group();
  engine.seal_undo_coalescing();

  const PieceTable& after_pt = engine.piece_table();
  const size_t end_ins = ins_pos + payload.size();
  const size_t landed = (end_ins > ins_pos) ? after_pt.prev_codepoint_offset(end_ins) : ins_pos;
  engine.set_cursor(VimMotionEngine::clamp_normal_cursor_on_line(after_pt, landed));
}

}  // namespace gridlock::ui::editor
