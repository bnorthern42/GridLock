/**
 * @file KeyChordTrie.cpp
 * @brief Implementation of `KeyStroke` normalization and `KeyChordTrie` multi-stroke resolution.
 */

#include "KeyChordTrie.hpp"

#include "../editor/SnippetRegistry.hpp"

#include <QSet>
#include <QStringList>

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
        if (QChar::isUpper(ch) && (mods & KeyStroke::kModShift) == 0u) {
          // Canonicalize `Ctrl+K` to lowercase `'k'` + `kModCtrl` unless `Shift` was explicit.
        }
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
    // Strip redundant Shift on printable non-letter symbols (e.g. `+`, `:`, `?`) when no Ctrl/Alt.
    if ((mods & (KeyStroke::kModCtrl | KeyStroke::kModAlt)) == 0u) {
      mods &= ~KeyStroke::kModShift;
    }
    out->key = (ch == u' ') ? static_cast<int>(Qt::Key_Space) : static_cast<int>(ch);
    out->modifiers = mods;
    return true;
  }
  return false;
}

}  // namespace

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

  // Keep `Tab` / `Backtab` distinct from `Ctrl+I`.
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
    // Fallback for concatenated Vim characters like `<leader>db`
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
  m_root.children.clear();
  m_root.groupLabel.clear();
  m_root.leaf = {};
}

void KeyChordTrie::setLeaderNotation(const QString& leaderNotation) {
  const auto parsed =
      KeyStroke::parseSequence(leaderNotation, {KeyStroke{Qt::Key_Space, 0u}});
  m_leaderStrokes = parsed.isEmpty() ? QVector<KeyStroke>{KeyStroke{Qt::Key_Space, 0u}} : parsed;
}

KeyChordTrie::Node* KeyChordTrie::ensurePath(const QVector<KeyStroke>& seq) {
  if (seq.isEmpty()) return nullptr;
  Node* cur = &m_root;
  for (const KeyStroke& ks : seq) {
    auto& next = cur->children[ks];
    if (!next) next = std::make_unique<Node>();
    cur = next.get();
  }
  return cur;
}

const KeyChordTrie::Node* KeyChordTrie::findPath(const QVector<KeyStroke>& seq) const {
  if (seq.isEmpty()) return nullptr;
  const Node* cur = &m_root;
  for (const KeyStroke& ks : seq) {
    const auto it = cur->children.find(ks);
    if (it == cur->children.end()) return nullptr;
    cur = it->second.get();
  }
  return cur;
}

void KeyChordTrie::registerGroup(const QString& prefixNotation,
                                 const QString& groupLabel,
                                 bool leaderScoped,
                                 bool emacsScoped) {
  const bool usesLeader =
      leaderScoped || prefixNotation.contains(QStringLiteral("<leader>"), Qt::CaseInsensitive);
  const auto seq = KeyStroke::parseSequence(prefixNotation, m_leaderStrokes);
  if (Node* n = ensurePath(seq)) {
    n->groupLabel = groupLabel.trimmed();
    n->groupLeaderScoped = usesLeader;
    n->groupEmacsScoped = emacsScoped;
  }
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
  const auto seq = KeyStroke::parseSequence(chordNotation, m_leaderStrokes);
  if (Node* n = ensurePath(seq)) {
    n->leaf.valid = true;
    n->leaf.isSnippet = false;
    n->leaf.leaderScoped = usesLeader;
    n->leaf.emacsScoped = emacsScoped;
    n->leaf.suppressInEmacs = suppressInEmacs;
    n->leaf.commandId = commandId.trimmed();
    n->leaf.args = args;
    n->leaf.snippetPrefix.clear();
    n->leaf.title = title.trimmed().isEmpty() ? commandId.trimmed() : title.trimmed();
    n->leaf.category = category.trimmed();
  }
}

void KeyChordTrie::bindSnippet(const QString& chordNotation,
                               const QString& snippetPrefix,
                               const QString& title,
                               bool leaderScoped) {
  const bool usesLeader =
      leaderScoped || chordNotation.contains(QStringLiteral("<leader>"), Qt::CaseInsensitive);
  const auto seq = KeyStroke::parseSequence(chordNotation, m_leaderStrokes);
  if (Node* n = ensurePath(seq)) {
    n->leaf.valid = true;
    n->leaf.isSnippet = true;
    n->leaf.leaderScoped = usesLeader;
    n->leaf.commandId = QStringLiteral("editor.snippet.expand");
    n->leaf.args = snippetPrefix.trimmed();
    n->leaf.snippetPrefix = snippetPrefix.trimmed();
    n->leaf.title = title.trimmed().isEmpty() ? snippetPrefix.trimmed() : title.trimmed();
    n->leaf.category = QStringLiteral("+Snippets");
  }
}

void KeyChordTrie::populateDefaults(const QString& leaderNotation, const QString& workspaceRoot) {
  clear();
  setLeaderNotation(leaderNotation);

  // <leader> d (+Debug)
  registerGroup(QStringLiteral("<leader> d"), QStringLiteral("+Debug"), true);
  bindCommand(QStringLiteral("<leader> d b"), QStringLiteral("debug.toggle_breakpoint"),
              QStringLiteral("Toggle Breakpoint"), QStringLiteral("+Debug"), {}, true);
  bindCommand(QStringLiteral("<leader> d c"), QStringLiteral("debug.continue"),
              QStringLiteral("Continue"), QStringLiteral("+Debug"), {}, true);
  bindCommand(QStringLiteral("<leader> d n"), QStringLiteral("debug.step_over"),
              QStringLiteral("Step Over"), QStringLiteral("+Debug"), {}, true);
  bindCommand(QStringLiteral("<leader> d s"), QStringLiteral("debug.step_into"),
              QStringLiteral("Step Into"), QStringLiteral("+Debug"), {}, true);
  bindCommand(QStringLiteral("<leader> d o"), QStringLiteral("debug.step_out"),
              QStringLiteral("Step Out"), QStringLiteral("+Debug"), {}, true);
  bindCommand(QStringLiteral("<leader> d r"), QStringLiteral("debug.run_restart"),
              QStringLiteral("Run / Restart"), QStringLiteral("+Debug"), {}, true);

  // <leader> m (+MPI)
  registerGroup(QStringLiteral("<leader> m"), QStringLiteral("+MPI"), true);
  bindCommand(QStringLiteral("<leader> m r"), QStringLiteral("mpi.rank_selector"),
              QStringLiteral("Rank Selector"), QStringLiteral("+MPI"), {}, true);
  bindCommand(QStringLiteral("<leader> m q"), QStringLiteral("mpi.collective_queue"),
              QStringLiteral("Collective Queue"), QStringLiteral("+MPI"), {}, true);
  bindCommand(QStringLiteral("<leader> m t"), QStringLiteral("mpi.topology_view"),
              QStringLiteral("Topology View"), QStringLiteral("+MPI"), {}, true);
  bindCommand(QStringLiteral("<leader> m s"), QStringLiteral("mpi.openmp_stragglers"),
              QStringLiteral("OpenMP Stragglers"), QStringLiteral("+MPI"), {}, true);

  // <leader> c (+Code)
  registerGroup(QStringLiteral("<leader> c"), QStringLiteral("+Code"), true);
  bindCommand(QStringLiteral("<leader> c a"), QStringLiteral("code.code_actions"),
              QStringLiteral("Code Actions"), QStringLiteral("+Code"), {}, true);
  bindCommand(QStringLiteral("<leader> c r"), QStringLiteral("code.refactor"),
              QStringLiteral("Refactor"), QStringLiteral("+Code"), {}, true);
  bindCommand(QStringLiteral("<leader> c f"), QStringLiteral("code.format_document"),
              QStringLiteral("Format Document"), QStringLiteral("+Code"), {}, true);
  bindCommand(QStringLiteral("<leader> c h"), QStringLiteral("code.switch_header_source"),
              QStringLiteral("Switch Header / Source"), QStringLiteral("+Code"), {}, true);
  bindCommand(QStringLiteral("<leader> c d"), QStringLiteral("code.goto_definition"),
              QStringLiteral("Go to Definition"), QStringLiteral("+Code"), {}, true);

  // <leader> s (+Snippets): clean labels (no "Expand " prefix) across all enabled snippets
  registerGroup(QStringLiteral("<leader> s"), QStringLiteral("+Snippets"), true);
  bindCommand(QStringLiteral("<leader> s i"), QStringLiteral("snippets.insert_picker"),
              QStringLiteral("Insert Snippet Picker"), QStringLiteral("+Snippets"), {}, true);

  auto cleanSnippetTitle = [](const editor::SnippetTemplate& sn) -> QString {
    const QString lbl = sn.label.trimmed();
    const QString pfx = sn.prefix.trimmed();
    if (lbl.isEmpty() || lbl.compare(pfx, Qt::CaseInsensitive) == 0) return pfx;
    return QStringLiteral("%1 (%2)").arg(lbl, pfx);
  };

  QSet<QChar> usedSnippetKeys{QLatin1Char('i')};
  QSet<QString> boundPrefixes;
  const auto resolvedSnippets = editor::SnippetRegistry::allResolvedSnippets(workspaceRoot, false);

  // Pass 1: honor explicit `chord = "..."` bindings from snippets.toml
  for (const auto& sn : resolvedSnippets) {
    if (!sn.enabled || sn.prefix.trimmed().isEmpty()) continue;
    const QString explicitChord = sn.chord.trimmed();
    if (explicitChord.isEmpty()) continue;
    bindSnippet(explicitChord, sn.prefix, cleanSnippetTitle(sn),
                explicitChord.contains(QStringLiteral("<leader>"), Qt::CaseInsensitive));
    boundPrefixes.insert(sn.prefix.trimmed());
    const QStringList toks = explicitChord.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (toks.size() == 3 && toks[0].compare(QStringLiteral("<leader>"), Qt::CaseInsensitive) == 0 &&
        toks[1].compare(QStringLiteral("s"), Qt::CaseInsensitive) == 0 && toks[2].size() == 1) {
      usedSnippetKeys.insert(toks[2].at(0).toLower());
    }
  }

  // Pass 2: reserve ergonomic defaults for core starter prefixes when present & unassigned
  static const std::pair<QLatin1StringView, QChar> kPreferredKeys[] = {
      {QLatin1StringView("mpi_init"), QLatin1Char('m')},
      {QLatin1StringView("omp_par"), QLatin1Char('o')},
      {QLatin1StringView("class"), QLatin1Char('c')},
      {QLatin1StringView("fori"), QLatin1Char('f')},
  };
  for (const auto& [prefPrefix, prefKey] : kPreferredKeys) {
    if (usedSnippetKeys.contains(prefKey)) continue;
    for (const auto& sn : resolvedSnippets) {
      if (!sn.enabled || boundPrefixes.contains(sn.prefix.trimmed())) continue;
      if (sn.prefix.trimmed() == prefPrefix) {
        usedSnippetKeys.insert(prefKey);
        boundPrefixes.insert(sn.prefix.trimmed());
        bindSnippet(QStringLiteral("<leader> s %1").arg(prefKey), sn.prefix, cleanSnippetTitle(sn),
                    true);
        break;
      }
    }
  }

  // Pass 3: deterministic single-key assignment for every remaining enabled snippet
  static const QString kFallbackKeys = QStringLiteral("0123456789abcdefghjklmnopqrstuvwxyz");
  for (const auto& sn : resolvedSnippets) {
    const QString pfx = sn.prefix.trimmed();
    if (!sn.enabled || pfx.isEmpty() || boundPrefixes.contains(pfx)) continue;
    QChar chosen;
    for (const QChar ch : pfx.toLower()) {
      if (ch.isLetterOrNumber() && !usedSnippetKeys.contains(ch)) {
        chosen = ch;
        break;
      }
    }
    if (chosen.isNull()) {
      for (const QChar ch : kFallbackKeys) {
        if (!usedSnippetKeys.contains(ch)) {
          chosen = ch;
          break;
        }
      }
    }
    if (!chosen.isNull()) {
      usedSnippetKeys.insert(chosen);
      boundPrefixes.insert(pfx);
      bindSnippet(QStringLiteral("<leader> s %1").arg(chosen), pfx, cleanSnippetTitle(sn), true);
    }
  }

  // <leader> w (+Window)
  registerGroup(QStringLiteral("<leader> w"), QStringLiteral("+Window"), true);
  bindCommand(QStringLiteral("<leader> w v"), QStringLiteral("window.split_vertical"),
              QStringLiteral("Vertical Split"), QStringLiteral("+Window"), {}, true);
  bindCommand(QStringLiteral("<leader> w s"), QStringLiteral("window.split_horizontal"),
              QStringLiteral("Horizontal Split"), QStringLiteral("+Window"), {}, true);
  bindCommand(QStringLiteral("<leader> w c"), QStringLiteral("window.close_pane"),
              QStringLiteral("Close Pane"), QStringLiteral("+Window"), {}, true);
  bindCommand(QStringLiteral("<leader> w o"), QStringLiteral("window.only_current"),
              QStringLiteral("Only Current Pane"), QStringLiteral("+Window"), {}, true);

  // Global modifier chord: Ctrl+K ... (suppressed when Emacs mode is active so Ctrl+K runs kill-line)
  registerGroup(QStringLiteral("Ctrl+K"), QStringLiteral("+Chord"), false);
  bindCommand(QStringLiteral("Ctrl+K Ctrl+F"), QStringLiteral("code.format_selection"),
              QStringLiteral("Format Selection"), QStringLiteral("+Chord"), {}, false, false, true);
  bindCommand(QStringLiteral("Ctrl+K Ctrl+C"), QStringLiteral("code.comment_selection"),
              QStringLiteral("Comment Selection"), QStringLiteral("+Chord"), {}, false, false, true);

  // Emacs-mode prefix chords: Ctrl+X ... (active only when Emacs editing mode is enabled)
  registerGroup(QStringLiteral("Ctrl+X"), QStringLiteral("+Emacs"), false, true);
  bindCommand(QStringLiteral("Ctrl+X Ctrl+S"), QStringLiteral("emacs.save_buffer"),
              QStringLiteral("Save Buffer"), QStringLiteral("+Emacs"), {}, false, true);
  bindCommand(QStringLiteral("Ctrl+X Ctrl+F"), QStringLiteral("emacs.find_file"),
              QStringLiteral("Find File"), QStringLiteral("+Emacs"), {}, false, true);
  bindCommand(QStringLiteral("Ctrl+X b"), QStringLiteral("emacs.switch_buffer"),
              QStringLiteral("Switch Buffer"), QStringLiteral("+Emacs"), {}, false, true);
  bindCommand(QStringLiteral("Ctrl+X k"), QStringLiteral("emacs.kill_buffer"),
              QStringLiteral("Kill Buffer"), QStringLiteral("+Emacs"), {}, false, true);
  bindCommand(QStringLiteral("Ctrl+X h"), QStringLiteral("emacs.mark_whole_buffer"),
              QStringLiteral("Select All"), QStringLiteral("+Emacs"), {}, false, true);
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

bool KeyChordTrie::subtreeHasAllowedLeaf(const Node& node,
                                         bool allowLeaderChords,
                                         bool allowEmacsChords) {
  for (const auto& [ks, child] : node.children) {
    (void)ks;
    if (child->leaf.valid && (allowLeaderChords || !child->leaf.leaderScoped) &&
        (allowEmacsChords || !child->leaf.emacsScoped) &&
        (!allowEmacsChords || !child->leaf.suppressInEmacs)) {
      return true;
    }
    if (subtreeHasAllowedLeaf(*child, allowLeaderChords, allowEmacsChords)) return true;
  }
  return false;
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
  if (seq.isEmpty()) return res;

  // Reject `<leader>`-initiated sequences immediately when not in Normal/Visual mode.
  if (!allowLeaderChords && !m_leaderStrokes.isEmpty() &&
      seq.size() >= 1 && seq.first() == m_leaderStrokes.first()) {
    bool matchesNonLeaderRoot = false;
    if (const auto rootIt = m_root.children.find(seq.first()); rootIt != m_root.children.end()) {
      if ((rootIt->second->leaf.valid && !rootIt->second->leaf.leaderScoped &&
           (allowEmacsChords || !rootIt->second->leaf.emacsScoped) &&
           (!allowEmacsChords || !rootIt->second->leaf.suppressInEmacs)) ||
          subtreeHasAllowedLeaf(*rootIt->second, false, allowEmacsChords)) {
        matchesNonLeaderRoot = true;
      }
    }
    if (!matchesNonLeaderRoot) return res;
  }

  const Node* node = findPath(seq);
  if (!node) return res;

  res.breadcrumb = formatBreadcrumb(seq);
  const bool leafAllowed = node->leaf.valid &&
                           (allowLeaderChords || !node->leaf.leaderScoped) &&
                           (allowEmacsChords || !node->leaf.emacsScoped) &&
                           (!allowEmacsChords || !node->leaf.suppressInEmacs);
  const bool hasChildren = subtreeHasAllowedLeaf(*node, allowLeaderChords, allowEmacsChords);

  if (leafAllowed && !hasChildren) {
    res.disposition = KeyChordDisposition::MatchedLeaf;
    res.leaf = node->leaf;
    return res;
  }

  if (!hasChildren) return res;

  res.disposition = KeyChordDisposition::PendingPrefix;
  for (const auto& [ks, child] : node->children) {
    const bool childLeafOk = child->leaf.valid &&
                             (allowLeaderChords || !child->leaf.leaderScoped) &&
                             (allowEmacsChords || !child->leaf.emacsScoped) &&
                             (!allowEmacsChords || !child->leaf.suppressInEmacs);
    const bool childSubtreeOk = subtreeHasAllowedLeaf(*child, allowLeaderChords, allowEmacsChords);
    if (!childLeafOk && !childSubtreeOk) continue;

    KeyChordChildEntry entry;
    entry.stroke = ks;
    entry.keycap = ks.toDisplayToken();
    if (childSubtreeOk) {
      entry.isGroup = true;
      entry.label = child->groupLabel.isEmpty() ? QStringLiteral("+Group") : child->groupLabel;
      entry.category = entry.label;
    } else {
      entry.isGroup = false;
      entry.isSnippet = child->leaf.isSnippet;
      entry.label = child->leaf.title;
      entry.category = child->leaf.category;
      entry.commandId = child->leaf.commandId;
      entry.snippetPrefix = child->leaf.snippetPrefix;
    }
    res.children.append(std::move(entry));
  }
  return res;
}

QVector<KeyChordLeaf> KeyChordTrie::allBoundLeaves() const {
  QVector<KeyChordLeaf> out;
  auto walk = [&](auto&& self, const Node& node) -> void {
    if (node.leaf.valid) out.append(node.leaf);
    for (const auto& [ks, child] : node.children) {
      (void)ks;
      if (child) self(self, *child);
    }
  };
  walk(walk, m_root);
  return out;
}

}  // namespace gridlock::core::input
