/**
 * @file EmacsInputHandler.cpp
 * @brief Implementation of Emacs editing mode with mark/region, kill ring, and C-x chords.
 */

#include "EmacsInputHandler.hpp"

#include <QApplication>
#include <QClipboard>
#include <QKeyEvent>
#include <QScrollBar>

#include <algorithm>

namespace gridlock::ui::editor {

namespace {

size_t primary_caret(const core::editor::BufferEngine* engine) noexcept {
  if (!engine) return 0;
  return engine->selections().primary().active_byte;
}

core::editor::SelectionRange primary_selection(const core::editor::BufferEngine* engine) noexcept {
  if (!engine) return {0, 0};
  return engine->selections().primary();
}

void sync_clipboard_text(const std::string& utf8) {
  if (QClipboard* cb = QApplication::clipboard()) {
    cb->setText(QString::fromUtf8(utf8.data(), static_cast<qsizetype>(utf8.size())));
  }
}

std::string read_clipboard_text() {
  if (QClipboard* cb = QApplication::clipboard()) {
    const QByteArray bytes = cb->text().toUtf8();
    return std::string(bytes.constData(), static_cast<size_t>(bytes.size()));
  }
  return {};
}

}  // namespace

void EmacsInputHandler::set_enabled(bool enabled, core::editor::BufferEngine* engine) {
  if (m_enabled == enabled) return;
  m_enabled = enabled;
  m_markActive = false;
  m_markByteOffset = 0;
  m_pendingCxPrefix = false;
  m_lastCommandWasKill = false;
  m_lastCommandWasYank = false;
  m_lastYankStart = 0;
  m_lastYankLen = 0;
  m_yankRingIndex = 0;
  if (!enabled && engine) {
    const size_t c = primary_caret(engine);
    engine->set_cursor(c);
  }
}

QString EmacsInputHandler::mode_indicator_text() const {
  return m_markActive ? QStringLiteral("EMACS [MARK]") : QStringLiteral("EMACS");
}

QString EmacsInputHandler::pending_keys_text() const {
  return m_pendingCxPrefix ? QStringLiteral("C-x-") : QString();
}

void EmacsInputHandler::push_kill(const std::string& text, bool append_to_top,
                                  bool prepend_to_top) {
  if (text.empty()) return;
  if ((append_to_top || prepend_to_top) && !m_killRing.empty()) {
    if (prepend_to_top) {
      m_killRing.front() = text + m_killRing.front();
    } else {
      m_killRing.front() += text;
    }
  } else {
    m_killRing.push_front(text);
    while (m_killRing.size() > kMaxKillRingEntries) {
      m_killRing.pop_back();
    }
  }
  sync_clipboard_text(m_killRing.front());
}

void EmacsInputHandler::set_mark_at_caret(core::editor::BufferEngine* engine) {
  if (!engine) return;
  const size_t c = primary_caret(engine);
  if (m_markActive && m_markByteOffset == c && primary_selection(engine).is_caret()) {
    m_markActive = false;
    return;
  }
  m_markActive = true;
  m_markByteOffset = c;
  engine->set_cursor(c);
}

void EmacsInputHandler::clear_mark(core::editor::BufferEngine* engine, bool collapse_selection) {
  m_markActive = false;
  if (collapse_selection && engine) {
    engine->set_cursor(primary_caret(engine));
  }
}

void EmacsInputHandler::sync_region_selection(core::editor::BufferEngine* engine) {
  if (!engine || !m_markActive) return;
  const size_t max_len = engine->byte_length();
  const size_t anchor = (std::min)(m_markByteOffset, max_len);
  const size_t caret = primary_caret(engine);
  engine->set_selection({anchor, caret});
}

void EmacsInputHandler::keyboard_quit(core::editor::BufferEngine* engine) {
  m_pendingCxPrefix = false;
  m_lastCommandWasKill = false;
  m_lastCommandWasYank = false;
  clear_mark(engine, /*collapse_selection=*/true);
  if (m_callbacks.requestQuit) {
    m_callbacks.requestQuit();
  }
}

void EmacsInputHandler::recenter_viewport(core::editor::BufferEngine* engine,
                                          EditorViewport* viewport) {
  if (!engine || !viewport) return;
  auto* vbar = viewport->verticalScrollBar();
  if (!vbar) return;
  const auto pt = engine->offset_to_point(primary_caret(engine));
  const int visible_lines = (std::max)(1, viewport->viewport()
                                              ? viewport->viewport()->height() /
                                                    (std::max)(1, viewport->fontMetrics().lineSpacing())
                                              : 24);
  const int target = (std::max)(0, static_cast<int>(pt.line) - visible_lines / 2);
  vbar->setValue(std::clamp(target, vbar->minimum(), vbar->maximum()));
}

void EmacsInputHandler::kill_to_line_end(core::editor::BufferEngine* engine) {
  if (!engine) return;
  const size_t caret = primary_caret(engine);
  const auto pt = engine->offset_to_point(caret);
  const auto lr = engine->line_range(pt.line);
  const size_t kill_end = (caret < lr.content_end_byte) ? lr.content_end_byte : lr.end_byte;
  if (kill_end <= caret) {
    m_lastCommandWasKill = false;
    return;
  }
  const std::string killed = engine->slice(caret, kill_end - caret);
  push_kill(killed, /*append_to_top=*/m_lastCommandWasKill);
  engine->replace_range(caret, kill_end - caret, {});
  engine->set_cursor(caret);
  m_markActive = false;
  m_lastCommandWasKill = true;
  m_lastCommandWasYank = false;
}

void EmacsInputHandler::kill_word_forward(core::editor::BufferEngine* engine) {
  if (!engine) return;
  const size_t start = primary_caret(engine);
  engine->move_word_right(/*extend=*/false);
  const size_t end = primary_caret(engine);
  if (end <= start) {
    m_lastCommandWasKill = false;
    return;
  }
  const std::string killed = engine->slice(start, end - start);
  push_kill(killed, /*append_to_top=*/m_lastCommandWasKill);
  engine->replace_range(start, end - start, {});
  engine->set_cursor(start);
  m_markActive = false;
  m_lastCommandWasKill = true;
  m_lastCommandWasYank = false;
}

void EmacsInputHandler::kill_word_backward(core::editor::BufferEngine* engine) {
  if (!engine) return;
  const size_t end = primary_caret(engine);
  engine->move_word_left(/*extend=*/false);
  const size_t start = primary_caret(engine);
  if (end <= start) {
    m_lastCommandWasKill = false;
    return;
  }
  const std::string killed = engine->slice(start, end - start);
  push_kill(killed, /*append_to_top=*/false, /*prepend_to_top=*/m_lastCommandWasKill);
  engine->replace_range(start, end - start, {});
  engine->set_cursor(start);
  m_markActive = false;
  m_lastCommandWasKill = true;
  m_lastCommandWasYank = false;
}

void EmacsInputHandler::kill_region(core::editor::BufferEngine* engine) {
  if (!engine) return;
  const auto sel = primary_selection(engine);
  const size_t start = sel.start_byte();
  const size_t end = sel.end_byte();
  if (end <= start) {
    m_markActive = false;
    m_lastCommandWasKill = false;
    return;
  }
  const std::string killed = engine->slice(start, end - start);
  push_kill(killed, /*append_to_top=*/false);
  engine->replace_range(start, end - start, {});
  engine->set_cursor(start);
  m_markActive = false;
  m_lastCommandWasKill = true;
  m_lastCommandWasYank = false;
}

void EmacsInputHandler::copy_region(core::editor::BufferEngine* engine) {
  if (!engine) return;
  const auto sel = primary_selection(engine);
  const size_t start = sel.start_byte();
  const size_t end = sel.end_byte();
  if (end > start) {
    const std::string copied = engine->slice(start, end - start);
    push_kill(copied, /*append_to_top=*/false);
  }
  clear_mark(engine, /*collapse_selection=*/true);
  m_lastCommandWasKill = false;
  m_lastCommandWasYank = false;
}

void EmacsInputHandler::yank(core::editor::BufferEngine* engine) {
  if (!engine) return;
  std::string text;
  if (!m_killRing.empty()) {
    text = m_killRing.front();
    m_yankRingIndex = 0;
  } else {
    text = read_clipboard_text();
    if (!text.empty()) {
      m_killRing.push_front(text);
      m_yankRingIndex = 0;
    }
  }
  if (text.empty()) {
    m_lastCommandWasYank = false;
    return;
  }
  const auto sel = primary_selection(engine);
  const size_t start = sel.start_byte();
  const size_t sel_len = sel.end_byte() - start;
  engine->replace_range(start, sel_len, text);
  engine->set_cursor(start + text.size());
  m_markActive = false;
  m_lastCommandWasKill = false;
  m_lastCommandWasYank = true;
  m_lastYankStart = start;
  m_lastYankLen = text.size();
}

void EmacsInputHandler::yank_pop(core::editor::BufferEngine* engine) {
  if (!engine || !m_lastCommandWasYank || m_killRing.size() < 2) return;
  const size_t doc_len = engine->byte_length();
  if (m_lastYankStart + m_lastYankLen > doc_len) {
    m_lastCommandWasYank = false;
    return;
  }
  m_yankRingIndex = (m_yankRingIndex + 1) % m_killRing.size();
  const std::string& next = m_killRing[m_yankRingIndex];
  engine->replace_range(m_lastYankStart, m_lastYankLen, next);
  engine->set_cursor(m_lastYankStart + next.size());
  m_lastYankLen = next.size();
  m_markActive = false;
  m_lastCommandWasKill = false;
  m_lastCommandWasYank = true;
}

bool EmacsInputHandler::handle_pending_cx(QKeyEvent* event, core::editor::BufferEngine* engine,
                                          bool read_only) {
  (void)read_only;
  const Qt::KeyboardModifiers mods = event->modifiers();
  const bool ctrl = mods.testFlag(Qt::ControlModifier);
  const bool alt = mods.testFlag(Qt::AltModifier);
  const int key = event->key();

  m_pendingCxPrefix = false;
  m_lastCommandWasKill = false;
  m_lastCommandWasYank = false;

  if ((ctrl && !alt && key == Qt::Key_G) || key == Qt::Key_Escape) {
    keyboard_quit(engine);
    event->accept();
    return true;
  }
  if (ctrl && !alt && key == Qt::Key_S) {
    if (m_callbacks.requestSaveBuffer) m_callbacks.requestSaveBuffer();
    event->accept();
    return true;
  }
  if (ctrl && !alt && key == Qt::Key_F) {
    if (m_callbacks.requestFindFile) m_callbacks.requestFindFile();
    event->accept();
    return true;
  }
  if (!ctrl && !alt && key == Qt::Key_B) {
    if (m_callbacks.requestSwitchBuffer) m_callbacks.requestSwitchBuffer();
    event->accept();
    return true;
  }
  if (!ctrl && !alt && key == Qt::Key_K) {
    if (m_callbacks.requestKillBuffer) m_callbacks.requestKillBuffer();
    event->accept();
    return true;
  }
  if (!ctrl && !alt && key == Qt::Key_H) {
    if (engine) {
      engine->select_all();
      m_markActive = false;
    }
    event->accept();
    return true;
  }
  // Unbound C-x second stroke: swallow cleanly without mutating the buffer.
  event->accept();
  return true;
}

bool EmacsInputHandler::is_emacs_binding_key(const QKeyEvent* event,
                                             bool include_cx_prefix) noexcept {
  if (!event) return false;
  const int key = event->key();
  if (key == Qt::Key_Control || key == Qt::Key_Shift || key == Qt::Key_Alt ||
      key == Qt::Key_Meta || key == Qt::Key_AltGr) {
    return false;
  }

  const Qt::KeyboardModifiers mods = event->modifiers();
  const bool ctrl = mods.testFlag(Qt::ControlModifier);
  const bool alt = mods.testFlag(Qt::AltModifier);
  const bool shift = mods.testFlag(Qt::ShiftModifier);
  const bool meta = mods.testFlag(Qt::MetaModifier);
  if (meta) return false;

  if (ctrl && !alt) {
    if (key == Qt::Key_G && !shift) return true;
    if (key == Qt::Key_Space || key == Qt::Key_At || (shift && key == Qt::Key_2)) return true;
    if (key == Qt::Key_X && !shift) return include_cx_prefix;
    if (key == Qt::Key_Slash || key == Qt::Key_Underscore || (shift && key == Qt::Key_Minus)) {
      return true;
    }
    if (!shift) {
      switch (key) {
        case Qt::Key_F:
        case Qt::Key_B:
        case Qt::Key_N:
        case Qt::Key_P:
        case Qt::Key_A:
        case Qt::Key_E:
        case Qt::Key_V:
        case Qt::Key_L:
        case Qt::Key_D:
        case Qt::Key_K:
        case Qt::Key_W:
        case Qt::Key_Y:
        case Qt::Key_S:
        case Qt::Key_R:
          return true;
        default:
          break;
      }
    }
    return false;
  }

  if (alt && !ctrl) {
    if (key == Qt::Key_Less || (shift && key == Qt::Key_Comma)) return true;
    if (key == Qt::Key_Greater || (shift && key == Qt::Key_Period)) return true;
    if (!shift) {
      switch (key) {
        case Qt::Key_F:
        case Qt::Key_B:
        case Qt::Key_V:
        case Qt::Key_D:
        case Qt::Key_Backspace:
        case Qt::Key_W:
        case Qt::Key_Y:
          return true;
        default:
          break;
      }
    }
  }
  return false;
}

bool EmacsInputHandler::handle_key_press(QKeyEvent* event, core::editor::BufferEngine* engine,
                                         EditorViewport* viewport, bool read_only) {
  if (!m_enabled || !event || !engine) return false;

  const int key = event->key();
  // Ignore bare modifier keys so pressing Ctrl/Alt/Shift does not cancel pending chords or yank state.
  if (key == Qt::Key_Control || key == Qt::Key_Shift || key == Qt::Key_Alt ||
      key == Qt::Key_Meta || key == Qt::Key_AltGr) {
    return false;
  }

  if (m_pendingCxPrefix) {
    return handle_pending_cx(event, engine, read_only);
  }

  const Qt::KeyboardModifiers mods = event->modifiers();
  const bool ctrl = mods.testFlag(Qt::ControlModifier);
  const bool alt = mods.testFlag(Qt::AltModifier);
  const bool shift = mods.testFlag(Qt::ShiftModifier);
  const bool meta = mods.testFlag(Qt::MetaModifier);
  if (meta) return false;

  auto page_lines = [&]() -> int {
    if (!viewport || !viewport->viewport()) return 20;
    const int lh = (std::max)(1, viewport->fontMetrics().lineSpacing());
    return (std::max)(1, viewport->viewport()->height() / lh - 2);
  };

  // Ctrl-only bindings (never intercept Ctrl+C so debugger/copy shortcuts stay safe).
  if (ctrl && !alt) {
    if (key == Qt::Key_G && !shift) {
      keyboard_quit(engine);
      event->accept();
      return true;
    }
    if (key == Qt::Key_Space || key == Qt::Key_At || (shift && key == Qt::Key_2)) {
      set_mark_at_caret(engine);
      m_lastCommandWasKill = false;
      m_lastCommandWasYank = false;
      event->accept();
      return true;
    }
    if (key == Qt::Key_X && !shift) {
      m_pendingCxPrefix = true;
      m_lastCommandWasKill = false;
      m_lastCommandWasYank = false;
      event->accept();
      return true;
    }
    if (key == Qt::Key_Slash || key == Qt::Key_Underscore || (shift && key == Qt::Key_Minus)) {
      if (!read_only) {
        (void)engine->undo();
        m_markActive = false;
      }
      m_lastCommandWasKill = false;
      m_lastCommandWasYank = false;
      if (viewport) viewport->ensure_primary_caret_visible();
      event->accept();
      return true;
    }

    if (!shift) {
      switch (key) {
        case Qt::Key_F:
          engine->move_right(m_markActive);
          sync_region_selection(engine);
          m_lastCommandWasKill = false;
          m_lastCommandWasYank = false;
          if (viewport) viewport->ensure_primary_caret_visible();
          event->accept();
          return true;
        case Qt::Key_B:
          engine->move_left(m_markActive);
          sync_region_selection(engine);
          m_lastCommandWasKill = false;
          m_lastCommandWasYank = false;
          if (viewport) viewport->ensure_primary_caret_visible();
          event->accept();
          return true;
        case Qt::Key_N:
          engine->move_down(m_markActive);
          sync_region_selection(engine);
          m_lastCommandWasKill = false;
          m_lastCommandWasYank = false;
          if (viewport) viewport->ensure_primary_caret_visible();
          event->accept();
          return true;
        case Qt::Key_P:
          engine->move_up(m_markActive);
          sync_region_selection(engine);
          m_lastCommandWasKill = false;
          m_lastCommandWasYank = false;
          if (viewport) viewport->ensure_primary_caret_visible();
          event->accept();
          return true;
        case Qt::Key_A:
          engine->move_line_start(m_markActive);
          sync_region_selection(engine);
          m_lastCommandWasKill = false;
          m_lastCommandWasYank = false;
          if (viewport) viewport->ensure_primary_caret_visible();
          event->accept();
          return true;
        case Qt::Key_E:
          engine->move_line_end(m_markActive);
          sync_region_selection(engine);
          m_lastCommandWasKill = false;
          m_lastCommandWasYank = false;
          if (viewport) viewport->ensure_primary_caret_visible();
          event->accept();
          return true;
        case Qt::Key_V: {
          const int steps = page_lines();
          for (int i = 0; i < steps; ++i) engine->move_down(m_markActive);
          sync_region_selection(engine);
          m_lastCommandWasKill = false;
          m_lastCommandWasYank = false;
          if (viewport) viewport->ensure_primary_caret_visible();
          event->accept();
          return true;
        }
        case Qt::Key_L:
          recenter_viewport(engine, viewport);
          m_lastCommandWasKill = false;
          m_lastCommandWasYank = false;
          event->accept();
          return true;
        case Qt::Key_D:
          if (!read_only) {
            engine->delete_forward();
            m_markActive = false;
          }
          m_lastCommandWasKill = false;
          m_lastCommandWasYank = false;
          if (viewport) viewport->ensure_primary_caret_visible();
          event->accept();
          return true;
        case Qt::Key_K:
          if (!read_only) kill_to_line_end(engine);
          if (viewport) viewport->ensure_primary_caret_visible();
          event->accept();
          return true;
        case Qt::Key_W:
          if (!read_only) kill_region(engine);
          if (viewport) viewport->ensure_primary_caret_visible();
          event->accept();
          return true;
        case Qt::Key_Y:
          if (!read_only) yank(engine);
          if (viewport) viewport->ensure_primary_caret_visible();
          event->accept();
          return true;
        case Qt::Key_S:
          m_lastCommandWasKill = false;
          m_lastCommandWasYank = false;
          if (m_callbacks.requestSearch) m_callbacks.requestSearch(true);
          event->accept();
          return true;
        case Qt::Key_R:
          m_lastCommandWasKill = false;
          m_lastCommandWasYank = false;
          if (m_callbacks.requestSearch) m_callbacks.requestSearch(false);
          event->accept();
          return true;
        default:
          break;
      }
    }
  }

  // Meta (Alt) bindings
  if (alt && !ctrl) {
    if (key == Qt::Key_Less || (shift && key == Qt::Key_Comma)) {
      if (m_markActive) {
        engine->set_selection({(std::min)(m_markByteOffset, engine->byte_length()), 0});
      } else {
        engine->set_cursor(0);
      }
      m_lastCommandWasKill = false;
      m_lastCommandWasYank = false;
      if (viewport) viewport->ensure_primary_caret_visible();
      event->accept();
      return true;
    }
    if (key == Qt::Key_Greater || (shift && key == Qt::Key_Period)) {
      const size_t end = engine->byte_length();
      if (m_markActive) {
        engine->set_selection({(std::min)(m_markByteOffset, end), end});
      } else {
        engine->set_cursor(end);
      }
      m_lastCommandWasKill = false;
      m_lastCommandWasYank = false;
      if (viewport) viewport->ensure_primary_caret_visible();
      event->accept();
      return true;
    }
    if (!shift) {
      switch (key) {
        case Qt::Key_F:
          engine->move_word_right(m_markActive);
          sync_region_selection(engine);
          m_lastCommandWasKill = false;
          m_lastCommandWasYank = false;
          if (viewport) viewport->ensure_primary_caret_visible();
          event->accept();
          return true;
        case Qt::Key_B:
          engine->move_word_left(m_markActive);
          sync_region_selection(engine);
          m_lastCommandWasKill = false;
          m_lastCommandWasYank = false;
          if (viewport) viewport->ensure_primary_caret_visible();
          event->accept();
          return true;
        case Qt::Key_V: {
          const int steps = page_lines();
          for (int i = 0; i < steps; ++i) engine->move_up(m_markActive);
          sync_region_selection(engine);
          m_lastCommandWasKill = false;
          m_lastCommandWasYank = false;
          if (viewport) viewport->ensure_primary_caret_visible();
          event->accept();
          return true;
        }
        case Qt::Key_D:
          if (!read_only) kill_word_forward(engine);
          if (viewport) viewport->ensure_primary_caret_visible();
          event->accept();
          return true;
        case Qt::Key_Backspace:
          if (!read_only) kill_word_backward(engine);
          if (viewport) viewport->ensure_primary_caret_visible();
          event->accept();
          return true;
        case Qt::Key_W:
          copy_region(engine);
          event->accept();
          return true;
        case Qt::Key_Y:
          if (!read_only) yank_pop(engine);
          if (viewport) viewport->ensure_primary_caret_visible();
          event->accept();
          return true;
        default:
          break;
      }
    }
  }

  // Non-Emacs key (standard typing, Enter, arrows, F-keys): break kill/yank chaining.
  m_lastCommandWasKill = false;
  m_lastCommandWasYank = false;
  if (!ctrl && !alt && !event->text().isEmpty() && event->text().at(0).isPrint()) {
    m_markActive = false;
  }
  return false;
}

}  // namespace gridlock::ui::editor
