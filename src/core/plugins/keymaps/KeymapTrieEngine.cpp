/**
 * @file KeymapTrieEngine.cpp
 * @brief Emacs/Vim chord parser and 5-mode prefix-trie registration/pruning (`gridlock_keymap_api_t`).
 */

#include "KeymapTrieEngine.hpp"

namespace gridlock::core::plugins {

namespace {

constexpr uint32_t kModCtrl = 1u;
constexpr uint32_t kModAlt = 2u;
constexpr uint32_t kModShift = 4u;

bool parseNamedKeyToken(const QString& tokUpper, int* outKey) {
  if (tokUpper == QLatin1String("SPACE") || tokUpper == QLatin1String("SPC")) {
    *outKey = Qt::Key_Space;
    return true;
  }
  if (tokUpper == QLatin1String("CR") || tokUpper == QLatin1String("ENTER") ||
      tokUpper == QLatin1String("RETURN")) {
    *outKey = Qt::Key_Return;
    return true;
  }
  if (tokUpper == QLatin1String("ESC") || tokUpper == QLatin1String("ESCAPE")) {
    *outKey = Qt::Key_Escape;
    return true;
  }
  if (tokUpper == QLatin1String("TAB")) {
    *outKey = Qt::Key_Tab;
    return true;
  }
  if (tokUpper == QLatin1String("BS") || tokUpper == QLatin1String("BACKSPACE")) {
    *outKey = Qt::Key_Backspace;
    return true;
  }
  return false;
}

bool parseModifierPrefixedToken(QString body, KeyChord* outChord) {
  uint32_t mods = 0u;
  while (true) {
    if (body.size() >= 3 && body.at(1) == QLatin1Char('-')) {
      const char16_t m = static_cast<char16_t>(QChar::toUpper(body.at(0).unicode()));
      if (m == u'C') mods |= kModCtrl;
      else if (m == u'M' || m == u'A') mods |= kModAlt;
      else if (m == u'S') mods |= kModShift;
      else break;
      body = body.mid(2);
      continue;
    }
    const int plusIdx = body.indexOf(QLatin1Char('+'));
    if (plusIdx > 0 && plusIdx + 1 < body.size()) {
      const QString prefix = body.left(plusIdx).trimmed().toUpper();
      if (prefix == QLatin1String("CTRL") || prefix == QLatin1String("CONTROL") || prefix == QLatin1String("C")) {
        mods |= kModCtrl;
        body = body.mid(plusIdx + 1);
        continue;
      }
      if (prefix == QLatin1String("ALT") || prefix == QLatin1String("META") || prefix == QLatin1String("M") || prefix == QLatin1String("A")) {
        mods |= kModAlt;
        body = body.mid(plusIdx + 1);
        continue;
      }
      if (prefix == QLatin1String("SHIFT") || prefix == QLatin1String("S")) {
        mods |= kModShift;
        body = body.mid(plusIdx + 1);
        continue;
      }
    }
    break;
  }
  if (body.isEmpty()) return false;
  int named = 0;
  if (parseNamedKeyToken(body.toUpper(), &named)) {
    outChord->key = named;
    outChord->modifiers = mods;
    return true;
  }
  if (body.size() == 1) {
    const char16_t ch = body.at(0).unicode();
    if (QChar::isLetter(ch)) {
      if (QChar::isUpper(ch) && (mods & (kModCtrl | kModAlt)) != 0u) mods |= kModShift;
      outChord->key = (mods != 0u) ? static_cast<int>(QChar::toLower(ch))
                                   : static_cast<int>(ch);
    } else if (ch == u' ') {
      outChord->key = Qt::Key_Space;
    } else {
      outChord->key = static_cast<int>(ch);
    }
    outChord->modifiers = mods;
    return true;
  }
  return false;
}

}  // namespace

KeymapTrieEngine::KeymapTrieEngine(CommandRegistry* registry,
                                   AutocmdDispatcher* autocmd,
                                   QObject* parent)
    : QObject(parent), m_registry(registry), m_autocmd(autocmd) {
  m_leaderChords = {KeyChord{Qt::Key_Space, 0u}};
  m_vtable.struct_size = static_cast<uint32_t>(sizeof(gridlock_keymap_api_t));
  m_vtable.register_command = &KeymapTrieEngine::cbRegisterCommand;
  m_vtable.unregister_command = &KeymapTrieEngine::cbUnregisterCommand;
  m_vtable.invoke_command = &KeymapTrieEngine::cbInvokeCommand;
  m_vtable.set_keymap = &KeymapTrieEngine::cbSetKeymap;
  m_vtable.del_keymap = &KeymapTrieEngine::cbDelKeymap;
  m_vtable.set_leader_key = &KeymapTrieEngine::cbSetLeaderKey;
  m_vtable.get_editor_mode = &KeymapTrieEngine::cbGetEditorMode;
  m_vtable.set_editor_mode = &KeymapTrieEngine::cbSetEditorMode;
  m_vtable.get_vim_mode = &KeymapTrieEngine::cbGetVimMode;
  m_vtable.set_vim_mode = &KeymapTrieEngine::cbSetVimMode;
  m_vtable.register_chord_group = &KeymapTrieEngine::cbRegisterChordGroup;
  m_vtable.set_snippet_keymap = &KeymapTrieEngine::cbSetSnippetKeymap;
}

QVector<KeyChord> KeymapTrieEngine::parseKeySequence(const QString& lhs,
                                                     const QVector<KeyChord>& leaderChords) {
  QVector<KeyChord> out;
  const QString s = lhs.trimmed();
  if (s.isEmpty()) return out;

  int i = 0;
  const int n = static_cast<int>(s.size());
  while (i < n) {
    if (s.at(i).isSpace()) {
      ++i;
      continue;
    }
    if (s.at(i) == QLatin1Char('<')) {
      const int closeIdx = s.indexOf(QLatin1Char('>'), i + 1);
      if (closeIdx > i + 1) {
        const QString inner = s.mid(i + 1, closeIdx - i - 1).trimmed();
        if (inner.compare(QStringLiteral("leader"), Qt::CaseInsensitive) == 0) {
          out.append(leaderChords);
        } else {
          KeyChord chord;
          int named = 0;
          if (parseNamedKeyToken(inner.toUpper(), &named)) {
            out.append(KeyChord{named, 0u});
          } else if (parseModifierPrefixedToken(inner, &chord)) {
            out.append(chord);
          }
        }
        i = closeIdx + 1;
        continue;
      }
    }

    // Check Emacs (`C-c`, `C-M-x`) or human (`ctrl+x`, `Ctrl+Shift+F`, `SPC`) whitespace-delimited token.
    int tokEnd = i;
    while (tokEnd < n && !s.at(tokEnd).isSpace() && s.at(tokEnd) != QLatin1Char('<')) ++tokEnd;
    const QString tok = s.mid(i, tokEnd - i);
    if (tok.compare(QStringLiteral("leader"), Qt::CaseInsensitive) == 0) {
      out.append(leaderChords);
      i = tokEnd;
      continue;
    }
    int namedTok = 0;
    if (tok.size() > 1 && parseNamedKeyToken(tok.toUpper(), &namedTok)) {
      out.append(KeyChord{namedTok, 0u});
      i = tokEnd;
      continue;
    }
    KeyChord emacsChord;
    if (((tok.size() >= 3 && tok.at(1) == QLatin1Char('-')) || tok.contains(QLatin1Char('+'))) &&
        parseModifierPrefixedToken(tok, &emacsChord)) {
      out.append(emacsChord);
      i = tokEnd;
      continue;
    }

    // Plain Vim character sequence (`mr`, `gd`, etc.).
    const char16_t ch = s.at(i).unicode();
    out.append(KeyChord{static_cast<int>(ch), 0u});
    ++i;
  }
  return out;
}

bool KeymapTrieEngine::keyChordFromQtEvent(const QKeyEvent* event, KeyChord* outChord) {
  if (event == nullptr || outChord == nullptr) return false;
  const int qtKey = event->key();
  if (qtKey == Qt::Key_Control || qtKey == Qt::Key_Shift ||
      qtKey == Qt::Key_Alt || qtKey == Qt::Key_Meta || qtKey == Qt::Key_unknown) {
    return false;
  }

  uint32_t mods = 0u;
  if (event->modifiers() & Qt::ControlModifier) mods |= kModCtrl;
  if (event->modifiers() & (Qt::AltModifier | Qt::MetaModifier)) mods |= kModAlt;

  if (qtKey == Qt::Key_Space) {
    if (event->modifiers() & Qt::ShiftModifier) mods |= kModShift;
    *outChord = KeyChord{Qt::Key_Space, mods};
    return true;
  }
  if (qtKey == Qt::Key_Return || qtKey == Qt::Key_Enter) {
    if (event->modifiers() & Qt::ShiftModifier) mods |= kModShift;
    *outChord = KeyChord{Qt::Key_Return, mods};
    return true;
  }
  if (qtKey == Qt::Key_Escape || qtKey == Qt::Key_Tab || qtKey == Qt::Key_Backspace) {
    if (event->modifiers() & Qt::ShiftModifier) mods |= kModShift;
    *outChord = KeyChord{qtKey, mods};
    return true;
  }

  const QString txt = event->text();
  if (mods == 0u && txt.size() == 1 && txt.at(0).isPrint()) {
    *outChord = KeyChord{static_cast<int>(txt.at(0).unicode()), 0u};
    return true;
  }
  if (qtKey >= Qt::Key_A && qtKey <= Qt::Key_Z) {
    if (event->modifiers() & Qt::ShiftModifier) {
      if (mods == 0u) {
        *outChord = KeyChord{static_cast<int>('A' + (qtKey - Qt::Key_A)), 0u};
        return true;
      }
      mods |= kModShift;
    }
    *outChord = KeyChord{static_cast<int>('a' + (qtKey - Qt::Key_A)), mods};
    return true;
  }
  if (qtKey >= 0x20 && qtKey <= 0x7E) {
    if (event->modifiers() & Qt::ShiftModifier) mods |= kModShift;
    *outChord = KeyChord{qtKey, mods};
    return true;
  }
  return false;
}

bool KeymapTrieEngine::prunePluginFromNode(TrieNode& node,
                                           uint32_t numericPluginId,
                                           const QString& pluginId) {
  bool changed = false;
  for (auto bit = node.bindingsByBuffer.begin(); bit != node.bindingsByBuffer.end();) {
    if ((numericPluginId != 0u && bit->second.ownerPluginId == numericPluginId) ||
        (!pluginId.isEmpty() && bit->second.pluginIdStr == pluginId)) {
      bit = node.bindingsByBuffer.erase(bit);
      changed = true;
    } else {
      ++bit;
    }
  }
  if (!node.groupLabel.isEmpty() &&
      ((numericPluginId != 0u && node.groupOwnerPluginId == numericPluginId) ||
       (!pluginId.isEmpty() && node.groupPluginIdStr == pluginId))) {
    node.groupLabel.clear();
    node.groupOwnerPluginId = 0u;
    node.groupPluginIdStr.clear();
    node.groupLhsDisplay.clear();
    changed = true;
  }
  for (auto cit = node.children.begin(); cit != node.children.end();) {
    if (prunePluginFromNode(*cit->second, numericPluginId, pluginId)) changed = true;
    if (cit->second->children.empty() && cit->second->bindingsByBuffer.empty() &&
        cit->second->groupLabel.isEmpty()) {
      cit = node.children.erase(cit);
    } else {
      ++cit;
    }
  }
  return changed;
}

void KeymapTrieEngine::onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) {
  bool changed = false;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& root : m_modeTries) {
      if (prunePluginFromNode(root, numericPluginId, pluginId)) changed = true;
    }
    m_pendingPrefix.clear();
  }
  if (changed) emit keymapsChanged();
}

void KeymapTrieEngine::clearAll() {
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& root : m_modeTries) {
      root.children.clear();
      root.bindingsByBuffer.clear();
    }
    m_pendingPrefix.clear();
    m_leaderChords = {KeyChord{Qt::Key_Space, 0u}};
    m_editorMode = GRIDLOCK_KEYMAP_MODE_INSERT;
  }
  emit keymapsChanged();
}

GridLockStatus KeymapTrieEngine::setKeymap(uint32_t ownerPluginId,
                                           const QString& pluginIdStr,
                                           const gridlock_keymap_desc_t* desc) {
  if (desc == nullptr || desc->lhs_utf8 == nullptr || desc->command_id_utf8 == nullptr ||
      desc->struct_size < sizeof(gridlock_keymap_desc_t) ||
      desc->mode < 0 || desc->mode >= GRIDLOCK_KEYMAP_MODE_COUNT) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  const QString lhs = QString::fromUtf8(desc->lhs_utf8).trimmed();
  const QString cmdId = QString::fromUtf8(desc->command_id_utf8).trimmed();
  if (lhs.isEmpty() || cmdId.isEmpty()) return GRIDLOCK_ERR_INVALID_ARG;

  {
    std::lock_guard<std::mutex> lock(m_mutex);
    const QVector<KeyChord> seq = parseKeySequence(lhs, m_leaderChords);
    if (seq.isEmpty()) return GRIDLOCK_ERR_INVALID_ARG;
    TrieNode* cur = &m_modeTries[static_cast<size_t>(desc->mode)];
    for (const KeyChord& ch : seq) {
      auto& next = cur->children[ch];
      if (!next) next = std::make_unique<TrieNode>();
      cur = next.get();
    }
    KeymapLeafBinding leaf;
    leaf.valid = true;
    leaf.ownerPluginId = ownerPluginId;
    leaf.pluginIdStr = pluginIdStr;
    leaf.lhsDisplay = lhs;
    leaf.commandId = cmdId;
    leaf.args = desc->args_utf8 ? QString::fromUtf8(desc->args_utf8) : QString();
    leaf.description = desc->desc_utf8 ? QString::fromUtf8(desc->desc_utf8) : QString();
    leaf.silent = desc->silent;
    leaf.nowait = desc->nowait;
    cur->bindingsByBuffer[desc->buffer_id] = std::move(leaf);
    m_pendingPrefix.clear();
  }
  emit keymapsChanged();
  return GRIDLOCK_OK;
}

GridLockStatus KeymapTrieEngine::delKeymap(uint32_t ownerPluginId,
                                           int32_t mode,
                                           const QString& lhs,
                                           uint64_t bufferId) {
  if (mode < 0 || mode >= GRIDLOCK_KEYMAP_MODE_COUNT) return GRIDLOCK_ERR_INVALID_ARG;
  bool removed = false;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    const QVector<KeyChord> seq = parseKeySequence(lhs, m_leaderChords);
    if (seq.isEmpty()) return GRIDLOCK_ERR_INVALID_ARG;
    TrieNode* cur = &m_modeTries[static_cast<size_t>(mode)];
    for (const KeyChord& ch : seq) {
      auto it = cur->children.find(ch);
      if (it == cur->children.end()) return GRIDLOCK_ERR_NOT_FOUND;
      cur = it->second.get();
    }
    auto bit = cur->bindingsByBuffer.find(bufferId);
    if (bit != cur->bindingsByBuffer.end() &&
        (ownerPluginId == 0u || bit->second.ownerPluginId == ownerPluginId)) {
      cur->bindingsByBuffer.erase(bit);
      removed = true;
    }
    m_pendingPrefix.clear();
  }
  if (removed) emit keymapsChanged();
  return removed ? GRIDLOCK_OK : GRIDLOCK_ERR_NOT_FOUND;
}

GridLockStatus KeymapTrieEngine::setLeaderKey(const QString& leaderNotation) {
  const QVector<KeyChord> parsed = parseKeySequence(leaderNotation, {KeyChord{Qt::Key_Space, 0u}});
  if (parsed.isEmpty()) return GRIDLOCK_ERR_INVALID_ARG;
  std::lock_guard<std::mutex> lock(m_mutex);
  m_leaderChords = parsed;
  m_pendingPrefix.clear();
  return GRIDLOCK_OK;
}

GridLockStatus KeymapTrieEngine::registerChordGroup(uint32_t ownerPluginId,
                                                    const QString& pluginIdStr,
                                                    int32_t mode,
                                                    const QString& prefixLhs,
                                                    const QString& groupLabel) {
  if (mode < 0 || mode >= GRIDLOCK_KEYMAP_MODE_COUNT ||
      prefixLhs.trimmed().isEmpty() || groupLabel.trimmed().isEmpty()) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    const QVector<KeyChord> seq = parseKeySequence(prefixLhs, m_leaderChords);
    if (seq.isEmpty()) return GRIDLOCK_ERR_INVALID_ARG;
    TrieNode* cur = &m_modeTries[static_cast<size_t>(mode)];
    for (const KeyChord& ch : seq) {
      auto& next = cur->children[ch];
      if (!next) next = std::make_unique<TrieNode>();
      cur = next.get();
    }
    cur->groupLabel = groupLabel.trimmed();
    cur->groupOwnerPluginId = ownerPluginId;
    cur->groupPluginIdStr = pluginIdStr;
    cur->groupLhsDisplay = prefixLhs.trimmed();
  }
  emit keymapsChanged();
  return GRIDLOCK_OK;
}

GridLockStatus KeymapTrieEngine::setSnippetKeymap(uint32_t ownerPluginId,
                                                  const QString& pluginIdStr,
                                                  int32_t mode,
                                                  const QString& lhs,
                                                  const QString& snippetPrefix,
                                                  const QString& description) {
  if (mode < 0 || mode >= GRIDLOCK_KEYMAP_MODE_COUNT ||
      lhs.trimmed().isEmpty() || snippetPrefix.trimmed().isEmpty()) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    const QVector<KeyChord> seq = parseKeySequence(lhs, m_leaderChords);
    if (seq.isEmpty()) return GRIDLOCK_ERR_INVALID_ARG;
    TrieNode* cur = &m_modeTries[static_cast<size_t>(mode)];
    for (const KeyChord& ch : seq) {
      auto& next = cur->children[ch];
      if (!next) next = std::make_unique<TrieNode>();
      cur = next.get();
    }
    KeymapLeafBinding leaf;
    leaf.valid = true;
    leaf.ownerPluginId = ownerPluginId;
    leaf.pluginIdStr = pluginIdStr;
    leaf.lhsDisplay = lhs.trimmed();
    leaf.commandId = QStringLiteral("editor.snippet.expand");
    leaf.args = snippetPrefix.trimmed();
    leaf.snippetPrefix = snippetPrefix.trimmed();
    leaf.description = description.trimmed().isEmpty()
                           ? QStringLiteral("Expand snippet '%1'").arg(leaf.snippetPrefix)
                           : description.trimmed();
    cur->bindingsByBuffer[0u] = std::move(leaf);
    m_pendingPrefix.clear();
  }
  emit keymapsChanged();
  return GRIDLOCK_OK;
}

QVector<ExportedPluginChordEntry> KeymapTrieEngine::exportedPluginChords() const {
  QVector<ExportedPluginChordEntry> out;
  std::lock_guard<std::mutex> lock(m_mutex);
  auto walk = [&](const auto& self, int32_t mode, const TrieNode& node) -> void {
    if (!node.groupLabel.isEmpty() && !node.groupLhsDisplay.isEmpty()) {
      ExportedPluginChordEntry g;
      g.mode = mode;
      g.lhs = node.groupLhsDisplay;
      g.groupLabel = node.groupLabel;
      g.isGroup = true;
      out.append(std::move(g));
    }
    if (const auto git = node.bindingsByBuffer.find(0u);
        git != node.bindingsByBuffer.end() && git->second.valid) {
      ExportedPluginChordEntry e;
      e.mode = mode;
      e.lhs = git->second.lhsDisplay;
      e.commandId = git->second.commandId;
      e.args = git->second.args;
      e.snippetPrefix = git->second.snippetPrefix;
      e.description = git->second.description;
      out.append(std::move(e));
    }
    for (const auto& [ch, child] : node.children) {
      (void)ch;
      self(self, mode, *child);
    }
  };
  for (int32_t m = 0; m < GRIDLOCK_KEYMAP_MODE_COUNT; ++m) {
    walk(walk, m, m_modeTries[static_cast<size_t>(m)]);
  }
  return out;
}

}  // namespace gridlock::core::plugins
