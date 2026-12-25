/**
 * @file KeyChordDispatcher.hpp
 * @brief Event-filter multi-stroke key-chord state machine connecting `KeyChordTrie`,
 *        `WhatKeyPopup`, Vim `<leader>` mode isolation, `SnippetRegistry`, and `MainWindow`.
 */

#pragma once

#include "../../core/input/KeyChordTrie.hpp"
#include "../widgets/WhatKeyPopup.hpp"

#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QVector>

class QKeyEvent;

namespace gridlock::core::plugins {
class PluginHostBridge;
}

namespace gridlock::ui {

class MainWindow;
class SourceCodeView;

class KeyChordDispatcher : public QObject {
  Q_OBJECT

 public:
  explicit KeyChordDispatcher(MainWindow* mainWindow = nullptr, QObject* parent = nullptr);
  ~KeyChordDispatcher() override;

  /// @brief Attaches an explicit target `SourceCodeView` (for standalone widget tests without `MainWindow`).
  void setStandaloneEditor(SourceCodeView* editor);

  /// @brief Connects a `PluginHostBridge` so C99 and Lua plugin chords populate `WhatKeyPopup`.
  void setPluginBridge(core::plugins::PluginHostBridge* bridge);

  /// @brief Rebuilds the `KeyChordTrie` from defaults, `ConfigManager`, `SnippetRegistry`, and plugins.
  void reloadBindings();

  /// @brief Directly feeds a `QKeyEvent` for `targetWidget`, returning true when consumed by a chord.
  bool processKeyEvent(QKeyEvent* event, QWidget* targetWidget);

  /// @brief Cancels any in-flight chord prefix and hides `WhatKeyPopup`.
  void resetChordState(bool emitCancelNotice = false);

  [[nodiscard]] bool hasPendingPrefix() const noexcept { return !m_pendingSequence.isEmpty(); }
  [[nodiscard]] core::input::KeyChordTrie& trie() noexcept { return m_trie; }
  [[nodiscard]] const core::input::KeyChordTrie& trie() const noexcept { return m_trie; }
  [[nodiscard]] WhatKeyPopup* whatKeyPopup() noexcept { return m_popup; }
  [[nodiscard]] int whatKeyDelayMs() const noexcept { return m_delayMs; }
  void setWhatKeyDelayMs(int delayMs);

  /// @brief Returns true when `commandId` resolves to a built-in handler, a `MainWindow` `QAction`, or a plugin command.
  [[nodiscard]] bool hasHandlerForCommand(const QString& commandId) const;
  /// @brief Returns true when `commandId` is dispatched directly by `KeyChordDispatcher::executeLeaf()`.
  [[nodiscard]] static bool isBuiltinCommandHandled(const QString& commandId);

 signals:
  void commandExecuted(const QString& commandId, const QString& args);
  void snippetExpanded(const QString& snippetPrefix);
  void chordCancelled(const QString& message);
  void whatKeyShown(const QString& breadcrumb);

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  [[nodiscard]] SourceCodeView* resolveActiveEditor(QWidget* targetWidget) const;
  [[nodiscard]] bool isLeaderAllowedForTarget(QWidget* targetWidget,
                                              const SourceCodeView* editor) const;
  [[nodiscard]] bool isEmacsAllowedForTarget(QWidget* targetWidget,
                                             const SourceCodeView* editor) const;
  [[nodiscard]] static bool isExcludedTextInputWidget(QWidget* targetWidget);
  void executeLeaf(const core::input::KeyChordLeaf& leaf, SourceCodeView* editor);

  QPointer<MainWindow> m_mainWindow;
  QPointer<SourceCodeView> m_standaloneEditor;
  QPointer<core::plugins::PluginHostBridge> m_pluginBridge;
  core::input::KeyChordTrie m_trie;
  QVector<core::input::KeyStroke> m_pendingSequence;
  bool m_pendingAllowLeader = false;
  bool m_pendingAllowEmacs = false;
  QTimer* m_popupTimer = nullptr;
  WhatKeyPopup* m_popup = nullptr;
  core::input::KeyChordEvalResult m_lastPendingEval;
  int m_delayMs = 350;
};

}  // namespace gridlock::ui
