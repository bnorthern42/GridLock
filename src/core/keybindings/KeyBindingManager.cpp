/**
 * @file KeyBindingManager.cpp
 * @brief Implementation of KeyBindingManager: unified default trie, conflict detection engine,
 *        all 5 ambiguous-prefix policies, ShortcutManager/plugin command catalog, and persistence.
 */

#include "KeyBindingManager.hpp"

#include "../editor/SnippetRegistry.hpp"
#include "../managers/ConfigManager.hpp"
#include "../managers/ShortcutManager.hpp"

#include <QDir>
#include <QFileInfo>
#include <QSet>
#include <QSettings>

#include <algorithm>

namespace gridlock::core::keybindings {
namespace {

struct BuiltinChordCmdMeta {
  const char* id;
  const char* label;
  const char* category;
  const char* description;
  const char* scope;
};

constexpr BuiltinChordCmdMeta kBuiltinChordCommands[] = {
    {"debug.toggle_breakpoint", "Toggle Breakpoint", "Debug & Breakpoints", "Toggle line breakpoint at cursor", "Editor Normal"},
    {"debug.continue", "Continue", "Debug & Breakpoints", "Resume debugger execution", "Global"},
    {"debug.step_over", "Step Over", "Debug & Breakpoints", "Step over the current line", "Global"},
    {"debug.step_into", "Step Into", "Debug & Breakpoints", "Step into the called function", "Global"},
    {"debug.step_out", "Step Out", "Debug & Breakpoints", "Step out of the current frame", "Global"},
    {"debug.run_restart", "Run / Restart", "Debug & Breakpoints", "Start or restart the active debug session", "Global"},
    {"mpi.rank_selector", "Rank Selector", "MPI / HPC", "Focus the MPI rank selector", "Global"},
    {"mpi.collective_queue", "Collective Queue", "MPI / HPC", "Inspect MPI collective message queues", "Global"},
    {"mpi.topology_view", "Topology View", "MPI / HPC", "Open the MPI process topology view", "Global"},
    {"mpi.openmp_stragglers", "OpenMP Stragglers", "MPI / HPC", "Open the OpenMP thread straggler view", "Global"},
    {"code.code_actions", "Code Actions", "Refactor", "Show Quick Fix and code actions at cursor", "Editor"},
    {"code.refactor", "Refactor", "Refactor", "Open contextual refactor actions at cursor", "Editor"},
    {"code.format_document", "Format Document", "Edit & Selection", "Format the active source document", "Editor"},
    {"code.format_selection", "Format Selection", "Edit & Selection", "Format the current editor selection", "Editor"},
    {"code.comment_selection", "Comment Selection", "Edit & Selection", "Toggle line comment on selection", "Editor"},
    {"code.switch_header_source", "Switch Header / Source", "Navigation & Search", "Toggle between header and implementation file", "Editor"},
    {"code.goto_definition", "Go to Definition", "Navigation & Search", "Jump to symbol definition", "Editor"},
    {"snippets.insert_picker", "Insert Snippet Picker", "Edit & Selection", "Open the snippet insertion picker", "Editor"},
    {"editor.snippet.expand", "Expand Snippet", "Edit & Selection", "Expand a configured code snippet", "Editor"},
    {"window.split_vertical", "Vertical Split", "View & Layout", "Split the active editor pane vertically", "Global"},
    {"window.split_horizontal", "Horizontal Split", "View & Layout", "Split the active editor pane horizontally", "Global"},
    {"window.close_pane", "Close Pane", "View & Layout", "Close the active split editor pane", "Global"},
    {"window.only_current", "Only Current Pane", "View & Layout", "Close other split panes", "Global"},
    {"emacs.save_buffer", "Save Buffer", "File & Project", "Save active editor buffer (Emacs C-x C-s)", "Editor Emacs"},
    {"emacs.find_file", "Find File", "File & Project", "Open a file (Emacs C-x C-f)", "Editor Emacs"},
    {"emacs.switch_buffer", "Switch Buffer", "Navigation & Search", "Switch open buffer via Search Everywhere (Emacs C-x b)", "Editor Emacs"},
    {"emacs.kill_buffer", "Kill Buffer", "File & Project", "Close active editor tab (Emacs C-x k)", "Editor Emacs"},
    {"emacs.mark_whole_buffer", "Select All", "Edit & Selection", "Select entire buffer (Emacs C-x h)", "Editor Emacs"},
    {"org.cycle_todo", "Org: Cycle TODO State", "Org", "Cycle the current Org heading TODO keyword forward", "Editor Org"},
    {"org.cycle_todo_backward", "Org: Cycle TODO State (Backward)", "Org", "Cycle the current Org heading TODO keyword backward", "Editor Org"},
    {"org.toggle_checkbox", "Org: Toggle Checkbox", "Org", "Toggle Org checkbox and recalculate ancestor progress cookies", "Editor Org"},
    {"org.align_table", "Org: Align Table", "Org", "Align columns and separators of the Org pipe table at cursor", "Editor Org"},
    {"org.open_link", "Org: Open Link", "Org", "Open internal, local workspace, or safe web Org link at cursor", "Editor Org"},
    {"org.next_heading", "Org: Next Heading", "Org", "Jump to the next Org heading", "Editor Org"},
    {"org.prev_heading", "Org: Previous Heading", "Org", "Jump to the previous Org heading", "Editor Org"},
    {"org.toggle_fold", "Org: Toggle Fold", "Org", "Toggle folding on the current Org heading, drawer, or block", "Editor Org"},
};

KeyStroke pickFreeChildStroke(const KeyBindingNode* parent,
                              const KeyStroke& preferred,
                              const KeyStroke& avoidStroke,
                              bool caseSensitive) {
  auto isTaken = [&](const KeyStroke& candidate) {
    if (!candidate.isValid()) return true;
    if (avoidStroke.isValid() && candidate.matches(avoidStroke, caseSensitive)) return true;
    if (!parent) return false;
    for (const auto& ch : parent->children) {
      if (ch && ch->stroke.matches(candidate, caseSensitive)) return true;
    }
    return false;
  };
  if (preferred.isValid() && !isTaken(preferred)) return preferred;
  const KeyStroke selfRepeat = parent ? parent->stroke : KeyStroke{};
  if (selfRepeat.isValid() && !isTaken(selfRepeat)) return selfRepeat;
  for (int k = Qt::Key_A; k <= Qt::Key_Z; ++k) {
    const KeyStroke cand{k, Qt::NoModifier, false};
    if (!isTaken(cand)) return cand;
  }
  for (int k = Qt::Key_0; k <= Qt::Key_9; ++k) {
    const KeyStroke cand{k, Qt::NoModifier, false};
    if (!isTaken(cand)) return cand;
  }
  return KeyStroke{Qt::Key_Return, Qt::NoModifier, false};
}

}  // namespace

KeyBindingManager& KeyBindingManager::instance() {
  static KeyBindingManager s_instance;
  return s_instance;
}

KeyBindingManager::KeyBindingManager(QObject* parent) : QObject(parent) {
  m_trie = buildDefaultTrie();
  connect(&ShortcutManager::instance(), &ShortcutManager::shortcutsChanged,
          this, &KeyBindingManager::commandsChanged);
}

void KeyBindingManager::setPluginCommandSource(QObject* notifier,
                                               std::function<QVector<CommandDescriptor>()> fetcher) {
  if (m_pluginNotifier && m_pluginNotifier != notifier) {
    disconnect(m_pluginNotifier, nullptr, this, nullptr);
  }
  m_pluginNotifier = notifier;
  m_pluginCommandFetcher = std::move(fetcher);
  emit commandsChanged();
}

void KeyBindingManager::setAdditionalExternalShortcuts(QVector<ExternalShortcutEntry> entries) {
  m_extraExternalShortcuts = std::move(entries);
}

KeyBindingTrie KeyBindingManager::buildDefaultTrie(const QString& leaderNotation,
                                                   const QString& workspaceRoot) {
  KeyBindingTrie trie;
  const KeySequence leader = parseKeySequence(
      leaderNotation.trimmed().isEmpty() ? QStringLiteral("Space") : leaderNotation);
  const KeySequence effLeader =
      leader.empty() ? KeySequence{KeyStroke{Qt::Key_Space, Qt::NoModifier, false}} : leader;

  auto addGroup = [&](const QString& notation, const QString& label, const QString& ctx) {
    const KeySequence seq = parseKeySequence(notation, effLeader);
    if (seq.empty()) return;
    trie.ensurePrefix(seq, seq.size() == 1 ? KeyBindingNodeType::Leader : KeyBindingNodeType::Category,
                      label, ctx, true, true, false);
  };
  auto addAction = [&](const QString& notation, const QString& cmdId, const QString& label,
                       const QString& desc, const QString& ctx, bool suppressInEmacs = false) {
    const KeySequence seq = parseKeySequence(notation, effLeader);
    if (seq.empty()) return;
    KeyBindingNode spec;
    spec.type = KeyBindingNodeType::Action;
    spec.displayName = label;
    spec.description = desc;
    spec.actionId = cmdId;
    spec.context = ctx;
    spec.suppressInEmacs = suppressInEmacs;
    spec.enabled = true;
    trie.insertSequence(seq, spec, true, true);
  };
  auto addSnippet = [&](const QString& notation, const QString& prefix, const QString& label,
                        const QString& ctx) {
    const KeySequence seq = parseKeySequence(notation, effLeader);
    if (seq.empty()) return;
    KeyBindingNode spec;
    spec.type = KeyBindingNodeType::Action;
    spec.displayName = label;
    spec.description = QStringLiteral("+Snippets");
    spec.actionId = QStringLiteral("editor.snippet.expand");
    spec.actionArgs = prefix;
    spec.snippetPrefix = prefix;
    spec.isSnippet = true;
    spec.context = ctx;
    spec.enabled = true;
    trie.insertSequence(seq, spec, true, true);
  };

  // Root Leader (<leader> = Space by default) in Editor Normal mode
  addGroup(QStringLiteral("<leader>"), QStringLiteral("Leader"), QStringLiteral("Editor Normal"));

  // <leader> d (+Debug)
  addGroup(QStringLiteral("<leader> d"), QStringLiteral("+Debug"), QStringLiteral("Editor Normal"));
  addAction(QStringLiteral("<leader> d b"), QStringLiteral("debug.toggle_breakpoint"), QStringLiteral("Toggle Breakpoint"), QStringLiteral("+Debug"), QStringLiteral("Editor Normal"));
  addAction(QStringLiteral("<leader> d c"), QStringLiteral("debug.continue"), QStringLiteral("Continue"), QStringLiteral("+Debug"), QStringLiteral("Editor Normal"));
  addAction(QStringLiteral("<leader> d n"), QStringLiteral("debug.step_over"), QStringLiteral("Step Over"), QStringLiteral("+Debug"), QStringLiteral("Editor Normal"));
  addAction(QStringLiteral("<leader> d s"), QStringLiteral("debug.step_into"), QStringLiteral("Step Into"), QStringLiteral("+Debug"), QStringLiteral("Editor Normal"));
  addAction(QStringLiteral("<leader> d o"), QStringLiteral("debug.step_out"), QStringLiteral("Step Out"), QStringLiteral("+Debug"), QStringLiteral("Editor Normal"));
  addAction(QStringLiteral("<leader> d r"), QStringLiteral("debug.run_restart"), QStringLiteral("Run / Restart"), QStringLiteral("+Debug"), QStringLiteral("Editor Normal"));

  // <leader> m (+MPI)
  addGroup(QStringLiteral("<leader> m"), QStringLiteral("+MPI"), QStringLiteral("Editor Normal"));
  addAction(QStringLiteral("<leader> m r"), QStringLiteral("mpi.rank_selector"), QStringLiteral("Rank Selector"), QStringLiteral("+MPI"), QStringLiteral("Editor Normal"));
  addAction(QStringLiteral("<leader> m q"), QStringLiteral("mpi.collective_queue"), QStringLiteral("Collective Queue"), QStringLiteral("+MPI"), QStringLiteral("Editor Normal"));
  addAction(QStringLiteral("<leader> m t"), QStringLiteral("mpi.topology_view"), QStringLiteral("Topology View"), QStringLiteral("+MPI"), QStringLiteral("Editor Normal"));
  addAction(QStringLiteral("<leader> m s"), QStringLiteral("mpi.openmp_stragglers"), QStringLiteral("OpenMP Stragglers"), QStringLiteral("+MPI"), QStringLiteral("Editor Normal"));

  // <leader> c (+Code)
  addGroup(QStringLiteral("<leader> c"), QStringLiteral("+Code"), QStringLiteral("Editor Normal"));
  addAction(QStringLiteral("<leader> c a"), QStringLiteral("code.code_actions"), QStringLiteral("Code Actions"), QStringLiteral("+Code"), QStringLiteral("Editor Normal"));
  addAction(QStringLiteral("<leader> c r"), QStringLiteral("code.refactor"), QStringLiteral("Refactor"), QStringLiteral("+Code"), QStringLiteral("Editor Normal"));
  addAction(QStringLiteral("<leader> c f"), QStringLiteral("code.format_document"), QStringLiteral("Format Document"), QStringLiteral("+Code"), QStringLiteral("Editor Normal"));
  addAction(QStringLiteral("<leader> c h"), QStringLiteral("code.switch_header_source"), QStringLiteral("Switch Header / Source"), QStringLiteral("+Code"), QStringLiteral("Editor Normal"));
  addAction(QStringLiteral("<leader> c d"), QStringLiteral("code.goto_definition"), QStringLiteral("Go to Definition"), QStringLiteral("+Code"), QStringLiteral("Editor Normal"));

  // <leader> s (+Snippets)
  addGroup(QStringLiteral("<leader> s"), QStringLiteral("+Snippets"), QStringLiteral("Editor Normal"));
  addAction(QStringLiteral("<leader> s i"), QStringLiteral("snippets.insert_picker"), QStringLiteral("Insert Snippet Picker"), QStringLiteral("+Snippets"), QStringLiteral("Editor Normal"));

  auto cleanSnippetTitle = [](const editor::SnippetTemplate& sn) -> QString {
    const QString lbl = sn.label.trimmed();
    const QString pfx = sn.prefix.trimmed();
    if (lbl.isEmpty() || lbl.compare(pfx, Qt::CaseInsensitive) == 0) return pfx;
    return QStringLiteral("%1 (%2)").arg(lbl, pfx);
  };

  QSet<QChar> usedSnippetKeys{QLatin1Char('i')};
  QSet<QString> boundPrefixes;
  const auto resolvedSnippets = editor::SnippetRegistry::allResolvedSnippets(workspaceRoot, false);
  for (const auto& sn : resolvedSnippets) {
    if (!sn.enabled || sn.prefix.trimmed().isEmpty()) continue;
    const QString explicitChord = sn.chord.trimmed();
    if (explicitChord.isEmpty()) continue;
    const bool usesLeader = explicitChord.contains(QStringLiteral("<leader>"), Qt::CaseInsensitive);
    addSnippet(explicitChord, sn.prefix.trimmed(), cleanSnippetTitle(sn),
               usesLeader ? QStringLiteral("Editor Normal") : QStringLiteral("Global"));
    boundPrefixes.insert(sn.prefix.trimmed());
    const QStringList toks = explicitChord.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (toks.size() == 3 && toks[0].compare(QStringLiteral("<leader>"), Qt::CaseInsensitive) == 0 &&
        toks[1].compare(QStringLiteral("s"), Qt::CaseInsensitive) == 0 && toks[2].size() == 1) {
      usedSnippetKeys.insert(toks[2].at(0).toLower());
    }
  }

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
        addSnippet(QStringLiteral("<leader> s %1").arg(prefKey), sn.prefix.trimmed(),
                   cleanSnippetTitle(sn), QStringLiteral("Editor Normal"));
        break;
      }
    }
  }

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
      addSnippet(QStringLiteral("<leader> s %1").arg(chosen), pfx,
                 cleanSnippetTitle(sn), QStringLiteral("Editor Normal"));
    }
  }

  // <leader> w (+Window)
  addGroup(QStringLiteral("<leader> w"), QStringLiteral("+Window"), QStringLiteral("Editor Normal"));
  addAction(QStringLiteral("<leader> w v"), QStringLiteral("window.split_vertical"), QStringLiteral("Vertical Split"), QStringLiteral("+Window"), QStringLiteral("Editor Normal"));
  addAction(QStringLiteral("<leader> w s"), QStringLiteral("window.split_horizontal"), QStringLiteral("Horizontal Split"), QStringLiteral("+Window"), QStringLiteral("Editor Normal"));
  addAction(QStringLiteral("<leader> w c"), QStringLiteral("window.close_pane"), QStringLiteral("Close Pane"), QStringLiteral("+Window"), QStringLiteral("Editor Normal"));
  addAction(QStringLiteral("<leader> w o"), QStringLiteral("window.only_current"), QStringLiteral("Only Current Pane"), QStringLiteral("+Window"), QStringLiteral("Editor Normal"));

  // Global modifier chord: Ctrl+K ... (explicitly suppressed in Editor Emacs so Emacs Ctrl+K kill-line runs)
  addGroup(QStringLiteral("Ctrl+K"), QStringLiteral("+Chord"), QStringLiteral("Global"));
  addAction(QStringLiteral("Ctrl+K Ctrl+F"), QStringLiteral("code.format_selection"), QStringLiteral("Format Selection"), QStringLiteral("+Chord"), QStringLiteral("Global"), true);
  addAction(QStringLiteral("Ctrl+K Ctrl+C"), QStringLiteral("code.comment_selection"), QStringLiteral("Comment Selection"), QStringLiteral("+Chord"), QStringLiteral("Global"), true);

  // Emacs-mode prefix chords: Ctrl+X ... (explicitly scoped to Editor Emacs)
  addGroup(QStringLiteral("Ctrl+X"), QStringLiteral("+Emacs"), QStringLiteral("Global"));
  addAction(QStringLiteral("Ctrl+X Ctrl+S"), QStringLiteral("emacs.save_buffer"), QStringLiteral("Save Buffer"), QStringLiteral("+Emacs"), QStringLiteral("Editor Emacs"));
  addAction(QStringLiteral("Ctrl+X Ctrl+F"), QStringLiteral("emacs.find_file"), QStringLiteral("Find File"), QStringLiteral("+Emacs"), QStringLiteral("Editor Emacs"));
  addAction(QStringLiteral("Ctrl+X b"), QStringLiteral("emacs.switch_buffer"), QStringLiteral("Switch Buffer"), QStringLiteral("+Emacs"), QStringLiteral("Editor Emacs"));
  addAction(QStringLiteral("Ctrl+X k"), QStringLiteral("emacs.kill_buffer"), QStringLiteral("Kill Buffer"), QStringLiteral("+Emacs"), QStringLiteral("Editor Emacs"));
  addAction(QStringLiteral("Ctrl+X h"), QStringLiteral("emacs.mark_whole_buffer"), QStringLiteral("Select All"), QStringLiteral("+Emacs"), QStringLiteral("Editor Emacs"));

  return trie;
}

void KeyBindingManager::setTrie(KeyBindingTrie newTrie, bool persist) {
  m_trie = std::move(newTrie);
  if (persist) {
    (void)saveToDisk();
  }
  emit trieChanged();
}

void KeyBindingManager::resetToDefaults(const QString& leaderNotation,
                                        const QString& workspaceRoot,
                                        bool persist) {
  m_trie = buildDefaultTrie(leaderNotation, workspaceRoot);
  if (persist) {
    (void)saveToDisk();
  }
  emit trieChanged();
}

void KeyBindingManager::setPreferences(const WhichKeyPreferences& prefs, bool persist) {
  const WhichKeyPreferences clean = KeyBindingSerializer::clampPreferences(prefs);
  m_prefs = clean;
  if (persist) {
    (void)saveToDisk();
  }
  emit preferencesChanged();
}

QString KeyBindingManager::resolveConfigDir(const QString& overrideDir) const {
  if (!overrideDir.trimmed().isEmpty()) return overrideDir.trimmed();
  return ConfigManager::configDirectory();
}

bool KeyBindingManager::loadFromDisk(const QString& configDirOverride, QString* outError) {
  const QString cfgDir = resolveConfigDir(configDirOverride);
  const QString configToml = QDir(cfgDir).filePath(QStringLiteral("config.toml"));
  const QString legacyIni = QDir(cfgDir).filePath(QStringLiteral("debugger.conf"));
  const QString kbJson = QDir(cfgDir).filePath(QStringLiteral("keybindings.json"));

  WhichKeyPreferences loadedPrefs;
  QString prefErr;
  const bool prefsOk =
      KeyBindingSerializer::loadPreferencesFromToml(configToml, &loadedPrefs, legacyIni, &prefErr);
  m_prefs = loadedPrefs;
  emit preferencesChanged();

  if (QFileInfo::exists(kbJson)) {
    const auto imported = KeyBindingSerializer::importFromJsonFile(
        kbJson, [this](const QString& id) { return hasCommand(id); });
    if (!imported.ok) {
      if (outError) *outError = imported.errorMessage;
      return false;
    }
    m_trie = imported.trie;
    emit trieChanged();
  } else {
    m_trie = buildDefaultTrie();
    emit trieChanged();
  }

  if (!prefsOk && outError) *outError = prefErr;
  return prefsOk;
}

bool KeyBindingManager::saveToDisk(const QString& configDirOverride, QString* outError) const {
  const QString cfgDir = resolveConfigDir(configDirOverride);
  const QString configToml = QDir(cfgDir).filePath(QStringLiteral("config.toml"));
  const QString kbJson = QDir(cfgDir).filePath(QStringLiteral("keybindings.json"));

  if (!KeyBindingSerializer::savePreferencesToToml(configToml, m_prefs, outError)) {
    return false;
  }
  if (!KeyBindingSerializer::exportToJsonFile(kbJson, m_trie, nullptr, outError)) {
    return false;
  }
  return true;
}

KeyBindingImportResult KeyBindingManager::importHierarchyFile(const QString& filePath,
                                                              bool applyToLive,
                                                              bool persist) {
  KeyBindingImportResult res = KeyBindingSerializer::importFromJsonFile(
      filePath, [this](const QString& id) { return hasCommand(id); });
  if (res.ok && applyToLive) {
    m_trie = res.trie;
    if (res.hasPreferences) {
      m_prefs = res.preferences;
      emit preferencesChanged();
    }
    if (persist) (void)saveToDisk();
    emit trieChanged();
  }
  return res;
}

bool KeyBindingManager::exportHierarchyFile(const QString& filePath,
                                            bool includePreferences,
                                            QString* outError) const {
  return KeyBindingSerializer::exportToJsonFile(
      filePath, m_trie, includePreferences ? &m_prefs : nullptr, outError);
}

QVector<CommandDescriptor> KeyBindingManager::availableCommands(const QString& searchFilter) const {
  QVector<CommandDescriptor> out;
  QSet<QString> seen;

  // 1. Live ShortcutManager actions (menu + chord bindings + registered plugin actions).
  for (const auto& b : ShortcutManager::instance().registeredBindings()) {
    if (b.id.trimmed().isEmpty() || seen.contains(b.id)) continue;
    seen.insert(b.id);
    CommandDescriptor d;
    d.id = b.id;
    d.label = b.label.isEmpty() ? b.id : b.label;
    d.category = b.category.isEmpty() ? QStringLiteral("General") : b.category;
    d.scope = KeyBindingTrie::normalizeContext(b.scope);
    d.source = b.isPluginAction ? QStringLiteral("Plugin") : QStringLiteral("Built-in");
    d.isPlugin = b.isPluginAction;
    out.append(std::move(d));
  }

  // 2. Built-in KeyChordDispatcher commands (ensuring full catalog even before MainWindow exists).
  for (const auto& c : kBuiltinChordCommands) {
    const QString id = QString::fromLatin1(c.id);
    if (seen.contains(id)) continue;
    seen.insert(id);
    CommandDescriptor d;
    d.id = id;
    d.label = QString::fromLatin1(c.label);
    d.category = QString::fromLatin1(c.category);
    d.description = QString::fromLatin1(c.description);
    d.scope = QString::fromLatin1(c.scope);
    d.source = QStringLiteral("Built-in");
    d.isPlugin = false;
    out.append(std::move(d));
  }

  // 3. Live C99 / Lua plugin commands from attached CommandRegistry source.
  if (m_pluginCommandFetcher) {
    for (const auto& pc : m_pluginCommandFetcher()) {
      if (pc.id.trimmed().isEmpty() || seen.contains(pc.id)) continue;
      seen.insert(pc.id);
      out.append(pc);
    }
  }

  const QString q = searchFilter.trimmed().toLower();
  if (!q.isEmpty()) {
    QVector<CommandDescriptor> filtered;
    for (const auto& d : out) {
      if (d.id.toLower().contains(q) || d.label.toLower().contains(q) ||
          d.category.toLower().contains(q) || d.description.toLower().contains(q) ||
          d.source.toLower().contains(q)) {
        filtered.append(d);
      }
    }
    out = std::move(filtered);
  }

  std::stable_sort(out.begin(), out.end(), [](const CommandDescriptor& a, const CommandDescriptor& b) {
    const int catCmp = a.category.compare(b.category, Qt::CaseInsensitive);
    if (catCmp != 0) return catCmp < 0;
    return a.label.compare(b.label, Qt::CaseInsensitive) < 0;
  });
  return out;
}

bool KeyBindingManager::hasCommand(const QString& actionId) const {
  const QString id = actionId.trimmed();
  if (id.isEmpty()) return false;
  if (ShortcutManager::instance().hasAction(id)) return true;
  for (const auto& c : kBuiltinChordCommands) {
    if (id == QLatin1String(c.id)) return true;
  }
  if (m_pluginCommandFetcher) {
    for (const auto& pc : m_pluginCommandFetcher()) {
      if (pc.id.trimmed() == id) return true;
    }
  }
  return false;
}

QVector<ExternalShortcutEntry> KeyBindingManager::collectExternalShortcuts() const {
  QVector<ExternalShortcutEntry> out = m_extraExternalShortcuts;
  for (const auto& b : ShortcutManager::instance().registeredBindings()) {
    if (b.currentShortcut.isEmpty()) continue;
    const KeySequence seq = keySequenceFromQKeySequence(b.currentShortcut);
    if (seq.empty()) continue;
    ExternalShortcutEntry e;
    e.actionId = b.id;
    e.label = b.label.isEmpty() ? b.id : b.label;
    e.scope = KeyBindingTrie::normalizeContext(b.scope);
    e.sequence = seq;
    out.append(std::move(e));
  }
  return out;
}

ConflictReport KeyBindingManager::checkConflict(const KeySequence& seq,
                                                const QString& context,
                                                const QString& excludeNodeId,
                                                const KeyBindingTrie* trieOverride,
                                                const WhichKeyPreferences* prefsOverride) const {
  ConflictReport rep;
  const KeyBindingTrie& activeTrie = trieOverride ? *trieOverride : m_trie;
  const WhichKeyPreferences& prefs = prefsOverride ? *prefsOverride : m_prefs;
  const bool cs = prefs.caseSensitiveKeybindings;
  const QString normCtx = KeyBindingTrie::normalizeContext(context);

  if (seq.empty()) {
    rep.kind = ConflictKind::InvalidSequence;
    rep.message = QStringLiteral("Key sequence cannot be empty.");
    return rep;
  }
  for (const auto& ks : seq) {
    if (!ks.isValid()) {
      rep.kind = ConflictKind::InvalidSequence;
      rep.message = QStringLiteral("Key sequence contains an invalid keystroke.");
      return rep;
    }
  }
  if (seq.front().isModifierOnly && !prefs.allowModifierOnlyLeaders) {
    rep.kind = ConflictKind::ModifierOnlyLeaderDisabled;
    rep.message = QStringLiteral("Modifier-only leader '%1' is disabled in Which-Key preferences.")
                      .arg(seq.front().toDisplayString(cs));
    return rep;
  }
  if (!prefs.allowMultipleLeaders) {
    const auto roots = activeTrie.rootNodes();
    if (!roots.empty()) {
      bool matchesExistingRoot = false;
      for (const auto* r : roots) {
        if (r && r->stroke.matches(seq.front(), cs)) {
          matchesExistingRoot = true;
          break;
        }
      }
      if (!matchesExistingRoot) {
        rep.kind = ConflictKind::MultipleLeadersDisabled;
        rep.message = QStringLiteral("Multiple leader keys are disabled; existing leader is '%1'.")
                          .arg(roots.front()->stroke.toDisplayString(cs));
        rep.conflictingNodeId = roots.front()->id;
        rep.conflictingSequence = roots.front()->fullSequence();
        return rep;
      }
    }
  }

  if (!prefs.conflictDetection) {
    return rep;
  }

  auto contextsConflict = [&](const QString& otherCtx) {
    if (!prefs.allowContextSpecificBindings) return true;
    return KeyBindingTrie::contextsOverlap(normCtx, otherCtx);
  };

  // Check against all existing executable nodes in the trie.
  for (const KeyBindingNode* node : activeTrie.allActionNodes(false)) {
    if (!node || (!excludeNodeId.isEmpty() && node->id == excludeNodeId)) continue;
    if (!contextsConflict(node->context)) continue;
    const KeySequence existingSeq = node->fullSequence();
    if (existingSeq.empty()) continue;

    if (keySequencesEqual(existingSeq, seq, cs)) {
      rep.kind = ConflictKind::Duplicate;
      rep.conflictingNodeId = node->id;
      rep.conflictingActionId = node->actionId;
      rep.conflictingDisplayName = node->displayName;
      rep.conflictingSequence = existingSeq;
      rep.message = QStringLiteral("Duplicate binding: '%1' is already assigned to '%2' (%3).")
                        .arg(formatKeySequenceDisplay(seq, cs), node->displayName, node->context);
      return rep;
    }
    if (keySequenceStartsWith(seq, existingSeq, cs) || keySequenceStartsWith(existingSeq, seq, cs)) {
      rep.kind = ConflictKind::AmbiguousPrefix;
      rep.conflictingNodeId = node->id;
      rep.conflictingActionId = node->actionId;
      rep.conflictingDisplayName = node->displayName;
      rep.conflictingSequence = existingSeq;
      rep.message = QStringLiteral("Ambiguous prefix: '%1' conflicts with '%2' (%3).")
                        .arg(formatKeySequenceDisplay(seq, cs),
                             formatKeySequenceDisplay(existingSeq, cs),
                             node->displayName);
      return rep;
    }
  }

  // Check against existing ShortcutManager / external single-key and chord shortcuts.
  for (const auto& ext : collectExternalShortcuts()) {
    if (ext.sequence.empty()) continue;
    if (!contextsConflict(ext.scope)) continue;
    if (keySequencesEqual(ext.sequence, seq, cs) ||
        keySequenceStartsWith(seq, ext.sequence, cs) ||
        keySequenceStartsWith(ext.sequence, seq, cs)) {
      rep.kind = ConflictKind::ExistingShortcutConflict;
      rep.conflictingActionId = ext.actionId;
      rep.conflictingDisplayName = ext.label;
      rep.conflictingSequence = ext.sequence;
      rep.message = QStringLiteral("Conflicts with existing shortcut '%1' (%2).")
                        .arg(formatKeySequenceDisplay(ext.sequence, cs), ext.label);
      return rep;
    }
  }

  return rep;
}

RegisterBindingResult KeyBindingManager::registerBindingWithPolicy(
    const KeySequence& seq,
    const KeyBindingNode& spec,
    AmbiguousPrefixPolicy policy,
    KeyBindingTrie* targetTrie,
    const KeyStroke& reassignedChildStroke,
    const WhichKeyPreferences* prefsOverride) {
  RegisterBindingResult res;
  const bool mutatingLive = (targetTrie == nullptr);
  KeyBindingTrie& trie = mutatingLive ? m_trie : *targetTrie;
  const WhichKeyPreferences& prefs = prefsOverride ? *prefsOverride : m_prefs;
  const bool cs = prefs.caseSensitiveKeybindings;
  const bool allowCtx = prefs.allowContextSpecificBindings;

  res.conflict = checkConflict(seq, spec.context, spec.id, &trie, &prefs);
  if (res.conflict.kind == ConflictKind::InvalidSequence ||
      res.conflict.kind == ConflictKind::ModifierOnlyLeaderDisabled ||
      res.conflict.kind == ConflictKind::MultipleLeadersDisabled) {
    res.message = res.conflict.message;
    return res;
  }

  if (res.conflict.kind == ConflictKind::Duplicate ||
      res.conflict.kind == ConflictKind::ExistingShortcutConflict) {
    if (policy == AmbiguousPrefixPolicy::ReplaceExisting &&
        res.conflict.kind == ConflictKind::Duplicate &&
        !res.conflict.conflictingNodeId.isEmpty()) {
      trie.removeNode(res.conflict.conflictingNodeId, false);
    } else {
      res.message = res.conflict.message;
      return res;
    }
  } else if (res.conflict.kind == ConflictKind::AmbiguousPrefix) {
    KeyBindingNode* conflictNode = trie.findById(res.conflict.conflictingNodeId);
    switch (policy) {
      case AmbiguousPrefixPolicy::CancelRegistration:
        res.message = res.conflict.message;
        return res;

      case AmbiguousPrefixPolicy::ReplaceExisting:
        if (conflictNode) {
          // If the conflicting node is a shorter action prefix, strip its action and convert to category.
          if (res.conflict.conflictingSequence.size() < seq.size()) {
            conflictNode->type = conflictNode->parent == trie.root() ? KeyBindingNodeType::Leader
                                                                     : KeyBindingNodeType::Category;
            conflictNode->actionId.clear();
            conflictNode->actionArgs.clear();
            conflictNode->snippetPrefix.clear();
            conflictNode->isSnippet = false;
          } else {
            // Conflicting node is a deeper descendant: remove entire subtree at seq.
            if (KeyBindingNode* prefixNode = trie.findNode(seq, spec.context, cs)) {
              trie.removeNode(prefixNode->id, false);
            } else {
              trie.removeNode(conflictNode->id, true);
            }
          }
        }
        break;

      case AmbiguousPrefixPolicy::ConvertToCategoryAndReassign:
        if (conflictNode && res.conflict.conflictingSequence.size() < seq.size()) {
          // Save the existing action and demote conflictNode to Category, then move the action under a child stroke.
          std::unique_ptr<KeyBindingNode> displaced = conflictNode->deepClone(nullptr);
          displaced->id.clear();
          displaced->children.clear();
          displaced->type = KeyBindingNodeType::Action;

          conflictNode->type = conflictNode->parent == trie.root() ? KeyBindingNodeType::Leader
                                                                   : KeyBindingNodeType::Category;
          conflictNode->actionId.clear();
          conflictNode->actionArgs.clear();
          conflictNode->snippetPrefix.clear();
          conflictNode->isSnippet = false;
          conflictNode->autoGenerated = false;

          const KeyStroke nextStepOfNew = seq[res.conflict.conflictingSequence.size()];
          const KeyStroke chosenChild =
              pickFreeChildStroke(conflictNode, reassignedChildStroke, nextStepOfNew, cs);
          KeySequence reassignedSeq = res.conflict.conflictingSequence;
          reassignedSeq.push_back(chosenChild);
          res.reassignedNode = trie.insertSequence(reassignedSeq, *displaced, cs, allowCtx);
        } else if (conflictNode) {
          // New binding is shorter than existing descendant(s): place new binding under a child stroke of the prefix category.
          KeyBindingNode* prefixNode = trie.findNode(seq, QString(), cs);
          const KeyStroke chosenChild =
              pickFreeChildStroke(prefixNode, reassignedChildStroke, KeyStroke{}, cs);
          KeySequence adjustedSeq = seq;
          adjustedSeq.push_back(chosenChild);
          QString err;
          res.node = trie.insertSequence(adjustedSeq, spec, cs, allowCtx, &err);
          res.applied = (res.node != nullptr);
          res.message = res.applied ? QStringLiteral("Reassigned shorter action under prefix category.") : err;
          if (res.applied && mutatingLive) emit trieChanged();
          return res;
        }
        break;

      case AmbiguousPrefixPolicy::ExecuteOnTimeout:
      case AmbiguousPrefixPolicy::ExecuteOnEnter:
        // Allow both the shorter Action AND deeper child branch to coexist;
        // KeyBindingTrie::resolve() will report KeySequenceMatchKind::Ambiguous on the prefix node.
        break;
    }
  }

  QString insertErr;
  res.node = trie.insertSequence(seq, spec, cs, allowCtx, &insertErr);
  res.applied = (res.node != nullptr);
  res.message = res.applied ? QString() : insertErr;
  if (res.applied && mutatingLive) {
    emit trieChanged();
  }
  return res;
}

}  // namespace gridlock::core::keybindings
