/**
 * @file VimInputHandlerDispatch.cpp
 * @brief Key-event grammar parser (`["reg][count1][operator][count2][motion | text-object]`),
 *        `.` dot-repeat & `q`/`@` macro capture, Visual Block `I`/`A`/`r`, and `:` Ex trigger.
 */

#include "VimInputHandler.hpp"
#include "EditorViewport.hpp"

#include <QKeyEvent>

#include <algorithm>
#include <cctype>

namespace gridlock::ui::editor {

namespace {

using core::editor::LineRange;
using core::editor::PieceTable;
using core::editor::TextPoint;
using core::editor::VimByteSpan;
using core::editor::VimCharFindKind;
using core::editor::VimMode;
using core::editor::VimMotionEngine;
using core::editor::VimTextObjectResolver;

[[nodiscard]] bool is_function_key(int key) noexcept {
  return key >= Qt::Key_F1 && key <= Qt::Key_F35;
}

[[nodiscard]] bool is_escape_shortcut(const QKeyEvent* ev) noexcept {
  if (ev->key() == Qt::Key_Escape) return true;
  const Qt::KeyboardModifiers mods = ev->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
  return mods == Qt::ControlModifier && ev->key() == Qt::Key_BracketLeft;
}

[[nodiscard]] std::pair<size_t, size_t> byte_to_line_cp_col_disp(const core::editor::BufferEngine& eng,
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

[[nodiscard]] std::string extract_leading_indent(const PieceTable& table, size_t line) {
  const std::string txt = table.line_text(line);
  size_t len = 0;
  while (len < txt.size() && (txt[len] == ' ' || txt[len] == '\t')) ++len;
  return txt.substr(0, len);
}

[[nodiscard]] int op_word_cls(uint32_t cp, bool big_word) noexcept {
  if (cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r') return 0;
  if (big_word) return 1;
  if ((cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') ||
      (cp >= '0' && cp <= '9') || cp == '_' || cp >= 0x80u) {
    return 1;
  }
  return 2;
}

[[nodiscard]] uint32_t decode_pt_cp(const PieceTable& pt, size_t off, size_t* out_next) {
  const std::string sub = pt.slice(off, 4);
  size_t rel = 0;
  const uint32_t cp = core::editor::utf8::decode_next(sub, 0, &rel);
  *out_next = off + std::max<size_t>(1, rel);
  return cp;
}

[[nodiscard]] VimByteSpan resolve_operator_word_span(const PieceTable& pt,
                                                     size_t start_byte,
                                                     size_t count,
                                                     bool big_word,
                                                     bool is_change) {
  if (pt.empty()) return {0, 0, false, true};
  const size_t total = pt.byte_length();
  size_t pos = std::min(start_byte, total);
  const size_t n = std::max<size_t>(1, count);

  for (size_t step = 0; step < n && pos < total; ++step) {
    size_t nxt = pos;
    const uint32_t first_cp = decode_pt_cp(pt, pos, &nxt);
    const int cls = op_word_cls(first_cp, big_word);
    if (cls != 0) {
      while (pos < total) {
        size_t step_nxt = pos;
        if (op_word_cls(decode_pt_cp(pt, pos, &step_nxt), big_word) != cls) break;
        pos = step_nxt;
      }
      if (!is_change || step + 1 < n) {
        while (pos < total) {
          const char b = pt.byte_at(pos);
          if (b != ' ' && b != '\t') break;
          ++pos;
        }
      }
    } else if (first_cp == '\n' || first_cp == '\r') {
      pos = nxt;
    } else {
      while (pos < total && (pt.byte_at(pos) == ' ' || pt.byte_at(pos) == '\t')) ++pos;
    }
    if (step + 1 < n && pos < total && pt.byte_at(pos) == '\n') {
      ++pos;
      while (pos < total && (pt.byte_at(pos) == ' ' || pt.byte_at(pos) == '\t')) ++pos;
    }
  }
  return VimByteSpan{start_byte, pos, false, true};
}

void refresh_vp(EditorViewport* viewport) {
  if (!viewport) return;
  viewport->ensure_primary_caret_visible();
  if (viewport->viewport()) viewport->viewport()->update();
}

[[nodiscard]] VimRecordedKey to_recorded_key(const QKeyEvent* ev) {
  return VimRecordedKey{ev->key(), static_cast<int>(ev->modifiers()), ev->text().toStdString()};
}

}  // namespace

bool VimInputHandler::handle_key_press(QKeyEvent* event,
                                       core::editor::BufferEngine* engine,
                                       EditorViewport* viewport,
                                       bool read_only,
                                       bool* out_delegate_insert) {
  if (out_delegate_insert) *out_delegate_insert = false;
  if (!m_enabled || !event || !engine) return false;

  if (is_function_key(event->key())) return false;

  // Check if this key is `q` stopping an active macro recording in Normal mode.
  const Qt::KeyboardModifiers raw_mods = event->modifiers();
  const bool plain_key = !(raw_mods & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier));
  if (m_recordingMacroReg != '\0' && m_macroReplayDepth == 0 && !m_replayingDot) {
    const bool is_stop_q = (m_mode == VimMode::Normal && m_pendingOp == VimOperatorKind::None &&
                            m_pendingPrefix == PendingPrefix::None && m_countDigits.empty() &&
                            plain_key && event->text() == QStringLiteral("q"));
    if (is_stop_q) {
      VimRegisterBank::instance().store_macro(m_recordingMacroReg, m_macroBuffer);
      m_recordingMacroReg = '\0';
      m_macroBuffer.clear();
      reset_dot_stroke();
      event->accept();
      return true;
    }
    m_macroBuffer.push_back(to_recorded_key(event));
  }

  if (is_escape_shortcut(event)) {
    if (!m_replayingDot && m_mode == VimMode::Insert) {
      m_strokeCoreKeys.push_back(to_recorded_key(event));
    }
    set_mode(VimMode::Normal, engine, viewport);
    if (m_mode == VimMode::Normal) reset_dot_stroke();
    event->accept();
    if (viewport && viewport->viewport()) viewport->viewport()->update();
    return true;
  }

  if (m_mode == VimMode::Insert) {
    if (!m_replayingDot) m_strokeCoreKeys.push_back(to_recorded_key(event));
    if (out_delegate_insert) *out_delegate_insert = true;
    return false;
  }

  const bool ctrl = raw_mods.testFlag(Qt::ControlModifier);
  const bool alt = raw_mods.testFlag(Qt::AltModifier);
  const bool meta = raw_mods.testFlag(Qt::MetaModifier);
  if (alt || meta) return false;

  if (ctrl) {
    if (event->key() == Qt::Key_V && !raw_mods.testFlag(Qt::ShiftModifier)) {
      reset_dot_stroke();
      set_mode(m_mode == VimMode::VisualBlock ? VimMode::Normal : VimMode::VisualBlock, engine, viewport);
      event->accept();
      return true;
    }
    if (event->key() == Qt::Key_R && !raw_mods.testFlag(Qt::ShiftModifier) && !read_only && m_mode == VimMode::Normal) {
      clear_pending();
      reset_dot_stroke();
      (void)engine->redo();
      engine->set_cursor(VimMotionEngine::clamp_normal_cursor_on_line(
          engine->piece_table(), engine->selections().primary().active_byte));
      event->accept();
      refresh_vp(viewport);
      return true;
    }
    return false;
  }

  const size_t cur_byte = (m_mode == VimMode::Normal)
                              ? VimMotionEngine::clamp_normal_cursor_on_line(
                                    engine->piece_table(), engine->selections().primary().active_byte)
                              : m_visualActiveByte;
  const PieceTable& pt = engine->piece_table();

  // Handle pending multi-key prefixes (`"`, `r`, `i`/`a` text object, `g`, `f`/`F`/`t`/`T`, `q`, `@`).
  if (m_pendingPrefix != PendingPrefix::None) {
    return handle_pending_prefix(event, cur_byte, engine, viewport, read_only);
  }

  // Arrow keys & Home/End in Normal/Visual/Operator-pending modes.
  switch (event->key()) {
    case Qt::Key_Left:
      if (!m_replayingDot) m_strokeCoreKeys.push_back(to_recorded_key(event));
      apply_motion(VimMotionEngine::motion_h(pt, cur_byte, effective_count()), cur_byte, engine, viewport);
      event->accept();
      return true;
    case Qt::Key_Right:
      if (!m_replayingDot) m_strokeCoreKeys.push_back(to_recorded_key(event));
      apply_motion(VimMotionEngine::motion_l(pt, cur_byte, effective_count()), cur_byte, engine, viewport);
      event->accept();
      return true;
    case Qt::Key_Down:
    case Qt::Key_Up: {
      if (!m_replayingDot) m_strokeCoreKeys.push_back(to_recorded_key(event));
      if (!m_preferredVisualCol.has_value()) {
        const TextPoint tpt = pt.offset_to_point(cur_byte);
        m_preferredVisualCol = pt.visual_column(tpt.line, tpt.column);
      }
      const auto sp = (event->key() == Qt::Key_Down)
                          ? VimMotionEngine::motion_j(pt, cur_byte, effective_count(), m_preferredVisualCol)
                          : VimMotionEngine::motion_k(pt, cur_byte, effective_count(), m_preferredVisualCol);
      apply_motion(sp, cur_byte, engine, viewport, true);
      event->accept();
      return true;
    }
    case Qt::Key_Home:
      if (!m_replayingDot) m_strokeCoreKeys.push_back(to_recorded_key(event));
      apply_motion(VimMotionEngine::motion_line_zero(pt, cur_byte), cur_byte, engine, viewport);
      event->accept();
      return true;
    case Qt::Key_End:
      if (!m_replayingDot) m_strokeCoreKeys.push_back(to_recorded_key(event));
      apply_motion(VimMotionEngine::motion_line_end(pt, cur_byte, effective_count()), cur_byte, engine, viewport);
      event->accept();
      return true;
    default:
      break;
  }

  const QString txt = event->text();
  if (txt.isEmpty() || txt.at(0).unicode() < 0x20u || txt.at(0).unicode() == 0x7Fu) return false;
  const char ch = (txt.size() == 1 && txt.at(0).unicode() < 0x80u)
                      ? static_cast<char>(txt.at(0).unicode())
                      : '\0';

  std::string& active_digits = (m_pendingOp == VimOperatorKind::None) ? m_countDigits : m_opCountDigits;
  if ((ch >= '1' && ch <= '9') || (ch == '0' && !active_digits.empty())) {
    if (active_digits.size() < 7) active_digits.push_back(ch);
    event->accept();
    return true;
  }

  // Record core command key (excluding `.` / `q` / `@` / `:` / `u` which manage history/macros/Ex).
  if (!m_replayingDot && ch != '"' && ch != '.' && ch != 'q' && ch != '@' && ch != ':') {
    m_strokeCoreKeys.push_back(to_recorded_key(event));
  }

  switch (ch) {
    case '"':
      if (m_pendingOp == VimOperatorKind::None) m_pendingPrefix = PendingPrefix::RegisterQuote;
      else { clear_pending(); reset_dot_stroke(); }
      event->accept();
      return true;

    case '.': {
      const auto ovr = explicit_count();
      clear_pending();
      reset_dot_stroke();
      if (!read_only && m_mode == VimMode::Normal) {
        execute_dot_repeat(ovr, engine, viewport);
      }
      event->accept();
      return true;
    }

    case 'q':
      clear_pending();
      reset_dot_stroke();
      if (m_mode == VimMode::Normal && m_recordingMacroReg == '\0') {
        m_pendingPrefix = PendingPrefix::MacroRecordReg;
      }
      event->accept();
      return true;

    case '@':
      if (m_mode == VimMode::Normal && m_pendingOp == VimOperatorKind::None) {
        m_pendingPrefix = PendingPrefix::MacroPlayReg;
      } else {
        clear_pending();
        reset_dot_stroke();
      }
      event->accept();
      return true;

    case ':': {
      const QString prefix = (m_mode == VimMode::Visual || m_mode == VimMode::VisualLine ||
                              m_mode == VimMode::VisualBlock)
                                 ? QStringLiteral("'<,'>")
                                 : QString();
      clear_pending();
      reset_dot_stroke();
      if (m_mode != VimMode::Normal) set_mode(VimMode::Normal, engine, viewport);
      if (m_onExOpen) m_onExOpen(prefix);
      event->accept();
      return true;
    }

    case 'i':
      if (m_pendingOp != VimOperatorKind::None || m_mode == VimMode::Visual || m_mode == VimMode::VisualLine) {
        m_pendingPrefix = PendingPrefix::TextObjInner;
      } else if (!read_only && m_mode == VimMode::Normal) {
        engine->begin_undo_group();
        engine->set_cursor(cur_byte);
        begin_change_insert_mode(engine, viewport);
      } else {
        clear_pending();
        reset_dot_stroke();
      }
      event->accept();
      return true;
    case 'a':
      if (m_pendingOp != VimOperatorKind::None || m_mode == VimMode::Visual || m_mode == VimMode::VisualLine) {
        m_pendingPrefix = PendingPrefix::TextObjAround;
      } else if (!read_only && m_mode == VimMode::Normal) {
        const LineRange lr = pt.line_range(pt.offset_to_point(cur_byte).line);
        const size_t dst = (cur_byte < lr.content_end_byte)
                               ? std::min(lr.content_end_byte, pt.next_codepoint_offset(cur_byte))
                               : lr.content_end_byte;
        engine->begin_undo_group();
        engine->set_cursor(dst);
        begin_change_insert_mode(engine, viewport);
      } else {
        clear_pending();
        reset_dot_stroke();
      }
      event->accept();
      return true;
    case 'I':
      if (!read_only && m_mode == VimMode::VisualBlock) {
        const auto [cur_ln, cur_col] = byte_to_line_cp_col_disp(*engine, m_visualActiveByte);
        const size_t lo_col = std::min(m_visualBlockAnchorCol, cur_col);
        engine->set_box_selection(m_visualBlockAnchorLine, lo_col, cur_ln, lo_col);
        engine->begin_undo_group();
        begin_change_insert_mode(engine, viewport);
      } else if (!read_only && m_mode == VimMode::Normal && m_pendingOp == VimOperatorKind::None) {
        engine->begin_undo_group();
        engine->set_cursor(VimMotionEngine::first_non_blank_on_line(pt, pt.offset_to_point(cur_byte).line));
        begin_change_insert_mode(engine, viewport);
      } else {
        clear_pending();
        reset_dot_stroke();
      }
      event->accept();
      return true;
    case 'A':
      if (!read_only && m_mode == VimMode::VisualBlock) {
        const auto [cur_ln, cur_col] = byte_to_line_cp_col_disp(*engine, m_visualActiveByte);
        const size_t hi_col = std::max(m_visualBlockAnchorCol, cur_col) + 1;
        engine->set_box_selection(m_visualBlockAnchorLine, hi_col, cur_ln, hi_col);
        engine->begin_undo_group();
        begin_change_insert_mode(engine, viewport);
      } else if (!read_only && m_mode == VimMode::Normal && m_pendingOp == VimOperatorKind::None) {
        engine->begin_undo_group();
        engine->set_cursor(pt.line_range(pt.offset_to_point(cur_byte).line).content_end_byte);
        begin_change_insert_mode(engine, viewport);
      } else {
        clear_pending();
        reset_dot_stroke();
      }
      event->accept();
      return true;
    case 'o':
      if (!read_only && m_mode == VimMode::Normal && m_pendingOp == VimOperatorKind::None) {
        const size_t ln = pt.offset_to_point(cur_byte).line;
        const std::string indent = extract_leading_indent(pt, ln);
        const LineRange lr = pt.line_range(ln);
        engine->begin_undo_group();
        engine->set_cursor(lr.content_end_byte);
        engine->insert_text("\n" + indent);
        begin_change_insert_mode(engine, viewport);
      } else {
        clear_pending();
        reset_dot_stroke();
      }
      event->accept();
      return true;
    case 'O':
      if (!read_only && m_mode == VimMode::Normal && m_pendingOp == VimOperatorKind::None) {
        const size_t ln = pt.offset_to_point(cur_byte).line;
        const std::string indent = extract_leading_indent(pt, ln);
        const LineRange lr = pt.line_range(ln);
        engine->begin_undo_group();
        engine->set_cursor(lr.start_byte);
        engine->insert_text(indent + "\n");
        engine->set_cursor(lr.start_byte + indent.size());
        begin_change_insert_mode(engine, viewport);
      } else {
        clear_pending();
        reset_dot_stroke();
      }
      event->accept();
      return true;

    case 'v':
      reset_dot_stroke();
      set_mode(m_mode == VimMode::Visual ? VimMode::Normal : VimMode::Visual, engine, viewport);
      event->accept();
      return true;
    case 'V':
      reset_dot_stroke();
      set_mode(m_mode == VimMode::VisualLine ? VimMode::Normal : VimMode::VisualLine, engine, viewport);
      event->accept();
      return true;

    case 'd': start_or_double_operator(VimOperatorKind::Delete, cur_byte, engine, viewport, read_only); event->accept(); return true;
    case 'c': start_or_double_operator(VimOperatorKind::Change, cur_byte, engine, viewport, read_only); event->accept(); return true;
    case 'y': start_or_double_operator(VimOperatorKind::Yank, cur_byte, engine, viewport, read_only); event->accept(); return true;
    case '>': start_or_double_operator(VimOperatorKind::Indent, cur_byte, engine, viewport, read_only); event->accept(); return true;
    case '<': start_or_double_operator(VimOperatorKind::Dedent, cur_byte, engine, viewport, read_only); event->accept(); return true;

    case 'x':
      if (m_mode != VimMode::Normal) {
        (void)execute_visual_operator(VimOperatorKind::Delete, engine, viewport, read_only);
      } else if (!read_only) {
        const LineRange lr = pt.line_range(pt.offset_to_point(cur_byte).line);
        size_t end_b = cur_byte;
        for (size_t i = 0, n = effective_count(); i < n && end_b < lr.content_end_byte; ++i) {
          end_b = std::min(lr.content_end_byte, pt.next_codepoint_offset(end_b));
        }
        m_pendingOp = VimOperatorKind::Delete;
        (void)apply_span_to_pending_or_visual({cur_byte, end_b, false, true}, engine, viewport, read_only);
      }
      event->accept();
      return true;
    case 'X':
      if (!read_only && m_mode == VimMode::Normal) {
        const LineRange lr = pt.line_range(pt.offset_to_point(cur_byte).line);
        size_t start_b = cur_byte;
        for (size_t i = 0, n = effective_count(); i < n && start_b > lr.start_byte; ++i) {
          start_b = std::max(lr.start_byte, pt.prev_codepoint_offset(start_b));
        }
        m_pendingOp = VimOperatorKind::Delete;
        (void)apply_span_to_pending_or_visual({start_b, cur_byte, false, true}, engine, viewport, read_only);
      } else {
        clear_pending();
        reset_dot_stroke();
      }
      event->accept();
      return true;
    case 's':
      if (m_mode != VimMode::Normal) {
        (void)execute_visual_operator(VimOperatorKind::Change, engine, viewport, read_only);
      } else if (!read_only) {
        const LineRange lr = pt.line_range(pt.offset_to_point(cur_byte).line);
        size_t end_b = cur_byte;
        for (size_t i = 0, n = effective_count(); i < n && end_b < lr.content_end_byte; ++i) {
          end_b = std::min(lr.content_end_byte, pt.next_codepoint_offset(end_b));
        }
        m_pendingOp = VimOperatorKind::Change;
        (void)apply_span_to_pending_or_visual({cur_byte, end_b, false, true}, engine, viewport, read_only);
      }
      event->accept();
      return true;
    case 'S':
      if (!read_only && m_mode == VimMode::Normal) {
        m_pendingOp = VimOperatorKind::Change;
        (void)apply_span_to_pending_or_visual(
            VimOperatorExecutor::linewise_count_span(pt, cur_byte, effective_count()),
            engine, viewport, read_only);
      } else {
        clear_pending();
        reset_dot_stroke();
      }
      event->accept();
      return true;
    case 'D':
      if (m_mode != VimMode::Normal) {
        m_mode = VimMode::VisualLine;
        sync_visual_selection(engine);
        (void)execute_visual_operator(VimOperatorKind::Delete, engine, viewport, read_only);
      } else if (!read_only) {
        const LineRange lr = pt.line_range(pt.offset_to_point(cur_byte).line);
        m_pendingOp = VimOperatorKind::Delete;
        (void)apply_span_to_pending_or_visual({cur_byte, lr.content_end_byte, false, true},
                                              engine, viewport, read_only);
      }
      event->accept();
      return true;
    case 'C':
      if (!read_only && m_mode == VimMode::Normal) {
        const LineRange lr = pt.line_range(pt.offset_to_point(cur_byte).line);
        m_pendingOp = VimOperatorKind::Change;
        (void)apply_span_to_pending_or_visual({cur_byte, lr.content_end_byte, false, true},
                                              engine, viewport, read_only);
      } else {
        clear_pending();
        reset_dot_stroke();
      }
      event->accept();
      return true;
    case 'Y':
      m_pendingOp = VimOperatorKind::Yank;
      (void)apply_span_to_pending_or_visual(
          VimOperatorExecutor::linewise_count_span(pt, cur_byte, effective_count()),
          engine, viewport, read_only);
      event->accept();
      return true;
    case 'J':
      if (!read_only && m_mode == VimMode::Normal) {
        const size_t cnt = effective_count();
        m_strokeEffectiveCount = cnt;
        clear_pending();
        VimOperatorExecutor::join_lines(*engine, cnt);
        m_strokeMutated = true;
        commit_dot_stroke();
        refresh_vp(viewport);
      } else {
        clear_pending();
        reset_dot_stroke();
      }
      event->accept();
      return true;
    case 'r':
      if (!read_only && m_mode == VimMode::Normal && m_pendingOp == VimOperatorKind::None) {
        m_pendingPrefix = PendingPrefix::ReplaceChar;
      } else {
        clear_pending();
        reset_dot_stroke();
      }
      event->accept();
      return true;
    case '~':
      if (m_mode != VimMode::Normal) {
        (void)execute_visual_operator(VimOperatorKind::ToggleCase, engine, viewport, read_only);
      } else if (m_pendingOp == VimOperatorKind::ToggleCase && !read_only) {
        (void)apply_span_to_pending_or_visual(
            VimOperatorExecutor::linewise_count_span(pt, cur_byte, effective_count()),
            engine, viewport, read_only);
      } else if (!read_only) {
        const size_t cnt = effective_count();
        m_strokeEffectiveCount = cnt;
        clear_pending();
        VimOperatorExecutor::toggle_case_at_cursor(*engine, cnt);
        m_strokeMutated = true;
        commit_dot_stroke();
        refresh_vp(viewport);
      }
      event->accept();
      return true;
    case 'p':
    case 'P':
      if (!read_only && m_mode == VimMode::Normal && m_pendingOp == VimOperatorKind::None) {
        const char reg = m_pendingRegister;
        const size_t cnt = effective_count();
        m_strokeEffectiveCount = cnt;
        m_strokeRegister = reg;
        clear_pending();
        VimOperatorExecutor::paste_register(*engine, VimRegisterBank::instance(), reg, ch == 'p', cnt);
        m_strokeMutated = true;
        commit_dot_stroke();
        refresh_vp(viewport);
      } else {
        clear_pending();
        reset_dot_stroke();
      }
      event->accept();
      return true;
    case 'u':
      if (m_mode != VimMode::Normal) {
        (void)execute_visual_operator(VimOperatorKind::Lowercase, engine, viewport, read_only);
      } else if (m_pendingOp == VimOperatorKind::Lowercase && !read_only) {
        (void)apply_span_to_pending_or_visual(
            VimOperatorExecutor::linewise_count_span(pt, cur_byte, effective_count()),
            engine, viewport, read_only);
      } else if (!read_only && m_pendingOp == VimOperatorKind::None) {
        clear_pending();
        reset_dot_stroke();
        (void)engine->undo();
        engine->set_cursor(VimMotionEngine::clamp_normal_cursor_on_line(
            engine->piece_table(), engine->selections().primary().active_byte));
        refresh_vp(viewport);
      } else {
        clear_pending();
        reset_dot_stroke();
      }
      event->accept();
      return true;
    case 'U':
      if (m_mode != VimMode::Normal) {
        (void)execute_visual_operator(VimOperatorKind::Uppercase, engine, viewport, read_only);
      } else if (m_pendingOp == VimOperatorKind::Uppercase && !read_only) {
        (void)apply_span_to_pending_or_visual(
            VimOperatorExecutor::linewise_count_span(pt, cur_byte, effective_count()),
            engine, viewport, read_only);
      } else {
        clear_pending();
        reset_dot_stroke();
      }
      event->accept();
      return true;

    case 'h': apply_motion(VimMotionEngine::motion_h(pt, cur_byte, effective_count()), cur_byte, engine, viewport); event->accept(); return true;
    case 'l': apply_motion(VimMotionEngine::motion_l(pt, cur_byte, effective_count()), cur_byte, engine, viewport); event->accept(); return true;
    case 'j':
    case 'k': {
      if (!m_preferredVisualCol.has_value()) {
        const TextPoint tpt = pt.offset_to_point(cur_byte);
        m_preferredVisualCol = pt.visual_column(tpt.line, tpt.column);
      }
      const auto sp = (ch == 'j')
                          ? VimMotionEngine::motion_j(pt, cur_byte, effective_count(), m_preferredVisualCol)
                          : VimMotionEngine::motion_k(pt, cur_byte, effective_count(), m_preferredVisualCol);
      apply_motion(sp, cur_byte, engine, viewport, true);
      event->accept();
      return true;
    }
    case 'w':
    case 'W': {
      const bool big = (ch == 'W');
      if (m_pendingOp != VimOperatorKind::None) {
        const VimByteSpan w_span = resolve_operator_word_span(
            pt, cur_byte, effective_count(), big, m_pendingOp == VimOperatorKind::Change);
        (void)apply_span_to_pending_or_visual(w_span, engine, viewport, read_only);
      } else {
        apply_motion(VimMotionEngine::motion_w(pt, cur_byte, effective_count(), big),
                     cur_byte, engine, viewport);
      }
      event->accept();
      return true;
    }
    case 'b': apply_motion(VimMotionEngine::motion_b(pt, cur_byte, effective_count(), false), cur_byte, engine, viewport); event->accept(); return true;
    case 'B': apply_motion(VimMotionEngine::motion_b(pt, cur_byte, effective_count(), true), cur_byte, engine, viewport); event->accept(); return true;
    case 'e': apply_motion(VimMotionEngine::motion_e(pt, cur_byte, effective_count(), false), cur_byte, engine, viewport); event->accept(); return true;
    case 'E': apply_motion(VimMotionEngine::motion_e(pt, cur_byte, effective_count(), true), cur_byte, engine, viewport); event->accept(); return true;
    case '0': apply_motion(VimMotionEngine::motion_line_zero(pt, cur_byte), cur_byte, engine, viewport); event->accept(); return true;
    case '^': apply_motion(VimMotionEngine::motion_first_non_blank(pt, cur_byte), cur_byte, engine, viewport); event->accept(); return true;
    case '$': apply_motion(VimMotionEngine::motion_line_end(pt, cur_byte, effective_count()), cur_byte, engine, viewport); event->accept(); return true;
    case 'g': m_pendingPrefix = PendingPrefix::G; event->accept(); return true;
    case 'G': {
      std::optional<size_t> g_cnt = explicit_count();
      if (!g_cnt.has_value() && pt.line_count() >= 2 && pt.byte_length() > 0 &&
          pt.byte_at(pt.byte_length() - 1) == '\n' &&
          pt.line_range(pt.line_count() - 1).start_byte == pt.byte_length()) {
        g_cnt = pt.line_count() - 1;
      }
      apply_motion(VimMotionEngine::motion_G(pt, g_cnt), cur_byte, engine, viewport);
      event->accept();
      return true;
    }
    case '{': apply_motion(VimMotionEngine::motion_paragraph_prev(pt, cur_byte, effective_count()), cur_byte, engine, viewport); event->accept(); return true;
    case '}': apply_motion(VimMotionEngine::motion_paragraph_next(pt, cur_byte, effective_count()), cur_byte, engine, viewport); event->accept(); return true;
    case '%': apply_motion(VimMotionEngine::motion_match_bracket(pt, cur_byte), cur_byte, engine, viewport); event->accept(); return true;

    case 'f': m_pendingPrefix = PendingPrefix::FindForward; event->accept(); return true;
    case 'F': m_pendingPrefix = PendingPrefix::FindBackward; event->accept(); return true;
    case 't': m_pendingPrefix = PendingPrefix::TillForward; event->accept(); return true;
    case 'T': m_pendingPrefix = PendingPrefix::TillBackward; event->accept(); return true;
    case ';':
      if (m_lastCharFind.valid) {
        apply_motion(VimMotionEngine::motion_find_char(
                         pt, cur_byte, m_lastCharFind.kind, m_lastCharFind.codepoint,
                         effective_count(), true),
                     cur_byte, engine, viewport);
      } else {
        clear_pending();
        reset_dot_stroke();
      }
      event->accept();
      return true;
    case ',':
      if (m_lastCharFind.valid) {
        const VimCharFindKind rev = VimMotionEngine::reverse_char_find_kind(m_lastCharFind.kind);
        apply_motion(VimMotionEngine::motion_find_char(
                         pt, cur_byte, rev, m_lastCharFind.codepoint, effective_count(), true),
                     cur_byte, engine, viewport);
      } else {
        clear_pending();
        reset_dot_stroke();
      }
      event->accept();
      return true;

    case '*':
    case '#': {
      const std::string word = VimMotionEngine::word_under_or_after_cursor(pt, cur_byte);
      const bool fwd = (ch == '*');
      if (!word.empty()) {
        m_searchPattern = word;
        m_searchForward = fwd;
        m_searchWholeWord = true;
        apply_motion(VimMotionEngine::motion_search(pt, cur_byte, word, fwd, true, effective_count()),
                     cur_byte, engine, viewport);
      } else {
        clear_pending();
        reset_dot_stroke();
      }
      event->accept();
      return true;
    }
    case '/':
    case '?': {
      const bool fwd = (ch == '/');
      m_searchForward = fwd;
      m_searchWholeWord = false;
      clear_pending();
      reset_dot_stroke();
      if (m_onSearchOpen) m_onSearchOpen(fwd);
      event->accept();
      return true;
    }
    case 'n':
    case 'N': {
      const bool step_fwd = (ch == 'n') ? m_searchForward : !m_searchForward;
      const size_t cnt = effective_count();
      if (m_onSearchStep && m_searchPattern.empty() && m_pendingOp == VimOperatorKind::None) {
        clear_pending();
        reset_dot_stroke();
        for (size_t i = 0; i < cnt; ++i) {
          if (!m_onSearchStep(step_fwd)) break;
        }
        const size_t landed = VimMotionEngine::clamp_normal_cursor_on_line(
            engine->piece_table(), engine->selections().primary().start_byte());
        if (m_mode == VimMode::Normal) engine->set_cursor(landed);
      } else if (!m_searchPattern.empty()) {
        apply_motion(VimMotionEngine::motion_search(pt, cur_byte, m_searchPattern,
                                                    step_fwd, m_searchWholeWord, cnt),
                     cur_byte, engine, viewport);
      } else {
        clear_pending();
        reset_dot_stroke();
      }
      event->accept();
      return true;
    }
    default:
      clear_pending();
      reset_dot_stroke();
      event->accept();
      return true;
  }
}

}  // namespace gridlock::ui::editor
