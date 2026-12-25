/**
 * @file EmacsInputHandler.hpp
 * @brief Emacs editing keymap handler with mark/region tracking, kill ring,
 *        and standalone C-x prefix support for GridLock's `EditorController`.
 */

#pragma once

#include "../../core/editor/BufferEngine.hpp"
#include "EditorViewport.hpp"

#include <QString>

#include <cstddef>
#include <deque>
#include <functional>
#include <optional>
#include <string>

class QKeyEvent;

namespace gridlock::ui::editor {

/// @brief Callbacks invoked by `EmacsInputHandler` for host-level search, quit, and C-x buffer actions.
struct EmacsHostCallbacks {
  std::function<void(bool forward)> requestSearch;
  std::function<void()> requestQuit;
  std::function<void()> requestSaveBuffer;
  std::function<void()> requestFindFile;
  std::function<void()> requestSwitchBuffer;
  std::function<void()> requestKillBuffer;
};

/**
 * @class EmacsInputHandler
 * @brief Translates Emacs key chords (`C-f/b/n/p/a/e/v/l/d/k/w/y/g/s/r//`,
 *        `M-f/b/v/</>/d/Backspace/w/y`, `C-Space`/`C-@`, and fallback `C-x` chords)
 *        into `BufferEngine` and `EditorViewport` operations.
 */
class EmacsInputHandler {
 public:
  EmacsInputHandler() = default;

  /// @brief Enables or disables Emacs editing mode and resets transient mark/chord state.
  void set_enabled(bool enabled, core::editor::BufferEngine* engine = nullptr);
  [[nodiscard]] bool is_enabled() const noexcept { return m_enabled; }

  /// @brief Installs host callbacks for incremental search, `C-g` quit, and `C-x` buffer commands.
  void set_host_callbacks(EmacsHostCallbacks callbacks) { m_callbacks = std::move(callbacks); }

  /// @brief Processes a `QKeyEvent` when Emacs mode is active.
  /// @return True if the key event was consumed by an Emacs binding; false to let normal typing/shortcuts run.
  bool handle_key_press(QKeyEvent* event, core::editor::BufferEngine* engine,
                        EditorViewport* viewport, bool read_only);

  /// @brief Returns true when `event` matches a direct Emacs keybinding handled by `EmacsInputHandler`.
  ///        When `include_cx_prefix` is false, `Ctrl+X` is excluded so `KeyChordDispatcher` can route
  ///        `+Emacs` `Ctrl+X ...` What-Key chords.
  [[nodiscard]] static bool is_emacs_binding_key(const QKeyEvent* event,
                                                 bool include_cx_prefix = false) noexcept;

  /// @brief Resets transient mark, pending `C-x` prefix, and yank/kill continuation state (`C-g`).
  void keyboard_quit(core::editor::BufferEngine* engine);

  /// @brief Returns true when an Emacs mark is currently active (extending region on movement).
  [[nodiscard]] bool is_mark_active() const noexcept { return m_markActive; }
  /// @brief Returns true when a standalone `C-x` prefix is awaiting its second stroke.
  [[nodiscard]] bool has_pending_cx_prefix() const noexcept { return m_pendingCxPrefix; }
  /// @brief Returns status-bar indicator text (`"EMACS"` or `"EMACS [MARK]"`).
  [[nodiscard]] QString mode_indicator_text() const;
  /// @brief Returns pending chord indicator text (e.g. `"C-x-"` when `C-x` prefix is pending).
  [[nodiscard]] QString pending_keys_text() const;

  /// @brief Exposes the kill ring (front = most recent kill) for unit testing and inspection.
  [[nodiscard]] const std::deque<std::string>& kill_ring() const noexcept { return m_killRing; }

 private:
  static constexpr size_t kMaxKillRingEntries = 32;

  void push_kill(const std::string& text, bool append_to_top, bool prepend_to_top = false);
  void set_mark_at_caret(core::editor::BufferEngine* engine);
  void clear_mark(core::editor::BufferEngine* engine, bool collapse_selection);
  void sync_region_selection(core::editor::BufferEngine* engine);
  void recenter_viewport(core::editor::BufferEngine* engine, EditorViewport* viewport);
  bool handle_pending_cx(QKeyEvent* event, core::editor::BufferEngine* engine, bool read_only);
  void kill_to_line_end(core::editor::BufferEngine* engine);
  void kill_word_forward(core::editor::BufferEngine* engine);
  void kill_word_backward(core::editor::BufferEngine* engine);
  void kill_region(core::editor::BufferEngine* engine);
  void copy_region(core::editor::BufferEngine* engine);
  void yank(core::editor::BufferEngine* engine);
  void yank_pop(core::editor::BufferEngine* engine);

  bool m_enabled = false;
  bool m_markActive = false;
  size_t m_markByteOffset = 0;
  bool m_pendingCxPrefix = false;
  bool m_lastCommandWasKill = false;
  bool m_lastCommandWasYank = false;
  size_t m_lastYankStart = 0;
  size_t m_lastYankLen = 0;
  size_t m_yankRingIndex = 0;
  std::deque<std::string> m_killRing;
  EmacsHostCallbacks m_callbacks;
};

}  // namespace gridlock::ui::editor
