/**
 * @file VimInputHandler.cpp
 * @brief Stateful Vim modal lifecycle, count/register state, Visual selection sync, and operator/motion application.
 */

#include "VimInputHandler.hpp"
#include "EditorViewport.hpp"

#include <algorithm>

namespace gridlock::ui::editor {

namespace {

using core::editor::LineRange;
using core::editor::PieceTable;
using core::editor::SelectionRange;
using core::editor::TextPoint;
using core::editor::VimByteSpan;
using core::editor::VimMode;
using core::editor::VimMotionEngine;
using core::editor::VimMotionSpan;

[[nodiscard]] size_t parse_digits_or_one(const std::string& s) noexcept {
  if (s.empty()) return 1u;
  size_t val = 0;
  for (char c : s) {
    if (c < '0' || c > '9') break;
    val = std::min<size_t>(1000000u, val * 10u + static_cast<size_t>(c - '0'));
  }
  return val > 0 ? val : 1u;
}

[[nodiscard]] std::pair<size_t, size_t> byte_to_line_cp_col(const core::editor::BufferEngine& eng,
                                                            size_t byte_off) {
  const TextPoint pt = eng.offset_to_point(byte_off);
  const LineRange lr = eng.line_range(pt.line);
  const std::string sub = eng.slice(lr.start_byte, pt.column);
  size_t pos = 0;
  size_t col = 0;
  while (pos < sub.size()) {
    size_t next = pos;
    (void)core::editor::utf8::decode_next(sub, pos, &next);
    if (next <= pos) break;
    pos = next;
    ++col;
  }
  return {pt.line, col};
}

[[nodiscard]] const char* op_to_status_str(VimOperatorKind op) noexcept {
  switch (op) {
    case VimOperatorKind::None: return "";
    case VimOperatorKind::Delete: return "d";
    case VimOperatorKind::Change: return "c";
    case VimOperatorKind::Yank: return "y";
    case VimOperatorKind::Indent: return ">";
    case VimOperatorKind::Dedent: return "<";
    case VimOperatorKind::Uppercase: return "gU";
    case VimOperatorKind::Lowercase: return "gu";
    case VimOperatorKind::ToggleCase: return "g~";
  }
  return "";
}

void refresh_vp(EditorViewport* viewport) {
  if (!viewport) return;
  viewport->ensure_primary_caret_visible();
  if (viewport->viewport()) viewport->viewport()->update();
}

}  // namespace

void VimInputHandler::close_insert_undo_group(core::editor::BufferEngine* engine) noexcept {
  if (!m_insertUndoGroupOpen) return;
  m_insertUndoGroupOpen = false;
  if (engine) {
    engine->end_undo_group();
    engine->seal_undo_coalescing();
  }
}

void VimInputHandler::begin_change_insert_mode(core::editor::BufferEngine* /*engine*/,
                                               EditorViewport* viewport) {
  m_insertUndoGroupOpen = true;
  clear_pending();
  m_mode = VimMode::Insert;
  sync_viewport_cursor_style(viewport);
  refresh_vp(viewport);
}

void VimInputHandler::set_enabled(bool enabled, core::editor::BufferEngine* engine,
                                  EditorViewport* viewport) {
  close_insert_undo_group(engine);
  clear_pending();
  if (m_enabled == enabled) {
    if (enabled && engine && m_mode == VimMode::Normal) {
      engine->set_cursor(VimMotionEngine::clamp_normal_cursor_on_line(
          engine->piece_table(), engine->selections().primary().active_byte));
    }
    if (viewport) sync_viewport_cursor_style(viewport);
    return;
  }
  m_enabled = enabled;
  m_preferredVisualCol.reset();
  if (enabled) {
    m_mode = VimMode::Normal;
    if (engine) {
      engine->set_cursor(VimMotionEngine::clamp_normal_cursor_on_line(
          engine->piece_table(), engine->selections().primary().active_byte));
    }
  } else {
    m_mode = VimMode::Insert;
  }
  sync_viewport_cursor_style(viewport);
}

void VimInputHandler::set_mode(VimMode mode, core::editor::BufferEngine* engine,
                               EditorViewport* viewport) {
  if (m_mode == VimMode::Insert && mode != VimMode::Insert) {
    close_insert_undo_group(engine);
  }
  clear_pending();
  const VimMode prev = m_mode;
  m_mode = mode;
  if (engine && mode == VimMode::Normal) {
    const size_t active = engine->selections().primary().active_byte;
    engine->set_cursor(VimMotionEngine::clamp_normal_cursor_on_line(engine->piece_table(), active));
    m_preferredVisualCol.reset();
  } else if (engine && (mode == VimMode::Visual || mode == VimMode::VisualLine || mode == VimMode::VisualBlock)) {
    const size_t cur = VimMotionEngine::clamp_normal_cursor_on_line(
        engine->piece_table(), engine->selections().primary().active_byte);
    if (prev != VimMode::Visual && prev != VimMode::VisualLine && prev != VimMode::VisualBlock) {
      m_visualAnchorByte = cur;
      const auto [ln, col] = byte_to_line_cp_col(*engine, cur);
      m_visualBlockAnchorLine = ln;
      m_visualBlockAnchorCol = col;
    }
    m_visualActiveByte = cur;
    sync_visual_selection(engine);
  }
  sync_viewport_cursor_style(viewport);
}

QString VimInputHandler::mode_indicator_text() const {
  if (!m_enabled) return {};
  switch (m_mode) {
    case VimMode::Normal: return QStringLiteral("-- NORMAL --");
    case VimMode::Insert: return QStringLiteral("-- INSERT --");
    case VimMode::Visual: return QStringLiteral("-- VISUAL --");
    case VimMode::VisualLine: return QStringLiteral("-- VISUAL LINE --");
    case VimMode::VisualBlock: return QStringLiteral("-- VISUAL BLOCK --");
  }
  return QStringLiteral("-- NORMAL --");
}

QString VimInputHandler::pending_keys_text() const {
  if (!m_enabled) return {};
  QString out;
  if (m_pendingRegister != '\0') {
    out += QLatin1Char('"');
    out += QLatin1Char(m_pendingRegister);
  } else if (m_pendingPrefix == PendingPrefix::RegisterQuote) {
    out += QLatin1Char('"');
  }
  out += QString::fromStdString(m_countDigits);
  out += QLatin1String(op_to_status_str(m_pendingOp));
  out += QString::fromStdString(m_opCountDigits);
  switch (m_pendingPrefix) {
    case PendingPrefix::None:
    case PendingPrefix::RegisterQuote: break;
    case PendingPrefix::G: out += QLatin1Char('g'); break;
    case PendingPrefix::FindForward: out += QLatin1Char('f'); break;
    case PendingPrefix::FindBackward: out += QLatin1Char('F'); break;
    case PendingPrefix::TillForward: out += QLatin1Char('t'); break;
    case PendingPrefix::TillBackward: out += QLatin1Char('T'); break;
    case PendingPrefix::ReplaceChar: out += QLatin1Char('r'); break;
    case PendingPrefix::TextObjInner: out += QLatin1Char('i'); break;
    case PendingPrefix::TextObjAround: out += QLatin1Char('a'); break;
  }
  return out;
}

void VimInputHandler::set_active_search_pattern(std::string pattern, bool forward, bool whole_word) {
  m_searchPattern = std::move(pattern);
  m_searchForward = forward;
  m_searchWholeWord = whole_word;
}

std::optional<size_t> VimInputHandler::explicit_count() const {
  if (m_countDigits.empty() && m_opCountDigits.empty()) return std::nullopt;
  return std::min<size_t>(1000000u, parse_digits_or_one(m_countDigits) * parse_digits_or_one(m_opCountDigits));
}

size_t VimInputHandler::effective_count() const {
  return std::min<size_t>(1000000u, parse_digits_or_one(m_countDigits) * parse_digits_or_one(m_opCountDigits));
}

void VimInputHandler::clear_pending() noexcept {
  m_countDigits.clear();
  m_opCountDigits.clear();
  m_pendingRegister = '\0';
  m_pendingOp = VimOperatorKind::None;
  m_pendingPrefix = PendingPrefix::None;
}

void VimInputHandler::sync_viewport_cursor_style(EditorViewport* viewport) const {
  if (!viewport) return;
  const bool block = m_enabled && (m_mode != VimMode::Insert);
  viewport->set_cursor_style(block ? EditorCursorStyle::Block : EditorCursorStyle::Bar);
}

void VimInputHandler::sync_visual_selection(core::editor::BufferEngine* engine) {
  if (!engine) return;
  const PieceTable& pt = engine->piece_table();
  if (m_mode == VimMode::Visual) {
    if (m_visualActiveByte >= m_visualAnchorByte) {
      const LineRange lr = pt.line_range(pt.offset_to_point(m_visualActiveByte).line);
      const size_t incl_end = (m_visualActiveByte < lr.content_end_byte)
                                  ? std::min(lr.content_end_byte, pt.next_codepoint_offset(m_visualActiveByte))
                                  : m_visualActiveByte;
      engine->set_selection({m_visualAnchorByte, incl_end, m_preferredVisualCol});
    } else {
      const LineRange lr = pt.line_range(pt.offset_to_point(m_visualAnchorByte).line);
      const size_t incl_anchor = (m_visualAnchorByte < lr.content_end_byte)
                                     ? std::min(lr.content_end_byte, pt.next_codepoint_offset(m_visualAnchorByte))
                                     : m_visualAnchorByte;
      engine->set_selection({incl_anchor, m_visualActiveByte, m_preferredVisualCol});
    }
  } else if (m_mode == VimMode::VisualLine) {
    const size_t ln_a = pt.offset_to_point(m_visualAnchorByte).line;
    const size_t ln_b = pt.offset_to_point(m_visualActiveByte).line;
    const size_t lo = std::min(ln_a, ln_b);
    const size_t hi = std::max(ln_a, ln_b);
    const size_t start_b = pt.line_range(lo).start_byte;
    const size_t end_b = pt.line_range(hi).end_byte;
    if (ln_b >= ln_a) engine->set_selection({start_b, end_b, m_preferredVisualCol});
    else engine->set_selection({end_b, start_b, m_preferredVisualCol});
  } else if (m_mode == VimMode::VisualBlock) {
    const auto [cur_ln, cur_col] = byte_to_line_cp_col(*engine, m_visualActiveByte);
    engine->set_box_selection(m_visualBlockAnchorLine, m_visualBlockAnchorCol, cur_ln, cur_col + 1);
  }
}

bool VimInputHandler::apply_span_to_pending_or_visual(const VimByteSpan& span,
                                                      core::editor::BufferEngine* engine,
                                                      EditorViewport* viewport,
                                                      bool read_only) {
  if (!span.valid || !engine) {
    clear_pending();
    return false;
  }
  if (m_pendingOp != VimOperatorKind::None) {
    const VimOperatorKind op = m_pendingOp;
    const char reg = m_pendingRegister;
    clear_pending();
    if (read_only && op != VimOperatorKind::Yank) return false;
    bool enter_insert = false;
    (void)VimOperatorExecutor::apply_operator(
        op, span, reg, *engine, VimRegisterBank::instance(), &enter_insert);
    if (enter_insert) {
      begin_change_insert_mode(engine, viewport);
    } else {
      refresh_vp(viewport);
    }
    return true;
  }
  if (m_mode == VimMode::Visual || m_mode == VimMode::VisualLine) {
    clear_pending();
    if (span.linewise) m_mode = VimMode::VisualLine;
    m_visualAnchorByte = span.start_byte;
    const PieceTable& pt = engine->piece_table();
    m_visualActiveByte = (span.end_byte > span.start_byte)
                             ? pt.prev_codepoint_offset(span.end_byte)
                             : span.start_byte;
    sync_visual_selection(engine);
    refresh_vp(viewport);
    return true;
  }
  clear_pending();
  return false;
}

bool VimInputHandler::execute_visual_operator(VimOperatorKind op,
                                              core::editor::BufferEngine* engine,
                                              EditorViewport* viewport,
                                              bool read_only) {
  if (!engine || (read_only && op != VimOperatorKind::Yank)) {
    clear_pending();
    return false;
  }
  const SelectionRange primary = engine->selections().primary();
  const VimByteSpan span{primary.start_byte(), primary.end_byte(),
                         m_mode == VimMode::VisualLine, true};
  const char reg = m_pendingRegister;
  clear_pending();
  bool enter_insert = false;
  (void)VimOperatorExecutor::apply_operator(
      op, span, reg, *engine, VimRegisterBank::instance(), &enter_insert);
  if (enter_insert) {
    begin_change_insert_mode(engine, viewport);
  } else {
    set_mode(VimMode::Normal, engine, viewport);
    refresh_vp(viewport);
  }
  return true;
}

void VimInputHandler::start_or_double_operator(VimOperatorKind op,
                                               size_t cur_byte,
                                               core::editor::BufferEngine* engine,
                                               EditorViewport* viewport,
                                               bool read_only) {
  if (read_only && op != VimOperatorKind::Yank) {
    clear_pending();
    return;
  }
  if (m_mode == VimMode::Visual || m_mode == VimMode::VisualLine || m_mode == VimMode::VisualBlock) {
    (void)execute_visual_operator(op, engine, viewport, read_only);
    return;
  }
  if (m_pendingOp == op) {
    const VimByteSpan span = VimOperatorExecutor::linewise_count_span(
        engine->piece_table(), cur_byte, effective_count());
    (void)apply_span_to_pending_or_visual(span, engine, viewport, read_only);
    return;
  }
  if (m_pendingOp != VimOperatorKind::None) {
    clear_pending();
    return;
  }
  m_pendingOp = op;
}

void VimInputHandler::apply_motion(const VimMotionSpan& span,
                                   size_t origin_byte,
                                   core::editor::BufferEngine* engine,
                                   EditorViewport* viewport,
                                   bool preserve_visual_col) {
  m_lastMotionSpan = span;
  if (m_pendingOp != VimOperatorKind::None && engine) {
    const VimByteSpan byte_span =
        VimOperatorExecutor::motion_to_byte_span(engine->piece_table(), origin_byte, span);
    (void)apply_span_to_pending_or_visual(byte_span, engine, viewport, false);
    return;
  }
  clear_pending();
  if (!span.valid || !engine) return;

  const size_t target = VimMotionEngine::clamp_normal_cursor_on_line(engine->piece_table(), span.target_byte);
  if (!preserve_visual_col) m_preferredVisualCol.reset();

  if (m_mode == VimMode::Normal) {
    engine->set_selection(SelectionRange::caret(target, m_preferredVisualCol));
  } else if (m_mode == VimMode::Visual || m_mode == VimMode::VisualLine || m_mode == VimMode::VisualBlock) {
    m_visualActiveByte = target;
    sync_visual_selection(engine);
  }
  refresh_vp(viewport);
}

}  // namespace gridlock::ui::editor
