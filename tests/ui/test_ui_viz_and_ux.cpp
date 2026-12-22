/** @file test_ui_viz_and_ux.cpp @brief Scientific visualization, editor UX, LSP, Command Palette, Calculator, and keybind UI tests. */
#include "test_ui.hpp"
#include <QDir>
#include <QtWidgets>
#include <QtTest/QtTest>
#include <atomic>
#include <cmath>
#include <limits>
#include <type_traits>
#include <utility>
#include "../../src/core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../src/core/hpc/IBackendCoordinator.hpp"
#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/core/managers/SessionManager.hpp"
#include "../../src/core/managers/ShortcutManager.hpp"
#include "../../src/core/managers/ThemeManager.hpp"
#include "../../src/core/lsp/ClangdLspClient.hpp"
#include "../../src/core/utils/SearchEverywhereEngine.hpp"
#include "../../src/ui/EditorTabManager.hpp"
#include "../../src/ui/widgets/console/GdbConsoleWidget.hpp"
#include "../../src/ui/mainwindow/MainWindow.hpp"
#include "../../src/ui/dialogs/plotter/ArrayPlotDialog.hpp"
#include "../../src/ui/dialogs/project/ProjectSettingsDialog.hpp"
#include "../../src/ui/dialogs/debugger/AttachProcessDialog.hpp"
#include "../../src/ui/dialogs/search/CommandPaletteDialog.hpp"
#include "../../src/ui/dialogs/tutorial/TutorialDialog.hpp"
#include "../../src/ui/dialogs/debugger/ConditionalBreakpointDialog.hpp"
#include "../../src/ui/dialogs/graph/PointerGraphDialog.hpp"
#include "../../src/ui/dialogs/preferences/PreferencesDialog.hpp"
#include "../../src/ui/dialogs/calculator/ProgrammerCalculatorDialog.hpp"
#include "../../src/ui/dialogs/memory/StructLayoutDialog.hpp"
#include "../../src/ui/docks/TerminalDockWidget.hpp"
#include "../../src/ui/docks/VariablesDockWidget.hpp"
#include "../../src/ui/views/editor/CsvTablePreviewWidget.hpp"
#include "../../src/ui/views/disassembly/DisassemblyView.hpp"
#include "../../src/ui/views/memory/MemView.hpp"
#include "../../src/ui/views/memory/RegisterView.hpp"
#include "../../src/ui/views/editor/SourceCodeView.hpp"
#include "../../src/ui/widgets/mpi/DifferentialGrid.hpp"
#include "../../src/ui/widgets/console/HpcConsoleWidget.hpp"
#include "../../src/ui/widgets/explorer/ProjectExplorerWidget.hpp"
#include "../../src/ui/widgets/ReferenceManualWidget.hpp"

namespace {
inline QString resolveTutorialPath(const QString& r) { return QFileInfo::exists(r) ? r : (QStringLiteral("../") + r); }
inline QString readTutorialFile(const QString& r) { QFile f(resolveTutorialPath(r)); return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString(); }
template <typename T> auto callSavePersistedTheme(T& tm, int) -> decltype(tm.savePersistedTheme(), void()) { tm.savePersistedTheme(); } template <typename T> void callSavePersistedTheme(T&, ...) {}
template <typename T> auto callLoadPersistedTheme(T& tm, int) -> decltype(tm.loadPersistedTheme()) { return tm.loadPersistedTheme(); } template <typename T> int callLoadPersistedTheme(T&, ...) { return 0; }
template <typename T> auto callEditorCompletionsAtLine(T* v, int l, const QString& p, int) -> decltype(v->editorCompletionsAtLine(l, p)) { return v->editorCompletionsAtLine(l, p); } template <typename T> int callEditorCompletionsAtLine(T*, int, const QString&, ...) { return 0; }
template <typename T> auto callTriggerCompletionPopup(T* v, const QString& p, int l, int) -> decltype(v->triggerCompletionPopupAtCursor(p, l), void()) { v->triggerCompletionPopupAtCursor(p, l); } template <typename T> void callTriggerCompletionPopup(T*, const QString&, int, ...) {}
template <typename C, typename... A> auto callCompleteDetailed(int, A&&... a) -> decltype(C::completeDetailedAtLine(std::forward<A>(a)...)) { return C::completeDetailedAtLine(std::forward<A>(a)...); } template <typename C, typename... A> int callCompleteDetailed(long, A&&...) { return 0; }
template <typename T> void verifyCompletions(const T& c) { if constexpr (!std::is_same_v<std::decay_t<T>, int>) { QVERIFY(!c.isEmpty() && c.contains(QStringLiteral("id")) && c.contains(QStringLiteral("coords"))); } }
template <typename T> void verifyDetailed(const T& items) { if constexpr (!std::is_same_v<std::decay_t<T>, int>) { QVERIFY(!items.isEmpty()); bool fId = false, fCoords = false; for (const auto& it : items) { if (it.label == QStringLiteral("id")) { fId = true; QCOMPARE(it.kindLabel, QStringLiteral("Field")); QCOMPARE(it.detailType, QStringLiteral("int")); } else if (it.label == QStringLiteral("coords")) { fCoords = true; QCOMPARE(it.kindLabel, QStringLiteral("Field")); QVERIFY(!it.detailType.isEmpty()); } } QVERIFY(fId && fCoords); } }
template <typename T, typename M> void verifyLoadedTheme(const T&, M& tm) { if constexpr (!std::is_same_v<std::decay_t<T>, int>) { QCOMPARE(tm.activeThemeId(), QStringLiteral("tokyo_night")); } }
}  // namespace
void TestMainWindowUI::testClangdLspBreakpointExpressionCompletion() {
    const QString inspectionPath = resolveTutorialPath(QStringLiteral("tutorial/inspection_demo.cpp")), deadlockPath = resolveTutorialPath(QStringLiteral("tutorial/deadlock_ring.cpp"));
    const QString inspectionSource = readTutorialFile(QStringLiteral("tutorial/inspection_demo.cpp")), deadlockSource = readTutorialFile(QStringLiteral("tutorial/deadlock_ring.cpp"));
    QVERIFY(!inspectionSource.isEmpty() && !deadlockSource.isEmpty());
    int zeroLine = -1, zeroCol = -1; const QString spliced = gridlock::core::ClangdLspClient::buildVirtualCompletionDocument(inspectionSource, 18, QStringLiteral("data[i]."), &zeroLine, &zeroCol);
    const QStringList splicedLines = spliced.split(QLatin1Char('\n')); QVERIFY(zeroLine == 17 && zeroCol >= 8 && zeroLine < splicedLines.size() && splicedLines.at(zeroLine).left(zeroCol).endsWith(QStringLiteral("data[i].")));
    gridlock::ui::ConditionalBreakpointDialog dialog; dialog.setSourceDocumentContext(inspectionPath, inspectionSource, 18);
    const QStringList items1 = dialog.completionsForExpression(QStringLiteral("data[i].")), items2 = dialog.completionsForExpression(QStringLiteral("data[i].coords."));
    QVERIFY(items1.contains(QStringLiteral("id")) && items1.contains(QStringLiteral("values")) && items1.contains(QStringLiteral("coords")) && items2.contains(QStringLiteral("x")) && items2.contains(QStringLiteral("y")) && items2.contains(QStringLiteral("z")));
    dialog.applyQuickPreset(QStringLiteral("data[i].")); dialog.applyCompletionItem(QStringLiteral("coords")); QCOMPARE(dialog.condition(), QStringLiteral("data[i].coords"));
    dialog.setSourceDocumentContext(deadlockPath, deadlockSource, 34); const QString joined3 = dialog.completionsForExpression(QStringLiteral("send_buf.")).join(QLatin1Char('|'));
    QVERIFY2(joined3.contains(QStringLiteral("data")) && joined3.contains(QStringLiteral("size")), qPrintable(joined3));
    QTemporaryDir lspDir; QVERIFY(lspDir.isValid()); const QString hdrFile = lspDir.filePath(QStringLiteral("math_ops.hpp")), cppFile = lspDir.filePath(QStringLiteral("caller.cpp"));
    { QFile hf(hdrFile); QVERIFY(hf.open(QIODevice::WriteOnly)); hf.write("#pragma once\nstruct Vec2 {\n  double x;\n  double y;\n  double lengthSq() const { return x * x + y * y; }\n};\n"); QFile cf(cppFile); QVERIFY(cf.open(QIODevice::WriteOnly)); cf.write("#include \"math_ops.hpp\"\nint main() {\n  Vec2 v{3.0, 4.0};\n  int bad = \"not_an_int\";\n  return static_cast<int>(v.lengthSq()) + bad;\n}\n"); }
    auto& mw = gridlock::tests::acquireSharedMainWindow(); mw.loadSourceFile(cppFile); auto* tabMgr = mw.findChild<gridlock::ui::EditorTabManager*>(); QVERIFY(tabMgr && tabMgr->currentSourceCodeView());
    auto* callerView = tabMgr->currentSourceCodeView(); QTRY_VERIFY_WITH_TIMEOUT(!callerView->diagnostics().isEmpty(), 4000);
    callerView->setCursorPosition(5, 29); QKeyEvent f12Press(QEvent::KeyPress, Qt::Key_F12, Qt::NoModifier); QApplication::sendEvent(callerView, &f12Press);
    QVERIFY(QFileInfo(tabMgr->currentSourceCodeView()->currentFile()).fileName() == QStringLiteral("math_ops.hpp") && tabMgr->currentSourceCodeView()->currentLineNumber() == 5);
}
void TestMainWindowUI::testCommandPaletteFuzzyAndNavigation() {
    using gridlock::ui::CommandPaletteDialog; using gridlock::ui::PaletteItem;
    QVector<int> dtpIdx, drIdx, badIdx, mwcIdx, grcIdx;
    const int dtpExact = CommandPaletteDialog::fuzzyScore(QStringLiteral("dtp"), QStringLiteral("Debug: Attach to Process..."), &dtpIdx), dtpLoose = CommandPaletteDialog::fuzzyScore(QStringLiteral("dtp"), QStringLiteral("Edit: Copy desktop path"));
    const int drExact = CommandPaletteDialog::fuzzyScore(QStringLiteral("dr.cpp"), QStringLiteral("tutorial/deadlock_ring.cpp"), &drIdx), drLoose = CommandPaletteDialog::fuzzyScore(QStringLiteral("dr.cpp"), QStringLiteral("src/core/hpc/DeadlockAnalyzer.cpp"));
    const int mwcUpper = CommandPaletteDialog::fuzzyScore(QStringLiteral("MWC"), QStringLiteral("src/ui/MainWindowCohesion.cpp"), &mwcIdx), mwcLower = CommandPaletteDialog::fuzzyScore(QStringLiteral("mwc"), QStringLiteral("src/ui/MainWindowCohesion.cpp")), mwcOther = CommandPaletteDialog::fuzzyScore(QStringLiteral("MWC"), QStringLiteral("src/ui/MainWindowPerspectives.cpp"));
    const int grcCamel = CommandPaletteDialog::fuzzyScore(QStringLiteral("gRC"), QStringLiteral("GdbRankCoordinator"), &grcIdx);
    const int srcScore = CommandPaletteDialog::fuzzyScore(QStringLiteral("main"), QStringLiteral("src/main.cpp")), objScore = CommandPaletteDialog::fuzzyScore(QStringLiteral("main"), QStringLiteral("builddir/main.cpp.o"));
    QVERIFY(dtpExact > 0 && dtpExact > dtpLoose && dtpIdx.size() == 3 && drExact > 0 && drExact > drLoose && drIdx.size() == 6 && CommandPaletteDialog::fuzzyScore(QStringLiteral("zqx_nomatch"), QStringLiteral("tutorial/deadlock_ring.cpp"), &badIdx) == -1 && badIdx.isEmpty());
    QVERIFY(mwcUpper > 0 && mwcLower > 0 && mwcUpper > mwcOther && mwcIdx.size() == 3 && grcCamel > 0 && grcIdx.size() == 3 && srcScore > objScore);
    // Verify strict weak ordering (irreflexivity, asymmetry, transitivity) across mixed static & dynamic palette hits.
    struct MockKey { int score; qsizetype len; bool dyn; int idx; };
    const QVector<MockKey> keys = {
        {100, 10, false, 0}, {100, 12, true, 1}, {100, 5, false, 2},
        {100, 5, true, 0},   {100, 5, false, 1}, {80, 3, true, 3},
    };
    auto cmp = [](const MockKey& a, const MockKey& b) {
        return CommandPaletteDialog::compareScoredOrder(a.score, a.len, a.dyn, a.idx, b.score, b.len, b.dyn, b.idx, true);
    };
    for (int i = 0; i < keys.size(); ++i) {
        QVERIFY(!cmp(keys[i], keys[i]));
        for (int j = 0; j < keys.size(); ++j) {
            if (cmp(keys[i], keys[j])) QVERIFY(!cmp(keys[j], keys[i]));
            for (int k = 0; k < keys.size(); ++k) {
                if (cmp(keys[i], keys[j]) && cmp(keys[j], keys[k])) QVERIFY(cmp(keys[i], keys[k]));
            }
        }
    }
    // Verify unified ThemePalettes polarity & swatches for solarized_dark (dark) and paper_nord (light).
    QCOMPARE(gridlock::core::ThemeManager::polarityForTheme(u"solarized_dark"), gridlock::core::managers::ThemePolarity::Dark);
    QCOMPARE(gridlock::core::ThemeManager::polarityForTheme(u"paper_nord"), gridlock::core::managers::ThemePolarity::Light);
    QVERIFY(!gridlock::core::ThemeManager::isLightTheme(QStringLiteral("solarized_dark")));
    QVERIFY(gridlock::core::ThemeManager::isLightTheme(QStringLiteral("paper_nord")));
    QVERIFY(gridlock::core::ThemeManager::themeSwatchColors(QStringLiteral("solarized_dark")) !=
            gridlock::core::ThemeManager::themeSwatchColors(QStringLiteral("solarized_light")));
    QVERIFY(gridlock::core::ThemeManager::themeSwatchColors(QStringLiteral("paper_nord")) !=
            gridlock::core::ThemeManager::themeSwatchColors(QStringLiteral("nord_dark")));
    int firedId = -1; CommandPaletteDialog palette;
    palette.setItems({{PaletteItem::Category::Action, QStringLiteral("Debug: Attach to Process..."), QStringLiteral("Menu -> File"), QStringLiteral("Ctrl+Alt+P"), [&]() { firedId = 1; }}, {PaletteItem::Category::Action, QStringLiteral("Tools: Build Target"), QStringLiteral("Menu -> Tools"), QStringLiteral("Ctrl+B"), [&]() { firedId = 2; }}, {PaletteItem::Category::File, QStringLiteral("tutorial/deadlock_ring.cpp"), QStringLiteral("tutorial"), QStringLiteral("C/C++"), [&]() { firedId = 3; }}, {PaletteItem::Category::Symbol, QStringLiteral("DeeplyNested"), QStringLiteral("inspection_demo.cpp:6"), QStringLiteral("Struct"), [&]() { firedId = 4; }}, {PaletteItem::Category::Rank, QStringLiteral("Rank 2"), QStringLiteral("Focus MPI Rank 2 (PAUSED)"), QStringLiteral("PAUSED"), [&]() { firedId = 5; }}, {PaletteItem::Category::Theme, QStringLiteral("Theme: Solarized Dark"), QStringLiteral("Switch palette"), QStringLiteral("Dark"), [&]() { firedId = 6; }}});
    palette.openWithScope(CommandPaletteDialog::Scope::All); QCOMPARE(palette.activeScope(), CommandPaletteDialog::Scope::All);
    for (int s = 1; s <= 6; ++s) { QTest::keyClick(palette.inputEdit(), Qt::Key_Tab, Qt::ControlModifier); QCOMPARE(palette.activeScope(), static_cast<CommandPaletteDialog::Scope>(s % 6)); }
    QTest::keyClick(palette.inputEdit(), Qt::Key_Tab, Qt::ControlModifier | Qt::ShiftModifier); QCOMPARE(palette.activeScope(), CommandPaletteDialog::Scope::Ranks);
    // Plain Tab must not hijack scope cycling (UX-101); PageDown/PageUp forward to resultsList; Alt+P/Alt+S shortcuts & dynamic tagW (UX-113, UX-114).
    QTest::keyClick(palette.inputEdit(), Qt::Key_Tab); QCOMPARE(palette.activeScope(), CommandPaletteDialog::Scope::Ranks);
    QTest::mouseClick(palette.scopeTabButton(CommandPaletteDialog::Scope::All), Qt::LeftButton); QCOMPARE(palette.activeScope(), CommandPaletteDialog::Scope::All);
    QCOMPARE(palette.selectedIndex(), 0);
    QTest::keyClick(palette.inputEdit(), Qt::Key_PageDown); QVERIFY(palette.selectedIndex() > 0);
    QTest::keyClick(palette.inputEdit(), Qt::Key_PageUp); QCOMPARE(palette.selectedIndex(), 0);
    QVERIFY(palette.previewToggleButton() && palette.previewToggleButton()->toolTip().contains(QStringLiteral("Alt+P")));
    QVERIFY(palette.sizePresetButton() && palette.sizePresetButton()->toolTip().contains(QStringLiteral("Alt+S")));
    const bool prevVis0 = palette.isPreviewVisible();
    for (QShortcut* sc : palette.findChildren<QShortcut*>()) { if (sc->key() == QKeySequence(Qt::ALT | Qt::Key_P)) emit sc->activated(); }
    QCOMPARE(palette.isPreviewVisible(), !prevVis0);
    for (QShortcut* sc : palette.findChildren<QShortcut*>()) { if (sc->key() == QKeySequence(Qt::ALT | Qt::Key_P)) emit sc->activated(); }
    QCOMPARE(palette.isPreviewVisible(), prevVis0);
    const QString sizeBefore = palette.sizePresetButton()->text();
    for (QShortcut* sc : palette.findChildren<QShortcut*>()) { if (sc->key() == QKeySequence(Qt::ALT | Qt::Key_S)) emit sc->activated(); }
    QVERIFY(palette.sizePresetButton()->text() != sizeBefore);
    gridlock::core::ConfigManager::instance().setSearchPopupSize(QStringLiteral("large"));
    QFont bigFont; bigFont.setPointSize(14);
    QVERIFY2(CommandPaletteDialog::computeCategoryTagWidth(bigFont, PaletteItem::Category::Theme) > 46, "14pt THEME tag must expand beyond fixed 46px");
    QVERIFY(!palette.styleSheet().contains(QStringLiteral("max-height: 18px")));
    palette.setFilterText(QStringLiteral("zzz_nonexistent_palette_item")); QApplication::processEvents();
    QCOMPARE(palette.resultCount(), 0);
    QVERIFY(!palette.grab().isNull() && palette.resultsList()->property("emptyStateText").toString().contains(QStringLiteral("No matching")));
    palette.setFilterText(QString());
    QTest::mouseClick(palette.scopeTabButton(CommandPaletteDialog::Scope::Symbols), Qt::LeftButton); QCOMPARE(palette.activeScope(), CommandPaletteDialog::Scope::Symbols);
    palette.openWithPrefix(QStringLiteral(">")); QVERIFY(palette.resultCount() == 2 && palette.resultItemAt(0).category == PaletteItem::Category::Action);
    palette.setFilterText(QStringLiteral("@")); QVERIFY(palette.resultCount() == 1 && palette.resultItemAt(0).category == PaletteItem::Category::Symbol);
    palette.setFilterText(QStringLiteral("#")); QVERIFY(palette.resultCount() == 1 && palette.resultItemAt(0).category == PaletteItem::Category::Rank);
    palette.setFilterText(QStringLiteral(">")); QCOMPARE(palette.selectedIndex(), 0);
    QTest::keyClick(palette.inputEdit(), Qt::Key_Down); QCOMPARE(palette.selectedIndex(), 1); QTest::keyClick(palette.inputEdit(), Qt::Key_Down); QCOMPARE(palette.selectedIndex(), 0);
    QTest::keyClick(palette.inputEdit(), Qt::Key_Up); QCOMPARE(palette.selectedIndex(), 1); QTest::keyClick(palette.inputEdit(), Qt::Key_Escape); QVERIFY(!palette.isVisible() && firedId == -1);
    auto* closeBtn = palette.findChild<QToolButton*>(QStringLiteral("commandPaletteCloseBtn"));
    QVERIFY(closeBtn && closeBtn->text() == QStringLiteral("ESC") && closeBtn->toolTip() == QStringLiteral("Close Command Palette (Esc)") && closeBtn->focusPolicy() == Qt::TabFocus);
    palette.openWithPrefix(QStringLiteral(">")); QVERIFY(palette.isVisible()); palette.resultsList()->setFocus(); QTest::keyClick(palette.resultsList(), Qt::Key_Escape); QVERIFY(!palette.isVisible() && firedId == -1);
    palette.openWithPrefix(QStringLiteral(">")); QVERIFY(palette.isVisible()); palette.resultsList()->viewport()->setFocus(); QTest::keyClick(palette.resultsList()->viewport(), Qt::Key_Escape); QVERIFY(!palette.isVisible() && firedId == -1);
    for (QAbstractButton* btn : palette.findChildren<QAbstractButton*>()) { palette.openWithPrefix(QStringLiteral(">")); QVERIFY(palette.isVisible()); QTest::keyClick(btn, Qt::Key_Escape); QVERIFY(!palette.isVisible() && firedId == -1); }
    palette.openWithPrefix(QStringLiteral(">")); QVERIFY(palette.isVisible()); QTest::mouseClick(closeBtn, Qt::LeftButton); QVERIFY(!palette.isVisible() && firedId == -1);
    palette.openWithPrefix(QStringLiteral(">")); QTest::keyClick(palette.inputEdit(), Qt::Key_Down); QTest::keyClick(palette.inputEdit(), Qt::Key_Return); QVERIFY(!palette.isVisible() && firedId == 2);
    static QStringList s_capturedWarnings; s_capturedWarnings.clear();
    const QtMessageHandler prevHandler = qInstallMessageHandler([](QtMsgType type, const QMessageLogContext&, const QString& msg) { if (type == QtWarningMsg) s_capturedWarnings.append(msg); });
    struct MsgGuard { QtMessageHandler prev; ~MsgGuard() { qInstallMessageHandler(prev); } } msgGuard{prevHandler};
    auto& mw = gridlock::tests::acquireSharedMainWindow(1440, 900); mw.loadPreviewFixture(); mw.show(); QApplication::processEvents();
    auto* seBtn = mw.findChild<QAbstractButton*>(QStringLiteral("toolbarSearchEverywhereBtn")); auto* seekBar = mw.findChild<QLineEdit*>(QStringLiteral("cutterSeekBar"));
    QVERIFY(seBtn && seBtn->toolTip().contains(QStringLiteral("Double Shift")) && seekBar && seekBar->placeholderText().contains(QStringLiteral("Ctrl+G")));
    auto* actCmd = mw.findChild<QAction*>(QStringLiteral("actionCommandPalette")); auto* actQuick = mw.findChild<QAction*>(QStringLiteral("actionQuickOpen")); auto* actAttach = mw.findChild<QAction*>(QStringLiteral("actionAttachProcess"));
    QVERIFY(actCmd && actCmd->shortcut() == QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_P) && actQuick && actQuick->shortcut() == QKeySequence(Qt::CTRL | Qt::Key_P) && actAttach && actAttach->shortcut() == QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_P));
    int countCtrlShiftP = 0, countCtrlP = 0, countCtrlAltP = 0;
    for (QAction* a : mw.findChildren<QAction*>()) { if (a->shortcut() == QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_P)) ++countCtrlShiftP; if (a->shortcut() == QKeySequence(Qt::CTRL | Qt::Key_P)) ++countCtrlP; if (a->shortcut() == QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_P)) ++countCtrlAltP; }
    for (QShortcut* s : mw.findChildren<QShortcut*>()) { if (s->key() == QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_P)) ++countCtrlShiftP; if (s->key() == QKeySequence(Qt::CTRL | Qt::Key_P)) ++countCtrlP; if (s->key() == QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_P)) ++countCtrlAltP; }
    QVERIFY(countCtrlShiftP == 1 && countCtrlP == 1 && countCtrlAltP == 1);
    if (auto* dv = mw.disassemblyView()) dv->setFocus();
    // Double-Shift opens Search Everywhere in Scope::All with empty-query Recents; Shift + X + Shift does not.
    QTest::keyClick(&mw, Qt::Key_Shift); QTest::keyClick(&mw, Qt::Key_A); QTest::keyClick(&mw, Qt::Key_Shift); QApplication::processEvents();
    QVERIFY(!mw.findChild<CommandPaletteDialog*>(QStringLiteral("CommandPaletteDialog")));
    QTest::keyClick(&mw, Qt::Key_Shift); QTest::keyClick(&mw, Qt::Key_Shift); QApplication::processEvents();
    auto* mwPalette = mw.findChild<CommandPaletteDialog*>(QStringLiteral("CommandPaletteDialog"));
    QVERIFY(mwPalette && mwPalette->isVisible() && mwPalette->activeScope() == CommandPaletteDialog::Scope::All && mwPalette->filterText().isEmpty() && mwPalette->resultCount() > 0 && mwPalette->resultItemAt(0).isRecent);
    // Live Preview pane updates asynchronously across Text / File matches and Ctrl+Enter opens horizontal split view.
    mwPalette->openWithScope(CommandPaletteDialog::Scope::Text, QStringLiteral("MPI_Init"));
    QTRY_VERIFY_WITH_TIMEOUT(mwPalette->resultCount() >= 2 && mwPalette->isPreviewVisible() && mwPalette->previewEdit() && !mwPalette->previewEdit()->toPlainText().isEmpty() && !mwPalette->previewHeaderLabel()->text().contains(QStringLiteral("loading")), 3000);
    const QString prevHeader0 = mwPalette->previewHeaderLabel()->text();
    QTest::keyClick(mwPalette->inputEdit(), Qt::Key_Down); QApplication::processEvents();
    QTRY_VERIFY_WITH_TIMEOUT(!mwPalette->previewEdit()->toPlainText().isEmpty() && mwPalette->previewHeaderLabel()->text() != prevHeader0 && !mwPalette->previewHeaderLabel()->text().contains(QStringLiteral("loading")), 3000);
    {
        const QStringList prevLines = mwPalette->previewEdit()->toPlainText().split(QLatin1Char('\n'));
        QVERIFY2(prevLines.size() >= 25 && prevLines.first().contains(QStringLiteral(" | ")), qPrintable(QStringLiteral("prevLines=%1").arg(prevLines.size())));
        QTemporaryDir bigTmp; QVERIFY(bigTmp.isValid());
        const QString bigFile = bigTmp.filePath(QStringLiteral("huge_2000.cpp"));
        { QFile bf(bigFile); QVERIFY(bf.open(QIODevice::WriteOnly | QIODevice::Text)); for (int i = 1; i <= 2000; ++i) bf.write(QStringLiteral("int line_%1 = %1;\n").arg(i).toUtf8()); }
        int sLn = 0, hBlk = -1;
        const QString capped = gridlock::core::utils::SearchEverywhereEngine::loadFilePreviewSnippet(bigFile, 100, 15, &sLn, &hBlk);
        const QStringList capLines = capped.split(QLatin1Char('\n'));
        QVERIFY2(capLines.size() == 35 && sLn == 85 && hBlk == 15 && capLines.at(15).startsWith(QStringLiteral("> 100 | ")), qPrintable(QStringLiteral("cap=%1 sLn=%2 hBlk=%3").arg(capLines.size()).arg(sLn).arg(hBlk)));
    }
    auto* tabMgr = mw.findChild<gridlock::ui::EditorTabManager*>(); QVERIFY(tabMgr && !tabMgr->isSplitActive());
    QTest::keyClick(mwPalette->inputEdit(), Qt::Key_Return, Qt::ControlModifier); QApplication::processEvents();
    QVERIFY(!mwPalette->isVisible() && tabMgr->isSplitActive()); tabMgr->closeSplit();
    QTest::keyClick(&mw, Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier); QApplication::processEvents();
    QVERIFY(mwPalette->isVisible() && mwPalette->filterText() == QStringLiteral(">") && mwPalette->resultCount() > 0);
    for (int i = 0; i < mwPalette->resultCount(); ++i) QCOMPARE(mwPalette->resultItemAt(i).category, PaletteItem::Category::Action);
    mwPalette->resultsList()->setFocus(); QTest::keyClick(mwPalette->resultsList(), Qt::Key_Escape); QVERIFY(!mwPalette->isVisible());
    QTest::keyClick(&mw, Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier); QApplication::processEvents();
    auto* mwCloseBtn = mwPalette->findChild<QToolButton*>(QStringLiteral("commandPaletteCloseBtn")); QVERIFY(mwPalette->isVisible() && mwCloseBtn != nullptr);
    QTest::mouseClick(mwCloseBtn, Qt::LeftButton); QApplication::processEvents(); QVERIFY(!mwPalette->isVisible());
    QTest::keyClick(&mw, Qt::Key_P, Qt::ControlModifier); QApplication::processEvents(); QVERIFY(mwPalette->isVisible() && mwPalette->filterText().isEmpty() && mwPalette->resultCount() > 0);
    mwPalette->setFilterText(QStringLiteral("dr.cpp")); QVERIFY(mwPalette->resultCount() > 0 && mwPalette->resultItemAt(0).title.contains(QStringLiteral("deadlock_ring.cpp")));
    QTest::keyClick(mwPalette->inputEdit(), Qt::Key_Return); QApplication::processEvents(); QVERIFY(!mwPalette->isVisible() && mw.sourceCodeView() && mw.sourceCodeView()->currentFile().endsWith(QStringLiteral("deadlock_ring.cpp")));
    bool attachOpened = false; QTimer::singleShot(80, [&]() { if (auto* dlg = dynamic_cast<gridlock::ui::AttachProcessDialog*>(QApplication::activeModalWidget())) { attachOpened = dlg->isVisible(); dlg->reject(); } });
    QTest::keyClick(&mw, Qt::Key_P, Qt::ControlModifier | Qt::AltModifier); QApplication::processEvents(); QVERIFY(attachOpened);
    for (const QString& w : s_capturedWarnings) QVERIFY2(!w.contains(QStringLiteral("Ambiguous shortcut overload"), Qt::CaseInsensitive), qPrintable(w));
    // UX-102: TutorialDialog footer QDialogButtonBox, default Launch button, itemActivated launch, focus ring, and live themeModeChanged.
    {
        auto& tm = gridlock::core::ThemeManager::instance();
        const QString savedTheme = tm.activeThemeId();
        struct ThemeGuard { QString id; ~ThemeGuard() { gridlock::core::ThemeManager::instance().applyTheme(id, false); } } tg{savedTheme};
        gridlock::ui::TutorialDialog td;
        td.show(); QApplication::processEvents();
        QVERIFY(td.buttonBox() && td.buttonBox()->button(QDialogButtonBox::Cancel) && td.launchButton() && td.launchButton()->isDefault());
        QVERIFY(td.tutorialList() && !td.tutorialList()->styleSheet().contains(QStringLiteral("outline: none")) && td.tutorialList()->styleSheet().contains(QStringLiteral("QListWidget:focus")));
        tm.applyTheme(QStringLiteral("daylight_light"), false); QApplication::processEvents();
        const auto lightPal = gridlock::core::ThemeManager::activePalette();
        QVERIFY(!lightPal.isDark && td.styleSheet().contains(lightPal.canvasHex) && td.tutorialList()->styleSheet().contains(lightPal.headerHex));
        QSignalSpy launchSpy(&td, &gridlock::ui::TutorialDialog::launchTutorialRequested);
        emit td.tutorialList()->itemActivated(td.tutorialList()->item(0));
        QCOMPARE(launchSpy.count(), 1);
        int asmRow = -1;
        for (int i = 0; i < td.tutorialList()->count(); ++i) {
            if (td.tutorialList()->item(i)->text().contains(QStringLiteral("x86-64 Assembly"))) {
                asmRow = i;
                break;
            }
        }
        QVERIFY2(asmRow >= 0, "Expected x86-64 Assembly tutorial entry in TutorialDialog");
        td.tutorialList()->setCurrentRow(asmRow);
        QApplication::processEvents();
        emit td.tutorialList()->itemActivated(td.tutorialList()->item(asmRow));
        QCOMPARE(launchSpy.count(), 2);
        const QString resolvedAsmPath = launchSpy.at(1).at(0).toString();
        QVERIFY2(resolvedAsmPath.endsWith(QStringLiteral("tutorial/x86_64_asm_demo.s")) && QFileInfo::exists(resolvedAsmPath),
                 qPrintable(resolvedAsmPath));
        QCOMPARE(gridlock::ui::TutorialDialog::getBreakpointsForFile(QStringLiteral("tutorial/x86_64_asm_demo.s")),
                 (QSet<int>{117, 157, 164}));
        QCOMPARE(gridlock::ui::TutorialDialog::getBreakpointsForFile(QStringLiteral("tutorial/armv8_asm_demo.s")),
                 (QSet<int>{114, 154, 161}));
    }
}
/** @brief Verifies PointerGraphDialog layered DAG layout, manual drag preservation, incremental multi-root pinning, and dynamic alias splitting/merging. */
