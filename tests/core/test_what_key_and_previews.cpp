/**
 * @file test_what_key_and_previews.cpp
 * @brief Focused behavioral tests for KeyChordDispatcher, WhatKeyPopup, Vim <leader> mode
 *        isolation, LspCompletionPopup side-by-side preview drawer, SnippetHoverCard, and
 *        C99/Lua multi-stroke chord registration.
 */

#include <QKeyEvent>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/editor/SnippetRegistry.hpp"
#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/input/KeyChordTrie.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/plugins/PluginHostBridge.hpp"
#include "gridlock/plugin_api.h"
#include "services/editor/TreeSitterService.hpp"
#include "ui/dialogs/debugger/ConditionalBreakpointDialog.hpp"
#include "ui/editor/EditorController.hpp"
#include "ui/editor/EditorViewport.hpp"
#include "ui/input/KeyChordDispatcher.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/editor/SnippetHoverCard.hpp"
#include "ui/views/editor/SourceCodeView.hpp"
#include "ui/widgets/WhatKeyPopup.hpp"
#include "ui/widgets/mpi/MpiDiagnosticsWidget.hpp"

using namespace gridlock;
using namespace gridlock::core;
using namespace gridlock::core::input;
using namespace gridlock::ui;

namespace {

int g_c99ChordInvocations = 0;

GridLockStatus GRIDLOCK_CALL testC99GitBlameCmd(void* /*ctx*/,
                                                const char* /*cmdId*/,
                                                const char* /*args*/) {
  ++g_c99ChordInvocations;
  return GRIDLOCK_OK;
}

}  // namespace

class TestWhatKeyAndPreviews : public QObject {
  Q_OBJECT

 private:
  QTemporaryDir m_isolatedCfgDir;

 private slots:
  void initTestCase() {
    QVERIFY(m_isolatedCfgDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", m_isolatedCfgDir.path().toUtf8());
    ConfigManager::s_configDirOverride().clear();
    QVERIFY(core::editor::SnippetRegistry::ensureGlobalSnippetsSeeded());
  }

  void chordResolutionSnippetExpansionWhatKeyTimeoutAndCancellation() {
    SourceCodeView view;
    view.resize(700, 420);
    view.setCurrentFile(QStringLiteral("/tmp/chord_test.cpp"));
    view.setSourceCode(QStringLiteral("int main() {\n  \n}\n"));
    QVERIFY(view.editorController() != nullptr);
    view.editorController()->set_vim_mode_enabled(true);
    view.editorController()->vim_handler().set_mode(
        core::editor::VimMode::Normal, &view.bufferEngine(), view.editorViewport());
    view.show();

    KeyChordDispatcher dispatcher;
    dispatcher.setStandaloneEditor(&view);
    dispatcher.setWhatKeyDelayMs(30);

    // 1. Space -> d -> b toggles breakpoint on line 1 without mutating buffer text
    const QString initialText = view.toPlainText();
    QVERIFY(!view.hasBreakpoint(1));

    QKeyEvent spc(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier, QStringLiteral(" "));
    QKeyEvent keyD(QEvent::KeyPress, Qt::Key_D, Qt::NoModifier, QStringLiteral("d"));
    QKeyEvent keyB(QEvent::KeyPress, Qt::Key_B, Qt::NoModifier, QStringLiteral("b"));
    QVERIFY(dispatcher.processKeyEvent(&spc, &view));
    QVERIFY(dispatcher.hasPendingPrefix());
    QVERIFY(dispatcher.processKeyEvent(&keyD, &view));
    QVERIFY(dispatcher.hasPendingPrefix());
    QVERIFY(dispatcher.processKeyEvent(&keyB, &view));
    QVERIFY(!dispatcher.hasPendingPrefix());
    QVERIFY(view.hasBreakpoint(1));
    QCOMPARE(view.toPlainText(), initialText);

    // 2. Prefix timeout opens WhatKeyPopup, and Escape cancels cleanly without mutation
    QVERIFY(dispatcher.processKeyEvent(&spc, &view));
    QVERIFY(dispatcher.processKeyEvent(&keyD, &view));
    QTRY_VERIFY_WITH_TIMEOUT(dispatcher.whatKeyPopup()->isVisible(), 400);
    QCOMPARE(dispatcher.whatKeyPopup()->breadcrumb(), QStringLiteral("SPC d -"));
    QVERIFY(!dispatcher.whatKeyPopup()->entries().isEmpty());

    QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QVERIFY(dispatcher.processKeyEvent(&esc, &view));
    QVERIFY(!dispatcher.hasPendingPrefix());
    QVERIFY(!dispatcher.whatKeyPopup()->isVisible());
    QCOMPARE(view.toPlainText(), initialText);

    // 3. Dead-end unbound key cancels chord without leaking 'z' into buffer
    QVERIFY(dispatcher.processKeyEvent(&spc, &view));
    QVERIFY(dispatcher.processKeyEvent(&keyD, &view));
    QKeyEvent deadZ(QEvent::KeyPress, Qt::Key_Z, Qt::NoModifier, QStringLiteral("z"));
    QVERIFY(dispatcher.processKeyEvent(&deadZ, &view));
    QVERIFY(!dispatcher.hasPendingPrefix());
    QCOMPARE(view.toPlainText(), initialText);

    // 4. Snippet chord Space -> s -> m expands mpi_init and activates SnippetSession
    view.setCursorPosition(2, 2);
    view.editorController()->vim_handler().set_mode(
        core::editor::VimMode::Normal, &view.bufferEngine(), view.editorViewport());
    QKeyEvent keyS(QEvent::KeyPress, Qt::Key_S, Qt::NoModifier, QStringLiteral("s"));
    QKeyEvent keyM(QEvent::KeyPress, Qt::Key_M, Qt::NoModifier, QStringLiteral("m"));
    QVERIFY(dispatcher.processKeyEvent(&spc, &view));
    QVERIFY(dispatcher.processKeyEvent(&keyS, &view));
    QVERIFY(dispatcher.processKeyEvent(&keyM, &view));
    QVERIFY(view.toPlainText().contains(QStringLiteral("MPI_Init(&argc, &argv);")));
    QVERIFY(view.snippetSession().isActive());
  }

  void vimModeIsolationInsertVsNormal() {
    SourceCodeView view;
    view.resize(640, 360);
    view.setCurrentFile(QStringLiteral("/tmp/mode_isolation.cpp"));
    view.setSourceCode(QStringLiteral("int x = 0;\n"));
    view.editorController()->set_vim_mode_enabled(true);

    KeyChordDispatcher dispatcher;
    dispatcher.setStandaloneEditor(&view);

    // In Vim Insert mode, Space must NOT be intercepted as <leader>
    view.editorController()->vim_handler().set_mode(
        core::editor::VimMode::Insert, &view.bufferEngine(), view.editorViewport());
    QKeyEvent spcInsert(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier, QStringLiteral(" "));
    QVERIFY(!dispatcher.processKeyEvent(&spcInsert, &view));
    QVERIFY(!dispatcher.hasPendingPrefix());
    QVERIFY(view.editorController()->dispatch_key_press(&spcInsert));
    QVERIFY(view.toPlainText().startsWith(QStringLiteral(" int x = 0;")));

    // In Vim Normal mode, Space IS intercepted as <leader>
    view.editorController()->vim_handler().set_mode(
        core::editor::VimMode::Normal, &view.bufferEngine(), view.editorViewport());
    QKeyEvent spcNormal(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier, QStringLiteral(" "));
    QVERIFY(dispatcher.processKeyEvent(&spcNormal, &view));
    QVERIFY(dispatcher.hasPendingPrefix());
    dispatcher.resetChordState(false);
  }

  void lspCompletionPopupPreviewDrawerLiveSnippetAndSymbolUpdates() {
    LspCompletionPopup popup;
    popup.setPreviewDrawerEnabled(true, false);

    ClangdLspClient::LspCompletionItem snipItem;
    snipItem.label = QStringLiteral("mpi_init");
    snipItem.insertText = QStringLiteral(
        "MPI_Init(&argc, &argv);\nint ${1:rank} = 0;\nMPI_Finalize();");
    snipItem.kindLabel = QStringLiteral("Snippet");
    snipItem.detailType = QStringLiteral("MPI scaffold");
    snipItem.isSnippet = true;
    snipItem.documentation = QStringLiteral("MPI_Init / MPI_Finalize scaffold");
    snipItem.snippetName = QStringLiteral("MPI Boilerplate");
    snipItem.snippetVersion = QStringLiteral("1.0.0");
    snipItem.snippetLanguage = QStringLiteral("cpp");
    snipItem.snippetPackOrigin = QStringLiteral("Global");

    ClangdLspClient::LspCompletionItem symItem;
    symItem.label = QStringLiteral("MPI_Allreduce");
    symItem.insertText = QStringLiteral("MPI_Allreduce()");
    symItem.kindLabel = QStringLiteral("Function");
    symItem.detailType = QStringLiteral("int (const void *, void *, int, ...)");

    popup.setItems({snipItem, symItem});
    popup.positionBelow(QPoint(120, 120));
    popup.show();

    QVERIFY(popup.previewDrawerWidget() != nullptr);
    QVERIFY(popup.previewDrawerWidget()->isVisible());
    // Preview drawer must NEVER overlap LspCompletionPopup itself (even on narrow screens).
    QVERIFY(!popup.frameGeometry().intersects(popup.previewDrawerWidget()->frameGeometry()));
    QVERIFY(popup.previewDrawerTitleText().contains(QStringLiteral("MPI Boilerplate")));
    QVERIFY(popup.previewDrawerTitleText().contains(QStringLiteral("[mpi_init]")));
    QVERIFY(popup.previewDrawerMetaText().contains(QStringLiteral("CPP")));
    QVERIFY(popup.previewDrawerBodyText().contains(QStringLiteral("MPI_Init(&argc, &argv);")));

    // Down-arrow selection switches drawer to LSP symbol & resolved documentation
    popup.selectNext();
    popup.applyResolvedDocumentation(
        1, QStringLiteral("Combines values from all processes and distributes the result."));
    QCOMPARE(popup.previewDrawerTitleText(), QStringLiteral("MPI_Allreduce"));
    QVERIFY(popup.previewDrawerBodyText().contains(
        QStringLiteral("Combines values from all processes")));

    // Toggle drawer closed & back open
    popup.togglePreviewDrawer();
    QVERIFY(!popup.previewDrawerWidget()->isVisible());
    popup.togglePreviewDrawer();
    QVERIFY(popup.previewDrawerWidget()->isVisible());
    popup.hide();
  }

  void snippetHoverCardInEditorAndWhatKey() {
    SourceCodeView view;
    view.resize(700, 360);
    view.setCurrentFile(QStringLiteral("/tmp/hover_demo.cpp"));
    view.setSourceCode(QStringLiteral("omp_par\n"));
    view.show();

    // Hover over line 1 token "omp_par" (just to the right of the gutter)
    const QPoint tokenPos(view.lineNumberAreaWidth() + 24,
                          static_cast<int>(view.editorViewport()->top_padding_px()) + 6);
    QVERIFY(view.previewSnippetHoverAtPos(tokenPos, QPoint(200, 200)));
    QVERIFY(view.snippetHoverCard() != nullptr);
    QVERIFY(view.snippetHoverCard()->isVisible());
    QVERIFY(view.snippetHoverCard()->headerTitleText().contains(QStringLiteral("[omp_par]")));
    QVERIFY(view.snippetHoverCard()->renderedPreviewPlainText().contains(
        QStringLiteral("#pragma omp parallel for schedule(static)")));

    // Dismisses cleanly on leave
    view.dismissSnippetHoverCard();
    QVERIFY(!view.snippetHoverCard()->isVisible());

    // Hovering a snippet entry in WhatKeyPopup also triggers SnippetHoverCard
    KeyChordTrie trie;
    trie.populateDefaults();
    const auto sMenu = trie.evaluate(KeyStroke::parseSequence(QStringLiteral("<leader> s")), true);
    QCOMPARE(sMenu.disposition, KeyChordDisposition::PendingPrefix);

    WhatKeyPopup wk;
    wk.showChordMenu(sMenu.breadcrumb, sMenu.children, QStringLiteral("/tmp/hover_demo.cpp"));
    int mpiIdx = -1;
    for (int i = 0; i < wk.entries().size(); ++i) {
      if (wk.entries()[i].snippetPrefix == QStringLiteral("mpi_init")) {
        mpiIdx = i;
        break;
      }
    }
    QVERIFY(mpiIdx >= 0);
    QVERIFY(wk.previewSnippetAtEntry(mpiIdx, QPoint(260, 260)));
    QVERIFY(wk.snippetHoverCard() != nullptr);
    QVERIFY(wk.snippetHoverCard()->isVisible());
    QVERIFY(wk.snippetHoverCard()->headerTitleText().contains(QStringLiteral("[mpi_init]")));
    wk.dismiss();
  }

  void c99AndLuaMultiStrokeChordsAppearInKeyChordTrie() {
    GdbRankCoordinator coord;
    plugins::PluginHostBridge bridge(&coord);
    plugins::PluginBindingContext bindingCtx;
    bindingCtx.bridge = &bridge;
    bindingCtx.numericPluginId = 42u;
    bindingCtx.pluginId = QStringLiteral("test.chord_plugin");
    const gridlock_host_api_t api = bridge.makeHostApi(&bindingCtx);
    bindingCtx.boundApi = &api;
    QVERIFY(api.keymap != nullptr);
    QVERIFY(api.keymap->register_chord_group != nullptr);
    QVERIFY(api.keymap->set_snippet_keymap != nullptr);

    g_c99ChordInvocations = 0;
    gridlock_command_desc_t cmd{};
    cmd.struct_size = sizeof(cmd);
    cmd.command_id_utf8 = "git_plugin.blame_line";
    cmd.title_utf8 = "Git Blame Current Line";
    cmd.callback = &testC99GitBlameCmd;
    QCOMPARE(api.keymap->register_command(api.host_ctx, &cmd), GRIDLOCK_OK);

    QCOMPARE(api.keymap->register_chord_group(
                 api.host_ctx, GRIDLOCK_KEYMAP_MODE_NORMAL, "<leader> g", "+Git"),
             GRIDLOCK_OK);

    gridlock_keymap_desc_t km1{};
    km1.struct_size = sizeof(km1);
    km1.mode = GRIDLOCK_KEYMAP_MODE_NORMAL;
    km1.lhs_utf8 = "<leader> g b";
    km1.command_id_utf8 = "git_plugin.blame_line";
    km1.desc_utf8 = "Blame Line";
    QCOMPARE(api.keymap->set_keymap(api.host_ctx, &km1), GRIDLOCK_OK);

    gridlock_keymap_desc_t km2{};
    km2.struct_size = sizeof(km2);
    km2.mode = GRIDLOCK_KEYMAP_MODE_GLOBAL;
    km2.lhs_utf8 = "ctrl+x m";
    km2.command_id_utf8 = "git_plugin.blame_line";
    km2.desc_utf8 = "Emacs Git Action";
    QCOMPARE(api.keymap->set_keymap(api.host_ctx, &km2), GRIDLOCK_OK);

    QCOMPARE(api.keymap->set_snippet_keymap(
                 api.host_ctx, GRIDLOCK_KEYMAP_MODE_NORMAL, "<leader> g s", "fori", "Git Loop"),
             GRIDLOCK_OK);

    KeyChordDispatcher dispatcher;
    dispatcher.setPluginBridge(&bridge);

    // Verify `<leader>` root menu shows `+Git` group
    const auto leaderMenu = dispatcher.trie().evaluate(
        KeyStroke::parseSequence(QStringLiteral("<leader>")), true);
    bool foundGitGroup = false;
    for (const auto& c : leaderMenu.children) {
      if (c.keycap == QStringLiteral("g") && c.isGroup && c.label == QStringLiteral("+Git")) {
        foundGitGroup = true;
      }
    }
    QVERIFY(foundGitGroup);

    // Verify `ctrl+x m` resolves globally even when allowLeaderChords == false
    const auto ctrlXLeaf = dispatcher.trie().evaluate(
        KeyStroke::parseSequence(QStringLiteral("ctrl+x m")), false);
    QCOMPARE(ctrlXLeaf.disposition, KeyChordDisposition::MatchedLeaf);
    QCOMPARE(ctrlXLeaf.leaf.commandId, QStringLiteral("git_plugin.blame_line"));

    // Dispatch `Ctrl+X -> m` and verify C99 plugin callback executes
    SourceCodeView view;
    dispatcher.setStandaloneEditor(&view);
    QKeyEvent ctrlX(QEvent::KeyPress, Qt::Key_X, Qt::ControlModifier);
    QKeyEvent keyM(QEvent::KeyPress, Qt::Key_M, Qt::NoModifier, QStringLiteral("m"));
    QVERIFY(dispatcher.processKeyEvent(&ctrlX, &view));
    QVERIFY(dispatcher.processKeyEvent(&keyM, &view));
    QCOMPARE(g_c99ChordInvocations, 1);
  }

  void allDefaultKeyChordTrieBindingsResolveToLiveHandlers() {
    QTemporaryDir isoCfg;
    QVERIFY(isoCfg.isValid());
    auto& cfg = ConfigManager::instance();
    const QString prevCfg = cfg.hasConfigDirectoryOverride() ? cfg.configDirectory() : QString();
    cfg.setConfigDirectoryOverride(isoCfg.path());
    const auto restore = qScopeGuard([&]() { cfg.setConfigDirectoryOverride(prevCfg); });

    MainWindow mw;
    KeyChordDispatcher* dispatcher = mw.keyChordDispatcher();
    QVERIFY(dispatcher != nullptr);

    KeyChordTrie defaultTrie;
    defaultTrie.populateDefaults();
    const auto leaves = defaultTrie.allBoundLeaves();
    QVERIFY2(!leaves.isEmpty(), "Default KeyChordTrie must contain bound chords");

    for (const auto& leaf : leaves) {
      QVERIFY2(!leaf.commandId.isEmpty(), qPrintable(leaf.title));
      QVERIFY2(dispatcher->hasHandlerForCommand(leaf.commandId),
               qPrintable(QStringLiteral("Default KeyChordTrie command '%1' (%2) has no live handler")
                              .arg(leaf.commandId, leaf.title)));
    }

    // Verify formerly no-op Ctrl+K Ctrl+C comments the active editor line.
    SourceCodeView view;
    view.setCurrentFile(isoCfg.filePath(QStringLiteral("chord_comment.cpp")));
    view.setSourceCode(QStringLiteral("int x = 42;\n"));
    view.setCursorByteOffset(0);
    KeyChordDispatcher standalone;
    standalone.setStandaloneEditor(&view);
    QKeyEvent ctrlK(QEvent::KeyPress, Qt::Key_K, Qt::ControlModifier);
    QKeyEvent ctrlC(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier);
    QVERIFY(standalone.processKeyEvent(&ctrlK, &view));
    QVERIFY(standalone.processKeyEvent(&ctrlC, &view));
    QVERIFY2(view.toPlainText().startsWith(QStringLiteral("//")), qPrintable(view.toPlainText()));

    // Verify formerly no-op MPI chord opens Collective Alignment view on MainWindow.
    mw.openMpiCollectiveQueueView();
    QVERIFY(mw.mpiDiagnosticsWidget() != nullptr);
    QCOMPARE(mw.mpiDiagnosticsWidget()->activeSubView(),
             MpiDiagnosticsWidget::DiagnosticsSubView::CollectiveAlignment);
  }

  void editorPrefsRainbowBracketsDataDocAndShowWhitespaceLiveToggle() {
    QTemporaryDir isoCfg;
    QVERIFY(isoCfg.isValid());
    auto& cfg = ConfigManager::instance();
    const QString prevCfg = cfg.hasConfigDirectoryOverride() ? cfg.configDirectory() : QString();
    cfg.setConfigDirectoryOverride(isoCfg.path());
    const auto restore = qScopeGuard([&]() { cfg.setConfigDirectoryOverride(prevCfg); });

    cfg.setRainbowBracketsEnabled(true);
    cfg.setDataDocHighlightingEnabled(true);
    cfg.setShowWhitespaceEnabled(false);

    SourceCodeView view;
    view.resize(480, 240);
    view.setCurrentFile(isoCfg.filePath(QStringLiteral("config.toml")));
    view.setSourceCode(QStringLiteral("[editor]\nitems = [1, (2 + 3)]\n"));
    view.show();

    QVERIFY(view.rainbowBracketsEnabled());
    QVERIFY(view.editorViewport()->rainbow_brackets_enabled());
    QVERIFY(!view.editorViewport()->layout_cache().line_rainbow_formats(1).isEmpty());
    QVERIFY(!view.showWhitespaceEnabled());
    QVERIFY(!view.editorViewport()->show_whitespace());
    QVERIFY(view.dataDocHighlightingEnabled());

    // Wait for initial TOML highlight batch to land.
    QTRY_VERIFY_WITH_TIMEOUT(
        !view.editorViewport()->layout_cache().line_formats(0).isEmpty(), 2000);

    // 1. Live toggle Rainbow Brackets OFF -> immediately clears rainbow formats.
    cfg.setRainbowBracketsEnabled(false);
    QVERIFY(!view.rainbowBracketsEnabled());
    QVERIFY(!view.editorViewport()->rainbow_brackets_enabled());
    QVERIFY(view.editorViewport()->layout_cache().line_rainbow_formats(1).isEmpty());

    // Toggle back ON -> restores rainbow formats immediately.
    cfg.setRainbowBracketsEnabled(true);
    QVERIFY(view.rainbowBracketsEnabled());
    QVERIFY(!view.editorViewport()->layout_cache().line_rainbow_formats(1).isEmpty());

    // 2. Live toggle Show Whitespace ON -> OFF updates viewport state immediately.
    cfg.setShowWhitespaceEnabled(true);
    QVERIFY(view.showWhitespaceEnabled());
    QVERIFY(view.editorViewport()->show_whitespace());
    cfg.setShowWhitespaceEnabled(false);
    QVERIFY(!view.showWhitespaceEnabled());
    QVERIFY(!view.editorViewport()->show_whitespace());

    // 3. Live toggle data_doc highlighting OFF -> clears TOML highlighting; ON -> restores it.
    cfg.setDataDocHighlightingEnabled(false);
    QVERIFY(!view.dataDocHighlightingEnabled());
    QVERIFY(view.editorViewport()->layout_cache().line_formats(0).isEmpty());

    cfg.setDataDocHighlightingEnabled(true);
    QVERIFY(view.dataDocHighlightingEnabled());
    QTRY_VERIFY_WITH_TIMEOUT(
        !view.editorViewport()->layout_cache().line_formats(0).isEmpty(), 2000);
  }
};

QTEST_MAIN(TestWhatKeyAndPreviews)
#include "test_what_key_and_previews.moc"
