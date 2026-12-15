/**
 * @file VimInputHandler.hpp
 * @brief Stateful Vim modal input processor (`Normal`, `Insert`, `Visual`, `VisualLine`, `VisualBlock`),
 *        composable operators, registers, AST text objects, `.` dot-repeat, `q`/`@` macros, and `:` Ex trigger.
 */

#pragma once

#include "VimOperatorExecutor.hpp"
#include "core/editor/BufferEngine.hpp"
#include "core/editor/VimMotionEngine.hpp"
#include "core/editor/VimTextObjectResolver.hpp"

#include <QString>
#include <Qt>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

class QKeyEvent;

namespace gridlock::ui::editor {

class EditorViewport;

/**
 * @class VimInputHandler
 * @brief Handles Vim modal transitions, composable operators, registers, text objects,
 *        `.` dot-repeat, `q`/`@` macro recording/playback, Visual Block edits, and `:` Ex triggers.
 */
class VimInputHandler {
 public:
  using SearchOpenCallback = std::function<void(bool forward)>;
  using SearchStepCallback = std::function<bool(bool forward)>;
  using ExOpenCallback = std::function<void(const QString& initialPrefix)>;
  using CodeActionCallback = std::function<void()>;
  using FoldEnsureCallback = std::function<void()>;
  using FoldChangeCallback = std::function<void()>;
  using KeyReplayCallback = std::function<void(int key, Qt::KeyboardModifiers mods, const QString& text)>;
  using AstAncestorFn = core::editor::VimTextObjectResolver::AstAncestorFn;

  VimInputHandler() = default;

  void set_enabled(bool enabled, core::editor::BufferEngine* engine, EditorViewport* viewport);
  [[nodiscard]] bool is_enabled() const noexcept { return m_enabled; }

  [[nodiscard]] core::editor::VimMode mode() const noexcept { return m_mode; }
  void set_mode(core::editor::VimMode mode, core::editor::BufferEngine* engine, EditorViewport* viewport);

  /** @brief Returns status bar mode indicator pill text (including `" recording @a"` when active). */
  [[nodiscard]] QString mode_indicator_text() const;

  /** @brief Returns pending register/count/operator/prefix key sequence for the status bar. */
  [[nodiscard]] QString pending_keys_text() const;

  /** @brief Returns active macro register being recorded (`'\0'` when not recording). */
  [[nodiscard]] char recording_macro_register() const noexcept { return m_recordingMacroReg; }

  /** @brief Returns the last executed `VimMotionSpan` (for testing and operator composition). */
  [[nodiscard]] core::editor::VimMotionSpan last_motion_span() const noexcept { return m_lastMotionSpan; }

  /** @brief Returns the 1-based `[startLine, endLine]` marks captured on the last Visual mode exit (`{0, 0}` if none). */
  [[nodiscard]] std::pair<int, int> last_visual_line_range() const noexcept {
    return {m_visualMarkStartLine, m_visualMarkEndLine};
  }

  void set_search_callbacks(SearchOpenCallback on_open, SearchStepCallback on_step) {
    m_onSearchOpen = std::move(on_open);
    m_onSearchStep = std::move(on_step);
  }
  void set_ex_open_callback(ExOpenCallback on_ex_open) { m_onExOpen = std::move(on_ex_open); }
  void set_code_action_callback(CodeActionCallback on_code_action) { m_onCodeAction = std::move(on_code_action); }
  void set_fold_callbacks(FoldEnsureCallback on_ensure, FoldChangeCallback on_changed) {
    m_onFoldEnsure = std::move(on_ensure);
    m_onFoldChanged = std::move(on_changed);
  }
  void set_key_replay_callback(KeyReplayCallback replay_fn) { m_keyReplayFn = std::move(replay_fn); }
  void set_ast_ancestor_provider(AstAncestorFn fn) { m_astAncestorFn = std::move(fn); }

  enum class SearchDirection : uint8_t { Forward = 0, Backward = 1 };
  enum class SearchMatchMode : uint8_t { Substring = 0, WholeWord = 1 };

  void set_active_search_pattern(std::string pattern, SearchDirection direction, SearchMatchMode match_mode);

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
    RegisterQuote = 6,
    ReplaceChar = 7,
    TextObjInner = 8,
    TextObjAround = 9,
    MacroRecordReg = 10,
    MacroPlayReg = 11,
    Z = 12,
  };

  [[nodiscard]] std::optional<size_t> explicit_count() const;
  [[nodiscard]] size_t effective_count() const;
  void clear_pending() noexcept;
  void reset_dot_stroke() noexcept;
  void commit_dot_stroke() noexcept;
  void execute_dot_repeat(std::optional<size_t> override_count,
                          core::editor::BufferEngine* engine,
                          EditorViewport* viewport);
  void execute_macro_playback(char reg_ch,
                              size_t count,
                              core::editor::BufferEngine* engine,
                              EditorViewport* viewport);
  void close_insert_undo_group(core::editor::BufferEngine* engine) noexcept;
  void begin_change_insert_mode(core::editor::BufferEngine* engine, EditorViewport* viewport);
  bool handle_pending_prefix(QKeyEvent* event,
                             size_t cur_byte,
                             core::editor::BufferEngine* engine,
                             EditorViewport* viewport,
                             bool read_only);
  void apply_motion(const core::editor::VimMotionSpan& span,
                    size_t origin_byte,
                    core::editor::BufferEngine* engine,
                    EditorViewport* viewport,
                    bool preserve_visual_col = false);
  bool apply_span_to_pending_or_visual(const core::editor::VimByteSpan& span,
                                       core::editor::BufferEngine* engine,
                                       EditorViewport* viewport,
                                       bool read_only);
  bool execute_visual_operator(VimOperatorKind op,
                               core::editor::BufferEngine* engine,
                               EditorViewport* viewport,
                               bool read_only);
  void start_or_double_operator(VimOperatorKind op,
                                size_t cur_byte,
                                core::editor::BufferEngine* engine,
                                EditorViewport* viewport,
                                bool read_only);
  void sync_visual_selection(core::editor::BufferEngine* engine);
  void sync_viewport_cursor_style(EditorViewport* viewport) const;

  bool m_enabled = false;
  core::editor::VimMode m_mode = core::editor::VimMode::Normal;
  std::string m_countDigits;
  std::string m_opCountDigits;
  char m_pendingRegister = '\0';
  VimOperatorKind m_pendingOp = VimOperatorKind::None;
  PendingPrefix m_pendingPrefix = PendingPrefix::None;
  bool m_insertUndoGroupOpen = false;
  core::editor::VimLastCharFind m_lastCharFind = {};
  core::editor::VimMotionSpan m_lastMotionSpan = {};

  /// @name Dot-repeat (`.`) recorder
  /// @{
  std::vector<VimRecordedKey> m_strokeCoreKeys;  ///< Keystrokes recorded in the current operator/insert cycle.
  char m_strokeRegister = '\0';                  ///< Register selected for the current stroke.
  size_t m_strokeEffectiveCount = 1;             ///< Numeric count prefix for the current stroke.
  bool m_strokeMutated = false;                  ///< True if the current stroke mutated the buffer.
  std::vector<VimRecordedKey> m_lastDotCoreKeys; ///< Last repeatable mutating keystroke sequence.
  char m_lastDotRegister = '\0';                 ///< Register captured for dot-repeat.
  size_t m_lastDotCount = 1;                     ///< Repeat count captured for dot-repeat.
  bool m_replayingDot = false;                   ///< Guard preventing recursive recording during `.` replay.
  /// @}

  /// @name Macro (`q` / `@`) recorder & playback
  /// @{
  char m_recordingMacroReg = '\0';               ///< Target register while recording (`'\0'` when idle).
  char m_lastPlayedMacroReg = '\0';              ///< Register used by `@@`.
  std::vector<VimRecordedKey> m_macroBuffer;     ///< Buffered keystrokes for the active macro recording.
  uint32_t m_macroReplayDepth = 0;               ///< Recursion depth guard for nested `@` macro playback.
  /// @}

  size_t m_visualAnchorByte = 0;
  size_t m_visualActiveByte = 0;
  size_t m_visualBlockAnchorLine = 0;
  size_t m_visualBlockAnchorCol = 0;
  int m_visualMarkStartLine = 0;
  int m_visualMarkEndLine = 0;
  std::optional<size_t> m_preferredVisualCol{};

  std::string m_searchPattern;
  bool m_searchForward = true;
  bool m_searchWholeWord = false;

  SearchOpenCallback m_onSearchOpen;
  SearchStepCallback m_onSearchStep;
  ExOpenCallback m_onExOpen;
  CodeActionCallback m_onCodeAction;
  FoldEnsureCallback m_onFoldEnsure;
  FoldChangeCallback m_onFoldChanged;
  KeyReplayCallback m_keyReplayFn;
  AstAncestorFn m_astAncestorFn;
};

}  // namespace gridlock::ui::editor
