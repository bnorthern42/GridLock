/**
 * @file test_ui_capture.cpp
 * @brief Documentation screenshot capture harness (`GRIDLOCK_CAPTURE_SCREENSHOTS`) and theme/preferences visual tests.
 *
 * Implements tutorial and v0.8.7 tool documentation screenshot generators alongside
 * PreferencesDialog contrast / SLURM auto-detection and full-workstation theme propagation checks.
 */

#include "test_ui.hpp"
#include "../../src/core/hpc/gdb/MpiLauncherCommandBuilder.hpp"
#include "../../src/ui/dialogs/project/ProjectWizard.hpp"
#include "../../src/core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../src/core/hpc/system/LocalSlurmBackend.hpp"
#include "../../src/core/managers/ConfigManager.hpp"

#include <QApplication>
#include <QProcessEnvironment>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTextCursor>
#include <QToolBar>
#include <QToolButton>
#include <QTreeView>
#include <QtTest/QtTest>

#include <cmath>
#include <cstring>
#include <limits>
#include <unistd.h>

#include "../../src/core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "../../src/core/managers/ShortcutManager.hpp"
#include "../../src/core/managers/ThemeManager.hpp"
#include "../../src/core/models/VariableTreeModel.hpp"
#include "../../src/ui/EditorTabManager.hpp"
#include "../../src/ui/docks/TerminalDockWidget.hpp"
#include "../../src/ui/mainwindow/MainWindow.hpp"
#include "../../src/ui/dialogs/plotter/ArrayPlotDialog.hpp"
#include "../../src/ui/dialogs/debugger/CheckpointDialog.hpp"
#include "../../src/ui/dialogs/search/CommandPaletteDialog.hpp"
#include "../../src/ui/dialogs/preferences/PreferencesDialog.hpp"
#include "../../src/ui/dialogs/calculator/ProgrammerCalculatorDialog.hpp"
#include "../../src/ui/dialogs/debugger/SignalCatchpointDialog.hpp"
#include "../../src/ui/views/disassembly/DisassemblyView.hpp"
#include "../../src/ui/views/memory/MemView.hpp"
#include "../../src/ui/views/memory/RegisterView.hpp"
#include "../../src/ui/views/mpi/ServerRackView.hpp"
#include "../../src/ui/views/editor/SourceCodeView.hpp"
#include "../../src/ui/widgets/mpi/DifferentialGrid.hpp"
#include "../../src/ui/widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../../src/ui/widgets/explorer/ProjectExplorerWidget.hpp"

namespace gridlock::tests {

namespace {
template <typename T> auto getActiveCanvasBg(T* w, int) -> decltype(w->activeCanvasBackgroundColor()) { return w->activeCanvasBackgroundColor(); }
template <typename T> QColor getActiveCanvasBg(T*, ...) { return QColor(QStringLiteral("#16181d")); }
template <typename T> auto callPropagateTheme(T* mw, int) -> decltype(mw->propagateThemeToAllWidgets(), void()) { mw->propagateThemeToAllWidgets(); }
template <typename T> void callPropagateTheme(T*, ...) {}
template <typename T> auto callAreAllChromeAligned(const T* mw, int) -> decltype(mw->areAllChromeToolbarsAndDockHeadersThemeAligned()) { return mw->areAllChromeToolbarsAndDockHeadersThemeAligned(); }
template <typename T> bool callAreAllChromeAligned(const T*, ...) { return false; }
}  // namespace

bool captureTutorialDocumentationScreenshots(gridlock::ui::MainWindow& mw, const QString& outDirPath) {
    QDir dir(outDirPath);
    if (!dir.exists() && !dir.mkpath(QStringLiteral("."))) return false;
    const QString repoRoot = QFileInfo::exists(QStringLiteral("tutorial/inspection_demo.cpp"))
                                 ? QDir::currentPath()
                                 : QFileInfo(QStringLiteral("..")).absoluteFilePath();
    const QString tutDir = repoRoot + QStringLiteral("/tutorial");
    mw.switchWorkspaceDirectory(repoRoot);
    mw.resize(1600, 960);
    mw.setWorkspacePerspective(QStringLiteral("Code"));
    if (auto* projExp = mw.findChild<gridlock::ui::ProjectExplorerWidget*>()) {
        if (auto* tree = projExp->findChild<QTreeView*>()) {
            if (auto* fsModel = qobject_cast<QFileSystemModel*>(tree->model())) {
                tree->setRootIndex(fsModel->setRootPath(tutDir));
            }
        }
    }
    auto* targetCombo = mw.findChild<QComboBox*>(QStringLiteral("toolbarTargetSelector"));
    auto* rankSpin = mw.findChild<QSpinBox*>(QStringLiteral("toolbarRankSpin"));
    auto* tabMgr = mw.findChild<gridlock::ui::EditorTabManager*>();
    auto* rack = mw.serverRackView();
    auto* varsDock = mw.findChild<QDockWidget*>(QStringLiteral("VariablesDock"));
    auto* regsDock = mw.findChild<QDockWidget*>(QStringLiteral("RegisterViewDock"));
    auto* watchDock = mw.findChild<QDockWidget*>(QStringLiteral("WatchExpressionsDock"));
    auto* varModel = mw.findChild<gridlock::VariableTreeModel*>();
    auto* varsTree = varsDock ? varsDock->findChild<QTreeView*>() : nullptr;
    auto* regView = mw.findChild<gridlock::ui::RegisterView*>();
    auto* diffGrid = mw.findChild<gridlock::ui::DifferentialGrid*>();
    auto* mpiDiag = mw.findChild<gridlock::ui::MpiDiagnosticsWidget*>();
    auto* bottomTabs = mw.findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"));
    auto* memView = mw.findChild<gridlock::ui::MemView*>();
    auto* statusLbl = mw.findChild<QLabel*>(QStringLiteral("cutterStatusTelemetry"));
    if (!targetCombo || !rankSpin || !tabMgr || !rack || !varModel || !regView || !diffGrid || !mpiDiag) return false;

    targetCombo->blockSignals(true);
    targetCombo->clear();
    for (const QString& t : {QStringLiteral("inspection_demo"), QStringLiteral("deadlock_ring"),
                             QStringLiteral("collective_mismatch"), QStringLiteral("ghost_cell_drift"),
                             QStringLiteral("heap_imbalance"), QStringLiteral("tag_mismatch_stall"),
                             QStringLiteral("simd_struct_watch")}) {
        targetCombo->addItem(t + QStringLiteral(" (MPI)"), tutDir + QLatin1Char('/') + t + QStringLiteral(".cpp"));
    }
    targetCombo->blockSignals(false);

    auto setupScene = [&](const QString& baseName, int bpLine, const QString& bpCond,
                          int execLine, int topLine, int focusedRank, const QMap<QString, QString>& ghosts) -> uint64_t {
        mw.selectTargetByName(baseName);
        rankSpin->blockSignals(true); rankSpin->setValue(4); rankSpin->blockSignals(false);
        for (QToolBar* tb : mw.findChildren<QToolBar*>()) {
            for (QAction* act : tb->actions()) act->setEnabled(true);
        }
        const QString srcPath = tutDir + QLatin1Char('/') + baseName + QStringLiteral(".cpp");
        tabMgr->clearAllTabs();
        auto* sv = tabMgr->openFile(srcPath);
        QApplication::processEvents();
        uint64_t pc = mw.sourceLineToAddress(execLine);
        if (pc == 0ULL) pc = 0x0040113dULL;
        QList<gridlock::RankState> states;
        for (int r = 0; r < 4; ++r) {
            gridlock::RankState rs; rs.rankId = r; rs.currentState = QStringLiteral("stopped");
            rs.registers.insert(16, QStringLiteral("0x%1").arg(pc, 8, 16, QLatin1Char('0')));
            states.append(rs);
        }
        rack->blockSignals(true); rack->resetRanks(4); rack->updateRanks(states); rack->selectRank(focusedRank); rack->blockSignals(false);
        mw.seekToAddressOrExpression(QStringLiteral("0x%1").arg(pc, 8, 16, QLatin1Char('0')));
        if (sv) {
            sv->setBreakpoints(QSet<int>());
            if (bpLine > 0) {
                if (!bpCond.isEmpty()) sv->setConditionalBreakpoint(bpLine, bpCond);
                else sv->toggleBreakpoint(bpLine);
            }
            if (execLine > 0) sv->highlightExecutionLine(execLine);
            sv->setInlineVariableValues(ghosts);
            QTextCursor cur(sv->document()->findBlockByNumber(qMax(0, execLine - 1)));
            sv->setTextCursor(cur);
            QApplication::processEvents();
            if (sv->verticalScrollBar()) sv->verticalScrollBar()->setValue(qMax(0, topLine - 1));
        }
        return pc;
    };
    auto mkVar = [](const QString& n, const QString& v, const QString& t, int ref = 0) {
        return QJsonObject{{QStringLiteral("name"), n}, {QStringLiteral("value"), v},
                           {QStringLiteral("type"), t}, {QStringLiteral("variablesReference"), ref}};
    };

    // 1. tutorial_launch_toolbar.png
    if (varsDock) varsDock->raise();
    const uint64_t pc1 = setupScene(QStringLiteral("inspection_demo"), 19, QStringLiteral("rank == 2"), 23, 1, 0,
                                    {{QStringLiteral("rank"), QStringLiteral("0")}, {QStringLiteral("size"), QStringLiteral("4")}, {QStringLiteral("i"), QStringLiteral("3")}});
    varModel->clear();
    varModel->onLocalsUpdated(0, 0, QJsonArray{
        mkVar(QStringLiteral("rank"), QStringLiteral("0"), QStringLiteral("int")),
        mkVar(QStringLiteral("size"), QStringLiteral("4"), QStringLiteral("int")),
        mkVar(QStringLiteral("data"), QStringLiteral("{...} @ 0x7fffffffe120"), QStringLiteral("DeeplyNested[3]"), 101)});
    varModel->onLocalsUpdated(0, 101, QJsonArray{
        mkVar(QStringLiteral("[0]"), QStringLiteral("{id = 0, coords = {0.0, 0.0, 0.0}}"), QStringLiteral("DeeplyNested")),
        mkVar(QStringLiteral("[1]"), QStringLiteral("{id = 1, coords = {1.1, 2.2, 3.3}}"), QStringLiteral("DeeplyNested"), 102),
        mkVar(QStringLiteral("[2]"), QStringLiteral("{id = 2, coords = {2.2, 4.4, 6.6}}"), QStringLiteral("DeeplyNested"))});
    varModel->onLocalsUpdated(0, 102, QJsonArray{
        mkVar(QStringLiteral("id"), QStringLiteral("1"), QStringLiteral("int")),
        mkVar(QStringLiteral("values"), QStringLiteral("{0.0, 1.0, 2.0, 3.0, 4.0}"), QStringLiteral("double[5]")),
        mkVar(QStringLiteral("coords.x"), QStringLiteral("1.1f"), QStringLiteral("float")),
        mkVar(QStringLiteral("coords.y"), QStringLiteral("2.2f"), QStringLiteral("float")),
        mkVar(QStringLiteral("coords.z"), QStringLiteral("3.3f"), QStringLiteral("float"))});
    if (varsTree) varsTree->expandAll();
    mw.selectBottomToolGroup(QStringLiteral("Debug"));
    if (bottomTabs && memView) bottomTabs->setCurrentWidget(memView);
    if (statusLbl) statusLbl->setText(QStringLiteral("ARCH: x86_64 | MPI RANK: 0 | PC/SEEK: 0x%1 | STATUS: PAUSED (BRK) | STACK: 64 KB | HEAP: 128 KB | HOST RAM: 8.0 / 32.0 GB | CPU: 4.2%").arg(pc1, 8, 16, QLatin1Char('0')));
    QApplication::processEvents();
    {
        QPixmap launchPix = mw.grab();
        if (auto* mainTb = mw.findChild<QToolBar*>(QStringLiteral("MainToolbar"))) {
            QPainter p(&launchPix); p.setRenderHint(QPainter::Antialiasing, true);
            p.setPen(QPen(QColor(QStringLiteral("#38bdf8")), 2));
            p.drawRoundedRect(QRect(mainTb->mapTo(&mw, QPoint(4, 1)), QSize(qMin(mainTb->width() - 8, 1140), mainTb->height() - 2)), 5, 5);
            p.end();
        }
        if (!launchPix.save(dir.filePath(QStringLiteral("tutorial_launch_toolbar.png")), "PNG", 88)) return false;
    }

    // 2. tutorial_deadlock_analyzer.png
    if (varsDock) varsDock->raise();
    const uint64_t pc2 = setupScene(QStringLiteral("deadlock_ring"), 34, QString(), 34, 15, 0,
                                    {{QStringLiteral("rank"), QStringLiteral("0")}, {QStringLiteral("size"), QStringLiteral("4")},
                                     {QStringLiteral("next_rank"), QStringLiteral("1")}, {QStringLiteral("prev_rank"), QStringLiteral("3")}, {QStringLiteral("tag"), QStringLiteral("100")}});
    varModel->clear();
    varModel->onLocalsUpdated(0, 0, QJsonArray{
        mkVar(QStringLiteral("rank"), QStringLiteral("0"), QStringLiteral("int")),
        mkVar(QStringLiteral("size"), QStringLiteral("4"), QStringLiteral("int")),
        mkVar(QStringLiteral("next_rank"), QStringLiteral("1"), QStringLiteral("const int")),
        mkVar(QStringLiteral("prev_rank"), QStringLiteral("3"), QStringLiteral("const int")),
        mkVar(QStringLiteral("tag"), QStringLiteral("100"), QStringLiteral("const int")),
        mkVar(QStringLiteral("send_buf"), QStringLiteral("size=16384 (64 KB) @ 0x618040"), QStringLiteral("std::vector<int>")),
        mkVar(QStringLiteral("recv_buf"), QStringLiteral("size=16384 (64 KB) @ 0x628080"), QStringLiteral("std::vector<int>"))});
    mw.selectBottomToolGroup(QStringLiteral("MPI"));
    if (bottomTabs) bottomTabs->setCurrentWidget(mpiDiag);
    mpiDiag->beginLiveSession(4);
    for (int r = 0; r < 4; ++r) {
        mpiDiag->updateLiveRankRow(r, 42010 + r, QStringLiteral("WAITING (BLOCKED)"), QStringLiteral("MPI_Send"),
                                   QStringLiteral("-> Rank %1 (tag=100, 64 KB)").arg((r + 1) % 4),
                                   QStringLiteral("tutorial/deadlock_ring.cpp:34"), 4);
    }
    mpiDiag->onDeadlockDetected(gridlock::core::DeadlockInfo{
        0, QStringLiteral("MPI_Send"), QStringLiteral("tutorial/deadlock_ring.cpp"), 34,
        QStringLiteral("Wait-For Cycle: Rank 0 -> Rank 1 -> Rank 2 -> Rank 3 -> Rank 0 (MPI_Send, tag=100)"), false});
    mw.detectAndHighlightDeadlock({{0, 1}, {1, 2}, {2, 3}, {3, 0}});
    if (statusLbl) statusLbl->setText(QStringLiteral("ARCH: x86_64 | MPI RANK: 0 | PC/SEEK: 0x%1 | STATUS: CYCLE DETECTED | STACK: 64 KB | HEAP: 256 KB | HOST RAM: 8.0 / 32.0 GB | CPU: 1.1%").arg(pc2, 8, 16, QLatin1Char('0')));
    QApplication::processEvents();
    if (!mw.grab().save(dir.filePath(QStringLiteral("tutorial_deadlock_analyzer.png")), "PNG", 88)) return false;

    // 3. tutorial_differential_grid.png
    const uint64_t pc3 = setupScene(QStringLiteral("ghost_cell_drift"), 69, QStringLiteral("step == 3"), 69, 43, 2,
                                    {{QStringLiteral("step"), QStringLiteral("3")}, {QStringLiteral("rank"), QStringLiteral("2")},
                                     {QStringLiteral("faulty_rank"), QStringLiteral("2")}, {QStringLiteral("send_right"), QStringLiteral("nan")},
                                     {QStringLiteral("left_ghost"), QStringLiteral("110.0")}});
    if (watchDock) { watchDock->show(); watchDock->raise(); }
    diffGrid->clearWatches();
    diffGrid->setRowHidden(0, true);
    diffGrid->setColumnHidden(0, true);
    const QStringList sendRightVals{QStringLiteral("100.0"), QStringLiteral("110.0"), QStringLiteral("nan"), QStringLiteral("130.0")};
    const QStringList leftGhostVals{QStringLiteral("130.0"), QStringLiteral("100.0"), QStringLiteral("110.0"), QStringLiteral("nan")};
    const QStringList centerVals{QStringLiteral("100.0"), QStringLiteral("110.0"), QStringLiteral("120.0"), QStringLiteral("nan")};
    for (int r = 0; r < 4; ++r) {
        diffGrid->updateVariableDisplay(r, QStringLiteral("step"), QStringLiteral("3"));
        diffGrid->updateVariableDisplay(r, QStringLiteral("send_right"), sendRightVals[r]);
        diffGrid->updateVariableDisplay(r, QStringLiteral("left_ghost"), leftGhostVals[r]);
        diffGrid->updateVariableDisplay(r, QStringLiteral("stencil_center"), centerVals[r]);
    }
    for (int row = 1; row < diffGrid->rowCount(); ++row) {
        for (int col = 1; col < diffGrid->columnCount(); ++col) {
            if (QTableWidgetItem* it = diffGrid->item(row, col); it && it->text() == QStringLiteral("nan")) {
                auto* pill = new QLabel(QStringLiteral(" nan"), diffGrid);
                pill->setStyleSheet(QStringLiteral("background-color: #4c1d24; color: #ff8a8a; font-weight: bold; border-left: 3px solid #ef4444; padding-left: 4px;"));
                diffGrid->setCellWidget(row, col, pill);
            }
        }
    }
    mw.selectBottomToolGroup(QStringLiteral("Debug"));
    if (bottomTabs && memView) bottomTabs->setCurrentWidget(memView);
    if (statusLbl) statusLbl->setText(QStringLiteral("ARCH: x86_64 | MPI RANK: 2 | PC/SEEK: 0x%1 | STATUS: PAUSED (step == 3) | STACK: 64 KB | HEAP: 192 KB | HOST RAM: 8.0 / 32.0 GB | CPU: 3.6%").arg(pc3, 8, 16, QLatin1Char('0')));
    QApplication::processEvents();
    if (!mw.grab().save(dir.filePath(QStringLiteral("tutorial_differential_grid.png")), "PNG", 88)) return false;

    // 4. tutorial_register_simd.png
    const uint64_t pc4 = setupScene(QStringLiteral("simd_struct_watch"), 62, QString(), 62, 36, 0,
                                    {{QStringLiteral("rank"), QStringLiteral("0")}, {QStringLiteral("world_size"), QStringLiteral("4")},
                                     {QStringLiteral("local_trace"), QStringLiteral("46.0")}, {QStringLiteral("global_trace"), QStringLiteral("0.0")}});
    if (regsDock) { regsDock->show(); regsDock->raise(); }
    auto mkReg = [](const QString& n, const QString& v) { return QJsonObject{{QStringLiteral("name"), n}, {QStringLiteral("value"), v}}; };
    regView->clearRegisters();
    regView->updateRegisters(QJsonArray{
        mkReg(QStringLiteral("rip"), QStringLiteral("0x%1").arg(pc4 - 4, 16, 16, QLatin1Char('0'))),
        mkReg(QStringLiteral("rsp"), QStringLiteral("0x00007fffffffe060")),
        mkReg(QStringLiteral("rbp"), QStringLiteral("0x00007fffffffe110")),
        mkReg(QStringLiteral("rdi"), QStringLiteral("0x00007fffffffe080 (&packet)")),
        mkReg(QStringLiteral("eflags"), QStringLiteral("0x00000202 [ IF ]")),
        mkReg(QStringLiteral("xmm0"), QStringLiteral("{f32 = {0.0, 0.0, 0.0, 0.0}}")),
        mkReg(QStringLiteral("xmm1"), QStringLiteral("{f32 = {4.0, 11.0, 6.0, 7.0}}")),
        mkReg(QStringLiteral("xmm2"), QStringLiteral("{f32 = {8.0, 9.0, 12.0, 11.0}}")),
        mkReg(QStringLiteral("xmm3"), QStringLiteral("{f32 = {12.0, 13.0, 14.0, 13.0}}")),
        mkReg(QStringLiteral("ymm0"), QStringLiteral("0x0000000000000000_0000000000000000")),
        mkReg(QStringLiteral("ymm1"), QStringLiteral("0x40e0000040c00000_4130000040800000"))});
    regView->updateRegisters(QJsonArray{
        mkReg(QStringLiteral("rip"), QStringLiteral("0x%1").arg(pc4, 16, 16, QLatin1Char('0'))),
        mkReg(QStringLiteral("rsp"), QStringLiteral("0x00007fffffffe060")),
        mkReg(QStringLiteral("rbp"), QStringLiteral("0x00007fffffffe110")),
        mkReg(QStringLiteral("rdi"), QStringLiteral("0x00007fffffffe080 (&packet)")),
        mkReg(QStringLiteral("eflags"), QStringLiteral("0x00000206 [ PF IF ]")),
        mkReg(QStringLiteral("xmm0"), QStringLiteral("{f32 = {10.0, 1.0, 2.0, 3.0}}")),
        mkReg(QStringLiteral("xmm1"), QStringLiteral("{f32 = {4.0, 11.0, 6.0, 7.0}}")),
        mkReg(QStringLiteral("xmm2"), QStringLiteral("{f32 = {8.0, 9.0, 12.0, 11.0}}")),
        mkReg(QStringLiteral("xmm3"), QStringLiteral("{f32 = {12.0, 13.0, 14.0, 13.0}}")),
        mkReg(QStringLiteral("ymm0"), QStringLiteral("0x4040000040000000_3f80000041200000")),
        mkReg(QStringLiteral("ymm1"), QStringLiteral("0x40e0000040c00000_4130000040800000"))});
    if (memView) {
        QByteArray pktBytes(112, '\0');
        const uint8_t hdr[16] = {0xCA, 0xFE, 0x00, 0x04, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xCD, 0xAB};
        std::memcpy(pktBytes.data(), hdr, 16);
        const float mat[16] = {10.f, 1.f, 2.f, 3.f, 4.f, 11.f, 6.f, 7.f, 8.f, 9.f, 12.f, 11.f, 12.f, 13.f, 14.f, 13.f};
        std::memcpy(pktBytes.data() + 16, mat, sizeof(mat));
        const double norms[4] = {114.0, 222.0, 410.0, 674.0};
        std::memcpy(pktBytes.data() + 80, norms, sizeof(norms));
        memView->setMemoryData(QStringLiteral("0x7fffffffe080"), pktBytes);
    }
    if (statusLbl) statusLbl->setText(QStringLiteral("ARCH: x86_64 | MPI RANK: 0 | PC/SEEK: 0x%1 | STATUS: PAUSED | STACK: 64 KB | HEAP: 128 KB | HOST RAM: 8.0 / 32.0 GB | CPU: 2.9%").arg(pc4, 8, 16, QLatin1Char('0')));
    QApplication::processEvents();
    const bool ok = mw.grab().save(dir.filePath(QStringLiteral("tutorial_register_simd.png")), "PNG", 88);
    if (varsDock) varsDock->raise();
    return ok;
}

/** @brief Captures 5 sanitized v0.8.7 tool screenshots into @p outputDir when GRIDLOCK_CAPTURE_SCREENSHOTS=1. */
bool captureV087ToolScreenshots(gridlock::ui::MainWindow& mw, const QString& outputDir) {
    QDir dir(outputDir); if (!dir.exists() && !dir.mkpath(QStringLiteral("."))) return false;
    gridlock::core::ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
    mw.resize(1600, 960); mw.setWorkspacePerspective(QStringLiteral("Code")); mw.show(); QApplication::processEvents();
    {
        using gridlock::ui::CommandPaletteDialog; using gridlock::ui::PaletteItem;
        CommandPaletteDialog pal(&mw);
        pal.setItems({
            {PaletteItem::Category::Action, QStringLiteral("Debug: Run to Cursor"), QStringLiteral("Menu -> Debug"), QStringLiteral("Ctrl+F10"), {}},
            {PaletteItem::Category::Action, QStringLiteral("Debug: Step Over Instruction (nexti)"), QStringLiteral("Menu -> Debug"), QStringLiteral("Ctrl+Shift+F10"), {}},
            {PaletteItem::Category::Action, QStringLiteral("Debug: Process Checkpoints..."), QStringLiteral("Menu -> Debug"), QStringLiteral("Ctrl+Alt+K"), {}},
            {PaletteItem::Category::Action, QStringLiteral("Debug: Signals & Catchpoints..."), QStringLiteral("Menu -> Debug"), QStringLiteral("Ctrl+Alt+S"), {}},
            {PaletteItem::Category::Action, QStringLiteral("Debug: Break on Function Regex (rbreak)..."), QStringLiteral("Menu -> Debug"), QStringLiteral("rbreak"), {}},
            {PaletteItem::Category::Action, QStringLiteral("Tools: Programmer's Calculator"), QStringLiteral("Menu -> Tools"), QStringLiteral("Ctrl+Alt+C"), {}},
            {PaletteItem::Category::Action, QStringLiteral("Tools: Array & Field Plotter..."), QStringLiteral("Menu -> Tools"), QStringLiteral("Ctrl+Alt+G"), {}},
            {PaletteItem::Category::File, QStringLiteral("tutorial/catchpoint_exceptions.cpp"), QStringLiteral("tutorial"), QStringLiteral("C/C++"), {}},
            {PaletteItem::Category::Symbol, QStringLiteral("SolverConvergenceException"), QStringLiteral("catchpoint_exceptions.cpp:58"), QStringLiteral("Class"), {}},
            {PaletteItem::Category::Rank, QStringLiteral("Rank 2"), QStringLiteral("Focus MPI Rank 2 (PAUSED)"), QStringLiteral("BRK"), {}}});
        pal.openWithPrefix(QStringLiteral(">")); pal.resize(680, 440); QApplication::processEvents();
        QPixmap base = mw.grab(); QPainter p(&base); p.fillRect(base.rect(), QColor(0, 0, 0, 95));
        const QPixmap palPix = pal.grab(); p.drawPixmap((base.width() - palPix.width()) / 2, 86, palPix); p.end();
        pal.hide(); if (!base.save(dir.filePath(QStringLiteral("v087_command_palette.png")), "PNG", 88)) return false;
    }
    {
        gridlock::ui::ProgrammerCalculatorDialog calc(&mw);
        calc.setWordWidth(32); calc.setSigned(false); calc.setValue(0x3F8CCCCDULL);
        calc.resize(740, 620); calc.show(); QApplication::processEvents();
        if (!calc.grab().save(dir.filePath(QStringLiteral("v087_programmer_calculator.png")), "PNG", 88)) return false;
        calc.close();
    }
    {
        gridlock::ui::ArrayPlotDialog plotDlg(nullptr, &mw); plotDlg.setExpression(QStringLiteral("pressure_field[0..63]"));
        QVector<double> prev(64), curr(64);
        for (int i = 0; i < 64; ++i) { const double x = static_cast<double>(i) * 0.22; prev[i] = std::exp(-x * 0.08) * std::sin(x) * 12.0; curr[i] = std::exp(-x * 0.07) * std::sin(x + 0.35) * 14.5 + ((i >= 24 && i <= 30) ? 4.8 : 0.0); }
        curr[44] = std::numeric_limits<double>::quiet_NaN();
        plotDlg.loadFromRawBytes(QByteArray(reinterpret_cast<const char*>(prev.constData()), prev.size() * sizeof(double)), gridlock::ui::ArrayPlotDialog::ElementType::Float64, 1, 64);
        plotDlg.loadFromRawBytes(QByteArray(reinterpret_cast<const char*>(curr.constData()), curr.size() * sizeof(double)), gridlock::ui::ArrayPlotDialog::ElementType::Float64, 1, 64);
        plotDlg.resize(1040, 600); plotDlg.show(); QApplication::processEvents();
        if (!plotDlg.grab().save(dir.filePath(QStringLiteral("v087_array_plotter_1d_2d.png")), "PNG", 88)) return false;
        plotDlg.close();
    }
    {
        gridlock::GdbRankCoordinator coord; coord.initializeMockSession(4);
        coord.processGdbOutput(0, QStringLiteral("=thread-group-started,id=\"i1\",pid=\"4200\"\n*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401280\",func=\"solveSubdomain\",fullname=\"tutorial/catchpoint_exceptions.cpp\",line=\"80\",args=[]}\n"));
        coord.insertCatchpoint({CatchpointSpec::Kind::CppThrow, QStringLiteral("SolverConvergenceException"), -1, true});
        coord.insertCatchpoint({CatchpointSpec::Kind::Syscall, QStringLiteral("openat, mmap"), -1, true});
        coord.insertCatchpoint({CatchpointSpec::Kind::LoadLib, QStringLiteral("libmpi"), -1, true});
        gridlock::ui::SignalCatchpointDialog sigDlg(&coord, &mw);
        sigDlg.setSignalDispositionRow(QStringLiteral("SIGUSR1"), false, true, true); sigDlg.setSignalDispositionRow(QStringLiteral("SIGFPE"), true, true, false);
        sigDlg.resize(860, 620); sigDlg.show(); QApplication::processEvents();
        const QPixmap tab0 = sigDlg.grab();
        if (auto* tabs = sigDlg.findChild<QTabWidget*>(QStringLiteral("signalCatchpointTabs"))) tabs->setCurrentIndex(1);
        QApplication::processEvents();
        const QPixmap tab1 = sigDlg.grab();
        QPixmap both(tab0.width() + 16 + tab1.width(), std::max(tab0.height(), tab1.height())); both.fill(QColor(QStringLiteral("#0d1117")));
        { QPainter bp(&both); bp.drawPixmap(0, 0, tab0); bp.drawPixmap(tab0.width() + 16, 0, tab1); }
        if (!both.save(dir.filePath(QStringLiteral("v087_signals_and_catchpoints.png")), "PNG", 88)) return false;
        sigDlg.close();
        QTemporaryDir fakeProc; if (!fakeProc.isValid()) return false;
        const QString pDir = fakeProc.filePath(QStringLiteral("4200")), fdDir = pDir + QStringLiteral("/fd");
        if (!QDir().mkpath(fdDir)) return false;
        (void)::symlink("socket:[41022]", (fdDir + QStringLiteral("/3")).toUtf8().constData()); (void)::symlink("pipe:[41098]", (fdDir + QStringLiteral("/4")).toUtf8().constData());
        { QFile mf(pDir + QStringLiteral("/maps")); if (mf.open(QIODevice::WriteOnly)) mf.write("7ffff6000000-7ffff6400000 rw-s 00000000 00:18 2 /dev/shm/openmpi_vader_rank0\n"); }
        coord.createCheckpoint(0, QStringLiteral("before halo exchange"));
        coord.processGdbOutput(0, QStringLiteral("~\"checkpoint 1: fork returned pid 4242.\\n\"\n212^done\n"));
        coord.processGdbOutput(0, QStringLiteral("~\"  2 process 4249 at 0x4012b4, file catchpoint_exceptions.cpp, line 85\\n\"\n~\"* 1 process 4242 at 0x401280, file catchpoint_exceptions.cpp, line 80\\n\"\n~\"  0 process 4200 (main process) at 0x401190, file catchpoint_exceptions.cpp, line 121\\n\"\n213^done\n"));
        gridlock::ui::CheckpointDialog cpDlg(&coord, &mw); cpDlg.setProcRootForTesting(fakeProc.path());
        if (auto* diagBtn = cpDlg.findChild<QPushButton*>(QStringLiteral("checkpointDiagnosticsToggleBtn"))) diagBtn->setChecked(true);
        cpDlg.resize(1160, 560); cpDlg.show(); QApplication::processEvents();
        if (!cpDlg.grab().save(dir.filePath(QStringLiteral("v087_cow_checkpoints.png")), "PNG", 88)) return false;
        cpDlg.close();
    }
    return true;
}

}  // namespace gridlock::tests

/** @brief Verifies Preferences sidebar contrast under solarized_light, 12 themes, >=15 terminal fonts, and SLURM auto-detect. */
void TestMainWindowUI::testPreferencesSidebarContrastTerminalFontsAndSlurmAutoDetect() {
    auto& tm = gridlock::core::ThemeManager::instance();
    tm.initialize(); tm.applyTheme(QStringLiteral("solarized_light"));
    gridlock::ui::MainWindow mainWindow; mainWindow.resize(1280, 800); mainWindow.loadPreviewFixture();
    mainWindow.show(); QVERIFY(QTest::qWaitForWindowExposed(&mainWindow)); QApplication::processEvents();

    gridlock::ui::PreferencesDialog dialog(&mainWindow); dialog.resize(860, 620); dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog)); QApplication::processEvents();
    const QImage dlgImg = dialog.grab().toImage(); QVERIFY(!dlgImg.isNull());
    auto* categoryList = dialog.findChild<QListWidget*>();
    QVERIFY(categoryList != nullptr && categoryList->viewport() != nullptr && categoryList->item(0) != nullptr);
    const QImage catImg = categoryList->viewport()->grab().toImage();
    const QRect itemRect = categoryList->visualItemRect(categoryList->item(0)).intersected(catImg.rect());
    int darkHighlightPixels = 0, brightTextPixels = 0;
    for (int y = itemRect.top() + 3; y <= itemRect.bottom() - 3; ++y)
        for (int x = itemRect.left() + 42; x <= itemRect.right() - 6; ++x) {
            const int l = catImg.pixelColor(x, y).lightness();
            if (l < 150) ++darkHighlightPixels; else if (l > 210) ++brightTextPixels;
        }
    QVERIFY2(darkHighlightPixels >= 100 && brightTextPixels >= 15, qPrintable(QStringLiteral("Selected sidebar row pixel check failed: darkBg=%1 brightText=%2").arg(darkHighlightPixels).arg(brightTextPixels)));
    QVERIFY(categoryList->minimumWidth() >= 185 && categoryList->palette().color(QPalette::Inactive, QPalette::HighlightedText).lightness() >= 200);
    auto hasLightPixel = [](const QImage& img, int x0, int x1, int y0, int y1, int minL) {
        for (int y = qMax(0, y0); y < qMin(img.height(), y1); ++y) for (int x = qMax(0, x0); x < qMin(img.width(), x1); ++x) if (img.pixelColor(x, y).lightness() > minL) return true;
        return false;
    };
    QVERIFY2(hasLightPixel(catImg, 10, 30, catImg.height() - 30, catImg.height() - 10, 200) && hasLightPixel(dlgImg, dlgImg.width() - 60, dlgImg.width() - 20, dlgImg.height() / 2 - 20, dlgImg.height() / 2 + 20, 210), "PreferencesDialog canvas and sidebar must render solid light surfaces");

    auto* themeCombo = dialog.findChild<QComboBox*>(QStringLiteral("themeSelectorCombo"));
    QVERIFY2(themeCombo != nullptr && themeCombo->count() == 19, qPrintable(QStringLiteral("Expected 19 themes, got %1").arg(themeCombo ? themeCombo->count() : -1)));
    for (const QString& reqTheme : {QStringLiteral("nord_dark"), QStringLiteral("one_dark"), QStringLiteral("one_dark_pro"), QStringLiteral("dracula_dark"), QStringLiteral("miasma"), QStringLiteral("bluloco_dark"), QStringLiteral("bluloco_light"), QStringLiteral("adwaita_dark"), QStringLiteral("adwaita_light"), QStringLiteral("tango_dark"), QStringLiteral("one_light")})
        QVERIFY2(themeCombo->findData(reqTheme) >= 0, qPrintable(QStringLiteral("Missing theme in combo: ") + reqTheme));

    themeCombo->setCurrentIndex(themeCombo->findData(QStringLiteral("gruvbox_dark"))); QApplication::processEvents();
    bool foundAccentDarkText = false, foundCanvasLightText = false;
    for (QLabel* lbl : dialog.findChildren<QLabel*>()) {
        const bool hasHex = lbl->text().contains(QStringLiteral("#fabd2f"), Qt::CaseInsensitive) || lbl->toolTip().contains(QStringLiteral("#fabd2f"), Qt::CaseInsensitive);
        if ((lbl->text().contains(QStringLiteral("Accent")) || lbl->toolTip().contains(QStringLiteral("Accent"))) && hasHex) {
            QVERIFY2(lbl->palette().color(QPalette::WindowText).lightness() < 60 && lbl->styleSheet().contains(QStringLiteral("#16181d"), Qt::CaseInsensitive), "Bright #fabd2f Accent swatch must use dark text");
            foundAccentDarkText = true;
        }
        const bool hasCanvas = lbl->text().contains(QStringLiteral("#1d2021"), Qt::CaseInsensitive) || lbl->toolTip().contains(QStringLiteral("#1d2021"), Qt::CaseInsensitive);
        if ((lbl->text().contains(QStringLiteral("Canvas")) || lbl->toolTip().contains(QStringLiteral("Canvas"))) && hasCanvas) {
            QVERIFY2(lbl->palette().color(QPalette::WindowText).lightness() > 200, "Dark #1d2021 Canvas swatch must use light text");
            foundCanvasLightText = true;
        }
    }
    QVERIFY2(foundAccentDarkText && foundCanvasLightText, "Palette swatches must include hex code and luminance-aware foreground contrast");

    auto* termFontCombo = dialog.findChild<QComboBox*>(QStringLiteral("terminalFontFamilyCombo"));
    QVERIFY2(termFontCombo != nullptr && termFontCombo->count() >= 15, "Terminal Font Family combo must offer >= 15 monospace font families");
    for (QPushButton* btn : dialog.findChildren<QPushButton*>()) if (btn->text().contains(QStringLiteral("Browse"), Qt::CaseInsensitive)) QVERIFY2(btn->minimumWidth() >= 88, qPrintable(QStringLiteral("Browse button minWidth %1 < 88").arg(btn->minimumWidth())));
    const QString sampleSbatch = QStringLiteral("#!/bin/bash\n#SBATCH --job-name=wpt_fem_solver\n#SBATCH --account=ttu_hpc\n#SBATCH --partition=gpu_a100\n#SBATCH --qos=high\n#SBATCH --nodes=4\n#SBATCH --ntasks-per-node=16\n#SBATCH --cpus-per-task=4\n#SBATCH --mem=128G\n#SBATCH --time=06:30:00\n#SBATCH --gres=gpu:a100:2\n#SBATCH --constraint=nvlink\n#SBATCH --output= solver_%j.out\nmodule load openmpi/5.0 gcc/13\nsrun --mpi=pmix ./solver {FILE}\n");
    QVERIFY(dialog.parseSlurmBatchScript(sampleSbatch));
    for (const auto& [k, v] : QList<QPair<QString, QString>>{{"job_name", "wpt_fem_solver"}, {"account", "ttu_hpc"}, {"partition", "gpu_a100"}, {"qos", "high"}, {"nodes", "4"}, {"ntasks_per_node", "16"}, {"cpus_per_task", "4"}, {"mem", "128G"}, {"time", "06:30:00"}, {"gres_gpu", "a100:2"}, {"constraint", "nvlink"}}) QCOMPARE(dialog.slurmFieldValue(k), v);
    QVERIFY(dialog.slurmFieldValue(QStringLiteral("modules")).contains(QStringLiteral("openmpi/5.0")));
    tm.applyTheme(QStringLiteral("gridlock_slate"));
}

/** @brief Verifies full workstation light theme propagation, non-colliding palette swatches, theme switching, and toolbar dropdown clearance. */
void TestMainWindowUI::testFullWorkstationLightThemePropagationAndLineCountHeadroom() {
    auto& tm = gridlock::core::ThemeManager::instance(); const QStringList themeIds = tm.availableThemeIds();
    QVERIFY(themeIds.size() >= 12 && !tm.paletteForTheme(QStringLiteral("one_light")).isDark && tm.paletteForTheme(QStringLiteral("nord_dark")).isDark);
    tm.applyTheme(QStringLiteral("catppuccin_latte")); QVERIFY(!tm.isDarkMode()); tm.applyTheme(QStringLiteral("solarized_light")); QVERIFY(!tm.isDarkMode());
    gridlock::ui::MainWindow mainWindow; mainWindow.resize(1440, 900); mainWindow.loadPreviewFixture();
    mainWindow.show(); QVERIFY(QTest::qWaitForWindowExposed(&mainWindow)); QApplication::processEvents();
    gridlock::tests::callPropagateTheme(&mainWindow, 0); QApplication::processEvents();
    auto* memView = mainWindow.findChild<gridlock::ui::MemView*>(); auto* diffGrid = mainWindow.findChild<gridlock::ui::DifferentialGrid*>(); auto* serverRack = mainWindow.findChild<gridlock::ui::ServerRackView*>(); auto* disasmView = mainWindow.findChild<gridlock::ui::DisassemblyView*>();
    QVERIFY(memView && diffGrid && serverRack && disasmView);
    QVERIFY2(gridlock::tests::getActiveCanvasBg(memView, 0).lightness() >= 200 && gridlock::tests::getActiveCanvasBg(diffGrid, 0).lightness() >= 200 && gridlock::tests::getActiveCanvasBg(serverRack, 0).lightness() >= 200, "Inspection views must have light canvas >= 200 in solarized_light");
    QVERIFY2(gridlock::tests::callAreAllChromeAligned(&mainWindow, 0), "All chrome toolbars and dock headers must be theme aligned without hardcoded #16181d/#1b1e24");
    auto* sigLabel = disasmView->findChild<QLabel*>(QStringLiteral("disasmSignatureLabel")); QVERIFY(sigLabel != nullptr);
    const auto match = QRegularExpression(QStringLiteral("color:\\s*(#[0-9a-fA-F]{3,8}|rgba?\\([^)]+\\))")).match(sigLabel->styleSheet());
    const QColor sigTextColor = match.hasMatch() ? QColor(match.captured(1)) : sigLabel->palette().color(QPalette::WindowText);
    QVERIFY2(sigTextColor.isValid() && sigTextColor.lightness() < 120, qPrintable(QString("Decompiler signature text color lightness %1 >= 120").arg(sigTextColor.lightness())));
    tm.applyTheme(QStringLiteral("gridlock_slate")); gridlock::tests::callPropagateTheme(&mainWindow, 0); QApplication::processEvents();
    QVERIFY2(gridlock::tests::getActiveCanvasBg(memView, 0).lightness() < 60, "MemView canvas background must be dark (< 60 lightness) in gridlock_slate");
    auto* mainTb = mainWindow.findChild<QToolBar*>(QStringLiteral("MainToolbar")); QVERIFY(mainTb != nullptr);
    int popupBtnsChecked = 0;
    for (QToolButton* btn : mainTb->findChildren<QToolButton*>()) {
        if (!btn->isVisible() || btn->popupMode() == QToolButton::DelayedPopup) continue;
        const int adv = btn->fontMetrics().horizontalAdvance(btn->text());
        QVERIFY2(btn->width() >= btn->sizeHint().width() && btn->width() >= adv + 34, qPrintable(QStringLiteral("Popup QToolButton '%1' (%2) width=%3 sizeHint=%4 textAdv=%5").arg(btn->text(), btn->objectName()).arg(btn->width()).arg(btn->sizeHint().width()).arg(adv)));
        ++popupBtnsChecked;
    }
    QVERIFY2(popupBtnsChecked >= 3, "Expected Build, Into, and Launch Options popup QToolButtons in #MainToolbar");
    if (!qEnvironmentVariableIsEmpty("GRIDLOCK_SAVE_TOOLBAR_SHOT")) QVERIFY(mainTb->grab().save(QStringLiteral("/tmp/toolbar_dropdown_verify.png")));
    gridlock::ui::PreferencesDialog prefsDialog; prefsDialog.resize(860, 620); prefsDialog.show(); QApplication::processEvents();
    QList<QLabel*> swatchBoxes;
    for (QLabel* lbl : prefsDialog.findChildren<QLabel*>()) for (const QString& r : {QStringLiteral("Canvas"), QStringLiteral("Header"), QStringLiteral("Border"), QStringLiteral("Accent"), QStringLiteral("Text")}) if (lbl->text().trimmed() == r) { swatchBoxes.append(lbl); break; }
    QVERIFY2(swatchBoxes.size() == 5 && swatchBoxes.first()->toolTip().contains('#'), "Expected 5 spaced role swatch boxes with hex tooltips");
}

void TestMainWindowUI::testProjectFilesFuzzySearch() {
    QTemporaryDir projDir;
    QVERIFY(projDir.isValid());
    auto touch = [&](const QString& relPath) -> QString {
        const QString absPath = QDir(projDir.path()).filePath(relPath);
        if (!QDir().mkpath(QFileInfo(absPath).absolutePath())) return QString();
        QFile f(absPath);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return QString();
        f.write("// fixture\n");
        f.close();
        return QFileInfo(absPath).absoluteFilePath();
    };

    const QString mwCpp = touch(QStringLiteral("src/ui/MainWindow.cpp"));
    const QString mwBuildCpp = touch(QStringLiteral("src/ui/MainWindowBuild.cpp"));
    const QString slurmCpp = touch(QStringLiteral("src/core/hpc/LocalSlurmBackend.cpp"));
    QVERIFY(!mwCpp.isEmpty() && !mwBuildCpp.isEmpty() && !slurmCpp.isEmpty());
    QVERIFY(!touch(QStringLiteral("docs/guide.md")).isEmpty());
    QVERIFY(!touch(QStringLiteral("builddir/MainWindow.cpp.o")).isEmpty());

    gridlock::ui::ProjectExplorerWidget explorer;
    explorer.resize(300, 520);
    explorer.setRootPath(projDir.path());
    explorer.show();
    QApplication::processEvents();

    auto* filterEdit = explorer.findChild<QLineEdit*>(QStringLiteral("explorerFilterEdit"));
    auto* tree = explorer.findChild<QTreeView*>();
    QVERIFY(filterEdit && tree && tree->model());

    auto collectVisibleNodes = [&](QStringList& outNames, QModelIndex* outMwIdx) {
        outNames.clear();
        std::function<void(const QModelIndex&)> walk = [&](const QModelIndex& parent) {
            const int rows = tree->model()->rowCount(parent);
            for (int r = 0; r < rows; ++r) {
                const QModelIndex idx = tree->model()->index(r, 0, parent);
                const QString name = idx.data().toString();
                outNames.append(name);
                if (outMwIdx && name == QLatin1String("MainWindow.cpp")) *outMwIdx = idx;
                walk(idx);
            }
        };
        walk(tree->rootIndex());
    };

    // 1. Substring search across unexpanded nested directories ("mainwindow").
    filterEdit->setText(QStringLiteral("mainwindow"));
    QApplication::processEvents();
    QStringList names;
    QModelIndex mwIdx;
    collectVisibleNodes(names, &mwIdx);
    QVERIFY2(names.contains(QStringLiteral("MainWindow.cpp")) && names.contains(QStringLiteral("MainWindowBuild.cpp")),
             qPrintable(names.join(QStringLiteral(", "))));
    QVERIFY2(!names.contains(QStringLiteral("docs")) && !names.contains(QStringLiteral("guide.md")) &&
             !names.contains(QStringLiteral("builddir")) && !names.contains(QStringLiteral("MainWindow.cpp.o")),
             qPrintable(names.join(QStringLiteral(", "))));
    QVERIFY(mwIdx.isValid() && mwIdx.parent().isValid() && mwIdx.parent().parent().isValid());
    QVERIFY2(tree->isExpanded(mwIdx.parent()) && tree->isExpanded(mwIdx.parent().parent()),
             "Matching ancestor folders (src -> ui) must auto-expand when filtering");

    // Double-clicking a filtered result emits fileDoubleClicked with the exact absolute path.
    QSignalSpy openSpy(&explorer, &gridlock::ui::ProjectExplorerWidget::fileDoubleClicked);
    emit tree->doubleClicked(mwIdx);
    QCOMPARE(openSpy.count(), 1);
    QCOMPARE(openSpy.takeFirst().at(0).toString(), mwCpp);

    // 2. Fuzzy subsequence queries ("mwbuild" and "slurmback").
    filterEdit->setText(QStringLiteral("mwbuild"));
    QApplication::processEvents();
    collectVisibleNodes(names, nullptr);
    QVERIFY2(names.contains(QStringLiteral("MainWindowBuild.cpp")) && !names.contains(QStringLiteral("MainWindow.cpp")) &&
             !names.contains(QStringLiteral("docs")) && !names.contains(QStringLiteral("builddir")),
             qPrintable(names.join(QStringLiteral(", "))));
    QVERIFY(QFileInfo::exists(mwBuildCpp));

    filterEdit->setText(QStringLiteral("slurmback"));
    QApplication::processEvents();
    collectVisibleNodes(names, nullptr);
    QVERIFY2(names.contains(QStringLiteral("LocalSlurmBackend.cpp")) && !names.contains(QStringLiteral("docs")),
             qPrintable(names.join(QStringLiteral(", "))));
    QVERIFY(QFileInfo::exists(slurmCpp));

    // 3. Clearing the filter restores the unexpanded root directory view.
    filterEdit->clear();
    QApplication::processEvents();
    const QModelIndex rootIdx = tree->rootIndex();
    QTRY_VERIFY_WITH_TIMEOUT(([&]() {
        QStringList rootKids;
        for (int r = 0; r < tree->model()->rowCount(rootIdx); ++r) {
            rootKids << tree->model()->index(r, 0, rootIdx).data().toString();
        }
        return rootKids.contains(QStringLiteral("src")) && rootKids.contains(QStringLiteral("docs"));
    })(), 3000);
    for (int r = 0; r < tree->model()->rowCount(rootIdx); ++r) {
        QVERIFY2(!tree->isExpanded(tree->model()->index(r, 0, rootIdx)),
                 "Clearing the filter bar must restore the collapsed root tree");
    }

    // 4. Consistent fuzzy subsequence matching on SYMBOLS tab ("mpinit" -> "MPI_Init").
    explorer.setSymbols({{QStringLiteral("MPI_Init"), 0x401050ULL, 16}, {QStringLiteral("compute_flux"), 0x401200ULL, 32}});
    explorer.setSymbolsMode(true);
    filterEdit->setText(QStringLiteral("mpinit"));
    QApplication::processEvents();
    QCOMPARE(explorer.symbolCount(), 1);
}

void TestMainWindowUI::testMpiLdLibraryPathAndSlurmDestructorCancel() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString fakeOmpiLib = tmpDir.filePath(QStringLiteral("ompi_lib"));
    const QString missingLib = tmpDir.filePath(QStringLiteral("missing_ompi"));
    QVERIFY(QDir().mkpath(fakeOmpiLib));
    const QStringList candidates = {missingLib, fakeOmpiLib};

    // 1. Preserve Spack / MPICH / Intel MPI environments and custom mpirun paths untouched.
    QProcessEnvironment spackEnv;
    spackEnv.insert(QStringLiteral("LD_LIBRARY_PATH"), QStringLiteral("/opt/spack/mpich/lib:/usr/local/lib"));
    QCOMPARE(gridlock::GdbRankCoordinator::resolveMpiLdLibraryPath(spackEnv, QStringLiteral("/usr/lib64/openmpi/bin/mpirun"), candidates),
             QStringLiteral("/opt/spack/mpich/lib:/usr/local/lib"));
    QProcessEnvironment intelEnv;
    intelEnv.insert(QStringLiteral("I_MPI_ROOT"), QStringLiteral("/opt/intel/oneapi/mpi/latest"));
    intelEnv.insert(QStringLiteral("LD_LIBRARY_PATH"), QStringLiteral("/custom/app/lib"));
    QCOMPARE(gridlock::GdbRankCoordinator::resolveMpiLdLibraryPath(intelEnv, QStringLiteral("/usr/lib64/openmpi/bin/mpirun"), candidates),
             QStringLiteral("/custom/app/lib"));
    QProcessEnvironment customBinEnv;
    customBinEnv.insert(QStringLiteral("LD_LIBRARY_PATH"), QStringLiteral("/custom/lib"));
    QCOMPARE(gridlock::GdbRankCoordinator::resolveMpiLdLibraryPath(customBinEnv, QStringLiteral("/opt/mpich/bin/mpiexec"), candidates),
             QStringLiteral("/custom/lib"));

    // 2. Append (never prepend) only existing system OpenMPI dirs when system OpenMPI is active.
    QCOMPARE(gridlock::GdbRankCoordinator::resolveMpiLdLibraryPath(customBinEnv, QStringLiteral("/usr/lib64/openmpi/bin/mpirun"), candidates),
             QStringLiteral("/custom/lib:") + fakeOmpiLib);
    QCOMPARE(gridlock::GdbRankCoordinator::resolveMpiLdLibraryPath(QProcessEnvironment(), QStringLiteral("/usr/lib/openmpi/bin/mpiexec"), candidates),
             fakeOmpiLib);

    // 3. LocalSlurmBackend destructor cancels an active job via detached scancel if cancelActiveJob() was not called.
    const QString scancelLog = tmpDir.filePath(QStringLiteral("dtor_scancel.log"));
    auto mkShim = [&](const QString& name, const QString& body) {
        QFile f(tmpDir.filePath(name));
        const bool ok = f.open(QIODevice::WriteOnly | QIODevice::Text) && f.write(body.toUtf8()) >= 0;
        f.close();
        return ok && QFile::setPermissions(tmpDir.filePath(name), QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    };
    QVERIFY(mkShim(QStringLiteral("sbatch"), QStringLiteral("#!/bin/sh\necho \"99412\"\n")));
    QVERIFY(mkShim(QStringLiteral("squeue"), QStringLiteral("#!/bin/sh\necho \"PENDING\"\n")));
    QVERIFY(mkShim(QStringLiteral("scancel"), QStringLiteral("#!/bin/sh\necho \"$1\" > \"%1\"\n").arg(scancelLog)));
    const auto prevSlurm = gridlock::core::ConfigManager::instance().slurmSettings();
    auto testSlurm = prevSlurm;
    testSlurm.sbatchPath = tmpDir.filePath(QStringLiteral("sbatch"));
    testSlurm.squeuePath = tmpDir.filePath(QStringLiteral("squeue"));
    gridlock::core::ConfigManager::instance().saveSlurmSettings(testSlurm);
    {
        gridlock::core::LocalSlurmBackend backend;
        backend.setStagingDirectory(tmpDir.path());
        backend.setPollIntervalMs(60000);
        backend.submitDebugJob(QStringLiteral("#!/bin/bash\n#SBATCH --nodes=1\n#SBATCH --ntasks=1\n{BINARY}\n"), QStringLiteral("/bin/true"));
        QTRY_COMPARE_WITH_TIMEOUT(backend.activeJobId(), 99412, 3000);
    }
    gridlock::core::ConfigManager::instance().saveSlurmSettings(prevSlurm);
    QTRY_VERIFY_WITH_TIMEOUT(([&]() {
        QFile lf(scancelLog);
        return lf.open(QIODevice::ReadOnly | QIODevice::Text) && QString::fromUtf8(lf.readAll()).trimmed() == QStringLiteral("99412");
    })(), 3000);
}

void TestMainWindowUI::testGdbInitOptInFlagAndPreferencesToggle() {
    // 1. Default buildGdbBaseArgs preserves --nx alongside --quiet, debuginfod disable, and --interpreter=mi3.
    const QStringList defaultArgs = gridlock::GdbRankCoordinator::buildGdbBaseArgs();
    const QStringList explicitFalseArgs = gridlock::GdbRankCoordinator::buildGdbBaseArgs(false);
    QCOMPARE(defaultArgs, explicitFalseArgs);
    QVERIFY(defaultArgs.contains(QStringLiteral("--nx")));
    QVERIFY(defaultArgs.contains(QStringLiteral("--quiet")));
    QVERIFY(defaultArgs.contains(QStringLiteral("--interpreter=mi3")));
    QVERIFY(defaultArgs.contains(QStringLiteral("set debuginfod enabled off")));

    // 2. Opt-in buildGdbBaseArgs(true) omits --nx while preserving all other required MI flags.
    const QStringList optInArgs = gridlock::GdbRankCoordinator::buildGdbBaseArgs(true);
    QVERIFY(!optInArgs.contains(QStringLiteral("--nx")));
    QVERIFY(optInArgs.contains(QStringLiteral("--quiet")));
    QVERIFY(optInArgs.contains(QStringLiteral("--interpreter=mi3")));
    QVERIFY(optInArgs.contains(QStringLiteral("set debuginfod enabled off")));

    // 3. Preferences -> Debugger checkbox defaults unchecked and persists opt-in state via QSettings.
    auto& cfg = gridlock::core::ConfigManager::instance();
    const auto origDs = cfg.debuggerSettings();
    struct RestoreGuard {
        gridlock::core::ConfigManager* c;
        gridlock::core::DebuggerSettings prev;
        ~RestoreGuard() { c->saveDebuggerSettings(prev); }
    } guard{&cfg, origDs};

    auto resetDs = origDs;
    resetDs.loadUserGdbInit = false;
    cfg.saveDebuggerSettings(resetDs);

    {
        gridlock::ui::PreferencesDialog dlg;
        auto* chk = dlg.findChild<QCheckBox*>(QStringLiteral("loadUserGdbInitCheck"));
        QVERIFY(chk != nullptr);
        QVERIFY(!chk->isChecked());
        QVERIFY(chk->toolTip().contains(QStringLiteral("--nx")));
        chk->setChecked(true);
        auto* btnBox = dlg.findChild<QDialogButtonBox*>();
        QVERIFY(btnBox != nullptr && btnBox->button(QDialogButtonBox::Apply) != nullptr);
        btnBox->button(QDialogButtonBox::Apply)->click();
    }
    QVERIFY(cfg.debuggerSettings().loadUserGdbInit);
    QVERIFY(!gridlock::GdbRankCoordinator::buildGdbBaseArgs(cfg.loadUserGdbInit()).contains(QStringLiteral("--nx")));

    {
        gridlock::ui::PreferencesDialog reloaded;
        auto* chk = reloaded.findChild<QCheckBox*>(QStringLiteral("loadUserGdbInitCheck"));
        QVERIFY(chk != nullptr && chk->isChecked());
        chk->setChecked(false);
        auto* btnBox = reloaded.findChild<QDialogButtonBox*>();
        QVERIFY(btnBox != nullptr && btnBox->button(QDialogButtonBox::Apply) != nullptr);
        btnBox->button(QDialogButtonBox::Apply)->click();
    }
    QVERIFY(!cfg.debuggerSettings().loadUserGdbInit);
    QVERIFY(gridlock::GdbRankCoordinator::buildGdbBaseArgs(cfg.loadUserGdbInit()).contains(QStringLiteral("--nx")));
}

void TestMainWindowUI::testMpiLauncherFamilyClassificationAndFlags() {
    using namespace gridlock::core;

    // 1. Version string classification across OpenMPI, PRRTE, MPICH Hydra, Intel MPI, and unknown fallback.
    QCOMPARE(MpiLauncherCommandBuilder::classifyVersionOutput(QStringLiteral("mpirun (Open MPI) 4.1.6\nReport bugs to https://www.open-mpi.org/")), MpiLauncherFamily::OpenMpi);
    QCOMPARE(MpiLauncherCommandBuilder::classifyVersionOutput(QStringLiteral("prterun (PRRTE) 3.0.4")), MpiLauncherFamily::OpenMpi);
    QCOMPARE(MpiLauncherCommandBuilder::classifyVersionOutput(QStringLiteral("HYDRA build details:\n    Version: 4.2.1\n    Release Date: ...")), MpiLauncherFamily::MpichOrIntel);
    QCOMPARE(MpiLauncherCommandBuilder::classifyVersionOutput(QStringLiteral("Intel(R) MPI Library for Linux* OS, Version 2021.12 Build 20240213")), MpiLauncherFamily::MpichOrIntel);
    QCOMPARE(MpiLauncherCommandBuilder::classifyVersionOutput(QStringLiteral("unknown custom wrapper 1.0")), MpiLauncherFamily::OpenMpi);
    // 2. Binary probe auto-detection via executable shims.
    QTemporaryDir shimDir; QVERIFY(shimDir.isValid());
    auto writeShim = [&](const QString& name, const QString& body) {
        const QString p = shimDir.filePath(name); QFile f(p);
        const bool ok = f.open(QIODevice::WriteOnly | QIODevice::Text) && f.write(body.toUtf8()) >= 0; f.close();
        return (ok && QFile::setPermissions(p, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner)) ? p : QString();
    };
    const QString fakeOmpi = writeShim(QStringLiteral("mpirun_ompi"), QStringLiteral("#!/bin/sh\necho 'mpirun (Open MPI) 5.0.3'\n"));
    const QString fakeHydra = writeShim(QStringLiteral("mpirun_hydra"), QStringLiteral("#!/bin/sh\necho 'HYDRA build details: MPICH 4.2.0'\n"));
    QVERIFY(!fakeOmpi.isEmpty() && !fakeHydra.isEmpty());
    QCOMPARE(MpiLauncherCommandBuilder::resolveEffectiveFamily(MpiLauncherFamily::Auto, fakeOmpi), MpiLauncherFamily::OpenMpi);
    QCOMPARE(MpiLauncherCommandBuilder::resolveEffectiveFamily(MpiLauncherFamily::Auto, fakeHydra), MpiLauncherFamily::MpichOrIntel);
    // 3. Flag translation: OpenMPI vs MPICH/Intel MPI vs Custom raw escape hatch.
    MpiLaunchOptions opts;
    opts.ranks = 4; opts.hostfile = QStringLiteral("/etc/hosts.mpi"); opts.mapByNode = true;
    opts.tagOutput = true; opts.oversubscribe = true;
    opts.rawExtraFlags = QStringLiteral("--oversubscribe --custom-arg=1"); opts.targetBinary = QStringLiteral("./solver");
    const QStringList ompiCmd = MpiLauncherCommandBuilder::buildLaunchCommand(opts, MpiLauncherFamily::OpenMpi);
    QVERIFY(ompiCmd.contains(QStringLiteral("-np")) && ompiCmd.contains(QStringLiteral("--hostfile")) &&
            ompiCmd.contains(QStringLiteral("--map-by")) && ompiCmd.contains(QStringLiteral("--tag-output")) &&
            ompiCmd.contains(QStringLiteral("--oversubscribe")) && ompiCmd.contains(QStringLiteral("--custom-arg=1")));
    const QStringList mpichCmd = MpiLauncherCommandBuilder::buildLaunchCommand(opts, MpiLauncherFamily::MpichOrIntel);
    QVERIFY(mpichCmd.contains(QStringLiteral("-n")) && mpichCmd.contains(QStringLiteral("-f")) &&
            mpichCmd.contains(QStringLiteral("-ppn")) && mpichCmd.contains(QStringLiteral("-l")) &&
            mpichCmd.contains(QStringLiteral("--custom-arg=1")));
    QVERIFY(!mpichCmd.contains(QStringLiteral("--oversubscribe")) && !mpichCmd.contains(QStringLiteral("--hostfile")) &&
            !mpichCmd.contains(QStringLiteral("--map-by")) && !mpichCmd.contains(QStringLiteral("--tag-output")));
    MpiLaunchOptions customOpts = opts;
    customOpts.rawExtraFlags = QStringLiteral("-N 2 --ntasks-per-node=2 --cpu-bind=cores");
    const QStringList customCmd = MpiLauncherCommandBuilder::buildLaunchCommand(customOpts, MpiLauncherFamily::Custom);
    QCOMPARE(customCmd, (QStringList{QStringLiteral("mpirun"), QStringLiteral("-N"), QStringLiteral("2"),
                                     QStringLiteral("--ntasks-per-node=2"), QStringLiteral("--cpu-bind=cores"), QStringLiteral("./solver")}));
    // 4. ProjectWizard family combo + live command preview updates across presets.
    gridlock::ui::dialogs::ProjectWizard wiz;
    auto* famCombo = wiz.findChild<QComboBox*>(QStringLiteral("wizardLauncherFamilyCombo"));
    auto* hostEdit = wiz.findChild<QLineEdit*>(QStringLiteral("wizardHostfileEdit"));
    auto* rawEdit = wiz.findChild<QLineEdit*>(QStringLiteral("wizardCustomMpiArgsEdit"));
    auto* prevEdit = wiz.findChild<QLineEdit*>(QStringLiteral("wizardCommandPreviewEdit"));
    QVERIFY(famCombo && hostEdit && rawEdit && prevEdit);
    hostEdit->setText(QStringLiteral("nodes.txt"));
    famCombo->setCurrentIndex(famCombo->findData(QStringLiteral("mpich")));
    QVERIFY(wiz.mpiLaunchCommand().contains(QStringLiteral("-n %1").arg(wiz.ranks())) &&
            wiz.mpiLaunchCommand().contains(QStringLiteral("-f nodes.txt")) &&
            !wiz.mpiLaunchCommand().contains(QStringLiteral("--oversubscribe")));
    QCOMPARE(prevEdit->text(), wiz.mpiLaunchCommand());
    rawEdit->setText(QStringLiteral("--custom-flag 42"));
    famCombo->setCurrentIndex(famCombo->findData(QStringLiteral("custom")));
    QCOMPARE(wiz.mpiExtraFlags(), QStringLiteral("--custom-flag 42"));
    QCOMPARE(prevEdit->text(), QStringLiteral("%1 --custom-flag 42").arg(wiz.mpiExecutable()));
}

void TestMainWindowUI::testAltBGdbBreakpointRegisteredShortcutsAndTerminalCtrlChords() {
    QTemporaryDir tmp; QVERIFY(tmp.isValid());
    const QString srcFile = tmp.filePath(QStringLiteral("solver.cpp"));
    { QFile f(srcFile); QVERIFY(f.open(QIODevice::WriteOnly)); f.write("int main() {\n  int x = 1;\n  return x;\n}\n"); }
    gridlock::ui::MainWindow mw;
    gridlock::GdbRankCoordinator coord; coord.initializeMockSession(2, true);
    mw.setCoordinator(&coord);
    auto* view = mw.editorTabManager()->openFile(srcFile); QVERIFY(view != nullptr);
    QTextCursor cur(view->document()->findBlockByNumber(1)); view->setTextCursor(cur);
    QVERIFY(!view->hasBreakpoint(2));
    QKeyEvent altB(QEvent::KeyPress, Qt::Key_B, Qt::AltModifier);
    QVERIFY(gridlock::core::ShortcutManager::instance().handleKeyPress(view, &altB));
    QVERIFY(view->hasBreakpoint(2));
    QVERIFY(gridlock::core::ShortcutManager::instance().handleKeyPress(view, &altB));
    QVERIFY(!view->hasBreakpoint(2));
    auto& sm = gridlock::core::ShortcutManager::instance();
    for (const char* id : {"docs.lookup_symbol", "view.perspective_source", "view.perspective_debug", "view.perspective_binary",
                           "view.bottom_debug", "view.bottom_mpi", "view.bottom_terminal", "view.bottom_docs",
                           "view.perspective_mpi", "view.toggle_maximize_console", "nav.back", "nav.forward", "nav.workspace_search"}) {
        QVERIFY2(!sm.shortcutForAction(QString::fromLatin1(id)).isEmpty(), id);
    }
    auto* term = mw.findChild<gridlock::ui::TerminalDockWidget*>(); QVERIFY(term != nullptr);
    for (Qt::Key k : {Qt::Key_B, Qt::Key_L, Qt::Key_P, Qt::Key_F, Qt::Key_M}) {
        QKeyEvent ov(QEvent::ShortcutOverride, k, Qt::ControlModifier);
        ov.ignore(); QApplication::sendEvent(term, &ov); QVERIFY(ov.isAccepted());
        QKeyEvent kp(QEvent::KeyPress, k, Qt::ControlModifier);
        QVERIFY(!sm.handleKeyPress(term, &kp));
    }
    term->ensureShellStarted();
    term->clearTerminal();
    if (term->shellPid() > 0) QVERIFY(term->lastClearSentFormFeed());
    mw.setCoordinator(nullptr);
}
