/**
 * @file test_which_key_preferences_page.cpp
 * @brief Headless UI tests for Preferences -> Keybindings -> Which-Key tree editor,
 *        KeyBindingTreeModel drag-and-drop, KeySequenceRecorder dispatcher suspension,
 *        AddKeyBindingDialog inherited prefix / Editor Emacs / 5 conflict policies,
 *        delay synchronization with KeybindingsSettingsPage, import/export, and font scaling.
 */

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFile>
#include <QFont>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QPushButton>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTreeView>
#include <QTreeWidget>
#include <QtTest/QtTest>

#include <memory>

#include "core/keybindings/KeyBindingManager.hpp"
#include "core/keybindings/KeyBindingSerializer.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ShortcutManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "tests/ui/ScopedEnvGuard.hpp"
#include "ui/dialogs/preferences/AddKeyBindingDialog.hpp"
#include "ui/dialogs/preferences/KeyBindingPreferencesPage.hpp"
#include "ui/dialogs/preferences/KeyBindingTreeModel.hpp"
#include "ui/dialogs/preferences/KeySequenceRecorder.hpp"
#include "ui/dialogs/preferences/PreferencesDialog.hpp"
#include "ui/input/KeySequenceDispatcher.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/style/WorkstationProxyStyle.hpp"
#include "ui/widgets/WhichKeyPopup.hpp"

using gridlock::core::ConfigManager;
using gridlock::core::ShortcutManager;
using gridlock::core::ThemeManager;
using gridlock::core::keybindings::AmbiguousPrefixPolicy;
using gridlock::core::keybindings::CommandDescriptor;
using gridlock::core::keybindings::ConflictKind;
using gridlock::core::keybindings::KeyBindingManager;
using gridlock::core::keybindings::KeyBindingNode;
using gridlock::core::keybindings::KeyBindingNodeType;
using gridlock::core::keybindings::KeyBindingSerializer;
using gridlock::core::keybindings::KeyBindingTrie;
using gridlock::core::keybindings::KeySequence;
using gridlock::core::keybindings::KeyStroke;
using gridlock::core::keybindings::WhichKeyPreferences;
using gridlock::core::keybindings::formatKeySequenceDisplay;
using gridlock::core::keybindings::parseKeySequence;
using gridlock::ui::AddKeyBindingDialog;
using gridlock::ui::KeyBindingPreferencesPage;
using gridlock::ui::KeyBindingTreeModel;
using gridlock::ui::KeySequenceDispatcher;
using gridlock::ui::KeySequenceRecorder;
using gridlock::ui::MainWindow;
using gridlock::ui::PreferencesDialog;
using gridlock::ui::WhichKeyPopup;
using gridlock::ui::WorkstationProxyStyle;
using gridlock::ui_test::ScopedEnvGuard;

namespace {

void maybeDumpWidget(QWidget* w, const QString& tag) {
  const QByteArray prefix = qgetenv("GRIDLOCK_733_DUMP_PREFIX");
  if (prefix.isEmpty() || !w) return;
  const QString path = QString::fromUtf8(prefix) + QLatin1Char('_') + tag + QStringLiteral(".png");
  w->grab().save(path);
}

QTreeWidgetItem* findCategoryByText(QTreeWidget* tree, const QString& text) {
  if (!tree) return nullptr;
  std::function<QTreeWidgetItem*(QTreeWidgetItem*)> walk = [&](QTreeWidgetItem* item) -> QTreeWidgetItem* {
    if (!item) return nullptr;
    if (item->text(0).trimmed() == text) return item;
    for (int c = 0; c < item->childCount(); ++c) {
      if (auto* hit = walk(item->child(c))) return hit;
    }
    return nullptr;
  };
  for (int i = 0; i < tree->topLevelItemCount(); ++i) {
    if (auto* hit = walk(tree->topLevelItem(i))) return hit;
  }
  return nullptr;
}

}  // namespace

class TestWhichKeyPreferencesPage : public QObject {
  Q_OBJECT

 private slots:
  void initTestCase() {
    m_tmpDir = std::make_unique<QTemporaryDir>();
    QVERIFY(m_tmpDir->isValid());
    const QByteArray cfgPath = m_tmpDir->filePath(QStringLiteral("cfg")).toUtf8();
    const QByteArray statePath = m_tmpDir->filePath(QStringLiteral("state")).toUtf8();
    const QByteArray cachePath = m_tmpDir->filePath(QStringLiteral("cache")).toUtf8();
    m_cfgGuard = std::make_unique<ScopedEnvGuard>("GRIDLOCK_TEST_CONFIG_DIR", cfgPath);
    m_xdgCfgGuard = std::make_unique<ScopedEnvGuard>("XDG_CONFIG_HOME", cfgPath);
    m_xdgStateGuard = std::make_unique<ScopedEnvGuard>("XDG_STATE_HOME", statePath);
    m_xdgCacheGuard = std::make_unique<ScopedEnvGuard>("XDG_CACHE_HOME", cachePath);
    WorkstationProxyStyle::ensureInstalled();
    QVERIFY(ConfigManager::instance().configFilePath().startsWith(m_tmpDir->path()));
  }

  void cleanup() {
    auto& kbm = KeyBindingManager::instance();
    kbm.setPluginCommandSource(nullptr, {});
    kbm.resetToDefaults(QStringLiteral("Space"), QString(), false);
    kbm.setPreferences(WhichKeyPreferences{}, false);
    ConfigManager::instance().setWhatKeyDelayMs(300);
    QSettings s(ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    s.setValue(QStringLiteral("appearance/ui_font_size"), 10);
    s.sync();
    ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
  }

  void testSidebarNestingAndPrompt729PageIntact() {
    PreferencesDialog prefs(nullptr, /*lazyPages=*/false, /*initialPage=*/15);
    prefs.resize(1280, 720);
    prefs.show();
    QApplication::processEvents();

    QTreeWidget* catTree = prefs.categoryTree();
    QVERIFY(catTree != nullptr);
    QTreeWidgetItem* kbItem = findCategoryByText(catTree, QStringLiteral("Keybindings"));
    QTreeWidgetItem* wkItem = findCategoryByText(catTree, QStringLiteral("Which-Key"));
    QVERIFY2(kbItem != nullptr, "Keybindings top-level sidebar category missing");
    QVERIFY2(wkItem != nullptr, "Which-Key child sidebar category missing");
    QCOMPARE(wkItem->parent(), kbItem);
    QCOMPARE(wkItem->data(0, Qt::UserRole).toInt(), 15);
    QVERIFY(!kbItem->icon(0).isNull());
    QVERIFY(!wkItem->icon(0).isNull());

    // Prompt 729 flat Keybindings page stays completely intact.
    QVERIFY(prefs.keybindingsPage() != nullptr);
    QVERIFY(prefs.keybindingsPage()->tree() != nullptr);
    QVERIFY(prefs.keybindingsPage()->advancedToggleButton() != nullptr);

    KeyBindingPreferencesPage* wkPage = prefs.whichKeyPage();
    QVERIFY(wkPage != nullptr);
    QVERIFY(wkPage->hierarchyTree() != nullptr);
    QVERIFY(wkPage->tabs() != nullptr);
    QCOMPARE(wkPage->tabs()->count(), 2);

    maybeDumpWidget(&prefs, QStringLiteral("dark_10pt_hierarchy"));
    wkPage->tabs()->setCurrentIndex(1);
    QApplication::processEvents();
    maybeDumpWidget(&prefs, QStringLiteral("dark_10pt_behavior"));

    wkPage->tabs()->setCurrentIndex(0);
    ThemeManager::instance().applyTheme(QStringLiteral("daylight_light"), false);
    QApplication::processEvents();
    maybeDumpWidget(&prefs, QStringLiteral("light_10pt_hierarchy"));
  }

  void testTreeModelColumnsContextToggleAndDragDropReparenting() {
    KeyBindingManager mgr;
    KeyBindingTrie trie;
    trie.ensurePrefix(parseKeySequence(QStringLiteral("Ctrl+Alt")),
                      KeyBindingNodeType::Leader, QStringLiteral("Main Leader"),
                      QStringLiteral("Global"));
    trie.ensurePrefix(parseKeySequence(QStringLiteral("Ctrl+Alt -> d")),
                      KeyBindingNodeType::Category, QStringLiteral("+Debug"),
                      QStringLiteral("Global"));
    trie.ensurePrefix(parseKeySequence(QStringLiteral("Ctrl+Alt -> w")),
                      KeyBindingNodeType::Category, QStringLiteral("+Window"),
                      QStringLiteral("Global"));

    KeyBindingNode actSpec;
    actSpec.type = KeyBindingNodeType::Action;
    actSpec.displayName = QStringLiteral("Emacs Kill Override");
    actSpec.actionId = QStringLiteral("debug.toggle_breakpoint");
    actSpec.context = QStringLiteral("Editor Emacs");
    actSpec.enabled = true;
    KeyBindingNode* actNode =
        trie.insertSequence(parseKeySequence(QStringLiteral("Ctrl+Alt -> d -> b")), actSpec);
    QVERIFY(actNode != nullptr);
    const QString actId = actNode->id;
    const QString leaderId = trie.findNode(parseKeySequence(QStringLiteral("Ctrl+Alt")))->id;
    const QString debugCatId = trie.findNode(parseKeySequence(QStringLiteral("Ctrl+Alt -> d")))->id;
    const QString winCatId = trie.findNode(parseKeySequence(QStringLiteral("Ctrl+Alt -> w")))->id;

    WhichKeyPreferences prefs;
    KeyBindingTreeModel model(&trie, &prefs, &mgr);
    QCOMPARE(model.columnCount(), 5);
    QCOMPARE(model.headerData(0, Qt::Horizontal).toString(), QStringLiteral("Key"));
    QCOMPARE(model.headerData(1, Qt::Horizontal).toString(), QStringLiteral("Name"));
    QCOMPARE(model.headerData(2, Qt::Horizontal).toString(), QStringLiteral("Type"));
    QCOMPARE(model.headerData(3, Qt::Horizontal).toString(), QStringLiteral("Assigned Action"));
    QCOMPARE(model.headerData(4, Qt::Horizontal).toString(), QStringLiteral("Enabled"));

    const QModelIndex actIdx = model.indexForNodeId(actId);
    QVERIFY(actIdx.isValid());
    const QModelIndex actActionCol = model.index(actIdx.row(), KeyBindingTreeModel::ColAction, actIdx.parent());
    QVERIFY2(actActionCol.data(Qt::DisplayRole).toString().contains(QStringLiteral("Editor Emacs")),
             qPrintable(actActionCol.data(Qt::DisplayRole).toString()));

    // Toggle Enabled checkbox
    const QModelIndex enabledIdx = model.index(actIdx.row(), KeyBindingTreeModel::ColEnabled, actIdx.parent());
    QCOMPARE(enabledIdx.data(Qt::CheckStateRole).toInt(), static_cast<int>(Qt::Checked));
    QVERIFY(model.setData(enabledIdx, Qt::Unchecked, Qt::CheckStateRole));
    QCOMPARE(trie.findById(actId)->enabled, false);
    QVERIFY(model.setData(enabledIdx, Qt::Checked, Qt::CheckStateRole));
    QCOMPARE(trie.findById(actId)->enabled, true);

    // Reject cyclic drop (leader onto its own child category +Debug)
    QSignalSpy rejectSpy(&model, &KeyBindingTreeModel::dropRejected);
    std::unique_ptr<QMimeData> leaderMime(model.mimeData({model.indexForNodeId(leaderId)}));
    const QModelIndex debugIdx = model.indexForNodeId(debugCatId);
    QVERIFY(!model.canDropMimeData(leaderMime.get(), Qt::MoveAction, -1, -1, debugIdx));
    QVERIFY(!model.dropMimeData(leaderMime.get(), Qt::MoveAction, -1, -1, debugIdx));
    QCOMPARE(rejectSpy.count(), 1);

    // Permit valid reparenting of action from +Debug to +Window and verify fullSequence() updates!
    QSignalSpy movedSpy(&model, &KeyBindingTreeModel::nodeMoved);
    std::unique_ptr<QMimeData> actMime(model.mimeData({model.indexForNodeId(actId)}));
    const QModelIndex winIdx = model.indexForNodeId(winCatId);
    QVERIFY(model.canDropMimeData(actMime.get(), Qt::MoveAction, -1, -1, winIdx));
    QVERIFY(model.dropMimeData(actMime.get(), Qt::MoveAction, -1, -1, winIdx));
    QCOMPARE(movedSpy.count(), 1);
    const KeyBindingNode* movedAct = trie.findById(actId);
    QVERIFY(movedAct != nullptr);
    QCOMPARE(formatKeySequenceDisplay(movedAct->fullSequence(), true),
             QStringLiteral("Ctrl+Alt -> w -> b"));
  }

  void testAddDialogInheritedPrefixPluginSearchEmacsNotesAndAmbiguousResolutions() {
    KeyBindingManager mgr;
    QObject dummyPluginNotifier;
    mgr.setPluginCommandSource(&dummyPluginNotifier, []() -> QVector<CommandDescriptor> {
      CommandDescriptor d;
      d.id = QStringLiteral("plugin.demo.inspect_tensor");
      d.label = QStringLiteral("Inspect Tensor Slice");
      d.category = QStringLiteral("Plugins");
      d.description = QStringLiteral("Synthetic C99/Lua plugin command");
      d.source = QStringLiteral("TensorPack");
      d.isPlugin = true;
      return {d};
    });

    KeyBindingTrie trie;
    trie.ensurePrefix(parseKeySequence(QStringLiteral("Ctrl+Alt")),
                      KeyBindingNodeType::Leader, QStringLiteral("Main Leader"),
                      QStringLiteral("Global"));
    trie.ensurePrefix(parseKeySequence(QStringLiteral("Ctrl+Alt -> D")),
                      KeyBindingNodeType::Category, QStringLiteral("Debugging"),
                      QStringLiteral("Global"));
    KeyBindingNode* bpCat = trie.ensurePrefix(parseKeySequence(QStringLiteral("Ctrl+Alt -> D -> B")),
                                              KeyBindingNodeType::Category, QStringLiteral("Breakpoints"),
                                              QStringLiteral("Global"));
    QVERIFY(bpCat != nullptr);

    // Existing shorter action at Ctrl+Alt -> D -> B -> T to trigger AmbiguousPrefix when extending to ... -> T -> X
    KeyBindingNode existingAct;
    existingAct.type = KeyBindingNodeType::Action;
    existingAct.displayName = QStringLiteral("Toggle Breakpoint");
    existingAct.actionId = QStringLiteral("debug.toggle_breakpoint");
    existingAct.context = QStringLiteral("Global");
    QVERIFY(trie.insertSequence(parseKeySequence(QStringLiteral("Ctrl+Alt -> D -> B -> T")), existingAct) != nullptr);

    WhichKeyPreferences prefs;
    AddKeyBindingDialog dlg(AddKeyBindingDialog::Mode::AddAction, &trie, &prefs, &mgr, bpCat->id);
    dlg.show();
    QApplication::processEvents();

    // 1. Read-only inherited prefix displays Ctrl+Alt -> Shift+D -> Shift+B (case-sensitive)
    QVERIFY(dlg.inheritedPrefixEdit()->isReadOnly());
    QCOMPARE(dlg.inheritedPrefixEdit()->text(), QStringLiteral("Ctrl+Alt -> Shift+D -> Shift+B"));

    // 2. Search synthetic Lua/C99 plugin command
    dlg.actionSearchEdit()->setText(QStringLiteral("tensor"));
    QApplication::processEvents();
    QCOMPARE(dlg.actionCombo()->count(), 1);
    QCOMPARE(dlg.actionCombo()->currentData().toString(), QStringLiteral("plugin.demo.inspect_tensor"));

    // 3. Record T -> X under Ctrl+Alt -> D -> B: live Full sequence updates and AmbiguousPrefix + 5 policies show!
    dlg.keyRecorder()->setSequence(parseKeySequence(QStringLiteral("T -> X")));
    QApplication::processEvents();
    QCOMPARE(dlg.fullSequenceEdit()->text(), QStringLiteral("Ctrl+Alt -> Shift+D -> Shift+B -> Shift+T -> Shift+X"));
    QCOMPARE(dlg.lastConflict().kind, ConflictKind::AmbiguousPrefix);
    QVERIFY(dlg.conflictBanner()->isVisible());
    QVERIFY(dlg.resolutionPanel()->isVisible());
    QCOMPARE(dlg.resolutionCombo()->count(), 5);

    maybeDumpWidget(&dlg, QStringLiteral("add_dialog_dark"));
    ThemeManager::instance().applyTheme(QStringLiteral("daylight_light"), false);
    dlg.reloadStyle();
    QApplication::processEvents();
    maybeDumpWidget(&dlg, QStringLiteral("add_dialog_light"));
    ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);

    // 4. Editor Emacs vs Global helper note on Ctrl+K and allow_context_specific_bindings check
    AddKeyBindingDialog emacsDlg(AddKeyBindingDialog::Mode::RecordSequence, &trie, &prefs, &mgr);
    emacsDlg.show();
    QApplication::processEvents();
    emacsDlg.keyRecorder()->setSequence(parseKeySequence(QStringLiteral("Ctrl+K")));
    const int globalIdx = emacsDlg.contextCombo()->findData(QStringLiteral("Global"));
    const int emacsIdx = emacsDlg.contextCombo()->findData(QStringLiteral("Editor Emacs"));
    QVERIFY(globalIdx >= 0 && emacsIdx >= 0);

    emacsDlg.contextCombo()->setCurrentIndex(globalIdx);
    QApplication::processEvents();
    QVERIFY(emacsDlg.emacsNoteLabel()->isVisible());
    QVERIFY(emacsDlg.emacsNoteLabel()->text().contains(QStringLiteral("Deferred to Emacs")));

    emacsDlg.contextCombo()->setCurrentIndex(emacsIdx);
    QApplication::processEvents();
    QVERIFY(emacsDlg.emacsNoteLabel()->isVisible());
    QVERIFY(emacsDlg.emacsNoteLabel()->text().contains(QStringLiteral("Overrides default Emacs handling")));
  }

  void testRecorderPausesUnifiedDispatcherZeroLeakedKeysAndModifierOnlyRelease() {
    KeyBindingManager mgr;
    KeyBindingTrie trie;
    KeyBindingNode leaderSpec;
    leaderSpec.type = KeyBindingNodeType::Action;
    leaderSpec.displayName = QStringLiteral("Mod Leader Action");
    leaderSpec.actionId = QStringLiteral("debug.continue");
    leaderSpec.context = QStringLiteral("Global");
    QVERIFY(trie.insertSequence(parseKeySequence(QStringLiteral("Ctrl+Alt -> d")), leaderSpec) != nullptr);
    KeyBindingNode f9Spec;
    f9Spec.type = KeyBindingNodeType::Action;
    f9Spec.displayName = QStringLiteral("Toggle BP");
    f9Spec.actionId = QStringLiteral("debug.toggle_breakpoint");
    f9Spec.context = QStringLiteral("Global");
    QVERIFY(trie.insertSequence(parseKeySequence(QStringLiteral("F9")), f9Spec) != nullptr);
    QVERIFY(trie.insertSequence(parseKeySequence(QStringLiteral("Alt+B")), f9Spec) != nullptr);
    QVERIFY(trie.insertSequence(parseKeySequence(QStringLiteral("Ctrl+K")), f9Spec) != nullptr);
    mgr.setTrie(std::move(trie), false);

    QWidget host;
    host.show();
    KeySequenceDispatcher disp(nullptr, &host, &mgr);
    disp.setStandaloneHost(&host);
    int executedCount = 0;
    disp.setActionExecutor([&](const QString&, const QString&) {
      ++executedCount;
      return true;
    });

    KeySequenceRecorder recorder(&host);
    recorder.setDispatcher(&disp);
    recorder.show();
    recorder.startRecording();
    QVERIFY(disp.isPaused());
    QVERIFY(ShortcutManager::instance().isCaptureSuspended());

    // Capture modifier-only leader Ctrl+Alt (press Ctrl, press Alt, release Alt, release Ctrl) -> 1 stroke
    QKeyEvent pressCtrl(QEvent::KeyPress, Qt::Key_Control, Qt::ControlModifier);
    QKeyEvent pressAlt(QEvent::KeyPress, Qt::Key_Alt, Qt::ControlModifier | Qt::AltModifier);
    QKeyEvent relAlt(QEvent::KeyRelease, Qt::Key_Alt, Qt::ControlModifier);
    QKeyEvent relCtrl(QEvent::KeyRelease, Qt::Key_Control, Qt::NoModifier);
    QVERIFY(recorder.processKeyEvent(&pressCtrl));
    QVERIFY(recorder.processKeyEvent(&pressAlt));
    QVERIFY(recorder.processKeyEvent(&relAlt));
    QVERIFY(recorder.processKeyEvent(&relCtrl));

    // Also feed Ctrl+K, Alt+B, F9 through both dispatcher and recorder -> ZERO leaked actions!
    for (auto [k, mod] : {std::pair{Qt::Key_K, Qt::ControlModifier},
                          std::pair{Qt::Key_B, Qt::AltModifier},
                          std::pair{Qt::Key_F9, Qt::NoModifier}}) {
      QKeyEvent ev(QEvent::KeyPress, k, mod);
      QVERIFY(!disp.processKeyEvent(&ev, &host));
      QVERIFY(recorder.processKeyEvent(&ev));
    }
    QCOMPARE(executedCount, 0);
    QCOMPARE(recorder.sequence().size(), size_t{4});
    QVERIFY(recorder.sequence()[0].isModifierOnly);
    QCOMPARE(formatKeySequenceDisplay(recorder.sequence(), true),
             QStringLiteral("Ctrl+Alt -> Ctrl+K -> Alt+B -> F9"));

    recorder.finishRecording();
    QVERIFY(!disp.isPaused());
    QVERIFY(!ShortcutManager::instance().isCaptureSuspended());
  }

  void testRecordSequenceAutoCategorizationAndRename() {
    KeyBindingManager mgr;
    KeyBindingPreferencesPage page(nullptr, &mgr);
    page.stagedTrie().clear();

    auto insertRec = [&](const QString& notation, const QString& label) {
      AddKeyBindingDialog::ResultSpec spec;
      spec.fullSequence = parseKeySequence(notation);
      spec.node.type = KeyBindingNodeType::Action;
      spec.node.displayName = label;
      spec.node.actionId = QStringLiteral("debug.continue");
      spec.node.context = QStringLiteral("Global");
      spec.node.enabled = true;
      spec.useAutomaticPrefixInsertion = true;
      QString err;
      QVERIFY2(page.applyDialogSpec(AddKeyBindingDialog::Mode::RecordSequence, spec, &err),
               qPrintable(err));
    };

    insertRec(QStringLiteral("Ctrl+A -> B -> C"), QStringLiteral("Act C"));
    insertRec(QStringLiteral("Ctrl+A -> B -> D"), QStringLiteral("Act D"));
    insertRec(QStringLiteral("Ctrl+A -> B -> E"), QStringLiteral("Act E"));
    insertRec(QStringLiteral("Ctrl+A -> F -> G"), QStringLiteral("Act G"));

    KeyBindingNode* catB = page.stagedTrie().findNode(parseKeySequence(QStringLiteral("Ctrl+A -> B")));
    KeyBindingNode* catF = page.stagedTrie().findNode(parseKeySequence(QStringLiteral("Ctrl+A -> F")));
    QVERIFY(catB != nullptr && catB->autoGenerated);
    QCOMPARE(catB->children.size(), size_t{3});
    QVERIFY(catF != nullptr && catF->autoGenerated);
    QCOMPARE(catF->children.size(), size_t{1});

    // Rename auto-generated category B cleanly via EditNode spec
    AddKeyBindingDialog::ResultSpec renameSpec;
    renameSpec.fullSequence = catB->fullSequence();
    renameSpec.parentNodeId = catB->parent->id;
    renameSpec.node.id = catB->id;
    renameSpec.node.type = KeyBindingNodeType::Category;
    renameSpec.node.displayName = QStringLiteral("Build Tools");
    renameSpec.node.context = QStringLiteral("Global");
    renameSpec.node.enabled = true;
    QVERIFY(page.applyDialogSpec(AddKeyBindingDialog::Mode::EditNode, renameSpec));

    KeyBindingNode* renamed = page.stagedTrie().findById(catB->id);
    QVERIFY(renamed != nullptr);
    QCOMPARE(renamed->displayName, QStringLiteral("Build Tools"));
    QVERIFY(!renamed->autoGenerated);
  }

  void testDelaySyncBidirectionalAndCancelRevert() {
    auto& kbm = KeyBindingManager::instance();
    WhichKeyPreferences initPrefs;
    initPrefs.popupDelayMs = 300;
    kbm.setPreferences(initPrefs, true);
    ConfigManager::instance().setWhatKeyDelayMs(300);

    // 1. Change Popup delay in Which-Key -> updates whatKeyDelaySpin; Cancel reverts both!
    {
      PreferencesDialog prefs(nullptr, /*lazyPages=*/false, /*initialPage=*/15);
      auto* kbDelay = prefs.keybindingsPage()->findChild<QSpinBox*>(QStringLiteral("whatKeyDelaySpin"));
      auto* wkDelay = prefs.whichKeyPage()->popupDelaySpin();
      QVERIFY(kbDelay != nullptr && wkDelay != nullptr);

      wkDelay->setValue(650);
      QCOMPARE(kbDelay->value(), 650);

      kbDelay->setValue(725);
      QCOMPARE(wkDelay->value(), 725);

      prefs.reject();
      QCOMPARE(ConfigManager::instance().whatKeyDelayMs(), 300);
      QCOMPARE(KeyBindingManager::instance().preferences().popupDelayMs, 300);
    }

    // 2. Edit Popup delay in Which-Key -> Apply commits both ConfigManager and [which_key].popup_delay_ms!
    {
      PreferencesDialog prefs(nullptr, /*lazyPages=*/false, /*initialPage=*/15);
      auto* kbDelay = prefs.keybindingsPage()->findChild<QSpinBox*>(QStringLiteral("whatKeyDelaySpin"));
      auto* wkDelay = prefs.whichKeyPage()->popupDelaySpin();
      wkDelay->setValue(475);
      QCOMPARE(kbDelay->value(), 475);
      prefs.apply();

      QCOMPARE(ConfigManager::instance().whatKeyDelayMs(), 475);
      QCOMPARE(KeyBindingManager::instance().preferences().popupDelayMs, 475);

      WhichKeyPreferences diskPrefs;
      QVERIFY(KeyBindingSerializer::loadPreferencesFromToml(
          ConfigManager::instance().configFilePath(), &diskPrefs));
      QCOMPARE(diskPrefs.popupDelayMs, 475);
    }

    // 3. Edit whatKeyDelaySpin in Keybindings -> Apply commits both without stale overwrite!
    {
      PreferencesDialog prefs(nullptr, /*lazyPages=*/false, /*initialPage=*/3);
      auto* kbDelay = prefs.keybindingsPage()->findChild<QSpinBox*>(QStringLiteral("whatKeyDelaySpin"));
      auto* wkDelay = prefs.whichKeyPage()->popupDelaySpin();
      kbDelay->setValue(525);
      QCOMPARE(wkDelay->value(), 525);
      prefs.apply();

      QCOMPARE(ConfigManager::instance().whatKeyDelayMs(), 525);
      QCOMPARE(KeyBindingManager::instance().preferences().popupDelayMs, 525);
    }
  }

  void testCancelDiscardApplyCommitSinglePopupImportExportAndInfiniteTimeout() {
    MainWindow mw;
    mw.show();
    QApplication::processEvents();

    // Verify strictly ONE WhichKeyPopup and ONE KeySequenceDispatcher exist on MainWindow.
    const auto popups = mw.findChildren<WhichKeyPopup*>();
    QCOMPARE(popups.size(), 1);
    const auto dispatchers = mw.findChildren<KeySequenceDispatcher*>();
    QCOMPARE(dispatchers.size(), 1);

    // 1. Staged edits + Cancel discard all changes cleanly.
    {
      PreferencesDialog prefs(&mw, /*lazyPages=*/false, /*initialPage=*/15);
      prefs.show();
      QApplication::processEvents();
      KeyBindingPreferencesPage* page = prefs.whichKeyPage();
      QVERIFY(page != nullptr);

      // Allow infinite timeout disables timeout spinbox cleanly.
      QVERIFY(page->sequenceTimeoutSpin()->isEnabled());
      page->allowInfiniteTimeoutCheck()->setChecked(true);
      QVERIFY(!page->sequenceTimeoutSpin()->isEnabled());
      page->allowInfiniteTimeoutCheck()->setChecked(false);
      QVERIFY(page->sequenceTimeoutSpin()->isEnabled());

      page->allowInfiniteTimeoutCheck()->setChecked(true);
      AddKeyBindingDialog::ResultSpec spec;
      spec.fullSequence = parseKeySequence(QStringLiteral("Ctrl+Alt -> Z"));
      spec.node.type = KeyBindingNodeType::Action;
      spec.node.displayName = QStringLiteral("Temp Cancel Action");
      spec.node.actionId = QStringLiteral("debug.continue");
      QVERIFY(page->applyDialogSpec(AddKeyBindingDialog::Mode::RecordSequence, spec));

      prefs.reject();
      QVERIFY(!KeyBindingManager::instance().preferences().allowInfiniteTimeout);
      QVERIFY(KeyBindingManager::instance().trie().findNode(
                  parseKeySequence(QStringLiteral("Ctrl+Alt -> Z"))) == nullptr);
    }

    // 2. Export, corrupt import rejection, valid import round-trip, and Apply commit to live manager + config.toml!
    {
      PreferencesDialog prefs(&mw, /*lazyPages=*/false, /*initialPage=*/15);
      prefs.show();
      QApplication::processEvents();
      KeyBindingPreferencesPage* page = prefs.whichKeyPage();

      AddKeyBindingDialog::ResultSpec spec;
      spec.fullSequence = parseKeySequence(QStringLiteral("Ctrl+Alt -> Y"));
      spec.node.type = KeyBindingNodeType::Action;
      spec.node.displayName = QStringLiteral("Persisted Action");
      spec.node.actionId = QStringLiteral("debug.continue");
      QVERIFY(page->applyDialogSpec(AddKeyBindingDialog::Mode::RecordSequence, spec));

      const QString exportPath = m_tmpDir->filePath(QStringLiteral("wk_export.json"));
      QVERIFY(page->exportToFilePath(exportPath));

      // Corrupt file import must fail WITHOUT destroying staged tree!
      const QString badPath = m_tmpDir->filePath(QStringLiteral("wk_corrupt.json"));
      {
        QFile bf(badPath);
        QVERIFY(bf.open(QIODevice::WriteOnly | QIODevice::Text));
        bf.write("{ not valid json");
      }
      QVERIFY(!page->importFromFilePath(badPath));
      QVERIFY(page->statusBanner()->isVisible());
      QVERIFY(page->stagedTrie().findNode(parseKeySequence(QStringLiteral("Ctrl+Alt -> Y"))) != nullptr);

      // Valid import round-trips cleanly
      page->stagedTrie().clear();
      QVERIFY(page->importFromFilePath(exportPath));
      QVERIFY(page->stagedTrie().findNode(parseKeySequence(QStringLiteral("Ctrl+Alt -> Y"))) != nullptr);

      page->allowInfiniteTimeoutCheck()->setChecked(true);
      prefs.apply();

      QVERIFY(KeyBindingManager::instance().preferences().allowInfiniteTimeout);
      QVERIFY(KeyBindingManager::instance().trie().findNode(
                  parseKeySequence(QStringLiteral("Ctrl+Alt -> Y"))) != nullptr);
      // Still strictly ONE popup on MainWindow after Apply!
      QCOMPARE(mw.findChildren<WhichKeyPopup*>().size(), 1);
    }
  }

  void testFontScaledRowHeightsAt10PtAnd14Pt() {
    for (int pt : {10, 14}) {
      QSettings s(ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
      s.setValue(QStringLiteral("appearance/ui_font_size"), pt);
      s.sync();
      ThemeManager::instance().applyThemeAndFonts();

      PreferencesDialog prefs(nullptr, /*lazyPages=*/false, /*initialPage=*/15);
      prefs.resize(1280, 720);
      prefs.show();
      QApplication::processEvents();

      KeyBindingPreferencesPage* page = prefs.whichKeyPage();
      QVERIFY(page != nullptr);
      const QModelIndex firstIdx = page->treeModel()->index(0, 0);
      QVERIFY(firstIdx.isValid());
      const int rowH = firstIdx.data(Qt::SizeHintRole).toSize().height();
      const int fmH = QFontMetrics(ThemeManager::uiFont()).height();
      QVERIFY2(rowH > fmH + 6,
               qPrintable(QStringLiteral("pt=%1 rowH=%2 fmH=%3").arg(pt).arg(rowH).arg(fmH)));

      if (pt == 14) {
        maybeDumpWidget(&prefs, QStringLiteral("dark_14pt_hierarchy"));
      }
    }
  }

 private:
  std::unique_ptr<QTemporaryDir> m_tmpDir;
  std::unique_ptr<ScopedEnvGuard> m_cfgGuard;
  std::unique_ptr<ScopedEnvGuard> m_xdgCfgGuard;
  std::unique_ptr<ScopedEnvGuard> m_xdgStateGuard;
  std::unique_ptr<ScopedEnvGuard> m_xdgCacheGuard;
};

QTEST_MAIN(TestWhichKeyPreferencesPage)
#include "test_which_key_preferences_page.moc"
