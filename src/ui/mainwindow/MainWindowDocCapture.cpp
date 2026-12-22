/**
 * @file MainWindowDocCapture.cpp
 * @brief Offscreen ultra-HiDPI Light & Dark documentation screenshot generator (`GRIDLOCK_UPDATE_SCREENSHOTS=1`).
 *
 * Renders paired `-dark.png` (`gridlock_slate`) and `-light.png` (`one_light`) feature screenshots
 * with spotlight aura highlights and zoomed Retina crops, plus named theme previews, into `docs/screenshots/`.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"
#include "../../core/utils/SearchEverywhereEngine.hpp"
#include "MainWindowDocCaptureDialogs.hpp"
#include "MainWindowDocCaptureHelpers.hpp"
#include "MainWindowDocCapturePrefs.hpp"
#include "MainWindowDocCaptureV17.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <tuple>
#include <utility>
#include <vector>

#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTabWidget>
#include <QTextBrowser>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>

#include "../../core/execution_control/ActionPipeline.hpp"
#include "../../core/execution_control/TimepointTracker.hpp"
#include "../../core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "../../core/hpc/analysis/MpiCollectiveAnalyzer.hpp"
#include "../../core/hpc/analysis/MpiQueueAnalyzer.hpp"
#include "../../core/hpc/dwarf/DwarfStructLayoutAnalyzer.hpp"
#include "../../core/hpc/openmp/OmpdInspector.hpp"
#include "../../core/mpi/MpiCommunicatorRegistry.hpp"
#include "../../core/lsp/ClangdLspClient.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../../core/models/VariableTreeModel.hpp"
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
#include "../dialogs/project/ProjectWizard.hpp"
#include "../dialogs/search/CommandPaletteDialog.hpp"
#include "../docks/BreakpointsDockWidget.hpp"
#include "../docks/BuildDiagnosticsDockWidget.hpp"
#include "../docks/CallStackDockWidget.hpp"
#include "../docks/ExecutionControlDock.hpp"
#include "../docks/FindInFilesDockWidget.hpp"
#include "../docks/VariablesDockWidget.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/memory/MemoryProfilerWidget.hpp"
#include "../views/memory/RegisterView.hpp"
#include "../views/mpi/ServerRackView.hpp"
#include "../widgets/OpenMpInspectorWidget.hpp"
#include "../widgets/ReferenceManualWidget.hpp"
#include "../widgets/console/GdbConsoleWidget.hpp"
#include "../widgets/console/HpcConsoleWidget.hpp"
#include "../widgets/mpi/CollectiveAlignmentWidget.hpp"
#include "../widgets/mpi/DifferentialGrid.hpp"
#include "../widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../widgets/mpi/MpiMessageQueueWidget.hpp"

namespace gridlock::ui {

namespace {

using doc_capture::clearAllEditorDiagnostics;
using doc_capture::compositeCenteredDialogSpotlight;
using doc_capture::compositeDialogSpotlight;
using doc_capture::frameStandaloneDialogHiDpi;
using doc_capture::renderSpotlightOverlay;
using doc_capture::renderZoomedCrop;
using doc_capture::sampleMpiRingDisassembly;
using doc_capture::widgetRectInWindow;

StackFrameEntry mkFrame(int lvl, const QString& fn, const QString& file, int line, uint64_t addr) {
  StackFrameEntry f;
  f.level = lvl;
  f.function = fn;
  f.file = file;
  f.line = line;
  f.address = addr;
  return f;
}

void seedRichWorkstationState(MainWindow* mw, const QString& deadlockSrc, int& outBpLine, QString& outBpLineText) {
  mw->selectTargetByName(QStringLiteral("deadlock_ring"));
  mw->loadPreviewFixture();
  if (auto* rack = mw->serverRackView()) rack->selectRank(0);
  if (auto* varDock = mw->variablesDockWidget()) {
    if (auto* scopeCombo = varDock->findChild<QComboBox*>()) scopeCombo->setCurrentIndex(0);
    if (auto* varModel = varDock->findChild<gridlock::VariableTreeModel*>()) {
      varModel->clearAssemblyInspectionGroup();
      auto mkVar = [](const char* n, const char* v, const char* t) {
        return QJsonObject{{QStringLiteral("name"), QLatin1String(n)},
                           {QStringLiteral("value"), QLatin1String(v)},
                           {QStringLiteral("type"), QLatin1String(t)}};
      };
      varModel->onLocalsUpdated(
          0, 0,
          QJsonArray{mkVar("mpi_rank", "0", "int"), mkVar("world_size", "8", "int"),
                     mkVar("argc", "1", "int"), mkVar("argv", "0x7fffffffe5a8", "char **"),
                     mkVar("data[0].id", "0", "int"), mkVar("data[0].coords.x", "0.0f", "float"),
                     mkVar("data[0].coords.y", "1.25f", "float"),
                     mkVar("send_buf", "0x00404040", "double *"),
                     mkVar("recv_buf", "0x00404140", "double *"), mkVar("tag", "100", "int"),
                     mkVar("comm", "MPI_COMM_WORLD", "MPI_Comm")});
    }
  }
  if (auto* tabMgr = mw->editorTabManager(); tabMgr && !deadlockSrc.isEmpty()) {
    tabMgr->clearAllTabs();
    tabMgr->openFile(deadlockSrc);
  }
  QApplication::processEvents();
  clearAllEditorDiagnostics(mw);

  outBpLine = 34;
  outBpLineText = QStringLiteral("MPI_Send(send_buf.data(), static_cast<int>(send_buf.size()), MPI_INT,");
  if (auto* sv = mw->sourceCodeView()) {
    const QStringList srcLines = sv->toPlainText().split(QLatin1Char('\n'));
    for (int i = 0; i < srcLines.size(); ++i) {
      if (srcLines[i].contains(QStringLiteral("MPI_Send("))) {
        outBpLine = i + 1;
        outBpLineText = srcLines[i].trimmed();
        break;
      }
    }
    if (!sv->hasBreakpoint(18)) sv->toggleBreakpoint(18);
    sv->setConditionalBreakpoint(outBpLine, QStringLiteral("rank == 0"));
    sv->highlightExecutionLine(outBpLine);
    sv->setInlineVariableValues({
        {QStringLiteral("rank"), QStringLiteral("0")},
        {QStringLiteral("size"), QStringLiteral("8")},
        {QStringLiteral("next_rank"), QStringLiteral("1")},
        {QStringLiteral("prev_rank"), QStringLiteral("7")},
        {QStringLiteral("tag"), QStringLiteral("100")}});
    sv->setCursorPosition(outBpLine, 0);
    sv->centerCursor();
  }

  // Populate rich x86-64 disassembly + CFG + Decompiler (replacing zero-padded ELF preview bytes).
  if (auto* disasm = mw->disassemblyView()) {
    disasm->updateDisassembly(sampleMpiRingDisassembly());
    QHash<int, uint64_t> pcs{{0, 0x00401183ULL}, {1, 0x00401169ULL}};
    for (int r = 2; r < 8; ++r) pcs.insert(r, 0x00401169ULL);
    disasm->setRankAddresses(pcs);
    disasm->seekToAddress(0x00401183ULL);
  }

  // Populate Call Stack & Breakpoints docks so right-side panels are always live.
  if (auto* csDock = mw->callStackDockWidget()) {
    csDock->setMergedMode(false);
    csDock->setStackFrames({
        mkFrame(0, QStringLiteral("MPI_Send"), QStringLiteral("libmpi.so.40"), 0, 0x7ffff7b21410ULL),
        mkFrame(1, QStringLiteral("main"), QStringLiteral("tutorial/deadlock_ring.cpp"), outBpLine, 0x00401183ULL),
        mkFrame(2, QStringLiteral("__libc_start_main"), QStringLiteral("libc.so.6"), 0, 0x7ffff7829d90ULL)}, 1);
  }
  if (auto* bpDock = mw->breakpointsDockWidget()) {
    core::BreakpointConfig bp1;
    bp1.file = deadlockSrc.isEmpty() ? QStringLiteral("tutorial/deadlock_ring.cpp") : deadlockSrc;
    bp1.line = 18;
    bp1.enabled = true;
    core::BreakpointConfig bp2 = bp1;
    bp2.line = outBpLine;
    bp2.condition = QStringLiteral("rank == 0");
    bp2.rankFilter = 0;
    core::BreakpointConfig symBp;
    symBp.symbol = QStringLiteral("MPI_Send");
    symBp.enabled = true;
    bpDock->setLineBreakpoints({bp1, bp2});
    bpDock->setSymbolicBreakpoints({symBp});
  }
  if (auto* gdb = mw->gdbConsoleWidget()) {
    gdb->resetRanks(8);
    gdb->appendGdbInput(0, QStringLiteral("bt 3"));
    gdb->appendGdbOutput(0, QStringLiteral("#0  MPI_Send () from /usr/lib64/openmpi/lib/libmpi.so.40\n"
                                           "#1  0x00401183 in main (argc=1, argv=0x7fffffffe5a8) at deadlock_ring.cpp:34\n"));
    gdb->appendGdbInput(-1, QStringLiteral("print {rank, next_rank, tag}"));
    gdb->appendGdbOutput(0, QStringLiteral("$1 = {0, 1, 100}\n"));
    gdb->appendGdbOutput(1, QStringLiteral("$1 = {1, 2, 100}\n"));
    gdb->appendGdbOutput(2, QStringLiteral("$1 = {2, 3, 100}\n"));
  }
  clearAllEditorDiagnostics(mw);
}

}  // namespace

/** @brief Captures ultra-HiDPI Dark & Light feature, tutorial, dialog, and theme PNGs into outputDir. */
bool MainWindow::captureDocumentationScreenshots(const QString& outputDir) {
  QDir dir(outputDir);
  if (!dir.exists() && !dir.mkpath(QStringLiteral("."))) return false;

  // Silence async clangd diagnostics during capture so zero spurious red LSP squiggles appear.
  // Keep Decompiler hidden whenever Source code is visible (Decompiler appears only in Binary perspective).
  QSignalBlocker lspSignalGuard(&core::ClangdLspClient::instance());
  const bool prevShowDecomp = core::ConfigManager::instance().showDecompilerWithSource();
  core::ConfigManager::instance().setShowDecompilerWithSource(false);
  struct CaptureStateGuard {
    bool prevDecomp;
    ~CaptureStateGuard() { core::ConfigManager::instance().setShowDecompilerWithSource(prevDecomp); }
  } stateGuard{prevShowDecomp};

  resize(1680, 1020);
  const QString deadlockSrc = resolveWorkspacePath(QStringLiteral("tutorial/deadlock_ring.cpp"));
  const QString inspSrc = resolveWorkspacePath(QStringLiteral("tutorial/inspection_demo.cpp"));
  show();
  QApplication::processEvents();

  int bpLine = 34;
  QString bpLineText;
  seedRichWorkstationState(this, deadlockSrc, bpLine, bpLineText);

  auto applyCleanWorkspace = [&]() {
    setWorkspacePerspective(QStringLiteral("Debug"));
    if (m_state->chrome.disassemblyView) {
      m_state->chrome.disassemblyView->setDecompilerPaneVisible(false, DisassemblyView::DecompilerModePolicy::ApplyDefaultMode);
      m_state->chrome.disassemblyView->setGraphMode(false);
      m_state->chrome.disassemblyView->updateDisassembly(sampleMpiRingDisassembly());
      m_state->chrome.disassemblyView->seekToAddress(0x00401183ULL);
    }
    if (m_state->chrome.serverRackView) m_state->chrome.serverRackView->selectRank(0);
    if (m_state->chrome.callStackDockWidget) {
      m_state->chrome.callStackDockWidget->setCollapseOpenMpRuntimeFrames(false);
      m_state->chrome.callStackDockWidget->setMergedMode(false);
      m_state->chrome.callStackDockWidget->setStackFrames({
          mkFrame(0, QStringLiteral("MPI_Send"), QStringLiteral("libmpi.so.40"), 0, 0x7ffff7b21410ULL),
          mkFrame(1, QStringLiteral("main"), QStringLiteral("tutorial/deadlock_ring.cpp"), bpLine, 0x00401183ULL),
          mkFrame(2, QStringLiteral("__libc_start_main"), QStringLiteral("libc.so.6"), 0, 0x7ffff7829d90ULL)}, 1);
    }
    if (m_state->chrome.variablesDockWidget) {
      if (auto* scopeCombo = m_state->chrome.variablesDockWidget->findChild<QComboBox*>()) scopeCombo->setCurrentIndex(0);
    }
    if (auto* varDock = findChild<QDockWidget*>(QStringLiteral("VariablesDock"))) {
      varDock->show(); varDock->raise();
    }
    if (auto* csDock = findChild<QDockWidget*>(QStringLiteral("CallStackDock"))) {
      csDock->show(); csDock->raise();
    }
    syncRankCountChrome(8);
    selectBottomToolGroup(QStringLiteral("Debug"));
    if (m_state->chrome.bottomTabs && m_state->chrome.memView) {
      m_state->chrome.memView->clearTypedStructOverlay();
      m_state->chrome.memView->setSourceModeLabel(QStringLiteral("LIVE RANK 0"));
      m_state->chrome.bottomTabs->setCurrentWidget(m_state->chrome.memView);
    }
    clearAllEditorDiagnostics(this);
    QApplication::processEvents();
  };

  // 1. Named Theme Previews (16 themes at native 2x HiDPI, no Playground, no LSP squiggles).
  applyCleanWorkspace();
  for (const auto& [presetId, fileName] : std::vector<std::pair<QString, QString>>{
           {QStringLiteral("dark_teal"), QStringLiteral("theme_obsidian_teal.png")},
           {QStringLiteral("tokyo_night"), QStringLiteral("theme_tokyo_night.png")},
           {QStringLiteral("catppuccin_mocha"), QStringLiteral("theme_catppuccin_mocha.png")},
           {QStringLiteral("gruvbox_dark"), QStringLiteral("theme_gruvbox_dark.png")},
           {QStringLiteral("one_dark"), QStringLiteral("theme_one_dark.png")},
           {QStringLiteral("miasma"), QStringLiteral("theme_miasma.png")},
           {QStringLiteral("bluloco_dark"), QStringLiteral("theme_bluloco_dark.png")},
           {QStringLiteral("bluloco_light"), QStringLiteral("theme_bluloco_light.png")},
           {QStringLiteral("adwaita_dark"), QStringLiteral("theme_adwaita_dark.png")},
           {QStringLiteral("adwaita_light"), QStringLiteral("theme_adwaita_light.png")},
           {QStringLiteral("tango_dark"), QStringLiteral("theme_tango_dark.png")},
           {QStringLiteral("daylight_light"), QStringLiteral("theme_daylight_light.png")},
           {QStringLiteral("solarized_light"), QStringLiteral("theme_solarized_light.png")},
           {QStringLiteral("catppuccin_latte"), QStringLiteral("theme_catppuccin_latte.png")},
           {QStringLiteral("one_light"), QStringLiteral("theme_one_light.png")},
           {QStringLiteral("gridlock_slate"), QStringLiteral("theme_gridlock_slate.png")}}) {
    core::managers::ThemeManager::instance().applyTheme(presetId, false);
    propagateThemeToAllWidgets();
    clearAllEditorDiagnostics(this);
    QApplication::processEvents();
    if (!grab().save(dir.filePath(fileName), "PNG", 88)) return false;
  }

  // 2. Paired Dark (`gridlock_slate`) and Light (`one_light`) capture pass for all 44 feature shots.
  const std::vector<std::pair<QString, QString>> themePairs = {
      {QStringLiteral("gridlock_slate"), QStringLiteral("-dark")},
      {QStringLiteral("one_light"), QStringLiteral("-light")},
  };

  for (const auto& [themeId, suffix] : themePairs) {
    core::managers::ThemeManager::instance().applyTheme(themeId, false);
    propagateThemeToAllWidgets();
    seedRichWorkstationState(this, deadlockSrc, bpLine, bpLineText);
    applyCleanWorkspace();

    const auto pal = core::managers::ThemeManager::activePalette();
    const QColor accent(pal.accentHex);
    const QColor canvasBg(pal.canvasHex);
    const bool isDark = pal.isDark;
    auto outPath = [&](const QString& base) { return dir.filePath(base + suffix + QStringLiteral(".png")); };
    auto saveFull = [&](const QString& base, bool clearDiags = true) -> bool {
      if (clearDiags) clearAllEditorDiagnostics(this);
      QApplication::processEvents();
      return grab().save(outPath(base), "PNG", 88);
    };
    auto saveSpotlight = [&](const QString& base, QWidget* target, int pad = 6, bool clearDiags = true) -> bool {
      if (clearDiags) clearAllEditorDiagnostics(this);
      QApplication::processEvents();
      const QPixmap full = grab();
      const QRect r = widgetRectInWindow(target, this, pad);
      return (r.isValid() ? renderSpotlightOverlay(full, r, accent, isDark) : full).save(outPath(base), "PNG", 88);
    };

    // Hero 1: Main Workspace Overview (Source + Disassembly + live Variables/Call Stack/Memory).
    if (!saveFull(QStringLiteral("workspace_overview"))) return false;
    if (isDark && !grab().save(dir.filePath(QStringLiteral("workspace_overview.png")), "PNG", 88)) return false;

    // Hero 2: SOURCE Perspective Split PieceTable Editor (Build default in bottom console).
    setWorkspacePerspective(QStringLiteral("Source"));
    if (m_state->chrome.bottomTabs && m_state->chrome.buildDiagnosticsDock) m_state->chrome.bottomTabs->setCurrentWidget(m_state->chrome.buildDiagnosticsDock);
    if (m_state->chrome.editorTabManager) {
      m_state->chrome.editorTabManager->splitEditor(Qt::Horizontal);
      if (!inspSrc.isEmpty()) m_state->chrome.editorTabManager->openFile(inspSrc);
      clearAllEditorDiagnostics(this);
      QApplication::processEvents();
      if (!saveFull(QStringLiteral("source_editor_workspace"))) return false;
      m_state->chrome.editorTabManager->closeSplit();
      if (!deadlockSrc.isEmpty()) m_state->chrome.editorTabManager->openFile(deadlockSrc);
    }

    // Hero 3: BINARY Perspective (2D CFG + Decompiler split).
    setWorkspacePerspective(QStringLiteral("Binary"));
    if (m_state->chrome.disassemblyView) {
      m_state->chrome.disassemblyView->updateDisassembly(sampleMpiRingDisassembly());
      m_state->chrome.disassemblyView->setSplitGraphDecompilerMode(true);
      m_state->chrome.disassemblyView->setGraphMinimapVisible(true);
      m_state->chrome.disassemblyView->seekToAddress(0x00401183ULL);
    }
    if (!saveFull(QStringLiteral("cfg_decompiler_split"))) return false;
    applyCleanWorkspace();

    // Execution Control Center + Universal Create Event Point Dialog.
    if (auto* ecc = executionControlDock()) {
      if (m_state->chrome.editorTabManager && !inspSrc.isEmpty()) {
        m_state->chrome.editorTabManager->openFile(inspSrc);
        if (auto* sv = sourceCodeView()) { sv->setCursorPosition(15, 0); sv->centerCursor(); }
      }
      auto& reg = core::execution::EventPointRegistry::instance();
      auto& hist = core::execution::HitHistoryStore::instance();
      auto& tracker = core::execution::TimepointTracker::instance();
      reg.clear(); hist.clear(); tracker.resetAll();
      tracker.setRegistry(&reg); tracker.setHitHistoryStore(&hist);

      core::execution::EventPointSpec bp;
      bp.type = core::execution::EventPointType::SourceBreakpoint;
      bp.file = deadlockSrc.isEmpty() ? QStringLiteral("tutorial/deadlock_ring.cpp") : deadlockSrc;
      bp.line = bpLine;
      bp.condition = QStringLiteral("rank == 0 && iter > 10");
      bp.hitCount = 12;
      bp.actions = {core::execution::EventAction::logMessage(QStringLiteral("Rank {rank} send")),
                    core::execution::EventAction::suspend()};
      (void)reg.addEventPoint(bp);

      core::execution::EventPointSpec tp;
      tp.type = core::execution::EventPointType::Timepoint;
      tp.file = inspSrc.isEmpty() ? QStringLiteral("tutorial/inspection_demo.cpp") : inspSrc;
      tp.line = 15; tp.endFile = tp.file; tp.endLine = 22;
      tp.enabled = true; tp.showInlineLens = true; tp.groupName = QStringLiteral("Timepoints");
      const uint64_t tpId = reg.addEventPoint(tp);
      const auto baseT0 = core::execution::TimepointTracker::Clock::now();
      const std::pair<int, int> samplesUs[] = {{0, 42}, {1, 48}, {2, 55}, {0, 44}, {1, 50}, {2, 57}};
      for (int i = 0; i < 6; ++i) {
        const auto tStart = baseT0 + std::chrono::milliseconds(i * 5);
        tracker.recordStartHit(tpId, samplesUs[i].first, tStart);
        (void)tracker.recordEndHit(tpId, samplesUs[i].first, tStart + std::chrono::microseconds(samplesUs[i].second));
      }
      openExecutionControlCenter();
      ecc->setBackendAndRankSummary(core::execution::DebuggerBackendKind::GdbMi3, 4);
      (void)ecc->openTimingMetricsForEventPoint(tpId);
      ecc->resize(980, 740);
      if (auto* tbl = ecc->eventPointsTable()) tbl->setMinimumHeight(74);
      clearAllEditorDiagnostics(this);
      QApplication::processEvents();
      if (ecc->isFloating()) {
        const QPixmap shot = compositeCenteredDialogSpotlight(grab(), ecc->grab(), accent, isDark);
        if (!shot.save(outPath(QStringLiteral("execution_control_center")), "PNG", 88)) return false;
      } else if (!saveSpotlight(QStringLiteral("execution_control_center"), ecc, 6)) {
        return false;
      }
      ecc->hide();
      if (m_state->chrome.editorTabManager && !deadlockSrc.isEmpty()) m_state->chrome.editorTabManager->openFile(deadlockSrc);

      EventPointEditorDialog epDlg(&reg, nullptr, this);
      epDlg.setTargetInputText(QStringLiteral("tutorial/deadlock_ring.cpp:34"));
      epDlg.setConditionText(QStringLiteral("rank == 0 && iter > 10"));
      epDlg.adjustSize();
      epDlg.resize((std::max)(760, epDlg.width()), epDlg.height());
      epDlg.show();
      QApplication::processEvents();
      if (!frameStandaloneDialogHiDpi(epDlg.grab(), canvasBg, accent, isDark, 1520)
               .save(outPath(QStringLiteral("create_event_point_dialog")), "PNG", 88)) return false;
      epDlg.close();
    }

    // Conditional Breakpoint Popover (zoomed Retina crop with spotlight aura).
    {
      ConditionalBreakpointDialog popDlg(QStringLiteral("rank == 0"), this);
      popDlg.setTargetLineContext(bpLine, bpLineText);
      popDlg.adjustSize();
      QPoint anchorPos(290, 260);
      if (auto* sv = sourceCodeView()) {
        sv->setCursorPosition(bpLine, 0); sv->centerCursor();
        clearAllEditorDiagnostics(this);
        QApplication::processEvents();
        anchorPos = sv->mapTo(this, QPoint(36, sv->lineCursorRect(bpLine).bottom() + 4));
      }
      const QPixmap popPix = popDlg.grab();
      const QPixmap base = compositeDialogSpotlight(grab(), popPix, accent, isDark, anchorPos);
      const QRect popRect(anchorPos, popPix.deviceIndependentSize().toSize());
      const QPixmap zoomed = renderZoomedCrop(base, popRect, accent, isDark, 160, 120, 1800, false);
      if (!zoomed.save(outPath(QStringLiteral("breakpoint_popover")), "PNG", 88)) return false;
    }

    // LSP Autocomplete Popup (zoomed Retina crop inside SourceCodeView).
    {
      LspCompletionPopup popup;
      popup.setItems({
          {QStringLiteral("MPI_Comm_rank"), QStringLiteral("MPI_Comm_rank"), QStringLiteral("Function"), QStringLiteral("int (MPI_Comm comm, int *rank)"), {}, std::nullopt},
          {QStringLiteral("MPI_Allreduce"), QStringLiteral("MPI_Allreduce"), QStringLiteral("Function"), QStringLiteral("int (const void *sendbuf, void *recvbuf, ...)"), {}, std::nullopt},
          {QStringLiteral("MPI_Send"), QStringLiteral("MPI_Send"), QStringLiteral("Function"), QStringLiteral("int (const void *buf, int count, MPI_Datatype, ...)"), {}, std::nullopt},
          {QStringLiteral("MPI_Recv"), QStringLiteral("MPI_Recv"), QStringLiteral("Function"), QStringLiteral("int (void *buf, int count, MPI_Datatype, ...)"), {}, std::nullopt},
          {QStringLiteral("std::vector"), QStringLiteral("std::vector"), QStringLiteral("Class"), QStringLiteral("template<class T, class Allocator>"), {}, std::nullopt},
          {QStringLiteral("send_buf"), QStringLiteral("send_buf"), QStringLiteral("Variable"), QStringLiteral("std::vector<int>"), {}, std::nullopt},
      });
      popup.show();
      QApplication::processEvents();
      QPoint anchorPos(340, 310);
      if (auto* sv = sourceCodeView()) {
        anchorPos = sv->mapTo(this, QPoint(110, sv->lineCursorRect(bpLine).bottom() + 4));
      }
      const QPixmap popPix = popup.grab();
      const QPixmap base = compositeDialogSpotlight(grab(), popPix, accent, isDark, anchorPos);
      const QRect popRect(anchorPos, popPix.deviceIndependentSize().toSize());
      const QPixmap zoomed = renderZoomedCrop(base, popRect, accent, isDark, 180, 130, 1800, false);
      popup.close();
      if (!zoomed.save(outPath(QStringLiteral("lsp_autocomplete_popup")), "PNG", 88)) return false;
    }

    // Bottom Tool Rail (Debug mode) + GDB/MI Console.
    selectBottomToolGroup(QStringLiteral("Debug"));
    if (auto* rail = findChild<QWidget*>(QStringLiteral("bottomToolWindowRail")); rail && m_state->chrome.bottomTabs) {
      QRect railAndTabs = widgetRectInWindow(rail, this, 6).united(widgetRectInWindow(m_state->chrome.bottomTabs, this, 4));
      clearAllEditorDiagnostics(this);
      QApplication::processEvents();
      if (!renderSpotlightOverlay(grab(), railAndTabs, accent, isDark)
               .save(outPath(QStringLiteral("tool_rail_debug_tabs")), "PNG", 88)) return false;
    }
    if (m_state->chrome.gdbConsoleWidget && m_state->chrome.bottomTabs) {
      m_state->chrome.bottomTabs->setCurrentWidget(m_state->chrome.gdbConsoleWidget);
      if (!saveSpotlight(QStringLiteral("gdb_mi_console"), m_state->chrome.gdbConsoleWidget, 6)) return false;
    }

    // Build Diagnostics Splitter & Build Dropdown Menu.
    if (m_state->chrome.buildDiagnosticsDock && m_state->chrome.bottomTabs) {
      activateBottomTab(m_state->chrome.buildDiagnosticsDock);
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
      m_state->chrome.buildDiagnosticsDock->startBuildCommand(demoSpec, QStringLiteral("BUILDING [Meson]"));
      QElapsedTimer bt; bt.start();
      while (m_state->chrome.buildDiagnosticsDock->isBuildRunning() && bt.elapsed() < 2000) {
        QApplication::processEvents(QEventLoop::AllEvents, 30);
      }
      if (auto* rawBtn = m_state->chrome.buildDiagnosticsDock->findChild<QPushButton*>(QStringLiteral("buildToggleRawLogBtn"))) {
        if (!rawBtn->isChecked()) rawBtn->click();
      }
      if (auto* allBtn = m_state->chrome.buildDiagnosticsDock->findChild<QPushButton*>(QStringLiteral("buildFilterAllBtn"))) {
        if (!allBtn->isChecked()) allBtn->click();
      }
      if (!saveSpotlight(QStringLiteral("build_diagnostics_splitter"), m_state->chrome.buildDiagnosticsDock, 6, false)) return false;

      if (auto* buildBtn = findChild<QToolButton*>(QStringLiteral("toolbarBuildSplitBtn")); buildBtn && buildBtn->menu()) {
        QMenu* buildMenu = buildBtn->menu();
        buildMenu->ensurePolished();
        buildMenu->adjustSize();
        clearAllEditorDiagnostics(this);
        QApplication::processEvents();
        const QPoint anchor = buildBtn->mapTo(this, QPoint(0, buildBtn->height() + 2));
        const QPixmap menuPix = buildMenu->grab();
        const QPixmap base = compositeDialogSpotlight(grab(), menuPix, accent, isDark, anchor);
        const QRect cropTarget = widgetRectInWindow(buildBtn, this, 4).united(QRect(anchor, menuPix.deviceIndependentSize().toSize()));
        const QPixmap zoomed = renderZoomedCrop(base, cropTarget, accent, isDark, 240, 120, 1800, false);
        if (!zoomed.save(outPath(QStringLiteral("build_menu")), "PNG", 88)) return false;
      }
      m_state->chrome.buildDiagnosticsDock->clearDiagnostics();
      clearAllEditorDiagnostics(this);
    }

    // Find in Files bottom tab (spotlight).
    if (m_state->chrome.findInFilesDock && m_state->chrome.bottomTabs) {
      const QString tutorialDir = resolveWorkspacePath(QStringLiteral("tutorial"));
      if (!tutorialDir.isEmpty()) m_state->chrome.findInFilesDock->setWorkspaceRoot(tutorialDir);
      openFindInFilesDock(true);
      if (auto* repEd = m_state->chrome.findInFilesDock->findChild<QLineEdit*>(QStringLiteral("findInFilesReplaceEdit"))) {
        repEd->setText(QStringLiteral("MPI_Isend"));
      }
      m_state->chrome.findInFilesDock->searchWithOptions(
          QStringLiteral("MPI_Send"),
          gridlock::core::utils::SearchMatchOptions{.caseSensitive = true},
          gridlock::core::utils::FindFocusTarget::ReplaceInput);
      QElapsedTimer ft; ft.start();
      auto* resTree = m_state->chrome.findInFilesDock->findChild<QTreeWidget*>(QStringLiteral("findInFilesResultsTree"));
      while (resTree && resTree->topLevelItemCount() == 0 && ft.elapsed() < 2000) {
        QApplication::processEvents(QEventLoop::AllEvents, 30);
      }
      if (resTree) resTree->expandAll();
      if (!saveSpotlight(QStringLiteral("find_in_files_bottom_tab"), m_state->chrome.findInFilesDock, 6)) return false;
    }

    // Package Manager (3 distinct views) + Reference Manual (Docsets & Man Pages).
    if (auto* pkgWidget = static_cast<HpcConsoleWidget*>(m_state->chrome.spackManager)) {
      selectBottomToolGroup(QStringLiteral("Docs"));
      if (m_state->chrome.bottomTabs) m_state->chrome.bottomTabs->setCurrentWidget(pkgWidget);
      pkgWidget->searchPackagesSynchronously(QStringLiteral("mpi"), std::chrono::milliseconds(3000));
      pkgWidget->setViewMode(QStringLiteral("Table"));
      if (!saveSpotlight(QStringLiteral("package_manager_mpi_search"), pkgWidget, 6)) return false;

      pkgWidget->searchPackagesSynchronously(QStringLiteral("gcc"), std::chrono::milliseconds(3000));
      pkgWidget->setViewMode(QStringLiteral("Table"));
      clearAllEditorDiagnostics(this);
      QApplication::processEvents();
      if (!renderZoomedCrop(grab(), widgetRectInWindow(pkgWidget, this, 6), accent, isDark, 32, 28, 2000, true)
               .save(outPath(QStringLiteral("hpc_package_manager_search")), "PNG", 88)) return false;

      pkgWidget->searchPackagesSynchronously(QStringLiteral("mpi"), std::chrono::milliseconds(3000));
      pkgWidget->setViewMode(QStringLiteral("List"));
      if (!saveSpotlight(QStringLiteral("package_manager_list_view"), pkgWidget, 6)) return false;
    }
    if (m_state->chrome.referenceManualWidget && m_state->chrome.bottomTabs) {
      lookupSymbolDocumentation(QStringLiteral("MPI_Send"));
      if (!saveSpotlight(QStringLiteral("reference_manual_docsets"), m_state->chrome.referenceManualWidget, 6)) return false;
      if (auto* manBtn = m_state->chrome.referenceManualWidget->findChild<QPushButton*>(QStringLiteral("refManPagesModeBtn"))) manBtn->click();
      if (auto* manEdit = m_state->chrome.referenceManualWidget->findChild<QLineEdit*>(QStringLiteral("manPageSearchEdit"))) {
        manEdit->setText(QStringLiteral("pthread_create"));
        emit manEdit->returnPressed();
        QElapsedTimer t; t.start();
        while (t.elapsed() < 2000) {
          QApplication::processEvents(QEventLoop::AllEvents, 50);
          if (auto* br = m_state->chrome.referenceManualWidget->findChild<QTextBrowser*>(QStringLiteral("manPageTextBrowser"))) {
            if (br->toPlainText().contains(QStringLiteral("pthread_create"), Qt::CaseInsensitive)) break;
          }
        }
      }
      if (!saveSpotlight(QStringLiteral("reference_manual_manpage"), m_state->chrome.referenceManualWidget, 6)) return false;
    }

    // Server Rack View (overview spotlight + filtered zoomed context menu).
    if (m_state->chrome.serverRackView) {
      if (auto* rackDock = findChild<QDockWidget*>(QStringLiteral("ServerRackDock"))) {
        rackDock->show(); rackDock->raise();
      }
      const std::vector<std::tuple<int, const char*, const char*, const char*>> rackDemo = {
          {0, "stopped", "MPI_Send", "0x00401183"}, {1, "running", "MPI_Allreduce", "0x00401157"},
          {2, "deadlocked", "MPI_Send", "0x00401169"}, {3, "diverged", "MPI_Recv", "0x0040116e"},
          {4, "stopped", "MPI_Barrier", "0x00401178"}, {5, "running", "stencil_step", "0x00401190"},
          {6, "deadlocked", "MPI_Recv", "0x0040116e"}, {7, "exited", "main", ""}};
      QList<RankState> demoStates;
      for (const auto& [rid, stName, fnName, pcHex] : rackDemo) {
        RankState rs;
        rs.rankId = rid; rs.currentState = gridlock::rankExecutionStateFromString(QString::fromLatin1(stName)); rs.currentFunction = QString::fromLatin1(fnName);
        if (pcHex[0] != '\0') rs.registers[16] = QString::fromLatin1(pcHex);
        demoStates.append(rs);
      }
      m_state->chrome.serverRackView->setStateFilter(QStringLiteral("all"));
      m_state->chrome.serverRackView->updateRanks(demoStates);
      m_state->chrome.serverRackView->selectRank(0);
      if (m_state->debug.commRegistry) {
        m_state->debug.commRegistry->reset(8);
        gridlock::core::mpi::MpiCommunicatorInfo split0;
        split0.op = gridlock::core::mpi::MpiCommCreationOp::Split;
        split0.color = 0;
        split0.worldRanks = {0, 1, 2, 3};
        split0.label = QStringLiteral("Split[c=0] (4)");
        m_state->debug.commRegistry->registerCommunicator(split0);

        gridlock::core::mpi::MpiCommunicatorInfo cart;
        cart.op = gridlock::core::mpi::MpiCommCreationOp::CartCreate;
        cart.worldRanks = {0, 1, 2, 3, 4, 5, 6, 7};
        cart.cart.ndims = 2;
        cart.cart.dims = {2, 4};
        cart.cart.periods = {true, false};
        cart.label = QStringLiteral("Cart 2x4 (8)");
        const QString cartId = m_state->debug.commRegistry->registerCommunicator(cart);
        if (m_state->chrome.serverRackCommCombo) {
          const int cIdx = m_state->chrome.serverRackCommCombo->findData(cartId);
          if (cIdx >= 0) m_state->chrome.serverRackCommCombo->setCurrentIndex(cIdx);
        }
        applyServerRackCommunicatorFilter(cartId);
      }
      QApplication::processEvents();
      QWidget* rackTarget = findChild<QDockWidget*>(QStringLiteral("ServerRackDock"));
      if (!saveSpotlight(QStringLiteral("server_rack_view_overview"), rackTarget ? rackTarget : static_cast<QWidget*>(m_state->chrome.serverRackView), 6)) return false;

      if (m_state->chrome.serverRackCommCombo) m_state->chrome.serverRackCommCombo->setCurrentIndex(0);
      applyServerRackCommunicatorFilter(QStringLiteral("MPI_COMM_WORLD"));
      if (auto* dBtn = findChild<QToolButton*>(QStringLiteral("serverRackFilterDeadlockBtn"))) dBtn->setChecked(true);
      m_state->chrome.serverRackView->setStateFilter(QStringLiteral("deadlock"));
      m_state->chrome.serverRackView->selectRank(2);
      clearAllEditorDiagnostics(this);
      QApplication::processEvents();
      {
        QPixmap basePix = grab();
        std::unique_ptr<QMenu> ctxMenu(m_state->chrome.serverRackView->createContextMenuForRank(2, this));
        QRect focusRect = widgetRectInWindow(rackTarget ? rackTarget : static_cast<QWidget*>(m_state->chrome.serverRackView), this, 6);
        if (ctxMenu) {
          ctxMenu->ensurePolished(); ctxMenu->adjustSize();
          const QPoint cardPos = m_state->chrome.serverRackView->viewport()->mapTo(this, QPoint(40, 34));
          const QPixmap menuPix = ctxMenu->grab();
          QPainter painter(&basePix);
          painter.drawPixmap(cardPos, menuPix);
          painter.end();
          focusRect = focusRect.united(QRect(cardPos, menuPix.deviceIndependentSize().toSize()));
        }
        if (!renderZoomedCrop(basePix, focusRect, accent, isDark, 140, 90, 1800, true)
                 .save(outPath(QStringLiteral("server_rack_view_filtered_context")), "PNG", 88)) return false;
      }
      if (auto* aBtn = findChild<QToolButton*>(QStringLiteral("serverRackFilterAllBtn"))) aBtn->setChecked(true);
      m_state->chrome.serverRackView->setStateFilter(QStringLiteral("all"));
      if (m_state->debug.commRegistry) m_state->debug.commRegistry->reset(0);
    }

    // Preferences (SLURM Auto-Detect + Toolbar Layout) & Search Everywhere (Overlay + Regex Filters).
    {
      PreferencesDialog prefsDlg(this);
      prefsDlg.resize(1040, 680);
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
      clearAllEditorDiagnostics(this);
      QApplication::processEvents();
      if (!compositeCenteredDialogSpotlight(grab(), prefsDlg.grab(), accent, isDark)
               .save(outPath(QStringLiteral("preferences_slurm_autodetect")), "PNG", 88)) return false;

      selectCategory(QStringLiteral("Toolbar"));
      QApplication::processEvents();
      if (!compositeCenteredDialogSpotlight(grab(), prefsDlg.grab(), accent, isDark)
               .save(outPath(QStringLiteral("v088_preferences_toolbar")), "PNG", 88)) return false;
    }
    {
      CommandPaletteDialog searchDlg(this);
      searchDlg.populateFromMainWindow(this);
      searchDlg.openWithScope(CommandPaletteDialog::Scope::All, QStringLiteral("MPI"));
      searchDlg.setPreviewVisible(true);
      searchDlg.resize(1120, 640);
      clearAllEditorDiagnostics(this);
      QApplication::processEvents();
      if (!compositeCenteredDialogSpotlight(grab(), searchDlg.grab(), accent, isDark, 72)
               .save(outPath(QStringLiteral("v088_search_everywhere")), "PNG", 88)) return false;

      searchDlg.setItems({
          {PaletteItem::Category::Symbol, QStringLiteral("MPI_Init"), QStringLiteral("tutorial/deadlock_ring.cpp:16"), QStringLiteral("Function"), {}, {}, 16, false, {}},
          {PaletteItem::Category::Symbol, QStringLiteral("MPI_Send"), QStringLiteral("tutorial/deadlock_ring.cpp:34"), QStringLiteral("Function"), {}, {}, 34, false, {}},
          {PaletteItem::Category::Symbol, QStringLiteral("MPI_Recv"), QStringLiteral("tutorial/deadlock_ring.cpp:36"), QStringLiteral("Function"), {}, {}, 36, false, {}},
          {PaletteItem::Category::Symbol, QStringLiteral("mpi_send_helper"), QStringLiteral("src/halo_exchange.cpp:71"), QStringLiteral("Function"), {}, {}, 71, false, {}},
      });
      searchDlg.setCaseSensitive(true);
      searchDlg.setRegexEnabled(true);
      searchDlg.setFilterText(QStringLiteral("@MPI_(Init|Send|Recv)"));
      searchDlg.resize(1120, 640);
      QApplication::processEvents();
      if (!frameStandaloneDialogHiDpi(searchDlg.grab(), canvasBg, accent, isDark, 2000)
               .save(outPath(QStringLiteral("search_everywhere_filters")), "PNG", 88)) return false;
      searchDlg.hide();
    }

    // Remaining MPI/OpenMP/Tutorial/Dialog shots + Preferences tabs + Assembly/Tutorials + Attach Process & Remote Target.
    if (!doc_capture::captureStandaloneDialogsAndTools(this, dir, suffix, deadlockSrc, bpLine)) return false;
    if (!doc_capture::captureAllPreferencesTabs(this, dir, suffix)) return false;
    if (!doc_capture::captureAssemblyAndTutorialsShots(this, dir, suffix, deadlockSrc, bpLine)) return false;
    if (!AttachProcessDialog::captureDocumentationPreviews(this, outputDir, suffix)) return false;
    if (!doc_capture::captureV17FeatureScreenshots(this, dir, suffix, deadlockSrc)) return false;
  }

  // Restore default theme.
  core::managers::ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
  propagateThemeToAllWidgets();
  return true;
}

}  // namespace gridlock::ui
