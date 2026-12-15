/**
 * @file VimInputHandler.cpp
 * @brief Stateful Vim modal lifecycle, Visual / Visual Block selection & operator execution,
 *        `.` dot-repeat replay, and `q`/`@` macro playback.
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
using core::editor::SelectionRange;
using core::editor::TextPoint;
using core::editor::VimByteSpan;
using core::editor::VimCharFindKind;
using core::editor::VimMode;
using core::editor::VimMotionEngine;
using core::editor::VimMotionSpan;
using core::editor::VimTextObjectResolver;

[[nodiscard]] uint32_t first_cp_of_qstr(const QString& text) noexcept {
  if (text.isEmpty()) return 0;
  if (text.size() >= 2 && text[0].isHighSurrogate() && text[1].isLowSurrogate()) {
    return QChar::surrogateToUcs4(text[0], text[1]);
  }
  return text[0].unicode();
}

[[nodiscard]] VimRecordedKey to_rec_key(const QKeyEvent* ev) {
  return VimRecordedKey{ev->key(), static_cast<int>(ev->modifiers()), ev->text().toStdString()};
}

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
  return eng.byte_to_line_codepoint_col(byte_off);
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

void VimInputHandler::reset_dot_stroke() noexcept {
  m_strokeCoreKeys.clear();
  m_strokeRegister = '\0';
  m_strokeEffectiveCount = 1;
  m_strokeMutated = false;
}

void VimInputHandler::commit_dot_stroke() noexcept {
  if (!m_replayingDot && m_strokeMutated && !m_strokeCoreKeys.empty()) {
    m_lastDotCoreKeys = std::move(m_strokeCoreKeys);
    m_lastDotRegister = m_strokeRegister;
    m_lastDotCount = std::max<size_t>(1, m_strokeEffectiveCount);
  }
  reset_dot_stroke();
}

void VimInputHandler::execute_dot_repeat(std::optional<size_t> override_count,
                                         core::editor::BufferEngine* engine,
                                         EditorViewport* viewport) {
  if (!engine || !m_keyReplayFn || m_lastDotCoreKeys.empty() || m_replayingDot) return;
  if (override_count.has_value()) {
    m_lastDotCount = std::max<size_t>(1, override_count.value());
  }
  const size_t cnt = m_lastDotCount;
  const char reg = m_lastDotRegister;
  const auto keys = m_lastDotCoreKeys;

  m_replayingDot = true;
  engine->begin_undo_group();
  if (reg != '\0') {
    m_keyReplayFn('"', Qt::ShiftModifier, QStringLiteral("\""));
    const char16_t rq = static_cast<unsigned char>(reg);
    m_keyReplayFn(static_cast<int>(QChar::toUpper(rq)),
                  QChar::isUpper(rq) ? Qt::ShiftModifier : Qt::NoModifier,
                  QString(QChar(rq)));
  }
  if (cnt > 1) {
    const std::string digits = std::to_string(cnt);
    for (char d : digits) {
      m_keyReplayFn(static_cast<int>(d), Qt::NoModifier, QString(QLatin1Char(d)));
    }
  }
  for (const auto& rk : keys) {
    m_keyReplayFn(rk.key, Qt::KeyboardModifiers(rk.modifiers),
                  QString::fromUtf8(rk.text.data(), static_cast<qsizetype>(rk.text.size())));
  }
  if (m_mode != VimMode::Normal) {
    set_mode(VimMode::Normal, engine, viewport);
  }
  engine->end_undo_group();
  engine->seal_undo_coalescing();
  m_replayingDot = false;
  reset_dot_stroke();
  refresh_vp(viewport);
}

void VimInputHandler::execute_macro_playback(char reg_ch,
                                             size_t count,
                                             core::editor::BufferEngine* engine,
                                             EditorViewport* viewport) {
  if (!engine || !m_keyReplayFn || m_macroReplayDepth >= 16u) return;
  const char actual_reg = (reg_ch == '@') ? m_lastPlayedMacroReg : reg_ch;
  if (actual_reg == '\0') return;
  const auto macro_keys = VimRegisterBank::instance().load_macro(actual_reg);
  m_lastPlayedMacroReg = static_cast<char>(std::tolower(static_cast<unsigned char>(actual_reg)));
  if (macro_keys.empty()) return;

  ++m_macroReplayDepth;
  engine->begin_undo_group();
  const size_t n = std::max<size_t>(1, count);
  for (size_t iter = 0; iter < n; ++iter) {
    for (const auto& rk : macro_keys) {
      m_keyReplayFn(rk.key, Qt::KeyboardModifiers(rk.modifiers),
                    QString::fromUtf8(rk.text.data(), static_cast<qsizetype>(rk.text.size())));
    }
  }
  engine->end_undo_group();
  engine->seal_undo_coalescing();
  --m_macroReplayDepth;
  refresh_vp(viewport);
}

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
  m_strokeMutated = true;
  clear_pending();
  m_mode = VimMode::Insert;
  sync_viewport_cursor_style(viewport);
  refresh_vp(viewport);
}

void VimInputHandler::set_enabled(bool enabled, core::editor::BufferEngine* engine,
                                  EditorViewport* viewport) {
  close_insert_undo_group(engine);
  clear_pending();
  reset_dot_stroke();
  m_recordingMacroReg = '\0';
  m_macroBuffer.clear();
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
  const VimMode prev = m_mode;
  const bool wasVisual =
      (prev == VimMode::Visual || prev == VimMode::VisualLine || prev == VimMode::VisualBlock);
  if (wasVisual && mode != prev && engine && !engine->selections().ranges().empty()) {
    size_t minLine = (std::numeric_limits<size_t>::max)();
    size_t maxLine = 0;
    const size_t docLen = engine->byte_length();
    for (const auto& r : engine->selections().ranges()) {
      const size_t sLn = engine->offset_to_point((std::min)(r.start_byte(), docLen)).line;
      size_t eProbe = (std::min)(r.end_byte(), docLen);
      if (eProbe > r.start_byte() && eProbe > 0 && engine->piece_table().byte_at(eProbe - 1) == '\n') {
        --eProbe;
      }
      const size_t eLn = engine->offset_to_point(eProbe).line;
      minLine = (std::min)(minLine, (std::min)(sLn, eLn));
      maxLine = (std::max)(maxLine, (std::max)(sLn, eLn));
    }
    if (minLine != (std::numeric_limits<size_t>::max)()) {
      m_visualMarkStartLine = static_cast<int>(minLine) + 1;
      m_visualMarkEndLine = static_cast<int>(maxLine) + 1;
    }
  }
  if (prev == VimMode::Insert && mode != VimMode::Insert) {
    close_insert_undo_group(engine);
    commit_dot_stroke();
  }
  clear_pending();
  m_mode = mode;
  if (engine && mode == VimMode::Normal) {
    const size_t active = engine->selections().ranges().front().active_byte;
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
  QString base;
  switch (m_mode) {
    case VimMode::Normal: base = QStringLiteral("-- NORMAL --"); break;
    case VimMode::Insert: base = QStringLiteral("-- INSERT --"); break;
    case VimMode::Visual: base = QStringLiteral("-- VISUAL --"); break;
    case VimMode::VisualLine: base = QStringLiteral("-- VISUAL LINE --"); break;
    case VimMode::VisualBlock: base = QStringLiteral("-- VISUAL BLOCK --"); break;
  }
  if (m_recordingMacroReg != '\0') {
    base += QStringLiteral(" recording @") + QLatin1Char(m_recordingMacroReg);
  }
  return base;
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
    case PendingPrefix::MacroRecordReg: out += QLatin1Char('q'); break;
    case PendingPrefix::MacroPlayReg: out += QLatin1Char('@'); break;
    case PendingPrefix::Z: out += QLatin1Char('z'); break;
  }
  return out;
}

void VimInputHandler::set_active_search_pattern(std::string pattern, SearchDirection direction,
                                                SearchMatchMode match_mode) {
  m_searchPattern = std::move(pattern);
  m_searchForward = (direction == SearchDirection::Forward);
  m_searchWholeWord = (match_mode == SearchMatchMode::WholeWord);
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
                                  ? (std::min)(lr.content_end_byte, pt.next_codepoint_offset(m_visualActiveByte))
                                  : m_visualActiveByte;
      engine->set_selection({m_visualAnchorByte, incl_end, m_preferredVisualCol});
    } else {
      const LineRange lr = pt.line_range(pt.offset_to_point(m_visualAnchorByte).line);
      const size_t incl_anchor = (m_visualAnchorByte < lr.content_end_byte)
                                     ? (std::min)(lr.content_end_byte, pt.next_codepoint_offset(m_visualAnchorByte))
                                     : m_visualAnchorByte;
      engine->set_selection({incl_anchor, m_visualActiveByte, m_preferredVisualCol});
    }
  } else if (m_mode == VimMode::VisualLine) {
    const size_t ln_a = pt.offset_to_point(m_visualAnchorByte).line;
    const size_t ln_b = pt.offset_to_point(m_visualActiveByte).line;
    const size_t lo = (std::min)(ln_a, ln_b);
    const size_t hi = (std::max)(ln_a, ln_b);
    const size_t start_b = pt.line_range(lo).start_byte;
    const size_t end_b = pt.line_range(hi).end_byte;
    if (ln_b >= ln_a) engine->set_selection({start_b, end_b, m_preferredVisualCol});
    else engine->set_selection({end_b, start_b, m_preferredVisualCol});
  } else if (m_mode == VimMode::VisualBlock) {
    const auto [cur_ln, cur_col] = byte_to_line_cp_col(*engine, m_visualActiveByte);
    const size_t lo_col = (std::min)(m_visualBlockAnchorCol, cur_col);
    const size_t hi_col = (std::max)(m_visualBlockAnchorCol, cur_col) + 1;
    engine->set_box_selection(m_visualBlockAnchorLine, lo_col, cur_ln, hi_col);
  }
}

bool VimInputHandler::apply_span_to_pending_or_visual(const VimByteSpan& span,
                                                      core::editor::BufferEngine* engine,
                                                      EditorViewport* viewport,
                                                      bool read_only) {
  if (!span.valid || !engine) {
    clear_pending();
    reset_dot_stroke();
    return false;
  }
  if (m_pendingOp != VimOperatorKind::None) {
    const VimOperatorKind op = m_pendingOp;
    const char reg = m_pendingRegister;
    m_strokeEffectiveCount = effective_count();
    m_strokeRegister = reg;
    clear_pending();
    if (read_only && op != VimOperatorKind::Yank) {
      reset_dot_stroke();
      return false;
    }
    bool enter_insert = false;
    (void)VimOperatorExecutor::apply_operator(
        op, span, reg, *engine, VimRegisterBank::instance(), &enter_insert);
    if (enter_insert) {
      begin_change_insert_mode(engine, viewport);
    } else {
      if (op != VimOperatorKind::Yank) {
        m_strokeMutated = true;
        commit_dot_stroke();
      } else {
        reset_dot_stroke();
      }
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
    reset_dot_stroke();
    return false;
  }

  // Multi-line rectangular Visual Block (`Ctrl+V`) backed by `SelectionSet::setBoxSelection`!
  if (m_mode == VimMode::VisualBlock) {
    std::vector<SelectionRange> ranges(engine->selections().ranges().begin(),
                                       engine->selections().ranges().end());
    std::sort(ranges.begin(), ranges.end(), [](const SelectionRange& a, const SelectionRange& b) {
      return a.start_byte() < b.start_byte();
    });
    const char reg = m_pendingRegister;
    const size_t top_byte = ranges.empty() ? 0 : ranges.front().start_byte();
    clear_pending();

    if (op == VimOperatorKind::Yank || op == VimOperatorKind::Delete || op == VimOperatorKind::Change) {
      std::string block_yank;
      for (size_t i = 0; i < ranges.size(); ++i) {
        if (i > 0) block_yank.push_back('\n');
        block_yank.append(engine->slice(ranges[i].start_byte(), ranges[i].byte_length()));
      }
      VimRegisterBank::instance().store(reg, block_yank, VimRegisterShape::Characterwise,
                                        op == VimOperatorKind::Yank ? VimRegisterOp::Yank : VimRegisterOp::Delete);

      if (op == VimOperatorKind::Yank) {
        engine->set_cursor(top_byte);
        set_mode(VimMode::Normal, engine, viewport);
        reset_dot_stroke();
        refresh_vp(viewport);
        return true;
      }
      if (op == VimOperatorKind::Delete) {
        engine->begin_undo_group();
        for (size_t i = ranges.size(); i-- > 0;) {
          if (!ranges[i].is_caret()) {
            engine->replace_range(ranges[i].start_byte(), ranges[i].byte_length(), "");
          }
        }
        engine->end_undo_group();
        engine->seal_undo_coalescing();
        engine->set_cursor(VimMotionEngine::clamp_normal_cursor_on_line(engine->piece_table(), top_byte));
        m_strokeMutated = true;
        commit_dot_stroke();
        set_mode(VimMode::Normal, engine, viewport);
        refresh_vp(viewport);
        return true;
      }
      std::vector<SelectionRange> post_carets;
      post_carets.reserve(ranges.size());
      size_t removed_before = 0;
      for (const auto& r : ranges) {
        post_carets.push_back(SelectionRange::caret(r.start_byte() - removed_before));
        if (!r.is_caret()) removed_before += r.byte_length();
      }
      engine->begin_undo_group();
      for (size_t i = ranges.size(); i-- > 0;) {
        if (!ranges[i].is_caret()) {
          engine->replace_range(ranges[i].start_byte(), ranges[i].byte_length(), "");
        }
      }
      if (!post_carets.empty()) {
        engine->set_selections(std::move(post_carets), 0);
      }
      begin_change_insert_mode(engine, viewport);
      return true;
    }

    // Apply non-yank/delete/change block operators (`>`, `<`, `gU`, `gu`, `~`) across every
    // rectangular slice in reverse byte order without clobbering `VimRegisterBank`.
    engine->begin_undo_group();
    bool enter_insert = false;
    for (size_t i = ranges.size(); i-- > 0;) {
      const VimByteSpan slice_span{ranges[i].start_byte(), ranges[i].end_byte(), false, true};
      (void)VimOperatorExecutor::apply_operator(
          op, slice_span, reg, *engine, VimRegisterBank::instance(), &enter_insert);
    }
    engine->end_undo_group();
    engine->seal_undo_coalescing();
    engine->set_cursor(VimMotionEngine::clamp_normal_cursor_on_line(engine->piece_table(), top_byte));
    m_strokeMutated = true;
    commit_dot_stroke();
    set_mode(VimMode::Normal, engine, viewport);
    refresh_vp(viewport);
    return true;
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
    if (op != VimOperatorKind::Yank) {
      m_strokeMutated = true;
      commit_dot_stroke();
    } else {
      reset_dot_stroke();
    }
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
    reset_dot_stroke();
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
    reset_dot_stroke();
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
  if (m_mode == VimMode::Normal) reset_dot_stroke();
  if (!span.valid || !engine) return;

  const size_t target = VimMotionEngine::clamp_normal_cursor_on_line(engine->piece_table(), span.target_byte);
  const size_t target_line = engine->offset_to_point(target).line;
  if (engine->is_line_hidden(target_line)) {
    if (engine->unfold_line(target_line)) {
      if (viewport) viewport->refresh_virtual_layout();
      if (m_onFoldChanged) m_onFoldChanged();
    }
  }
  if (!preserve_visual_col) m_preferredVisualCol.reset();

  if (m_mode == VimMode::Normal) {
    engine->set_selection(SelectionRange::caret(target, m_preferredVisualCol));
  } else if (m_mode == VimMode::Visual || m_mode == VimMode::VisualLine || m_mode == VimMode::VisualBlock) {
    m_visualActiveByte = target;
    sync_visual_selection(engine);
  }
  refresh_vp(viewport);
}

bool VimInputHandler::handle_pending_prefix(QKeyEvent* event,
                                            size_t cur_byte,
                                            core::editor::BufferEngine* engine,
                                            EditorViewport* viewport,
                                            bool read_only) {
  const PendingPrefix pref = m_pendingPrefix;
  m_pendingPrefix = PendingPrefix::None;
  const PieceTable& pt = engine->piece_table();
  const QString txt = event->text();
  const uint32_t cp = first_cp_of_qstr(txt);
  const char sub_ch = (txt.size() == 1 && txt.at(0).unicode() < 0x80u)
                          ? static_cast<char>(txt.at(0).unicode())
                          : '\0';

  if (pref == PendingPrefix::MacroRecordReg) {
    clear_pending();
    reset_dot_stroke();
    if ((sub_ch >= 'a' && sub_ch <= 'z') || (sub_ch >= 'A' && sub_ch <= 'Z') ||
        (sub_ch >= '0' && sub_ch <= '9')) {
      m_recordingMacroReg = sub_ch;
      m_macroBuffer.clear();
    }
    event->accept();
    return true;
  }
  if (pref == PendingPrefix::MacroPlayReg) {
    const size_t cnt = effective_count();
    clear_pending();
    reset_dot_stroke();
    if (sub_ch == '@' || (sub_ch >= 'a' && sub_ch <= 'z') ||
        (sub_ch >= 'A' && sub_ch <= 'Z') || (sub_ch >= '0' && sub_ch <= '9')) {
      execute_macro_playback(sub_ch, cnt, engine, viewport);
    }
    event->accept();
    return true;
  }
  if (pref == PendingPrefix::RegisterQuote) {
    if (sub_ch != '\0' && cp >= 0x20u && cp != 0x7Fu) {
      m_pendingRegister = sub_ch;
      m_strokeRegister = sub_ch;
    } else {
      clear_pending();
      reset_dot_stroke();
    }
    event->accept();
    return true;
  }
  if (pref == PendingPrefix::ReplaceChar) {
    if (!m_replayingDot) m_strokeCoreKeys.push_back(to_rec_key(event));
    const size_t cnt = effective_count();
    m_strokeEffectiveCount = cnt;
    clear_pending();
    if (!read_only && cp >= 0x20u && cp != 0x7Fu) {
      VimOperatorExecutor::replace_chars_at_cursor(*engine, cp, cnt);
      m_strokeMutated = true;
      commit_dot_stroke();
      refresh_vp(viewport);
    } else {
      reset_dot_stroke();
    }
    event->accept();
    return true;
  }
  if (pref == PendingPrefix::TextObjInner || pref == PendingPrefix::TextObjAround) {
    if (!m_replayingDot) m_strokeCoreKeys.push_back(to_rec_key(event));
    if (sub_ch != '\0') {
      const VimByteSpan obj_span = VimTextObjectResolver::resolve(
          pt, cur_byte, pref == PendingPrefix::TextObjInner, sub_ch,
          effective_count(), m_astAncestorFn);
      (void)apply_span_to_pending_or_visual(obj_span, engine, viewport, read_only);
    } else {
      clear_pending();
      reset_dot_stroke();
    }
    event->accept();
    return true;
  }
  if (pref == PendingPrefix::G) {
    if (!m_replayingDot) m_strokeCoreKeys.push_back(to_rec_key(event));
    if (sub_ch == 'g') {
      apply_motion(VimMotionEngine::motion_gg(pt, explicit_count()), cur_byte, engine, viewport);
    } else if (sub_ch == 'U' && !read_only) {
      start_or_double_operator(VimOperatorKind::Uppercase, cur_byte, engine, viewport, read_only);
    } else if (sub_ch == 'u' && !read_only) {
      start_or_double_operator(VimOperatorKind::Lowercase, cur_byte, engine, viewport, read_only);
    } else if (sub_ch == '~' && !read_only) {
      start_or_double_operator(VimOperatorKind::ToggleCase, cur_byte, engine, viewport, read_only);
    } else if (sub_ch == 'a') {
      clear_pending();
      reset_dot_stroke();
      if (m_onCodeAction) m_onCodeAction();
    } else {
      clear_pending();
      reset_dot_stroke();
    }
    event->accept();
    return true;
  }
  if (pref == PendingPrefix::Z) {
    if (!m_replayingDot) m_strokeCoreKeys.push_back(to_rec_key(event));
    if (m_onFoldEnsure) {
      m_onFoldEnsure();
    } else if (engine->fold_tree().empty()) {
      engine->fold_tree().set_spans(core::editor::FoldRangeEngine::extract(pt));
    }

    if (sub_ch == 'j' || sub_ch == 'k') {
      const auto sp = (sub_ch == 'j')
                          ? VimMotionEngine::motion_zj(pt, engine->fold_tree(), cur_byte, effective_count())
                          : VimMotionEngine::motion_zk(pt, engine->fold_tree(), cur_byte, effective_count());
      apply_motion(sp, cur_byte, engine, viewport);
      event->accept();
      return true;
    }

    if (m_pendingOp == VimOperatorKind::None) {
      const size_t cur_ln = pt.offset_to_point(cur_byte).line;
      bool fold_changed = false;
      switch (sub_ch) {
        case 'a':
        case 'A':
          fold_changed = engine->fold_tree().toggle_fold_at(cur_ln, sub_ch == 'A').has_value();
          break;
        case 'o':
        case 'O':
          fold_changed = engine->fold_tree().open_fold_at(cur_ln, sub_ch == 'O');
          break;
        case 'c':
        case 'C':
          fold_changed = engine->fold_tree().close_fold_at(cur_ln, sub_ch == 'C').has_value();
          break;
        case 'M':
          fold_changed = engine->fold_tree().close_all();
          break;
        case 'R':
          fold_changed = engine->fold_tree().open_all();
          break;
        case 'z':
        case 't':
        case 'b':
          break;
        default:
          break;
      }
      clear_pending();
      reset_dot_stroke();
      if (fold_changed) {
        const size_t caret_ln = pt.offset_to_point(engine->selections().primary().active_byte).line;
        if (engine->is_line_hidden(caret_ln)) {
          const size_t hdr = engine->fold_tree().visible_header_for_line(caret_ln);
          const size_t dst = VimMotionEngine::clamp_normal_cursor_on_line(
              pt, VimMotionEngine::first_non_blank_on_line(pt, hdr));
          if (m_mode == VimMode::Normal) {
            engine->set_cursor(dst);
          } else {
            m_visualActiveByte = dst;
            sync_visual_selection(engine);
          }
        }
        if (viewport) viewport->refresh_virtual_layout();
        if (m_onFoldChanged) m_onFoldChanged();
      }
      refresh_vp(viewport);
      event->accept();
      return true;
    }

    clear_pending();
    reset_dot_stroke();
    event->accept();
    return true;
  }
  if (cp >= 0x20u && cp != 0x7Fu) {
    if (!m_replayingDot) m_strokeCoreKeys.push_back(to_rec_key(event));
    const VimCharFindKind kind =
        (pref == PendingPrefix::FindForward)    ? VimCharFindKind::FindForward
        : (pref == PendingPrefix::FindBackward) ? VimCharFindKind::FindBackward
        : (pref == PendingPrefix::TillForward)  ? VimCharFindKind::TillForward
                                                : VimCharFindKind::TillBackward;
    m_lastCharFind = {kind, cp, true};
    apply_motion(VimMotionEngine::motion_find_char(pt, cur_byte, kind, cp, effective_count(), false),
                 cur_byte, engine, viewport);
    event->accept();
    return true;
  }
  return false;
}

}  // namespace gridlock::ui::editor
