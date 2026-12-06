/**
 * @file VimInputHandler.hpp
 * @brief Stateful Vim modal input processor (`Normal`, `Insert`, `Visual`, `VisualLine`, `VisualBlock`)
 *        driving `BufferEngine` and `EditorViewport`.
 */

#pragma once

#include "core/editor/BufferEngine.hpp"
#include "core/editor/VimMotionEngine.hpp"

#include <QString>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

class QKeyEvent;

namespace gridlock::ui::editor {

class EditorViewport;

/**
 * @class VimInputHandler
 * @brief Handles Vim modal transitions, count accumulation, motions, search triggers, and visual spans.
 */
class VimInputHandler {
 public:
  using SearchOpenCallback = std::function<void(bool forward)>;
  using SearchStepCallback = std::function<bool(bool forward)>;

  VimInputHandler() = default;

  void set_enabled(bool enabled, core::editor::BufferEngine* engine, EditorViewport* viewport);
  [[nodiscard]] bool is_enabled() const noexcept { return m_enabled; }

  [[nodiscard]] core::editor::VimMode mode() const noexcept { return m_mode; }
  void set_mode(core::editor::VimMode mode, core::editor::BufferEngine* engine, EditorViewport* viewport);

  /** @brief Returns status bar mode indicator pill text (e.g. `"-- NORMAL --"`, `"-- INSERT --"`). */
  [[nodiscard]] QString mode_indicator_text() const;

  /** @brief Returns pending count/prefix key sequence for the status bar (e.g. `"5"`, `"3g"`, `"f"`). */
  [[nodiscard]] QString pending_keys_text() const;

  /** @brief Returns the last executed `VimMotionSpan` (for testing and operator composition). */
  [[nodiscard]] core::editor::VimMotionSpan last_motion_span() const noexcept { return m_lastMotionSpan; }

  /** @brief Installs optional `InlineFindBar` hooks for `/`, `?`, `n`, and `N`. */
  void set_search_callbacks(SearchOpenCallback on_open, SearchStepCallback on_step) {
    m_onSearchOpen = std::move(on_open);
    m_onSearchStep = std::move(on_step);
  }

  /** @brief Sets the active search query (used when `/` or `?` commits or `*`/`#` executes). */
  void set_active_search_pattern(std::string pattern, bool forward, bool whole_word);

  /**
   * @brief Processes `event` when Vim mode is enabled.
   * @param out_delegate_insert Set to true when `Insert` mode wants standard `EditorController` key handling.
   * @return True if `VimInputHandler` consumed the key event; false if unhandled (e.g. `F5`/`F10`/`F11` or Insert typing).
   */
  bool handle_key_press(QKeyEvent* event,
                        core::editor::BufferEngine* engine,
                        EditorViewport* viewport,
                        bool read_only,
                        bool* out_delegate_insert = nullptr);

 private:
  enum class PendingPrefix : uint8_t {
    None = 0,
    G = 1,
    FindForward = 2,
    FindBackward = 3,
    TillForward = 4,
    TillBackward = 5,
  };

  [[nodiscard]] std::optional<size_t> explicit_count() const;
  [[nodiscard]] size_t effective_count() const;
  void clear_pending() noexcept;
  void apply_motion(const core::editor::VimMotionSpan& span,
                    core::editor::BufferEngine* engine,
                    EditorViewport* viewport,
                    bool preserve_visual_col = false);
  void sync_visual_selection(core::editor::BufferEngine* engine);
  void sync_viewport_cursor_style(EditorViewport* viewport) const;

  bool m_enabled = false;
  core::editor::VimMode m_mode = core::editor::VimMode::Normal;
  std::string m_countDigits;
  PendingPrefix m_pendingPrefix = PendingPrefix::None;
  core::editor::VimLastCharFind m_lastCharFind{};
  core::editor::VimMotionSpan m_lastMotionSpan{};

  size_t m_visualAnchorByte = 0;
  size_t m_visualActiveByte = 0;
  size_t m_visualBlockAnchorLine = 0;
  size_t m_visualBlockAnchorCol = 0;
  std::optional<size_t> m_preferredVisualCol{};

  std::string m_searchPattern;
  bool m_searchForward = true;
  bool m_searchWholeWord = false;

  SearchOpenCallback m_onSearchOpen;
  SearchStepCallback m_onSearchStep;
};

}  // namespace gridlock::ui::editor
