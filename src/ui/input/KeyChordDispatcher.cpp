/**
 * @file KeyChordDispatcher.cpp
 * @brief Implementation of multi-stroke `KeyChordDispatcher` with Vim `<leader>` mode isolation,
 *        delayed `WhatKeyPopup` reveal, and direct snippet / command execution.
 */

#include "KeyChordDispatcher.hpp"

#include "../../core/config/InitLuaLoader.hpp"
#include "../../core/editor/SnippetRegistry.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/plugins/PluginHostBridge.hpp"
#include "../EditorTabManager.hpp"
#include "../../core/managers/ShortcutManager.hpp"
#include "../dialogs/preferences/KeybindingsSettingsPage.hpp"
#include "../editor/EmacsInputHandler.hpp"
#include "../mainwindow/MainWindow.hpp"
#include "../views/editor/SourceCodeView.hpp"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QSpinBox>
#include <QStatusBar>
#include <QTextEdit>

#include <algorithm>

namespace gridlock::ui {

namespace {

bool isTargetInsideEditor(QWidget* targetWidget, const SourceCodeView* editor) {
  return editor != nullptr && targetWidget != nullptr &&
         (targetWidget == editor || editor->isAncestorOf(targetWidget));
}

}  // namespace

KeyChordDispatcher::KeyChordDispatcher(MainWindow* mainWindow, QObject* parent)
    : QObject(parent ? parent : static_cast<QObject*>(mainWindow)),
      m_mainWindow(mainWindow),
      m_popupTimer(new QTimer(this)),
      m_popup(new WhatKeyPopup(mainWindow)) {
  m_delayMs = core::ConfigManager::instance().whatKeyDelayMs();
  m_popupTimer->setSingleShot(true);
  connect(m_popupTimer, &QTimer::timeout, this, [this]() {
    if (m_pendingSequence.isEmpty() || m_lastPendingEval.children.isEmpty()) return;
    SourceCodeView* ed = resolveActiveEditor(QApplication::focusWidget());
    m_popup->showChordMenu(m_lastPendingEval.breadcrumb, m_lastPendingEval.children,
                           ed ? ed->currentFile() : QString());
    emit whatKeyShown(m_lastPendingEval.breadcrumb);
  });

  connect(&core::editor::SnippetRegistry::instance(),
          &core::editor::SnippetRegistry::snippetsChanged, this,
          [this]() { reloadBindings(); });

  reloadBindings();

  if (qApp) qApp->installEventFilter(this);
}

KeyChordDispatcher::~KeyChordDispatcher() {
  if (qApp) qApp->removeEventFilter(this);
  if (m_popup) {
    m_popup->dismiss();
    delete m_popup;
    m_popup = nullptr;
  }
}

void KeyChordDispatcher::setStandaloneEditor(SourceCodeView* editor) {
  m_standaloneEditor = editor;
}

void KeyChordDispatcher::setPluginBridge(core::plugins::PluginHostBridge* bridge) {
  m_pluginBridge = bridge;
  if (m_pluginBridge && m_pluginBridge->keymapEngine()) {
    connect(m_pluginBridge->keymapEngine(), &core::plugins::KeymapTrieEngine::keymapsChanged,
            this, &KeyChordDispatcher::reloadBindings, Qt::UniqueConnection);
  }
  reloadBindings();
}

void KeyChordDispatcher::setWhatKeyDelayMs(int delayMs) {
  m_delayMs = std::clamp(delayMs, 20, 3000);
}

void KeyChordDispatcher::reloadBindings() {
  const QString leader = core::ConfigManager::instance().leaderKeyNotation();
  m_delayMs = core::ConfigManager::instance().whatKeyDelayMs();
  const QString wsRoot =
      m_mainWindow ? m_mainWindow->activeWorkspaceDirectory()
                   : core::ConfigManager::instance().workspacePath().trimmed();
  m_trie.populateDefaults(leader, wsRoot);
  if (m_pluginBridge && m_pluginBridge->keymapEngine()) {
    m_trie.importPluginChords(m_pluginBridge->keymapEngine()->exportedPluginChords());
  }
  for (const auto& km : core::config::InitLuaLoader::instance().lastReport().keymapRequests) {
    const bool leaderScoped = (km.mode == QLatin1String("leader") ||
                               km.mode == QLatin1String("normal") ||
                               km.mode == QLatin1String("vim"));
    const bool emacsScoped = (km.mode == QLatin1String("emacs"));
    if (leaderScoped || emacsScoped || km.chord.contains(QLatin1Char(' '))) {
      m_trie.bindCommand(km.chord, km.commandId, km.commandId, QStringLiteral("init.lua"),
                         QString(), leaderScoped, emacsScoped);
    }
  }
}

void KeyChordDispatcher::resetChordState(bool emitCancelNotice) {
  const QString prevBreadcrumb = core::input::KeyChordTrie::formatBreadcrumb(m_pendingSequence);
  m_popupTimer->stop();
  m_pendingSequence.clear();
  m_lastPendingEval = {};
  if (m_popup) m_popup->dismiss();
  if (emitCancelNotice && !prevBreadcrumb.isEmpty()) {
    const QString msg = tr("Chord cancelled (%1)").arg(prevBreadcrumb);
    if (m_mainWindow && m_mainWindow->statusBar()) {
      m_mainWindow->statusBar()->showMessage(msg, 2000);
    }
    emit chordCancelled(msg);
  }
}

SourceCodeView* KeyChordDispatcher::resolveActiveEditor(QWidget* targetWidget) const {
  for (QWidget* w = targetWidget; w != nullptr; w = w->parentWidget()) {
    if (auto* sv = qobject_cast<SourceCodeView*>(w)) return sv;
  }
  if (!m_standaloneEditor.isNull()) return m_standaloneEditor.data();
  if (m_mainWindow && m_mainWindow->editorTabManager()) {
    return m_mainWindow->editorTabManager()->currentSourceCodeView();
  }
  return nullptr;
}

bool KeyChordDispatcher::isExcludedTextInputWidget(QWidget* targetWidget) {
  if (core::ShortcutManager::instance().isCaptureSuspended()) return true;
  for (QWidget* w = targetWidget; w != nullptr; w = w->parentWidget()) {
    if (w->property("gridlock_key_capture").toBool()) return true;
    if (qobject_cast<KeySequenceRecorderWidget*>(w) != nullptr) return true;
    if (qobject_cast<QLineEdit*>(w) != nullptr) return true;
    if (qobject_cast<QPlainTextEdit*>(w) != nullptr) return true;
    if (qobject_cast<QTextEdit*>(w) != nullptr) return true;
    if (qobject_cast<QComboBox*>(w) != nullptr) return true;
    if (qobject_cast<QSpinBox*>(w) != nullptr) return true;
  }
  return false;
}

bool KeyChordDispatcher::isLeaderAllowedForTarget(QWidget* targetWidget,
                                                  const SourceCodeView* editor) const {
  if (!editor || isExcludedTextInputWidget(targetWidget)) return false;
  auto* ctrl = editor->editorController();
  if (!ctrl || !ctrl->is_vim_mode_enabled()) return false;
  const auto mode = ctrl->vim_mode();
  return mode == core::editor::VimMode::Normal || mode == core::editor::VimMode::Visual ||
         mode == core::editor::VimMode::VisualLine || mode == core::editor::VimMode::VisualBlock;
}

bool KeyChordDispatcher::isEmacsAllowedForTarget(QWidget* targetWidget,
                                                 const SourceCodeView* editor) const {
  if (!editor || isExcludedTextInputWidget(targetWidget)) return false;
  return editor->isEmacsModeEnabled();
}

bool KeyChordDispatcher::eventFilter(QObject* watched, QEvent* event) {
  if (!event || !watched || !watched->isWidgetType()) return QObject::eventFilter(watched, event);
  auto* widget = static_cast<QWidget*>(watched);

  // Restrict to our MainWindow hierarchy (or standalone test editor).
  if (m_mainWindow) {
    if (widget->window() != m_mainWindow.data()) return false;
  } else if (m_standaloneEditor) {
    if (widget != m_standaloneEditor.data() && !m_standaloneEditor->isAncestorOf(widget)) {
      return false;
    }
  } else {
    return false;
  }

  if (event->type() == QEvent::ShortcutOverride) {
    auto* ke = static_cast<QKeyEvent*>(event);
    if (hasPendingPrefix()) {
      event->accept();
      return true;
    }
    core::input::KeyStroke ks;
    if (!core::input::KeyStroke::fromQtKeyEvent(ke, &ks)) return false;
    if (isExcludedTextInputWidget(widget)) return false;
    SourceCodeView* ed = resolveActiveEditor(widget);
    const bool allowLeader = isLeaderAllowedForTarget(widget, ed);
    const bool allowEmacs = isEmacsAllowedForTarget(widget, ed);
    if (allowEmacs && isTargetInsideEditor(widget, ed) &&
        editor::EmacsInputHandler::is_emacs_binding_key(ke, /*include_cx_prefix=*/false)) {
      return false;
    }
    const auto probe = m_trie.evaluate({ks}, allowLeader, allowEmacs);
    if (probe.disposition != core::input::KeyChordDisposition::NoMatch) {
      event->accept();
      return true;
    }
    return false;
  }

  if (event->type() == QEvent::KeyPress) {
    auto* ke = static_cast<QKeyEvent*>(event);
    if (processKeyEvent(ke, widget)) return true;
  }
  return QObject::eventFilter(watched, event);
}

bool KeyChordDispatcher::processKeyEvent(QKeyEvent* event, QWidget* targetWidget) {
  if (!event) return false;
  if (isExcludedTextInputWidget(targetWidget)) {
    if (hasPendingPrefix()) resetChordState(false);
    return false;
  }

  const bool isCtrlG = event->modifiers().testFlag(Qt::ControlModifier) &&
                       !event->modifiers().testFlag(Qt::AltModifier) &&
                       event->key() == Qt::Key_G;
  if (hasPendingPrefix() && (event->key() == Qt::Key_Escape || isCtrlG)) {
    resetChordState(/*emitCancelNotice=*/true);
    event->accept();
    return true;
  }

  core::input::KeyStroke ks;
  if (!core::input::KeyStroke::fromQtKeyEvent(event, &ks)) return false;

  SourceCodeView* editor = resolveActiveEditor(targetWidget);
  const bool allowLeader =
      hasPendingPrefix() ? m_pendingAllowLeader : isLeaderAllowedForTarget(targetWidget, editor);
  const bool allowEmacs =
      hasPendingPrefix() ? m_pendingAllowEmacs : isEmacsAllowedForTarget(targetWidget, editor);
  if (!hasPendingPrefix() && allowEmacs && isTargetInsideEditor(targetWidget, editor) &&
      editor::EmacsInputHandler::is_emacs_binding_key(event, /*include_cx_prefix=*/false)) {
    return false;
  }

  QVector<core::input::KeyStroke> candidate = m_pendingSequence;
  candidate.append(ks);

  const auto eval = m_trie.evaluate(candidate, allowLeader, allowEmacs);
  if (eval.disposition == core::input::KeyChordDisposition::NoMatch) {
    if (hasPendingPrefix()) {
      // Unbound dead-end key inside an active chord: cancel cleanly without leaking into buffer!
      resetChordState(/*emitCancelNotice=*/true);
      event->accept();
      return true;
    }
    return false;
  }

  if (eval.disposition == core::input::KeyChordDisposition::MatchedLeaf) {
    resetChordState(false);
    executeLeaf(eval.leaf, editor);
    event->accept();
    return true;
  }

  // PendingPrefix
  const bool wasPopupVisible = m_popup && m_popup->isVisible();
  m_pendingSequence = std::move(candidate);
  m_pendingAllowLeader = allowLeader;
  m_pendingAllowEmacs = allowEmacs;
  m_lastPendingEval = eval;

  if (wasPopupVisible) {
    m_popupTimer->stop();
    m_popup->showChordMenu(eval.breadcrumb, eval.children,
                           editor ? editor->currentFile() : QString());
    emit whatKeyShown(eval.breadcrumb);
  } else {
    m_popupTimer->start(m_delayMs);
  }
  event->accept();
  return true;
}

bool KeyChordDispatcher::isBuiltinCommandHandled(const QString& commandId) {
  static const QSet<QString> kHandled = {
      QStringLiteral("debug.toggle_breakpoint"),
      QStringLiteral("debug.run_restart"),
      QStringLiteral("mpi.rank_selector"),
      QStringLiteral("mpi.collective_queue"),
      QStringLiteral("mpi.topology_view"),
      QStringLiteral("mpi.openmp_stragglers"),
      QStringLiteral("code.code_actions"),
      QStringLiteral("code.refactor"),
      QStringLiteral("code.format_document"),
      QStringLiteral("code.format_selection"),
      QStringLiteral("code.comment_selection"),
      QStringLiteral("code.switch_header_source"),
      QStringLiteral("code.goto_definition"),
      QStringLiteral("snippets.insert_picker"),
      QStringLiteral("editor.snippet.expand"),
      QStringLiteral("window.split_vertical"),
      QStringLiteral("window.split_horizontal"),
      QStringLiteral("window.close_pane"),
      QStringLiteral("window.only_current"),
      QStringLiteral("emacs.save_buffer"),
      QStringLiteral("emacs.find_file"),
      QStringLiteral("emacs.switch_buffer"),
      QStringLiteral("emacs.kill_buffer"),
      QStringLiteral("emacs.mark_whole_buffer"),
  };
  return kHandled.contains(commandId.trimmed());
}

bool KeyChordDispatcher::hasHandlerForCommand(const QString& commandId) const {
  const QString cmd = commandId.trimmed();
  if (cmd.isEmpty()) return false;
  if (isBuiltinCommandHandled(cmd)) return true;
  if (m_mainWindow && m_mainWindow->findChild<QAction*>(cmd) != nullptr) return true;
  if (m_pluginBridge && m_pluginBridge->commandRegistry() &&
      m_pluginBridge->commandRegistry()->hasCommand(cmd)) {
    return true;
  }
  return false;
}

void KeyChordDispatcher::executeLeaf(const core::input::KeyChordLeaf& leaf,
                                     SourceCodeView* editor) {
  if (leaf.isSnippet && !leaf.snippetPrefix.isEmpty()) {
    if (editor && editor->expandSnippetByPrefix(leaf.snippetPrefix)) {
      emit snippetExpanded(leaf.snippetPrefix);
    }
    return;
  }

  const QString& cmd = leaf.commandId;
  if (cmd == QLatin1String("debug.toggle_breakpoint")) {
    if (editor) editor->toggleBreakpoint(editor->currentLineNumber());
  } else if (cmd == QLatin1String("debug.run_restart")) {
    if (m_mainWindow) m_mainWindow->runOrRestartDebugWorkflow();
  } else if (cmd == QLatin1String("mpi.rank_selector")) {
    if (m_mainWindow) m_mainWindow->openMpiRankSelector();
  } else if (cmd == QLatin1String("mpi.collective_queue")) {
    if (m_mainWindow) m_mainWindow->openMpiCollectiveQueueView();
  } else if (cmd == QLatin1String("mpi.topology_view")) {
    if (m_mainWindow) m_mainWindow->openMpiTopologyView();
  } else if (cmd == QLatin1String("mpi.openmp_stragglers")) {
    if (m_mainWindow) m_mainWindow->openOpenMpStragglersView();
  } else if (cmd == QLatin1String("code.code_actions") || cmd == QLatin1String("code.refactor")) {
    if (editor) (void)editor->triggerCodeActionsAtCursor();
  } else if (cmd == QLatin1String("code.format_document")) {
    if (editor) editor->formatDocument();
  } else if (cmd == QLatin1String("code.format_selection")) {
    if (editor) editor->formatSelection();
  } else if (cmd == QLatin1String("code.comment_selection")) {
    if (editor) editor->toggleLineComment();
  } else if (cmd == QLatin1String("code.switch_header_source")) {
    if (m_mainWindow && m_mainWindow->editorTabManager()) {
      (void)m_mainWindow->editorTabManager()->switchHeaderSource();
    }
  } else if (cmd == QLatin1String("code.goto_definition")) {
    if (m_mainWindow) (void)m_mainWindow->goToDefinitionAtCursor();
  } else if (cmd == QLatin1String("snippets.insert_picker")) {
    if (editor) editor->openSnippetCompletionPicker();
  } else if (cmd == QLatin1String("window.split_vertical")) {
    if (m_mainWindow && m_mainWindow->editorTabManager()) {
      m_mainWindow->editorTabManager()->splitEditor(Qt::Horizontal);
    }
  } else if (cmd == QLatin1String("window.split_horizontal")) {
    if (m_mainWindow && m_mainWindow->editorTabManager()) {
      m_mainWindow->editorTabManager()->splitEditor(Qt::Vertical);
    }
  } else if (cmd == QLatin1String("window.close_pane") ||
             cmd == QLatin1String("window.only_current")) {
    if (m_mainWindow && m_mainWindow->editorTabManager()) {
      m_mainWindow->editorTabManager()->closeSplitEditor();
    }
  } else if (cmd == QLatin1String("emacs.save_buffer")) {
    if (editor) (void)editor->saveToFile();
  } else if (cmd == QLatin1String("emacs.find_file")) {
    if (m_mainWindow) m_mainWindow->openFile();
  } else if (cmd == QLatin1String("emacs.switch_buffer")) {
    if (m_mainWindow) m_mainWindow->openSearchEverywhere();
  } else if (cmd == QLatin1String("emacs.kill_buffer")) {
    if (m_mainWindow && m_mainWindow->editorTabManager()) {
      auto* mgr = m_mainWindow->editorTabManager();
      QTabWidget* tw = mgr->primaryTabWidget();
      if (mgr->isSplitActive() && mgr->secondaryTabWidget() && editor &&
          mgr->secondaryTabWidget()->indexOf(editor) >= 0) {
        tw = mgr->secondaryTabWidget();
      }
      if (tw && tw->currentIndex() >= 0) {
        (void)mgr->closeTabInPane(tw, tw->currentIndex());
      }
    }
  } else if (cmd == QLatin1String("emacs.mark_whole_buffer")) {
    if (editor) {
      editor->bufferEngine().select_all();
      if (editor->editorViewport() && editor->editorViewport()->viewport()) {
        editor->editorViewport()->viewport()->update();
      }
    }
  } else if (m_mainWindow && m_mainWindow->findChild<QAction*>(cmd) != nullptr) {
    m_mainWindow->findChild<QAction*>(cmd)->trigger();
  } else if (m_pluginBridge && m_pluginBridge->commandRegistry()) {
    (void)m_pluginBridge->commandRegistry()->invokeCommand(cmd, leaf.args);
  }

  emit commandExecuted(cmd, leaf.args);
}

}  // namespace gridlock::ui
