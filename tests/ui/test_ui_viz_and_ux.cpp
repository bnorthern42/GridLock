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
static void testPointerGraphDagLayoutAndAliasSplitting() {
    using gridlock::ui::PointerGraphDialog; using F = PointerGraphDialog::StructFieldEntry;
    PointerGraphDialog pg; auto* layoutBtn = pg.findChild<QPushButton*>(QStringLiteral("pointerGraphLayoutBtn")); auto* clearBtn = pg.findChild<QPushButton*>(QStringLiteral("pointerGraphClearBtn")); auto* pruneChk = pg.findChild<QCheckBox*>(QStringLiteral("pointerGraphPruneCheck"));
    QVERIFY(layoutBtn && clearBtn && pruneChk && pruneChk->isChecked());
    pg.upsertStructNode(QStringLiteral("root"), QStringLiteral("Tree"), QStringLiteral("0x100"), {F{QStringLiteral("left"), QStringLiteral("0x200"), QStringLiteral("Node*")}, F{QStringLiteral("right"), QStringLiteral("0x210"), QStringLiteral("Node*")}});
    pg.upsertStructNode(QStringLiteral("child"), QStringLiteral("Node"), QStringLiteral("0x200"), {F{QStringLiteral("next"), QStringLiteral("0x300"), QStringLiteral("Node*")}}, QStringLiteral("root"), QStringLiteral("left"));
    pg.upsertStructNode(QStringLiteral("altChild"), QStringLiteral("Node"), QStringLiteral("0x210"), {F{QStringLiteral("val"), QStringLiteral("7"), QStringLiteral("int")}}, QStringLiteral("root"), QStringLiteral("right"));
    pg.upsertStructNode(QStringLiteral("grandchild"), QStringLiteral("Node"), QStringLiteral("0x300"), {F{QStringLiteral("val"), QStringLiteral("9"), QStringLiteral("int")}}, QStringLiteral("child"), QStringLiteral("next")); pg.autoLayoutNodes();
    QVERIFY(pg.nodeLayer(QStringLiteral("root")) == 0 && pg.nodeLayer(QStringLiteral("child")) == 1 && pg.nodeLayer(QStringLiteral("grandchild")) == 2 && pg.nodePosition(QStringLiteral("root")).x() < pg.nodePosition(QStringLiteral("child")).x() && pg.nodePosition(QStringLiteral("child")).x() < pg.nodePosition(QStringLiteral("grandchild")).x() && pg.nodePosition(QStringLiteral("child")).y() < pg.nodePosition(QStringLiteral("altChild")).y());
    const QPointF manualPos(555.0, 444.0); QVERIFY(pg.setNodePosition(QStringLiteral("child"), manualPos) && pg.isNodeManuallyPositioned(QStringLiteral("child")));
    pg.onTargetStopped(0); pg.upsertStructNode(QStringLiteral("child"), QStringLiteral("Node"), QStringLiteral("0x200"), {F{QStringLiteral("next"), QStringLiteral("0x300"), QStringLiteral("Node*")}, F{QStringLiteral("tag"), QStringLiteral("1"), QStringLiteral("int")}});
    pg.upsertStructNode(QStringLiteral("extra"), QStringLiteral("Node"), QStringLiteral("0x310"), {F{QStringLiteral("val"), QStringLiteral("3"), QStringLiteral("int")}}, QStringLiteral("child"), QStringLiteral("tag")); pg.autoLayoutNodes(false); QCOMPARE(pg.nodePosition(QStringLiteral("child")), manualPos);
    layoutBtn->click(); QVERIFY(!pg.isNodeManuallyPositioned(QStringLiteral("child")) && pg.nodePosition(QStringLiteral("root")).x() < pg.nodePosition(QStringLiteral("child")).x() && pg.nodePosition(QStringLiteral("child")).x() < pg.nodePosition(QStringLiteral("grandchild")).x());
    clearBtn->click(); QVERIFY(pg.nodeCount() == 0 && pg.edgeCount() == 0 && pg.pinnedRootExpressions().isEmpty());
    pg.addAndEvaluateRootExpression(QStringLiteral("headA"), QStringLiteral("Holder*"), QStringLiteral("0x100")); pg.upsertStructNode(QStringLiteral("headA"), QStringLiteral("Holder"), QStringLiteral("0x100"), {F{QStringLiteral("ptr"), QStringLiteral("0x1000"), QStringLiteral("Node*")}});
    pg.addAndEvaluateRootExpression(QStringLiteral("headB"), QStringLiteral("Holder*"), QStringLiteral("0x200")); pg.upsertStructNode(QStringLiteral("headB"), QStringLiteral("Holder"), QStringLiteral("0x200"), {F{QStringLiteral("ptr"), QStringLiteral("0x1000"), QStringLiteral("Node*")}});
    QVERIFY(pg.nodeCount() == 2 && pg.pinnedRootExpressions() == (QStringList{QStringLiteral("headA"), QStringLiteral("headB")}) && pg.nodePosition(QStringLiteral("headA")).y() != pg.nodePosition(QStringLiteral("headB")).y() && pg.unpinRootExpression(QStringLiteral("headB")) && pg.nodeCount() == 1 && pg.pinnedRootExpressions() == (QStringList{QStringLiteral("headA")}));
    pg.addAndEvaluateRootExpression(QStringLiteral("headB"), QStringLiteral("Holder*"), QStringLiteral("0x200")); pg.upsertStructNode(QStringLiteral("headB"), QStringLiteral("Holder"), QStringLiteral("0x200"), {F{QStringLiteral("ptr"), QStringLiteral("0x1000"), QStringLiteral("Node*")}});
    pg.upsertStructNode(QStringLiteral("n1"), QStringLiteral("Node"), QStringLiteral("0x1000"), {F{QStringLiteral("val"), QStringLiteral("10"), QStringLiteral("int")}}, QStringLiteral("headA"), QStringLiteral("ptr"));
    QVERIFY(pg.connectPointerField(QStringLiteral("headB"), QStringLiteral("ptr"), QStringLiteral("0x1000")) && pg.nodeCount() == 3 && pg.edgeCount() == 2 && pg.hasCycleOrSharedAlias());
    pg.onTargetStopped(0); pg.upsertStructNode(QStringLiteral("headB"), QStringLiteral("Holder"), QStringLiteral("0x200"), {F{QStringLiteral("ptr"), QStringLiteral("0x2000"), QStringLiteral("Node*")}}); pg.upsertStructNode(QStringLiteral("n2"), QStringLiteral("Node"), QStringLiteral("0x2000"), {F{QStringLiteral("val"), QStringLiteral("20"), QStringLiteral("int")}}, QStringLiteral("headB"), QStringLiteral("ptr"));
    QVERIFY(pg.nodeCount() == 4 && pg.edgeCount() == 2 && pg.edgeTargetAddressOrExpr(QStringLiteral("headA"), QStringLiteral("ptr")) == QStringLiteral("0x1000") && pg.edgeTargetAddressOrExpr(QStringLiteral("headB"), QStringLiteral("ptr")) == QStringLiteral("0x2000") && !pg.hasCycleOrSharedAlias() && pg.fieldMutationSummary(QStringLiteral("headB"), QStringLiteral("ptr")) == QStringLiteral("0x1000 -> 0x2000"));
    pg.onTargetStopped(0); pg.upsertStructNode(QStringLiteral("headA"), QStringLiteral("Holder"), QStringLiteral("0x100"), {F{QStringLiteral("ptr"), QStringLiteral("0x2000"), QStringLiteral("Node*")}});
    QVERIFY(pg.nodeCount() == 3 && pg.edgeCount() == 2 && pg.edgeTargetAddressOrExpr(QStringLiteral("headA"), QStringLiteral("ptr")) == QStringLiteral("0x2000") && pg.hasCycleOrSharedAlias()); clearBtn->click(); QVERIFY(pg.nodeCount() == 0 && pg.edgeCount() == 0);
}
/** @brief Verifies ArrayPlotDialog v0.8.8 multi-rank 1D overlay, start:end:stride slicing, Log10 scale, drag-box zoom, and Scalar History mode. */
static void testArrayPlotterScientificExtensions() {
    using gridlock::ui::ArrayPlotDialog; using gridlock::ui::parseArraySliceExpression; using gridlock::ui::parseRankSubset;
    const auto s1 = parseArraySliceExpression(QStringLiteral("arr[2:10:2]")), s2 = parseArraySliceExpression(QStringLiteral("u[16:128:2]")), s3 = parseArraySliceExpression(QStringLiteral("pressure_field[0..63]")), s4 = parseArraySliceExpression(QStringLiteral("&vec[0]"));
    QVERIFY(s1.hasSlice && s1.baseExpression == QStringLiteral("arr") && s1.offset == 2 && s1.count == 4 && s1.stride == 2 && s2.hasSlice && s2.offset == 16 && s2.count == 56 && s2.stride == 2 && s3.hasSlice && s3.offset == 0 && s3.count == 64 && s3.stride == 1 && !s4.hasSlice && s4.baseExpression == QStringLiteral("&vec[0]"));
    QCOMPARE(parseRankSubset(QStringLiteral("0..3"), 8), (QVector<int>{0, 1, 2, 3})); QCOMPARE(parseRankSubset(QStringLiteral("0, 2, 3"), 4), (QVector<int>{0, 2, 3}));
    gridlock::GdbRankCoordinator coord; coord.initializeMockSession(4); ArrayPlotDialog dlg(&coord); dlg.resize(980, 600); dlg.show(); QApplication::processEvents();
    auto* logChk = dlg.findChild<QCheckBox*>(QStringLiteral("arrayPlotLogScaleCheck")); auto* overlayChk = dlg.findChild<QCheckBox*>(QStringLiteral("arrayPlotOverlayAllRanksCheck")); auto* resetZoomBtn = dlg.findChild<QPushButton*>(QStringLiteral("arrayPlotResetZoomBtn")); auto* clearHistBtn = dlg.findChild<QPushButton*>(QStringLiteral("arrayPlotClearHistoryBtn"));
    QVERIFY(logChk && overlayChk && resetZoomBtn && clearHistBtn && dlg.findChild<QSpinBox*>(QStringLiteral("arrayPlotOffsetSpin")) && dlg.findChild<QSpinBox*>(QStringLiteral("arrayPlotStrideSpin")) && dlg.findChild<QLineEdit*>(QStringLiteral("arrayPlotRankSubsetEdit")));
    QVector<double> buf12(12); for (int i = 0; i < 12; ++i) buf12[i] = static_cast<double>(i); dlg.setExpression(QStringLiteral("arr[2:10:2]"));
    QVERIFY(dlg.loadFromRawBytes(QByteArray(reinterpret_cast<const char*>(buf12.constData()), buf12.size() * sizeof(double)), ArrayPlotDialog::ElementType::Float64) && dlg.currentSamples() == (QVector<double>{2.0, 4.0, 6.0, 8.0}) && dlg.sliceOffset() == 2 && dlg.sliceStride() == 2);
    QSignalSpy multiSpy(&dlg, &ArrayPlotDialog::multiRankPlotRequested); dlg.setExpression(QStringLiteral("halo[0:4]")); dlg.setRankSubsetSpec(QStringLiteral("0..3")); overlayChk->setChecked(true); QApplication::processEvents();
    QVERIFY(multiSpy.count() >= 1 && multiSpy.first().at(0).toString() == QStringLiteral("halo") && multiSpy.first().at(1).toInt() == 32);
    for (int r = 0; r < 4; ++r) { const double vals[4] = {r * 10.0 + 1.0, r * 10.0 + 2.0, r * 10.0 + 3.0, r * 10.0 + 4.0}; emit coord.memoryRead(r, QStringLiteral("&(halo)[0]"), QByteArray(reinterpret_cast<const char*>(vals), sizeof(vals))); }
    QVERIFY(dlg.rankOverlays().size() == 4 && dlg.rankOverlays().value(3).first() == 31.0 && !dlg.grab().isNull()); overlayChk->setChecked(false); QVERIFY(dlg.rankOverlays().isEmpty());
    dlg.setSliceOffset(0); dlg.setSliceStride(1); dlg.setSamples({1e-4, 1e-2, 1.0, 0.0, -5.0}, 1, 5); logChk->setChecked(true); QApplication::processEvents(); QVERIFY(dlg.isLogScale() && !dlg.grab().isNull());
    dlg.setSamples({1e-3, 1.0, 0.0, -2.0}, 2, 2); QApplication::processEvents(); QVERIFY(!dlg.grab().isNull()); logChk->setChecked(false);
    QVector<double> wave(64); for (int i = 0; i < 64; ++i) wave[i] = std::sin(i * 0.15) + 2.0; dlg.setPlotMode(ArrayPlotDialog::PlotMode::Line1D); dlg.setSamples(wave, 1, 64); QApplication::processEvents();
    auto* canvas = dlg.canvas(); QVERIFY(canvas != nullptr && !dlg.isZoomed() && !resetZoomBtn->isEnabled());
    const QRect pr = canvas->plotAreaRect(); const QPoint p0(pr.left() + pr.width() / 4, pr.top() + pr.height() / 4), p1(pr.left() + (pr.width() * 3) / 4, pr.top() + (pr.height() * 3) / 4);
    QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, p0); QTest::mouseMove(canvas, p1); QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, p1); QApplication::processEvents();
    QVERIFY(dlg.isZoomed() && resetZoomBtn->isEnabled() && dlg.visibleXRange().first > 5 && dlg.visibleXRange().second < 58); resetZoomBtn->click(); QVERIFY(!dlg.isZoomed() && !resetZoomBtn->isEnabled() && dlg.visibleXRange() == (QPair<int, int>{0, 63}));
    QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, p0); QTest::mouseMove(canvas, p1); QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, p1); QVERIFY(dlg.isZoomed()); QTest::mouseDClick(canvas, Qt::LeftButton, Qt::NoModifier, pr.center()); QVERIFY(!dlg.isZoomed());
    // UX Batch 6B (UX-096, UX-097, UX-109, UX-110): keyboard inspection/zoom, light-theme WCAG contrast, interactive table, export feedback.
    QCOMPARE(canvas->focusPolicy(), Qt::StrongFocus);
    canvas->setFocus(); QApplication::processEvents();
    QTest::keyClick(canvas, Qt::Key_Right);
    QVERIFY(canvas->keyboardCursorIndex() == 0 && dlg.statusText().contains(QStringLiteral("Cursor:")));
    QTest::keyClick(canvas, Qt::Key_Right, Qt::ShiftModifier);
    QCOMPARE(canvas->keyboardCursorIndex(), 10);
    QTest::keyClick(canvas, Qt::Key_Left);
    QCOMPARE(canvas->keyboardCursorIndex(), 9);
    QTest::keyClick(canvas, Qt::Key_Plus);
    QVERIFY(dlg.isZoomed() && dlg.visibleXRange().second - dlg.visibleXRange().first < 63);
    QTest::keyClick(canvas, Qt::Key_Escape);
    QVERIFY(!dlg.isZoomed() && canvas->keyboardCursorIndex() == -1);
    QTest::keyClick(canvas, Qt::Key_Plus); QVERIFY(dlg.isZoomed());
    QTest::keyClick(canvas, Qt::Key_0); QVERIFY(!dlg.isZoomed());
    auto* tensorView = dlg.tensorTableView();
    QVERIFY(tensorView && tensorView->horizontalHeader()->sectionResizeMode(0) == QHeaderView::Interactive &&
            tensorView->horizontalHeader()->defaultSectionSize() >= 96);
    dlg.setRankOverlaySamples(1024, wave); QVERIFY(!dlg.grab().isNull()); dlg.clearRankOverlays();
    {
        auto& tm = gridlock::core::ThemeManager::instance();
        const QString savedTheme = tm.activeThemeId();
        struct ThemeGuard { QString id; ~ThemeGuard() { gridlock::core::ThemeManager::instance().applyTheme(id, false); } } tg{savedTheme};
        tm.applyTheme(QStringLiteral("daylight_light"), false); QApplication::processEvents();
        const auto lightPal = gridlock::core::ThemeManager::activePalette();
        QVERIFY(!lightPal.isDark && dlg.styleSheet().contains(lightPal.canvasHex));
        QVERIFY(dlg.expressionCompleter() && dlg.expressionCompleter()->popup() &&
                dlg.expressionCompleter()->popup()->styleSheet().contains(lightPal.surfaceHex));
        const QColor bg(lightPal.canvasHex);
        QVERIFY(gridlock::core::ThemeManager::ThemePalette::wcagContrastRatio(gridlock::ui::ArrayPlotCanvas::rankOverlayColor(0, true), bg) >= 4.5);
        for (int r = 0; r < 6; ++r) {
            QVERIFY2(gridlock::core::ThemeManager::ThemePalette::wcagContrastRatio(gridlock::ui::ArrayPlotCanvas::rankOverlayColor(r, false), bg) >= 4.5,
                     qPrintable(QStringLiteral("Rank %1 light-theme curve contrast below 4.5:1").arg(r)));
        }
    }
    QTemporaryDir expDir; QVERIFY(expDir.isValid());
    const QString expCsv = expDir.filePath(QStringLiteral("samples.csv"));
    const QString expPng = expDir.filePath(QStringLiteral("plot.png"));
    QVERIFY(dlg.exportCsvWithFeedback(expCsv, false) && QFileInfo::exists(expCsv) && dlg.statusText().contains(QStringLiteral("Exported CSV")));
    QVERIFY(dlg.savePngWithFeedback(expPng, false) && QFileInfo::exists(expPng) && dlg.statusText().contains(QStringLiteral("Saved PNG")));
    QVERIFY(!dlg.exportCsvWithFeedback(expDir.filePath(QStringLiteral("missing_dir/out.csv")), false) && dlg.statusText().contains(QStringLiteral("Export CSV failed")));
    dlg.setPlotMode(ArrayPlotDialog::PlotMode::ScalarHistory); dlg.setExpression(QStringLiteral("residual"));
    for (const QString& rv : {QStringLiteral("$1 = 1.0"), QStringLiteral("$2 = 0.1"), QStringLiteral("$3 = 0.01"), QStringLiteral("$4 = 0.001")}) { dlg.onTargetStopped(0); emit coord.expressionEvaluated(0, QStringLiteral("residual"), rv); }
    QVERIFY(dlg.scalarHistory().size() == 4 && dlg.currentSamples().size() == 4 && std::abs(dlg.scalarHistory().constLast() - 0.001) < 1e-12 && !dlg.grab().isNull()); clearHistBtn->click(); QVERIFY(dlg.scalarHistory().isEmpty() && dlg.currentSamples().isEmpty());
    QVERIFY(!dlg.exportCsvWithFeedback(expCsv, false) && dlg.statusText().contains(QStringLiteral("Export CSV failed")));
    QVERIFY(!dlg.savePngWithFeedback(expPng, false) && dlg.statusText().contains(QStringLiteral("Save PNG failed")));
    dlg.close();
}
/** @brief Verifies StructLayoutDialog async DWARF analysis state (UX-098) and ProgrammerCalculatorDialog theme, scroll/clamp, default button, Copy flash, and invalid-radix styling (UX-099, UX-100, UX-112). */
static void testStructLayoutAsyncAndCalculatorUx() {
    {
        gridlock::ui::StructLayoutDialog slDlg;
        slDlg.show();
        QApplication::processEvents();
        auto* inspectBtn = slDlg.findChild<QPushButton*>(QStringLiteral("structLayoutInspectBtn"));
        auto* summaryLbl = slDlg.findChild<QLabel*>(QStringLiteral("structLayoutSummaryLabel"));
        QVERIFY(inspectBtn && summaryLbl);
        auto releaseGate = std::make_shared<std::atomic<bool>>(false);
        slDlg.setAnalyzerForTesting([releaseGate](const QString&, const QString& name) {
            for (int i = 0; i < 200 && !releaseGate->load(); ++i) QThread::msleep(10);
            gridlock::core::hpc::StructLayoutReport rep;
            rep.structName = name;
            rep.totalSize = 16;
            rep.naturalAlignment = 8;
            rep.cacheLineCount = 1;
            rep.packedSize = 16;
            decltype(rep.entries)::value_type f;
            f.name = QStringLiteral("x"); f.typeName = QStringLiteral("double");
            f.byteOffset = 0; f.byteSize = 8; f.alignment = 8;
            rep.entries.push_back(f);
            return rep;
        });
        QSignalSpy doneSpy(&slDlg, &gridlock::ui::StructLayoutDialog::inspectionFinished);
        QVERIFY(slDlg.inspectStruct(QStringLiteral("AsyncParticle")));
        QVERIFY(slDlg.isInspecting() && !inspectBtn->isEnabled() &&
                summaryLbl->text().contains(QStringLiteral("Analyzing DWARF")));
        releaseGate->store(true);
        QTRY_VERIFY_WITH_TIMEOUT(!slDlg.isInspecting() && doneSpy.count() == 1, 3000);
        QVERIFY(slDlg.currentReport().isValid() && inspectBtn->isEnabled() &&
                inspectBtn->text() == QStringLiteral("Inspect") &&
                summaryLbl->text().contains(QStringLiteral("AsyncParticle")));
        slDlg.close();
    }
    {
        auto& tm = gridlock::core::ThemeManager::instance();
        const QString savedTheme = tm.activeThemeId();
        struct ThemeGuard { QString id; ~ThemeGuard() { gridlock::core::ThemeManager::instance().applyTheme(id, false); } } tg{savedTheme};
        gridlock::ui::ProgrammerCalculatorDialog calcDlg;
        calcDlg.show();
        QApplication::processEvents();
        const auto curPal = gridlock::core::ThemeManager::activePalette();
        QVERIFY2(!calcDlg.styleSheet().contains(QStringLiteral("opacity:")), "QSS must not rely on unsupported opacity");
        QVERIFY(calcDlg.styleSheet().contains(curPal.disabledBgHex) && calcDlg.styleSheet().contains(curPal.disabledTextHex));
        tm.applyTheme(QStringLiteral("daylight_light"), false);
        QApplication::processEvents();
        const auto lightPal = gridlock::core::ThemeManager::activePalette();
        QVERIFY(!lightPal.isDark && calcDlg.styleSheet().contains(lightPal.canvasHex) &&
                calcDlg.styleSheet().contains(lightPal.disabledBgHex));
        auto* scroll = calcDlg.findChild<QScrollArea*>(QStringLiteral("calcContentScrollArea"));
        QVERIFY(scroll && scroll->widgetResizable());
        calcDlg.clampToAvailableGeometry(QRect(0, 0, 1024, 600));
        QVERIFY(calcDlg.minimumHeight() <= 552 && calcDlg.height() <= 552);
        QVERIFY(calcDlg.bitButton(0) && calcDlg.bitButton(0)->minimumWidth() >= 20);
        auto* w64 = calcDlg.findChild<QPushButton*>(QStringLiteral("calcWidth64Btn"));
        QVERIFY(calcDlg.evalButton() && calcDlg.evalButton()->isDefault() && w64 && !w64->autoDefault() && !calcDlg.bitButton(0)->autoDefault());
        calcDlg.hexEdit()->setText(QStringLiteral("0xZZZ"));
        QApplication::processEvents();
        QVERIFY(calcDlg.hexEdit()->property("invalidInput").toBool() && !calcDlg.hexEdit()->toolTip().isEmpty());
        calcDlg.hexEdit()->setText(QStringLiteral("0x2A"));
        QApplication::processEvents();
        QVERIFY(!calcDlg.hexEdit()->property("invalidInput").toBool() && calcDlg.value() == 0x2AULL);
        auto* hexCopyBtn = calcDlg.findChild<QPushButton*>(QStringLiteral("calcHexCopyBtn"));
        QVERIFY(hexCopyBtn != nullptr);
        hexCopyBtn->click();
        QCOMPARE(hexCopyBtn->text(), QStringLiteral("Copied!"));
        calcDlg.close();
    }
}
/** @brief Verifies expression autocomplete in PointerGraphDialog/ArrayPlotDialog, SourceCodeView struct/pointer graph actions, underscore-free menu labels, dropdown tooltips, and editable Keybindings preferences. */
static void testAutocompleteContextGraphAndKeybindPreferences() {
    struct ShortcutResetGuard { ~ShortcutResetGuard() { gridlock::core::ShortcutManager::instance().resetAllToDefaults(true); } } resetGuard;
    auto& mw = gridlock::tests::acquireSharedMainWindow(1440, 900); mw.show(); QApplication::processEvents();
    mw.selectTargetByName(QStringLiteral("inspection_demo")); gridlock::core::managers::SessionManager::instance().addRecentSession(QStringLiteral("/tmp/mpi_test_workspace")); QApplication::processEvents();
    auto* sv = mw.sourceCodeView(); QVERIFY(sv != nullptr && sv->toPlainText().contains(QStringLiteral("struct DeeplyNested")));
    mw.openPointerGraphVisualizer(); auto* plotAct = mw.findChild<QAction*>(QStringLiteral("actionArrayPlotter")); QVERIFY(plotAct != nullptr); plotAct->trigger(); QApplication::processEvents();
    auto* pgDlg = mw.findChild<gridlock::ui::PointerGraphDialog*>(QStringLiteral("PointerGraphDialog")); auto* apDlg = mw.findChild<gridlock::ui::ArrayPlotDialog*>(QStringLiteral("ArrayPlotDialog")); QVERIFY(pgDlg && apDlg && pgDlg->expressionCompleter() && apDlg->expressionCompleter());
    auto matchesFor = [](QCompleter* comp, const QString& prefix) { comp->setCompletionPrefix(prefix); QStringList res; if (auto* m = comp->completionModel()) for (int r = 0; r < m->rowCount(); ++r) res.append(m->data(m->index(r, 0)).toString()); return res; };
    const QStringList pgDa = matchesFor(pgDlg->expressionCompleter(), QStringLiteral("da")), apDa = matchesFor(apDlg->expressionCompleter(), QStringLiteral("da"));
    QVERIFY(pgDa.contains(QStringLiteral("data")) && pgDa.contains(QStringLiteral("data[0]")) && apDa.contains(QStringLiteral("data")) && apDa.contains(QStringLiteral("data[0]")) && matchesFor(pgDlg->expressionCompleter(), QStringLiteral("Dee")).contains(QStringLiteral("DeeplyNested")));
    int structLine = -1, dataLine = -1;
    for (int ln = 1; ln <= sv->blockCount(); ++ln) { const QString txt = sv->lineText(ln); if (structLine < 0 && txt.contains(QStringLiteral("struct DeeplyNested"))) structLine = ln; if (dataLine < 0 && txt.contains(QStringLiteral("data[i].id"))) dataLine = ln; }
    QVERIFY(structLine > 0 && dataLine > 0); QSignalSpy structSpy(sv, &gridlock::ui::SourceCodeView::graphStructTypeRequested); QSignalSpy exprSpy(sv, &gridlock::ui::SourceCodeView::graphExpressionRequested);
    QVERIFY(sv->triggerContextActionAtLine(structLine, QStringLiteral("Graph 'DeeplyNested' Struct Instances")) && structSpy.count() == 1 && structSpy.first().at(0).toString() == QStringLiteral("DeeplyNested") && pgDlg->pinnedRootExpressions().contains(QStringLiteral("data[0]")));
    const int dPos = sv->lineText(dataLine).indexOf(QStringLiteral("data[i]")); QVERIFY(dPos >= 0);
    sv->setSelectionRange(dataLine, dPos, dataLine, dPos + 7);
    QVERIFY(sv->triggerContextActionAtLine(dataLine, QStringLiteral("Graph 'data[i]' in Pointer Graph")) && exprSpy.count() == 1 && exprSpy.first().at(0).toString() == QStringLiteral("data[i]"));
    auto checkMenus = [&](auto& self, QMenu* m) -> void { if (!m) return; emit m->aboutToShow(); for (QAction* a : m->actions()) { if (!a || a->isSeparator()) continue; QVERIFY2(!a->text().contains(QLatin1Char('_')), qPrintable(a->text())); if (a->menu()) self(self, a->menu()); } };
    for (QAction* top : mw.menuBar()->actions()) if (top && top->menu()) checkMenus(checkMenus, top->menu());
    for (QComboBox* cb : apDlg->findChildren<QComboBox*>()) for (int i = 0; i < cb->count(); ++i) QVERIFY(!cb->itemData(i, Qt::ToolTipRole).toString().isEmpty() && cb->itemText(i).size() <= 24);
    gridlock::ui::PreferencesDialog prefs; prefs.show(); QApplication::processEvents();
    QVERIFY(prefs.width() >= 880 && prefs.height() >= 620); auto* catTree = prefs.findChild<QTreeWidget*>(QStringLiteral("preferencesCategoryTree")); auto* clearBtn = prefs.findChild<QPushButton*>(QStringLiteral("keybindingsClearShortcutBtn")); auto* resetBtn = prefs.findChild<QPushButton*>(QStringLiteral("keybindingsResetDefaultsBtn")); auto* kbTbl = prefs.findChild<QTableWidget*>(QStringLiteral("keybindingsTable")); auto* stack = prefs.findChild<QStackedWidget*>(); QVERIFY(catTree && catTree->isHeaderHidden() && catTree->indentation() == 14 && stack && clearBtn && resetBtn && kbTbl);
    QTreeWidgetItem* appItem = nullptr; QTreeWidgetItem* tbChildItem = nullptr; QTreeWidgetItem* kbItem = nullptr; QTreeWidgetItem* hpcItem = nullptr;
    for (int i = 0; i < catTree->topLevelItemCount(); ++i) { QTreeWidgetItem* ti = catTree->topLevelItem(i); if (ti->text(0) == QStringLiteral("Appearance")) appItem = ti; if (ti->text(0) == QStringLiteral("Keybindings")) kbItem = ti; if (ti->text(0) == QStringLiteral("HPC Integration")) hpcItem = ti; catTree->setCurrentItem(ti); QApplication::processEvents(); if (auto* sa = qobject_cast<QScrollArea*>(stack->currentWidget())) QVERIFY2(sa->horizontalScrollBar()->maximum() == 0, qPrintable(QStringLiteral("Page %1 overflow: %2").arg(i).arg(sa->horizontalScrollBar()->maximum()))); for (int c = 0; c < ti->childCount(); ++c) { if (ti->child(c)->text(0) == QStringLiteral("Toolbar")) tbChildItem = ti->child(c); catTree->setCurrentItem(ti->child(c)); QApplication::processEvents(); if (auto* csa = qobject_cast<QScrollArea*>(stack->currentWidget())) QVERIFY(csa->horizontalScrollBar()->maximum() == 0); } }
    QVERIFY(appItem && appItem->isExpanded() && tbChildItem && kbItem && hpcItem);
    catTree->setCurrentItem(tbChildItem); QApplication::processEvents();
    auto* curScroll = qobject_cast<QScrollArea*>(stack->currentWidget()); QVERIFY(curScroll && curScroll->widget() && curScroll->widget()->objectName() == QStringLiteral("preferencesToolbarPage"));
    auto* appPage = prefs.findChild<gridlock::ui::AppearanceSettingsPage*>(); QVERIFY(appPage && appPage->findChild<QComboBox*>(QStringLiteral("searchPopupSizeCombo")) != nullptr);
    catTree->setCurrentItem(hpcItem); QApplication::processEvents(); if (auto* hpcPage = prefs.findChild<gridlock::ui::HpcIntegrationSettingsPage*>()) { for (auto* w : hpcPage->findChildren<QLineEdit*>()) if (!qobject_cast<QComboBox*>(w->parentWidget()) && !qobject_cast<QAbstractSpinBox*>(w->parentWidget())) QVERIFY2(w->width() >= 110, qPrintable(w->placeholderText())); for (auto* w : hpcPage->findChildren<QComboBox*>()) QVERIFY(w->width() >= 110); for (auto* w : hpcPage->findChildren<QSpinBox*>()) QVERIFY(w->width() >= 110); }
    catTree->setCurrentItem(kbItem); QApplication::processEvents();
    QVERIFY(kbTbl->rowHeight(0) >= 38 && kbTbl->columnWidth(0) >= 115 && kbTbl->columnWidth(2) >= 200 && kbTbl->columnViewportPosition(2) >= kbTbl->columnViewportPosition(1) + kbTbl->columnWidth(1) && kbTbl->viewport()->findChildren<QKeySequenceEdit*>().isEmpty());
    // Verify zero "edit: editing failed" warnings when clicking non-editable cols & editing col 2, plus clamped geometry and duplicate conflict reassignment.
    static QStringList s_kbWarnings; s_kbWarnings.clear();
    const QtMessageHandler prevHandler = qInstallMessageHandler([](QtMsgType, const QMessageLogContext&, const QString& msg) { if (msg.contains(QStringLiteral("edit: editing failed"), Qt::CaseInsensitive)) s_kbWarnings.append(msg); });
    int plotRow = -1, contRow = -1;
    for (int r = 0; r < kbTbl->rowCount(); ++r) { if (kbTbl->item(r, 1) && kbTbl->item(r, 1)->data(Qt::UserRole).toString() == QStringLiteral("actionArrayPlotter")) plotRow = r; if (kbTbl->item(r, 1) && kbTbl->item(r, 1)->data(Qt::UserRole).toString() == QStringLiteral("debug.continue")) contRow = r; }
    QVERIFY(plotRow >= 0 && contRow >= 0); emit kbTbl->cellClicked(plotRow, 0); emit kbTbl->cellClicked(plotRow, 1); QApplication::processEvents();
    kbTbl->scrollToItem(kbTbl->item(plotRow, 2)); kbTbl->setCurrentCell(plotRow, 2); emit kbTbl->cellClicked(plotRow, 2); emit kbTbl->cellClicked(plotRow, 2); QApplication::processEvents();
    auto* seqRec = kbTbl->viewport()->findChild<gridlock::ui::KeySequenceRecorderWidget*>(); const QRect cellRect = kbTbl->visualRect(kbTbl->model()->index(plotRow, 2));
    QVERIFY2(seqRec && seqRec->autoFillBackground() && seqRec->height() >= 30 && cellRect.contains(seqRec->geometry()), qPrintable(QStringLiteral("seqRec=%1 autoFill=%2 geom=(%3,%4 %5x%6) cell=(%7,%8 %9x%10)").arg(seqRec != nullptr).arg(seqRec && seqRec->autoFillBackground()).arg(seqRec ? seqRec->x() : -1).arg(seqRec ? seqRec->y() : -1).arg(seqRec ? seqRec->width() : -1).arg(seqRec ? seqRec->height() : -1).arg(cellRect.x()).arg(cellRect.y()).arg(cellRect.width()).arg(cellRect.height())));
    auto* prefsBtnBox = prefs.findChild<QDialogButtonBox*>(); auto* applyBtn = prefsBtnBox ? prefsBtnBox->button(QDialogButtonBox::Apply) : nullptr; QVERIFY(applyBtn != nullptr);
    const QKeySequence customSeq(QStringLiteral("Ctrl+Alt+Y")); QTest::keyClick(seqRec, Qt::Key_Y, Qt::ControlModifier | Qt::AltModifier); QApplication::processEvents();
    QVERIFY(plotAct->shortcut() != customSeq && kbTbl->item(plotRow, 2)->data(Qt::UserRole + 1).value<QKeySequence>() == customSeq);
    applyBtn->click(); QApplication::processEvents();
    QVERIFY(plotAct->shortcut() == customSeq && gridlock::core::ConfigManager::instance().customShortcuts().value(QStringLiteral("actionArrayPlotter")) == customSeq);
    // Re-open editor on plotRow and assign Continue's F5 shortcut via keyClick to verify conflict banner and clearing.
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete); emit kbTbl->cellClicked(plotRow, 2); QApplication::processEvents();
    auto* seqRec2 = kbTbl->viewport()->findChild<gridlock::ui::KeySequenceRecorderWidget*>(); QVERIFY(seqRec2 && seqRec2->isVisible()); seqRec2->setKeySequence(QKeySequence(Qt::Key_F5)); QApplication::processEvents();
    auto* conflictLbl = prefs.findChild<QLabel*>(QStringLiteral("keybindingsConflictLabel"));
    QVERIFY2(conflictLbl && conflictLbl->isVisible() && conflictLbl->text().contains(QStringLiteral("Continue")) && kbTbl->item(contRow, 2)->text() == QStringLiteral("Unassigned"), "Duplicate shortcut must display conflict banner and clear conflicting action");
    qInstallMessageHandler(prevHandler); QVERIFY2(s_kbWarnings.isEmpty(), qPrintable(s_kbWarnings.join(QStringLiteral("; "))));
    kbTbl->setCurrentCell(plotRow, 0); clearBtn->click(); QApplication::processEvents(); QVERIFY(plotAct->shortcut() == customSeq); applyBtn->click(); QApplication::processEvents(); QVERIFY(plotAct->shortcut().isEmpty());
    resetBtn->click(); QApplication::processEvents(); QVERIFY(plotAct->shortcut().isEmpty()); applyBtn->click(); QApplication::processEvents(); QVERIFY(plotAct->shortcut() == QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_G) && gridlock::core::ConfigManager::instance().customShortcuts().isEmpty());
    apDlg->close(); pgDlg->close(); gridlock::tests::releaseSharedMainWindow();
    // Verify Light-theme selected row contrast and active KeySequenceRecorderWidget on row 4 (Shift+F5).
    auto& tm = gridlock::core::managers::ThemeManager::instance(); const QString savedTheme = tm.activeThemeId();
    for (const QString& tid : tm.availableThemes()) if (!gridlock::core::managers::ThemeManager::paletteForTheme(tid).isDark) { tm.applyTheme(tid, false); break; }
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete); QApplication::processEvents();
    const QColor selBg = kbTbl->palette().color(QPalette::Highlight), selFg = kbTbl->palette().color(QPalette::HighlightedText);
    QVERIFY2(std::abs(selBg.lightness() - selFg.lightness()) >= 110, "Light-theme selected row text must have crisp contrast against highlight background");
    kbTbl->setCurrentCell(4, 2); emit kbTbl->cellClicked(4, 2); QApplication::processEvents();
    auto* activeRec = kbTbl->viewport()->findChild<gridlock::ui::KeySequenceRecorderWidget*>();
    QVERIFY2(activeRec && activeRec->isVisible() && activeRec->autoFillBackground() && activeRec->height() >= 30 && kbTbl->visualRect(kbTbl->model()->index(4, 2)).contains(activeRec->geometry()), "Active KeySequenceRecorderWidget on row 4 col 2 must be opaque and strictly within cell bounds");
    if (const QString png = qEnvironmentVariable("GRIDLOCK_VERIFY_KEYBINDS_RECORDER_PNG"); !png.isEmpty()) prefs.grab().toImage().save(png);
    tm.applyTheme(savedTheme, false); prefs.close();
}
/** @brief Verifies ArrayPlotDialog 1D/2D buffer decoding, stats, stop mutation diffing, CSV export, PointerGraphDialog persistent auto-updating roots, QSS disk cache, and lazy bottom tabs. */
void TestMainWindowUI::testArrayPlotterAndPersistentPointerGraph() {
    using gridlock::ui::ArrayPlotDialog; using gridlock::ui::PointerGraphDialog;
    ArrayPlotDialog plotDlg; QVERIFY(plotDlg.findChild<QLineEdit*>(QStringLiteral("arrayPlotExprEdit")) && plotDlg.findChild<QCheckBox*>(QStringLiteral("arrayPlotAutoRefreshCheck")) && plotDlg.isAutoRefreshEnabled());
    QVERIFY(!plotDlg.openInGnuplot(false) && plotDlg.statusText().contains(QStringLiteral("no plotted samples"), Qt::CaseInsensitive));
    const double d0[4] = {1.0, 2.0, 3.0, 4.0}, d1[4] = {1.0, 9.0, 3.0, std::numeric_limits<double>::quiet_NaN()}; const float f0[3] = {-2.5f, 0.0f, 5.5f}; const int32_t i0[4] = {10, 20, 30, 40};
    QVERIFY(plotDlg.loadFromRawBytes(QByteArray(reinterpret_cast<const char*>(d0), sizeof(d0)), ArrayPlotDialog::ElementType::Float64, 1, 4) && plotDlg.currentSamples().size() == 4 && plotDlg.minValue() == 1.0 && plotDlg.maxValue() == 4.0 && plotDlg.meanValue() == 2.5 && std::abs(plotDlg.l2Norm() - std::sqrt(30.0)) < 1e-9 && plotDlg.nanInfCount() == 0);
    QVERIFY(plotDlg.loadFromRawBytes(QByteArray(reinterpret_cast<const char*>(d1), sizeof(d1)), ArrayPlotDialog::ElementType::Float64, 2, 2) && plotDlg.plotMode() == ArrayPlotDialog::PlotMode::Heatmap2D && plotDlg.nanCount() == 1 && plotDlg.changedElementCount() == 2);
    QVERIFY(plotDlg.loadFromRawBytes(QByteArray(reinterpret_cast<const char*>(f0), sizeof(f0)), QStringLiteral("float"), 1, 3) && plotDlg.minValue() == -2.5 && plotDlg.maxValue() == 5.5 && plotDlg.loadFromRawBytes(QByteArray(reinterpret_cast<const char*>(i0), sizeof(i0)), QStringLiteral("int32_t"), 2, 2) && plotDlg.meanValue() == 25.0);
    QTemporaryDir tmpDir; QVERIFY(tmpDir.isValid()); const QString csvPath = tmpDir.filePath(QStringLiteral("field.csv")), pngPath = tmpDir.filePath(QStringLiteral("field.png"));
    QVERIFY(plotDlg.exportCsv(csvPath) && plotDlg.savePng(pngPath) && QFileInfo::exists(pngPath)); QFile cf(csvPath); QVERIFY(cf.open(QIODevice::ReadOnly)); const QString csvText = QString::fromUtf8(cf.readAll()); QVERIFY(csvText.contains(QStringLiteral("10")) && csvText.contains(QStringLiteral("40")));
    plotDlg.setPlotMode(ArrayPlotDialog::PlotMode::Line1D); plotDlg.setSamples({100.0, 102.0}, 1, 2); plotDlg.setOverlayRanksEnabled(true); plotDlg.setRankOverlaySamples(0, {100.0, 102.0}); plotDlg.setRankOverlaySamples(1, {110.0, 112.0});
    const QString multiCsv = tmpDir.filePath(QStringLiteral("multi_rank.csv")); QVERIFY(plotDlg.exportCsv(multiCsv)); { QFile mcf(multiCsv); QVERIFY(mcf.open(QIODevice::ReadOnly)); const QString mTxt = QString::fromUtf8(mcf.readAll()); QVERIFY(mTxt.contains(QStringLiteral("rank_0,rank_1")) && mTxt.contains(QStringLiteral("112"))); }
    plotDlg.setGnuplotExecutableOverride(QStringLiteral("/nonexistent/gridlock_missing_gnuplot_bin")); QVERIFY(!plotDlg.openInGnuplot(false) && plotDlg.statusText().contains(QStringLiteral("not found"), Qt::CaseInsensitive));
    const QString badGp = tmpDir.filePath(QStringLiteral("mock_fail_gnuplot.sh")); { QFile gf(badGp); QVERIFY(gf.open(QIODevice::WriteOnly)); gf.write("#!/bin/sh\necho 'gnuplot syntax error: bad terminal' >&2\nexit 1\n"); gf.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner); }
    plotDlg.setGnuplotExecutableOverride(badGp); QVERIFY(plotDlg.openInGnuplot(false)); QTRY_VERIFY_WITH_TIMEOUT(plotDlg.statusText().contains(QStringLiteral("gnuplot syntax error")), 3000);
    PointerGraphDialog pgDlg; QVERIFY(pgDlg.findChild<QPushButton*>(QStringLiteral("pointerGraphRefreshBtn")) && pgDlg.findChild<QCheckBox*>(QStringLiteral("pointerGraphAutoRefreshCheck")) && pgDlg.isAutoRefreshEnabled());
    pgDlg.pinRootExpression(QStringLiteral("head")); pgDlg.upsertStructNode(QStringLiteral("head"), QStringLiteral("ListNode"), QStringLiteral("0x7fff1000"), {{QStringLiteral("val"), QStringLiteral("42"), QStringLiteral("int")}, {QStringLiteral("next"), QStringLiteral("0x7fff2000"), QStringLiteral("ListNode*")}}); QVERIFY(pgDlg.pinnedRootExpressions() == QStringList{QStringLiteral("head")} && pgDlg.mutatedFieldCount() == 0);
    pgDlg.onTargetStopped(0); pgDlg.upsertStructNode(QStringLiteral("head"), QStringLiteral("ListNode"), QStringLiteral("0x7fff1000"), {{QStringLiteral("val"), QStringLiteral("99"), QStringLiteral("int")}, {QStringLiteral("next"), QStringLiteral("0x7fff2000"), QStringLiteral("ListNode*")}});
    QVERIFY(pgDlg.pinnedRootExpressions() == QStringList{QStringLiteral("head")} && pgDlg.isFieldMutated(QStringLiteral("head"), QStringLiteral("val")) && !pgDlg.isFieldMutated(QStringLiteral("head"), QStringLiteral("next")) && pgDlg.fieldMutationSummary(QStringLiteral("head"), QStringLiteral("val")) == QStringLiteral("42 -> 99") && pgDlg.mutatedFieldCount() == 1);
    testPointerGraphDagLayoutAndAliasSplitting(); testArrayPlotterScientificExtensions(); testStructLayoutAsyncAndCalculatorUx(); testAutocompleteContextGraphAndKeybindPreferences();
    gridlock::tests::releaseSharedMainWindow();
    QTemporaryDir isoCfgDir; QVERIFY(isoCfgDir.isValid());
    auto& cfg = gridlock::core::ConfigManager::instance();
    const QString prevWorkspace = cfg.workspacePath();
    const bool hadCfgEnv = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prevCfgEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    struct StartupEnvGuard {
        bool hadEnv; QByteArray prevEnv; QString prevWs;
        ~StartupEnvGuard() {
            if (hadEnv) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
            else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
            gridlock::core::ConfigManager::instance().setWorkspace(prevWs);
        }
    } startupEnvGuard{hadCfgEnv, prevCfgEnv, prevWorkspace};
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", isoCfgDir.path().toUtf8());
    cfg.setWorkspace(isoCfgDir.path());
    auto& tm = gridlock::core::ThemeManager::instance(); tm.applyTheme(QStringLiteral("gridlock_slate"), true); const QString qssCache = tm.cachedQssFilePath(QStringLiteral("gridlock_slate")); QVERIFY(QFileInfo::exists(qssCache) && QFileInfo(qssCache).size() > 100);
    QElapsedTimer startupTimer; startupTimer.start(); tm.initialize(); gridlock::ui::MainWindow mw; mw.resize(1280, 800); mw.show(); const qint64 startupMs = startupTimer.elapsed(); QVERIFY2(startupMs < 2000, qPrintable(QStringLiteral("Startup took %1 ms").arg(startupMs)));
    QApplication::processEvents();
    auto* bottomTabs = mw.findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"));
    QVERIFY(bottomTabs != nullptr);
    QVERIFY(!mw.isBottomTabMaterialized(QStringLiteral("HpcConsoleDock")));
    QVERIFY(!mw.isBottomTabMaterialized(QStringLiteral("TerminalDock")));
    QVERIFY(!mw.isBottomTabMaterialized(QStringLiteral("ReferenceManualWidget")));
    auto* term = mw.terminalDock();
    auto* ref = mw.referenceManualWidget();
    QVERIFY(term && ref && !term->isShellStarted() && !ref->isDocsetsInitialized());
    gridlock::ui::HpcConsoleWidget* pm = nullptr;
    for (int i = 0; i < bottomTabs->count(); ++i) {
        if (bottomTabs->tabText(i).contains(QStringLiteral("Package"), Qt::CaseInsensitive)) {
            bottomTabs->setTabVisible(i, true);
            bottomTabs->setCurrentIndex(i);
            QApplication::processEvents();
            pm = static_cast<gridlock::ui::HpcConsoleWidget*>(mw.findChild<QWidget*>(QStringLiteral("HpcConsoleDock")));
            break;
        }
    }
    QVERIFY(pm != nullptr);
    bottomTabs->setCurrentWidget(term); QApplication::processEvents(); bottomTabs->setCurrentWidget(ref); QApplication::processEvents(); bottomTabs->setCurrentWidget(pm); QApplication::processEvents(); QVERIFY(term->isShellStarted() && ref->isDocsetsInitialized() && pm->isPackagesLoaded());
    // Package Manager lives under the last (Docs) vertical bottom rail tab and submits searches explicitly (no keystroke hotload).
    {
        auto* bottomRail = mw.findChild<QWidget*>(QStringLiteral("bottomToolWindowRail"));
        auto* mpiRailBtn = mw.findChild<QToolButton*>(QStringLiteral("bottomRailBtn_MPI"));
        auto* docsRailBtn = mw.findChild<QToolButton*>(QStringLiteral("bottomRailBtn_Docs"));
        QVERIFY(bottomRail && mpiRailBtn && docsRailBtn);
        const auto railBtns = bottomRail->findChildren<QToolButton*>();
        QVERIFY(!railBtns.isEmpty());
        QCOMPARE(railBtns.last(), docsRailBtn);
        QVERIFY2(!mpiRailBtn->toolTip().contains(QStringLiteral("Package Manager"), Qt::CaseInsensitive), qPrintable(mpiRailBtn->toolTip()));
        QVERIFY2(docsRailBtn->toolTip().contains(QStringLiteral("Package Manager"), Qt::CaseInsensitive), qPrintable(docsRailBtn->toolTip()));
        const int pmIdx = bottomTabs->indexOf(pm);
        QVERIFY(pmIdx >= 0);
        mpiRailBtn->click(); QApplication::processEvents();
        QVERIFY2(!bottomTabs->isTabVisible(pmIdx), "Package Manager must not be visible under MPI rail group");
        docsRailBtn->click(); QApplication::processEvents();
        QVERIFY2(bottomTabs->isTabVisible(pmIdx), "Package Manager must be visible under the last (Docs) rail group");
        bottomTabs->setCurrentWidget(pm); QApplication::processEvents();
        auto* pmSearchEdit = pm->findChild<QLineEdit*>(QStringLiteral("packageSearchInput"));
        auto* pmSubmitBtn = pm->findChild<QPushButton*>(QStringLiteral("packageSearchSubmitBtn"));
        auto* pmRawArea = pm->findChild<QPlainTextEdit*>();
        QPushButton* pmClearBtn = nullptr;
        for (QPushButton* b : pm->findChildren<QPushButton*>()) {
            if (b->text().contains(QStringLiteral("Clear"), Qt::CaseInsensitive)) { pmClearBtn = b; break; }
        }
        QVERIFY(pmSearchEdit && pmSubmitBtn && pmSubmitBtn->isVisible() && pmRawArea && pmClearBtn);
        pmClearBtn->click(); QApplication::processEvents();
        QVERIFY(pmRawArea->toPlainText().isEmpty());
        QTest::keyClicks(pmSearchEdit, QStringLiteral("zzzz_no_hotload_query"));
        QApplication::processEvents();
        for (QTimer* t : pm->findChildren<QTimer*>()) QVERIFY2(!t->isActive(), "Typing in Package Manager must not arm a hotload timer");
        QApplication::processEvents();
        QVERIFY2(pmRawArea->toPlainText().isEmpty(), "Typing in Package Manager must not execute a query before submit");
        pmSubmitBtn->click(); QApplication::processEvents();
        QVERIFY2(!pmRawArea->toPlainText().isEmpty(), "Clicking Search/Submit must execute the package query");
        pmClearBtn->click(); QApplication::processEvents();
        QVERIFY(pmRawArea->toPlainText().isEmpty());
        QTest::keyClicks(pmSearchEdit, QStringLiteral("zzzz_return_submit_query"));
        QApplication::processEvents();
        QVERIFY(pmRawArea->toPlainText().isEmpty());
        QTest::keyClick(pmSearchEdit, Qt::Key_Return);
        QApplication::processEvents();
        QVERIFY2(!pmRawArea->toPlainText().isEmpty(), "Pressing Return in package search input must execute the package query");
    }
    // Global QComboBox popup left-alignment, non-blocky accent-border selection, and unclipped popup width across dark & light themes.
    {
        const QString savedTheme = tm.activeThemeId();
        auto* profCombo = mw.findChild<QComboBox*>(QStringLiteral("buildProfileCombo"));
        (void)mw.expressionEvaluatorWidget();
        QWidget* evalWidget = nullptr;
        for (int ti = 0; ti < bottomTabs->count(); ++ti) {
            if (bottomTabs->tabText(ti).contains(QStringLiteral("Evaluator"), Qt::CaseInsensitive)) { evalWidget = bottomTabs->widget(ti); break; }
        }
        auto* evalTargetCombo = evalWidget ? evalWidget->findChild<QComboBox*>() : nullptr;
        QVERIFY(profCombo && evalTargetCombo);
        QCOMPARE(qApp->style()->styleHint(QStyle::SH_ComboBox_Popup, nullptr, profCombo), 0);
        const QString capDir = qEnvironmentVariable("GRIDLOCK_VERIFY_COMBO_POPUP_DIR");
        for (const QString& themeId : {QStringLiteral("daylight_light"), QStringLiteral("gridlock_slate")}) {
            tm.applyTheme(themeId, false); mw.propagateThemeToAllWidgets(); QApplication::processEvents();
            const QString qss = qApp->styleSheet();
            QVERIFY2(qss.contains(QStringLiteral("QComboBox QAbstractItemView::item")) &&
                         qss.contains(QStringLiteral("text-align: left")) &&
                         qss.contains(QStringLiteral("QComboBox QAbstractItemView::item:selected")) &&
                         qss.contains(QStringLiteral("border-left: 2px solid")),
                     qPrintable(QStringLiteral("Theme '%1' missing left-aligned QComboBox popup rules").arg(themeId)));
            mw.selectBottomToolGroup(QStringLiteral("Debug"));
            if (auto* buildDock = mw.findChild<QWidget*>(QStringLiteral("BuildDiagnosticsDock"))) bottomTabs->setCurrentWidget(buildDock);
            QApplication::processEvents();
            profCombo->showPopup(); QApplication::processEvents();
            QVERIFY(profCombo->view() && profCombo->view()->textElideMode() == Qt::ElideNone);
            const int neededProfW = profCombo->view()->fontMetrics().horizontalAdvance(QStringLiteral("RelWithDebInfo")) + 24;
            QVERIFY2(profCombo->view()->minimumWidth() >= neededProfW,
                     qPrintable(QStringLiteral("profCombo popup minW=%1 < needed=%2").arg(profCombo->view()->minimumWidth()).arg(neededProfW)));
            if (!capDir.isEmpty()) {
                QDir().mkpath(capDir);
                profCombo->view()->setCurrentIndex(profCombo->model()->index(profCombo->findText(QStringLiteral("RelWithDebInfo")), 0));
                QApplication::processEvents();
                QPixmap shot = mw.grab();
                if (QWidget* pop = profCombo->view()->window()) {
                    QPainter p(&shot);
                    p.drawPixmap(profCombo->mapTo(&mw, QPoint(0, profCombo->height() + 2)), pop->grab());
                }
                shot.save(QDir(capDir).filePath(QStringLiteral("combo_profile_%1.png").arg(themeId)), "PNG");
            }
            profCombo->hidePopup(); QApplication::processEvents();
            bottomTabs->setCurrentWidget(evalWidget); QApplication::processEvents();
            evalTargetCombo->showPopup(); QApplication::processEvents();
            const int neededEvalW = evalTargetCombo->view()->fontMetrics().horizontalAdvance(QStringLiteral("All Ranks")) + 24;
            QVERIFY2(evalTargetCombo->view()->minimumWidth() >= neededEvalW,
                     qPrintable(QStringLiteral("evalTargetCombo popup minW=%1 < needed=%2").arg(evalTargetCombo->view()->minimumWidth()).arg(neededEvalW)));
            if (!capDir.isEmpty()) {
                evalTargetCombo->view()->setCurrentIndex(evalTargetCombo->model()->index(0, 0));
                QApplication::processEvents();
                QPixmap shot = mw.grab();
                if (QWidget* pop = evalTargetCombo->view()->window()) {
                    QPainter p(&shot);
                    p.drawPixmap(evalTargetCombo->mapTo(&mw, QPoint(0, evalTargetCombo->height() + 2)), pop->grab());
                }
                shot.save(QDir(capDir).filePath(QStringLiteral("combo_allranks_%1.png").arg(themeId)), "PNG");
            }
            evalTargetCombo->hidePopup(); QApplication::processEvents();
        }
        if (tm.activeThemeId() != savedTheme) { tm.applyTheme(savedTheme, false); mw.propagateThemeToAllWidgets(); }
    }
    // Progressive disclosure & <=1180px toolbar audit across Source, Debug, Binary, and MPI (ranks=8) at 1280x800.
    auto* mainTb = mw.findChild<QToolBar*>(QStringLiteral("MainToolbar")); auto* navTb = mw.findChild<QToolBar*>(QStringLiteral("AddressNavToolbar"));
    auto* rackDock = mw.findChild<QDockWidget*>(QStringLiteral("ServerRackDock")); auto* rankSpin = mw.findChild<QSpinBox*>(QStringLiteral("toolbarRankSpin"));
    auto* targetSel = mw.findChild<QComboBox*>(QStringLiteral("toolbarTargetSelector")); auto* scopeCombo = mw.findChild<QComboBox*>(QStringLiteral("toolbarExecutionScopeCombo")); auto* pauseAllBtn = mw.findChild<QToolButton*>(QStringLiteral("toolbarPauseAllRanksBtn"));
    auto* contBtn = mw.findChild<QToolButton*>(QStringLiteral("toolbarContinueBtn")); auto* launchOptBtn = mw.findChild<QToolButton*>(QStringLiteral("toolbarLaunchOptionsBtn"));
    QVERIFY(mainTb && navTb && rackDock && rankSpin && targetSel && scopeCombo && pauseAllBtn && contBtn && launchOptBtn);
    QVERIFY2(contBtn->toolButtonStyle() == Qt::ToolButtonIconOnly && contBtn->toolTip().contains(QStringLiteral("Continue Execution")) && launchOptBtn->toolButtonStyle() == Qt::ToolButtonTextBesideIcon && !launchOptBtn->text().trimmed().isEmpty() && launchOptBtn->text().contains(QStringLiteral("Config")), qPrintable(QStringLiteral("contStyle=%1 opt='%2'").arg(static_cast<int>(contBtn->toolButtonStyle())).arg(launchOptBtn->text())));
    QMenu* debugMenu = nullptr; for (QAction* ma : mw.menuBar()->actions()) if (ma->menu() && ma->menu()->title().remove(QLatin1Char('&')) == QLatin1String("Debug")) debugMenu = ma->menu();
    QAction* runMenuAct = nullptr; for (QAction* da : debugMenu ? debugMenu->actions() : QList<QAction*>()) { if (da->objectName() == QLatin1String("actionRunTarget") || da->text().contains(QStringLiteral("Run Target"))) runMenuAct = da; QVERIFY2(!da->isCheckable(), qPrintable(QStringLiteral("Non-toggle Debug menu action '%1' must not be checkable").arg(da->text()))); }
    QVERIFY(debugMenu != nullptr && runMenuAct != nullptr && !runMenuAct->isCheckable());
    // Verify unified menu hierarchy, canonical shortcuts, bottom panels/docks submenus, and Command Palette parity.
    QVERIFY(debugMenu->findChild<QMenu*>(QStringLiteral("menuDebugTimeTravel")) != nullptr &&
            debugMenu->findChild<QMenu*>(QStringLiteral("menuDebugExecutionScope")) != nullptr);
    auto* prefAct = mw.findChild<QAction*>(QStringLiteral("actionPreferences"));
    auto* openSrcAct = mw.findChild<QAction*>(QStringLiteral("actionOpenSourceFile"));
    auto* exitAct = mw.findChild<QAction*>(QStringLiteral("actionExit"));
    auto* gotoDefAct = mw.findChild<QAction*>(QStringLiteral("actionGoToDefinition"));
    auto* openWsAct = mw.findChild<QAction*>(QStringLiteral("file.open_workspace"));
    auto* runNoDbgAct = mw.findChild<QAction*>(QStringLiteral("debug.run_without_debugger"));
    auto* tutAct = mw.findChild<QAction*>(QStringLiteral("actionInteractiveTutorials"));
    auto* seekBar = mw.findChild<QLineEdit*>(QStringLiteral("cutterSeekBar"));
    QVERIFY(prefAct && prefAct->shortcut() == QKeySequence(Qt::CTRL | Qt::Key_Comma));
    QVERIFY(openSrcAct && openSrcAct->shortcut() == QKeySequence(Qt::CTRL | Qt::Key_O));
    QVERIFY(exitAct && exitAct->shortcut() == QKeySequence(Qt::CTRL | Qt::Key_Q));
    QVERIFY(gotoDefAct && gotoDefAct->shortcut() == QKeySequence(Qt::Key_F12));
    QVERIFY(runMenuAct->shortcut() == QKeySequence(Qt::ALT | Qt::Key_R));
    QVERIFY(openWsAct != nullptr && runNoDbgAct != nullptr && tutAct != nullptr);
    QVERIFY(seekBar && seekBar->placeholderText() == QStringLiteral("Go to Address / Symbol (Ctrl+G)"));
    auto* viewDocksMenu = mw.findChild<QMenu*>(QStringLiteral("menuViewDocks"));
    auto* viewBottomPanelsMenu = mw.findChild<QMenu*>(QStringLiteral("menuViewBottomPanels"));
    auto* docksPanelsAct = mw.findChild<QAction*>(QStringLiteral("actionViewDocksAndPanels"));
    QVERIFY(docksPanelsAct != nullptr);
    QVERIFY2(viewDocksMenu == nullptr, "3-column Docks & Panels popup must be moved into Preferences");
    QVERIFY2(viewBottomPanelsMenu == nullptr, "Bottom Panels submenu must be merged into Docks & Panels");
    {
        gridlock::ui::CommandPaletteDialog cp(&mw);
        cp.populateFromMainWindow(&mw);
        cp.openWithScope(gridlock::ui::CommandPaletteDialog::Scope::Actions);
        QSet<QString> seenTitles;
        for (int i = 0; i < cp.resultCount(); ++i) {
            const auto item = cp.resultItemAt(i);
            QVERIFY2(!seenTitles.contains(item.title), qPrintable(QStringLiteral("Duplicate palette action: %1").arg(item.title)));
            seenTitles.insert(item.title);
            QVERIFY2(!item.title.contains(QStringLiteral("  ")), qPrintable(QStringLiteral("Broken && unescape in title: %1").arg(item.title)));
        }
        cp.setFilterText(QStringLiteral("> Pointer"));
        QVERIFY2(cp.resultCount() > 0 && cp.resultItemAt(0).title.contains(QStringLiteral("Pointer & Struct Graph Visualizer")),
                 qPrintable(cp.resultCount() > 0 ? cp.resultItemAt(0).title : QStringLiteral("<empty>")));
        cp.setFilterText(QStringLiteral("> Step Instruction"));
        QVERIFY2(cp.resultCount() > 0 && cp.resultItemAt(0).badge != QStringLiteral("Alt+S"), "Step Instruction must not advertise phantom Alt+S");
        cp.setFilterText(mw.isDebugSessionActive() ? QStringLiteral("> Debug: Running") : QStringLiteral("> Debug: Run Target"));
        QVERIFY2(cp.resultCount() > 0 && cp.resultItemAt(0).badge == QKeySequence(Qt::ALT | Qt::Key_R).toString(QKeySequence::NativeText),
                 qPrintable(cp.resultCount() > 0 ? (cp.resultItemAt(0).title + QStringLiteral(" badge=") + cp.resultItemAt(0).badge) : QStringLiteral("<empty>")));
        cp.reject();
    }
    auto* searchBtn = mw.findChild<QPushButton*>(QStringLiteral("toolbarSearchEverywhereBtn"));
    QVERIFY2(searchBtn && !searchBtn->icon().isNull() && searchBtn->width() >= 26 && searchBtn->height() >= 22, qPrintable(QStringLiteral("searchBtn=%1x%2 iconNull=%3").arg(searchBtn ? searchBtn->width() : -1).arg(searchBtn ? searchBtn->height() : -1).arg(!searchBtn || searchBtn->icon().isNull())));
    {
        struct SzGuard { ~SzGuard() { gridlock::core::ConfigManager::instance().setSearchPopupSize(QStringLiteral("large")); } } szGuard;
        gridlock::core::ConfigManager::instance().setSearchPopupSize(QStringLiteral("large"));
        searchBtn->click(); QApplication::processEvents();
        auto* palDlg = mw.findChild<gridlock::ui::CommandPaletteDialog*>(QStringLiteral("CommandPaletteDialog"));
        QVERIFY(palDlg && palDlg->isVisible() && palDlg->headerBar() && palDlg->inputEdit() && palDlg->sizePresetButton());
        const int hdrBot = palDlg->headerBar()->geometry().bottom();
        const int inpTop = palDlg->inputEdit()->geometry().top();
        QVERIFY2(inpTop - hdrBot >= 6, qPrintable(QStringLiteral("hdrBot=%1 inpTop=%2 gap=%3").arg(hdrBot).arg(inpTop).arg(inpTop - hdrBot)));
        auto& cfg = gridlock::core::ConfigManager::instance();
        cfg.setSearchPopupSize(QStringLiteral("small")); QApplication::processEvents(); const QSize szS = palDlg->size(); QCOMPARE(palDlg->sizePresetButton()->text(), QStringLiteral("S"));
        cfg.setSearchPopupSize(QStringLiteral("medium")); QApplication::processEvents(); const QSize szM = palDlg->size(); QCOMPARE(palDlg->sizePresetButton()->text(), QStringLiteral("M"));
        cfg.setSearchPopupSize(QStringLiteral("large")); QApplication::processEvents(); const QSize szL = palDlg->size(); QCOMPARE(palDlg->sizePresetButton()->text(), QStringLiteral("L"));
        cfg.setSearchPopupSize(QStringLiteral("xlarge")); QApplication::processEvents(); const QSize szXL = palDlg->size(); QCOMPARE(palDlg->sizePresetButton()->text(), QStringLiteral("XL"));
        QVERIFY2(szS.width() < szM.width() && szM.width() < szL.width() && szL.width() < szXL.width() && szS.height() < szM.height() && szM.height() < szL.height() && szL.height() < szXL.height(), qPrintable(QStringLiteral("S=%1x%2 M=%3x%4 L=%5x%6 XL=%7x%8").arg(szS.width()).arg(szS.height()).arg(szM.width()).arg(szM.height()).arg(szL.width()).arg(szL.height()).arg(szXL.width()).arg(szXL.height())));
        palDlg->sizePresetButton()->click(); QApplication::processEvents(); QCOMPARE(cfg.searchPopupSize(), QStringLiteral("small"));
        palDlg->reject(); QApplication::processEvents();
    }
    rankSpin->setValue(1); mw.setWorkspacePerspective(QStringLiteral("Source")); QApplication::processEvents();
    auto* extBtn = mainTb->findChild<QToolButton*>(QStringLiteral("qt_toolbar_ext_button"));
    QVERIFY2(!navTb->isVisible() && !mw.disassemblyView()->isVisible() && !rackDock->isVisible() && !scopeCombo->isVisible() && !pauseAllBtn->isVisible() && targetSel->width() >= 165 && rankSpin->width() >= 80 && scopeCombo->minimumWidth() >= 115 && mainTb->sizeHint().width() <= 1180 && (!extBtn || !extBtn->isVisible()), qPrintable(QStringLiteral("src w=%1 ts=%2 rs=%3 scMin=%4 ext=%5").arg(mainTb->sizeHint().width()).arg(targetSel->width()).arg(rankSpin->width()).arg(scopeCombo->minimumWidth()).arg(extBtn && extBtn->isVisible())));
    const QImage tbSrc1280 = mainTb->grab().toImage();
    mw.setWorkspacePerspective(QStringLiteral("Debug")); QApplication::processEvents();
    QVERIFY2(!navTb->isVisible() && !mw.disassemblyView()->isVisible() && mw.editorTabManager()->isVisible() && !rackDock->isVisible() && !scopeCombo->isVisible() && mainTb->sizeHint().width() <= 1180,
             "On viewports < 1600px wide, DEBUG perspective stays Source-only until Disassembly Split is toggled or assembly stop occurs");
    mw.setDisassemblySplitVisible(true); QApplication::processEvents();
    QVERIFY(navTb->isVisible() && mw.disassemblyView()->isVisible() && mw.editorTabManager()->isVisible());
    mw.setDisassemblySplitVisible(false); QApplication::processEvents();
    // Verify DisassemblyView standardized header button casing & badge (LAYOUT-025) and MemView font-scaled controls + tooltips/objectNames (LAYOUT-024).
    if (auto* dv = mw.disassemblyView()) {
        auto* stepiBtn = dv->findChild<QPushButton*>(QStringLiteral("disasmStepiBtn"));
        auto* nextiBtn = dv->findChild<QPushButton*>(QStringLiteral("disasmNextiBtn"));
        auto* splitBtn = dv->findChild<QPushButton*>(QStringLiteral("cutterSplitViewBtn"));
        auto* decompBtn = dv->findChild<QPushButton*>(QStringLiteral("cutterDecompilerBtn"));
        auto* cfgBtn = dv->findChild<QPushButton*>(QStringLiteral("cutterCfgToggleBtn"));
        auto* badge = dv->findChild<QLabel*>(QStringLiteral("cutterDisasmBadge"));
        QVERIFY(stepiBtn && stepiBtn->text() == QStringLiteral("StepI"));
        QVERIFY(nextiBtn && nextiBtn->text() == QStringLiteral("NextI"));
        QVERIFY(splitBtn && splitBtn->text() == QStringLiteral("Split"));
        QVERIFY(decompBtn && decompBtn->text() == QStringLiteral("Decompile"));
        QVERIFY(cfgBtn && (cfgBtn->text() == QStringLiteral("CFG (Space)") || cfgBtn->text() == QStringLiteral("Linear (Space)")));
        QVERIFY(badge && !badge->text().startsWith(QStringLiteral("DISASM | ")));
    }
    if (auto* mv = mw.findChild<gridlock::ui::MemView*>()) {
        auto* hdr = mv->findChild<QWidget*>(QStringLiteral("cutterMemHeader"));
        QVERIFY(hdr && hdr->maximumHeight() > 100);
        for (const char* name : {"memHexModeBtn", "memMapModeBtn", "memSourceBadge", "memPopOutBtn",
                                 "cutterMemAddressEdit", "memLengthSpin", "memTypeCombo", "memReadBtn",
                                 "memExportBtn", "memBaselineRankSpin", "memPinRankBtn", "memTargetRankSpin", "memDiffBtn"}) {
            auto* ctrl = mv->findChild<QWidget*>(QLatin1String(name));
            QVERIFY2(ctrl && !ctrl->toolTip().trimmed().isEmpty(), qPrintable(QStringLiteral("Missing objectName or tooltip on MemView control: %1").arg(QLatin1String(name))));
        }
    }
    mw.setWorkspacePerspective(QStringLiteral("Binary")); QApplication::processEvents(); QVERIFY2(navTb->isVisible() && mw.disassemblyView()->isVisible() && !rackDock->isVisible() && !scopeCombo->isVisible() && mainTb->sizeHint().width() <= 1180, qPrintable(QStringLiteral("bin w=%1").arg(mainTb->sizeHint().width())));
    rankSpin->setValue(8); mw.setWorkspacePerspective(QStringLiteral("Debug")); QApplication::processEvents();
    QVERIFY2(rackDock->isVisible() && scopeCombo->isVisible() && pauseAllBtn->isVisible() && targetSel->width() >= 165 && rankSpin->width() >= 80 && scopeCombo->width() >= 115 && mainTb->sizeHint().width() <= 1260 && (!extBtn || !extBtn->isVisible()), qPrintable(QStringLiteral("mpi w=%1 ts=%2 rs=%3 sc=%4 ext=%5").arg(mainTb->sizeHint().width()).arg(targetSel->width()).arg(rankSpin->width()).arg(scopeCombo->width()).arg(extBtn && extBtn->isVisible())));
    if (const QString tbPng = qEnvironmentVariable("GRIDLOCK_VERIFY_TOOLBAR_PNG"); !tbPng.isEmpty()) {
        const QImage tbMpi1280 = mainTb->grab().toImage(); mw.resize(1600, 900); QApplication::processEvents(); const QImage tbMpi1600 = mainTb->grab().toImage();
        QImage out(1600, tbSrc1280.height() + tbMpi1280.height() + tbMpi1600.height() + 24, QImage::Format_ARGB32_Premultiplied); out.fill(QColor(15, 23, 42)); QPainter p(&out); p.drawImage(0, 4, tbSrc1280); p.drawImage(0, tbSrc1280.height() + 12, tbMpi1280); p.drawImage(0, tbSrc1280.height() + tbMpi1280.height() + 20, tbMpi1600); p.end(); out.save(tbPng);
    }
    {
        auto& cfg = gridlock::core::ConfigManager::instance();
        struct TbLayoutGuard { ~TbLayoutGuard() { gridlock::core::ConfigManager::instance().setToolbarLayout(gridlock::core::ConfigManager::defaultToolbarLayout()); } } tbGuard;
        QCOMPARE(cfg.defaultToolbarLayout(), (QStringList{QStringLiteral("target_selector"), QStringLiteral("config_menu"), QStringLiteral("rank_spin"), QStringLiteral("separator"), QStringLiteral("build"), QStringLiteral("run"), QStringLiteral("separator"), QStringLiteral("continue"), QStringLiteral("pause"), QStringLiteral("stop"), QStringLiteral("separator"), QStringLiteral("step_over"), QStringLiteral("step_into"), QStringLiteral("step_out"), QStringLiteral("run_to_cursor"), QStringLiteral("separator"), QStringLiteral("record"), QStringLiteral("flex_spacer"), QStringLiteral("address_nav"), QStringLiteral("search_everywhere"), QStringLiteral("perspectives")}));
        QVERIFY(targetSel->x() < launchOptBtn->x() && launchOptBtn->x() < rankSpin->x() && rankSpin->x() < searchBtn->x());
        cfg.setToolbarLayout({QStringLiteral("spacer"), QStringLiteral("separator"), QStringLiteral("flex_spacer")});
        QCOMPARE(cfg.toolbarLayout(), cfg.defaultToolbarLayout());
        cfg.setToolbarLayout({QStringLiteral("run"), QStringLiteral("plugin:mock_action"), QStringLiteral("address_nav")});
        QApplication::processEvents();
        QVERIFY(cfg.toolbarLayout().contains(QStringLiteral("plugin:mock_action")) && cfg.toolbarLayout().contains(QStringLiteral("address_nav")) && !searchBtn->isVisible());
        cfg.setToolbarLayout({QStringLiteral("search_everywhere"), QStringLiteral("spacer"), QStringLiteral("run"), QStringLiteral("flex_spacer"), QStringLiteral("target_selector"), QStringLiteral("rank_spin"), QStringLiteral("perspectives")});
        QApplication::processEvents();
        auto* fixedSp = mainTb->findChild<QWidget*>(QStringLiteral("toolbarFixedSpacer"));
        auto* flexSp = mainTb->findChild<QWidget*>(QStringLiteral("toolbarFlexSpacer"));
        QVERIFY2(fixedSp && fixedSp->width() == 24 && flexSp && flexSp->width() > 60 && searchBtn->isVisible() && targetSel->isVisible() && !launchOptBtn->isVisible() && searchBtn->x() < targetSel->x() && mw.findChild<QToolButton*>(QStringLiteral("toolbarLaunchOptionsBtn")) != nullptr && mw.findChild<QToolButton*>(QStringLiteral("toolbarContinueBtn")) == nullptr, qPrintable(QStringLiteral("fixedW=%1 flexW=%2 sX=%3 tX=%4").arg(fixedSp ? fixedSp->width() : -1).arg(flexSp ? flexSp->width() : -1).arg(searchBtn->x()).arg(targetSel->x())));
        cfg.setToolbarLayout({QStringLiteral("target_selector"), QStringLiteral("run"), QStringLiteral("search_everywhere"), QStringLiteral("perspectives")});
        QApplication::processEvents();
        const int wNoTrail = mainTb->sizeHint().width(), searchXNoTrail = searchBtn->x();
        cfg.setToolbarLayout({QStringLiteral("target_selector"), QStringLiteral("run"), QStringLiteral("search_everywhere"), QStringLiteral("perspectives"), QStringLiteral("flex_spacer")});
        QApplication::processEvents();
        QVERIFY2(mainTb->findChild<QWidget*>(QStringLiteral("toolbarFlexSpacer")) == nullptr && mainTb->sizeHint().width() == wNoTrail && searchBtn->x() == searchXNoTrail, qPrintable(QStringLiteral("trail w=%1 vs %2 sX=%3 vs %4").arg(mainTb->sizeHint().width()).arg(wNoTrail).arg(searchBtn->x()).arg(searchXNoTrail)));
        cfg.setSearchPopupSize(QStringLiteral("small"));
        gridlock::ui::PreferencesDialog tbPrefs(&mw);
        auto* szCombo = tbPrefs.findChild<QComboBox*>(QStringLiteral("searchPopupSizeCombo"));
        QVERIFY(szCombo && szCombo->count() == 4 && szCombo->currentData().toString() == QStringLiteral("small"));
        cfg.setSearchPopupSize(QStringLiteral("large")); szCombo->setCurrentIndex(szCombo->findData(QStringLiteral("large")));
        auto* tbList = tbPrefs.findChild<QListWidget*>(QStringLiteral("toolbarLayoutList"));
        auto* availList = tbPrefs.findChild<QListWidget*>(QStringLiteral("toolbarAvailableList"));
        auto* addSpBtn = tbPrefs.findChild<QPushButton*>(QStringLiteral("toolbarAddSpacerBtn"));
        auto* addFlexBtn = tbPrefs.findChild<QPushButton*>(QStringLiteral("toolbarAddFlexSpacerBtn"));
        auto* remTbBtn = tbPrefs.findChild<QPushButton*>(QStringLiteral("toolbarRemoveItemBtn"));
        auto* hiddenCombo = tbPrefs.findChild<QComboBox*>(QStringLiteral("toolbarHiddenControlsCombo"));
        auto* resetTbBtn = tbPrefs.findChild<QPushButton*>(QStringLiteral("toolbarResetDefaultBtn"));
        auto* bb = tbPrefs.findChild<QDialogButtonBox*>();
        QVERIFY(tbList && availList && addSpBtn && addFlexBtn && remTbBtn && hiddenCombo && resetTbBtn && bb && hiddenCombo->isEnabled() && hiddenCombo->findData(QStringLiteral("config_menu")) >= 0);
        while (tbList->count() > 1 && remTbBtn->isEnabled()) { tbList->setCurrentRow(0); remTbBtn->click(); }
        QVERIFY2(tbList->count() == 2 && !remTbBtn->isEnabled(), "ToolbarSettingsPage must disable Remove on the last real control even when a flex_spacer remains");
        tbList->setCurrentRow(1); QVERIFY(remTbBtn->isEnabled()); remTbBtn->click();
        QVERIFY2(tbList->count() == 1 && !remTbBtn->isEnabled(), "ToolbarSettingsPage must disable Remove when only one real control remains");
        mainTb->setOrientation(Qt::Vertical); QVERIFY(mainTb->maximumHeight() > 32);
        for (QAction* a : mw.findChildren<QAction*>()) if (a->objectName() == QLatin1String("actionResetToolbars")) { a->trigger(); break; }
        QVERIFY(mainTb->orientation() == Qt::Horizontal && mainTb->maximumHeight() == QWIDGETSIZE_MAX && mainTb->minimumHeight() >= 28 && mw.toolBarBreak(navTb) && (navTb->allowedAreas() == (Qt::TopToolBarArea | Qt::BottomToolBarArea)));
        resetTbBtn->click(); bb->button(QDialogButtonBox::Apply)->click(); QApplication::processEvents();
        QCOMPARE(cfg.toolbarLayout(), cfg.defaultToolbarLayout());
        QVERIFY2(launchOptBtn->isVisible() && targetSel->x() < launchOptBtn->x() && launchOptBtn->x() < searchBtn->x(), qPrintable(QStringLiteral("reset targetX=%1 optX=%2 searchX=%3").arg(targetSel->x()).arg(launchOptBtn->x()).arg(searchBtn->x())));

        // Verify Execution & Stepping Toolbar grouping, Run to Cursor button, action-name toggle, and Compact/Standard/Large sizing.
        struct ExecTbGuard {
            ~ExecTbGuard() {
                auto& c = gridlock::core::ConfigManager::instance();
                c.setShowExecutionButtonLabels(false);
                c.setExecutionButtonSize(QStringLiteral("standard"));
            }
        } execTbGuard;
        auto* buildBtn = mw.findChild<QToolButton*>(QStringLiteral("toolbarBuildSplitBtn"));
        auto* runBtn = mw.findChild<QToolButton*>(QStringLiteral("toolbarRunTargetBtn"));
        auto* contBtn2 = mw.findChild<QToolButton*>(QStringLiteral("toolbarContinueBtn"));
        auto* pauseBtn = mw.findChild<QToolButton*>(QStringLiteral("toolbarPauseBtn"));
        auto* stopBtn = mw.findChild<QToolButton*>(QStringLiteral("toolbarStopBtn"));
        auto* stepOverBtn = mw.findChild<QToolButton*>(QStringLiteral("toolbarStepOverBtn"));
        auto* stepIntoBtn = mw.findChild<QToolButton*>(QStringLiteral("toolbarStepIntoBtn"));
        auto* stepOutBtn = mw.findChild<QToolButton*>(QStringLiteral("toolbarStepOutBtn"));
        auto* runCursorBtn = mw.findChild<QToolButton*>(QStringLiteral("toolbarRunToCursorBtn"));
        QVERIFY(buildBtn && runBtn && contBtn2 && pauseBtn && stopBtn && stepOverBtn && stepIntoBtn && stepOutBtn && runCursorBtn);
        QVERIFY(buildBtn->x() < runBtn->x() && runBtn->x() < contBtn2->x() && contBtn2->x() < pauseBtn->x() &&
                pauseBtn->x() < stopBtn->x() && stopBtn->x() < stepOverBtn->x() && stepOverBtn->x() < stepIntoBtn->x() &&
                stepIntoBtn->x() < stepOutBtn->x() && stepOutBtn->x() < runCursorBtn->x());
        if (scopeCombo->isVisible()) QVERIFY(runBtn->x() < scopeCombo->x() && scopeCombo->x() < contBtn2->x());
        QVERIFY(!stepOverBtn->icon().isNull() && !stepIntoBtn->icon().isNull() && !stepOutBtn->icon().isNull() && !runCursorBtn->icon().isNull());
        QVERIFY(stepOverBtn->toolTip().contains(QStringLiteral("F10")) && stepIntoBtn->toolTip().contains(QStringLiteral("F11")) &&
                stepOutBtn->toolTip().contains(QStringLiteral("Shift+F11")) && runCursorBtn->toolTip().contains(QStringLiteral("Ctrl+F10")));
        QCOMPARE(contBtn2->toolButtonStyle(), Qt::ToolButtonIconOnly);
        QCOMPARE(stepOverBtn->toolButtonStyle(), Qt::ToolButtonIconOnly);

        auto* execLblChk = tbPrefs.findChild<QCheckBox*>(QStringLiteral("execToolbarShowLabelsCheck"));
        auto* execSzCombo = tbPrefs.findChild<QComboBox*>(QStringLiteral("execToolbarButtonSizeCombo"));
        QVERIFY(execLblChk && execSzCombo && !execLblChk->isChecked() && execSzCombo->count() == 3 &&
                execSzCombo->currentData().toString() == QStringLiteral("standard"));

        // Toggle action names live: Cont -> Continue + text beside icons with zero elision.
        execLblChk->setChecked(true);
        QApplication::processEvents();
        QCOMPARE(contBtn2->text(), QStringLiteral("Continue"));
        QFont btnFont = gridlock::core::ThemeManager::uiFont();
        btnFont.setWeight(QFont::DemiBold);
        const QFontMetrics btnFm(btnFont);
        for (QToolButton* eb : {contBtn2, pauseBtn, stopBtn, stepOverBtn, stepIntoBtn, stepOutBtn, runCursorBtn}) {
            QCOMPARE(eb->toolButtonStyle(), Qt::ToolButtonTextBesideIcon);
            QVERIFY(!eb->text().isEmpty());
            const int minNeeded = btnFm.horizontalAdvance(eb->text()) + eb->iconSize().width();
            QVERIFY2(eb->minimumWidth() >= minNeeded && eb->sizeHint().width() >= minNeeded,
                     qPrintable(QStringLiteral("%1 text='%2' minW=%3 hintW=%4 needed=%5")
                                    .arg(eb->objectName(), eb->text()).arg(eb->minimumWidth()).arg(eb->sizeHint().width()).arg(minNeeded)));
        }

        // Cycle Compact / Standard / Large live and verify monotonic icon & height scaling.
        execSzCombo->setCurrentIndex(execSzCombo->findData(QStringLiteral("compact")));
        QApplication::processEvents();
        const int hCompact = stepOverBtn->height();
        QCOMPARE(stepOverBtn->iconSize(), QSize(14, 14));

        execSzCombo->setCurrentIndex(execSzCombo->findData(QStringLiteral("standard")));
        QApplication::processEvents();
        const int hStandard = stepOverBtn->height();
        QCOMPARE(stepOverBtn->iconSize(), QSize(18, 18));

        execSzCombo->setCurrentIndex(execSzCombo->findData(QStringLiteral("large")));
        QApplication::processEvents();
        const int hLarge = stepOverBtn->height();
        QCOMPARE(stepOverBtn->iconSize(), QSize(22, 22));
        QVERIFY2(hCompact < hStandard && hStandard < hLarge && mainTb->minimumHeight() >= hLarge,
                 qPrintable(QStringLiteral("heights C=%1 S=%2 L=%3 barMin=%4").arg(hCompact).arg(hStandard).arg(hLarge).arg(mainTb->minimumHeight())));

        // Reset Default restores compact icon-only Continue/stepping + Standard size.
        resetTbBtn->click();
        QApplication::processEvents();
        QVERIFY(!execLblChk->isChecked() && execSzCombo->currentData().toString() == QStringLiteral("standard"));
        QCOMPARE(contBtn2->toolButtonStyle(), Qt::ToolButtonIconOnly);
        QCOMPARE(stepOverBtn->toolButtonStyle(), Qt::ToolButtonIconOnly);

        struct MenuWinCtrlGuard { ~MenuWinCtrlGuard() { gridlock::core::ConfigManager::instance().setShowMenuBarWindowControls(false); } } mwcGuard;
        QVERIFY2(!(mw.windowFlags() & Qt::FramelessWindowHint) && !cfg.showMenuBarWindowControls() && !mw.areMenuBarWindowControlsVisible(), "MainWindow must keep native decorations and default showMenuBarWindowControls to false");
        auto* winCtrlBox = mw.findChild<QWidget*>(QStringLiteral("windowControlsWidget"));
        auto* minBtn = mw.findChild<QToolButton*>(QStringLiteral("windowMinimizeBtn"));
        auto* maxBtn = mw.findChild<QToolButton*>(QStringLiteral("windowMaximizeBtn"));
        auto* clsBtn = mw.findChild<QToolButton*>(QStringLiteral("windowCloseBtn"));
        QVERIFY(winCtrlBox && minBtn && maxBtn && clsBtn && mw.menuBar()->cornerWidget(Qt::TopRightCorner) == nullptr && !winCtrlBox->isVisible() && !minBtn->isVisible() && !maxBtn->isVisible() && !clsBtn->isVisible());
        auto* mwcChk = tbPrefs.findChild<QCheckBox*>(QStringLiteral("menuBarWindowControlsCheck"));
        QVERIFY(mwcChk && !mwcChk->isChecked() && bb && bb->button(QDialogButtonBox::Apply));
        mwcChk->setChecked(true); bb->button(QDialogButtonBox::Apply)->click(); QApplication::processEvents();
        QVERIFY(cfg.showMenuBarWindowControls() && mw.areMenuBarWindowControlsVisible() && !(mw.windowFlags() & Qt::FramelessWindowHint) && mw.menuBar()->cornerWidget(Qt::TopRightCorner) == winCtrlBox && winCtrlBox->isVisible() && minBtn->isVisible() && maxBtn->isVisible() && clsBtn->isVisible());
        mwcChk->setChecked(false); bb->button(QDialogButtonBox::Apply)->click(); QApplication::processEvents();
        QVERIFY2(!cfg.showMenuBarWindowControls() && !mw.areMenuBarWindowControlsVisible() && !(mw.windowFlags() & Qt::FramelessWindowHint) && mw.menuBar()->cornerWidget(Qt::TopRightCorner) == nullptr && !winCtrlBox->isVisible() && !minBtn->isVisible() && !maxBtn->isVisible() && !clsBtn->isVisible(), "Unchecking menuBarWindowControlsCheck must hide all three menu-bar window buttons while preserving native decorations");
    }
    // Performance regression: 5+ MB (~100,000-row) CSV must open via virtualized CsvTablePreviewWidget in < 1000 ms.
    const QString bigCsv = tmpDir.filePath(QStringLiteral("telemetry_5mb.csv"));
    { QFile cf(bigCsv); QVERIFY(cf.open(QIODevice::WriteOnly)); QByteArray chunk; chunk.reserve(6 * 1024 * 1024); chunk.append("rank,step,pressure,velocity,tag\n"); for (int r = 0; r < 100000; ++r) { chunk.append(QByteArray::number(r)); chunk.append(",42,101325.125000,340.500000,\"halo,cell_partition_"); chunk.append(QByteArray::number(r % 1000)); chunk.append("\"\n"); } QVERIFY(cf.write(chunk) > 5 * 1024 * 1024); }
    gridlock::ui::EditorTabManager csvTabs; csvTabs.resize(900, 600); csvTabs.show(); QElapsedTimer csvTimer; csvTimer.start();
    QVERIFY(csvTabs.openFile(bigCsv) == nullptr); QApplication::processEvents(); const qint64 csvMs = csvTimer.elapsed(); QVERIFY2(csvMs < 1000, qPrintable(QStringLiteral("Opening 5 MB CSV took %1 ms").arg(csvMs)));
    auto* csvPreview = qobject_cast<gridlock::ui::CsvTablePreviewWidget*>(csvTabs.currentWidget()); QVERIFY(csvPreview && csvPreview->rowCount() == 100000 && csvPreview->columnCount() == 5);
    auto* csvModel = csvPreview->model(); QVERIFY(csvModel->headerData(0, Qt::Horizontal).toString() == QStringLiteral("rank") && csvModel->headerData(4, Qt::Horizontal).toString() == QStringLiteral("tag") && csvModel->data(csvModel->index(0, 0)).toString() == QStringLiteral("0") && csvModel->data(csvModel->index(0, 4)).toString() == QStringLiteral("halo,cell_partition_0") && csvModel->data(csvModel->index(99999, 0)).toString() == QStringLiteral("99999"));
    csvPreview->rawTextButton()->click(); QApplication::processEvents(); auto* rawView = qobject_cast<gridlock::ui::SourceCodeView*>(csvTabs.currentWidget()); QVERIFY(rawView && rawView->isLargeFileMode() && rawView->lineWrapMode() == gridlock::ui::SourceCodeView::NoWrap && rawView->toPlainText().contains(QStringLiteral("Truncated at")));
    const QString bigLog = tmpDir.filePath(QStringLiteral("solver_600kb.log")); { QFile lf(bigLog); QVERIFY(lf.open(QIODevice::WriteOnly)); lf.write(QByteArray(600 * 1024, 'A')); }
    auto* logView = csvTabs.openFile(bigLog); QVERIFY(logView && logView->isLargeFileMode() && logView->lineWrapMode() == gridlock::ui::SourceCodeView::NoWrap); csvTabs.close();
}
void TestMainWindowUI::testFortranFrameDetectionAndColumnMajorPlotter() {
    using gridlock::SourceLanguage;
    using gridlock::ui::ArrayPlotDialog;
    using gridlock::ui::TensorSliceTableModel;
    gridlock::GdbRankCoordinator coord; coord.initializeMockSession(1);
    QStringList sentCmds;
    connect(&coord, &gridlock::GdbRankCoordinator::commandSentToGdb, this, [&](int, const QString& cmd) { sentCmds.append(cmd.trimmed()); });
    ArrayPlotDialog dlg(&coord); dlg.resize(980, 600); dlg.show(); QApplication::processEvents();
    auto* offsetSpin = dlg.findChild<QSpinBox*>(QStringLiteral("arrayPlotOffsetSpin"));
    auto* badge = dlg.findChild<QLabel*>(QStringLiteral("arrayPlotLanguageBadge"));
    QVERIFY(offsetSpin != nullptr && badge != nullptr && offsetSpin->minimum() == 0);
    QVERIFY(dlg.memoryOrder() == TensorSliceTableModel::MemoryOrder::CRowMajor && badge->text() == QStringLiteral("C/C++ (0-based, row-major)"));
    coord.processGdbOutput(0, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401200\",func=\"jacobi_step\",fullname=\"/tmp/solver.f90\",line=\"42\",args=[]}\n"));
    QVERIFY(sentCmds.contains(QStringLiteral("215-gdb-show language")));
    coord.processGdbOutput(0, QStringLiteral("215^done,value=\"fortran\"\n")); QApplication::processEvents();
    QVERIFY(coord.activeLanguageForRank(0) == SourceLanguage::Fortran && dlg.sourceLanguage() == SourceLanguage::Fortran && dlg.memoryOrder() == TensorSliceTableModel::MemoryOrder::FortranColMajor);
    QVERIFY(offsetSpin->minimum() == 1 && offsetSpin->value() == 1 && badge->text() == QStringLiteral("Fortran (1-based, column-major)"));
    auto* tm = dlg.tensorTableModel(); QVERIFY(tm != nullptr && tm->indexBase() == 1);
    dlg.setElementTypeFromString(QStringLiteral("real(kind=8) (2,3)"));
    QVERIFY(dlg.elementType() == ArrayPlotDialog::ElementType::Float64 && dlg.rows() == 2 && dlg.cols() == 3);
    dlg.setSamples({10.0, 20.0, 30.0, 40.0, 50.0, 60.0}, 2, 3);
    QVERIFY(tm->headerData(0, Qt::Horizontal).toString() == QStringLiteral("(1)") && tm->headerData(1, Qt::Vertical).toString() == QStringLiteral("(2)"));
    QVERIFY(tm->cellValue(0, 0) == 10.0 && tm->cellValue(1, 0) == 20.0 && tm->cellValue(0, 1) == 30.0 && tm->cellValue(1, 2) == 60.0);
    sentCmds.clear(); dlg.setDimensions(1, 4); dlg.setExpression(QStringLiteral("vec(2:5)"));
    QVERIFY(dlg.baseExpression() == QStringLiteral("vec") && dlg.sliceOffset() == 1 && offsetSpin->value() == 2 && dlg.cols() == 4);
    dlg.refreshPlot(); QVERIFY(sentCmds.contains(QStringLiteral("-data-read-memory-bytes \"&(vec)\" 40")));
    coord.processGdbOutput(0, QStringLiteral("*running,thread-id=\"all\"\n"));
    QCOMPARE(coord.activeLanguageForRank(0), SourceLanguage::Unknown);
    coord.processGdbOutput(0, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x402000\",func=\"main\",fullname=\"/tmp/main.cpp\",line=\"18\",args=[]}\n"));
    coord.processGdbOutput(0, QStringLiteral("215^done,value=\"c++\"\n")); QApplication::processEvents();
    QVERIFY(dlg.sourceLanguage() == SourceLanguage::Cpp && dlg.memoryOrder() == TensorSliceTableModel::MemoryOrder::CRowMajor && offsetSpin->minimum() == 0 && tm->indexBase() == 0 && badge->text() == QStringLiteral("C/C++ (0-based, row-major)"));
    dlg.close();
}

void TestMainWindowUI::testSessionTransitionDifferentialGridAndVariablesReset() {
    gridlock::ui::DifferentialGrid grid; grid.addVariableColumn(QStringLiteral("iter"));
    for (int r = 0; r < 8; ++r) grid.updateVariableDisplay(r, QStringLiteral("iter"), QStringLiteral("10"));
    QCOMPARE(grid.rowCount(), 9); grid.resetWatchValues(2);
    QVERIFY(grid.rowCount() == 3 && grid.getWatchExpressions().size() == static_cast<size_t>(1));
    grid.updateVariableDisplay(0, QStringLiteral("iter"), QStringLiteral("42"));
    grid.updateVariableDisplay(1, QStringLiteral("iter"), QStringLiteral("42"));
    QVERIFY(!grid.item(1, 1)->toolTip().contains(QStringLiteral("DIVERGENT")));
    grid.resetWatchValues(0); QVERIFY(grid.rowCount() == 1 && grid.getWatchExpressions().size() == static_cast<size_t>(1));

    auto& mw = gridlock::tests::acquireSharedMainWindow();
    gridlock::GdbRankCoordinator coord; coord.initializeMockSession(2);
    QStringList sent;
    connect(&coord, &gridlock::GdbRankCoordinator::commandSentToGdb, this, [&](int r, const QString& c) { if (r == 0) sent.append(c.trimmed()); });
    mw.setCoordinator(&coord);
    mw.differentialGrid()->addVariableColumn(QStringLiteral("norm"));
    mw.differentialGrid()->updateVariableDisplay(0, QStringLiteral("norm"), QStringLiteral("1.0"));
    auto* varsDock = mw.findChild<gridlock::VariablesDockWidget*>(); QVERIFY(varsDock != nullptr);
    sent.clear();
    coord.processGdbOutput(0, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401000\",func=\"main\",fullname=\"/tmp/main.cpp\",line=\"10\",args=[]}\n"));
    QVERIFY(sent.contains(QStringLiteral("-stack-list-variables --all-values")));
    sent.clear(); emit coord.rankStateChanged(0, coord.getRankState(0));
    QVERIFY(!sent.contains(QStringLiteral("-stack-list-variables --all-values")));
    varsDock->clear(); emit coord.rankStateChanged(0, coord.getRankState(0));
    QVERIFY(sent.contains(QStringLiteral("-stack-list-variables --all-values")));
    mw.setCoordinator(nullptr);
}
