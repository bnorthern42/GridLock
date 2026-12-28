/**
 * @file KeyChordTrie.cpp
 * @brief Implementation of `KeyStroke` normalization and `KeyChordTrie` backed directly
 *        by the single authoritative `gridlock::core::keybindings::KeyBindingTrie`.
 */

#include "KeyChordTrie.hpp"

#include "../keybindings/KeyBindingManager.hpp"

#include <QStringList>

#include <algorithm>

namespace gridlock::core::input {

namespace {

bool parseNamedSpecialKey(const QString& upper, int* outKey) {
  if (upper == QLatin1String("SPACE") || upper == QLatin1String("SPC")) {
    *outKey = Qt::Key_Space;
    return true;
  }
  if (upper == QLatin1String("TAB")) {
    *outKey = Qt::Key_Tab;
    return true;
  }
  if (upper == QLatin1String("ENTER") || upper == QLatin1String("RETURN") ||
      upper == QLatin1String("CR")) {
    *outKey = Qt::Key_Return;
    return true;
  }
  if (upper == QLatin1String("ESC") || upper == QLatin1String("ESCAPE")) {
    *outKey = Qt::Key_Escape;
    return true;
  }
  if (upper == QLatin1String("BS") || upper == QLatin1String("BACKSPACE")) {
    *outKey = Qt::Key_Backspace;
    return true;
  }
  return false;
}

bool parseSingleToken(QString tok, KeyStroke* out) {
  tok = tok.trimmed();
  if (tok.isEmpty()) return false;
  if (tok.startsWith(QLatin1Char('<')) && tok.endsWith(QLatin1Char('>')) && tok.size() > 2) {
    tok = tok.mid(1, tok.size() - 2).trimmed();
  }

  uint32_t mods = 0u;
  while (true) {
    if (tok.size() >= 3 && tok.at(1) == QLatin1Char('-')) {
      const char16_t m = static_cast<char16_t>(QChar::toUpper(tok.at(0).unicode()));
      if (m == u'C') mods |= KeyStroke::kModCtrl;
      else if (m == u'M' || m == u'A') mods |= KeyStroke::kModAlt;
      else if (m == u'S') mods |= KeyStroke::kModShift;
      else break;
      tok = tok.mid(2);
      continue;
    }
    const int plusIdx = tok.indexOf(QLatin1Char('+'));
    if (plusIdx > 0 && plusIdx + 1 < tok.size()) {
      const QString p = tok.left(plusIdx).trimmed().toUpper();
      if (p == QLatin1String("CTRL") || p == QLatin1String("CONTROL") || p == QLatin1String("C")) {
        mods |= KeyStroke::kModCtrl;
        tok = tok.mid(plusIdx + 1);
        continue;
      }
      if (p == QLatin1String("ALT") || p == QLatin1String("META") || p == QLatin1String("M") ||
          p == QLatin1String("A")) {
        mods |= KeyStroke::kModAlt;
        tok = tok.mid(plusIdx + 1);
        continue;
      }
      if (p == QLatin1String("SHIFT") || p == QLatin1String("S")) {
        mods |= KeyStroke::kModShift;
        tok = tok.mid(plusIdx + 1);
        continue;
      }
    }
    break;
  }

  int special = 0;
  if (parseNamedSpecialKey(tok.toUpper(), &special)) {
    out->key = special;
    out->modifiers = mods;
    return true;
  }

  if (tok.size() == 1) {
    const char16_t ch = tok.at(0).unicode();
    if (QChar::isLetter(ch)) {
      if ((mods & (KeyStroke::kModCtrl | KeyStroke::kModAlt)) != 0u) {
        out->key = static_cast<int>(QChar::toLower(ch));
        out->modifiers = mods;
      } else if ((mods & KeyStroke::kModShift) != 0u) {
        out->key = static_cast<int>(QChar::toUpper(ch));
        out->modifiers = 0u;
      } else {
        out->key = static_cast<int>(ch);
        out->modifiers = 0u;
      }
      return true;
    }
    if ((mods & (KeyStroke::kModCtrl | KeyStroke::kModAlt)) == 0u) {
      mods &= ~KeyStroke::kModShift;
    }
    out->key = (ch == u' ') ? static_cast<int>(Qt::Key_Space) : static_cast<int>(ch);
    out->modifiers = mods;
    return true;
  }
  return false;
}

keybindings::KeySequence toBindingSeq(const QVector<KeyStroke>& seq) {
  keybindings::KeySequence out;
  out.reserve(static_cast<size_t>(seq.size()));
  for (const auto& ks : seq) out.push_back(ks.toBindingKeyStroke());
  return out;
}

QString scopeContext(bool leaderScoped, bool emacsScoped) {
  if (emacsScoped) return QStringLiteral("Editor Emacs");
  if (leaderScoped) return QStringLiteral("Editor Normal");
  return QStringLiteral("Global");
}

}  // namespace

keybindings::KeyStroke KeyStroke::toBindingKeyStroke() const noexcept {
  keybindings::KeyStroke out;
  out.isModifierOnly = false;
  Qt::KeyboardModifiers m = Qt::NoModifier;
  if (modifiers & kModCtrl) m |= Qt::ControlModifier;
  if (modifiers & kModAlt) m |= Qt::AltModifier;
  if (modifiers & kModShift) m |= Qt::ShiftModifier;

  if (key >= 'a' && key <= 'z') {
    out.key = Qt::Key_A + (key - 'a');
    out.modifiers = m;
  } else if (key >= 'A' && key <= 'Z') {
    out.key = Qt::Key_A + (key - 'A');
    if ((modifiers & (kModCtrl | kModAlt)) == 0u) m |= Qt::ShiftModifier;
    out.modifiers = m;
  } else {
    out.key = key;
    out.modifiers = m;
  }
  return out;
}

KeyStroke KeyStroke::fromBindingKeyStroke(const keybindings::KeyStroke& ks) noexcept {
  KeyStroke out;
  uint32_t mods = 0u;
  if (ks.modifiers.testFlag(Qt::ControlModifier)) mods |= kModCtrl;
  if (ks.modifiers.testFlag(Qt::AltModifier) || ks.modifiers.testFlag(Qt::MetaModifier)) mods |= kModAlt;
  const bool shift = ks.modifiers.testFlag(Qt::ShiftModifier);

  if (ks.key >= Qt::Key_A && ks.key <= Qt::Key_Z) {
    if (mods == 0u) {
      out.key = (shift ? 'A' : 'a') + (ks.key - Qt::Key_A);
      out.modifiers = 0u;
    } else {
      if (shift) mods |= kModShift;
      out.key = 'a' + (ks.key - Qt::Key_A);
      out.modifiers = mods;
    }
    return out;
  }
  if (shift) mods |= kModShift;
  out.key = ks.key;
  out.modifiers = mods;
  return out;
}

bool KeyStroke::fromQtKeyEvent(const QKeyEvent* event, KeyStroke* outStroke) {
  if (!event || !outStroke) return false;
  const int qtKey = event->key();
  if (qtKey == Qt::Key_Control || qtKey == Qt::Key_Shift || qtKey == Qt::Key_Alt ||
      qtKey == Qt::Key_Meta || qtKey == Qt::Key_unknown) {
    return false;
  }

  const Qt::KeyboardModifiers rawMods = event->modifiers() & ~Qt::KeypadModifier;
  uint32_t mods = 0u;
  if (rawMods & Qt::ControlModifier) mods |= kModCtrl;
  if (rawMods & (Qt::AltModifier | Qt::MetaModifier)) mods |= kModAlt;
  const bool shiftHeld = (rawMods & Qt::ShiftModifier) != 0;

  if (qtKey == Qt::Key_Tab || qtKey == Qt::Key_Backtab) {
    if (qtKey == Qt::Key_Backtab || shiftHeld) mods |= kModShift;
    *outStroke = KeyStroke{Qt::Key_Tab, mods};
    return true;
  }
  if (qtKey == Qt::Key_Space) {
    if (shiftHeld) mods |= kModShift;
    *outStroke = KeyStroke{Qt::Key_Space, mods};
    return true;
  }
  if (qtKey == Qt::Key_Return || qtKey == Qt::Key_Enter) {
    if (shiftHeld) mods |= kModShift;
    *outStroke = KeyStroke{Qt::Key_Return, mods};
    return true;
  }
  if (qtKey == Qt::Key_Escape || qtKey == Qt::Key_Backspace) {
    if (shiftHeld) mods |= kModShift;
    *outStroke = KeyStroke{qtKey, mods};
    return true;
  }

  if (qtKey >= Qt::Key_A && qtKey <= Qt::Key_Z) {
    const int lowerCh = 'a' + (qtKey - Qt::Key_A);
    const int upperCh = 'A' + (qtKey - Qt::Key_A);
    if (mods == 0u) {
      *outStroke = KeyStroke{shiftHeld ? upperCh : lowerCh, 0u};
    } else {
      if (shiftHeld) mods |= kModShift;
      *outStroke = KeyStroke{lowerCh, mods};
    }
    return true;
  }

  const QString txt = event->text();
  if (mods == 0u && txt.size() == 1 && txt.at(0).isPrint()) {
    const char16_t ch = txt.at(0).unicode();
    *outStroke = KeyStroke{ch == u' ' ? static_cast<int>(Qt::Key_Space) : static_cast<int>(ch), 0u};
    return true;
  }

  if (qtKey >= 0x20 && qtKey <= 0x7E) {
    if (mods != 0u && shiftHeld) mods |= kModShift;
    *outStroke = KeyStroke{qtKey, mods};
    return true;
  }
  return false;
}

QVector<KeyStroke> KeyStroke::parseSequence(const QString& notation,
                                            const QVector<KeyStroke>& leaderStrokes) {
  QVector<KeyStroke> out;
  const QString s = notation.trimmed();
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
          out.append(leaderStrokes);
        } else {
          KeyStroke ks;
          if (parseSingleToken(inner, &ks)) out.append(ks);
        }
        i = closeIdx + 1;
        continue;
      }
    }

    int end = i;
    while (end < n && !s.at(end).isSpace() && s.at(end) != QLatin1Char('<')) ++end;
    const QString tok = s.mid(i, end - i);
    if (tok.compare(QStringLiteral("leader"), Qt::CaseInsensitive) == 0) {
      out.append(leaderStrokes);
      i = end;
      continue;
    }
    KeyStroke ks;
    if (parseSingleToken(tok, &ks)) {
      out.append(ks);
      i = end;
      continue;
    }
    for (int k = 0; k < tok.size(); ++k) {
      KeyStroke charKs;
      if (parseSingleToken(tok.mid(k, 1), &charKs)) out.append(charKs);
    }
    i = end;
  }
  return out;
}

QString KeyStroke::toDisplayToken() const {
  QString prefix;
  if (modifiers & kModCtrl) prefix += QStringLiteral("Ctrl+");
  if (modifiers & kModAlt) prefix += QStringLiteral("Alt+");
  if (modifiers & kModShift) prefix += QStringLiteral("Shift+");

  if (key == Qt::Key_Space) return prefix + QStringLiteral("SPC");
  if (key == Qt::Key_Tab) return prefix + QStringLiteral("Tab");
  if (key == Qt::Key_Return) return prefix + QStringLiteral("Enter");
  if (key == Qt::Key_Escape) return prefix + QStringLiteral("Esc");
  if (key == Qt::Key_Backspace) return prefix + QStringLiteral("Bksp");
  if (key >= 0x21 && key <= 0x7E) {
    const QChar ch = (modifiers != 0u && key >= 'a' && key <= 'z')
                         ? QChar::fromLatin1(static_cast<char>(key - 'a' + 'A'))
                         : QChar(static_cast<char16_t>(key));
    return prefix + QString(ch);
  }
  return prefix + QStringLiteral("Key(%1)").arg(key);
}

KeyChordTrie::KeyChordTrie() : m_leaderStrokes({KeyStroke{Qt::Key_Space, 0u}}) {}

void KeyChordTrie::clear() {
  m_bindingTrie.clear();
}

void KeyChordTrie::setLeaderNotation(const QString& leaderNotation) {
  const auto parsed =
      KeyStroke::parseSequence(leaderNotation, {KeyStroke{Qt::Key_Space, 0u}});
  m_leaderStrokes = parsed.isEmpty() ? QVector<KeyStroke>{KeyStroke{Qt::Key_Space, 0u}} : parsed;
}

void KeyChordTrie::registerGroup(const QString& prefixNotation,
                                 const QString& groupLabel,
                                 bool leaderScoped,
                                 bool emacsScoped) {
  const bool usesLeader =
      leaderScoped || prefixNotation.contains(QStringLiteral("<leader>"), Qt::CaseInsensitive);
  const auto seq = toBindingSeq(KeyStroke::parseSequence(prefixNotation, m_leaderStrokes));
  if (seq.empty()) return;
  const QString ctx = emacsScoped ? QStringLiteral("Global") : scopeContext(usesLeader, false);
  m_bindingTrie.ensurePrefix(
      seq, seq.size() == 1 ? keybindings::KeyBindingNodeType::Leader : keybindings::KeyBindingNodeType::Category,
      groupLabel.trimmed(), ctx, true, true, false);
}

void KeyChordTrie::bindCommand(const QString& chordNotation,
                               const QString& commandId,
                               const QString& title,
                               const QString& category,
                               const QString& args,
                               bool leaderScoped,
                               bool emacsScoped,
                               bool suppressInEmacs) {
  const bool usesLeader =
      leaderScoped || chordNotation.contains(QStringLiteral("<leader>"), Qt::CaseInsensitive);
  const auto seq = toBindingSeq(KeyStroke::parseSequence(chordNotation, m_leaderStrokes));
  if (seq.empty()) return;
  keybindings::KeyBindingNode spec;
  spec.type = keybindings::KeyBindingNodeType::Action;
  spec.actionId = commandId.trimmed();
  spec.actionArgs = args;
  spec.displayName = title.trimmed().isEmpty() ? commandId.trimmed() : title.trimmed();
  spec.description = category.trimmed();
  spec.context = scopeContext(usesLeader, emacsScoped);
  spec.suppressInEmacs = suppressInEmacs;
  spec.enabled = true;
  m_bindingTrie.insertSequence(seq, spec, true, true);
}

void KeyChordTrie::bindSnippet(const QString& chordNotation,
                               const QString& snippetPrefix,
                               const QString& title,
                               bool leaderScoped) {
  const bool usesLeader =
      leaderScoped || chordNotation.contains(QStringLiteral("<leader>"), Qt::CaseInsensitive);
  const auto seq = toBindingSeq(KeyStroke::parseSequence(chordNotation, m_leaderStrokes));
  if (seq.empty()) return;
  keybindings::KeyBindingNode spec;
  spec.type = keybindings::KeyBindingNodeType::Action;
  spec.isSnippet = true;
  spec.actionId = QStringLiteral("editor.snippet.expand");
  spec.actionArgs = snippetPrefix.trimmed();
  spec.snippetPrefix = snippetPrefix.trimmed();
  spec.displayName = title.trimmed().isEmpty() ? snippetPrefix.trimmed() : title.trimmed();
  spec.description = QStringLiteral("+Snippets");
  spec.context = scopeContext(usesLeader, false);
  spec.enabled = true;
  m_bindingTrie.insertSequence(seq, spec, true, true);
}

void KeyChordTrie::populateDefaults(const QString& leaderNotation, const QString& workspaceRoot) {
  setLeaderNotation(leaderNotation);
  m_bindingTrie = keybindings::KeyBindingManager::buildDefaultTrie(leaderNotation, workspaceRoot);
}

void KeyChordTrie::importPluginChords(const QVector<plugins::ExportedPluginChordEntry>& entries) {
  for (const auto& e : entries) {
    const bool leaderScoped =
        (e.mode == GRIDLOCK_KEYMAP_MODE_NORMAL || e.mode == GRIDLOCK_KEYMAP_MODE_VISUAL) ||
        e.lhs.contains(QStringLiteral("<leader>"), Qt::CaseInsensitive);
    if (e.isGroup) {
      registerGroup(e.lhs, e.groupLabel, leaderScoped);
    } else if (!e.snippetPrefix.isEmpty()) {
      bindSnippet(e.lhs, e.snippetPrefix, e.description, leaderScoped);
    } else if (!e.commandId.isEmpty()) {
      const auto parsed = KeyStroke::parseSequence(e.lhs, m_leaderStrokes);
      if (parsed.size() >= 2) {
        bindCommand(e.lhs, e.commandId,
                    e.description.isEmpty() ? e.commandId : e.description,
                    QStringLiteral("+Plugin"), e.args, leaderScoped);
      }
    }
  }
}

bool KeyChordTrie::nodeLeafAllowed(const keybindings::KeyBindingNode& node,
                                   bool allowLeaderChords,
                                   bool allowEmacsChords) noexcept {
  if (!node.enabled || !node.isExecutable()) return false;
  if (allowEmacsChords && node.suppressInEmacs) return false;
  const QString ctx = keybindings::KeyBindingTrie::normalizeContext(node.context);
  if (ctx.compare(QStringLiteral("Editor Normal"), Qt::CaseInsensitive) == 0) {
    return allowLeaderChords;
  }
  if (ctx.compare(QStringLiteral("Editor Emacs"), Qt::CaseInsensitive) == 0) {
    return allowEmacsChords;
  }
  return true;
}

bool KeyChordTrie::subtreeHasAllowedLeaf(const keybindings::KeyBindingNode& node,
                                         bool allowLeaderChords,
                                         bool allowEmacsChords) noexcept {
  for (const auto& ch : node.children) {
    if (!ch || !ch->enabled) continue;
    if (nodeLeafAllowed(*ch, allowLeaderChords, allowEmacsChords)) return true;
    if (subtreeHasAllowedLeaf(*ch, allowLeaderChords, allowEmacsChords)) return true;
  }
  return false;
}

KeyChordLeaf KeyChordTrie::leafFromNode(const keybindings::KeyBindingNode& node) {
  KeyChordLeaf leaf;
  leaf.valid = node.isExecutable();
  leaf.isSnippet = node.isSnippet;
  const QString ctx = keybindings::KeyBindingTrie::normalizeContext(node.context);
  leaf.leaderScoped = (ctx.compare(QStringLiteral("Editor Normal"), Qt::CaseInsensitive) == 0);
  leaf.emacsScoped = (ctx.compare(QStringLiteral("Editor Emacs"), Qt::CaseInsensitive) == 0);
  leaf.suppressInEmacs = node.suppressInEmacs;
  leaf.commandId = node.actionId;
  leaf.args = node.actionArgs;
  leaf.snippetPrefix = node.snippetPrefix;
  leaf.title = node.displayName;
  leaf.category = node.description;
  return leaf;
}

QString KeyChordTrie::formatBreadcrumb(const QVector<KeyStroke>& seq) {
  QStringList parts;
  parts.reserve(seq.size());
  for (const auto& ks : seq) parts.append(ks.toDisplayToken());
  return parts.isEmpty() ? QString() : (parts.join(QLatin1Char(' ')) + QStringLiteral(" -"));
}

KeyChordEvalResult KeyChordTrie::evaluate(const QVector<KeyStroke>& seq,
                                          bool allowLeaderChords,
                                          bool allowEmacsChords) const {
  KeyChordEvalResult res;
  if (seq.isEmpty() || !m_bindingTrie.root()) return res;

  const keybindings::KeySequence bseq = toBindingSeq(seq);
  const keybindings::KeyBindingNode* cur = m_bindingTrie.root();
  for (const auto& ks : bseq) {
    const keybindings::KeyBindingNode* matched = nullptr;
    for (const auto& ch : cur->children) {
      if (!ch || !ch->enabled || !ch->stroke.matches(ks, true)) continue;
      if (nodeLeafAllowed(*ch, allowLeaderChords, allowEmacsChords) ||
          subtreeHasAllowedLeaf(*ch, allowLeaderChords, allowEmacsChords)) {
        matched = ch.get();
        break;
      }
    }
    if (!matched) return res;
    cur = matched;
  }

  res.breadcrumb = formatBreadcrumb(seq);
  const bool leafAllowed = nodeLeafAllowed(*cur, allowLeaderChords, allowEmacsChords);
  const bool hasChildren = subtreeHasAllowedLeaf(*cur, allowLeaderChords, allowEmacsChords);

  if (leafAllowed && !hasChildren) {
    res.disposition = KeyChordDisposition::MatchedLeaf;
    res.leaf = leafFromNode(*cur);
    return res;
  }
  if (!hasChildren) return res;

  res.disposition = KeyChordDisposition::PendingPrefix;
  for (const auto& ch : cur->children) {
    if (!ch || !ch->enabled) continue;
    const bool childLeafOk = nodeLeafAllowed(*ch, allowLeaderChords, allowEmacsChords);
    const bool childSubOk = subtreeHasAllowedLeaf(*ch, allowLeaderChords, allowEmacsChords);
    if (!childLeafOk && !childSubOk) continue;

    KeyChordChildEntry entry;
    entry.stroke = KeyStroke::fromBindingKeyStroke(ch->stroke);
    entry.keycap = entry.stroke.toDisplayToken();
    if (childSubOk) {
      entry.isGroup = true;
      entry.label = ch->displayName.isEmpty() ? QStringLiteral("+Group") : ch->displayName;
      entry.category = entry.label;
    } else {
      entry.isGroup = false;
      entry.isSnippet = ch->isSnippet;
      entry.label = ch->displayName;
      entry.category = ch->description;
      entry.commandId = ch->actionId;
      entry.snippetPrefix = ch->snippetPrefix;
    }
    res.children.append(std::move(entry));
  }
  std::stable_sort(res.children.begin(), res.children.end(),
                   [](const KeyChordChildEntry& a, const KeyChordChildEntry& b) {
                     return a.stroke < b.stroke;
                   });
  return res;
}

QVector<KeyChordLeaf> KeyChordTrie::allBoundLeaves() const {
  QVector<KeyChordLeaf> out;
  for (const auto* node : m_bindingTrie.allActionNodes(false)) {
    if (node) out.append(leafFromNode(*node));
  }
  return out;
}

}  // namespace gridlock::core::input
