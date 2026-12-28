/**
 * @file test_keybinding_trie_manager.cpp
 * @brief Comprehensive core tests for KeyStroke, KeyBindingTrie, KeyBindingManager,
 *        KeyChordTrie unification, conflict engine, all 15 Which-Key preferences,
 *        bounded JSON import/export, and CommandRegistry integration.
 */

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/input/KeyChordTrie.hpp"
#include "core/keybindings/KeyBindingManager.hpp"
#include "core/keybindings/KeyBindingSerializer.hpp"
#include "core/keybindings/KeyBindingTrie.hpp"
#include "core/keybindings/KeyStroke.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ShortcutManager.hpp"
#include "core/plugins/keymaps/CommandRegistry.hpp"

#include <toml++/toml.hpp>

using namespace gridlock::core;
using namespace gridlock::core::keybindings;

namespace {

int dummyPluginCmdCallback(void*, const char*, const char*) { return GRIDLOCK_OK; }

KeyBindingNode makeAction(const QString& actionId,
                          const QString& label,
                          const QString& ctx = QStringLiteral("Global")) {
  KeyBindingNode n;
  n.type = KeyBindingNodeType::Action;
  n.actionId = actionId;
  n.displayName = label;
  n.context = ctx;
  n.enabled = true;
  return n;
}

}  // namespace

class TestKeyBindingTrieManager : public QObject {
  Q_OBJECT

 private:
  QTemporaryDir m_cfgDir;

 private slots:
  void initTestCase() {
    QVERIFY(m_cfgDir.isValid());
    ConfigManager::s_configDirOverride() = m_cfgDir.path();
  }

  void cleanupTestCase() {
    ConfigManager::s_configDirOverride().clear();
  }

  void testKeyStrokeAndArbitraryDepthKeySequence() {
    // 1. Single key (F5)
    bool ok = false;
    const KeyStroke f5 = KeyStroke::fromPortableString(QStringLiteral("F5"), &ok);
    QVERIFY(ok && f5.isValid() && !f5.isModifierOnly);
    QCOMPARE(f5.key, static_cast<int>(Qt::Key_F5));
    QCOMPARE(f5.toPortableString(), QStringLiteral("F5"));

    // 2. Modifier chord (Ctrl+Shift+B)
    const KeyStroke csb = KeyStroke::fromPortableString(QStringLiteral("Ctrl+Shift+B"), &ok);
    QVERIFY(ok && csb.isValid());
    QCOMPARE(csb.key, static_cast<int>(Qt::Key_B));
    QCOMPARE(csb.modifiers, Qt::ControlModifier | Qt::ShiftModifier);
    QCOMPARE(csb.toPortableString(), QStringLiteral("Ctrl+Shift+B"));

    // 3. Modifier-only leader (Ctrl+Alt)
    const KeyStroke ctrlAlt = KeyStroke::fromPortableString(QStringLiteral("Ctrl+Alt"), &ok);
    QVERIFY(ok && ctrlAlt.isValid() && ctrlAlt.isModifierOnly);
    QCOMPARE(ctrlAlt.key, static_cast<int>(Qt::Key_unknown));
    QCOMPARE(ctrlAlt.modifiers, Qt::ControlModifier | Qt::AltModifier);
    QCOMPARE(ctrlAlt.toPortableString(), QStringLiteral("Ctrl+Alt"));
    QCOMPARE(ctrlAlt.toDisplayString(), QStringLiteral("Ctrl+Alt"));

    // Modifier-only QKeyEvent extraction
    QKeyEvent modEv(QEvent::KeyPress, Qt::Key_Alt, Qt::ControlModifier | Qt::AltModifier);
    QVERIFY(!KeyStroke::fromQtKeyEvent(&modEv, false).isValid());
    const KeyStroke fromEv = KeyStroke::fromQtKeyEvent(&modEv, true);
    QVERIFY(fromEv.isValid() && fromEv.isModifierOnly);
    QCOMPARE(fromEv, ctrlAlt);

    // 4. Case-sensitive vs case-insensitive matching (g vs G / Shift+G)
    const KeyStroke lowerG = KeyStroke::fromPortableString(QStringLiteral("g"), &ok);
    QVERIFY(ok);
    const KeyStroke upperG = KeyStroke::fromPortableString(QStringLiteral("G"), &ok);
    QVERIFY(ok);
    const KeyStroke shiftG = KeyStroke::fromPortableString(QStringLiteral("Shift+G"), &ok);
    QVERIFY(ok);
    QCOMPARE(upperG, shiftG);
    QVERIFY(!lowerG.matches(upperG, true));
    QVERIFY(lowerG.matches(upperG, false));
    // Ctrl+B vs Ctrl+Shift+B remain distinct even when case-insensitive
    const KeyStroke ctrlB = KeyStroke::fromPortableString(QStringLiteral("Ctrl+B"), &ok);
    QVERIFY(ok && !ctrlB.matches(csb, false));

    // 5. Diverse multi-stroke patterns including depth-8 sequence (> QKeySequence 4-key limit!)
    const QStringList patterns = {
        QStringLiteral("G -> G"),
        QStringLiteral("Ctrl+A -> B -> C"),
        QStringLiteral("Ctrl+K -> Ctrl+C"),
        QStringLiteral("Ctrl+Alt -> D -> Shift+B -> T"),
        QStringLiteral("Space -> Space -> F"),
        QStringLiteral("Ctrl+Alt -> a -> b -> c -> d -> e -> f -> g"),  // depth 8
    };
    for (const QString& pat : patterns) {
      bool seqOk = false;
      const KeySequence seq = parseKeySequence(pat, {}, &seqOk);
      QVERIFY2(seqOk && !seq.empty(), qPrintable(pat));
      const QString portable = formatKeySequencePortable(seq);
      bool rtOk = false;
      const KeySequence roundTrip = parseKeySequence(portable, {}, &rtOk);
      QVERIFY2(rtOk && keySequencesEqual(seq, roundTrip, true), qPrintable(portable));
    }

    // Verify depth 8 explicitly
    const KeySequence depth8 = parseKeySequence(QStringLiteral("Ctrl+Alt -> a -> b -> c -> d -> e -> f -> g"));
    QCOMPARE(depth8.size(), static_cast<size_t>(8));
    QVERIFY(depth8.front().isModifierOnly);
  }

  void testAutoCategorizationAndDynamicBreadcrumbs() {
    KeyBindingTrie trie;
    const QList<QPair<QString, QString>> entries = {
        {QStringLiteral("Ctrl+A -> b -> c"), QStringLiteral("act.c")},
        {QStringLiteral("Ctrl+A -> b -> d"), QStringLiteral("act.d")},
        {QStringLiteral("Ctrl+A -> b -> e"), QStringLiteral("act.e")},
        {QStringLiteral("Ctrl+A -> f"), QStringLiteral("act.f")},
        {QStringLiteral("Ctrl+A -> g"), QStringLiteral("act.g")},
    };
    for (const auto& [seqStr, id] : entries) {
      const KeySequence seq = parseKeySequence(seqStr);
      QVERIFY(trie.insertSequence(seq, makeAction(id, id)) != nullptr);
    }

    // Intermediate Ctrl+A and Ctrl+A -> b were auto-created as renameable Category/Leader nodes.
    KeyBindingNode* rootA = trie.findNode(parseKeySequence(QStringLiteral("Ctrl+A")));
    KeyBindingNode* catB = trie.findNode(parseKeySequence(QStringLiteral("Ctrl+A -> b")));
    KeyBindingNode* leafC = trie.findNode(parseKeySequence(QStringLiteral("Ctrl+A -> b -> c")));
    QVERIFY(rootA && catB && leafC);
    QVERIFY(rootA->autoGenerated && catB->autoGenerated);
    QCOMPARE(catB->type, KeyBindingNodeType::Category);

    // Renaming ancestors dynamically updates child breadcrumbs without losing any children.
    rootA->displayName = QStringLiteral("Main Leader");
    rootA->autoGenerated = false;
    catB->displayName = QStringLiteral("Build");
    catB->autoGenerated = false;
    QCOMPARE(leafC->breadcrumbPath(), QStringLiteral("Main Leader -> Build -> act.c"));
    QCOMPARE(trie.immediateChildren(catB).size(), static_cast<size_t>(3));

    // Full Main Leader hierarchy: Ctrl+Alt -> F -> R -> P/F and Ctrl+Alt -> D -> B -> T/C
    trie.ensurePrefix(parseKeySequence(QStringLiteral("Ctrl+Alt")), KeyBindingNodeType::Leader, QStringLiteral("Main Leader"));
    trie.ensurePrefix(parseKeySequence(QStringLiteral("Ctrl+Alt -> f")), KeyBindingNodeType::Category, QStringLiteral("File"));
    trie.ensurePrefix(parseKeySequence(QStringLiteral("Ctrl+Alt -> f -> r")), KeyBindingNodeType::Category, QStringLiteral("Recent"));
    trie.insertSequence(parseKeySequence(QStringLiteral("Ctrl+Alt -> f -> r -> p")), makeAction(QStringLiteral("file.recent_project"), QStringLiteral("Recent Project")));
    trie.insertSequence(parseKeySequence(QStringLiteral("Ctrl+Alt -> f -> r -> f")), makeAction(QStringLiteral("file.recent_file"), QStringLiteral("Recent File")));
    trie.ensurePrefix(parseKeySequence(QStringLiteral("Ctrl+Alt -> d")), KeyBindingNodeType::Category, QStringLiteral("Debug"));
    trie.ensurePrefix(parseKeySequence(QStringLiteral("Ctrl+Alt -> d -> b")), KeyBindingNodeType::Category, QStringLiteral("Breakpoints"));
    trie.insertSequence(parseKeySequence(QStringLiteral("Ctrl+Alt -> d -> b -> t")), makeAction(QStringLiteral("debug.toggle_breakpoint"), QStringLiteral("Toggle Breakpoint")));
    trie.insertSequence(parseKeySequence(QStringLiteral("Ctrl+Alt -> d -> b -> c")), makeAction(QStringLiteral("debug.clear_breakpoints"), QStringLiteral("Clear Breakpoints")));

    const auto rPrefix = trie.resolve(parseKeySequence(QStringLiteral("Ctrl+Alt -> f -> r")));
    QCOMPARE(rPrefix.kind, KeySequenceMatchKind::Prefix);
    QCOMPARE(rPrefix.immediateChildren.size(), static_cast<size_t>(2));
    QCOMPARE(rPrefix.breadcrumbs, QStringList({QStringLiteral("Main Leader"), QStringLiteral("File"), QStringLiteral("Recent")}));

    const auto bpLeaf = trie.resolve(parseKeySequence(QStringLiteral("Ctrl+Alt -> d -> b -> t")));
    QCOMPARE(bpLeaf.kind, KeySequenceMatchKind::Action);
    QVERIFY(bpLeaf.node != nullptr);
    QCOMPARE(bpLeaf.node->actionId, QStringLiteral("debug.toggle_breakpoint"));
  }

  void testUnifiedKeyChordTrieDefaultsAndEmacsContext() {
    const KeyBindingTrie defTrie = KeyBindingManager::buildDefaultTrie(QStringLiteral("Space"));
    const auto actions = defTrie.allActionNodes(false);
    QVERIFY(!actions.empty());

    // Zero duplicate (sequence, context) pairs in buildDefaultTrie()
    QSet<QString> uniqueKeys;
    for (const KeyBindingNode* n : actions) {
      const QString k = formatKeySequencePortable(n->fullSequence()) + QLatin1Char('|') + n->context;
      QVERIFY2(!uniqueKeys.contains(k), qPrintable(QStringLiteral("Duplicate default binding: ") + k));
      uniqueKeys.insert(k);
    }

    // Ctrl+K chords are Global with suppressInEmacs=true (so Emacs kill-line wins in Editor Emacs).
    const auto kInGlobal = defTrie.resolve(parseKeySequence(QStringLiteral("Ctrl+K -> Ctrl+C")), QStringLiteral("Global"));
    QCOMPARE(kInGlobal.kind, KeySequenceMatchKind::Action);
    QCOMPARE(kInGlobal.node->actionId, QStringLiteral("code.comment_selection"));
    QVERIFY(kInGlobal.node->suppressInEmacs);

    const auto kInEmacs = defTrie.resolve(parseKeySequence(QStringLiteral("Ctrl+K -> Ctrl+C")), QStringLiteral("Editor Emacs"));
    QCOMPARE(kInEmacs.kind, KeySequenceMatchKind::None);

    // Ctrl+X chords resolve in Editor Emacs and do not fire in plain Global mode.
    const auto xInEmacs = defTrie.resolve(parseKeySequence(QStringLiteral("Ctrl+X -> Ctrl+S")), QStringLiteral("Editor Emacs"));
    QCOMPARE(xInEmacs.kind, KeySequenceMatchKind::Action);
    QCOMPARE(xInEmacs.node->actionId, QStringLiteral("emacs.save_buffer"));
    const auto xInGlobal = defTrie.resolve(parseKeySequence(QStringLiteral("Ctrl+X -> Ctrl+S")), QStringLiteral("Global"));
    QCOMPARE(xInGlobal.kind, KeySequenceMatchKind::None);

    // Legacy KeyChordTrie facade shares the exact same unified KeyBindingTrie defaults.
    input::KeyChordTrie compatTrie;
    compatTrie.populateDefaults(QStringLiteral("Space"));
    QCOMPARE(compatTrie.bindingTrie().allActionNodes(false).size(), actions.size());
    const auto evalDbg = compatTrie.evaluate(input::KeyStroke::parseSequence(QStringLiteral("<leader> d b")), true, false);
    QCOMPARE(evalDbg.disposition, input::KeyChordDisposition::MatchedLeaf);
    QCOMPARE(evalDbg.leaf.commandId, QStringLiteral("debug.toggle_breakpoint"));
  }

  void testConflictDetectionMatrixAndAllFiveAmbiguousPolicies() {
    KeyBindingManager mgr;
    KeyBindingTrie trie;
    mgr.setTrie(trie);

    // Seed Ctrl+A -> b and Ctrl+A -> b -> c patterns in separate checks
    trie.insertSequence(parseKeySequence(QStringLiteral("Ctrl+A -> b")), makeAction(QStringLiteral("act.ab"), QStringLiteral("AB")));

    // Case 1: Ctrl+A -> b vs Ctrl+A -> c => Valid
    QCOMPARE(mgr.checkConflict(parseKeySequence(QStringLiteral("Ctrl+A -> c")), QStringLiteral("Global"), {}, &trie).kind,
             ConflictKind::Valid);

    // Case 2: Ctrl+A -> d -> c vs Ctrl+A -> d -> e => Valid
    trie.insertSequence(parseKeySequence(QStringLiteral("Ctrl+A -> d -> c")), makeAction(QStringLiteral("act.adc"), QStringLiteral("ADC")));
    QCOMPARE(mgr.checkConflict(parseKeySequence(QStringLiteral("Ctrl+A -> d -> e")), QStringLiteral("Global"), {}, &trie).kind,
             ConflictKind::Valid);

    // Case 3: Ctrl+A -> b vs Ctrl+A -> b (same/overlapping context) => Duplicate
    QCOMPARE(mgr.checkConflict(parseKeySequence(QStringLiteral("Ctrl+A -> b")), QStringLiteral("Global"), {}, &trie).kind,
             ConflictKind::Duplicate);
    // Non-overlapping contexts (Debugger vs Editor Normal) allowed when allowContextSpecificBindings=true
    KeyBindingTrie ctxTrie;
    ctxTrie.insertSequence(parseKeySequence(QStringLiteral("Ctrl+A -> b")),
                           makeAction(QStringLiteral("dbg.ab"), QStringLiteral("Dbg AB"), QStringLiteral("Debugger")));
    QCOMPARE(mgr.checkConflict(parseKeySequence(QStringLiteral("Ctrl+A -> b")), QStringLiteral("Editor Normal"), {}, &ctxTrie).kind,
             ConflictKind::Valid);
    // But rejected when allowContextSpecificBindings=false
    WhichKeyPreferences noCtxPrefs = mgr.preferences();
    noCtxPrefs.allowContextSpecificBindings = false;
    QCOMPARE(mgr.checkConflict(parseKeySequence(QStringLiteral("Ctrl+A -> b")), QStringLiteral("Editor Normal"), {}, &ctxTrie, &noCtxPrefs).kind,
             ConflictKind::Duplicate);

    // Case 4: Ctrl+A -> b (action) vs Ctrl+A -> b -> c => AmbiguousPrefix
    QCOMPARE(mgr.checkConflict(parseKeySequence(QStringLiteral("Ctrl+A -> b -> c")), QStringLiteral("Global"), {}, &trie).kind,
             ConflictKind::AmbiguousPrefix);

    // Case 5: Existing ShortcutManager shortcut Ctrl+A (Select All) vs Ctrl+A -> z => ExistingShortcutConflict
    ExternalShortcutEntry selAll;
    selAll.actionId = QStringLiteral("edit.select_all");
    selAll.label = QStringLiteral("Select All");
    selAll.scope = QStringLiteral("Global");
    selAll.sequence = parseKeySequence(QStringLiteral("Ctrl+A"));
    mgr.setAdditionalExternalShortcuts({selAll});
    QCOMPARE(mgr.checkConflict(parseKeySequence(QStringLiteral("Ctrl+A -> z")), QStringLiteral("Global"), {}, &trie).kind,
             ConflictKind::ExistingShortcutConflict);
    mgr.setAdditionalExternalShortcuts({});

    // Preference gates: allowModifierOnlyLeaders=false & allowMultipleLeaders=false
    WhichKeyPreferences strictPrefs;
    strictPrefs.allowModifierOnlyLeaders = false;
    strictPrefs.allowMultipleLeaders = false;
    QCOMPARE(mgr.checkConflict(parseKeySequence(QStringLiteral("Ctrl+Alt -> f")), QStringLiteral("Global"), {}, &trie, &strictPrefs).kind,
             ConflictKind::ModifierOnlyLeaderDisabled);
    QCOMPARE(mgr.checkConflict(parseKeySequence(QStringLiteral("Ctrl+Z -> f")), QStringLiteral("Global"), {}, &trie, &strictPrefs).kind,
             ConflictKind::MultipleLeadersDisabled);

    // Test ALL 5 AmbiguousPrefixPolicy resolution policies cleanly on isolated clones:
    const KeySequence deeper = parseKeySequence(QStringLiteral("Ctrl+A -> b -> c"));
    const KeyBindingNode newAct = makeAction(QStringLiteral("act.abc"), QStringLiteral("ABC"));

    // Policy 1: CancelRegistration
    {
      KeyBindingTrie t = trie.clone();
      const auto r = mgr.registerBindingWithPolicy(deeper, newAct, AmbiguousPrefixPolicy::CancelRegistration, &t);
      QVERIFY(!r.applied);
      QCOMPARE(r.conflict.kind, ConflictKind::AmbiguousPrefix);
      QVERIFY(t.findNode(deeper) == nullptr);
    }

    // Policy 2: ReplaceExisting
    {
      KeyBindingTrie t = trie.clone();
      const auto r = mgr.registerBindingWithPolicy(deeper, newAct, AmbiguousPrefixPolicy::ReplaceExisting, &t);
      QVERIFY(r.applied && r.node != nullptr);
      QCOMPARE(t.resolve(parseKeySequence(QStringLiteral("Ctrl+A -> b"))).kind, KeySequenceMatchKind::Prefix);
      QCOMPARE(t.resolve(deeper).kind, KeySequenceMatchKind::Action);
    }

    // Policy 3: ConvertToCategoryAndReassign
    {
      KeyBindingTrie t = trie.clone();
      const KeyStroke reassignKey = KeyStroke::fromPortableString(QStringLiteral("x"));
      const auto r = mgr.registerBindingWithPolicy(deeper, newAct, AmbiguousPrefixPolicy::ConvertToCategoryAndReassign, &t, reassignKey);
      QVERIFY(r.applied && r.node != nullptr && r.reassignedNode != nullptr);
      QCOMPARE(t.resolve(parseKeySequence(QStringLiteral("Ctrl+A -> b"))).kind, KeySequenceMatchKind::Prefix);
      QCOMPARE(t.resolve(parseKeySequence(QStringLiteral("Ctrl+A -> b -> x"))).node->actionId, QStringLiteral("act.ab"));
      QCOMPARE(t.resolve(deeper).node->actionId, QStringLiteral("act.abc"));
    }

    // Policy 4: ExecuteOnTimeout -> keeps both executable prefix & deeper child (Ambiguous)
    {
      KeyBindingTrie t = trie.clone();
      const auto r = mgr.registerBindingWithPolicy(deeper, newAct, AmbiguousPrefixPolicy::ExecuteOnTimeout, &t);
      QVERIFY(r.applied && r.node != nullptr);
      QCOMPARE(t.resolve(parseKeySequence(QStringLiteral("Ctrl+A -> b"))).kind, KeySequenceMatchKind::Ambiguous);
      QCOMPARE(t.resolve(deeper).kind, KeySequenceMatchKind::Action);
    }

    // Policy 5: ExecuteOnEnter -> keeps both executable prefix & deeper child (Ambiguous)
    {
      KeyBindingTrie t = trie.clone();
      const auto r = mgr.registerBindingWithPolicy(deeper, newAct, AmbiguousPrefixPolicy::ExecuteOnEnter, &t);
      QVERIFY(r.applied && r.node != nullptr);
      QCOMPARE(t.resolve(parseKeySequence(QStringLiteral("Ctrl+A -> b"))).kind, KeySequenceMatchKind::Ambiguous);
      QCOMPARE(t.resolve(deeper).kind, KeySequenceMatchKind::Action);
    }
  }

  void testCyclePreventionPruningAndCloneCancelIsolation() {
    KeyBindingManager mgr;
    KeyBindingTrie staged = mgr.cloneTrie();
    const size_t liveInitialCount = mgr.trie().allActionNodes(true).size();

    KeyBindingNode* catA = staged.ensurePrefix(parseKeySequence(QStringLiteral("Ctrl+Alt -> a")),
                                               KeyBindingNodeType::Category, QStringLiteral("Alpha"));
    KeyBindingNode* catB = staged.ensurePrefix(parseKeySequence(QStringLiteral("Ctrl+Alt -> a -> b")),
                                               KeyBindingNodeType::Category, QStringLiteral("Beta"));
    KeyBindingNode* leafC = staged.insertSequence(parseKeySequence(QStringLiteral("Ctrl+Alt -> a -> b -> c")),
                                                  makeAction(QStringLiteral("act.c"), QStringLiteral("Leaf C")));
    QVERIFY(catA && catB && leafC);

    // Cycle prevention: cannot move catA into itself or into its descendant catB / leafC.
    QString err;
    QVERIFY(!staged.moveNode(catA->id, catA->id, &err));
    QVERIFY(!staged.moveNode(catA->id, catB->id, &err));
    QVERIFY(!staged.moveNode(catA->id, leafC->id, &err));
    QVERIFY(!err.isEmpty());

    // Valid reparenting updates dynamic fullSequence() and breadcrumbPath() cleanly.
    KeyBindingNode* catZ = staged.ensurePrefix(parseKeySequence(QStringLiteral("Ctrl+Alt -> z")),
                                               KeyBindingNodeType::Category, QStringLiteral("Zeta"));
    QVERIFY(staged.moveNode(catB->id, catZ->id, &err));
    QCOMPARE(formatKeySequencePortable(leafC->fullSequence()), QStringLiteral("Ctrl+Alt -> z -> b -> c"));

    // Duplicating a node assigns fresh unique IDs and keeps sibling intact.
    KeyBindingNode* dup = staged.duplicateNode(leafC->id, KeyStroke::fromPortableString(QStringLiteral("d")), true, &err);
    QVERIFY(dup && dup->id != leafC->id);
    QCOMPARE(formatKeySequencePortable(dup->fullSequence()), QStringLiteral("Ctrl+Alt -> z -> b -> d"));

    // Removing leaves with pruneEmptyAutoCategories prunes empty auto-generated ancestors.
    KeyBindingNode* autoLeaf = staged.insertSequence(parseKeySequence(QStringLiteral("Ctrl+Q -> p -> q -> r")),
                                                     makeAction(QStringLiteral("act.r"), QStringLiteral("R")));
    QVERIFY(autoLeaf != nullptr);
    QVERIFY(staged.removeNode(autoLeaf->id, true));
    QVERIFY(staged.findNode(parseKeySequence(QStringLiteral("Ctrl+Q"))) == nullptr);

    // Clone / Cancel isolation: live manager was never mutated by staged edits!
    QCOMPARE(mgr.trie().allActionNodes(true).size(), liveInitialCount);
    QVERIFY(mgr.trie().findNode(parseKeySequence(QStringLiteral("Ctrl+Alt -> z -> b -> c"))) == nullptr);

    // Committing staged trie emits trieChanged() and updates live manager.
    QSignalSpy spy(&mgr, &KeyBindingManager::trieChanged);
    mgr.setTrie(std::move(staged), false);
    QCOMPARE(spy.count(), 1);
    QVERIFY(mgr.trie().findNode(parseKeySequence(QStringLiteral("Ctrl+Alt -> z -> b -> c"))) != nullptr);
  }

  void testAllFifteenPreferencesRoundTripAndLegacyDelayMigration() {
    QTemporaryDir isoDir;
    QVERIFY(isoDir.isValid());
    const QString tomlPath = QDir(isoDir.path()).filePath(QStringLiteral("config.toml"));
    const QString iniPath = QDir(isoDir.path()).filePath(QStringLiteral("debugger.conf"));

    // 1. Exact defaults when no config exists
    WhichKeyPreferences defs;
    QVERIFY(KeyBindingSerializer::loadPreferencesFromToml(tomlPath, &defs, iniPath));
    QCOMPARE(defs.enableWhichKey, true);
    QCOMPARE(defs.popupDelayMs, 300);
    QCOMPARE(defs.sequenceTimeoutMs, 2000);
    QCOMPARE(defs.allowInfiniteTimeout, false);
    QCOMPARE(defs.showCategoryIndicators, true);
    QCOMPARE(defs.showActionDescriptions, true);
    QCOMPARE(defs.showCurrentKeySequence, true);
    QCOMPARE(defs.showBreadcrumbs, true);
    QCOMPARE(defs.sortAlphabetically, true);
    QCOMPARE(defs.caseSensitiveKeybindings, true);
    QCOMPARE(defs.allowModifierOnlyLeaders, true);
    QCOMPARE(defs.allowMultipleLeaders, true);
    QCOMPARE(defs.cancelOnFocusLoss, true);
    QCOMPARE(defs.conflictDetection, true);
    QCOMPARE(defs.allowContextSpecificBindings, true);
    QCOMPARE(defs.invalidKeyPolicy, InvalidKeyPolicy::Cancel);
    QCOMPARE(defs.ambiguousPrefixPolicy, AmbiguousPrefixPolicy::ConvertToCategoryAndReassign);

    // 2. Legacy editor.what_key_delay_ms / [editor].which_key_delay_ms migration when [which_key] is absent
    {
      QFile f(tomlPath);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write("[appearance]\ntheme = \"gridlock_slate\"\n\n[editor]\nwhich_key_delay_ms = 625\n");
    }
    WhichKeyPreferences migrated;
    QVERIFY(KeyBindingSerializer::loadPreferencesFromToml(tomlPath, &migrated, iniPath));
    QCOMPARE(migrated.popupDelayMs, 625);

    // 3. Round-trip every single one of the 15 preferences + policies + clamping + unrelated TOML preservation
    WhichKeyPreferences custom;
    custom.enableWhichKey = false;
    custom.popupDelayMs = 450;
    custom.sequenceTimeoutMs = 5500;
    custom.allowInfiniteTimeout = true;
    custom.showCategoryIndicators = false;
    custom.showActionDescriptions = false;
    custom.showCurrentKeySequence = false;
    custom.showBreadcrumbs = false;
    custom.sortAlphabetically = false;
    custom.caseSensitiveKeybindings = false;
    custom.allowModifierOnlyLeaders = false;
    custom.allowMultipleLeaders = false;
    custom.cancelOnFocusLoss = false;
    custom.conflictDetection = false;
    custom.allowContextSpecificBindings = false;
    custom.invalidKeyPolicy = InvalidKeyPolicy::Ignore;
    custom.ambiguousPrefixPolicy = AmbiguousPrefixPolicy::ExecuteOnEnter;

    QString err;
    QVERIFY2(KeyBindingSerializer::savePreferencesToToml(tomlPath, custom, &err), qPrintable(err));

    WhichKeyPreferences reloaded;
    QVERIFY2(KeyBindingSerializer::loadPreferencesFromToml(tomlPath, &reloaded, iniPath, &err), qPrintable(err));
    QCOMPARE(reloaded, custom);

    // Unrelated [appearance] table was preserved untouched
    const auto parsedToml = toml::parse_file(tomlPath.toStdString());
    QCOMPARE(QString::fromStdString(parsedToml["appearance"]["theme"].value_or("")),
             QStringLiteral("gridlock_slate"));

    // Clamping invalid out-of-range numbers safely
    WhichKeyPreferences extreme;
    extreme.popupDelayMs = -50;
    extreme.sequenceTimeoutMs = 999999;
    const WhichKeyPreferences clamped = KeyBindingSerializer::clampPreferences(extreme);
    QCOMPARE(clamped.popupDelayMs, 0);
    QCOMPARE(clamped.sequenceTimeoutMs, 60000);
  }

  void testSafeJsonImportExportAndUnknownPluginActionPreservation() {
    QTemporaryDir isoDir;
    QVERIFY(isoDir.isValid());

    // Build an arbitrary-depth (depth 12) hierarchy + one unknown plugin command
    KeyBindingTrie src;
    const KeySequence depth12 = parseKeySequence(
        QStringLiteral("Ctrl+Alt -> a -> b -> c -> d -> e -> f -> g -> h -> i -> j -> k"));
    QCOMPARE(depth12.size(), static_cast<size_t>(12));
    src.insertSequence(depth12, makeAction(QStringLiteral("debug.continue"), QStringLiteral("Deep Continue")));
    src.insertSequence(parseKeySequence(QStringLiteral("Ctrl+Alt -> p -> u")),
                       makeAction(QStringLiteral("uninstalled_plugin.magic"), QStringLiteral("Plugin Magic")));

    const QString exportPath = QDir(isoDir.path()).filePath(QStringLiteral("export.json"));
    WhichKeyPreferences prefs;
    prefs.popupDelayMs = 275;
    QString err;
    QVERIFY2(KeyBindingSerializer::exportToJsonFile(exportPath, src, &prefs, &err), qPrintable(err));

    // Import with known-action validator: known action stays enabled, unknown plugin action is preserved disabled with warning.
    const auto imported = KeyBindingSerializer::importFromJsonFile(
        exportPath, [](const QString& id) { return id == QLatin1String("debug.continue"); });
    QVERIFY2(imported.ok, qPrintable(imported.errorMessage));
    QVERIFY(imported.hasPreferences);
    QCOMPARE(imported.preferences.popupDelayMs, 275);
    const KeyBindingNode* deepLeaf = imported.trie.findNode(depth12);
    QVERIFY(deepLeaf && deepLeaf->enabled && !deepLeaf->unresolvedAction);
    const KeyBindingNode* unknownLeaf = imported.trie.findNode(parseKeySequence(QStringLiteral("Ctrl+Alt -> p -> u")));
    QVERIFY(unknownLeaf && !unknownLeaf->enabled && unknownLeaf->unresolvedAction);
    QVERIFY(!imported.warnings.isEmpty());

    // Reject malformed JSON
    QVERIFY(!KeyBindingSerializer::importFromJsonBytes(QByteArray("{not-json")).ok);

    // Reject oversized payload (> 4 MiB)
    const QByteArray huge(KeyBindingSerializer::kMaxImportBytes + 16, ' ');
    QVERIFY(!KeyBindingSerializer::importFromJsonBytes(huge).ok);

    // Reject duplicate IDs
    const QByteArray dupJson =
        R"({"schema_version":1,"nodes":[{"id":"dup","type":"action","stroke":"F5","action_id":"a"},{"id":"dup","type":"action","stroke":"F6","action_id":"b"}]})";
    QVERIFY(!KeyBindingSerializer::importFromJsonBytes(dupJson).ok);

    // Reject cyclic parent_id graph
    const QByteArray cycJson =
        R"({"schema_version":1,"nodes":[{"id":"n1","parent_id":"n2","type":"category","stroke":"a"},{"id":"n2","parent_id":"n1","type":"category","stroke":"b"}]})";
    QVERIFY(!KeyBindingSerializer::importFromJsonBytes(cycJson).ok);
  }

  void testCommandRegistryAndShortcutManagerIntegration() {
    KeyBindingManager mgr;
    plugins::CommandRegistry reg;
    mgr.setPluginCommandRegistry(&reg);

    QSignalSpy cmdSpy(&mgr, &KeyBindingManager::commandsChanged);

    // Built-in commands are immediately searchable
    QVERIFY(mgr.hasCommand(QStringLiteral("debug.toggle_breakpoint")));
    QVERIFY(!mgr.availableCommands(QStringLiteral("breakpoint")).isEmpty());

    // Register synthetic C99/Lua plugin command dynamically
    gridlock_command_desc_t desc{};
    desc.struct_size = sizeof(desc);
    desc.command_id_utf8 = "lua_mesh.inspect_cells";
    desc.title_utf8 = "Inspect Mesh Cells";
    desc.description_utf8 = "Visualize unstructured mesh cells";
    desc.callback = &dummyPluginCmdCallback;
    QCOMPARE(reg.registerCommand(99u, QStringLiteral("org.mesh.lua"), &desc), GRIDLOCK_OK);
    reg.updatePluginIdentity(99u, QStringLiteral("org.mesh.lua"), QStringLiteral("Mesh Lua Pack"));

    QVERIFY(cmdSpy.count() >= 1);
    QVERIFY(mgr.hasCommand(QStringLiteral("lua_mesh.inspect_cells")));
    const auto found = mgr.availableCommands(QStringLiteral("mesh cells"));
    QCOMPARE(found.size(), 1);
    QCOMPARE(found.first().id, QStringLiteral("lua_mesh.inspect_cells"));
    QVERIFY(found.first().isPlugin);
    QCOMPARE(found.first().source, QStringLiteral("Mesh Lua Pack"));

    // Unloading the plugin removes its commands cleanly and emits commandsChanged()
    const int beforeUnload = cmdSpy.count();
    reg.onPluginUnloading(99u, QStringLiteral("org.mesh.lua"));
    QVERIFY(cmdSpy.count() > beforeUnload);
    QVERIFY(!mgr.hasCommand(QStringLiteral("lua_mesh.inspect_cells")));
    QVERIFY(mgr.availableCommands(QStringLiteral("mesh cells")).isEmpty());
  }
};

QTEST_MAIN(TestKeyBindingTrieManager)
#include "test_keybinding_trie_manager.moc"
