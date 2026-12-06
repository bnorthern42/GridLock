/**
 * @file VimInputHandler.cpp
 * @brief Stateful Vim modal input processor (`Normal`, `Insert`, `Visual`, `VisualLine`, `VisualBlock`).
 */

#include "VimInputHandler.hpp"
#include "EditorViewport.hpp"

#include <QKeyEvent>

#include <algorithm>

namespace gridlock::ui::editor {

namespace {

using core::editor::LineRange;
using core::editor::PieceTable;
using core::editor::SelectionRange;
using core::editor::TextPoint;
using core::editor::VimCharFindKind;
using core::editor::VimMode;
using core::editor::VimMotionEngine;
using core::editor::VimMotionSpan;

[[nodiscard]] bool is_function_key(int key) noexcept {
  return key >= Qt::Key_F1 && key <= Qt::Key_F35;
}

[[nodiscard]] bool is_escape_shortcut(const QKeyEvent* ev) noexcept {
  if (ev->key() == Qt::Key_Escape) return true;
  const Qt::KeyboardModifiers mods = ev->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
  return mods == Qt::ControlModifier && ev->key() == Qt::Key_BracketLeft;
}

[[nodiscard]] uint32_t first_codepoint_of(const QString& text) noexcept {
  if (text.isEmpty()) return 0;
  if (text.size() >= 2 && text[0].isHighSurrogate() && text[1].isLowSurrogate()) {
    return QChar::surrogateToUcs4(text[0], text[1]);
  }
  return text[0].unicode();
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

[[nodiscard]] std::string extract_leading_indent(const PieceTable& table, size_t line) {
  const std::string txt = table.line_text(line);
  size_t len = 0;
  while (len < txt.size() && (txt[len] == ' ' || txt[len] == '\t')) ++len;
  return txt.substr(0, len);
}

}  // namespace

void VimInputHandler::set_enabled(bool enabled, core::editor::BufferEngine* engine,
                                  EditorViewport* viewport) {
  if (m_enabled == enabled) {
    if (viewport) sync_viewport_cursor_style(viewport);
    return;
  }
  m_enabled = enabled;
  clear_pending();
  m_preferredVisualCol.reset();
  if (enabled) {
    m_mode = VimMode::Normal;
    if (engine) {
      const size_t clamped = VimMotionEngine::clamp_normal_cursor_on_line(
          engine->piece_table(), engine->selections().primary().active_byte);
      engine->set_cursor(clamped);
    }
  } else {
    m_mode = VimMode::Insert;
  }
  sync_viewport_cursor_style(viewport);
}

void VimInputHandler::set_mode(VimMode mode, core::editor::BufferEngine* engine,
                               EditorViewport* viewport) {
  clear_pending();
  const VimMode prev = m_mode;
  m_mode = mode;
  if (engine && mode == VimMode::Normal) {
    const size_t active = engine->selections().primary().active_byte;
    const size_t clamped = VimMotionEngine::clamp_normal_cursor_on_line(engine->piece_table(), active);
    engine->set_cursor(clamped);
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
  QString out = QString::fromStdString(m_countDigits);
  switch (m_pendingPrefix) {
    case PendingPrefix::None: break;
    case PendingPrefix::G: out += QLatin1Char('g'); break;
    case PendingPrefix::FindForward: out += QLatin1Char('f'); break;
    case PendingPrefix::FindBackward: out += QLatin1Char('F'); break;
    case PendingPrefix::TillForward: out += QLatin1Char('t'); break;
    case PendingPrefix::TillBackward: out += QLatin1Char('T'); break;
  }
  return out;
}

void VimInputHandler::set_active_search_pattern(std::string pattern, bool forward, bool whole_word) {
  m_searchPattern = std::move(pattern);
  m_searchForward = forward;
  m_searchWholeWord = whole_word;
}

std::optional<size_t> VimInputHandler::explicit_count() const {
  if (m_countDigits.empty()) return std::nullopt;
  size_t val = 0;
  for (char c : m_countDigits) {
    if (c < '0' || c > '9') break;
    val = std::min<size_t>(1000000u, val * 10u + static_cast<size_t>(c - '0'));
  }
  return val > 0 ? std::optional<size_t>(val) : std::nullopt;
}

size_t VimInputHandler::effective_count() const {
  return explicit_count().value_or(1u);
}

void VimInputHandler::clear_pending() noexcept {
  m_countDigits.clear();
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

void VimInputHandler::apply_motion(const VimMotionSpan& span,
                                   core::editor::BufferEngine* engine,
                                   EditorViewport* viewport,
                                   bool preserve_visual_col) {
  m_lastMotionSpan = span;
  clear_pending();
  if (!span.valid || !engine) return;

  const size_t target = VimMotionEngine::clamp_normal_cursor_on_line(engine->piece_table(), span.target_byte);
  if (!preserve_visual_col) {
    m_preferredVisualCol.reset();
  }

  if (m_mode == VimMode::Normal) {
    engine->set_selection(SelectionRange::caret(target, m_preferredVisualCol));
  } else if (m_mode == VimMode::Visual || m_mode == VimMode::VisualLine || m_mode == VimMode::VisualBlock) {
    m_visualActiveByte = target;
    sync_visual_selection(engine);
  }

  if (viewport) {
    viewport->ensure_primary_caret_visible();
    if (viewport->viewport()) viewport->viewport()->update();
  }
}

bool VimInputHandler::handle_key_press(QKeyEvent* event,
                                       core::editor::BufferEngine* engine,
                                       EditorViewport* viewport,
                                       bool read_only,
                                       bool* out_delegate_insert) {
  if (out_delegate_insert) *out_delegate_insert = false;
  if (!m_enabled || !event || !engine) return false;

  // Debugger & IDE function-key shortcuts (F5, F10, F11, Shift+F11, F12, etc.) ALWAYS pass through!
  if (is_function_key(event->key())) return false;

  if (is_escape_shortcut(event)) {
    set_mode(VimMode::Normal, engine, viewport);
    event->accept();
    if (viewport && viewport->viewport()) viewport->viewport()->update();
    return true;
  }

  if (m_mode == VimMode::Insert) {
    if (out_delegate_insert) *out_delegate_insert = true;
    return false;
  }

  const Qt::KeyboardModifiers mods = event->modifiers();
  const bool ctrl = mods.testFlag(Qt::ControlModifier);
  const bool alt = mods.testFlag(Qt::AltModifier);
  const bool meta = mods.testFlag(Qt::MetaModifier);
  if (alt || meta) return false;

  // Handle Ctrl shortcuts in Normal/Visual modes (`Ctrl+V` VisualBlock, `Ctrl+R` redo).
  if (ctrl) {
    if (event->key() == Qt::Key_V && !mods.testFlag(Qt::ShiftModifier)) {
      if (m_mode == VimMode::VisualBlock) set_mode(VimMode::Normal, engine, viewport);
      else set_mode(VimMode::VisualBlock, engine, viewport);
      event->accept();
      return true;
    }
    if (event->key() == Qt::Key_R && !mods.testFlag(Qt::ShiftModifier) && !read_only && m_mode == VimMode::Normal) {
      clear_pending();
      (void)engine->redo();
      engine->set_cursor(VimMotionEngine::clamp_normal_cursor_on_line(
          engine->piece_table(), engine->selections().primary().active_byte));
      event->accept();
      if (viewport) { viewport->ensure_primary_caret_visible(); viewport->viewport()->update(); }
      return true;
    }
    return false;
  }

  const size_t cur_byte = (m_mode == VimMode::Normal)
                              ? VimMotionEngine::clamp_normal_cursor_on_line(
                                    engine->piece_table(), engine->selections().primary().active_byte)
                              : m_visualActiveByte;
  const PieceTable& pt = engine->piece_table();

  // Handle pending two-key prefix (`g`, `f`, `F`, `t`, `T`).
  if (m_pendingPrefix != PendingPrefix::None) {
    const PendingPrefix pref = m_pendingPrefix;
    const QString txt = event->text();
    const uint32_t cp = first_codepoint_of(txt);
    if (pref == PendingPrefix::G) {
      if (txt == QStringLiteral("g")) {
        apply_motion(VimMotionEngine::motion_gg(pt, explicit_count()), engine, viewport);
        event->accept();
        return true;
      }
      clear_pending();
      event->accept();
      return true;
    }
    if (cp >= 0x20u && cp != 0x7Fu) {
      const VimCharFindKind kind =
          (pref == PendingPrefix::FindForward)    ? VimCharFindKind::FindForward
          : (pref == PendingPrefix::FindBackward) ? VimCharFindKind::FindBackward
          : (pref == PendingPrefix::TillForward)  ? VimCharFindKind::TillForward
                                                  : VimCharFindKind::TillBackward;
      m_lastCharFind = {kind, cp, true};
      apply_motion(VimMotionEngine::motion_find_char(pt, cur_byte, kind, cp, effective_count(), false),
                   engine, viewport);
      event->accept();
      return true;
    }
    return false;
  }

  // Arrow keys & Home/End in Normal/Visual modes.
  switch (event->key()) {
    case Qt::Key_Left:
      apply_motion(VimMotionEngine::motion_h(pt, cur_byte, effective_count()), engine, viewport);
      event->accept();
      return true;
    case Qt::Key_Right:
      apply_motion(VimMotionEngine::motion_l(pt, cur_byte, effective_count()), engine, viewport);
      event->accept();
      return true;
    case Qt::Key_Down: {
      if (!m_preferredVisualCol.has_value()) {
        const TextPoint tpt = pt.offset_to_point(cur_byte);
        m_preferredVisualCol = pt.visual_column(tpt.line, tpt.column);
      }
      apply_motion(VimMotionEngine::motion_j(pt, cur_byte, effective_count(), m_preferredVisualCol),
                   engine, viewport, true);
      event->accept();
      return true;
    }
    case Qt::Key_Up: {
      if (!m_preferredVisualCol.has_value()) {
        const TextPoint tpt = pt.offset_to_point(cur_byte);
        m_preferredVisualCol = pt.visual_column(tpt.line, tpt.column);
      }
      apply_motion(VimMotionEngine::motion_k(pt, cur_byte, effective_count(), m_preferredVisualCol),
                   engine, viewport, true);
      event->accept();
      return true;
    }
    case Qt::Key_Home:
      apply_motion(VimMotionEngine::motion_line_zero(pt, cur_byte), engine, viewport);
      event->accept();
      return true;
    case Qt::Key_End:
      apply_motion(VimMotionEngine::motion_line_end(pt, cur_byte, effective_count()), engine, viewport);
      event->accept();
      return true;
    default:
      break;
  }

  const QString txt = event->text();
  if (txt.isEmpty() || txt.at(0).unicode() < 0x20u || txt.at(0).unicode() == 0x7Fu) {
    return false;
  }
  const char ch = (txt.size() == 1 && txt.at(0).unicode() < 0x80u)
                      ? static_cast<char>(txt.at(0).unicode())
                      : '\0';

  // Count accumulation (`1`..`9`, or `0` when count already started).
  if ((ch >= '1' && ch <= '9') || (ch == '0' && !m_countDigits.empty())) {
    if (m_countDigits.size() < 7) m_countDigits.push_back(ch);
    event->accept();
    return true;
  }

  switch (ch) {
    // Mode transitions
    case 'i':
      if (!read_only && m_mode == VimMode::Normal) {
        engine->set_cursor(cur_byte);
        set_mode(VimMode::Insert, engine, viewport);
      }
      clear_pending();
      event->accept();
      return true;
    case 'I':
      if (!read_only && m_mode == VimMode::Normal) {
        const size_t dst = VimMotionEngine::first_non_blank_on_line(pt, pt.offset_to_point(cur_byte).line);
        engine->set_cursor(dst);
        set_mode(VimMode::Insert, engine, viewport);
      }
      clear_pending();
      event->accept();
      return true;
    case 'a':
      if (!read_only && m_mode == VimMode::Normal) {
        const LineRange lr = pt.line_range(pt.offset_to_point(cur_byte).line);
        const size_t dst = (cur_byte < lr.content_end_byte)
                               ? std::min(lr.content_end_byte, pt.next_codepoint_offset(cur_byte))
                               : lr.content_end_byte;
        engine->set_cursor(dst);
        set_mode(VimMode::Insert, engine, viewport);
      }
      clear_pending();
      event->accept();
      return true;
    case 'A':
      if (!read_only && m_mode == VimMode::Normal) {
        const LineRange lr = pt.line_range(pt.offset_to_point(cur_byte).line);
        engine->set_cursor(lr.content_end_byte);
        set_mode(VimMode::Insert, engine, viewport);
      }
      clear_pending();
      event->accept();
      return true;
    case 'o':
      if (!read_only && m_mode == VimMode::Normal) {
        const size_t ln = pt.offset_to_point(cur_byte).line;
        const std::string indent = extract_leading_indent(pt, ln);
        const LineRange lr = pt.line_range(ln);
        engine->set_cursor(lr.content_end_byte);
        engine->insert_text("\n" + indent);
        set_mode(VimMode::Insert, engine, viewport);
        if (viewport) { viewport->ensure_primary_caret_visible(); viewport->viewport()->update(); }
      }
      clear_pending();
      event->accept();
      return true;
    case 'O':
      if (!read_only && m_mode == VimMode::Normal) {
        const size_t ln = pt.offset_to_point(cur_byte).line;
        const std::string indent = extract_leading_indent(pt, ln);
        const LineRange lr = pt.line_range(ln);
        engine->set_cursor(lr.start_byte);
        engine->insert_text(indent + "\n");
        engine->set_cursor(lr.start_byte + indent.size());
        set_mode(VimMode::Insert, engine, viewport);
        if (viewport) { viewport->ensure_primary_caret_visible(); viewport->viewport()->update(); }
      }
      clear_pending();
      event->accept();
      return true;
    case 'v':
      set_mode(m_mode == VimMode::Visual ? VimMode::Normal : VimMode::Visual, engine, viewport);
      event->accept();
      return true;
    case 'V':
      set_mode(m_mode == VimMode::VisualLine ? VimMode::Normal : VimMode::VisualLine, engine, viewport);
      event->accept();
      return true;

    // Undo (`u`) in Normal mode
    case 'u':
      if (!read_only && m_mode == VimMode::Normal) {
        clear_pending();
        (void)engine->undo();
        engine->set_cursor(VimMotionEngine::clamp_normal_cursor_on_line(
            engine->piece_table(), engine->selections().primary().active_byte));
        if (viewport) { viewport->ensure_primary_caret_visible(); viewport->viewport()->update(); }
      }
      event->accept();
      return true;

    // Core & counted motions
    case 'h':
      apply_motion(VimMotionEngine::motion_h(pt, cur_byte, effective_count()), engine, viewport);
      event->accept();
      return true;
    case 'l':
      apply_motion(VimMotionEngine::motion_l(pt, cur_byte, effective_count()), engine, viewport);
      event->accept();
      return true;
    case 'j': {
      if (!m_preferredVisualCol.has_value()) {
        const TextPoint tpt = pt.offset_to_point(cur_byte);
        m_preferredVisualCol = pt.visual_column(tpt.line, tpt.column);
      }
      apply_motion(VimMotionEngine::motion_j(pt, cur_byte, effective_count(), m_preferredVisualCol),
                   engine, viewport, true);
      event->accept();
      return true;
    }
    case 'k': {
      if (!m_preferredVisualCol.has_value()) {
        const TextPoint tpt = pt.offset_to_point(cur_byte);
        m_preferredVisualCol = pt.visual_column(tpt.line, tpt.column);
      }
      apply_motion(VimMotionEngine::motion_k(pt, cur_byte, effective_count(), m_preferredVisualCol),
                   engine, viewport, true);
      event->accept();
      return true;
    }
    case 'w':
      apply_motion(VimMotionEngine::motion_w(pt, cur_byte, effective_count(), false), engine, viewport);
      event->accept();
      return true;
    case 'W':
      apply_motion(VimMotionEngine::motion_w(pt, cur_byte, effective_count(), true), engine, viewport);
      event->accept();
      return true;
    case 'b':
      apply_motion(VimMotionEngine::motion_b(pt, cur_byte, effective_count(), false), engine, viewport);
      event->accept();
      return true;
    case 'B':
      apply_motion(VimMotionEngine::motion_b(pt, cur_byte, effective_count(), true), engine, viewport);
      event->accept();
      return true;
    case 'e':
      apply_motion(VimMotionEngine::motion_e(pt, cur_byte, effective_count(), false), engine, viewport);
      event->accept();
      return true;
    case 'E':
      apply_motion(VimMotionEngine::motion_e(pt, cur_byte, effective_count(), true), engine, viewport);
      event->accept();
      return true;
    case '0':
      apply_motion(VimMotionEngine::motion_line_zero(pt, cur_byte), engine, viewport);
      event->accept();
      return true;
    case '^':
      apply_motion(VimMotionEngine::motion_first_non_blank(pt, cur_byte), engine, viewport);
      event->accept();
      return true;
    case '$':
      apply_motion(VimMotionEngine::motion_line_end(pt, cur_byte, effective_count()), engine, viewport);
      event->accept();
      return true;
    case 'g':
      m_pendingPrefix = PendingPrefix::G;
      event->accept();
      return true;
    case 'G':
      apply_motion(VimMotionEngine::motion_G(pt, explicit_count()), engine, viewport);
      event->accept();
      return true;
    case '{':
      apply_motion(VimMotionEngine::motion_paragraph_prev(pt, cur_byte, effective_count()), engine, viewport);
      event->accept();
      return true;
    case '}':
      apply_motion(VimMotionEngine::motion_paragraph_next(pt, cur_byte, effective_count()), engine, viewport);
      event->accept();
      return true;
    case '%':
      apply_motion(VimMotionEngine::motion_match_bracket(pt, cur_byte), engine, viewport);
      event->accept();
      return true;

    // Intra-line character find & repeats
    case 'f': m_pendingPrefix = PendingPrefix::FindForward; event->accept(); return true;
    case 'F': m_pendingPrefix = PendingPrefix::FindBackward; event->accept(); return true;
    case 't': m_pendingPrefix = PendingPrefix::TillForward; event->accept(); return true;
    case 'T': m_pendingPrefix = PendingPrefix::TillBackward; event->accept(); return true;
    case ';':
      if (m_lastCharFind.valid) {
        apply_motion(VimMotionEngine::motion_find_char(
                         pt, cur_byte, m_lastCharFind.kind, m_lastCharFind.codepoint,
                         effective_count(), true),
                     engine, viewport);
      } else {
        clear_pending();
      }
      event->accept();
      return true;
    case ',':
      if (m_lastCharFind.valid) {
        const VimCharFindKind rev = VimMotionEngine::reverse_char_find_kind(m_lastCharFind.kind);
        apply_motion(VimMotionEngine::motion_find_char(
                         pt, cur_byte, rev, m_lastCharFind.codepoint, effective_count(), true),
                     engine, viewport);
      } else {
        clear_pending();
      }
      event->accept();
      return true;

    // Word-under-cursor `*` / `#` and `/` / `?` / `n` / `N` search motions
    case '*':
    case '#': {
      const std::string word = VimMotionEngine::word_under_or_after_cursor(pt, cur_byte);
      const bool fwd = (ch == '*');
      if (!word.empty()) {
        m_searchPattern = word;
        m_searchForward = fwd;
        m_searchWholeWord = true;
        apply_motion(VimMotionEngine::motion_search(pt, cur_byte, word, fwd, true, effective_count()),
                     engine, viewport);
      } else {
        clear_pending();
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
      if (m_onSearchOpen) m_onSearchOpen(fwd);
      event->accept();
      return true;
    }
    case 'n':
    case 'N': {
      const bool same_dir = (ch == 'n');
      const bool step_fwd = same_dir ? m_searchForward : !m_searchForward;
      const size_t cnt = effective_count();
      clear_pending();
      if (m_onSearchStep && m_searchPattern.empty()) {
        for (size_t i = 0; i < cnt; ++i) {
          if (!m_onSearchStep(step_fwd)) break;
        }
        const size_t landed = VimMotionEngine::clamp_normal_cursor_on_line(
            engine->piece_table(), engine->selections().primary().start_byte());
        if (m_mode == VimMode::Normal) engine->set_cursor(landed);
      } else if (!m_searchPattern.empty()) {
        apply_motion(VimMotionEngine::motion_search(pt, cur_byte, m_searchPattern,
                                                    step_fwd, m_searchWholeWord, cnt),
                     engine, viewport);
      }
      event->accept();
      return true;
    }
    default:
      // In Normal/Visual mode, absorb unmapped printable keys without inserting literal characters!
      clear_pending();
      event->accept();
      return true;
  }
}

}  // namespace gridlock::ui::editor
