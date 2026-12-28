/**
 * @file ShortcutManager.hpp
 * @brief Multi-key chord and function-key shortcut dispatcher for the GridLock workstation.
 *
 * Intercepts application-wide key press events via MainWindow::eventFilter() to
 * support single-key debugger controls (F5, F9, F10, F11, Alt+R) and editor
 * shortcuts (Alt+B Toggle Git Blame) as well as multi-stroke pane navigation
 * chords (e.g., Ctrl+W, H and Ctrl+W, L).
 */

#pragma once

#include <functional>
#include <vector>

#include <QAction>
#include <QHash>
#include <QKeyEvent>
#include <QKeySequence>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>

class QMenuBar;

namespace gridlock::core {

/// @brief Singleton multi-key chord state machine and user-customizable shortcut registry.
///
/// @par Chord Dispatch & Persistence
/// Intercepts key presses via `MainWindow::eventFilter()` on the GUI thread to dispatch
/// single-key debugger controls (`F5`, `F10`, `F11`) and multi-stroke pane chords
/// (`Ctrl+W, H/L`) while respecting modal dialog focus isolation. Persists overrides
/// through `ConfigManager::customShortcuts()` and mirrors them onto live `QAction`s.
class ShortcutManager : public QObject {
  Q_OBJECT
 public:
  /** @brief Callback type for toggling a breakpoint on the active source editor's current line. */
  using EditorToggleBreakpointHook = std::function<void()>;

  /** @brief UI-decoupled host callbacks registered by the workstation shell during startup. */
  struct HostHooks {
    QPointer<QObject> hostObject;          ///< Lifetime guard for the owning workstation shell.
    std::function<QMenuBar*()> menuBar;    ///< Returns the active menu bar for QAction synchronization.
    std::function<bool()> readyForMenuSync;///< Optional readiness predicate gating menu synchronization.
    std::function<void()> continueExecution;
    std::function<void()> stepOver;
    std::function<void()> stepInto;
    std::function<void()> stepOut;
    std::function<void()> stopSession;
    std::function<void()> newProject;
    std::function<void()> switchHeaderSource;
    std::function<void()> launchSession;
    EditorToggleBreakpointHook toggleBreakpoint;
    EditorToggleBreakpointHook editorToggleBreakpoint;
    std::function<void()> focusEditor;
    std::function<void()> focusExplorer;
    std::function<void()> gotoAddress;
    std::function<void()> lookupDocumentation;
    std::function<void(const QString&)> selectPerspective;
    std::function<void(const QString&)> selectBottomToolGroup;
    std::function<void()> toggleMaximizeBottomConsole;
    std::function<void()> toggleDisassemblySplit;
    std::function<void()> toggleZenMode;
    std::function<void()> revertAllPatches;
    std::function<void()> navigateBack;
    std::function<void()> navigateForward;
    std::function<void()> workspaceSearch;
    std::function<void()> findInFiles;
    std::function<void()> replaceInFiles;
    std::function<void()> foldBlock;
    std::function<void()> unfoldBlock;
    std::function<void()> foldAll;
    std::function<void()> unfoldAll;
    std::function<void()> quickFix;
    std::function<void()> signatureHelp;
    std::function<void()> callHierarchy;
    std::function<void()> typeHierarchy;
    std::function<void()> runWithoutDebugger;
    std::function<void()> toggleGitBlame;
    std::function<void(const QString&)> invokeOrgAction;
    std::function<bool(QObject*, const QKeySequence&)> shouldYieldToEditorMode;
  };

  /** @brief Metadata and live binding descriptor for a customizable workstation action. */
  struct ActionBinding {
    QString id;                         ///< Stable identifier (e.g., "actionCommandPalette", "debug.continue").
    QString category;                   ///< Canonical semantic category (e.g., "Debug & Breakpoints", "Git", "Plugins").
    QString label;                      ///< Clean spaced, title-cased human-readable action title.
    QString scope = QStringLiteral("Global"); ///< Activation context ("Global", "Editor", or "Window").
    QKeySequence defaultShortcut;       ///< Built-in default shortcut sequence.
    QKeySequence currentShortcut;       ///< Active shortcut sequence (default or user override).
    QPointer<QAction> boundAction;      ///< Optional live QAction updated via QAction::setShortcut().
    std::function<void()> callback;     ///< Optional chord/key handler for non-menu actions.
    bool isMenuAction = false;          ///< True when synchronized from MainWindow::menuBar().
    bool isPluginAction = false;        ///< True when registered by or synced from a plugin surface.
    bool requireEditorFocus = false;    ///< True when shortcut only fires on a focused code editor surface.
    bool ignoreAutoRepeat = false;      ///< True for toggle actions that ignore held-key auto-repeat.
  };

  /** @brief RAII guard that suspends global shortcut dispatch while a key-capture UI is active. */
  class ScopedCaptureSuspend {
   public:
    ScopedCaptureSuspend() { ShortcutManager::instance().setCaptureSuspended(true); }
    ~ScopedCaptureSuspend() { ShortcutManager::instance().setCaptureSuspended(false); }
    ScopedCaptureSuspend(const ScopedCaptureSuspend&) = delete;
    ScopedCaptureSuspend& operator=(const ScopedCaptureSuspend&) = delete;
  };

  /** @brief Returns the process-wide ShortcutManager singleton instance. */
  static ShortcutManager& instance() {
    static ShortcutManager instance;
    return instance;
  }

  /** @brief Binds default debugging/navigation chords and synchronizes menu actions using @p hostHooks. */
  void initialize(HostHooks hostHooks);

  /** @brief Synchronizes all static QActions in the registered menu bar and applies persisted shortcut overrides. */
  void syncMenuActionsFromMainWindow();

  /** @brief Processes a key press event and advances or resets the active key chord. */
  bool handleKeyPress(QObject* watched, QKeyEvent* event);

  /** @brief Returns all registered customizable action bindings in display order. */
  const QList<ActionBinding>& registeredBindings() const { return m_bindings; }

  /** @brief Returns true when @p actionId is registered in ShortcutManager. */
  [[nodiscard]] bool hasAction(const QString& actionId) const;

  /** @brief Returns the active shortcut for @p actionId, or an empty sequence if unbound. */
  QKeySequence shortcutForAction(const QString& actionId) const;

  /** @brief Updates the active shortcut for @p actionId, live-updating any bound QAction and optionally persisting. */
  bool setShortcutForAction(const QString& actionId, const QKeySequence& sequence, bool persist = true);

  /** @brief Restores all registered bindings to their built-in defaults and optionally clears persisted overrides. */
  void resetAllToDefaults(bool persist = true);

  /** @brief Restores all registered bindings in @p category to their built-in defaults. */
  void resetCategoryToDefaults(const QString& category, bool persist = true);

  /** @brief Registers or updates a plugin-provided action under the `"Plugins"` category. */
  void registerPluginAction(const QString& id,
                            const QString& label,
                            const QKeySequence& defaultSeq = QKeySequence(),
                            std::function<void()> cb = {},
                            const QString& scope = QStringLiteral("Global"));

  /** @brief Removes a previously registered plugin action by @p id. */
  void unregisterPluginAction(const QString& id);

  /** @brief Returns all registered bindings currently assigned to @p sequence. */
  [[nodiscard]] QList<ActionBinding> bindingsForSequence(const QKeySequence& sequence) const;

  /** @brief Returns ordered canonical semantic category names used by Keybindings Preferences. */
  [[nodiscard]] static QStringList canonicalCategories();

  /** @brief Maps an action's id, raw menu category, and label to a canonical semantic category. */
  [[nodiscard]] static QString classifyCategory(const QString& id,
                                                const QString& rawCategory,
                                                const QString& label,
                                                bool isPlugin = false);

  /** @brief Returns true if two shortcut scopes can collide at runtime. */
  [[nodiscard]] static bool scopesOverlap(const QString& scopeA, const QString& scopeB) noexcept;

  /** @brief Reference-counted toggle suspending global shortcut dispatch during interactive key capture. */
  void setCaptureSuspended(bool suspended) noexcept;
  [[nodiscard]] bool isCaptureSuspended() const noexcept { return m_captureSuspendDepth > 0; }

  /** @brief Sanitizes a raw menu/action title into clean spaced English without mnemonics or underscores. */
  static QString sanitizeActionLabel(const QString& rawText);

 signals:
  /** @brief Emitted whenever one or more shortcut bindings are customized or reset. */
  void shortcutsChanged();

 private:
  ShortcutManager() = default;
  ~ShortcutManager() override = default;

  void registerChordBinding(const QString& id, const QString& category, const QString& label,
                            const QKeySequence& defaultSeq, std::function<void()> cb,
                            bool requireEditorFocus = false, bool ignoreAutoRepeat = false);
  void rebuildChordTable();

  std::vector<int> m_currentChord;
  int m_captureSuspendDepth = 0;
  HostHooks m_hostHooks;
  QList<ActionBinding> m_bindings;
  QHash<QString, int> m_indexById;
  QHash<QString, QKeySequence> m_customOverrides;
  QHash<QKeySequence, int> m_actionIndexBySeq;
};

}  // namespace gridlock::core
