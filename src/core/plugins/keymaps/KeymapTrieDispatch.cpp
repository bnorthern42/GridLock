/**
 * @file KeymapTrieDispatch.cpp
 * @brief Prefix-trie state-machine dispatch, mode transitions, and C99 `gridlock_keymap_api_t` callbacks.
 */

#include "KeymapTrieEngine.hpp"

#include "../../managers/ConfigManager.hpp"
#include "../PluginHostBridge.hpp"
#include "../autocmds/AutocmdDispatcher.hpp"

#include <QCoreApplication>
#include <QMetaObject>
#include <QPointer>
#include <QThread>

namespace gridlock::core::plugins {

int32_t KeymapTrieEngine::editorMode() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_editorMode;
}

void KeymapTrieEngine::setEditorMode(int32_t mode, uint64_t activeBufId, const QString& activeUri) {
  if (mode < 0 || mode >= GRIDLOCK_KEYMAP_MODE_COUNT) return;
  if (QCoreApplication::instance() != nullptr && QThread::currentThread() != thread()) {
    QPointer<KeymapTrieEngine> self(this);
    QMetaObject::invokeMethod(
        this,
        [self, mode, activeBufId, activeUri]() {
          if (self) self->setEditorMode(mode, activeBufId, activeUri);
        },
        Qt::QueuedConnection);
    return;
  }
  int32_t prevMode = mode;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    prevMode = m_editorMode;
    m_editorMode = mode;
    m_pendingPrefix.clear();
  }
  if (prevMode != mode) {
    emit editorModeChanged(mode);
    if (m_autocmd != nullptr) {
      m_autocmd->dispatchModeChanged(activeBufId, activeUri, prevMode, mode);
    }
  }
}

void KeymapTrieEngine::resetPendingState() {
  std::lock_guard<std::mutex> lock(m_mutex);
  m_pendingPrefix.clear();
}

const KeymapTrieEngine::TrieNode* KeymapTrieEngine::walkSequence(
    const TrieNode& root, const std::vector<KeyChord>& seq) {
  const TrieNode* cur = &root;
  for (const KeyChord& ch : seq) {
    const auto it = cur->children.find(ch);
    if (it == cur->children.end()) return nullptr;
    cur = it->second.get();
  }
  return cur;
}

const KeymapTrieEngine::KeymapLeafBinding* KeymapTrieEngine::resolveBindingAt(
    const TrieNode& node, uint64_t bufferId) {
  if (bufferId != 0u) {
    if (const auto bit = node.bindingsByBuffer.find(bufferId);
        bit != node.bindingsByBuffer.end() && bit->second.valid) {
      return &bit->second;
    }
  }
  if (const auto git = node.bindingsByBuffer.find(0u);
      git != node.bindingsByBuffer.end() && git->second.valid) {
    return &git->second;
  }
  return nullptr;
}

bool KeymapTrieEngine::subtreeHasApplicableBinding(const TrieNode& node, uint64_t bufferId) {
  for (const auto& [ch, child] : node.children) {
    (void)ch;
    if (resolveBindingAt(*child, bufferId) != nullptr ||
        subtreeHasApplicableBinding(*child, bufferId)) {
      return true;
    }
  }
  return false;
}

KeyMatchResult KeymapTrieEngine::advanceChord(int32_t activeMode,
                                              uint64_t bufferId,
                                              const KeyChord& chord) {
  KeymapLeafBinding matchedLeaf;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_pendingPrefix.push_back(chord);

    const int32_t clampedMode =
        (activeMode >= 0 && activeMode < GRIDLOCK_KEYMAP_MODE_COUNT)
            ? activeMode
            : m_editorMode;

    const TrieNode* modeNode = (clampedMode != GRIDLOCK_KEYMAP_MODE_GLOBAL)
                                   ? walkSequence(m_modeTries[static_cast<size_t>(clampedMode)], m_pendingPrefix)
                                   : nullptr;
    const TrieNode* globalNode = walkSequence(m_modeTries[GRIDLOCK_KEYMAP_MODE_GLOBAL], m_pendingPrefix);

    const bool hasDeeper =
        (modeNode != nullptr && subtreeHasApplicableBinding(*modeNode, bufferId)) ||
        (globalNode != nullptr && subtreeHasApplicableBinding(*globalNode, bufferId));

    const KeymapLeafBinding* leaf =
        (modeNode != nullptr) ? resolveBindingAt(*modeNode, bufferId) : nullptr;
    if (leaf == nullptr && globalNode != nullptr) {
      leaf = resolveBindingAt(*globalNode, bufferId);
    }

    if (leaf != nullptr && (!hasDeeper || leaf->nowait)) {
      matchedLeaf = *leaf;
      m_pendingPrefix.clear();
    } else if (hasDeeper) {
      return KeyMatchResult{KeyMatchDisposition::PendingPrefix, QString(), QString(), QString()};
    } else {
      m_pendingPrefix.clear();
      return KeyMatchResult{KeyMatchDisposition::NoMatch, QString(), QString(), QString()};
    }
  }

  if (m_registry != nullptr && matchedLeaf.snippetPrefix.isEmpty()) {
    (void)m_registry->invokeCommand(matchedLeaf.commandId, matchedLeaf.args);
  }
  return KeyMatchResult{KeyMatchDisposition::Matched, matchedLeaf.commandId, matchedLeaf.args,
                        matchedLeaf.snippetPrefix};
}

bool KeymapTrieEngine::wouldInterceptKeyEvent(int32_t activeMode,
                                              uint64_t bufferId,
                                              const QKeyEvent* event) const {
  KeyChord chord;
  if (!keyChordFromQtEvent(event, &chord)) return false;
  std::lock_guard<std::mutex> lock(m_mutex);
  std::vector<KeyChord> probe = m_pendingPrefix;
  probe.push_back(chord);

  const int32_t clampedMode =
      (activeMode >= 0 && activeMode < GRIDLOCK_KEYMAP_MODE_COUNT)
          ? activeMode
          : m_editorMode;

  const TrieNode* modeNode = (clampedMode != GRIDLOCK_KEYMAP_MODE_GLOBAL)
                                 ? walkSequence(m_modeTries[static_cast<size_t>(clampedMode)], probe)
                                 : nullptr;
  const TrieNode* globalNode = walkSequence(m_modeTries[GRIDLOCK_KEYMAP_MODE_GLOBAL], probe);

  if (modeNode != nullptr &&
      (resolveBindingAt(*modeNode, bufferId) != nullptr ||
       subtreeHasApplicableBinding(*modeNode, bufferId))) {
    return true;
  }
  if (globalNode != nullptr &&
      (resolveBindingAt(*globalNode, bufferId) != nullptr ||
       subtreeHasApplicableBinding(*globalNode, bufferId))) {
    return true;
  }
  return false;
}

KeyMatchResult KeymapTrieEngine::feedKeyEvent(int32_t activeMode,
                                              uint64_t bufferId,
                                              const QKeyEvent* event) {
  KeyChord chord;
  if (!keyChordFromQtEvent(event, &chord)) return {};
  return advanceChord(activeMode, bufferId, chord);
}

KeyMatchResult KeymapTrieEngine::feedKeyNotation(int32_t activeMode,
                                                 uint64_t bufferId,
                                                 const QString& singleKeyNotation) {
  QVector<KeyChord> seq;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    seq = parseKeySequence(singleKeyNotation, m_leaderChords);
  }
  KeyMatchResult last;
  for (const KeyChord& ch : seq) {
    last = advanceChord(activeMode, bufferId, ch);
  }
  return last;
}

QString KeymapTrieEngine::shortcutHintForCommand(const QString& commandId) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  auto findInNode = [&](const auto& self, const TrieNode& node) -> QString {
    for (const auto& [bufId, leaf] : node.bindingsByBuffer) {
      (void)bufId;
      if (leaf.valid && leaf.commandId == commandId && !leaf.lhsDisplay.isEmpty()) {
        return leaf.lhsDisplay;
      }
    }
    for (const auto& [ch, child] : node.children) {
      (void)ch;
      const QString hit = self(self, *child);
      if (!hit.isEmpty()) return hit;
    }
    return {};
  };
  for (const auto& root : m_modeTries) {
    const QString hit = findInNode(findInNode, root);
    if (!hit.isEmpty()) return hit;
  }
  return {};
}

namespace {
KeymapTrieEngine* keymapFromHostCtx(void* hostCtx, PluginBindingContext** outCtx = nullptr) {
  auto* ctx = static_cast<PluginBindingContext*>(hostCtx);
  if (outCtx != nullptr) *outCtx = ctx;
  if (ctx == nullptr || ctx->bridge == nullptr) return nullptr;
  return ctx->bridge->keymapEngine();
}
}  // namespace

GridLockStatus GRIDLOCK_CALL KeymapTrieEngine::cbRegisterCommand(
    void* hostCtx, const gridlock_command_desc_t* desc) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    KeymapTrieEngine* self = keymapFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || self->m_registry == nullptr ||
        ctx->shuttingDown.load(std::memory_order_acquire)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    return self->m_registry->registerCommand(ctx->numericPluginId, ctx->pluginId, desc);
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL KeymapTrieEngine::cbUnregisterCommand(
    void* hostCtx, const char* commandIdUtf8) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    KeymapTrieEngine* self = keymapFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || self->m_registry == nullptr || commandIdUtf8 == nullptr) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    return self->m_registry->unregisterCommand(ctx->numericPluginId, QString::fromUtf8(commandIdUtf8));
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL KeymapTrieEngine::cbInvokeCommand(
    void* hostCtx, const char* commandIdUtf8, const char* argsUtf8) noexcept {
  try {
    KeymapTrieEngine* self = keymapFromHostCtx(hostCtx);
    if (self == nullptr || self->m_registry == nullptr || commandIdUtf8 == nullptr) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    return self->m_registry->invokeCommand(
        QString::fromUtf8(commandIdUtf8),
        argsUtf8 ? QString::fromUtf8(argsUtf8) : QString());
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL KeymapTrieEngine::cbSetKeymap(
    void* hostCtx, const gridlock_keymap_desc_t* desc) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    KeymapTrieEngine* self = keymapFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || ctx->shuttingDown.load(std::memory_order_acquire)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    return self->setKeymap(ctx->numericPluginId, ctx->pluginId, desc);
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL KeymapTrieEngine::cbDelKeymap(
    void* hostCtx, int32_t mode, const char* lhsUtf8, uint64_t bufferId) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    KeymapTrieEngine* self = keymapFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || lhsUtf8 == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
    return self->delKeymap(ctx->numericPluginId, mode, QString::fromUtf8(lhsUtf8), bufferId);
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL KeymapTrieEngine::cbSetLeaderKey(
    void* hostCtx, const char* leaderUtf8) noexcept {
  try {
    KeymapTrieEngine* self = keymapFromHostCtx(hostCtx);
    if (self == nullptr || leaderUtf8 == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
    return self->setLeaderKey(QString::fromUtf8(leaderUtf8));
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL KeymapTrieEngine::cbGetEditorMode(
    void* hostCtx, int32_t* outMode) noexcept {
  try {
    KeymapTrieEngine* self = keymapFromHostCtx(hostCtx);
    if (self == nullptr || outMode == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
    *outMode = self->editorMode();
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL KeymapTrieEngine::cbSetEditorMode(
    void* hostCtx, int32_t mode) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    KeymapTrieEngine* self = keymapFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || mode < 0 || mode >= GRIDLOCK_KEYMAP_MODE_COUNT ||
        ctx->shuttingDown.load(std::memory_order_acquire)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    auto apply = [self, bridge = ctx->bridge, mode]() {
      const uint64_t activeBuf = bridge->bufferStore()->activeBufferId();
      const QString activeUri = bridge->bufferStore()->uriForBuffer(activeBuf);
      self->setEditorMode(mode, activeBuf, activeUri);
    };
    if (QCoreApplication::instance() != nullptr && QThread::currentThread() != self->thread()) {
      if (!QMetaObject::invokeMethod(self, std::move(apply), Qt::BlockingQueuedConnection)) {
        return GRIDLOCK_ERR_UNSUPPORTED;
      }
    } else {
      apply();
    }
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL KeymapTrieEngine::cbGetVimMode(
    void* hostCtx, bool* outEnabled) noexcept {
  try {
    KeymapTrieEngine* self = keymapFromHostCtx(hostCtx);
    if (self == nullptr || outEnabled == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
    *outEnabled = ConfigManager::instance().vimModeEnabled();
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL KeymapTrieEngine::cbSetVimMode(
    void* hostCtx, bool enabled) noexcept {
  try {
    KeymapTrieEngine* self = keymapFromHostCtx(hostCtx);
    if (self == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
    auto apply = [self, enabled]() {
      ConfigManager::instance().setVimModeEnabled(enabled);
      emit self->vimModeChanged(enabled);
    };
    if (QThread::currentThread() == self->thread()) {
      apply();
    } else {
      QMetaObject::invokeMethod(self, apply, Qt::QueuedConnection);
    }
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL KeymapTrieEngine::cbRegisterChordGroup(
    void* hostCtx, int32_t mode, const char* prefixLhsUtf8, const char* groupLabelUtf8) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    KeymapTrieEngine* self = keymapFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || prefixLhsUtf8 == nullptr || groupLabelUtf8 == nullptr ||
        ctx->shuttingDown.load(std::memory_order_acquire)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    return self->registerChordGroup(ctx->numericPluginId, ctx->pluginId, mode,
                                    QString::fromUtf8(prefixLhsUtf8),
                                    QString::fromUtf8(groupLabelUtf8));
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL KeymapTrieEngine::cbSetSnippetKeymap(
    void* hostCtx, int32_t mode, const char* lhsUtf8, const char* snippetPrefixUtf8,
    const char* descUtf8) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    KeymapTrieEngine* self = keymapFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || lhsUtf8 == nullptr || snippetPrefixUtf8 == nullptr ||
        ctx->shuttingDown.load(std::memory_order_acquire)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    return self->setSnippetKeymap(ctx->numericPluginId, ctx->pluginId, mode,
                                  QString::fromUtf8(lhsUtf8),
                                  QString::fromUtf8(snippetPrefixUtf8),
                                  descUtf8 ? QString::fromUtf8(descUtf8) : QString());
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

}  // namespace gridlock::core::plugins
