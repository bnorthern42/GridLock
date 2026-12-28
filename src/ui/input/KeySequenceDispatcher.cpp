/**
 * @file KeySequenceDispatcher.cpp
 * @brief Unified arbitrary-depth key-sequence dispatcher powered by `KeyBindingManager`
 *        and `WhichKeyPopup`, with modifier-only leader release tracking and Emacs exemptions.
 */

#include "KeySequenceDispatcher.hpp"

#include "../../core/config/InitLuaLoader.hpp"
#include "../../core/editor/SnippetRegistry.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ShortcutManager.hpp"
#include "../../core/plugins/PluginHostBridge.hpp"
#include "../EditorTabManager.hpp"
#include "../dialogs/preferences/KeyCaptureDialog.hpp"
#include "../dialogs/preferences/KeybindingsSettingsPage.hpp"
#include "../docks/TerminalDockWidget.hpp"
#include "../editor/EmacsInputHandler.hpp"
#include "../mainwindow/MainWindow.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/editor/SourceCodeView.hpp"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QSet>
#include <QSpinBox>
#include <QStatusBar>
#include <QTextEdit>

#include <algorithm>

namespace gridlock::ui {
namespace {

using namespace core::keybindings;

bool isTargetInsideEditor(const QWidget* targetWidget, const SourceCodeView* editor) {
  return editor != nullptr && targetWidget != nullptr &&
         (targetWidget == editor || editor->isAncestorOf(targetWidget));
}

bool isModifierQtKey(int qtKey) noexcept {
  return qtKey == Qt::Key_Control || qtKey == Qt::Key_Shift || qtKey == Qt::Key_Alt ||
         qtKey == Qt::Key_AltGr || qtKey == Qt::Key_Meta || qtKey == Qt::Key_Super_L ||
         qtKey == Qt::Key_Super_R;
}

Qt::KeyboardModifiers modifierFlagForQtKey(int qtKey) noexcept {
  switch (qtKey) {
    case Qt::Key_Control: return Qt::ControlModifier;
    case Qt::Key_Shift: return Qt::ShiftModifier;
    case Qt::Key_Alt:
    case Qt::Key_AltGr: return Qt::AltModifier;
    case Qt::Key_Meta:
    case Qt::Key_Super_L:
    case Qt::Key_Super_R: return Qt::MetaModifier;
    default: return Qt::NoModifier;
  }
}

bool isFunctionQtKey(int qtKey) noexcept {
  return qtKey >= Qt::Key_F1 && qtKey <= Qt::Key_F24;
}

bool subtreeHasExplicitEmacsBinding(const KeyBindingNode* node) noexcept {
  if (!node || !node->enabled) return false;
  if (node->isExecutable() &&
      KeyBindingTrie::normalizeContext(node->context).compare(QStringLiteral("Editor Emacs"), Qt::CaseInsensitive) == 0) {
    return true;
  }
  for (const auto& ch : node->children) {
    if (subtreeHasExplicitEmacsBinding(ch.get())) return true;
  }
  return false;
}

bool hasExplicitEmacsBindingAtRoot(const KeyBindingTrie& trie,
                                   const KeyStroke& stroke,
                                   bool caseSensitive) noexcept {
  const KeyBindingNode* root = trie.root();
  if (!root || !stroke.isValid()) return false;
  for (const auto& ch : root->children) {
    if (!ch || !ch->enabled || !ch->stroke.matches(stroke, caseSensitive)) continue;
    if (subtreeHasExplicitEmacsBinding(ch.get())) return true;
  }
  return false;
}

bool isAllowedByPrimaryLeaderPolicy(const KeyBindingTrie& trie,
                                    const KeyStroke& firstStroke,
                                    const WhichKeyPreferences& prefs) noexcept {
  if (prefs.allowMultipleLeaders) return true;
  const KeyBindingNode* root = trie.root();
  if (!root) return false;
  for (const auto& ch : root->children) {
    if (!ch || !ch->enabled) continue;
    return ch->stroke.matches(firstStroke, prefs.caseSensitiveKeybindings);
  }
  return false;
}

}  // namespace

KeySequenceDispatcher::KeySequenceDispatcher(MainWindow* mainWindow,
                                             QObject* parent,
                                             KeyBindingManager* managerOverride)
    : QObject(parent ? parent : static_cast<QObject*>(mainWindow)),
      m_mainWindow(mainWindow),
      m_popupTimer(new QTimer(this)),
      m_timeoutTimer(new QTimer(this)),
      m_popup(new WhichKeyPopup(mainWindow)) {
  if (managerOverride) {
    m_manager = managerOverride;
  } else if (mainWindow) {
    m_manager = &KeyBindingManager::instance();
  } else {
    m_ownedManager = std::make_unique<KeyBindingManager>(this);
    m_manager = m_ownedManager.get();
  }

  m_popupTimer->setSingleShot(true);
  connect(m_popupTimer, &QTimer::timeout, this, [this]() {
    if (m_pendingSequence.empty() || m_lastResolve.immediateChildren.empty()) return;
    if (!m_manager || !m_manager->preferences().enableWhichKey) return;
    SourceCodeView* ed = resolveActiveEditor(QApplication::focusWidget());
    showOrUpdatePopup(ed);
  });

  m_timeoutTimer->setSingleShot(true);
  connect(m_timeoutTimer, &QTimer::timeout, this, [this]() {
    if (m_pendingSequence.empty() || !m_manager) return;
    const auto& prefs = m_manager->preferences();
    if (m_lastResolve.kind == KeySequenceMatchKind::Ambiguous &&
        prefs.ambiguousPrefixPolicy == AmbiguousPrefixPolicy::ExecuteOnTimeout &&
        m_lastResolve.node != nullptr) {
      const auto snapshot = m_lastResolve.node->deepClone(nullptr);
      SourceCodeView* ed = resolveActiveEditor(QApplication::focusWidget());
      resetChordState(false);
      executeNode(*snapshot, ed);
      return;
    }
    resetChordState(/*emitCancelNotice=*/true);
  });

  connect(m_manager, &KeyBindingManager::trieChanged, this, [this]() {
    resetChordState(false);
    syncCompatTrie();
  });
  connect(m_manager, &KeyBindingManager::preferencesChanged, this, [this]() {
    onPreferencesChanged();
  });

  connect(&core::editor::SnippetRegistry::instance(),
          &core::editor::SnippetRegistry::snippetsChanged, this,
          [this]() {
            if (!m_ownedManager && m_mainWindow) reloadBindings();
          });

  if (managerOverride == nullptr) {
    reloadBindings();
  } else {
    syncCompatTrie();
  }

  if (qApp) qApp->installEventFilter(this);
}

KeySequenceDispatcher::~KeySequenceDispatcher() {
  if (qApp) qApp->removeEventFilter(this);
  if (m_popup) {
    m_popup->dismiss();
    delete m_popup;
    m_popup = nullptr;
  }
}

void KeySequenceDispatcher::setStandaloneEditor(SourceCodeView* editor) {
  m_standaloneEditor = editor;
}

void KeySequenceDispatcher::setStandaloneHost(QWidget* hostWidget) {
  m_standaloneHost = hostWidget;
}

void KeySequenceDispatcher::setPluginBridge(core::plugins::PluginHostBridge* bridge) {
  m_pluginBridge = bridge;
  if (m_pluginBridge) {
    if (m_manager && m_pluginBridge->commandRegistry()) {
      m_manager->setPluginCommandRegistry(m_pluginBridge->commandRegistry());
    }
    if (m_pluginBridge->keymapEngine()) {
      connect(m_pluginBridge->keymapEngine(), &core::plugins::KeymapTrieEngine::keymapsChanged,
              this, &KeySequenceDispatcher::reloadBindings, Qt::UniqueConnection);
    }
  }
  reloadBindings();
}

void KeySequenceDispatcher::setPaused(bool paused) {
  m_explicitlyPaused = paused;
  if (paused) {
    m_modCandidate = Qt::NoModifier;
    m_modCandidateTainted = false;
    resetChordState(false);
  }
}

bool KeySequenceDispatcher::isPaused() const noexcept {
  return m_explicitlyPaused || core::ShortcutManager::instance().isCaptureSuspended();
}

int KeySequenceDispatcher::whatKeyDelayMs() const noexcept {
  if (m_hasCustomDelayOverride) return m_delayOverrideMs;
  if (m_manager) return m_manager->preferences().popupDelayMs;
  return core::ConfigManager::instance().whatKeyDelayMs();
}

void KeySequenceDispatcher::setWhatKeyDelayMs(int delayMs) {
  m_hasCustomDelayOverride = true;
  m_delayOverrideMs = std::clamp(delayMs, 0, 10000);
}

void KeySequenceDispatcher::onPreferencesChanged() {
  if (!m_manager) return;
  const auto& prefs = m_manager->preferences();
  if (!prefs.enableWhichKey && m_popup) {
    m_popup->dismiss();
  }
  if (hasPendingPrefix()) {
    if (prefs.allowInfiniteTimeout) {
      m_timeoutTimer->stop();
    } else if (m_timeoutTimer->isActive()) {
      m_timeoutTimer->start(prefs.sequenceTimeoutMs);
    }
  }
}

void KeySequenceDispatcher::syncCompatTrie() {
  if (!m_manager) return;
  m_compatTrie.bindingTrie() = m_manager->trie().clone();
}

void KeySequenceDispatcher::reloadBindings() {
  if (!m_manager) return;
  const QString leader = core::ConfigManager::instance().leaderKeyNotation();
  m_compatTrie.setLeaderNotation(leader);
  const QString wsRoot =
      m_mainWindow ? m_mainWindow->activeWorkspaceDirectory()
                   : core::ConfigManager::instance().workspacePath().trimmed();

  core::input::KeyChordTrie rebuilt;
  rebuilt.populateDefaults(leader, wsRoot);
  if (m_pluginBridge && m_pluginBridge->keymapEngine()) {
    rebuilt.importPluginChords(m_pluginBridge->keymapEngine()->exportedPluginChords());
  }
  for (const auto& km : core::config::InitLuaLoader::instance().lastReport().keymapRequests) {
    const bool leaderScoped = (km.mode == QLatin1String("leader") ||
                               km.mode == QLatin1String("normal") ||
                               km.mode == QLatin1String("vim"));
    const bool emacsScoped = (km.mode == QLatin1String("emacs"));
    if (leaderScoped || emacsScoped || km.chord.contains(QLatin1Char(' '))) {
      rebuilt.bindCommand(km.chord, km.commandId, km.commandId, QStringLiteral("init.lua"),
                          QString(), leaderScoped, emacsScoped);
    }
  }
  m_manager->setTrie(std::move(rebuilt.bindingTrie()), false);
}

void KeySequenceDispatcher::resetChordState(bool emitCancelNotice) {
  const bool cs = m_manager ? m_manager->preferences().caseSensitiveKeybindings : true;
  const QString prevSeq = formatKeySequenceDisplay(m_pendingSequence, cs);
  m_popupTimer->stop();
  m_timeoutTimer->stop();
  m_pendingSequence.clear();
  m_pendingContext.clear();
  m_lastResolve = {};
  if (m_popup) m_popup->dismiss();
  if (emitCancelNotice && !prevSeq.isEmpty()) {
    const QString msg = tr("Chord cancelled (%1)").arg(prevSeq);
    if (m_mainWindow && m_mainWindow->statusBar()) {
      m_mainWindow->statusBar()->showMessage(msg, 2000);
    }
    emit chordCancelled(msg);
  }
}

SourceCodeView* KeySequenceDispatcher::resolveActiveEditor(QWidget* targetWidget) const {
  for (QWidget* w = targetWidget; w != nullptr; w = w->parentWidget()) {
    if (auto* sv = qobject_cast<SourceCodeView*>(w)) return sv;
  }
  if (!m_standaloneEditor.isNull()) return m_standaloneEditor.data();
  if (m_mainWindow && m_mainWindow->editorTabManager()) {
    return m_mainWindow->editorTabManager()->currentSourceCodeView();
  }
  return nullptr;
}

QString KeySequenceDispatcher::resolveActiveContext(QWidget* targetWidget,
                                                    const SourceCodeView* editor) const {
  if (editor && isTargetInsideEditor(targetWidget, editor)) {
    if (editor->isEmacsModeEnabled()) return QStringLiteral("Editor Emacs");
    if (auto* ctrl = editor->editorController(); ctrl && ctrl->is_vim_mode_enabled()) {
      const auto mode = ctrl->vim_mode();
      if (mode == core::editor::VimMode::Normal || mode == core::editor::VimMode::Visual ||
          mode == core::editor::VimMode::VisualLine || mode == core::editor::VimMode::VisualBlock) {
        return QStringLiteral("Editor Normal");
      }
    }
    if (editor->isOrgBuffer()) return QStringLiteral("Editor Org");
    return QStringLiteral("Editor");
  }
  for (const QWidget* w = targetWidget; w != nullptr; w = w->parentWidget()) {
    if (qobject_cast<const TerminalDockWidget*>(w) != nullptr) return QStringLiteral("Terminal");
    if (qobject_cast<const DisassemblyView*>(w) != nullptr) return QStringLiteral("Disassembly");
  }
  return QStringLiteral("Global");
}

bool KeySequenceDispatcher::isTargetInHostScope(QWidget* widget) const {
  if (!widget) return false;
  if (m_mainWindow) return widget->window() == m_mainWindow.data();
  if (m_standaloneHost) {
    return widget == m_standaloneHost.data() || m_standaloneHost->isAncestorOf(widget) ||
           widget->window() == m_standaloneHost->window();
  }
  if (m_standaloneEditor) {
    return widget == m_standaloneEditor.data() || m_standaloneEditor->isAncestorOf(widget);
  }
  return false;
}

bool KeySequenceDispatcher::isCaptureWidget(const QWidget* targetWidget) {
  for (const QWidget* w = targetWidget; w != nullptr; w = w->parentWidget()) {
    if (w->property("gridlock_key_capture").toBool()) return true;
    if (qobject_cast<const KeySequenceRecorderWidget*>(w) != nullptr) return true;
    if (qobject_cast<const KeyCaptureDialog*>(w) != nullptr) return true;
  }
  return false;
}

bool KeySequenceDispatcher::isExcludedTextInputWidget(const QWidget* targetWidget) {
  for (const QWidget* w = targetWidget; w != nullptr; w = w->parentWidget()) {
    if (qobject_cast<const QLineEdit*>(w) != nullptr) return true;
    if (qobject_cast<const QPlainTextEdit*>(w) != nullptr) return true;
    if (qobject_cast<const QTextEdit*>(w) != nullptr) return true;
    if (qobject_cast<const QComboBox*>(w) != nullptr) return true;
    if (qobject_cast<const QSpinBox*>(w) != nullptr) return true;
    if (qobject_cast<const QDoubleSpinBox*>(w) != nullptr) return true;
  }
  return false;
}

bool KeySequenceDispatcher::isUnmodifiedTypingBlocked(const KeyStroke& stroke,
                                                      const QWidget* targetWidget,
                                                      const SourceCodeView* editor,
                                                      const QString& activeContext) const {
  if (stroke.isModifierOnly) return false;
  const bool hasControlMod =
      (stroke.modifiers & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) != Qt::NoModifier;
  if (hasControlMod || isFunctionQtKey(stroke.key) || stroke.key == Qt::Key_Escape) {
    return false;
  }
  // Plain / Shift-only printable or Space stroke at root: never hijack editable text fields or editor Insert mode!
  if (isExcludedTextInputWidget(targetWidget)) return true;
  if (editor && isTargetInsideEditor(targetWidget, editor)) {
    return activeContext.compare(QStringLiteral("Editor Normal"), Qt::CaseInsensitive) != 0;
  }
  return false;
}

bool KeySequenceDispatcher::shouldDeferToEmacsHandler(const QWidget* targetWidget,
                                                      const SourceCodeView* editor,
                                                      const QKeyEvent* event,
                                                      const KeyStroke& stroke,
                                                      const KeyBindingTrie& trie,
                                                      bool caseSensitive) {
  if (!event || !editor || !isTargetInsideEditor(targetWidget, editor) || !editor->isEmacsModeEnabled()) {
    return false;
  }
  if (!editor::EmacsInputHandler::is_emacs_binding_key(event, /*include_cx_prefix=*/false)) {
    return false;
  }
  // If the user explicitly created an `Editor Emacs`-scoped binding for this stroke, honor their override.
  if (hasExplicitEmacsBindingAtRoot(trie, stroke, caseSensitive)) {
    return false;
  }
  return true;
}

bool KeySequenceDispatcher::eventFilter(QObject* watched, QEvent* event) {
  if (!event) return QObject::eventFilter(watched, event);

  if (event->type() == QEvent::ApplicationDeactivate || event->type() == QEvent::WindowDeactivate) {
    m_modCandidate = Qt::NoModifier;
    m_modCandidateTainted = false;
    if (hasPendingPrefix() && m_manager && m_manager->preferences().cancelOnFocusLoss) {
      if (event->type() == QEvent::ApplicationDeactivate ||
          (watched && watched->isWidgetType() && isTargetInHostScope(static_cast<QWidget*>(watched)))) {
        resetChordState(false);
      }
    }
    return QObject::eventFilter(watched, event);
  }

  if (event->type() == QEvent::MouseButtonPress) {
    m_modCandidate = Qt::NoModifier;
    m_modCandidateTainted = true;
    return QObject::eventFilter(watched, event);
  }

  if (!watched || !watched->isWidgetType()) return QObject::eventFilter(watched, event);
  auto* widget = static_cast<QWidget*>(watched);
  if (!isTargetInHostScope(widget)) return false;

  if (event->type() == QEvent::ShortcutOverride) {
    auto* ke = static_cast<QKeyEvent*>(event);
    if (isPaused() || isCaptureWidget(widget)) return false;
    if (hasPendingPrefix()) {
      event->accept();
      return true;
    }
    if (!m_manager) return false;
    const KeyStroke ks = KeyStroke::fromQtKeyEvent(ke, false);
    if (!ks.isValid()) return false;
    SourceCodeView* ed = resolveActiveEditor(widget);
    const QString ctx = resolveActiveContext(widget, ed);
    const auto& prefs = m_manager->preferences();
    if (isUnmodifiedTypingBlocked(ks, widget, ed, ctx)) return false;
    if (shouldDeferToEmacsHandler(widget, ed, ke, ks, m_manager->trie(), prefs.caseSensitiveKeybindings)) {
      return false;
    }
    if (!isAllowedByPrimaryLeaderPolicy(m_manager->trie(), ks, prefs)) return false;
    const auto probe = m_manager->trie().resolve(
        {ks}, ctx, prefs.caseSensitiveKeybindings, prefs.sortAlphabetically);
    if (probe.kind != KeySequenceMatchKind::None) {
      event->accept();
      return true;
    }
    return false;
  }

  if (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease) {
    auto* ke = static_cast<QKeyEvent*>(event);
    if (processKeyEvent(ke, widget)) return true;
  }
  return QObject::eventFilter(watched, event);
}

bool KeySequenceDispatcher::processKeyEvent(QKeyEvent* event, QWidget* targetWidget) {
  if (!event || !m_manager) return false;
  if (isPaused() || isCaptureWidget(targetWidget)) {
    m_modCandidate = Qt::NoModifier;
    m_modCandidateTainted = false;
    if (hasPendingPrefix()) resetChordState(false);
    return false;
  }

  const auto& prefs = m_manager->preferences();
  const int qtKey = event->key();

  // Handle modifier-only leader arming on press and clean activation on full release.
  if (event->type() == QEvent::KeyPress && isModifierQtKey(qtKey)) {
    if (!event->isAutoRepeat() && !m_modCandidateTainted) {
      m_modCandidate |= KeyStroke::normalizeModifiers(event->modifiers() | modifierFlagForQtKey(qtKey));
    }
    return false;
  }
  if (event->type() == QEvent::KeyRelease) {
    if (!isModifierQtKey(qtKey) || event->isAutoRepeat()) return false;
    const Qt::KeyboardModifiers remaining =
        KeyStroke::normalizeModifiers(event->modifiers() & ~modifierFlagForQtKey(qtKey));
    if (remaining != Qt::NoModifier) return false;

    const Qt::KeyboardModifiers cand = m_modCandidate;
    const bool tainted = m_modCandidateTainted;
    m_modCandidate = Qt::NoModifier;
    m_modCandidateTainted = false;
    if (tainted || cand == Qt::NoModifier || !prefs.allowModifierOnlyLeaders) return false;

    const KeyStroke modStroke{static_cast<int>(Qt::Key_unknown), cand, true};
    SourceCodeView* editor = resolveActiveEditor(targetWidget);
    const QString ctx = hasPendingPrefix() ? m_pendingContext : resolveActiveContext(targetWidget, editor);
    if (advanceSequence(modStroke, targetWidget, editor, ctx)) {
      event->accept();
      return true;
    }
    return false;
  }

  // Non-modifier KeyPress taints any armed modifier-only leader candidate immediately!
  m_modCandidate = Qt::NoModifier;
  m_modCandidateTainted = (KeyStroke::normalizeModifiers(event->modifiers()) != Qt::NoModifier);

  if (hasPendingPrefix()) {
    const bool isCtrlG = event->modifiers().testFlag(Qt::ControlModifier) &&
                         !event->modifiers().testFlag(Qt::AltModifier) &&
                         qtKey == Qt::Key_G;
    if (qtKey == Qt::Key_Escape || isCtrlG) {
      resetChordState(/*emitCancelNotice=*/true);
      event->accept();
      return true;
    }
    const bool bareMods =
        (KeyStroke::normalizeModifiers(event->modifiers()) &
         (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) == Qt::NoModifier;
    if (qtKey == Qt::Key_Backspace && bareMods) {
      m_pendingSequence.pop_back();
      if (m_pendingSequence.empty()) {
        resetChordState(false);
        event->accept();
        return true;
      }
      const auto rev = m_manager->trie().resolve(
          m_pendingSequence, m_pendingContext, prefs.caseSensitiveKeybindings, prefs.sortAlphabetically);
      if (rev.kind == KeySequenceMatchKind::None) {
        resetChordState(false);
      } else {
        m_lastResolve = rev;
        SourceCodeView* editor = resolveActiveEditor(targetWidget);
        if (m_popup && m_popup->isVisible()) {
          showOrUpdatePopup(editor);
        }
        armSequenceTimeout();
      }
      event->accept();
      return true;
    }
    if ((qtKey == Qt::Key_Return || qtKey == Qt::Key_Enter) && bareMods &&
        m_lastResolve.kind == KeySequenceMatchKind::Ambiguous &&
        prefs.ambiguousPrefixPolicy == AmbiguousPrefixPolicy::ExecuteOnEnter &&
        m_lastResolve.node != nullptr) {
      const auto snapshot = m_lastResolve.node->deepClone(nullptr);
      SourceCodeView* editor = resolveActiveEditor(targetWidget);
      resetChordState(false);
      executeNode(*snapshot, editor);
      event->accept();
      return true;
    }
  }

  const KeyStroke ks = KeyStroke::fromQtKeyEvent(event, false);
  if (!ks.isValid()) return false;

  SourceCodeView* editor = resolveActiveEditor(targetWidget);
  const QString activeCtx = hasPendingPrefix() ? m_pendingContext : resolveActiveContext(targetWidget, editor);

  if (!hasPendingPrefix()) {
    if (isUnmodifiedTypingBlocked(ks, targetWidget, editor, activeCtx)) return false;
    if (shouldDeferToEmacsHandler(targetWidget, editor, event, ks, m_manager->trie(),
                                  prefs.caseSensitiveKeybindings)) {
      return false;
    }
    // Keep non-editor QLineEdit/etc. safe from accidental modifier-less chords; also block Ctrl+K/etc.
    // inside text inputs when starting a global chord if it's a standard QLineEdit text edit.
    if (isExcludedTextInputWidget(targetWidget) &&
        !ks.isModifierOnly && !isFunctionQtKey(ks.key) &&
        !ks.modifiers.testFlag(Qt::AltModifier) && !ks.modifiers.testFlag(Qt::MetaModifier)) {
      return false;
    }
  }

  if (advanceSequence(ks, targetWidget, editor, activeCtx)) {
    event->accept();
    return true;
  }
  return false;
}

bool KeySequenceDispatcher::advanceSequence(const KeyStroke& stroke,
                                            QWidget* targetWidget,
                                            SourceCodeView* editor,
                                            const QString& activeContext) {
  Q_UNUSED(targetWidget);
  if (!m_manager || !stroke.isValid()) return false;
  const auto& prefs = m_manager->preferences();

  if (!hasPendingPrefix() && !isAllowedByPrimaryLeaderPolicy(m_manager->trie(), stroke, prefs)) {
    return false;
  }

  KeySequence candidate = m_pendingSequence;
  candidate.push_back(stroke);

  const auto eval = m_manager->trie().resolve(
      candidate, activeContext, prefs.caseSensitiveKeybindings, prefs.sortAlphabetically);

  if (eval.kind == KeySequenceMatchKind::None) {
    if (hasPendingPrefix()) {
      if (prefs.invalidKeyPolicy == InvalidKeyPolicy::Ignore) {
        armSequenceTimeout();
        return true;
      }
      resetChordState(/*emitCancelNotice=*/true);
      return true;
    }
    return false;
  }

  if (eval.kind == KeySequenceMatchKind::Action && eval.node != nullptr) {
    const auto snapshot = eval.node->deepClone(nullptr);
    resetChordState(false);  // Fast typist: cancels m_popupTimer before it ever fires!
    executeNode(*snapshot, editor);
    return true;
  }

  // Prefix or Ambiguous
  const bool wasVisible = m_popup && m_popup->isVisible();
  m_pendingSequence = std::move(candidate);
  m_pendingContext = activeContext;
  m_lastResolve = eval;

  if (!prefs.enableWhichKey) {
    m_popupTimer->stop();
    if (m_popup) m_popup->dismiss();
  } else if (wasVisible) {
    m_popupTimer->stop();
    showOrUpdatePopup(editor);
  } else {
    const int delay = whatKeyDelayMs();
    if (delay <= 0) {
      showOrUpdatePopup(editor);
    } else {
      m_popupTimer->start(delay);
    }
  }
  armSequenceTimeout();
  return true;
}

void KeySequenceDispatcher::showOrUpdatePopup(SourceCodeView* editor) {
  if (!m_popup || !m_manager || m_pendingSequence.empty()) return;
  const auto& prefs = m_manager->preferences();
  if (!prefs.enableWhichKey) {
    m_popup->dismiss();
    return;
  }
  m_popup->showSequenceMenu(m_pendingSequence, m_lastResolve.breadcrumbs,
                            m_lastResolve.immediateChildren, prefs,
                            editor ? editor->currentFile() : QString());
  emit whatKeyShown(m_popup->breadcrumb());
  emit whichKeyShown(m_popup->currentSequenceText(), m_popup->breadcrumb());
}

void KeySequenceDispatcher::armSequenceTimeout() {
  if (!m_manager) return;
  const auto& prefs = m_manager->preferences();
  if (prefs.allowInfiniteTimeout) {
    m_timeoutTimer->stop();
  } else {
    m_timeoutTimer->start((std::max)(100, prefs.sequenceTimeoutMs));
  }
}

bool KeySequenceDispatcher::isBuiltinCommandHandled(const QString& commandId) {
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
      QStringLiteral("org.cycle_todo"),
      QStringLiteral("org.cycle_todo_backward"),
      QStringLiteral("org.toggle_checkbox"),
      QStringLiteral("org.align_table"),
      QStringLiteral("org.open_link"),
      QStringLiteral("org.next_heading"),
      QStringLiteral("org.prev_heading"),
      QStringLiteral("org.toggle_fold"),
  };
  return kHandled.contains(commandId.trimmed());
}

bool KeySequenceDispatcher::hasHandlerForCommand(const QString& commandId) const {
  const QString cmd = commandId.trimmed();
  if (cmd.isEmpty()) return false;
  if (isBuiltinCommandHandled(cmd)) return true;
  if (m_mainWindow && m_mainWindow->findChild<QAction*>(cmd) != nullptr) return true;
  if (core::ShortcutManager::instance().hasAction(cmd)) return true;
  if (m_pluginBridge && m_pluginBridge->commandRegistry() &&
      m_pluginBridge->commandRegistry()->hasCommand(cmd)) {
    return true;
  }
  return false;
}

void KeySequenceDispatcher::executeNode(const KeyBindingNode& node, SourceCodeView* editor) {
  if (node.isSnippet && !node.snippetPrefix.isEmpty()) {
    if (editor && editor->expandSnippetByPrefix(node.snippetPrefix)) {
      emit snippetExpanded(node.snippetPrefix);
    }
    return;
  }

  const QString& cmd = node.actionId;
  if (m_actionExecutor && m_actionExecutor(cmd, node.actionArgs)) {
    emit commandExecuted(cmd, node.actionArgs);
    return;
  }

  if (cmd == QLatin1String("debug.toggle_breakpoint") || cmd == QLatin1String("debug.breakpoint.toggle")) {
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
  } else if (cmd == QLatin1String("org.cycle_todo")) {
    if (editor && editor->isOrgBuffer()) (void)editor->orgCycleTodo(true);
  } else if (cmd == QLatin1String("org.cycle_todo_backward")) {
    if (editor && editor->isOrgBuffer()) (void)editor->orgCycleTodo(false);
  } else if (cmd == QLatin1String("org.toggle_checkbox")) {
    if (editor && editor->isOrgBuffer()) (void)editor->orgToggleCheckbox();
  } else if (cmd == QLatin1String("org.align_table")) {
    if (editor && editor->isOrgBuffer()) (void)editor->orgAlignTable();
  } else if (cmd == QLatin1String("org.open_link")) {
    if (editor && editor->isOrgBuffer()) (void)editor->orgOpenLinkAtCursor();
  } else if (cmd == QLatin1String("org.next_heading")) {
    if (editor && editor->isOrgBuffer()) (void)editor->orgJumpHeading(true);
  } else if (cmd == QLatin1String("org.prev_heading")) {
    if (editor && editor->isOrgBuffer()) (void)editor->orgJumpHeading(false);
  } else if (cmd == QLatin1String("org.toggle_fold")) {
    if (editor && editor->isOrgBuffer()) (void)editor->orgToggleFoldAtCursor();
  } else if (m_mainWindow && m_mainWindow->findChild<QAction*>(cmd) != nullptr) {
    m_mainWindow->findChild<QAction*>(cmd)->trigger();
  } else if (m_pluginBridge && m_pluginBridge->commandRegistry()) {
    (void)m_pluginBridge->commandRegistry()->invokeCommand(cmd, node.actionArgs);
  }

  emit commandExecuted(cmd, node.actionArgs);
}

}  // namespace gridlock::ui
