/**
 * @file MainWindowDocCapture.cpp
 * @brief Offscreen documentation and gallery screenshot generator (`GRIDLOCK_UPDATE_SCREENSHOTS=1`).
 *
 * Implements `MainWindow::captureDocumentationScreenshots` to render crisp 1600x960
 * workstation, theme, tutorial, and dialog PNGs into `docs/screenshots/`.
 */

#include "MainWindow.hpp"

#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <tuple>
#include <utility>
#include <vector>

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QTabWidget>
#include <QTextBrowser>
#include <QTextCursor>
#include <QToolButton>
#include <QTreeWidget>

#include "../../core/execution_control/ActionPipeline.hpp"
#include "../../core/execution_control/TimepointTracker.hpp"
#include "../../core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "../../core/hpc/analysis/MpiCollectiveAnalyzer.hpp"
#include "../../core/hpc/dwarf/DwarfStructLayoutAnalyzer.hpp"
#include "../../core/hpc/openmp/OmpdInspector.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../EditorTabManager.hpp"
#include "../dialogs/calculator/ProgrammerCalculatorDialog.hpp"
#include "../dialogs/debugger/AttachProcessDialog.hpp"
#include "../dialogs/debugger/CheckpointDialog.hpp"
#include "../dialogs/debugger/ConditionalBreakpointDialog.hpp"
#include "../dialogs/debugger/EventPointEditorDialog.hpp"
#include "../dialogs/debugger/SignalCatchpointDialog.hpp"
#include "../dialogs/graph/PointerGraphDialog.hpp"
#include "../dialogs/memory/StructLayoutDialog.hpp"
#include "../dialogs/plotter/ArrayPlotDialog.hpp"
#include "../dialogs/preferences/PreferencesDialog.hpp"
#include "../dialogs/search/CommandPaletteDialog.hpp"
#include "../docks/BuildDiagnosticsDockWidget.hpp"
#include "../docks/CallStackDockWidget.hpp"
#include "../docks/ExecutionControlDock.hpp"
#include "../docks/FindInFilesDockWidget.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/memory/MemoryProfilerWidget.hpp"
#include "../views/memory/RegisterView.hpp"
#include "../views/mpi/ServerRackView.hpp"
#include "../widgets/OpenMpInspectorWidget.hpp"
#include "../widgets/ReferenceManualWidget.hpp"
#include "../widgets/console/HpcConsoleWidget.hpp"
#include "../widgets/mpi/CollectiveAlignmentWidget.hpp"
#include "../widgets/mpi/DifferentialGrid.hpp"
#include "../widgets/mpi/MpiDiagnosticsWidget.hpp"

namespace gridlock::ui {

namespace {

bool captureTutorialAndToolShots(MainWindow* mw, const QDir& dir) {
  auto saveGrab = [&](const QString& fn) -> bool {
    QApplication::processEvents();
    return mw->grab().save(dir.filePath(fn), "PNG", 88);
  };

  // Toolbar & MPI Diagnostics shots (Debug perspective shows SOURCE | DEBUG | BINARY + Server Rack + MPI tools).
  mw->setWorkspacePerspective(QStringLiteral("Debug"));
  if (!saveGrab(QStringLiteral("tutorial_launch_toolbar.png"))) return false;

  mw->selectBottomToolGroup(QStringLiteral("MPI"));
  mw->detectAndHighlightDeadlock({{0, 1}, {1, 2}, {2, 3}, {3, 0}});
  if (auto* mpiDiag = mw->findChild<MpiDiagnosticsWidget*>()) {
    if (auto* tabs = mw->findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"))) {
      tabs->setCurrentWidget(mpiDiag);
    }
    if (auto* dlBtn = mpiDiag->findChild<QPushButton*>(QStringLiteral("mpiModeAnalyzerBtn"))) {
      dlBtn->click();
    }
    for (int r = 0; r < 4; ++r) {
      gridlock::core::DeadlockInfo info;
      info.rankId = r;
      info.blockedFunction = QStringLiteral("MPI_Send");
      info.reason = QStringLiteral("Circular wait in MPI_Send -> Rank %1 (tag 100)").arg((r + 1) % 4);
      mpiDiag->onDeadlockDetected(info);
    }
  }
  if (!saveGrab(QStringLiteral("tutorial_deadlock_analyzer.png"))) return false;

  if (auto* diffGrid = mw->differentialGrid()) {
    diffGrid->resetWatchValues(4);
    diffGrid->addVariableColumn(QStringLiteral("residual_norm"));
    diffGrid->addVariableColumn(QStringLiteral("halo_ghost_val"));
    for (int r = 0; r < 4; ++r) {
      diffGrid->updateVariableDisplay(r, QStringLiteral("residual_norm"), r == 2 ? QStringLiteral("4.512e-2") : QStringLiteral("1.004e-5"));
      diffGrid->updateVariableDisplay(r, QStringLiteral("halo_ghost_val"), r == 2 ? QStringLiteral("NaN") : QStringLiteral("0.9981"));
    }
    if (auto* watchDock = mw->findChild<QDockWidget*>(QStringLiteral("WatchExpressionsDock"))) {
      watchDock->show();
      watchDock->raise();
    }
  }
  if (!saveGrab(QStringLiteral("tutorial_differential_grid.png"))) return false;

  if (auto* regView = mw->registerView()) {
    regView->seedPreviewRegisters();
    if (auto* regDock = mw->findChild<QDockWidget*>(QStringLiteral("RegisterViewDock"))) {
      regDock->show();
      regDock->raise();
    }
  }
  if (!saveGrab(QStringLiteral("tutorial_register_simd.png"))) return false;

  // v0.8.7 tool dialogs: ArrayPlotDialog, CheckpointDialog, ProgrammerCalculatorDialog, SignalCatchpointDialog.
  {
    ArrayPlotDialog plotDlg(nullptr, mw);
    plotDlg.resize(960, 620);
    QVector<double> grid(64);
    for (int r = 0; r < 8; ++r) {
      for (int c = 0; c < 8; ++c) {
        grid[r * 8 + c] = std::sin(r * 0.65) * std::cos(c * 0.55) * 10.0;
      }
    }
    plotDlg.setSamples(grid, 8, 8);
    plotDlg.setPlotMode(ArrayPlotDialog::PlotMode::Heatmap2D);
    plotDlg.show();
    QApplication::processEvents();
    if (!plotDlg.grab().save(dir.filePath(QStringLiteral("v087_array_plotter_1d_2d.png")), "PNG", 88)) return false;
    plotDlg.close();
  }
  {
    CheckpointDialog cpDlg(nullptr, mw);
    cpDlg.resize(760, 440);
    cpDlg.show();
    QApplication::processEvents();
    if (!cpDlg.grab().save(dir.filePath(QStringLiteral("v087_cow_checkpoints.png")), "PNG", 88)) return false;
    cpDlg.close();
  }
  {
    ProgrammerCalculatorDialog calcDlg(mw);
    calcDlg.setWordWidth(64);
    calcDlg.setValue(0xDEADBEEF00401120ULL);
    calcDlg.resize(680, 520);
    calcDlg.show();
    QApplication::processEvents();
    if (!calcDlg.grab().save(dir.filePath(QStringLiteral("v087_programmer_calculator.png")), "PNG", 88)) return false;
    calcDlg.close();
  }
  {
    SignalCatchpointDialog sigDlg(nullptr, mw);
    sigDlg.resize(780, 500);
    sigDlg.show();
    QApplication::processEvents();
    if (!sigDlg.grab().save(dir.filePath(QStringLiteral("v087_signals_and_catchpoints.png")), "PNG", 88)) return false;
    sigDlg.close();
  }

  // v0.10.0+ DWARF Struct Layout, Typed MemView Overlay, Merged Parallel Stack, and OpenMP Inspector.
  {
    using namespace gridlock::core::hpc;
    std::vector<StructFieldLayout> fields;
    StructFieldLayout f0; f0.name = QStringLiteral("tag"); f0.typeName = QStringLiteral("uint8_t");
    f0.byteOffset = 0; f0.byteSize = 1; f0.alignment = 1;
    StructFieldLayout f1; f1.name = QStringLiteral("energy"); f1.typeName = QStringLiteral("double");
    f1.byteOffset = 8; f1.byteSize = 8; f1.alignment = 8;
    StructFieldLayout f2; f2.name = QStringLiteral("payload"); f2.typeName = QStringLiteral("char[46]");
    f2.byteOffset = 16; f2.byteSize = 46; f2.alignment = 1;
    StructFieldLayout f3; f3.name = QStringLiteral("velocity"); f3.typeName = QStringLiteral("double");
    f3.byteOffset = 62; f3.byteSize = 8; f3.alignment = 2;
    fields = {f0, f1, f2, f3};
    const auto report = DwarfStructLayoutAnalyzer::analyzeFromFields(QStringLiteral("HaloParticle"), fields, 72);

    StructLayoutDialog slDlg(mw);
    slDlg.resize(980, 620);
    slDlg.displayReport(report);
    slDlg.show();
    QApplication::processEvents();
    if (!slDlg.grab().save(dir.filePath(QStringLiteral("dwarf_struct_layout_inspector.png")), "PNG", 88)) return false;
    slDlg.close();

    if (auto* memView = mw->memView()) {
      mw->selectBottomToolGroup(QStringLiteral("Debug"));
      if (auto* tabs = mw->findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"))) {
        tabs->setCurrentWidget(memView);
      }
      const auto smallReport = DwarfStructLayoutAnalyzer::analyzeFromFields(QStringLiteral("Particle"), {f0, f1}, 16);
      memView->setStructLayoutResolver([smallReport](const QString& typeName) {
        return typeName == QStringLiteral("Particle") ? smallReport : StructLayoutReport{};
      });
      QByteArray memBytes(64, '\0');
      memBytes[0] = static_cast<char>(42);
      const double eVal = 3.5;
      std::memcpy(memBytes.data() + 8, &eVal, sizeof(double));
      memView->applyTypedCastExpression(QStringLiteral("(Particle*)0x00404000"));
      memView->setMemoryData(QStringLiteral("0x00404000"), memBytes);
      memView->setSourceModeLabel(QStringLiteral("LIVE RANK 0 (TYPED OVERLAY)"));
      if (auto* addrEd = memView->findChild<QLineEdit*>()) {
        addrEd->setText(QStringLiteral("(Particle*)0x00404000"));
      }
      if (!saveGrab(QStringLiteral("memview_typed_struct_overlay.png"))) return false;
      memView->clearTypedStructOverlay();
    }
  }
  {
    auto mkFrame = [](int lvl, const QString& fn, const QString& file, int line, uint64_t addr) {
      StackFrameEntry f;
      f.level = lvl; f.function = fn; f.file = file; f.line = line; f.address = addr;
      return f;
    };
    if (auto* csDock = mw->findChild<CallStackDockWidget*>()) {
      const QVector<StackFrameEntry> barrierStack = {
          mkFrame(0, QStringLiteral("MPI_Barrier"), QStringLiteral("tutorial/deadlock_ring.cpp"), 48, 0x401200ULL),
          mkFrame(1, QStringLiteral("main"), QStringLiteral("tutorial/deadlock_ring.cpp"), 24, 0x401000ULL)};
      const QVector<StackFrameEntry> stragglerStack = {
          mkFrame(0, QStringLiteral("compute_flux"), QStringLiteral("tutorial/deadlock_ring.cpp"), 34, 0x401100ULL),
          mkFrame(1, QStringLiteral("main"), QStringLiteral("tutorial/deadlock_ring.cpp"), 24, 0x401000ULL)};
      csDock->updateParallelRankStack(0, barrierStack);
      csDock->updateParallelRankStack(1, barrierStack);
      csDock->updateParallelRankStack(2, barrierStack);
      csDock->updateParallelRankStack(3, stragglerStack);
      csDock->setMergedMode(true);
      if (auto* dockW = mw->findChild<QDockWidget*>(QStringLiteral("CallStackDock"))) {
        dockW->show();
        dockW->raise();
      }
      if (!saveGrab(QStringLiteral("merged_parallel_stack_tree.png"))) return false;
      csDock->setMergedMode(false);
    }
  }
  {
    using namespace gridlock::core::hpc;
    const QByteArray mockOmpdJson = R"({
      "api_version": 201811,
      "status": "libompd active",
      "regions": [{
        "id": 1, "name": "stencil_omp._omp_fn.0", "location": "stencil_omp.f90:42",
        "teams": [{
          "team_id": 7, "parallel_level": 1,
          "threads": [
            {"debugger_tid": 1, "os_tid": 3001, "omp_thread_num": 0, "is_master": true, "barrier": "explicit barrier", "function": "stencil_omp._omp_fn.0", "file": "/src/stencil_omp.f90", "line": 58, "address": "0x401200"},
            {"debugger_tid": 2, "os_tid": 3002, "omp_thread_num": 1, "is_master": false, "barrier": "", "function": "stencil_omp._omp_fn.0", "file": "/src/stencil_omp.f90", "line": 51, "address": "0x401180"}
          ]
        }]
      }],
      "tasks": [{
        "task_id": 11, "parent_task_id": 3, "omp_thread_num": 1, "state": "suspended", "label": "omp task update_tile",
        "creation_backtrace": [
          {"function": "enqueue_tiles", "file": "/src/tiles.cpp", "line": 77, "address": "0x402400"}
        ]
      }]
    })";
    const auto snap = OmpdInspector::parseStructuredOmpdJson(mockOmpdJson, true);
    const QString ompSrc = QDir::current().exists(QStringLiteral("tutorial/stencil_omp.f90"))
                               ? QDir::current().filePath(QStringLiteral("tutorial/stencil_omp.f90"))
                               : QDir(QStringLiteral("..")).filePath(QStringLiteral("tutorial/stencil_omp.f90"));
    if (auto* tabMgr = mw->editorTabManager(); tabMgr && QFileInfo::exists(ompSrc)) {
      tabMgr->clearAllTabs();
      if (auto* sv = tabMgr->openFile(ompSrc)) {
        sv->toggleBreakpoint(51);
        sv->highlightExecutionLine(51);
        sv->setCursorPosition(51, 0);
        sv->centerCursor();
      }
    }
    if (auto* csDock = mw->findChild<CallStackDockWidget*>()) {
      auto mkF = [](int lvl, const QString& fn, const QString& file, int line, uint64_t addr) {
        StackFrameEntry f;
        f.level = lvl; f.function = fn; f.file = file; f.line = line; f.address = addr;
        return f;
      };
      csDock->setStackFrames({
          mkF(0, QStringLiteral("stencil_omp._omp_fn.0"), QStringLiteral("tutorial/stencil_omp.f90"), 51, 0x401200ULL),
          mkF(1, QStringLiteral("GOMP_parallel"), QStringLiteral("parallel.c"), 170, 0x7f0100ULL),
          mkF(2, QStringLiteral("__kmp_fork_call"), QStringLiteral("kmp_runtime.cpp"), 210, 0x7f0200ULL),
          mkF(3, QStringLiteral("stencil_omp"), QStringLiteral("tutorial/stencil_omp.f90"), 20, 0x401000ULL)}, 0);
      csDock->setCollapseOpenMpRuntimeFrames(true);
    }
    if (auto* ompUi = mw->findChild<OpenMpInspectorWidget*>()) {
      ompUi->displaySnapshot(snap);
    }
    if (auto* mpiDiag = mw->findChild<MpiDiagnosticsWidget*>()) {
      if (auto* tabs = mw->findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"))) {
        tabs->setCurrentWidget(mpiDiag);
      }
      if (auto* ompBtn = mpiDiag->findChild<QPushButton*>(QStringLiteral("mpiModeOpenMpBtn"))) {
        ompBtn->click();
      }
    }
    if (!saveGrab(QStringLiteral("openmp_ompd_inspector.png"))) return false;
  }

  return true;
}

}  // namespace

/** @brief Captures 1600x960 workstation, feature, tutorial, dialog, and theme documentation PNGs into outputDir. */
bool MainWindow::captureDocumentationScreenshots(const QString& outputDir) {
  QDir dir(outputDir);
  if (!dir.exists() && !dir.mkpath(QStringLiteral("."))) return false;

  resize(1600, 960);
  loadPreviewFixture();
  selectTargetByName(QStringLiteral("deadlock_ring"));
  const QString deadlockSrc = resolveWorkspacePath(QStringLiteral("tutorial/deadlock_ring.cpp"));
  if (m_editorTabManager && !deadlockSrc.isEmpty()) {
    m_editorTabManager->clearAllTabs();
    m_editorTabManager->openFile(deadlockSrc);
  }
  show();
  QApplication::processEvents();

  int bpLine = 34;
  QString bpLineText = QStringLiteral("MPI_Send(send_buf.data(), static_cast<int>(send_buf.size()), MPI_INT,");
  if (auto* sv = sourceCodeView()) {
    const QStringList srcLines = sv->toPlainText().split(QLatin1Char('\n'));
    for (int i = 0; i < srcLines.size(); ++i) {
      if (srcLines[i].contains(QStringLiteral("MPI_Send("))) { bpLine = i + 1; bpLineText = srcLines[i].trimmed(); break; }
    }
    if (!sv->hasBreakpoint(18)) sv->toggleBreakpoint(18);
    sv->setConditionalBreakpoint(bpLine, QStringLiteral("rank == 0"));
    sv->highlightExecutionLine(bpLine);
    sv->setInlineVariableValues({
        {QStringLiteral("rank"), QStringLiteral("0")}, {QStringLiteral("size"), QStringLiteral("8")},
        {QStringLiteral("next_rank"), QStringLiteral("1")}, {QStringLiteral("prev_rank"), QStringLiteral("7")},
        {QStringLiteral("tag"), QStringLiteral("100")}});
    sv->setCursorPosition(bpLine, 0);
    sv->centerCursor();
  }
  auto saveGrab = [&](const QString& fn) -> bool {
    QApplication::processEvents();
    return grab().save(dir.filePath(fn), "PNG", 88);
  };

  setWorkspacePerspective(QStringLiteral("Debug"));
  for (const auto& [presetId, fileName] : std::vector<std::pair<QString, QString>>{
           {QStringLiteral("dark_teal"), QStringLiteral("theme_obsidian_teal.png")}, {QStringLiteral("tokyo_night"), QStringLiteral("theme_tokyo_night.png")},
           {QStringLiteral("catppuccin_mocha"), QStringLiteral("theme_catppuccin_mocha.png")}, {QStringLiteral("gruvbox_dark"), QStringLiteral("theme_gruvbox_dark.png")},
           {QStringLiteral("one_dark"), QStringLiteral("theme_one_dark.png")}, {QStringLiteral("miasma"), QStringLiteral("theme_miasma.png")},
           {QStringLiteral("bluloco_dark"), QStringLiteral("theme_bluloco_dark.png")}, {QStringLiteral("bluloco_light"), QStringLiteral("theme_bluloco_light.png")},
           {QStringLiteral("adwaita_dark"), QStringLiteral("theme_adwaita_dark.png")}, {QStringLiteral("adwaita_light"), QStringLiteral("theme_adwaita_light.png")},
           {QStringLiteral("tango_dark"), QStringLiteral("theme_tango_dark.png")},
           {QStringLiteral("daylight_light"), QStringLiteral("theme_daylight_light.png")}, {QStringLiteral("solarized_light"), QStringLiteral("theme_solarized_light.png")},
           {QStringLiteral("catppuccin_latte"), QStringLiteral("theme_catppuccin_latte.png")}, {QStringLiteral("gridlock_slate"), QStringLiteral("theme_gridlock_slate.png")}}) {
    core::managers::ThemeManager::instance().applyTheme(presetId, false);
    propagateThemeToAllWidgets();
    if (!saveGrab(fileName)) return false;
  }
  if (core::managers::ThemeManager::instance().activeThemeId() != QStringLiteral("gridlock_slate")) {
    core::managers::ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
    propagateThemeToAllWidgets();
  }
  if (!saveGrab(QStringLiteral("workspace_overview.png"))) return false;

  // SOURCE mode: split PieceTable editor with Tree-sitter highlighting & sticky scope headers.
  setWorkspacePerspective(QStringLiteral("Source"));
  if (m_editorTabManager) {
    m_editorTabManager->splitEditor(Qt::Horizontal);
    QApplication::processEvents();
    if (!saveGrab(QStringLiteral("source_editor_workspace.png"))) return false;
    m_editorTabManager->closeSplit();
  }

  setWorkspacePerspective(QStringLiteral("Binary"));
  if (!saveGrab(QStringLiteral("cfg_decompiler_split.png"))) return false;
  setWorkspacePerspective(QStringLiteral("Debug"));

  // Execution Control Center + Universal Create Event Point Dialog.
  if (auto* ecc = executionControlDock()) {
    const QString inspSrc = resolveWorkspacePath(QStringLiteral("tutorial/inspection_demo.cpp"));
    if (m_editorTabManager && !inspSrc.isEmpty()) {
      m_editorTabManager->openFile(inspSrc);
      if (auto* sv = sourceCodeView()) {
        sv->setCursorPosition(15, 0);
        sv->centerCursor();
      }
    }

    auto& reg = core::execution::EventPointRegistry::instance();
    auto& hist = core::execution::HitHistoryStore::instance();
    auto& tracker = core::execution::TimepointTracker::instance();
    reg.clear();
    hist.clear();
    tracker.resetAll();
    tracker.setRegistry(&reg);
    tracker.setHitHistoryStore(&hist);

    core::execution::EventPointSpec bp;
    bp.type = core::execution::EventPointType::SourceBreakpoint;
    bp.file = deadlockSrc.isEmpty() ? QStringLiteral("tutorial/deadlock_ring.cpp") : deadlockSrc;
    bp.line = 34;
    bp.condition = QStringLiteral("rank == 0 && iter > 10");
    bp.hitCount = 12;
    bp.actions = {core::execution::EventAction::logMessage(QStringLiteral("Rank {rank} send")),
                  core::execution::EventAction::suspend()};
    (void)reg.addEventPoint(bp);

    core::execution::EventPointSpec tp;
    tp.type = core::execution::EventPointType::Timepoint;
    tp.file = inspSrc.isEmpty() ? QStringLiteral("tutorial/inspection_demo.cpp") : inspSrc;
    tp.line = 15;
    tp.endFile = tp.file;
    tp.endLine = 22;
    tp.enabled = true;
    tp.showInlineLens = true;
    tp.groupName = QStringLiteral("Timepoints");
    const uint64_t tpId = reg.addEventPoint(tp);

    const auto baseT0 = core::execution::TimepointTracker::Clock::now();
    const std::pair<int, int> samplesUs[] = {
        {0, 42}, {1, 48}, {2, 55}, {0, 44}, {1, 50}, {2, 57},
    };
    for (int i = 0; i < 6; ++i) {
      const auto tStart = baseT0 + std::chrono::milliseconds(i * 5);
      tracker.recordStartHit(tpId, samplesUs[i].first, tStart);
      (void)tracker.recordEndHit(tpId, samplesUs[i].first,
                                 tStart + std::chrono::microseconds(samplesUs[i].second));
    }

    if (auto* sv = sourceCodeView()) {
      sv->update();
      if (auto* gutter = sv->editorGutter()) gutter->update();
    }

    openExecutionControlCenter();
    ecc->setBackendAndRankSummary(core::execution::DebuggerBackendKind::GdbMi3, 4);
    (void)ecc->openTimingMetricsForEventPoint(tpId);
    ecc->resize(960, 760);
    if (auto* tbl = ecc->eventPointsTable()) tbl->setMinimumHeight(74);
    QApplication::processEvents();
    if (ecc->isFloating()) {
      QPixmap basePix = grab();
      const QPixmap popPix = ecc->grab();
      QPainter painter(&basePix);
      const QPoint pos((std::max)(360, basePix.width() - popPix.width() - 28),
                       (std::max)(48, (basePix.height() - popPix.height()) / 2));
      painter.fillRect(QRect(pos + QPoint(6, 8), popPix.size()), QColor(0, 0, 0, 90));
      painter.drawPixmap(pos, popPix);
      painter.end();
      if (!basePix.save(dir.filePath(QStringLiteral("execution_control_center.png")), "PNG", 88)) return false;
    } else if (!saveGrab(QStringLiteral("execution_control_center.png"))) {
      return false;
    }
    ecc->hide();
    if (m_editorTabManager && !deadlockSrc.isEmpty()) {
      m_editorTabManager->openFile(deadlockSrc);
    }

    EventPointEditorDialog epDlg(&reg, nullptr, this);
    epDlg.setTargetInputText(QStringLiteral("tutorial/deadlock_ring.cpp:34"));
    epDlg.setConditionText(QStringLiteral("rank == 0 && iter > 10"));
    epDlg.adjustSize();
    epDlg.show();
    QApplication::processEvents();
    if (!epDlg.grab().save(dir.filePath(QStringLiteral("create_event_point_dialog.png")), "PNG", 88)) {
      return false;
    }
    epDlg.close();
  }

  {
    ConditionalBreakpointDialog popDlg(QStringLiteral("rank == 0"), this);
    popDlg.setTargetLineContext(bpLine, bpLineText);
    popDlg.adjustSize();
    QPoint anchorPos(290, 260);
    if (auto* sv = sourceCodeView()) {
      sv->setCursorPosition(bpLine, 0); sv->centerCursor(); QApplication::processEvents();
      anchorPos = sv->mapTo(this, QPoint(36, sv->lineCursorRect(bpLine).bottom() + 4));
    }
    QPixmap basePix = grab();
    QPainter painter(&basePix); painter.drawPixmap(anchorPos, popDlg.grab()); painter.end();
    if (!basePix.save(dir.filePath(QStringLiteral("breakpoint_popover.png")), "PNG", 88)) return false;
  }

  selectBottomToolGroup(QStringLiteral("Debug"));
  if (!saveGrab(QStringLiteral("tool_rail_debug_tabs.png"))) return false;

  // Unified Bottom Panel: Build Diagnostics side-by-side splitter, Build menu dropdown, and Find in Files tab.
  if (m_buildDiagnosticsDock && m_bottomTabs) {
    activateBottomTab(m_buildDiagnosticsDock);
    gridlock::core::BuildCommandSpec demoSpec;
    demoSpec.program = QStringLiteral("/bin/sh");
    demoSpec.workingDirectory = QDir::currentPath();
    demoSpec.arguments = {
        QStringLiteral("-c"),
        QStringLiteral(
            "printf '%s\\n' "
            "'[1/2] Compiling C++ object tutorial/deadlock_ring.cpp.o' "
            "'tutorial/deadlock_ring.cpp:34:14: error: no matching function for call to MPI_Send(int*, int, MPI_Datatype)' "
            "'   34 |     MPI_Send(send_buf.data(), count, MPI_INT);' "
            "'      |     ~~~~~~~~^~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~' "
            "'tutorial/deadlock_ring.cpp:27:9: warning: unused variable halo_stride [-Wunused-variable]' "
            "'   27 |     int halo_stride = 4;' "
            "'      |         ^~~~~~~~~~~' "
            "'ninja: build stopped: subcommand failed.'; exit 1")};
    m_buildDiagnosticsDock->startBuildCommand(demoSpec, QStringLiteral("BUILDING [Meson]"));
    QElapsedTimer bt; bt.start();
    while (m_buildDiagnosticsDock->isBuildRunning() && bt.elapsed() < 2000) {
      QApplication::processEvents(QEventLoop::AllEvents, 30);
    }
    if (auto* rawBtn = m_buildDiagnosticsDock->findChild<QPushButton*>(QStringLiteral("buildToggleRawLogBtn"))) {
      if (!rawBtn->isChecked()) rawBtn->click();
    }
    if (auto* allBtn = m_buildDiagnosticsDock->findChild<QPushButton*>(QStringLiteral("buildFilterAllBtn"))) {
      if (!allBtn->isChecked()) allBtn->click();
    }
    QApplication::processEvents();
    if (!saveGrab(QStringLiteral("build_diagnostics_splitter.png"))) return false;

    if (auto* buildBtn = findChild<QToolButton*>(QStringLiteral("toolbarBuildSplitBtn"));
        buildBtn && buildBtn->menu()) {
      QMenu* buildMenu = buildBtn->menu();
      buildMenu->ensurePolished();
      buildMenu->adjustSize();
      QPixmap basePix = grab();
      const QPoint anchor = buildBtn->mapTo(this, QPoint(0, buildBtn->height() + 1));
      QPainter painter(&basePix);
      painter.drawPixmap(anchor, buildMenu->grab());
      painter.end();
      if (!basePix.save(dir.filePath(QStringLiteral("build_menu.png")), "PNG", 88)) return false;
    }
    m_buildDiagnosticsDock->clearDiagnostics();
  }

  if (m_findInFilesDock && m_bottomTabs) {
    const QString tutorialDir = resolveWorkspacePath(QStringLiteral("tutorial"));
    if (!tutorialDir.isEmpty()) m_findInFilesDock->setWorkspaceRoot(tutorialDir);
    openFindInFilesDock(true);
    if (auto* repEd = m_findInFilesDock->findChild<QLineEdit*>(QStringLiteral("findInFilesReplaceEdit"))) {
      repEd->setText(QStringLiteral("MPI_Isend"));
    }
    m_findInFilesDock->searchWithOptions(
        QStringLiteral("MPI_Send"),
        gridlock::core::utils::SearchMatchOptions{.caseSensitive = true},
        gridlock::core::utils::FindFocusTarget::ReplaceInput);
    QElapsedTimer ft; ft.start();
    auto* resTree = m_findInFilesDock->findChild<QTreeWidget*>(QStringLiteral("findInFilesResultsTree"));
    while (resTree && resTree->topLevelItemCount() == 0 && ft.elapsed() < 2000) {
      QApplication::processEvents(QEventLoop::AllEvents, 30);
    }
    if (resTree) resTree->expandAll();
    QApplication::processEvents();
    if (!saveGrab(QStringLiteral("find_in_files_bottom_tab.png"))) return false;
  }

  selectBottomToolGroup(QStringLiteral("MPI"));
  detectAndHighlightDeadlock({{0, 1}, {1, 2}, {2, 3}, {3, 0}});
  if (m_bottomTabs && m_mpiDiagnosticsWidget) {
    m_bottomTabs->setCurrentWidget(m_mpiDiagnosticsWidget);
    for (int r = 0; r < 4; ++r) {
      gridlock::core::DeadlockInfo info;
      info.rankId = r;
      info.blockedFunction = QStringLiteral("MPI_Send");
      info.reason = QStringLiteral("Circular wait in MPI_Send -> Rank %1 (tag 100)").arg((r + 1) % 4);
      m_mpiDiagnosticsWidget->onDeadlockDetected(info);
    }
  }
  if (!saveGrab(QStringLiteral("tool_rail_mpi_diagnostics.png")) || !saveGrab(QStringLiteral("mpi_diagnostics_docsets.png"))) return false;

  if (m_bottomTabs && m_mpiDiagnosticsWidget) {
    if (auto* alignW = m_mpiDiagnosticsWidget->collectiveAlignmentWidget()) {
      gridlock::core::CollectiveAlignmentGroup g0;
      g0.callerLocation = QStringLiteral("collective_mismatch.cpp:28");
      g0.callerFile = QStringLiteral("tutorial/collective_mismatch.cpp");
      g0.callerLine = 28;
      g0.collective = QStringLiteral("MPI_Bcast");
      g0.ranks = {0, 1, 2};
      g0.status = QStringLiteral("MISMATCH");
      gridlock::core::CollectiveAlignmentGroup g1;
      g1.callerLocation = QStringLiteral("collective_mismatch.cpp:35");
      g1.callerFile = QStringLiteral("tutorial/collective_mismatch.cpp");
      g1.callerLine = 35;
      g1.collective = QStringLiteral("MPI_Reduce");
      g1.ranks = {3};
      g1.status = QStringLiteral("MISMATCH");
      alignW->updateGroups({g0, g1}, true);
    }
    m_mpiDiagnosticsWidget->setActiveSubView(MpiDiagnosticsWidget::DiagnosticsSubView::CollectiveAlignment);
    if (!saveGrab(QStringLiteral("mpi_collective_queue_inspector.png"))) return false;
  }

  if (auto* pkgWidget = static_cast<HpcConsoleWidget*>(m_spackManager)) {
    selectBottomToolGroup(QStringLiteral("Docs"));
    if (m_bottomTabs) m_bottomTabs->setCurrentWidget(pkgWidget);
    pkgWidget->searchPackagesSynchronously(QStringLiteral("mpi"), std::chrono::milliseconds(3000));
    pkgWidget->setViewMode(QStringLiteral("Table"));
    if (!saveGrab(QStringLiteral("package_manager_mpi_search.png")) || !saveGrab(QStringLiteral("hpc_package_manager_search.png"))) return false;
    pkgWidget->setViewMode(QStringLiteral("List"));
    if (!saveGrab(QStringLiteral("package_manager_list_view.png"))) return false;
  }

  if (m_referenceManualWidget && m_bottomTabs) {
    lookupSymbolDocumentation(QStringLiteral("MPI_Send"));
    if (!saveGrab(QStringLiteral("reference_manual_docsets.png"))) return false;
    if (auto* manBtn = m_referenceManualWidget->findChild<QPushButton*>(QStringLiteral("refManPagesModeBtn"))) manBtn->click();
    if (auto* manEdit = m_referenceManualWidget->findChild<QLineEdit*>(QStringLiteral("manPageSearchEdit"))) {
      manEdit->setText(QStringLiteral("pthread_create"));
      emit manEdit->returnPressed();
      QElapsedTimer t; t.start();
      while (t.elapsed() < 2000) {
        QApplication::processEvents(QEventLoop::AllEvents, 50);
        if (auto* br = m_referenceManualWidget->findChild<QTextBrowser*>(QStringLiteral("manPageTextBrowser"))) {
          if (br->toPlainText().contains(QStringLiteral("pthread_create"), Qt::CaseInsensitive)) break;
        }
      }
    }
    if (!saveGrab(QStringLiteral("reference_manual_manpage.png"))) return false;
  }

  if (m_serverRackView) {
    if (auto* rackDock = findChild<QDockWidget*>(QStringLiteral("ServerRackDock"))) {
      rackDock->show();
      rackDock->raise();
    }
    const std::vector<std::tuple<int, const char*, const char*, const char*>> rackDemo = {
        {0, "stopped", "MPI_Send", "0x00401120"}, {1, "running", "MPI_Allreduce", "0x00401157"},
        {2, "deadlocked", "MPI_Send", "0x0040115f"}, {3, "diverged", "MPI_Recv", "0x00401163"},
        {4, "stopped", "MPI_Barrier", "0x00401178"}, {5, "running", "stencil_step", "0x00401190"},
        {6, "deadlocked", "MPI_Recv", "0x00401163"}, {7, "exited", "main", ""}};
    QList<RankState> demoStates;
    for (const auto& [rid, stName, fnName, pcHex] : rackDemo) {
      RankState rs;
      rs.rankId = rid; rs.currentState = gridlock::rankExecutionStateFromString(QString::fromLatin1(stName)); rs.currentFunction = QString::fromLatin1(fnName);
      if (pcHex[0] != '\0') rs.registers[16] = QString::fromLatin1(pcHex);
      demoStates.append(rs);
    }
    m_serverRackView->setStateFilter(QStringLiteral("all"));
    m_serverRackView->updateRanks(demoStates);
    m_serverRackView->selectRank(0);
    if (!saveGrab(QStringLiteral("server_rack_view_overview.png"))) return false;
    if (auto* dBtn = findChild<QToolButton*>(QStringLiteral("serverRackFilterDeadlockBtn"))) dBtn->setChecked(true);
    m_serverRackView->setStateFilter(QStringLiteral("deadlock"));
    m_serverRackView->selectRank(2);
    QApplication::processEvents();
    {
      QPixmap basePix = grab();
      std::unique_ptr<QMenu> ctxMenu(m_serverRackView->createContextMenuForRank(2, this));
      if (ctxMenu) {
        ctxMenu->ensurePolished(); ctxMenu->adjustSize();
        const QPoint cardPos = m_serverRackView->viewport()->mapTo(this, QPoint(40, 34));
        QPainter painter(&basePix); painter.drawPixmap(cardPos, ctxMenu->grab()); painter.end();
      }
      if (!basePix.save(dir.filePath(QStringLiteral("server_rack_view_filtered_context.png")), "PNG", 88)) return false;
    }
    if (auto* aBtn = findChild<QToolButton*>(QStringLiteral("serverRackFilterAllBtn"))) aBtn->setChecked(true);
    m_serverRackView->setStateFilter(QStringLiteral("all"));
  }

  {
    PreferencesDialog prefsDlg(this); prefsDlg.resize(1040, 680);
    auto selectCategory = [&](const QString& label) {
      if (QTreeWidget* tree = prefsDlg.categoryTree()) {
        const auto items = tree->findItems(label, Qt::MatchContains | Qt::MatchRecursive, 0);
        if (!items.isEmpty()) tree->setCurrentItem(items.first());
      }
    };
    selectCategory(QStringLiteral("HPC Integration"));
    prefsDlg.parseSlurmBatchScript(QStringLiteral(
        "#!/bin/bash\n#SBATCH --job-name=gridlock_ring_debug\n#SBATCH --partition=gpu-a100\n#SBATCH --account=hpc_devtools\n"
        "#SBATCH --qos=interactive\n#SBATCH --nodes=4\n#SBATCH --ntasks=16\n#SBATCH --ntasks-per-node=4\n#SBATCH --cpus-per-task=8\n"
        "#SBATCH --gres=gpu:a100:4\n#SBATCH --mem=128G\n#SBATCH --time=02:30:00\n#SBATCH --constraint=nvlink\n"
        "#SBATCH --reservation=maint_window\n#SBATCH --chdir=/scratch/hpc/gridlock\n#SBATCH --output=logs/slurm-%j.out\n"
        "#SBATCH --error=logs/slurm-%j.err\nmodule load openmpi/5.0.5 cuda/12.4\n"));
    QApplication::processEvents();
    {
      QPixmap basePix = grab(); QPainter painter(&basePix); const QPixmap dlgPix = prefsDlg.grab();
      painter.drawPixmap((width() - dlgPix.width()) / 2, (height() - dlgPix.height()) / 2, dlgPix); painter.end();
      if (!basePix.save(dir.filePath(QStringLiteral("preferences_slurm_autodetect.png")), "PNG", 88)) return false;
    }
    selectCategory(QStringLiteral("Toolbar"));
    QApplication::processEvents();
    {
      QPixmap basePix = grab(); QPainter painter(&basePix); const QPixmap dlgPix = prefsDlg.grab();
      painter.drawPixmap((width() - dlgPix.width()) / 2, (height() - dlgPix.height()) / 2, dlgPix); painter.end();
      if (!basePix.save(dir.filePath(QStringLiteral("v088_preferences_toolbar.png")), "PNG", 88)) return false;
    }
  }

  {
    CommandPaletteDialog searchDlg(this);
    searchDlg.populateFromMainWindow(this);
    searchDlg.openWithScope(CommandPaletteDialog::Scope::All, QStringLiteral("MPI"));
    searchDlg.setPreviewVisible(true);
    searchDlg.resize(1080, 600);
    QApplication::processEvents();
    QPixmap basePix = grab(); QPainter painter(&basePix);
    painter.fillRect(basePix.rect(), QColor(0, 0, 0, 95));
    const QPixmap dlgPix = searchDlg.grab();
    painter.drawPixmap((width() - dlgPix.width()) / 2, 72, dlgPix); painter.end();
    searchDlg.hide();
    if (!basePix.save(dir.filePath(QStringLiteral("v088_search_everywhere.png")), "PNG", 88)) return false;
  }

  {
    MemoryProfilerWidget profWidget(nullptr); profWidget.resize(1280, 800); profWidget.reloadStyle();
    profWidget.refreshForPid(QCoreApplication::applicationPid()); profWidget.show(); QApplication::processEvents();
    if (!profWidget.grab().save(dir.filePath(QStringLiteral("memory_profiler.png")), "PNG", 88)) return false;
  }

  {
    using F = PointerGraphDialog::StructFieldEntry;
    PointerGraphDialog pgDlg(nullptr, this); pgDlg.resize(1280, 800);
    pgDlg.upsertStructNode("sim", "SimConfig", "0x7fff1000", {F{"rank", "0", "int"}, F{"domain", "0x7fff2000", "MeshDomain*"}, F{"ring_head", "0x7fff3000", "RankRingNode*"}});
    pgDlg.upsertStructNode("domain", "MeshDomain", "0x7fff2000", {F{"nx", "256", "int"}, F{"ny", "256", "int"}, F{"root_field", "0x7fff4000", "FieldNode*"}}, "sim", "domain");
    pgDlg.upsertStructNode("ring_head", "RankRingNode", "0x7fff3000", {F{"rank_id", "0", "int"}, F{"next", "0x7fff3100", "RankRingNode*"}}, "sim", "ring_head");
    pgDlg.upsertStructNode("ring_peer", "RankRingNode", "0x7fff3100", {F{"rank_id", "1", "int"}, F{"next", "0x7fff3000", "RankRingNode*"}}, "ring_head", "next");
    pgDlg.upsertStructNode("root_field", "FieldNode", "0x7fff4000", {F{"norm_l2", "1.41421", "double"}, F{"size", "65536", "size_t"}}, "domain", "root_field");
    pgDlg.connectPointerField("sim", "domain", "0x7fff2000"); pgDlg.connectPointerField("sim", "ring_head", "0x7fff3000");
    pgDlg.connectPointerField("domain", "root_field", "0x7fff4000"); pgDlg.connectPointerField("ring_head", "next", "0x7fff3100");
    pgDlg.connectPointerField("ring_peer", "next", "0x7fff3000"); pgDlg.autoLayoutNodes();
    pgDlg.show(); QApplication::processEvents();
    if (!pgDlg.grab().save(dir.filePath(QStringLiteral("pointer_graph.png")), "PNG", 88)) return false;
  }

  if (!captureTutorialAndToolShots(this, dir)) return false;
  return AttachProcessDialog::captureDocumentationPreviews(this, outputDir);
}

}  // namespace gridlock::ui
