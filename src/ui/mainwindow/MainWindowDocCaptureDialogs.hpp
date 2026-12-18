/**
 * @file MainWindowDocCaptureDialogs.hpp
 * @brief Standalone dialog, MPI, OpenMP, and tutorial documentation screenshot capture helpers.
 */

#pragma once

#include "MainWindow.hpp"
#include "MainWindowDocCaptureHelpers.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QLineEdit>
#include <QPushButton>
#include <QTabWidget>
#include <QToolBar>
#include <QTreeWidget>

#include "../../core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "../../core/hpc/analysis/MpiCollectiveAnalyzer.hpp"
#include "../../core/hpc/analysis/MpiQueueAnalyzer.hpp"
#include "../../core/hpc/dwarf/DwarfStructLayoutAnalyzer.hpp"
#include "../../core/hpc/openmp/OmpdInspector.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../EditorTabManager.hpp"
#include "../dialogs/calculator/ProgrammerCalculatorDialog.hpp"
#include "../dialogs/debugger/CheckpointDialog.hpp"
#include "../dialogs/debugger/SignalCatchpointDialog.hpp"
#include "../dialogs/graph/PointerGraphDialog.hpp"
#include "../dialogs/memory/StructLayoutDialog.hpp"
#include "../dialogs/plotter/ArrayPlotDialog.hpp"
#include "../dialogs/project/ProjectWizard.hpp"
#include "../docks/CallStackDockWidget.hpp"
#include "../docks/VariablesDockWidget.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/memory/MemoryProfilerWidget.hpp"
#include "../views/memory/RegisterView.hpp"
#include "../views/mpi/ServerRackView.hpp"
#include "../widgets/OpenMpInspectorWidget.hpp"
#include "../widgets/mpi/CollectiveAlignmentWidget.hpp"
#include "../widgets/mpi/DifferentialGrid.hpp"
#include "../widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../widgets/mpi/MpiMessageQueueWidget.hpp"

namespace gridlock::ui::doc_capture {

inline StackFrameEntry makeDemoFrame(int lvl, const QString& fn, const QString& file, int line, uint64_t addr) {
  StackFrameEntry f;
  f.level = lvl;
  f.function = fn;
  f.file = file;
  f.line = line;
  f.address = addr;
  return f;
}

inline bool captureStandaloneDialogsAndTools(MainWindow* mw, const QDir& dir, const QString& suffix,
                                             const QString& deadlockSrc, int bpLine) {
  const auto pal = core::managers::ThemeManager::activePalette();
  const QColor accent(pal.accentHex);
  const QColor canvasBg(pal.canvasHex);
  const bool isDark = pal.isDark;
  auto outPath = [&](const QString& base) { return dir.filePath(base + suffix + QStringLiteral(".png")); };
  auto saveSpotlight = [&](const QString& base, QWidget* target, int pad = 8) -> bool {
    clearAllEditorDiagnostics(mw);
    QApplication::processEvents();
    const QPixmap full = mw->grab();
    const QRect r = widgetRectInWindow(target, mw, pad);
    const QPixmap shot = r.isValid() ? renderSpotlightOverlay(full, r, accent, isDark) : full;
    return shot.save(outPath(base), "PNG", 88);
  };
  auto saveZoomed = [&](const QString& base, const QRect& targetRect, int padX, int padY, int minPhysW = 1800) -> bool {
    clearAllEditorDiagnostics(mw);
    QApplication::processEvents();
    const QPixmap shot = renderZoomedCrop(mw->grab(), targetRect, accent, isDark, padX, padY, minPhysW, true);
    return shot.save(outPath(base), "PNG", 88);
  };

  // 1. Tutorial Launch Toolbar (zoomed top execution bar + address-space ribbon).
  mw->setWorkspacePerspective(QStringLiteral("Debug"));
  if (auto* disasm = mw->disassemblyView()) {
    disasm->setDecompilerPaneVisible(false, DisassemblyView::DecompilerModePolicy::ApplyDefaultMode);
    disasm->setGraphMode(false);
    disasm->updateDisassembly(sampleMpiRingDisassembly());
    disasm->seekToAddress(0x00401183ULL);
  }
  if (auto* tb = mw->findChild<QToolBar*>(QStringLiteral("MainToolbar"))) {
    QRect barRect = widgetRectInWindow(tb, mw, 4);
    barRect.setHeight((std::min)(mw->height(), barRect.height() + 34));
    if (!saveZoomed(QStringLiteral("tutorial_launch_toolbar"), barRect, 20, 28, 2200)) return false;
  }

  // 2. MPI Deadlock Analyzer (zoomed crops) + MPI Tool Rail (spotlight).
  mw->selectBottomToolGroup(QStringLiteral("MPI"));
  mw->detectAndHighlightDeadlock({{0, 1}, {1, 2}, {2, 3}, {3, 0}});
  if (auto* mpiDiag = mw->findChild<MpiDiagnosticsWidget*>()) {
    if (auto* tabs = mw->findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"))) {
      tabs->setCurrentWidget(mpiDiag);
    }
    mpiDiag->setActiveSubView(MpiDiagnosticsWidget::DiagnosticsSubView::DeadlockAnalyzer);
    for (int r = 0; r < 4; ++r) {
      gridlock::core::DeadlockInfo info;
      info.rankId = r;
      info.blockedFunction = QStringLiteral("MPI_Send");
      info.reason = QStringLiteral("Circular wait in MPI_Send -> Rank %1 (tag 100)").arg((r + 1) % 4);
      mpiDiag->onDeadlockDetected(info);
    }
    QApplication::processEvents();
    if (!saveZoomed(QStringLiteral("mpi_diagnostics_docsets"), widgetRectInWindow(mpiDiag, mw, 6), 36, 32, 2000)) return false;
    QRect tutRect = widgetRectInWindow(mpiDiag, mw, 6);
    if (auto* sv = mw->sourceCodeView()) tutRect = tutRect.united(widgetRectInWindow(sv, mw, 4));
    if (!saveZoomed(QStringLiteral("tutorial_deadlock_analyzer"), tutRect, 24, 24, 2200)) return false;
    if (auto* rail = mw->findChild<QWidget*>(QStringLiteral("bottomToolWindowRail"))) {
      QRect railAndBottom = widgetRectInWindow(rail, mw, 6);
      if (auto* tabs = mw->findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"))) {
        QRect tabHdr = widgetRectInWindow(tabs, mw, 4);
        tabHdr.setHeight((std::min)(tabHdr.height(), 96));
        railAndBottom = railAndBottom.united(tabHdr);
      }
      clearAllEditorDiagnostics(mw);
      QApplication::processEvents();
      if (!renderSpotlightOverlay(mw->grab(), railAndBottom, accent, isDark)
               .save(outPath(QStringLiteral("tool_rail_mpi_diagnostics")), "PNG", 88)) return false;
    }

    // Temporarily give the bottom MPI Diagnostics panel generous height so header, tables, and
    // semantic/datatype columns render cleanly without vertical clipping.
    QSplitter* mainVSplit = mw->findChild<QSplitter*>(QStringLiteral("MainVerticalSplitter"));
    const QList<int> savedVSizes = mainVSplit ? mainVSplit->sizes() : QList<int>{};
    if (mainVSplit && savedVSizes.size() >= 2) {
      const int totalH = savedVSizes.at(0) + savedVSizes.at(1);
      const int botH = (std::min)(420, (std::max)(360, totalH / 2));
      mainVSplit->setSizes({(std::max)(260, totalH - botH), botH});
      QApplication::processEvents();
    }

    // 3. MPI Collective Alignment Matrix + Semantic Validation & Late-Rank Skew (spotlight).
    if (auto* alignW = mpiDiag->collectiveAlignmentWidget()) {
      gridlock::core::CollectiveAlignmentGroup g0;
      g0.callerLocation = QStringLiteral("collective_mismatch.cpp:28");
      g0.callerFile = QStringLiteral("tutorial/collective_mismatch.cpp");
      g0.callerLine = 28;
      g0.collective = QStringLiteral("MPI_Bcast");
      g0.ranks = {0, 1, 2};
      g0.rankSetLabel = QStringLiteral("0-2");
      g0.status = QStringLiteral("MISMATCH: SPLIT COLLECTIVES");
      g0.isMismatch = true;
      gridlock::core::CollectiveAlignmentGroup g1;
      g1.callerLocation = QStringLiteral("collective_mismatch.cpp:35");
      g1.callerFile = QStringLiteral("tutorial/collective_mismatch.cpp");
      g1.callerLine = 35;
      g1.collective = QStringLiteral("MPI_Reduce");
      g1.ranks = {3};
      g1.rankSetLabel = QStringLiteral("3");
      g1.status = QStringLiteral("MISMATCH: SPLIT COLLECTIVES");
      g1.isMismatch = true;
      alignW->updateGroups({g0, g1}, true);

      using namespace gridlock::core::mpi;
      QVector<MpiCollectiveSemanticFinding> findings;
      MpiCollectiveSemanticFinding fOp;
      fOp.kind = MpiCollectiveIssueKind::OpMismatch;
      fOp.isError = true;
      fOp.communicator = QStringLiteral("MPI_COMM_WORLD");
      fOp.primitive = QStringLiteral("MPI_Allreduce");
      fOp.involvedRanks = {0, 1, 2, 3};
      fOp.summary = QStringLiteral("MPI_Op mismatch in MPI_Allreduce on MPI_COMM_WORLD (R0-R2=MPI_SUM vs R3=MPI_MAX)");
      findings.append(fOp);

      MpiCollectiveSemanticFinding fNbc;
      fNbc.kind = MpiCollectiveIssueKind::NonBlockingOrderMismatch;
      fNbc.isError = true;
      fNbc.communicator = QStringLiteral("MPI_COMM_WORLD");
      fNbc.primitive = QStringLiteral("MPI_Ibcast");
      fNbc.involvedRanks = {0, 1, 2, 3};
      fNbc.summary = QStringLiteral("Non-blocking order mismatch at seq #2: R0-R2=MPI_Ibcast vs R3=MPI_Iallreduce");
      findings.append(fNbc);

      MpiCollectiveSemanticFinding fSkew;
      fSkew.kind = MpiCollectiveIssueKind::ArrivalSkew;
      fSkew.isError = false;
      fSkew.communicator = QStringLiteral("MPI_COMM_WORLD");
      fSkew.primitive = QStringLiteral("MPI_Allreduce");
      fSkew.involvedRanks = {3};
      fSkew.summary = QStringLiteral("Late Rank 3 (+34.8 ms skew) in MPI_Allreduce");
      findings.append(fSkew);

      MpiLateRankInfo late;
      late.rank = 3;
      late.communicator = QStringLiteral("MPI_COMM_WORLD");
      late.primitive = QStringLiteral("MPI_Allreduce");
      late.skewMs = 34.8;
      late.callsiteFile = QStringLiteral("tutorial/collective_mismatch.cpp");
      late.callsiteLine = 35;
      alignW->updateSemanticValidation(findings, late);
    }
    mpiDiag->setActiveSubView(MpiDiagnosticsWidget::DiagnosticsSubView::CollectiveAlignment);
    if (!saveSpotlight(QStringLiteral("mpi_collective_queue_inspector"), mpiDiag, 6)) return false;

    // 4. MPI Message Queue (MPIR / mqs_ + Derived Datatype Payload Preview) Inspector (spotlight).
    if (auto* mqW = mpiDiag->messageQueueWidget()) {
      gridlock::core::MpiQueueSnapshot snap;
      auto pr0 = gridlock::core::MpiQueueEntry::makePostedReceive(
          0, 3, 100, 32, QStringLiteral("MPI_COMM_WORLD"), 0x7fff2010ULL, QStringLiteral("halo_exchange.cpp"), 54);
      pr0.datatypeSignature = QStringLiteral("f64");
      pr0.elementCount = 4;
      snap.postedReceives.push_back(pr0);

      auto pr1 = gridlock::core::MpiQueueEntry::makePostedReceive(
          1, 0, 101, 16, QStringLiteral("MPI_COMM_WORLD"), 0x7fff2020ULL, QStringLiteral("halo_exchange.cpp"), 54);
      pr1.datatypeSignature = QStringLiteral("f64");
      pr1.elementCount = 2;
      pr1.status = QStringLiteral("DATATYPE MISMATCH");
      pr1.hasIssue = true;
      snap.postedReceives.push_back(pr1);

      auto s0 = gridlock::core::MpiQueueEntry::makeActiveSend(
          0, 1, 100, 16, QStringLiteral("MPI_COMM_WORLD"), 0x7fff3010ULL, QStringLiteral("halo_exchange.cpp"), 42);
      s0.datatypeSignature = QStringLiteral("struct{i32,f64}");
      s0.elementCount = 1;
      s0.payloadPreview = QStringLiteral("[{i32=42, f64=3.125}]");
      s0.status = QStringLiteral("DATATYPE MISMATCH");
      s0.hasIssue = true;
      snap.activeSends.push_back(s0);

      auto s1 = gridlock::core::MpiQueueEntry::makeActiveSend(
          3, 0, 100, 32, QStringLiteral("MPI_COMM_WORLD"), 0x7fff3040ULL, QStringLiteral("halo_exchange.cpp"), 46);
      s1.datatypeSignature = QStringLiteral("vector(2,2,4,f64)");
      s1.elementCount = 1;
      s1.payloadPreview = QStringLiteral("[1.5, 2.25, 3.75, 4]");
      snap.activeSends.push_back(s1);

      auto ux = gridlock::core::MpiQueueEntry::makeUnexpected(
          1, 0, 100, 16, QStringLiteral("MPI_COMM_WORLD"), 0x7fff3010ULL, QStringLiteral("halo_exchange.cpp"), 42);
      ux.datatypeSignature = QStringLiteral("struct{i32,f64}");
      ux.elementCount = 1;
      ux.payloadPreview = QStringLiteral("[{i32=42, f64=3.125}]");
      ux.hasIssue = true;
      ux.status = QStringLiteral("TAG MISMATCH (got 100, posted 101)");
      snap.unexpectedMessages.push_back(ux);

      gridlock::core::MpiOpenRequestEntry req;
      req.rank = 0; req.peer = 1; req.tag = 100; req.bytes = 16;
      req.requestPtr = 0x7fff3010ULL; req.callsiteFile = QStringLiteral("halo_exchange.cpp"); req.callsiteLine = 42;
      req.status = QStringLiteral("ACTIVE");
      snap.openRequests.push_back(req);

      gridlock::core::MpiQueueDiagnostic dType;
      dType.kind = gridlock::core::MpiQueueDiagnosticKind::DatatypeMismatch;
      dType.rank = 1; dType.peer = 0; dType.callsiteFile = QStringLiteral("halo_exchange.cpp"); dType.callsiteLine = 54;
      dType.status = QStringLiteral("DATATYPE MISMATCH");
      dType.summary = QStringLiteral("Datatype Mismatch R0 -> R1: sender struct{i32,f64} x1 vs receiver f64 x2");
      snap.diagnostics.push_back(dType);

      gridlock::core::MpiQueueDiagnostic diag;
      diag.kind = gridlock::core::MpiQueueDiagnosticKind::TagMismatch;
      diag.rank = 1; diag.peer = 0; diag.expectedTag = 101; diag.actualTag = 100;
      diag.callsiteFile = QStringLiteral("halo_exchange.cpp"); diag.callsiteLine = 54;
      diag.status = QStringLiteral("TAG MISMATCH");
      diag.summary = QStringLiteral("Rank 1 posted MPI_Irecv(src=0, tag=101) while Rank 0 sent tag=100");
      snap.diagnostics.push_back(diag);
      mqW->updateSnapshot(snap);
      mpiDiag->setActiveSubView(MpiDiagnosticsWidget::DiagnosticsSubView::MessageQueues);
      if (!saveSpotlight(QStringLiteral("mpi_message_queue_inspector"), mpiDiag, 6)) return false;
    }
    if (mainVSplit && !savedVSizes.isEmpty()) {
      mainVSplit->setSizes(savedVSizes);
      QApplication::processEvents();
    }
  }

  // 5. Differential Grid (spotlight on Watch dock).
  if (auto* diffGrid = mw->differentialGrid()) {
    diffGrid->clearWatches();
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
      diffGrid->reloadStyle();
      QApplication::processEvents();
      if (!saveSpotlight(QStringLiteral("tutorial_differential_grid"), watchDock, 6)) return false;
    }
  }

  // 6. Register SIMD View (spotlight on RegisterViewDock).
  if (auto* regView = mw->registerView()) {
    regView->seedPreviewRegisters();
    if (auto* regDock = mw->findChild<QDockWidget*>(QStringLiteral("RegisterViewDock"))) {
      regDock->show(); regDock->raise();
      if (!saveSpotlight(QStringLiteral("tutorial_register_simd"), regDock, 6)) return false;
    }
  }
  if (auto* varDock = mw->findChild<QDockWidget*>(QStringLiteral("VariablesDock"))) {
    varDock->show(); varDock->raise();
  }

  // 7. Standalone 2x HiDPI tool dialogs.
  //    Array & Field Plotter: reproducible 1D multi-rank Line Graph directly from tutorial/ghost_cell_drift.cpp
  //    (-np 4, breakpoint at line 69 on step 2, Expr: domain.data()[0:8], Overlay Ranks: 0..3).
  {
    ArrayPlotDialog plotDlg(nullptr, mw);
    plotDlg.resize(1040, 620);
    // Compute exact 3-step 1D Jacobi heat-diffusion profiles matching tutorial/ghost_cell_drift.cpp (-np 4).
    constexpr int kRanks = 4;
    constexpr int kCells = 8;
    std::array<QVector<double>, kRanks> prevDomains;
    std::array<QVector<double>, kRanks> domains;
    for (int r = 0; r < kRanks; ++r) domains[r] = QVector<double>(kCells, 100.0 + static_cast<double>(r) * 10.0);
    for (int step = 0; step < 3; ++step) {
      prevDomains = domains;
      std::array<QVector<double>, kRanks> nextDomains = domains;
      for (int r = 0; r < kRanks; ++r) {
        const double leftGhost = domains[(r - 1 + kRanks) % kRanks].constLast();
        const double rightGhost = domains[(r + 1) % kRanks].constFirst();
        for (int i = 0; i < kCells; ++i) {
          const double l = (i == 0) ? leftGhost : domains[r][i - 1];
          const double rt = (i + 1 == kCells) ? rightGhost : domains[r][i + 1];
          nextDomains[r][i] = 0.25 * l + 0.50 * domains[r][i] + 0.25 * rt;
        }
      }
      domains = nextDomains;
    }
    plotDlg.setExpression(QStringLiteral("domain.data()[0:8]"));
    plotDlg.setElementType(ArrayPlotDialog::ElementType::Float64);
    plotDlg.setPlotMode(ArrayPlotDialog::PlotMode::Line1D);
    plotDlg.setFocusedRank(0);
    plotDlg.setOverlayRanksEnabled(true);
    plotDlg.setRankSubsetSpec(QStringLiteral("0..3"));
    plotDlg.setSamples(prevDomains[0], 1, kCells);
    plotDlg.setSamples(domains[0], 1, kCells);
    for (int r = 0; r < kRanks; ++r) plotDlg.setRankOverlaySamples(r, domains[r]);
    plotDlg.show();
    if (auto* exprEd = plotDlg.findChild<QLineEdit*>(QStringLiteral("arrayPlotExprEdit"))) exprEd->deselect();
    QApplication::processEvents();
    if (!frameStandaloneDialogHiDpi(plotDlg.grab(), canvasBg, accent, isDark, 1800)
             .save(outPath(QStringLiteral("v087_array_plotter_1d_2d")), "PNG", 88)) return false;
    plotDlg.close();
  }
  {
    CheckpointDialog cpDlg(nullptr, mw);
    cpDlg.resize(820, 500);
    cpDlg.show(); QApplication::processEvents();
    if (!frameStandaloneDialogHiDpi(cpDlg.grab(), canvasBg, accent, isDark, 1600)
             .save(outPath(QStringLiteral("v087_cow_checkpoints")), "PNG", 88)) return false;
    cpDlg.close();
  }
  {
    ProgrammerCalculatorDialog calcDlg(mw);
    calcDlg.setWordWidth(64);
    calcDlg.setValue(0xDEADBEEF00401120ULL);
    calcDlg.resize(760, 600);
    calcDlg.show(); QApplication::processEvents();
    if (!frameStandaloneDialogHiDpi(calcDlg.grab(), canvasBg, accent, isDark, 1520)
             .save(outPath(QStringLiteral("v087_programmer_calculator")), "PNG", 88)) return false;
    calcDlg.close();
  }
  {
    SignalCatchpointDialog sigDlg(nullptr, mw);
    sigDlg.resize(840, 540);
    sigDlg.show(); QApplication::processEvents();
    if (!frameStandaloneDialogHiDpi(sigDlg.grab(), canvasBg, accent, isDark, 1600)
             .save(outPath(QStringLiteral("v087_signals_and_catchpoints")), "PNG", 88)) return false;
    sigDlg.close();
  }
  {
    gridlock::ui::dialogs::ProjectWizard wiz;
    wiz.resize(1040, 760);
    if (auto* baseEdit = wiz.findChild<QLineEdit*>(QStringLiteral("wizardBaseLocationEdit"))) baseEdit->setText(QStringLiteral("/workspace/hpc"));
    if (auto* nameEdit = wiz.findChild<QLineEdit*>(QStringLiteral("wizardProjectNameEdit"))) nameEdit->setText(QStringLiteral("heat_solver_2d"));
    wiz.show(); QApplication::processEvents();
    if (auto* nameEdit = wiz.findChild<QLineEdit*>(QStringLiteral("wizardProjectNameEdit"))) nameEdit->deselect();
    QApplication::processEvents();
    if (!frameStandaloneDialogHiDpi(wiz.grab(), canvasBg, accent, isDark, 1800)
             .save(outPath(QStringLiteral("new_project_dialog")), "PNG", 88)) return false;
    wiz.close();
  }

  // 8. DWARF Struct Layout & Typed MemView Overlay.
  {
    using namespace gridlock::core::hpc;
    StructFieldLayout f0; f0.name = QStringLiteral("tag"); f0.typeName = QStringLiteral("uint8_t"); f0.byteOffset = 0; f0.byteSize = 1; f0.alignment = 1;
    StructFieldLayout f1; f1.name = QStringLiteral("energy"); f1.typeName = QStringLiteral("double"); f1.byteOffset = 8; f1.byteSize = 8; f1.alignment = 8;
    StructFieldLayout f2; f2.name = QStringLiteral("payload"); f2.typeName = QStringLiteral("char[46]"); f2.byteOffset = 16; f2.byteSize = 46; f2.alignment = 1;
    StructFieldLayout f3; f3.name = QStringLiteral("velocity"); f3.typeName = QStringLiteral("double"); f3.byteOffset = 62; f3.byteSize = 8; f3.alignment = 2;
    const auto report = DwarfStructLayoutAnalyzer::analyzeFromFields(QStringLiteral("HaloParticle"), {f0, f1, f2, f3}, 72);

    StructLayoutDialog slDlg(mw);
    slDlg.resize(980, 620);
    slDlg.displayReport(report);
    slDlg.show(); QApplication::processEvents();
    if (!frameStandaloneDialogHiDpi(slDlg.grab(), canvasBg, accent, isDark, 1800)
             .save(outPath(QStringLiteral("dwarf_struct_layout_inspector")), "PNG", 88)) return false;
    slDlg.close();

    if (auto* memView = mw->memView()) {
      mw->selectBottomToolGroup(QStringLiteral("Debug"));
      if (auto* tabs = mw->findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"))) tabs->setCurrentWidget(memView);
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
      if (auto* addrEd = memView->findChild<QLineEdit*>()) addrEd->setText(QStringLiteral("(Particle*)0x00404000"));
      if (!saveSpotlight(QStringLiteral("memview_typed_struct_overlay"), memView, 6)) return false;
      memView->clearTypedStructOverlay();
    }
  }

  // 9. Merged Parallel Stack Tree (clean rank-range badges, zero ASCII hash bars, unclipped columns).
  if (auto* csDock = mw->callStackDockWidget()) {
    if (auto* rack = mw->serverRackView()) rack->selectRank(0);
    if (auto* varDock = mw->variablesDockWidget()) {
      if (auto* scopeCombo = varDock->findChild<QComboBox*>()) scopeCombo->setCurrentIndex(0);
      if (auto* varDockW = mw->findChild<QDockWidget*>(QStringLiteral("VariablesDock"))) {
        varDockW->show(); varDockW->raise();
      }
    }
    const QVector<StackFrameEntry> barrierStack = {
        makeDemoFrame(0, QStringLiteral("MPI_Barrier"), QStringLiteral("tutorial/deadlock_ring.cpp"), 48, 0x401200ULL),
        makeDemoFrame(1, QStringLiteral("main"), QStringLiteral("tutorial/deadlock_ring.cpp"), 24, 0x401000ULL)};
    const QVector<StackFrameEntry> stragglerStack = {
        makeDemoFrame(0, QStringLiteral("compute_flux"), QStringLiteral("tutorial/deadlock_ring.cpp"), 34, 0x401100ULL),
        makeDemoFrame(1, QStringLiteral("main"), QStringLiteral("tutorial/deadlock_ring.cpp"), 24, 0x401000ULL)};
    csDock->updateParallelRankStack(0, barrierStack);
    csDock->updateParallelRankStack(1, barrierStack);
    csDock->updateParallelRankStack(2, barrierStack);
    csDock->updateParallelRankStack(3, stragglerStack);
    csDock->setMergedMode(true);
    if (auto* dockW = mw->findChild<QDockWidget*>(QStringLiteral("CallStackDock"))) {
      dockW->show(); dockW->raise();
      const int prevW = dockW->width();
      mw->resizeDocks({dockW}, {468}, Qt::Horizontal);
      QApplication::processEvents();
      if (auto* tree = csDock->mergedTreeWidget()) {
        tree->resizeColumnToContents(0);
        tree->resizeColumnToContents(1);
        tree->setColumnWidth(0, (std::max)(tree->columnWidth(0) + 12, 120));
        tree->setColumnWidth(1, (std::max)(tree->columnWidth(1) + 12, 124));
      }
      QApplication::processEvents();
      if (!saveSpotlight(QStringLiteral("merged_parallel_stack_tree"), dockW, 6)) return false;
      mw->resizeDocks({dockW}, {(std::max)(prevW, 310)}, Qt::Horizontal);
    }
    csDock->setMergedMode(false);
  }

  // 10. OpenMP OMPD Inspector (nested teams, multi-scope ICVs, barrier straggler, task depend DAG, CPU/NUMA pinning).
  {
    using namespace gridlock::core::hpc;
    const QByteArray mockOmpdJson = R"JSON({
      "api_version": 201811, "status": "libompd active",
      "icvs": [
        {"scope": "global", "name": "max-active-levels-var", "value": 2, "entity_label": "Global"},
        {"scope": "global", "name": "bind-var", "value": "spread", "entity_label": "Global"}
      ],
      "regions": [{"id": 1, "name": "stencil_omp._omp_fn.0", "location": "stencil_omp.f90:42",
        "teams": [{
          "team_id": 7, "parallel_level": 1, "region_name": "stencil_omp._omp_fn.0", "location": "stencil_omp.f90:42",
          "icvs": [
            {"name": "nthreads-var", "value": "4,2"},
            {"name": "run-sched-var", "value": "guided,16"}
          ],
          "threads": [
            {"debugger_tid": 1, "os_tid": 3001, "omp_thread_num": 0, "is_master": true, "barrier": "explicit barrier", "function": "stencil_omp._omp_fn.0", "file": "/src/stencil_omp.f90", "line": 58, "address": "0x401200"},
            {"debugger_tid": 2, "os_tid": 3002, "omp_thread_num": 1, "is_master": false, "barrier": "explicit barrier", "function": "stencil_omp._omp_fn.0", "file": "/src/stencil_omp.f90", "line": 58, "address": "0x401200"},
            {"debugger_tid": 3, "os_tid": 3003, "omp_thread_num": 2, "is_master": false, "barrier": "", "function": "update_halo_tile", "file": "/src/stencil_omp.f90", "line": 51, "address": "0x401180"}
          ],
          "nested_teams": [{
            "team_id": 12, "parallel_level": 2, "region_name": "subtile_kernel._omp_fn.1", "location": "stencil_omp.f90:72",
            "icvs": [{"name": "bind-var", "value": "close"}],
            "threads": [
              {"debugger_tid": 4, "os_tid": 3004, "omp_thread_num": 0, "is_master": true, "barrier": "", "function": "subtile_kernel._omp_fn.1", "file": "/src/stencil_omp.f90", "line": 78, "address": "0x401320",
               "icvs": [{"name": "place-partition-var", "value": "{0:4}"}]}
            ]
          }]
        }]}],
      "tasks": [
        {"task_id": 10, "omp_thread_num": 0, "team_id": 7, "state": "executing", "label": "produce_halo", "tied": true, "final": false,
         "depends": [{"kind": "out", "address": "0x70010000", "expr": "halo[0]"}],
         "icvs": [{"name": "dyn-var", "value": false}],
         "creation_backtrace": [{"function": "enqueue_tiles", "file": "/src/tiles.cpp", "line": 74, "address": "0x4023d0"}]},
        {"task_id": 11, "parent_task_id": 10, "omp_thread_num": 1, "team_id": 7, "state": "suspended", "label": "update_tile", "untied": true, "final": false,
         "depends": [{"kind": "in", "address": "0x70010000", "expr": "halo[0]", "satisfied": false},
                     {"kind": "out", "address": "0x70020000", "expr": "flux[0]", "satisfied": false}],
         "creation_backtrace": [{"function": "enqueue_tiles", "file": "/src/tiles.cpp", "line": 77, "address": "0x402400"}]},
        {"task_id": 12, "parent_task_id": 10, "omp_thread_num": -1, "team_id": 7, "state": "queued", "label": "reduce_err", "tied": true, "final": true,
         "depends": [{"kind": "inout", "address": "0x70020000", "expr": "flux[0]", "satisfied": false}]}
      ]
    })JSON";
    const auto snap = OmpdInspector::parseStructuredOmpdJson(mockOmpdJson, true);
    NumaTopology demoTopo;
    demoTopo.nodeCount = 2;
    demoTopo.totalLogicalCpus = 8;
    for (int c = 0; c < 4; ++c) { demoTopo.cpuToNode.insert(c, 0); demoTopo.onlineCpus.append(c); }
    for (int c = 4; c < 8; ++c) { demoTopo.cpuToNode.insert(c, 1); demoTopo.onlineCpus.append(c); }
    auto mkAff = [](int dbgTid, qint64 osTid, int ompNum, int cpu, const QVector<int>& allowed) {
      ThreadAffinityInfo info;
      info.debuggerThreadId = dbgTid; info.osTid = osTid; info.ompThreadNum = ompNum;
      info.activeCpu = cpu; info.allowedCpus = allowed;
      return info;
    };
    QHash<qint64, int> prevCpu;
    prevCpu.insert(3003, 1);
    const AffinityReport demoAff = ThreadAffinityProbe::analyzeAffinity(
        {mkAff(1, 3001, 0, 0, {0}), mkAff(2, 3002, 1, 2, {2}),
         mkAff(3, 3003, 2, 5, {0, 1, 2, 3, 4, 5, 6, 7}), mkAff(4, 3004, 0, 2, {2})},
        demoTopo, prevCpu);
    const QString ompSrc = QDir::current().exists(QStringLiteral("tutorial/stencil_omp.f90"))
                               ? QDir::current().filePath(QStringLiteral("tutorial/stencil_omp.f90"))
                               : QDir(QStringLiteral("..")).filePath(QStringLiteral("tutorial/stencil_omp.f90"));
    if (auto* tabMgr = mw->editorTabManager(); tabMgr && QFileInfo::exists(ompSrc)) {
      tabMgr->clearAllTabs();
      if (auto* sv = tabMgr->openFile(ompSrc)) {
        sv->toggleBreakpoint(51); sv->highlightExecutionLine(51);
        sv->setCursorPosition(51, 0); sv->centerCursor();
      }
    }
    if (auto* csDock = mw->callStackDockWidget()) {
      csDock->setStackFrames({
          makeDemoFrame(0, QStringLiteral("stencil_omp._omp_fn.0"), QStringLiteral("tutorial/stencil_omp.f90"), 51, 0x401200ULL),
          makeDemoFrame(1, QStringLiteral("gomp_thread_start"), QStringLiteral("team.c"), 129, 0x7f00c0ULL),
          makeDemoFrame(2, QStringLiteral("GOMP_parallel"), QStringLiteral("parallel.c"), 170, 0x7f0100ULL),
          makeDemoFrame(3, QStringLiteral("__kmpc_fork_call"), QStringLiteral("kmp_csupport.cpp"), 312, 0x7f0200ULL),
          makeDemoFrame(4, QStringLiteral("stencil_omp"), QStringLiteral("tutorial/stencil_omp.f90"), 20, 0x401000ULL)}, 0);
      csDock->setCollapseOpenMpRuntimeFrames(true);
    }
    if (auto* ompUi = mw->openMpInspectorWidget()) {
      using gridlock::core::hpc::OmpLockKind;
      using gridlock::core::hpc::OmpLockRecord;
      OmpLockRecord lkA;
      lkA.lockId = QStringLiteral("0x7f1000"); lkA.displayName = QStringLiteral("omp_lock_t halo_lock");
      lkA.kind = OmpLockKind::Lock; lkA.ownerThreadId = 1; lkA.waitingThreadIds = {2};
      OmpLockRecord lkB;
      lkB.lockId = QStringLiteral("0x7f1040"); lkB.displayName = QStringLiteral("omp_lock_t flux_lock");
      lkB.kind = OmpLockKind::Lock; lkB.ownerThreadId = 2; lkB.waitingThreadIds = {1};
      ompUi->displaySnapshot(snap);
      ompUi->setAffinityReport(demoAff);
      ompUi->setOpenMpLocks({lkA, lkB});
      if (auto* tabs = ompUi->tabWidget()) tabs->setCurrentIndex(0);
    }
    if (auto* bottomContainer = mw->findChild<QWidget*>(QStringLiteral("bottomDockContainer"))) {
      mw->openOpenMpInspector();
      if (auto* mainVertSplitter = mw->findChild<QSplitter*>(QStringLiteral("MainVerticalSplitter"));
          mainVertSplitter && mainVertSplitter->count() >= 2) {
        mainVertSplitter->setSizes({480, 380});
      }
      QApplication::processEvents();
      if (!saveSpotlight(QStringLiteral("openmp-inspector"), bottomContainer, 6)) return false;
      if (!saveSpotlight(QStringLiteral("openmp_ompd_inspector"), bottomContainer, 6)) return false;
      mw->selectBottomToolGroup(QStringLiteral("Debug"));
    }
    if (auto* tabMgr = mw->editorTabManager(); tabMgr && !deadlockSrc.isEmpty()) {
      tabMgr->clearAllTabs();
      tabMgr->openFile(deadlockSrc);
      if (auto* sv = mw->sourceCodeView()) {
        if (!sv->hasBreakpoint(18)) sv->toggleBreakpoint(18);
        sv->setConditionalBreakpoint(bpLine, QStringLiteral("rank == 0"));
        sv->highlightExecutionLine(bpLine); sv->setCursorPosition(bpLine, 0); sv->centerCursor();
      }
    }
  }

  // 11. Memory Profiler & Pointer Graph (standalone 2x HiDPI).
  {
    MemoryProfilerWidget profWidget(nullptr);
    profWidget.resize(1280, 800);
    profWidget.reloadStyle();
    profWidget.refreshForPid(QCoreApplication::applicationPid());
    profWidget.show();
    QElapsedTimer pt; pt.start();
    while (pt.elapsed() < 450) QApplication::processEvents(QEventLoop::AllEvents, 20);
    if (!frameStandaloneDialogHiDpi(profWidget.grab(), canvasBg, accent, isDark, 2000)
             .save(outPath(QStringLiteral("memory_profiler")), "PNG", 88)) return false;
  }
  {
    using F = PointerGraphDialog::StructFieldEntry;
    PointerGraphDialog pgDlg(nullptr, mw);
    pgDlg.resize(1280, 800);
    pgDlg.upsertStructNode("sim", "SimConfig", "0x7fff1000", {F{"rank", "0", "int"}, F{"domain", "0x7fff2000", "MeshDomain*"}, F{"ring_head", "0x7fff3000", "RankRingNode*"}});
    pgDlg.upsertStructNode("domain", "MeshDomain", "0x7fff2000", {F{"nx", "256", "int"}, F{"ny", "256", "int"}, F{"root_field", "0x7fff4000", "FieldNode*"}}, "sim", "domain");
    pgDlg.upsertStructNode("ring_head", "RankRingNode", "0x7fff3000", {F{"rank_id", "0", "int"}, F{"next", "0x7fff3100", "RankRingNode*"}}, "sim", "ring_head");
    pgDlg.upsertStructNode("ring_peer", "RankRingNode", "0x7fff3100", {F{"rank_id", "1", "int"}, F{"next", "0x7fff3000", "RankRingNode*"}}, "ring_head", "next");
    pgDlg.upsertStructNode("root_field", "FieldNode", "0x7fff4000", {F{"norm_l2", "1.41421", "double"}, F{"size", "65536", "size_t"}}, "domain", "root_field");
    pgDlg.connectPointerField("sim", "domain", "0x7fff2000");
    pgDlg.connectPointerField("sim", "ring_head", "0x7fff3000");
    pgDlg.connectPointerField("domain", "root_field", "0x7fff4000");
    pgDlg.connectPointerField("ring_head", "next", "0x7fff3100");
    pgDlg.connectPointerField("ring_peer", "next", "0x7fff3000");
    pgDlg.autoLayoutNodes();
    pgDlg.show(); QApplication::processEvents();
    if (!frameStandaloneDialogHiDpi(pgDlg.grab(), canvasBg, accent, isDark, 2000)
             .save(outPath(QStringLiteral("pointer_graph")), "PNG", 88)) return false;
  }

  return true;
}

}  // namespace gridlock::ui::doc_capture
