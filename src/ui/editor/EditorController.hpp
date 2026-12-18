/**
 * @file EditorController.hpp
 * @brief Event-filter input controller routing keyboard, IME, mouse, wheel, and multi-cursor
 *        clipboard interactions onto `EditorViewport` and `BufferEngine`.
 */

#pragma once

#include "EditorViewport.hpp"
#include "EmacsInputHandler.hpp"
#include "VimInputHandler.hpp"

#include <QElapsedTimer>
#include <QObject>
#include <QPoint>
#include <QPointer>

#include <cstddef>

class QInputMethodEvent;
class QKeyEvent;
class QMouseEvent;
class QWheelEvent;

namespace gridlock::ui::editor {

/**
 * @class EditorController
 * @brief Translates Qt keyboard, IME, mouse, wheel, and clipboard events into `BufferEngine` commands.
 */
class EditorController : public QObject {
  Q_OBJECT

 public:
  explicit EditorController(EditorViewport* viewport = nullptr, QObject* parent = nullptr);
  ~EditorController() override = default;

  /** @brief Attaches the controller's event filter to `viewport` and `viewport->viewport()`. */
  void set_viewport(EditorViewport* viewport);
  [[nodiscard]] EditorViewport* viewport() const noexcept { return m_viewport.data(); }

  /** @brief Enables or disables read-only mode (suppressing mutating key/IME/clipboard edits). */
  void set_read_only(bool read_only) noexcept { m_readOnly = read_only; }
  [[nodiscard]] bool is_read_only() const noexcept { return m_readOnly; }

  /** @brief Copies active selections (or current lines for carets) joined by `\n` to the clipboard. */
  void copy_to_clipboard();

  /** @brief Copies active selections (or current lines) and deletes them in one undoable batch. */
  void cut_to_clipboard();

  /** @brief Pastes clipboard text, distributing 1-to-1 per cursor when line count matches cursor count. */
  void paste_from_clipboard();

  /** @brief Directly processes `event` when the parent container receives a `keyPressEvent`. */
  bool dispatch_key_press(QKeyEvent* event);

  /** @brief Expands all active selections to the next enclosing AST byte range (`Alt+Up`). */
  bool expandSelection();

  /** @brief Shrinks all active selections back to their previous AST range snapshot (`Alt+Down`). */
  bool shrinkSelection();

  /** @brief Enables or disables Vim modal editing (`editor.vim_mode`) on this controller. */
  void set_vim_mode_enabled(bool enabled);
  [[nodiscard]] bool is_vim_mode_enabled() const noexcept { return m_vimHandler.is_enabled(); }
  [[nodiscard]] core::editor::VimMode vim_mode() const noexcept { return m_vimHandler.mode(); }
  [[nodiscard]] VimInputHandler& vim_handler() noexcept { return m_vimHandler; }
  [[nodiscard]] const VimInputHandler& vim_handler() const noexcept { return m_vimHandler; }

  /** @brief Enables or disables Emacs editing mode (`editor.emacs_mode`, mutually exclusive with Vim). */
  void set_emacs_mode_enabled(bool enabled);
  [[nodiscard]] bool is_emacs_mode_enabled() const noexcept { return m_emacsHandler.is_enabled(); }
  [[nodiscard]] EmacsInputHandler& emacs_handler() noexcept { return m_emacsHandler; }
  [[nodiscard]] const EmacsInputHandler& emacs_handler() const noexcept { return m_emacsHandler; }

 signals:
  /** @brief Emitted after an input event updates `BufferEngine` selections, text, or scroll state. */
  void interactionApplied();
  /** @brief Emitted when Vim mode or pending count/operator key prefix changes. */
  void vimStateChanged();
  /** @brief Emitted when Emacs mode, mark active state, or pending C-x prefix changes. */
  void emacsStateChanged();
  /** @brief Emitted when the user triggers Quick Fix / Code Actions (`Alt+Enter` or Vim Normal `ga`). */
  void codeActionRequested();

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  [[nodiscard]] core::editor::BufferEngine* engine() const noexcept;
  bool handle_key_press(QKeyEvent* event);
  bool handle_input_method(QInputMethodEvent* event);
  bool handle_mouse_press(QMouseEvent* event, QPoint vp_pos);
  bool handle_mouse_double_click(QMouseEvent* event, QPoint vp_pos);
  bool handle_mouse_move(QMouseEvent* event, QPoint vp_pos);
  bool handle_mouse_release(QMouseEvent* event);
  bool handle_wheel(QWheelEvent* event);

  bool apply_surround_pair(char open_ch, char close_ch);
  void indent_selections(bool dedent);
  void select_word_at(size_t byte_offset);
  void select_line_at(size_t byte_offset);

  QPointer<EditorViewport> m_viewport;
  bool m_dragging = false;
  bool m_boxSelecting = false;
  size_t m_boxAnchorLine = 0;
  size_t m_boxAnchorCol = 0;
  bool m_readOnly = false;
  VimInputHandler m_vimHandler;
  EmacsInputHandler m_emacsHandler;
  QElapsedTimer m_doubleClickTimer;
  QPoint m_lastDoubleClickPos;
};

}  // namespace gridlock::ui::editor
