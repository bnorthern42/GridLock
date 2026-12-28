/**
 * @file MainWindowPerspectives.cpp
 * @brief Workspace perspectives, typography/theme propagation, status telemetry, and doc screenshots.
 *
 * Implements MainWindow::setWorkspacePerspective, toggleMaximizeBottomConsole,
 * applyTypographySettings, propagateThemeToAllWidgets, areAllChromeToolbarsAndDockHeadersThemeAligned,
 * syncRankCountChrome, updateStatusTelemetry, and captureDocumentationScreenshots.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"
#include "DisasmHeaderFormatter.hpp"
#include "../../core/binary/ElfBinaryInspector.hpp"
#include "../../core/utils/WorkspaceGitBranchProbe.hpp"

#include <algorithm>
#include <utility>
#include <vector>

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QDockWidget>
#include <QFont>
#include <QFrame>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QScopeGuard>
#include <QSettings>
#include <QSplitter>
#include <QTabBar>
#include <QTabWidget>
#include <QTextCursor>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QWidgetAction>

#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../EditorTabManager.hpp"
#include "../editor/EditorViewport.hpp"
#include "../utils/FileDialogHelper.hpp"
#include "../widgets/console/GdbConsoleWidget.hpp"
#include "../dialogs/debugger/AttachProcessDialog.hpp"
#include "../dialogs/debugger/ConditionalBreakpointDialog.hpp"
#include "../dialogs/graph/PointerGraphDialog.hpp"
#include "../dialogs/preferences/PreferencesDialog.hpp"
#include "../dialogs/search/CommandPaletteDialog.hpp"
#include "../docks/BreakpointsDockWidget.hpp"
#include "../docks/CallStackDockWidget.hpp"
#include "../docks/BuildDiagnosticsDockWidget.hpp"
#include "../docks/FindInFilesDockWidget.hpp"
#include "../docks/SymbolsDockWidget.hpp"
#include "../docks/TerminalDockWidget.hpp"
#include "../docks/VariablesDockWidget.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/memory/MemoryProfilerWidget.hpp"
#include "../views/memory/RegisterView.hpp"
#include "../../core/hpc/analysis/RegisterCatalog.hpp"
#include "../views/mpi/ServerRackView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../widgets/mpi/CollectiveAlignmentWidget.hpp"
#include "../widgets/mpi/DifferentialGrid.hpp"
#include "../widgets/ExpressionEvaluatorWidget.hpp"
#include "../widgets/console/HpcConsoleWidget.hpp"
#include "../widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../views/mpi/MpiCartesianGridWidget.hpp"
#include "../widgets/OpenMpInspectorWidget.hpp"
#include "../widgets/explorer/ProjectExplorerWidget.hpp"
#include "../widgets/ReferenceManualWidget.hpp"
#include "../widgets/explorer/SpackManager.hpp"

namespace gridlock::ui {

std::optional<MainWindow::WorkspacePerspective> MainWindow::workspacePerspectiveFromString(QStringView perspective) noexcept {
  if (perspective.compare(u"Source", Qt::CaseInsensitive) == 0) return WorkspacePerspective::Source;
  if (perspective.compare(u"Debug", Qt::CaseInsensitive) == 0 ||
      perspective.compare(u"Code", Qt::CaseInsensitive) == 0) {
    return WorkspacePerspective::Debug;
  }
  if (perspective.compare(u"Binary", Qt::CaseInsensitive) == 0 ||
      perspective.compare(u"Reverse", Qt::CaseInsensitive) == 0) {
    return WorkspacePerspective::Binary;
  }
  if (perspective.compare(u"MPI", Qt::CaseInsensitive) == 0) return WorkspacePerspective::Debug;
  return std::nullopt;
}

QString MainWindow::workspacePerspectiveToString(WorkspacePerspective perspective) {
  switch (perspective) {
    case WorkspacePerspective::Source: return QStringLiteral("Source");
    case WorkspacePerspective::Debug:  return QStringLiteral("Debug");
    case WorkspacePerspective::Binary: return QStringLiteral("Binary");
  }
  return QStringLiteral("Source");
}

void MainWindow::setWorkspacePerspective(const QString& perspective) {
  const WorkspacePerspective kind =
      workspacePerspectiveFromString(perspective).value_or(WorkspacePerspective::Source);
  const bool forceCodeMode =
      (kind == WorkspacePerspective::Debug && perspective.compare(QStringLiteral("Code"), Qt::CaseInsensitive) == 0);
  setWorkspacePerspective(kind, forceCodeMode);
}

void MainWindow::recordCurrentSplitRatio() {
  if (m_state->zen.editorViewMode != EditorViewMode::SplitSourceAsm && !m_state->zen.disassemblySplitPinned) return;
  auto* sp = findChild<QSplitter*>(QStringLiteral("MasterHorizontalSplitter"));
  if (!sp || !m_state->chrome.editorTabManager || !m_state->chrome.disassemblyView) return;
  if (m_state->chrome.editorTabManager->isHidden() || m_state->chrome.disassemblyView->isHidden()) return;
  const QList<int> sz = sp->sizes();
  if (sz.size() == 2 && sz[0] > 40 && sz[1] > 40) {
    m_state->zen.savedSplitSourceRatio =
        std::clamp(static_cast<double>(sz[0]) / static_cast<double>(sz[0] + sz[1]), 0.15, 0.85);
  }
}

void MainWindow::syncViewModeControls() {
  auto setBtn = [](QPushButton* b, bool on) {
    if (!b) return;
    const bool prev = b->blockSignals(true);
    b->setChecked(on);
    b->blockSignals(prev);
  };
  setBtn(m_state->chrome.perspSourceBtn, m_state->zen.workspacePerspective == WorkspacePerspective::Source);
  setBtn(m_state->chrome.perspDebugBtn, m_state->zen.workspacePerspective == WorkspacePerspective::Debug);
  setBtn(m_state->chrome.perspBinaryBtn, m_state->zen.workspacePerspective == WorkspacePerspective::Binary);

  auto setAct = [this](const QString& obj, bool on) {
    if (auto* a = findChild<QAction*>(obj)) {
      const bool prev = a->blockSignals(true);
      a->setChecked(on);
      a->blockSignals(prev);
    }
  };
  setAct(QStringLiteral("actionViewModeSource"), m_state->zen.editorViewMode == EditorViewMode::SourceOnly);
  setAct(QStringLiteral("actionViewModeSplit"), m_state->zen.editorViewMode == EditorViewMode::SplitSourceAsm);
  setAct(QStringLiteral("actionViewModeAsmCfg"), m_state->zen.editorViewMode == EditorViewMode::AsmCfgOnly);
  setAct(QStringLiteral("actionViewModeDecompiler"), m_state->zen.editorViewMode == EditorViewMode::DecompilerOnly);
  setAct(QStringLiteral("actionViewModeBinary"), m_state->zen.editorViewMode == EditorViewMode::BinaryHex);
}

void MainWindow::setEditorViewMode(EditorViewMode mode) {
  m_state->zen.preAutoAsmViewMode.reset();
  applyEditorViewModeInternal(mode, false);
}

void MainWindow::applyEditorViewModeInternal(EditorViewMode mode, bool preserveAutoAsmBackup) {
  if (m_state->zen.zenModeActive && mode != EditorViewMode::SourceOnly) {
    // Keep pure SourceOnly layout while ZEN Editing Mode is active;
    // update the saved view mode so exiting ZEN restores the requested layout.
    m_state->zen.zenSavedEditorViewMode = mode;
    return;
  }
  if (!preserveAutoAsmBackup) m_state->zen.preAutoAsmViewMode.reset();
  recordCurrentSplitRatio();

  auto* masterSplitter = findChild<QSplitter*>(QStringLiteral("MasterHorizontalSplitter"));
  auto* navTb = findChild<QToolBar*>(QStringLiteral("AddressNavToolbar"));
  auto* mainTb = findChild<QToolBar*>(QStringLiteral("MainToolbar"));
  m_state->zen.editorViewMode = mode;

  if (mode == EditorViewMode::SourceOnly) {
    m_state->zen.disassemblySplitPinned = false;
    m_state->zen.disassemblySplitOrientationOverride.reset();
    if (m_state->chrome.toggleDisassemblySplitAction) {
      const bool prev = m_state->chrome.toggleDisassemblySplitAction->blockSignals(true);
      m_state->chrome.toggleDisassemblySplitAction->setChecked(false);
      m_state->chrome.toggleDisassemblySplitAction->blockSignals(prev);
    }
    setWorkspacePerspective(WorkspacePerspective::Source);
    if (m_state->chrome.editorTabManager) { m_state->chrome.editorTabManager->setMinimumWidth(120); m_state->chrome.editorTabManager->setVisible(true); }
    if (m_state->chrome.disassemblyView) { m_state->chrome.disassemblyView->setMinimumWidth(0); m_state->chrome.disassemblyView->hide(); }
    if (m_state->zen.disassemblyPlaceholder) { m_state->zen.disassemblyPlaceholder->setMinimumWidth(0); m_state->zen.disassemblyPlaceholder->hide(); }
    if (masterSplitter) {
      masterSplitter->setOrientation(Qt::Horizontal);
      masterSplitter->setSizes({(std::max)(masterSplitter->width(), 800), 0});
    }
    syncViewModeControls();
    syncViewMenuCheckStates();
    return;
  }

  if (mode == EditorViewMode::SplitSourceAsm) {
    m_state->zen.disassemblySplitPinned = false;
    setWorkspacePerspective(WorkspacePerspective::Debug, /*forceCodeMode=*/true);
    syncViewModeControls();
    syncViewMenuCheckStates();
    return;
  }

  // Binary-only modes: AsmCfgOnly, DecompilerOnly, BinaryHex
  m_state->zen.disassemblySplitPinned = false;
  m_state->zen.workspacePerspective = WorkspacePerspective::Binary;
  ensureTwoZoneRightDocks(false);
  auto* varsDock = findChild<QDockWidget*>(QStringLiteral("VariablesDock"));
  auto* regsDock = findChild<QDockWidget*>(QStringLiteral("RegisterViewDock"));
  auto* watchDock = findChild<QDockWidget*>(QStringLiteral("WatchExpressionsDock"));
  auto* symbolsDock = findChild<QDockWidget*>(QStringLiteral("SymbolsDock"));
  auto* cstackDock = findChild<QDockWidget*>(QStringLiteral("CallStackDock"));
  auto* bpDock = findChild<QDockWidget*>(QStringLiteral("BreakpointsDock"));
  for (QDockWidget* d : {varsDock, regsDock, watchDock, symbolsDock, cstackDock, bpDock}) {
    if (d && !isDockFloating(d)) d->setVisible(true);
  }
  QDockWidget* upperFront = (regsDock && !isDockFloating(regsDock))
                                ? regsDock
                                : ((varsDock && !isDockFloating(varsDock)) ? varsDock : nullptr);
  if (upperFront) {
    upperFront->raise();
    resizeDocks({upperFront}, {310}, Qt::Horizontal);
    if (cstackDock && !isDockFloating(cstackDock)) {
      resizeDocks({upperFront, cstackDock}, {550, 450}, Qt::Vertical);
      cstackDock->raise();
    }
  }
  if (navTb) navTb->setVisible(true);
  for (const QString& actId : {QStringLiteral("actionToolbarNavBack"), QStringLiteral("actionToolbarNavForward"),
                               QStringLiteral("actionToolbarSeekBar")}) {
    if (auto* a = findChild<QAction*>(actId)) {
      const bool onToolbar = mainTb && mainTb->actions().contains(a);
      a->setVisible(onToolbar);
      if (auto* wa = qobject_cast<QWidgetAction*>(a); wa && wa->defaultWidget()) wa->defaultWidget()->setVisible(onToolbar);
    }
  }
  if (m_state->chrome.editorTabManager) m_state->chrome.editorTabManager->hide();
  if (DisassemblyView* dv = m_state->lazyRegistry->ensureDisassemblyView()) {
    dv->setMinimumWidth(120);
    dv->setVisible(true);
    if (mode == EditorViewMode::AsmCfgOnly) dv->setGraphMode(true);
    else if (mode == EditorViewMode::DecompilerOnly) dv->setDecompilerMode(true);
    else dv->setSplitGraphDecompilerMode(true);
  }
  if (masterSplitter) {
    masterSplitter->setOrientation(Qt::Horizontal);
    masterSplitter->setSizes({0, (std::max)(masterSplitter->width(), 640)});
  }
  if (MemView* mv = m_state->lazyRegistry->ensureMemView()) activateBottomTab(mv);
  syncRankCountChrome();
  syncDisassemblyDecompilerVisibility(false);
  refreshDisassemblyForFocusedRankIfNeeded();
  syncDockHeaderVisibility();
  syncViewModeControls();
  syncViewMenuCheckStates();
}

void MainWindow::autoSurfaceAssemblyInspectionDocks() {
  if (m_state->zen.customLayoutLocked) return;
  if (auto* regsDock = findChild<QDockWidget*>(QStringLiteral("RegisterViewDock"))) {
    if (!isDockFloating(regsDock)) regsDock->setVisible(true);
    regsDock->raise();
  }
  if (RegisterView* rv = m_state->lazyRegistry->ensureRegisterView()) {
    if (m_state->debug.elfInspector && m_state->debug.elfInspector->isValid() &&
        rv->detectedArchitecture() == core::hpc::CpuArch::Unknown) {
      rv->setTargetElfMachine(m_state->debug.elfInspector->elfMachine());
    }
    rv->expandPrimaryCpuGroups();
  }
  if (MemView* mv = m_state->lazyRegistry->ensureMemView()) {
    activateBottomTab(mv);
    if (!m_state->zen.initialAsmMemSyncDone && !mv->hasPinnedWatchAddress()) {
      bool spOk = false;
      const uint64_t spVal = m_state->chrome.registerView ? m_state->chrome.registerView->stackPointerValue(&spOk) : 0ULL;
      core::hpc::CpuArch arch = m_state->chrome.registerView ? m_state->chrome.registerView->effectiveArchitecture()
                                               : core::hpc::CpuArch::Unknown;
      if (arch == core::hpc::CpuArch::Unknown && m_state->debug.elfInspector && m_state->debug.elfInspector->isValid()) {
        arch = core::hpc::RegisterCatalog::architectureFromElfMachine(m_state->debug.elfInspector->elfMachine());
      }
      const QString spExpr = core::hpc::RegisterCatalog::stackPointerRegisterName(arch);
      if (spOk && spVal != 0ULL) {
        if (mv->syncStackPointerIfUnpinned(spVal, spExpr)) {
          m_state->zen.initialAsmMemSyncDone = true;
        }
      } else if (m_state->debug.debugSessionActive) {
        if (mv->syncStackPointerIfUnpinned(0ULL, spExpr)) {
          m_state->zen.initialAsmMemSyncDone = true;
        }
      }
    }
  }
}

void MainWindow::handleStoppedFrameViewMode(bool asmStep, int rankId, uint64_t pcVal, const QString& funcName) {
  if (asmStep) {
    if (m_state->zen.customLayoutLocked) return;
    if (!m_state->zen.preAutoAsmViewMode.has_value()) {
      m_state->zen.preAutoAsmViewMode = m_state->zen.editorViewMode;
    }
    if (m_state->debug.stepModeController.isAssemblySourceFrame()) {
      if (m_state->zen.editorViewMode == EditorViewMode::SourceOnly) {
        applyEditorViewModeInternal(EditorViewMode::SplitSourceAsm, true);
      }
    } else if (m_state->zen.editorViewMode == EditorViewMode::SourceOnly && !m_state->zen.disassemblySplitPinned) {
      applyEditorViewModeInternal(EditorViewMode::AsmCfgOnly, true);
    }
    if (pcVal != 0ULL) focusDisassemblyFallbackForStop(rankId, pcVal, funcName);
    autoSurfaceAssemblyInspectionDocks();
  } else if (m_state->zen.preAutoAsmViewMode.has_value() && !m_state->zen.customLayoutLocked) {
    const EditorViewMode saved = *m_state->zen.preAutoAsmViewMode;
    m_state->zen.preAutoAsmViewMode.reset();
    applyEditorViewModeInternal(saved, false);
  }
}

/** @brief Switches workstation between Source, Debug, Binary, and MPI without force-redocking floating panels. */
void MainWindow::setWorkspacePerspective(WorkspacePerspective perspective, bool forceCodeMode) {
  if (m_state->zen.zenModeActive) return;
  recordCurrentSplitRatio();
  auto* masterSplitter = findChild<QSplitter*>(QStringLiteral("MasterHorizontalSplitter"));
  auto* mainVertSplitter = findChild<QSplitter*>(QStringLiteral("MainVerticalSplitter"));
  auto* navTb = findChild<QToolBar*>(QStringLiteral("AddressNavToolbar"));
  auto* varsDock = findChild<QDockWidget*>(QStringLiteral("VariablesDock"));
  auto* regsDock = findChild<QDockWidget*>(QStringLiteral("RegisterViewDock"));
  auto* watchDock = findChild<QDockWidget*>(QStringLiteral("WatchExpressionsDock"));
  auto* symbolsDock = findChild<QDockWidget*>(QStringLiteral("SymbolsDock"));
  auto* cstackDock = findChild<QDockWidget*>(QStringLiteral("CallStackDock"));
  auto* bpDock = findChild<QDockWidget*>(QStringLiteral("BreakpointsDock"));
  if (m_state->chrome.disassemblyView) m_state->chrome.disassemblyView->setMinimumWidth(120);

  const bool wasBin = (m_state->zen.workspacePerspective == WorkspacePerspective::Binary);
  const bool perspChanged = (m_state->zen.workspacePerspective != perspective);
  m_state->zen.workspacePerspective = perspective;
  if (perspChanged) markSessionDirty();
  ensureTwoZoneRightDocks(false);

  if (m_state->chrome.projectExplorerWidget) {
    m_state->chrome.projectExplorerWidget->setBinaryTabsVisible(false);
    if (QWidget* hdr = m_state->chrome.projectExplorerWidget->titleBarWidget()) {
      if (auto* titleLbl = hdr->findChild<QLabel*>()) {
        titleLbl->setText(QStringLiteral("PROJECT / FILES"));
      }
    }
  }

  const bool hideIdleRight = (m_state->zen.workspacePerspective == WorkspacePerspective::Source && !m_state->debug.debugSessionActive);
  for (QDockWidget* d : {varsDock, regsDock, watchDock, symbolsDock, cstackDock, bpDock}) {
    if (d && !isDockFloating(d)) d->setVisible(!hideIdleRight);
  }
  if (!hideIdleRight && varsDock && !isDockFloating(varsDock)) {
    varsDock->raise();
    resizeDocks({varsDock}, {310}, Qt::Horizontal);
    if (cstackDock && !isDockFloating(cstackDock)) {
      resizeDocks({varsDock, cstackDock}, {550, 450}, Qt::Vertical);
      cstackDock->raise();
    }
  }

  const bool wideViewport = (width() >= 1600);
  const bool showDis =
      m_state->zen.disassemblySplitPinned ||
      (perspective == WorkspacePerspective::Binary) ||
      (perspective == WorkspacePerspective::Debug && (forceCodeMode || wideViewport)) ||
      forceCodeMode;
  if (navTb) navTb->setVisible(showDis);
  auto* mainTb = findChild<QToolBar*>(QStringLiteral("MainToolbar"));
  for (const QString& actId : {QStringLiteral("actionToolbarNavBack"), QStringLiteral("actionToolbarNavForward"),
                               QStringLiteral("actionToolbarSeekBar")}) {
    if (auto* a = findChild<QAction*>(actId)) {
      const bool onToolbar = mainTb && mainTb->actions().contains(a);
      a->setVisible(onToolbar && showDis);
      if (auto* wa = qobject_cast<QWidgetAction*>(a); wa && wa->defaultWidget()) {
        wa->defaultWidget()->setVisible(onToolbar && showDis);
      }
    }
  }

  auto ensureMainVertInitialized = [mainVertSplitter, this]() {
    if (!mainVertSplitter) return;
    const QList<int> cur = mainVertSplitter->sizes();
    if (cur.size() < 2 || cur[0] <= 0 || cur[1] <= 0) {
      mainVertSplitter->setSizes({600, 260});
      m_state->zen.bottomConsoleMaximized = false;
    }
  };
  switch (perspective) {
    case WorkspacePerspective::Binary:
      if (m_state->zen.disassemblySplitPinned) {
        m_state->zen.editorViewMode = EditorViewMode::SplitSourceAsm;
        syncDisassemblySplitLayout();
      } else {
        m_state->zen.editorViewMode = EditorViewMode::BinaryHex;
        if (m_state->chrome.editorTabManager) m_state->chrome.editorTabManager->setVisible(false);
        if (DisassemblyView* dv = m_state->lazyRegistry->ensureDisassemblyView()) { dv->setMinimumWidth(120); dv->setVisible(true); dv->setSplitGraphDecompilerMode(true); }
        if (masterSplitter) { masterSplitter->setOrientation(Qt::Horizontal); masterSplitter->setSizes({0, (std::max)(width() - 360, 640)}); }
        if (MemView* mv = m_state->lazyRegistry->ensureMemView()) activateBottomTab(mv);
      }
      break;
    case WorkspacePerspective::Debug:
      if (m_state->zen.disassemblySplitPinned) {
        m_state->zen.editorViewMode = EditorViewMode::SplitSourceAsm;
        syncDisassemblySplitLayout();
      } else {
        m_state->zen.editorViewMode = showDis ? EditorViewMode::SplitSourceAsm : EditorViewMode::SourceOnly;
        if (m_state->chrome.editorTabManager) { m_state->chrome.editorTabManager->setMinimumWidth(120); m_state->chrome.editorTabManager->setVisible(true); }
        DisassemblyView* dv = showDis ? m_state->lazyRegistry->ensureDisassemblyView() : m_state->chrome.disassemblyView;
        if (dv) {
          dv->setMinimumWidth(showDis ? 120 : 0);
          dv->setVisible(showDis);
          if (!core::ConfigManager::instance().showDecompilerWithSource()) {
            dv->setSplitGraphDecompilerMode(false);
            dv->setGraphMode(false);
          }
        }
        if (masterSplitter) {
          masterSplitter->setOrientation(Qt::Horizontal);
          const int total = (std::max)(masterSplitter->width(), (std::max)(800, width() - 340));
          const int leftW = (std::max)(140, static_cast<int>(std::round(total * m_state->zen.savedSplitSourceRatio)));
          const int rightW = (std::max)(140, total - leftW);
          masterSplitter->setSizes(showDis ? QList<int>{leftW, rightW} : QList<int>{total, 0});
        }
      }
      ensureMainVertInitialized();
      break;
    case WorkspacePerspective::Source:
      if (m_state->zen.disassemblySplitPinned) {
        m_state->zen.editorViewMode = EditorViewMode::SplitSourceAsm;
        syncDisassemblySplitLayout();
      } else {
        m_state->zen.editorViewMode = EditorViewMode::SourceOnly;
        if (m_state->chrome.editorTabManager) { m_state->chrome.editorTabManager->setMinimumWidth(120); m_state->chrome.editorTabManager->setVisible(true); }
        if (m_state->chrome.disassemblyView) { m_state->chrome.disassemblyView->setMinimumWidth(0); m_state->chrome.disassemblyView->setVisible(false); }
        if (m_state->zen.disassemblyPlaceholder) { m_state->zen.disassemblyPlaceholder->setMinimumWidth(0); m_state->zen.disassemblyPlaceholder->setVisible(false); }
        if (masterSplitter) { masterSplitter->setOrientation(Qt::Horizontal); masterSplitter->setSizes({(std::max)(masterSplitter->width(), 1020), 0}); }
      }
      ensureMainVertInitialized();
      break;
  }

  syncViewModeControls();
  syncRankCountChrome();
  syncDisassemblyDecompilerVisibility((perspective == WorkspacePerspective::Binary && !m_state->zen.disassemblySplitPinned) || wasBin);
  syncDockHeaderVisibility();
  syncViewMenuCheckStates();

  if (showDis && m_state->chrome.disassemblyView && !m_state->chrome.disassemblyView->isHidden()) {
    if (const auto it = m_state->debug.latestStates.find(m_state->debug.focusedRank); it != m_state->debug.latestStates.end()) {
      const RankState& focusedState = it->second;
      if (!focusedState.isRunning()) {
        const QString pcToken = focusedState.registers.value(16).section(QLatin1Char(' '), 0, 0).trimmed();
        bool pcOk = false;
        const uint64_t pcVal =
            pcToken.mid(pcToken.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive) ? 2 : 0).toULongLong(&pcOk, 16);
        if (pcOk && pcVal != 0ULL) {
          if (m_state->chrome.disassemblyView->toPlainText().trimmed().isEmpty() || m_state->chrome.disassemblyView->lineForAddress(pcVal) < 0) {
            if (m_state->debug.elfInspector && m_state->debug.elfInspector->isValid()) {
              const QString disasm = m_state->debug.elfInspector->disassembleRange(pcVal, 512, focusedState.currentFunction);
              if (!disasm.isEmpty() && m_state->chrome.disassemblyView->toPlainText() != disasm) {
                m_state->chrome.disassemblyView->updateDisassembly(disasm, m_state->debug.elfInspector->lastDecodedInstructions());
              }
            } else if (!focusedState.disassemblyText.isEmpty()) {
              m_state->chrome.disassemblyView->updateDisassembly(focusedState.disassemblyText);
            }
          }
          m_state->chrome.disassemblyView->setCurrentAddress(pcVal);
          m_state->chrome.disassemblyView->setActiveSteppingRank(m_state->debug.focusedRank, pcVal);
        }
      }
    }
  }
}

/** @brief Toggles the bottom console dock between standard height (260px) and maximized height (65%). */
void MainWindow::toggleMaximizeBottomConsole() {
  auto* mainVertSplitter = findChild<QSplitter*>(QStringLiteral("MainVerticalSplitter"));
  if (!mainVertSplitter) return;
  m_state->zen.bottomConsoleMaximized = !m_state->zen.bottomConsoleMaximized;
  const int totalH = (std::max)(mainVertSplitter->height(), 760);
  mainVertSplitter->setSizes(m_state->zen.bottomConsoleMaximized ? QList<int>{totalH * 32 / 100, totalH * 68 / 100}
                                                      : QList<int>{600, 260});
}

/** @brief Applies UI and Code/Disassembly typography settings live across the entire workstation. */
void MainWindow::applyTypographySettings(const QString& uiFamily, int uiSize,
                                         const QString& codeFamily, int codeSize) {
  QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
  if (!uiFamily.trimmed().isEmpty()) s.setValue("appearance/ui_font_family", uiFamily.trimmed());
  s.setValue("appearance/ui_font_size", std::clamp(uiSize, 7, 32));
  if (!codeFamily.trimmed().isEmpty()) s.setValue("appearance/code_font_family", codeFamily.trimmed());
  s.setValue("appearance/code_font_size", std::clamp(codeSize, 7, 48));
  s.sync();

  gridlock::core::managers::ThemeManager::instance().applyThemeAndFonts();
  propagateThemeToAllWidgets();
  if (m_state->chrome.editorTabManager) m_state->chrome.editorTabManager->rehighlightAllTabs();
  if (m_state->chrome.disassemblyView) m_state->chrome.disassemblyView->reloadStyle();
  if (m_state->chrome.projectExplorerWidget) m_state->chrome.projectExplorerWidget->reloadStyle();
  if (m_state->chrome.symbolsDockWidget) m_state->chrome.symbolsDockWidget->reloadStyle();
}

/** @brief Updates the status bar telemetry banner with active arch, rank, symbol, PC, and status. */
void MainWindow::updateStatusTelemetry(const QString& pcOrSeek, const QString& targetState) {
  if (!pcOrSeek.isEmpty()) m_state->debug.currentSeekOrPc = pcOrSeek;
  if (!targetState.isEmpty()) m_state->debug.currentTargetState = targetState;
  if (!m_state->chrome.statusTelemetryLabel) return;

  const int rank = m_state->debug.debugSessionActive ? activeSteppingRank() : m_state->debug.focusedRank;

  // Priority 1: live named target registers from active session; Priority 2: loaded ELF binary;
  // Priority 3: RegisterView effective architecture (remote attach without local ELF); fallback: "--".
  core::hpc::CpuArch arch = core::hpc::CpuArch::Unknown;
  if (m_state->debug.debugSessionActive) {
    if (m_state->debug.cachedRegisterSnapshots.contains(rank)) {
      QStringList regNames;
      for (const QJsonValue& v : m_state->debug.cachedRegisterSnapshots.value(rank)) {
        const QString rn = v.toObject().value(QStringLiteral("name")).toString();
        if (!rn.isEmpty()) regNames.append(rn);
      }
      arch = core::hpc::RegisterCatalog::detectArchitecture(regNames);
    }
    if (arch == core::hpc::CpuArch::Unknown) {
      if (const auto ftzIt = m_state->debug.cachedFtzDazSamples.constFind(rank);
          ftzIt != m_state->debug.cachedFtzDazSamples.constEnd() &&
          ftzIt.value().second != core::hpc::CpuArch::Unknown) {
        arch = ftzIt.value().second;
      }
    }
  }
  if (arch == core::hpc::CpuArch::Unknown && m_state->debug.elfInspector && m_state->debug.elfInspector->isValid()) {
    arch = core::hpc::RegisterCatalog::architectureFromElfMachine(m_state->debug.elfInspector->elfMachine());
  }
  if (arch == core::hpc::CpuArch::Unknown && m_state->debug.debugSessionActive && m_state->chrome.registerView) {
    arch = m_state->chrome.registerView->effectiveArchitecture();
  }

  // Parse active PC / seek address for static symbol resolution.
  uint64_t seekAddr = 0ULL;
  {
    const QString pcTok = m_state->debug.currentSeekOrPc.section(QLatin1Char(' '), 0, 0).trimmed();
    if (pcTok.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) {
      bool ok = false;
      const uint64_t parsed = pcTok.mid(2).toULongLong(&ok, 16);
      if (ok) seekAddr = parsed;
    }
  }

  // Priority 1: selected paused stack frame symbol (respecting explicit stripped frames);
  // Priority 2: ELF symbol covering active address; Priority 3: DisassemblyView active symbol.
  QString resolvedSymbol;
  bool frameExplicitlySelected = false;
  if (m_state->debug.debugSessionActive) {
    const auto& frames = m_state->debug.cachedStackFrames.value(rank);
    if (!frames.isEmpty()) {
      const int selLvl = m_state->debug.selectedFrameLevel.value(rank, 0);
      const StackFrameEntry* chosen = nullptr;
      for (const auto& fr : frames) {
        if (fr.level == selLvl) { chosen = &fr; break; }
      }
      if (!chosen && selLvl >= 0 && selLvl < frames.size()) chosen = &frames[selLvl];
      if (!chosen) chosen = &frames.first();
      if (chosen) {
        frameExplicitlySelected = true;
        resolvedSymbol = sanitizeDisasmSymbolName(chosen->function);
      }
    }
    if (!frameExplicitlySelected && resolvedSymbol.isEmpty()) {
      if (const auto stIt = m_state->debug.latestStates.find(rank); stIt != m_state->debug.latestStates.end()) {
        resolvedSymbol = sanitizeDisasmSymbolName(stIt->second.currentFunction);
      }
    }
  }
  if (resolvedSymbol.isEmpty() && seekAddr != 0ULL && m_state->debug.elfInspector && m_state->debug.elfInspector->isValid()) {
    QString exactMatch;
    for (const auto& sym : m_state->debug.elfInspector->symbols()) {
      if (sym.address == 0ULL || sym.name.isEmpty()) continue;
      if (sym.isFunction &&
          ((sym.size > 0ULL && seekAddr >= sym.address && seekAddr < (sym.address + sym.size)) ||
           seekAddr == sym.address)) {
        resolvedSymbol = sanitizeDisasmSymbolName(sym.name);
        if (!resolvedSymbol.isEmpty()) break;
      } else if (exactMatch.isEmpty() && sym.address == seekAddr) {
        exactMatch = sanitizeDisasmSymbolName(sym.name);
      }
    }
    if (resolvedSymbol.isEmpty()) resolvedSymbol = exactMatch;
  }
  if (resolvedSymbol.isEmpty() && seekAddr != 0ULL && m_state->chrome.disassemblyView &&
      m_state->chrome.disassemblyView->lineForAddress(seekAddr) >= 0) {
    resolvedSymbol = sanitizeDisasmSymbolName(m_state->chrome.disassemblyView->activeSymbol());
  }

  DisasmContextHeaderInputs inputs;
  inputs.arch = arch;
  inputs.debugSessionActive = m_state->debug.debugSessionActive;
  inputs.rank = rank;
  inputs.pcOrSeek = m_state->debug.currentSeekOrPc;
  inputs.symbolName = resolvedSymbol;
  inputs.targetState = m_state->debug.currentTargetState;

  const QString fullText = formatDisasmContextHeader(inputs);
  m_state->chrome.statusTelemetryLabel->setText(fullText);
  m_state->chrome.statusTelemetryLabel->setToolTip(fullText);
  m_state->chrome.statusTelemetryLabel->setProperty(
      "gl_elided_text",
      m_state->chrome.statusTelemetryLabel->fontMetrics().elidedText(
          fullText, Qt::ElideRight, (std::max)(0, m_state->chrome.statusTelemetryLabel->contentsRect().width())));
}

void MainWindow::updateGitBranchStatusBadge(const QString& branchDisplay, bool inGitRepo) {
  if (!m_state->chrome.statusGitBranchLabel) return;
  const QString badgeText = m_state->chrome.gitBranchProbe ? m_state->chrome.gitBranchProbe->currentStatusBadgeText()
                                             : (branchDisplay.trimmed().isEmpty()
                                                    ? QString()
                                                    : QStringLiteral("GIT: %1").arg(branchDisplay.trimmed()));
  if (!inGitRepo || badgeText.isEmpty()) {
    m_state->chrome.statusGitBranchLabel->clear();
    m_state->chrome.statusGitBranchLabel->setVisible(false);
    return;
  }
  m_state->chrome.statusGitBranchLabel->setText(badgeText);
  m_state->chrome.statusGitBranchLabel->setToolTip(tr("Active workspace VCS: %1").arg(badgeText));
  m_state->chrome.statusGitBranchLabel->setVisible(true);
}

void MainWindow::syncVcsStatusConfig() {
  if (!m_state->chrome.gitBranchProbe) return;
  const auto& cfg = gridlock::core::ConfigManager::instance();
  m_state->chrome.gitBranchProbe->setVcsExecutablePath(cfg.vcsExecutablePath());
  m_state->chrome.gitBranchProbe->setEnabled(cfg.showVcsStatusBadge());
}

/** @brief Synchronizes ServerRackDock and multi-rank selector visibility for single vs multi-rank runs. */
void MainWindow::syncRankCountChrome(int rankCount) {
  const int liveCoordRanks = (m_state->debug.coordinator && m_state->debug.coordinator->processCount() > 0) ? m_state->debug.coordinator->processCount() : 0;
  const int trackedRanks = static_cast<int>(m_state->debug.latestStates.size());
  const int ranks = (rankCount > 0) ? rankCount
                    : (((m_state->debug.debugSessionActive || m_state->debug.remoteAttachSession) && (liveCoordRanks > 0 || trackedRanks > 0))
                           ? (std::max)(liveCoordRanks, trackedRanks)
                           : (m_state->chrome.rankCountSpin ? m_state->chrome.rankCountSpin->value() : 1));
  const bool multi = (ranks > 1);
  const bool showMpiChrome = multi || m_state->debug.remoteAttachSession;
  const bool hideRight = (m_state->zen.workspacePerspective == WorkspacePerspective::Source && !m_state->debug.debugSessionActive && !m_state->debug.remoteAttachSession);
  auto* varsDock = findChild<QDockWidget*>(QStringLiteral("VariablesDock"));
  auto* cstackDock = findChild<QDockWidget*>(QStringLiteral("CallStackDock"));
  auto* rackDock = findChild<QDockWidget*>(QStringLiteral("ServerRackDock"));
  if (rackDock && !isDockFloating(rackDock)) {
    const bool wasRackHidden = rackDock->isHidden();
    const bool showRack = !hideRight && showMpiChrome;
    rackDock->setVisible(showRack);
    if (!hideRight && cstackDock && !isDockFloating(cstackDock) && (!showRack || wasRackHidden)) {
      cstackDock->raise();
    }
  }
  if (!hideRight && varsDock && cstackDock && !isDockFloating(varsDock) && !isDockFloating(cstackDock)) {
    resizeDocks({varsDock, cstackDock}, {550, 450}, Qt::Vertical);
  }
  for (const QString& id : {QStringLiteral("variablesScopeLabel"), QStringLiteral("variablesRankSelector"),
                            QStringLiteral("gdbConsoleTargetLabel"), QStringLiteral("gdbConsoleRankCombo"),
                            QStringLiteral("evaluatorRankCombo"), QStringLiteral("memProfileRankCombo")}) {
    if (QWidget* w = findChild<QWidget*>(id)) w->setVisible(showMpiChrome);
  }
  if (m_state->chrome.programOutputRankFilter) m_state->chrome.programOutputRankFilter->setVisible(showMpiChrome);
  const bool active = m_state->debug.debugSessionActive || (m_state->debug.coordinator && m_state->debug.coordinator->processCount() > 0);
  const bool showTbMulti = (active && multi) || (multi && m_state->zen.workspacePerspective == WorkspacePerspective::Debug);
  if (m_state->chrome.executionScopeAction) m_state->chrome.executionScopeAction->setVisible(showTbMulti);
  if (auto* paTbAct = findChild<QAction*>(QStringLiteral("actionToolbarPauseAllRanks"))) paTbAct->setVisible(showTbMulti);
  if (m_state->chrome.expressionEvaluatorWidget) m_state->chrome.expressionEvaluatorWidget->setAvailableRankCount(ranks);
  syncDockHeaderVisibility();
}

}  // namespace gridlock::ui
