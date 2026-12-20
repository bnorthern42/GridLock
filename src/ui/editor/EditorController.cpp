/**
 * @file EditorController.cpp
 * @brief Event-filter input controller routing keyboard, IME, mouse, wheel, and multi-cursor
 *        clipboard interactions onto `EditorViewport` and `BufferEngine`.
 */

#include "EditorController.hpp"

#include <QClipboard>
#include <QEvent>
#include <QGuiApplication>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QScrollBar>
#include <QStyleHints>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gridlock::ui::editor {

namespace {

[[nodiscard]] bool is_word_cp(uint32_t cp) noexcept {
  return (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') || (cp >= '0' && cp <= '9') ||
         cp == '_' || cp >= 0x80u;
}

[[nodiscard]] uint32_t decode_cp_at(const core::editor::PieceTable& table, size_t offset) {
  if (offset >= table.byte_length()) return 0;
  const std::string sub = table.slice(offset, 4);
  size_t next = 0;
  return core::editor::utf8::decode_next(sub, 0, &next);
}

[[nodiscard]] bool lookup_surround_close(char open_ch, char* close_out) noexcept {
  switch (open_ch) {
    case '(': *close_out = ')'; return true;
    case '[': *close_out = ']'; return true;
    case '{': *close_out = '}'; return true;
    case '"': *close_out = '"'; return true;
    case '\'': *close_out = '\''; return true;
    default: return false;
  }
}

[[nodiscard]] std::vector<std::string> split_lines_preserve_empty(std::string_view text) {
  std::vector<std::string> out;
  for (size_t pos = 0;;) {
    const size_t nl = text.find('\n', pos);
    const size_t end = (nl == std::string_view::npos) ? text.size() : nl;
    std::string line(text.substr(pos, end - pos));
    if (!line.empty() && line.back() == '\r') line.pop_back();
    out.push_back(std::move(line));
    if (nl == std::string_view::npos) break;
    pos = nl + 1;
  }
  return out;
}

void extend_primary_selection(core::editor::BufferEngine* eng, size_t byte_pos) {
  std::vector<core::editor::SelectionRange> updated(eng->selections().ranges().begin(),
                                                    eng->selections().ranges().end());
  const size_t p_idx = eng->selections().primary_index();
  updated[p_idx].active_byte = byte_pos;
  eng->set_selections(std::move(updated), p_idx);
}

}  // namespace

EditorController::EditorController(EditorViewport* viewport, QObject* parent) : QObject(parent) {
  m_vimHandler.set_key_replay_callback([this](int key, Qt::KeyboardModifiers mods, const QString& text) {
    QKeyEvent synth(QEvent::KeyPress, key, mods, text);
    (void)handle_key_press(&synth);
  });
  m_vimHandler.set_code_action_callback([this]() { emit codeActionRequested(); });
  set_viewport(viewport);
}

void EditorController::set_viewport(EditorViewport* viewport) {
  if (m_viewport != nullptr) {
    m_viewport->removeEventFilter(this);
    if (m_viewport->viewport() != nullptr) m_viewport->viewport()->removeEventFilter(this);
  }
  m_viewport = viewport;
  m_dragging = false;
  if (m_viewport != nullptr) {
    m_viewport->setAttribute(Qt::WA_InputMethodEnabled, true);
    m_viewport->installEventFilter(this);
    if (m_viewport->viewport() != nullptr) {
      m_viewport->viewport()->setAttribute(Qt::WA_InputMethodEnabled, true);
      m_viewport->viewport()->installEventFilter(this);
    }
  }
}

namespace {

struct ScopedPaneSelectionSync {
  EditorViewport* vp = nullptr;
  bool active = false;

  explicit ScopedPaneSelectionSync(EditorViewport* viewport)
      : vp(viewport),
        active(viewport != nullptr && viewport->has_independent_selections() &&
               !viewport->is_suppressing_delta_shift()) {
    if (active) {
      vp->push_local_selections_to_engine();
      vp->set_suppress_delta_shift(true);
    }
  }

  void finish(bool pull) {
    if (!active) return;
    active = false;
    vp->set_suppress_delta_shift(false);
    if (pull) vp->pull_local_selections_from_engine();
  }

  ~ScopedPaneSelectionSync() {
    if (active && vp != nullptr) {
      vp->set_suppress_delta_shift(false);
    }
  }
};

}  // namespace

core::editor::BufferEngine* EditorController::engine() const noexcept { return (m_viewport != nullptr) ? m_viewport->buffer() : nullptr; }

bool EditorController::dispatch_key_press(QKeyEvent* event) {
  if (event == nullptr) return false;
  ScopedPaneSelectionSync sync(m_viewport.data());
  const bool handled = handle_key_press(event);
  sync.finish(handled);
  if (!handled) return false;
  emit interactionApplied();
  return true;
}

bool EditorController::expandSelection() {
  auto* eng = engine();
  if (eng == nullptr || m_viewport.isNull()) return false;
  ScopedPaneSelectionSync sync(m_viewport.data());
  if (!eng->expand_ast_selection()) {
    sync.finish(false);
    return false;
  }
  sync.finish(true);
  m_viewport->ensure_primary_caret_visible();
  m_viewport->viewport()->update();
  emit interactionApplied();
  return true;
}

bool EditorController::shrinkSelection() {
  auto* eng = engine();
  if (eng == nullptr || m_viewport.isNull()) return false;
  ScopedPaneSelectionSync sync(m_viewport.data());
  if (!eng->shrink_ast_selection()) {
    sync.finish(false);
    return false;
  }
  sync.finish(true);
  m_viewport->ensure_primary_caret_visible();
  m_viewport->viewport()->update();
  emit interactionApplied();
  return true;
}

void EditorController::set_vim_mode_enabled(bool enabled) {
  if (enabled && m_emacsHandler.is_enabled()) {
    m_emacsHandler.set_enabled(false, engine());
    emit emacsStateChanged();
  }
  m_vimHandler.set_enabled(enabled, engine(), m_viewport.data());
  emit vimStateChanged();
}

void EditorController::set_emacs_mode_enabled(bool enabled) {
  if (enabled && m_vimHandler.is_enabled()) {
    m_vimHandler.set_enabled(false, engine(), m_viewport.data());
    emit vimStateChanged();
  }
  m_emacsHandler.set_enabled(enabled, engine());
  emit emacsStateChanged();
}

bool EditorController::eventFilter(QObject* watched, QEvent* event) {
  if (m_viewport == nullptr || event == nullptr) return QObject::eventFilter(watched, event);
  QWidget* inner_vp = m_viewport->viewport();
  if (watched != m_viewport && watched != inner_vp) return QObject::eventFilter(watched, event);

  auto vp_pt = [&](QEvent* ev) -> QPoint {
    const QPoint p = static_cast<QMouseEvent*>(ev)->position().toPoint();
    return (watched == inner_vp || inner_vp == nullptr) ? p : inner_vp->mapFrom(m_viewport, p);
  };
  const bool mutates = (event->type() == QEvent::KeyPress ||
                        event->type() == QEvent::InputMethod ||
                        event->type() == QEvent::MouseButtonPress ||
                        event->type() == QEvent::MouseButtonDblClick ||
                        (event->type() == QEvent::MouseMove && m_dragging));
  ScopedPaneSelectionSync sync(mutates ? m_viewport.data() : nullptr);
  bool consumed = false;
  switch (event->type()) {
    case QEvent::KeyPress: consumed = handle_key_press(static_cast<QKeyEvent*>(event)); break;
    case QEvent::InputMethod: consumed = handle_input_method(static_cast<QInputMethodEvent*>(event)); break;
    case QEvent::MouseButtonPress: consumed = handle_mouse_press(static_cast<QMouseEvent*>(event), vp_pt(event)); break;
    case QEvent::MouseButtonDblClick: consumed = handle_mouse_double_click(static_cast<QMouseEvent*>(event), vp_pt(event)); break;
    case QEvent::MouseMove: consumed = handle_mouse_move(static_cast<QMouseEvent*>(event), vp_pt(event)); break;
    case QEvent::MouseButtonRelease: consumed = handle_mouse_release(static_cast<QMouseEvent*>(event)); break;
    case QEvent::Wheel: consumed = handle_wheel(static_cast<QWheelEvent*>(event)); break;
    default:
      sync.finish(false);
      return QObject::eventFilter(watched, event);
  }
  sync.finish(consumed);
  if (consumed) emit interactionApplied();
  return consumed ? true : QObject::eventFilter(watched, event);
}

bool EditorController::handle_key_press(QKeyEvent* event) {
  auto* eng = engine();
  if (eng == nullptr) return false;

  const Qt::KeyboardModifiers chord_mods =
      event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier);
  if (chord_mods == Qt::AltModifier &&
      (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) {
    event->accept();
    emit codeActionRequested();
    return true;
  }

  if (m_vimHandler.is_enabled()) {
    const auto prev_mode = m_vimHandler.mode();
    const QString prev_pending = m_vimHandler.pending_keys_text();
    bool delegate_insert = false;
    const bool vim_handled =
        m_vimHandler.handle_key_press(event, eng, m_viewport.data(), m_readOnly, &delegate_insert);
    if (m_vimHandler.mode() != prev_mode || m_vimHandler.pending_keys_text() != prev_pending) {
      emit vimStateChanged();
    }
    if (!delegate_insert) {
      return vim_handled;
    }
  }

  if (m_emacsHandler.is_enabled()) {
    const bool prev_mark = m_emacsHandler.is_mark_active();
    const QString prev_pending = m_emacsHandler.pending_keys_text();
    const bool emacs_handled =
        m_emacsHandler.handle_key_press(event, eng, m_viewport.data(), m_readOnly);
    if (m_emacsHandler.is_mark_active() != prev_mark ||
        m_emacsHandler.pending_keys_text() != prev_pending) {
      emit emacsStateChanged();
    }
    if (emacs_handled) {
      if (m_viewport && m_viewport->viewport()) m_viewport->viewport()->update();
      return true;
    }
  }

  const Qt::KeyboardModifiers mods = event->modifiers();
  const bool ctrl = mods.testFlag(Qt::ControlModifier);
  const bool shift = mods.testFlag(Qt::ShiftModifier);
  const bool alt = mods.testFlag(Qt::AltModifier);
  const int key = event->key();

  bool handled = true;
  if (ctrl && !alt) {
    switch (key) {
      case Qt::Key_Z: if (!m_readOnly) (void)(shift ? eng->redo() : eng->undo()); break;
      case Qt::Key_Y: if (!shift && !m_readOnly) (void)eng->redo(); else handled = false; break;
      case Qt::Key_C: if (!shift) copy_to_clipboard(); else handled = false; break;
      case Qt::Key_X: if (!shift && !m_readOnly) cut_to_clipboard(); else handled = false; break;
      case Qt::Key_V: if (!shift && !m_readOnly) paste_from_clipboard(); else handled = false; break;
      case Qt::Key_A: if (!shift) eng->select_all(); else handled = false; break;
      case Qt::Key_D: if (!shift) (void)eng->add_next_occurrence(); else handled = false; break;
      case Qt::Key_Left: eng->move_word_left(shift); break;
      case Qt::Key_Right: eng->move_word_right(shift); break;
      case Qt::Key_Home:
        if (shift) eng->set_selection({eng->selections().primary().anchor_byte, 0});
        else eng->set_cursor(0);
        break;
      case Qt::Key_End:
        if (shift) eng->set_selection({eng->selections().primary().anchor_byte, eng->byte_length()});
        else eng->set_cursor(eng->byte_length());
        break;
      default: handled = false; break;
    }
    if (handled) {
      event->accept();
      m_viewport->ensure_primary_caret_visible();
      m_viewport->viewport()->update();
      return true;
    }
  }

  if (ctrl && shift && alt && (key == Qt::Key_Up || key == Qt::Key_Down)) {
    const auto ranges = eng->selections().ranges();
    if (!ranges.empty()) {
      auto byte_to_cp_col = [&](size_t byte_off) -> std::pair<size_t, size_t> {
        const auto pt = eng->offset_to_point(byte_off);
        const auto lr = eng->line_range(pt.line);
        const std::string sub = eng->slice(lr.start_byte, pt.column);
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
      };
      const auto [top_ln, a_col] = byte_to_cp_col(ranges.front().anchor_byte);
      const auto [bot_ln, e_col] = byte_to_cp_col(ranges.back().active_byte);
      const size_t max_ln = (eng->line_count() > 0) ? (eng->line_count() - 1) : 0;
      if (key == Qt::Key_Down) {
        eng->set_box_selection(top_ln, a_col, (std::min)(bot_ln + 1, max_ln), e_col);
      } else {
        eng->set_box_selection(bot_ln, a_col, (top_ln > 0) ? (top_ln - 1) : 0, e_col);
      }
      event->accept();
      m_viewport->ensure_primary_caret_visible();
      m_viewport->viewport()->update();
      return true;
    }
  }

  if (alt && !ctrl && !shift) {
    if (key == Qt::Key_Up) {
      event->accept();
      return expandSelection();
    }
    if (key == Qt::Key_Down) {
      event->accept();
      return shrinkSelection();
    }
  }

  const size_t page_lines = std::max<size_t>(
      1, static_cast<size_t>(m_viewport->viewport()->height() /
                             m_viewport->layout_cache().line_height()));
  handled = true;
  switch (key) {
    case Qt::Key_Return:
    case Qt::Key_Enter: if (!m_readOnly) eng->newline_with_autoindent(); break;
    case Qt::Key_Backspace: if (!m_readOnly) eng->backspace(); break;
    case Qt::Key_Delete: if (!m_readOnly) eng->delete_forward(); break;
    case Qt::Key_Tab:
      if (!m_readOnly) indent_selections(shift);
      else handled = false;
      break;
    case Qt::Key_Backtab:
      if (!m_readOnly) indent_selections(true);
      else handled = false;
      break;
    case Qt::Key_Escape:
      if (eng->selections().size() > 1) eng->clear_secondary_cursors();
      else handled = false;
      break;
    case Qt::Key_Left: eng->move_left(shift); break;
    case Qt::Key_Right: eng->move_right(shift); break;
    case Qt::Key_Up:
      if (!m_viewport || !m_viewport->move_caret_visually(-1, shift)) eng->move_up(shift);
      break;
    case Qt::Key_Down:
      if (!m_viewport || !m_viewport->move_caret_visually(1, shift)) eng->move_down(shift);
      break;
    case Qt::Key_Home: eng->move_line_start(shift); break;
    case Qt::Key_End: eng->move_line_end(shift); break;
    case Qt::Key_PageUp: for (size_t i = 0; i < page_lines; ++i) eng->move_up(shift); break;
    case Qt::Key_PageDown: for (size_t i = 0; i < page_lines; ++i) eng->move_down(shift); break;
    default: handled = false; break;
  }

  if (!handled && !m_readOnly && !ctrl && !alt) {
    const QString text = event->text();
    if (!text.isEmpty() && text.at(0).unicode() >= 0x20u && text.at(0).unicode() != 0x7Fu) {
      const std::string utf8 = text.toStdString();
      char close_ch = '\0';
      if (!(utf8.size() == 1 && lookup_surround_close(utf8[0], &close_ch) &&
            apply_surround_pair(utf8[0], close_ch))) {
        eng->insert_text(utf8);
      }
      handled = true;
    }
  }

  if (handled) {
    event->accept();
    m_viewport->ensure_primary_caret_visible();
    m_viewport->viewport()->update();
  }
  return handled;
}

bool EditorController::handle_input_method(QInputMethodEvent* event) {
  auto* eng = engine();
  if (eng == nullptr || m_readOnly) return false;
  const QString commit = event->commitString();
  if (!commit.isEmpty()) {
    eng->insert_text(commit.toStdString());
    m_viewport->ensure_primary_caret_visible();
    m_viewport->viewport()->update();
  }
  event->accept();
  return true;
}

bool EditorController::handle_mouse_press(QMouseEvent* event, QPoint vp_pos) {
  auto* eng = engine();
  if (eng == nullptr || event->button() != Qt::LeftButton) return false;
  if (m_viewport->handle_sticky_header_click(vp_pos)) {
    m_viewport->push_local_selections_to_engine();
    m_dragging = false;
    event->accept();
    return true;
  }

  m_viewport->setFocus(Qt::MouseFocusReason);
  const size_t byte_pos = m_viewport->point_to_byte(vp_pos);
  const int dbl_ms = QGuiApplication::styleHints()->mouseDoubleClickInterval();
  if (m_doubleClickTimer.isValid() && m_doubleClickTimer.elapsed() <= dbl_ms &&
      (vp_pos - m_lastDoubleClickPos).manhattanLength() <= 6) {
    m_doubleClickTimer.invalidate();
    select_line_at(byte_pos);
    m_dragging = false;
    event->accept();
    m_viewport->viewport()->update();
    return true;
  }

  const bool hasShift = event->modifiers().testFlag(Qt::ShiftModifier);
  const bool hasAlt = event->modifiers().testFlag(Qt::AltModifier);
  if (hasShift && hasAlt) {
    const auto [ln, col] = eng->byte_to_line_codepoint_col(byte_pos);
    m_boxSelecting = true;
    m_boxAnchorLine = ln;
    m_boxAnchorCol = col;
    eng->set_box_selection(ln, col, ln, col);
  } else if (hasAlt) {
    m_boxSelecting = false;
    eng->add_cursor(byte_pos);
  } else if (hasShift) {
    m_boxSelecting = false;
    extend_primary_selection(eng, byte_pos);
  } else {
    m_boxSelecting = false;
    eng->set_cursor(byte_pos);
  }
  m_dragging = true;
  event->accept();
  m_viewport->viewport()->update();
  return true;
}

bool EditorController::handle_mouse_double_click(QMouseEvent* event, QPoint vp_pos) {
  if (engine() == nullptr || event->button() != Qt::LeftButton) return false;
  m_doubleClickTimer.start();
  m_lastDoubleClickPos = vp_pos;
  select_word_at(m_viewport->point_to_byte(vp_pos));
  m_dragging = false;
  m_boxSelecting = false;
  event->accept();
  m_viewport->viewport()->update();
  return true;
}

bool EditorController::handle_mouse_move(QMouseEvent* event, QPoint vp_pos) {
  auto* eng = engine();
  if (!m_dragging || eng == nullptr || !event->buttons().testFlag(Qt::LeftButton)) return false;
  const size_t byte_pos = m_viewport->point_to_byte(vp_pos);
  if (m_boxSelecting) {
    const auto [ln, col] = eng->byte_to_line_codepoint_col(byte_pos);
    eng->set_box_selection(m_boxAnchorLine, m_boxAnchorCol, ln, col);
  } else {
    extend_primary_selection(eng, byte_pos);
  }
  event->accept();
  m_viewport->ensure_primary_caret_visible();
  m_viewport->viewport()->update();
  return true;
}

bool EditorController::handle_mouse_release(QMouseEvent* event) {
  if (event->button() != Qt::LeftButton) return false;
  m_dragging = false;
  m_boxSelecting = false;
  event->accept();
  return true;
}

bool EditorController::handle_wheel(QWheelEvent* event) {
  if (m_viewport == nullptr) return false;
  QPoint delta = event->pixelDelta();
  if (delta.isNull() && !event->angleDelta().isNull()) {
    const qreal s = (m_viewport->layout_cache().line_height() * 3.0) / 120.0;
    delta = QPoint(static_cast<int>(std::round(event->angleDelta().x() * s)),
                   static_cast<int>(std::round(event->angleDelta().y() * s)));
  }
  if (delta.isNull()) return false;
  m_viewport->verticalScrollBar()->setValue(m_viewport->verticalScrollBar()->value() - delta.y());
  m_viewport->horizontalScrollBar()->setValue(m_viewport->horizontalScrollBar()->value() - delta.x());
  event->accept();
  return true;
}

void EditorController::copy_to_clipboard() {
  auto* eng = engine();
  if (eng == nullptr) return;
  std::string joined;
  const auto& sels = (m_viewport != nullptr) ? m_viewport->active_selections() : eng->selections();
  const auto ranges = sels.ranges();
  for (size_t i = 0; i < ranges.size(); ++i) {
    if (i > 0) joined.push_back('\n');
    joined.append(!ranges[i].is_caret()
                      ? eng->slice(ranges[i].start_byte(), ranges[i].byte_length())
                      : eng->line_text(eng->offset_to_point(ranges[i].active_byte).line));
  }
  QGuiApplication::clipboard()->setText(QString::fromStdString(joined));
}

void EditorController::cut_to_clipboard() {
  auto* eng = engine();
  if (eng == nullptr) return;
  ScopedPaneSelectionSync sync(m_viewport.data());
  copy_to_clipboard();
  std::vector<std::pair<size_t, size_t>> spans;
  for (const auto& r : eng->selections().ranges()) {
    if (!r.is_caret()) {
      spans.emplace_back(r.start_byte(), r.end_byte());
    } else {
      const auto lr = eng->line_range(eng->offset_to_point(r.active_byte).line);
      spans.emplace_back(lr.start_byte, lr.end_byte);
    }
  }
  std::sort(spans.begin(), spans.end());
  std::vector<std::pair<size_t, size_t>> merged;
  for (const auto& sp : spans) {
    if (!merged.empty() && sp.first <= merged.back().second)
      merged.back().second = (std::max)(merged.back().second, sp.second);
    else
      merged.push_back(sp);
  }
  eng->begin_undo_group();
  for (size_t idx = merged.size(); idx > 0; --idx) {
    const auto [s, e] = merged[idx - 1];
    if (e > s) eng->replace_range(s, e - s, "");
  }
  eng->end_undo_group();
  sync.finish(true);
}

void EditorController::paste_from_clipboard() {
  auto* eng = engine();
  if (eng == nullptr) return;
  const std::string clip = QGuiApplication::clipboard()->text().toStdString();
  if (clip.empty()) return;
  ScopedPaneSelectionSync sync(m_viewport.data());
  const auto ranges_span = eng->selections().ranges();
  if (ranges_span.size() > 1) {
    const std::vector<std::string> lines = split_lines_preserve_empty(clip);
    if (lines.size() == ranges_span.size()) {
      const std::vector<core::editor::SelectionRange> orig(ranges_span.begin(), ranges_span.end());
      eng->begin_undo_group();
      for (size_t idx = orig.size(); idx > 0; --idx)
        eng->replace_range(orig[idx - 1].start_byte(), orig[idx - 1].byte_length(), lines[idx - 1]);
      eng->end_undo_group();
      sync.finish(true);
      return;
    }
  }
  eng->insert_text(clip);
  sync.finish(true);
}

bool EditorController::apply_surround_pair(char open_ch, char close_ch) {
  auto* eng = engine();
  if (eng == nullptr) return false;
  const auto ranges_span = eng->selections().ranges();
  if (std::none_of(ranges_span.begin(), ranges_span.end(),
                   [](const auto& r) { return !r.is_caret(); })) {
    return false;
  }
  const std::vector<core::editor::SelectionRange> orig(ranges_span.begin(), ranges_span.end());
  const std::string open_s(1, open_ch), close_s(1, close_ch);
  eng->begin_undo_group();
  for (size_t idx = orig.size(); idx > 0; --idx) {
    const auto& r = orig[idx - 1];
    if (!r.is_caret()) eng->replace_range(r.end_byte(), 0, close_s);
    eng->replace_range(r.start_byte(), 0, open_s);
  }
  eng->end_undo_group();
  return true;
}

void EditorController::indent_selections(bool dedent) {
  auto* eng = engine();
  if (eng == nullptr) return;
  const std::string indent_unit =
      eng->indent_with_spaces() ? std::string(eng->tab_width(), ' ') : "\t";
  const auto ranges_span = eng->selections().ranges();
  const bool multi_line = dedent || std::any_of(ranges_span.begin(), ranges_span.end(), [&](const auto& r) {
    return !r.is_caret() &&
           eng->offset_to_point(r.start_byte()).line != eng->offset_to_point(r.end_byte()).line;
  });
  if (!multi_line) {
    eng->insert_text(indent_unit);
    return;
  }

  std::vector<size_t> lines;
  for (const auto& r : ranges_span) {
    for (size_t ln = eng->offset_to_point(r.start_byte()).line;
         ln <= eng->offset_to_point(r.end_byte()).line; ++ln) {
      lines.push_back(ln);
    }
  }
  std::sort(lines.begin(), lines.end());
  lines.erase(std::unique(lines.begin(), lines.end()), lines.end());

  eng->begin_undo_group();
  for (size_t idx = lines.size(); idx > 0; --idx) {
    const size_t ln = lines[idx - 1];
    const auto lr = eng->line_range(ln);
    if (!dedent) {
      eng->replace_range(lr.start_byte, 0, indent_unit);
      continue;
    }
    const std::string txt = eng->line_text(ln);
    if (!txt.empty() && txt[0] == '\t') {
      eng->replace_range(lr.start_byte, 1, "");
    } else {
      size_t sp = 0;
      while (sp < txt.size() && sp < eng->tab_width() && txt[sp] == ' ') ++sp;
      if (sp > 0) eng->replace_range(lr.start_byte, sp, "");
    }
  }
  eng->end_undo_group();
}

void EditorController::select_word_at(size_t byte_offset) {
  auto* eng = engine();
  if (eng == nullptr) return;
  const auto& pt = eng->piece_table();
  const size_t total = pt.byte_length();
  if (total == 0) return;

  size_t start = (std::min)(byte_offset, total);
  while (start > 0) {
    const size_t prev = pt.prev_codepoint_offset(start);
    if (!is_word_cp(decode_cp_at(pt, prev))) break;
    start = prev;
  }
  size_t end = (std::min)(byte_offset, total);
  while (end < total && is_word_cp(decode_cp_at(pt, end))) end = pt.next_codepoint_offset(end);
  if (end <= start && start < total) end = pt.next_codepoint_offset(start);
  eng->set_selection({start, end});
}

void EditorController::select_line_at(size_t byte_offset) {
  auto* eng = engine();
  if (eng == nullptr) return;
  const auto lr = eng->line_range(eng->offset_to_point(byte_offset).line);
  eng->set_selection({lr.start_byte, lr.end_byte});
}

}  // namespace gridlock::ui::editor
