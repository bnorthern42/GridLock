/**
 * @file KeySequenceDispatcher.hpp
 * @brief Unified arbitrary-depth key-sequence state machine powered by `KeyBindingManager`
 *        and `WhichKeyPopup` (superseding `KeyChordDispatcher` as the single dispatcher).
 *
 * Handles all 8 keybinding patterns (single key, modifier chord, modifier-only leader on clean
 * release, sequential, modified sequence, multiple modified, mixed, nested leaders), Emacs-mode
 * `Ctrl+K`/`Ctrl+A`/`Ctrl+Y` exemptions, text-input/Vim Insert safety, `Esc`/`Backspace`/`Enter`
 * navigation, fast-typist suppression, timeouts, focus-loss cancellation, and live preference sync.
 */

#pragma once

#include "../../core/input/KeyChordTrie.hpp"
#include "../../core/keybindings/KeyBindingManager.hpp"
#include "../widgets/WhichKeyPopup.hpp"

#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QVector>

#include <functional>
#include <memory>

class QKeyEvent;
class QWidget;

namespace gridlock::core::plugins {
class PluginHostBridge;
}

namespace gridlock::ui {

class MainWindow;
class SourceCodeView;

class KeySequenceDispatcher : public QObject {
  Q_OBJECT

 public:
  /// @brief Optional override callback for executing matched actions (returns true if handled).
  using ActionExecutorFn = std::function<bool(const QString& actionId, const QString& args)>;

  explicit KeySequenceDispatcher(MainWindow* mainWindow = nullptr,
                                 QObject* parent = nullptr,
                                 core::keybindings::KeyBindingManager* managerOverride = nullptr);
  ~KeySequenceDispatcher() override;

  /// @brief Attaches an explicit target `SourceCodeView` (for standalone widget tests without `MainWindow`).
  void setStandaloneEditor(SourceCodeView* editor);

  /// @brief Attaches an explicit standalone host widget (for tests without `MainWindow`).
  void setStandaloneHost(QWidget* hostWidget);

  /// @brief Connects a `PluginHostBridge` so C99 and Lua plugin chords and commands synchronize live.
  void setPluginBridge(core::plugins::PluginHostBridge* bridge);

  /// @brief Installs a custom action executor callback (useful for headless tests or custom host routing).
  void setActionExecutor(ActionExecutorFn executor) { m_actionExecutor = std::move(executor); }

  /// @brief Temporarily pauses or resumes sequence dispatching (e.g., during key recording).
  void setPaused(bool paused);
  [[nodiscard]] bool isPaused() const noexcept;

  /// @brief Rebuilds default + plugin + `init.lua` bindings into the active `KeyBindingManager`.
  void reloadBindings();

  /// @brief Directly feeds a `QKeyEvent` (`KeyPress` or `KeyRelease`) for `targetWidget`.
  bool processKeyEvent(QKeyEvent* event, QWidget* targetWidget);

  /// @brief Cancels any active sequence, clears modifier-only candidate, and hides `WhichKeyPopup`.
  void resetChordState(bool emitCancelNotice = false);

  /// @brief Alias for `resetChordState()`.
  void resetSequenceState(bool emitCancelNotice = false) { resetChordState(emitCancelNotice); }

  [[nodiscard]] bool hasPendingPrefix() const noexcept { return !m_pendingSequence.empty(); }
  [[nodiscard]] const core::keybindings::KeySequence& pendingSequence() const noexcept { return m_pendingSequence; }
  [[nodiscard]] core::keybindings::KeyBindingManager* keyBindingManager() noexcept { return m_manager; }
  [[nodiscard]] const core::keybindings::KeyBindingManager* keyBindingManager() const noexcept { return m_manager; }
  [[nodiscard]] core::input::KeyChordTrie& trie() noexcept { return m_compatTrie; }
  [[nodiscard]] const core::input::KeyChordTrie& trie() const noexcept { return m_compatTrie; }
  [[nodiscard]] WhichKeyPopup* whichKeyPopup() noexcept { return m_popup; }
  [[nodiscard]] WhichKeyPopup* whatKeyPopup() noexcept { return m_popup; }
  [[nodiscard]] int whatKeyDelayMs() const noexcept;
  void setWhatKeyDelayMs(int delayMs);

  /// @brief Returns true when `commandId` resolves to a built-in handler, a `MainWindow` `QAction`, or a plugin command.
  [[nodiscard]] bool hasHandlerForCommand(const QString& commandId) const;
  /// @brief Returns true when `commandId` is dispatched directly by `KeySequenceDispatcher::executeNode()`.
  [[nodiscard]] static bool isBuiltinCommandHandled(const QString& commandId);

  /// @brief Shared Emacs-mode routing guard: returns true when an Emacs editing chord (`Ctrl+K`,
  ///        `Ctrl+A`, `Ctrl+Y`, etc.) inside an Emacs-mode editor has NO explicit `Editor Emacs`
  ///        override in `trie` and must pass straight through to `EmacsInputHandler`.
  [[nodiscard]] static bool shouldDeferToEmacsHandler(
      const QWidget* targetWidget,
      const SourceCodeView* editor,
      const QKeyEvent* event,
      const core::keybindings::KeyStroke& stroke,
      const core::keybindings::KeyBindingTrie& trie,
      bool caseSensitive);

 signals:
  void commandExecuted(const QString& commandId, const QString& args);
  void snippetExpanded(const QString& snippetPrefix);
  void chordCancelled(const QString& message);
  void whatKeyShown(const QString& breadcrumb);
  void whichKeyShown(const QString& sequenceText, const QString& breadcrumb);

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  [[nodiscard]] SourceCodeView* resolveActiveEditor(QWidget* targetWidget) const;
  [[nodiscard]] QString resolveActiveContext(QWidget* targetWidget, const SourceCodeView* editor) const;
  [[nodiscard]] bool isTargetInHostScope(QWidget* widget) const;
  [[nodiscard]] static bool isExcludedTextInputWidget(const QWidget* targetWidget);
  [[nodiscard]] static bool isCaptureWidget(const QWidget* targetWidget);
  [[nodiscard]] bool isUnmodifiedTypingBlocked(const core::keybindings::KeyStroke& stroke,
                                               const QWidget* targetWidget,
                                               const SourceCodeView* editor,
                                               const QString& activeContext) const;
  bool advanceSequence(const core::keybindings::KeyStroke& stroke,
                       QWidget* targetWidget,
                       SourceCodeView* editor,
                       const QString& activeContext);
  void showOrUpdatePopup(SourceCodeView* editor);
  void armSequenceTimeout();
  void executeNode(const core::keybindings::KeyBindingNode& node, SourceCodeView* editor);
  void syncCompatTrie();
  void onPreferencesChanged();

  QPointer<MainWindow> m_mainWindow;
  QPointer<SourceCodeView> m_standaloneEditor;
  QPointer<QWidget> m_standaloneHost;
  QPointer<core::plugins::PluginHostBridge> m_pluginBridge;
  std::unique_ptr<core::keybindings::KeyBindingManager> m_ownedManager;
  core::keybindings::KeyBindingManager* m_manager = nullptr;
  core::input::KeyChordTrie m_compatTrie;
  ActionExecutorFn m_actionExecutor;

  core::keybindings::KeySequence m_pendingSequence;
  QString m_pendingContext;
  core::keybindings::KeyTrieResolveResult m_lastResolve;

  Qt::KeyboardModifiers m_modCandidate = Qt::NoModifier;
  bool m_modCandidateTainted = false;
  bool m_explicitlyPaused = false;
  bool m_hasCustomDelayOverride = false;
  int m_delayOverrideMs = 300;

  QTimer* m_popupTimer = nullptr;
  QTimer* m_timeoutTimer = nullptr;
  QPointer<WhichKeyPopup> m_popup;
};

}  // namespace gridlock::ui
