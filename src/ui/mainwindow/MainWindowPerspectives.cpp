/**
 * @file MainWindowPerspectives.cpp
 * @brief Workspace perspectives, typography/theme propagation, status telemetry, and doc screenshots.
 *
 * Implements MainWindow::setWorkspacePerspective, toggleMaximizeBottomConsole,
 * applyTypographySettings, propagateThemeToAllWidgets, areAllChromeToolbarsAndDockHeadersThemeAligned,
 * syncRankCountChrome, updateStatusTelemetry, and captureDocumentationScreenshots.
 */

#include "MainWindow.hpp"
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
  if (m_editorViewMode != EditorViewMode::SplitSourceAsm && !m_disassemblySplitPinned) return;
  auto* sp = findChild<QSplitter*>(QStringLiteral("MasterHorizontalSplitter"));
  if (!sp || !m_editorTabManager || !m_disassemblyView) return;
  if (m_editorTabManager->isHidden() || m_disassemblyView->isHidden()) return;
  const QList<int> sz = sp->sizes();
  if (sz.size() == 2 && sz[0] > 40 && sz[1] > 40) {
    m_savedSplitSourceRatio =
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
  setBtn(m_perspSourceBtn, m_workspacePerspective == WorkspacePerspective::Source);
  setBtn(m_perspDebugBtn, m_workspacePerspective == WorkspacePerspective::Debug);
  setBtn(m_perspBinaryBtn, m_workspacePerspective == WorkspacePerspective::Binary);

  auto setAct = [this](const QString& obj, bool on) {
    if (auto* a = findChild<QAction*>(obj)) {
      const bool prev = a->blockSignals(true);
      a->setChecked(on);
      a->blockSignals(prev);
    }
  };
  setAct(QStringLiteral("actionViewModeSource"), m_editorViewMode == EditorViewMode::SourceOnly);
  setAct(QStringLiteral("actionViewModeSplit"), m_editorViewMode == EditorViewMode::SplitSourceAsm);
  setAct(QStringLiteral("actionViewModeAsmCfg"), m_editorViewMode == EditorViewMode::AsmCfgOnly);
  setAct(QStringLiteral("actionViewModeDecompiler"), m_editorViewMode == EditorViewMode::DecompilerOnly);
  setAct(QStringLiteral("actionViewModeBinary"), m_editorViewMode == EditorViewMode::BinaryHex);
}

void MainWindow::setEditorViewMode(EditorViewMode mode) {
  m_preAutoAsmViewMode.reset();
  applyEditorViewModeInternal(mode, false);
}

void MainWindow::applyEditorViewModeInternal(EditorViewMode mode, bool preserveAutoAsmBackup) {
  if (m_zenModeActive && mode != EditorViewMode::SourceOnly) {
    // Keep pure SourceOnly layout while ZEN Editing Mode is active;
    // update the saved view mode so exiting ZEN restores the requested layout.
    m_zenSavedEditorViewMode = mode;
    return;
  }
  if (!preserveAutoAsmBackup) m_preAutoAsmViewMode.reset();
  recordCurrentSplitRatio();

  auto* masterSplitter = findChild<QSplitter*>(QStringLiteral("MasterHorizontalSplitter"));
  auto* navTb = findChild<QToolBar*>(QStringLiteral("AddressNavToolbar"));
  auto* mainTb = findChild<QToolBar*>(QStringLiteral("MainToolbar"));
  m_editorViewMode = mode;

  if (mode == EditorViewMode::SourceOnly) {
    m_disassemblySplitPinned = false;
    m_disassemblySplitOrientationOverride.reset();
    if (m_toggleDisassemblySplitAction) {
      const bool prev = m_toggleDisassemblySplitAction->blockSignals(true);
      m_toggleDisassemblySplitAction->setChecked(false);
      m_toggleDisassemblySplitAction->blockSignals(prev);
    }
    setWorkspacePerspective(WorkspacePerspective::Source);
    if (m_editorTabManager) { m_editorTabManager->setMinimumWidth(120); m_editorTabManager->setVisible(true); }
    if (m_disassemblyView) { m_disassemblyView->setMinimumWidth(0); m_disassemblyView->hide(); }
    if (m_disassemblyPlaceholder) { m_disassemblyPlaceholder->setMinimumWidth(0); m_disassemblyPlaceholder->hide(); }
    if (masterSplitter) {
      masterSplitter->setOrientation(Qt::Horizontal);
      masterSplitter->setSizes({(std::max)(masterSplitter->width(), 800), 0});
    }
    syncViewModeControls();
    syncViewMenuCheckStates();
    return;
  }

  if (mode == EditorViewMode::SplitSourceAsm) {
    m_disassemblySplitPinned = false;
    setWorkspacePerspective(WorkspacePerspective::Debug, /*forceCodeMode=*/true);
    syncViewModeControls();
    syncViewMenuCheckStates();
    return;
  }

  // Binary-only modes: AsmCfgOnly, DecompilerOnly, BinaryHex
  m_disassemblySplitPinned = false;
  m_workspacePerspective = WorkspacePerspective::Binary;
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
  if (m_editorTabManager) m_editorTabManager->hide();
  if (DisassemblyView* dv = ensureDisassemblyView()) {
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
  if (MemView* mv = ensureMemView()) activateBottomTab(mv);
  syncRankCountChrome();
  syncDisassemblyDecompilerVisibility(false);
  syncDockHeaderVisibility();
  syncViewModeControls();
  syncViewMenuCheckStates();
}

void MainWindow::autoSurfaceAssemblyInspectionDocks() {
  if (m_customLayoutLocked) return;
  if (auto* regsDock = findChild<QDockWidget*>(QStringLiteral("RegisterViewDock"))) {
    if (!isDockFloating(regsDock)) regsDock->setVisible(true);
    regsDock->raise();
  }
  if (RegisterView* rv = ensureRegisterView()) {
    if (m_elfInspector && m_elfInspector->isValid() &&
        rv->detectedArchitecture() == core::hpc::CpuArch::Unknown) {
      rv->setTargetElfMachine(m_elfInspector->elfMachine());
    }
    rv->expandPrimaryCpuGroups();
  }
  if (MemView* mv = ensureMemView()) {
    activateBottomTab(mv);
    if (!m_initialAsmMemSyncDone && !mv->hasPinnedWatchAddress()) {
      bool spOk = false;
      const uint64_t spVal = m_registerView ? m_registerView->stackPointerValue(&spOk) : 0ULL;
      core::hpc::CpuArch arch = m_registerView ? m_registerView->effectiveArchitecture()
                                               : core::hpc::CpuArch::Unknown;
      if (arch == core::hpc::CpuArch::Unknown && m_elfInspector && m_elfInspector->isValid()) {
        arch = core::hpc::RegisterCatalog::architectureFromElfMachine(m_elfInspector->elfMachine());
      }
      const QString spExpr = core::hpc::RegisterCatalog::stackPointerRegisterName(arch);
      if (spOk && spVal != 0ULL) {
        if (mv->syncStackPointerIfUnpinned(spVal, spExpr)) {
          m_initialAsmMemSyncDone = true;
        }
      } else if (m_debugSessionActive) {
        if (mv->syncStackPointerIfUnpinned(0ULL, spExpr)) {
          m_initialAsmMemSyncDone = true;
        }
      }
    }
  }
}

void MainWindow::handleStoppedFrameViewMode(bool asmStep, int rankId, uint64_t pcVal, const QString& funcName) {
  if (asmStep) {
    if (m_customLayoutLocked) return;
    if (!m_preAutoAsmViewMode.has_value()) {
      m_preAutoAsmViewMode = m_editorViewMode;
    }
    if (m_stepModeController.isAssemblySourceFrame()) {
      if (m_editorViewMode == EditorViewMode::SourceOnly) {
        applyEditorViewModeInternal(EditorViewMode::SplitSourceAsm, true);
      }
    } else if (m_editorViewMode == EditorViewMode::SourceOnly && !m_disassemblySplitPinned) {
      applyEditorViewModeInternal(EditorViewMode::AsmCfgOnly, true);
    }
    if (pcVal != 0ULL) focusDisassemblyFallbackForStop(rankId, pcVal, funcName);
    autoSurfaceAssemblyInspectionDocks();
  } else if (m_preAutoAsmViewMode.has_value() && !m_customLayoutLocked) {
    const EditorViewMode saved = *m_preAutoAsmViewMode;
    m_preAutoAsmViewMode.reset();
    applyEditorViewModeInternal(saved, false);
  }
}

/** @brief Switches workstation between Source, Debug, Binary, and MPI without force-redocking floating panels. */
void MainWindow::setWorkspacePerspective(WorkspacePerspective perspective, bool forceCodeMode) {
  if (m_zenModeActive) return;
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
  if (m_disassemblyView) m_disassemblyView->setMinimumWidth(120);

  const bool wasBin = (m_workspacePerspective == WorkspacePerspective::Binary);
  const bool perspChanged = (m_workspacePerspective != perspective);
  m_workspacePerspective = perspective;
  if (perspChanged) markSessionDirty();
  ensureTwoZoneRightDocks(false);

  if (m_projectExplorerWidget) {
    m_projectExplorerWidget->setBinaryTabsVisible(false);
    if (QWidget* hdr = m_projectExplorerWidget->titleBarWidget()) {
      if (auto* titleLbl = hdr->findChild<QLabel*>()) {
        titleLbl->setText(QStringLiteral("PROJECT / FILES"));
      }
    }
  }

  const bool hideIdleRight = (m_workspacePerspective == WorkspacePerspective::Source && !m_debugSessionActive);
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
      m_disassemblySplitPinned ||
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
      m_bottomConsoleMaximized = false;
    }
  };
  switch (perspective) {
    case WorkspacePerspective::Binary:
      if (m_disassemblySplitPinned) {
        m_editorViewMode = EditorViewMode::SplitSourceAsm;
        syncDisassemblySplitLayout();
      } else {
        m_editorViewMode = EditorViewMode::BinaryHex;
        if (m_editorTabManager) m_editorTabManager->setVisible(false);
        if (DisassemblyView* dv = ensureDisassemblyView()) { dv->setMinimumWidth(120); dv->setVisible(true); dv->setSplitGraphDecompilerMode(true); }
        if (masterSplitter) { masterSplitter->setOrientation(Qt::Horizontal); masterSplitter->setSizes({0, (std::max)(width() - 360, 640)}); }
        if (MemView* mv = ensureMemView()) activateBottomTab(mv);
      }
      break;
    case WorkspacePerspective::Debug:
      if (m_disassemblySplitPinned) {
        m_editorViewMode = EditorViewMode::SplitSourceAsm;
        syncDisassemblySplitLayout();
      } else {
        m_editorViewMode = showDis ? EditorViewMode::SplitSourceAsm : EditorViewMode::SourceOnly;
        if (m_editorTabManager) { m_editorTabManager->setMinimumWidth(120); m_editorTabManager->setVisible(true); }
        DisassemblyView* dv = showDis ? ensureDisassemblyView() : m_disassemblyView;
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
          const int leftW = (std::max)(140, static_cast<int>(std::round(total * m_savedSplitSourceRatio)));
          const int rightW = (std::max)(140, total - leftW);
          masterSplitter->setSizes(showDis ? QList<int>{leftW, rightW} : QList<int>{total, 0});
        }
      }
      ensureMainVertInitialized();
      break;
    case WorkspacePerspective::Source:
      if (m_disassemblySplitPinned) {
        m_editorViewMode = EditorViewMode::SplitSourceAsm;
        syncDisassemblySplitLayout();
      } else {
        m_editorViewMode = EditorViewMode::SourceOnly;
        if (m_editorTabManager) { m_editorTabManager->setMinimumWidth(120); m_editorTabManager->setVisible(true); }
        if (m_disassemblyView) { m_disassemblyView->setMinimumWidth(0); m_disassemblyView->setVisible(false); }
        if (m_disassemblyPlaceholder) { m_disassemblyPlaceholder->setMinimumWidth(0); m_disassemblyPlaceholder->setVisible(false); }
        if (masterSplitter) { masterSplitter->setOrientation(Qt::Horizontal); masterSplitter->setSizes({(std::max)(masterSplitter->width(), 1020), 0}); }
      }
      ensureMainVertInitialized();
      break;
  }

  syncViewModeControls();
  syncRankCountChrome();
  syncDisassemblyDecompilerVisibility((perspective == WorkspacePerspective::Binary && !m_disassemblySplitPinned) || wasBin);
  syncDockHeaderVisibility();
  syncViewMenuCheckStates();

  if (showDis && m_disassemblyView && !m_disassemblyView->isHidden()) {
    if (const auto it = m_latestStates.find(m_focusedRank); it != m_latestStates.end()) {
      const RankState& focusedState = it->second;
      if (!focusedState.isRunning()) {
        const QString pcToken = focusedState.registers.value(16).section(QLatin1Char(' '), 0, 0).trimmed();
        bool pcOk = false;
        const uint64_t pcVal =
            pcToken.mid(pcToken.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive) ? 2 : 0).toULongLong(&pcOk, 16);
        if (pcOk && pcVal != 0ULL) {
          if (m_disassemblyView->toPlainText().trimmed().isEmpty() || m_disassemblyView->lineForAddress(pcVal) < 0) {
            if (m_elfInspector && m_elfInspector->isValid()) {
              const QString disasm = m_elfInspector->disassembleRange(pcVal, 512, focusedState.currentFunction);
              if (!disasm.isEmpty() && m_disassemblyView->toPlainText() != disasm) {
                m_disassemblyView->updateDisassembly(disasm, m_elfInspector->lastDecodedInstructions());
              }
            } else if (!focusedState.disassemblyText.isEmpty()) {
              m_disassemblyView->updateDisassembly(focusedState.disassemblyText);
            }
          }
          m_disassemblyView->setCurrentAddress(pcVal);
          m_disassemblyView->setActiveSteppingRank(m_focusedRank, pcVal);
        }
      }
    }
  }
}

/** @brief Toggles the bottom console dock between standard height (260px) and maximized height (65%). */
void MainWindow::toggleMaximizeBottomConsole() {
  auto* mainVertSplitter = findChild<QSplitter*>(QStringLiteral("MainVerticalSplitter"));
  if (!mainVertSplitter) return;
  m_bottomConsoleMaximized = !m_bottomConsoleMaximized;
  const int totalH = (std::max)(mainVertSplitter->height(), 760);
  mainVertSplitter->setSizes(m_bottomConsoleMaximized ? QList<int>{totalH * 32 / 100, totalH * 68 / 100}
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
  if (m_editorTabManager) m_editorTabManager->rehighlightAllTabs();
  if (m_disassemblyView) m_disassemblyView->reloadStyle();
  if (m_projectExplorerWidget) m_projectExplorerWidget->reloadStyle();
  if (m_symbolsDockWidget) m_symbolsDockWidget->reloadStyle();
}

/** @brief Updates the status bar telemetry banner with active rank, PC, and status. */
void MainWindow::updateStatusTelemetry(const QString& pcOrSeek, const QString& targetState) {
  if (!pcOrSeek.isEmpty()) m_currentSeekOrPc = pcOrSeek;
  if (!targetState.isEmpty()) m_currentTargetState = targetState;
  if (m_statusTelemetryLabel) {
    QString fullText;
    if (m_debugSessionActive) {
      const int rank = activeSteppingRank();
      const QString role = (rank == 0) ? QStringLiteral("COORDINATOR") : QStringLiteral("WORKER");
      fullText = QStringLiteral("ARCH: x86_64 | [STEPPING: RANK %1] | RANK %1 [%2] | sym.main @ %3 | STATUS: %4")
                     .arg(rank).arg(role).arg(m_currentSeekOrPc).arg(m_currentTargetState);
    } else {
      fullText = QStringLiteral("ARCH: x86_64 | MPI RANK: %1 | PC/SEEK: %2 | STATUS: %3")
                     .arg(m_focusedRank).arg(m_currentSeekOrPc).arg(m_currentTargetState);
    }
    m_statusTelemetryLabel->setText(fullText);
    m_statusTelemetryLabel->setToolTip(fullText);
    m_statusTelemetryLabel->setProperty(
        "gl_elided_text",
        m_statusTelemetryLabel->fontMetrics().elidedText(
            fullText, Qt::ElideRight, (std::max)(0, m_statusTelemetryLabel->contentsRect().width())));
  }
}

void MainWindow::updateGitBranchStatusBadge(const QString& branchDisplay, bool inGitRepo) {
  if (!m_statusGitBranchLabel) return;
  const QString badgeText = m_gitBranchProbe ? m_gitBranchProbe->currentStatusBadgeText()
                                             : (branchDisplay.trimmed().isEmpty()
                                                    ? QString()
                                                    : QStringLiteral("GIT: %1").arg(branchDisplay.trimmed()));
  if (!inGitRepo || badgeText.isEmpty()) {
    m_statusGitBranchLabel->clear();
    m_statusGitBranchLabel->setVisible(false);
    return;
  }
  m_statusGitBranchLabel->setText(badgeText);
  m_statusGitBranchLabel->setToolTip(tr("Active workspace VCS: %1").arg(badgeText));
  m_statusGitBranchLabel->setVisible(true);
}

void MainWindow::syncVcsStatusConfig() {
  if (!m_gitBranchProbe) return;
  const auto& cfg = gridlock::core::ConfigManager::instance();
  m_gitBranchProbe->setVcsExecutablePath(cfg.vcsExecutablePath());
  m_gitBranchProbe->setEnabled(cfg.showVcsStatusBadge());
}

/** @brief Synchronizes ServerRackDock and multi-rank selector visibility for single vs multi-rank runs. */
void MainWindow::syncRankCountChrome(int rankCount) {
  const int liveCoordRanks = (m_coordinator && m_coordinator->processCount() > 0) ? m_coordinator->processCount() : 0;
  const int trackedRanks = static_cast<int>(m_latestStates.size());
  const int ranks = (rankCount > 0) ? rankCount
                    : (((m_debugSessionActive || m_remoteAttachSession) && (liveCoordRanks > 0 || trackedRanks > 0))
                           ? (std::max)(liveCoordRanks, trackedRanks)
                           : (m_rankCountSpin ? m_rankCountSpin->value() : 1));
  const bool multi = (ranks > 1);
  const bool showMpiChrome = multi || m_remoteAttachSession;
  const bool hideRight = (m_workspacePerspective == WorkspacePerspective::Source && !m_debugSessionActive && !m_remoteAttachSession);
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
  if (m_programOutputRankFilter) m_programOutputRankFilter->setVisible(showMpiChrome);
  const bool active = m_debugSessionActive || (m_coordinator && m_coordinator->processCount() > 0);
  const bool showTbMulti = (active && multi) || (multi && m_workspacePerspective == WorkspacePerspective::Debug);
  if (m_executionScopeAction) m_executionScopeAction->setVisible(showTbMulti);
  if (auto* paTbAct = findChild<QAction*>(QStringLiteral("actionToolbarPauseAllRanks"))) paTbAct->setVisible(showTbMulti);
  if (m_expressionEvaluatorWidget) m_expressionEvaluatorWidget->setAvailableRankCount(ranks);
  syncDockHeaderVisibility();
}

QString MainWindow::currentThemeStyleSignature() {
  auto& tm = gridlock::core::ThemeManager::instance();
  const bool reducedMotion = core::ConfigManager::instance().reducedMotion();
  const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
  const QString codeStack = gridlock::core::ThemeManager::codeFontCssStack();
  const qreal uiPt = gridlock::core::ThemeManager::uiFont().pointSizeF();
  const qreal codePt = gridlock::core::ThemeManager::codeFont().pointSizeF();
  const QString swatches =
      gridlock::core::ThemeManager::themeSwatchColors(tm.activeThemeId()).join(QLatin1Char(','));
  return QStringLiteral("%1|%2|%3|%4|%5|%6|%7")
      .arg(tm.activeThemeId(), swatches, uiStack, codeStack, QString::number(uiPt, 'g', 4),
           QString::number(codePt, 'g', 4))
      .arg(reducedMotion ? 1 : 0);
}

/** @brief Propagates the active ThemeManager palette across all chrome toolbars, dock headers, and views. */
void MainWindow::propagateThemeToAllWidgets() {
  auto& tm = gridlock::core::ThemeManager::instance();
  const QString themeSig = currentThemeStyleSignature();
  if (m_appliedThemeSignature == themeSig) {
    return;
  }
  const bool skipConstructedChildReload =
      m_appliedThemeSignature.isEmpty() && !m_constructedThemeSignature.isEmpty() &&
      (m_constructedThemeSignature == themeSig);
  m_appliedThemeSignature = themeSig;
  setProperty("gl_applied_theme_sig", themeSig);
  setProperty("gridlock_applied_theme_gen", static_cast<qulonglong>(tm.themeGeneration()));

  const bool prevUpdatesEnabled = updatesEnabled();
  setUpdatesEnabled(false);
  auto restoreUpdates = qScopeGuard([this, prevUpdatesEnabled]() { setUpdatesEnabled(prevUpdatesEnabled); });

  const auto pal = tm.paletteForTheme(tm.activeThemeId());
  const bool isDark = pal.isDark;
  const bool reducedMotion = core::ConfigManager::instance().reducedMotion();
  static const int defaultFlashMs = []() {
    const int cur = QApplication::cursorFlashTime();
    return cur > 0 ? cur : 1000;
  }();
  QApplication::setCursorFlashTime(reducedMotion ? 0 : defaultFlashMs);
  for (auto* vp : findChildren<editor::EditorViewport*>()) {
    if (vp) vp->set_reduced_motion(reducedMotion);
  }
  setDockOptions(reducedMotion ? (dockOptions() & ~QMainWindow::AnimatedDocks)
                               : (dockOptions() | QMainWindow::AnimatedDocks));
  for (Qt::UIEffect eff : {Qt::UI_AnimateMenu, Qt::UI_FadeMenu, Qt::UI_AnimateCombo,
                           Qt::UI_AnimateTooltip, Qt::UI_FadeTooltip, Qt::UI_AnimateToolBox}) {
    QApplication::setEffectEnabled(eff, !reducedMotion);
  }
  for (auto* tv : findChildren<QTreeView*>()) {
    if (tv) tv->setAnimated(!reducedMotion);
  }

  const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack(), codeStack = gridlock::core::ThemeManager::codeFontCssStack();
  const qreal uiPt = gridlock::core::ThemeManager::uiFont().pointSizeF(), codePt = gridlock::core::ThemeManager::codeFont().pointSizeF();
  const QString uiPtStr = QString::number(uiPt, 'g', 4), codePtStr = QString::number(codePt, 'g', 4),
                perspPtStr = QString::number((std::max)(8.5, uiPt - 1.0), 'g', 4);
  const QFont uiMetricFont = gridlock::core::ThemeManager::uiFont();
  const QFontMetrics uiFm(uiMetricFont);
  const int tbBtnH = (std::max)(24, uiFm.height() + 8), tbFixedH = (std::max)(26, uiFm.height() + 10),
            tbBarH = (std::max)(28, tbFixedH + 2), tabMinH = (std::max)(22, uiFm.height() + 8),
            bottomCtrlMinH = (std::max)(20, uiFm.height() + 6), hdrBtnPx = (std::max)(18, qRound(uiPt) + 8);
  QFont selFont = uiMetricFont;
  selFont.setItalic(false);
  selFont.setWeight(QFont::Medium);
  const QFontMetrics selFm(selFont);
  const int rankSpinW = (std::max)(80, selFm.horizontalAdvance(QStringLiteral("np: 1024")) + 27);
  const int targetSelW = (std::max)(165, selFm.horizontalAdvance(QStringLiteral("inspection_demo (MPI)")) + 23);
  const int launchCfgW = (std::max)(96, selFm.horizontalAdvance(QStringLiteral("Debug MPI (8)")) + 28);
  const int execScopeW = (std::max)(115, selFm.horizontalAdvance(QStringLiteral("Workers (1..N-1)")) + 15);
  const int seekMinW = (std::max)(60, selFm.horizontalAdvance(QStringLiteral("0x401120")) + 8);
  const int seekMaxW = (std::max)(150, selFm.horizontalAdvance(QStringLiteral("0x00007fff80401120")) + 24);

  if (auto* mainToolBar = findChild<QToolBar*>(QStringLiteral("MainToolbar"))) {
    const QString runCheckedBg = isDark ? QColor(pal.successHex).darker(150).name() : pal.accentHex;
    const QString runCheckedFg = pal.contrastTextFor(runCheckedBg);
    mainToolBar->setMovable(true);
    mainToolBar->setMinimumHeight(mainToolBar->orientation() == Qt::Horizontal ? tbBarH : 0);
    mainToolBar->setMaximumHeight(QWIDGETSIZE_MAX);
    mainToolBar->setIconSize(QSize(12, 12));
    mainToolBar->setStyleSheet(QStringLiteral(
        "QToolBar#MainToolbar { background-color: %1; border-bottom: 1px solid %2; spacing: 1px; padding: 0px 2px; min-height: %15px; font-family: %9; font-size: %13pt; }"
        "QToolBar#MainToolbar::handle { background-color: %2; width: 3px; margin: 4px 1px; border-radius: 1px; }"
        "QToolBar#MainToolbar::separator { background-color: %2; width: 1px; margin: 4px 3px; }"
        "QToolBar#MainToolbar QLabel { background: transparent; color: %3; font-family: %9; font-size: %13pt; font-weight: 700; font-style: normal; padding: 0px 2px; border: none; }"
        "QToolBar#MainToolbar QComboBox { background-color: %4; color: %3; border: 1px solid %2; border-radius: 4px; padding: 0px 5px; margin: 0px; min-height: %16px; font-family: %9; font-size: %13pt; font-weight: 500; }"
        "QToolBar#MainToolbar QSpinBox, #toolbarRankSpin { background-color: %4; color: %3; border: 1px solid %2; border-radius: 4px; padding: 0px 16px 0px 5px; margin: 0px; min-height: %16px; font-family: %9; font-size: %13pt; font-weight: 500; }"
        "QToolBar#MainToolbar QSpinBox::up-button, QToolBar#MainToolbar QSpinBox::down-button { width: 13px; margin-right: 1px; }"
        "QToolBar#MainToolbar QToolButton, QToolBar#MainToolbar QPushButton { background-color: %1; color: %3; border: 1px solid %2; border-radius: 4px; padding: 2px 4px; margin: 0px; min-width: 0px; min-height: %16px; font-family: %9; font-size: %13pt; font-weight: 600; text-transform: none; }"
        "QToolBar#MainToolbar QToolButton[popupMode=\"1\"], QToolBar#MainToolbar QToolButton[popupMode=\"2\"] { padding: 2px 20px 2px 5px; }"
        "QToolBar#MainToolbar QToolButton::menu-button { width: 16px; border-left: 1px solid %2; subcontrol-origin: padding; subcontrol-position: top right; }"
        "QToolBar#MainToolbar QToolButton::menu-arrow { width: 10px; height: 10px; }"
        "QToolBar#MainToolbar QToolButton::menu-indicator { subcontrol-origin: padding; subcontrol-position: center right; right: 5px; }"
        "QToolBar#MainToolbar QToolButton#toolbarStepOverBtn, QToolBar#MainToolbar QToolButton#toolbarStepOutBtn, "
        "QToolBar#MainToolbar QToolButton#toolbarRunToCursorBtn, "
        "QToolBar#MainToolbar QToolButton#toolbarPauseBtn, QToolBar#MainToolbar QToolButton#toolbarPauseAllRanksBtn, "
        "QToolBar#MainToolbar QToolButton#toolbarStopBtn, QToolBar#MainToolbar QPushButton#toolbarRecordHistoryBtn { padding: 2px 4px; }"
        "QToolBar#MainToolbar QPushButton#toolbarSearchEverywhereBtn { min-width: 0px; min-height: %16px; padding: 2px 6px; }"
        "QToolBar#MainToolbar QPushButton#navBackButton, QToolBar#MainToolbar QPushButton#navForwardButton { padding: 2px 4px; font-weight: 700; }"
        "QToolBar#MainToolbar QPushButton#perspectiveSourceBtn, QToolBar#MainToolbar QPushButton#perspectiveDebugBtn, "
        "QToolBar#MainToolbar QPushButton#perspectiveBinaryBtn { "
        "background-color: %1; color: %3; border: 1px solid %2; border-radius: 3px; padding: 2px 4px; margin: 0px; min-width: 0px; "
        "font-family: %9; font-size: %14pt; font-weight: 700; min-height: %16px; text-transform: none; }"
        "QToolBar#MainToolbar QPushButton#perspectiveSourceBtn:hover, QToolBar#MainToolbar QPushButton#perspectiveDebugBtn:hover, "
        "QToolBar#MainToolbar QPushButton#perspectiveBinaryBtn:hover { background-color: %2; color: %3; border: 1px solid %5; }"
        "QToolBar#MainToolbar QPushButton#perspectiveSourceBtn:checked, QToolBar#MainToolbar QPushButton#perspectiveDebugBtn:checked, "
        "QToolBar#MainToolbar QPushButton#perspectiveBinaryBtn:checked { background-color: %5; color: %10; border: 1px solid %5; }"
        "QToolBar#MainToolbar QPushButton#perspectiveSourceBtn:focus, QToolBar#MainToolbar QPushButton#perspectiveDebugBtn:focus, "
        "QToolBar#MainToolbar QPushButton#perspectiveBinaryBtn:focus { border: 1.5px solid %5; outline: none; }"
        "QToolBar#MainToolbar QToolButton:hover:enabled, QToolBar#MainToolbar QPushButton:hover:enabled { background-color: %2; border: 1px solid %5; color: %3; }"
        "QToolBar#MainToolbar QToolButton:pressed:enabled, QToolBar#MainToolbar QPushButton:pressed:enabled { background-color: %4; border: 1px solid %5; }"
        "QToolBar#MainToolbar QToolButton:checked, QToolBar#MainToolbar QPushButton:checked { background-color: %6; color: %8; border: 1px solid %5; font-weight: 600; }"
        "QToolBar#MainToolbar QToolButton:focus, QToolBar#MainToolbar QPushButton:focus, QToolBar#MainToolbar QComboBox:focus, "
        "QToolBar#MainToolbar QSpinBox:focus, #toolbarRankSpin:focus { border: 1.5px solid %5; outline: none; }"
        "QToolBar#MainToolbar QToolButton:disabled, QToolBar#MainToolbar QPushButton:disabled { background-color: %1; color: %7; border: 1px solid %2; }"
        "QToolBar#MainToolbar QToolButton#toolbarRunTargetBtn { background-color: %5; color: %10; border: 1px solid %5; padding: 2px 7px; }"
        "QToolBar#MainToolbar QToolButton#toolbarRunTargetBtn:hover:enabled { background-color: %5; color: %10; border: 1px solid %3; }"
        "QToolBar#MainToolbar QToolButton#toolbarRunTargetBtn:focus { border: 1.5px solid %3; outline: none; }"
        "QToolBar#MainToolbar QToolButton#toolbarRunTargetBtn:checked { background-color: %11; color: %12; border: 1px solid %5; }"
        "QToolBar#MainToolbar QToolButton#toolbarRunTargetBtn:disabled { background-color: %2; color: %7; border: 1px solid %2; }"
        "QToolBar#MainToolbar QToolButton[execSize=\"compact\"] { padding: 1px 3px; }"
        "QToolBar#MainToolbar QToolButton[execSize=\"standard\"] { padding: 2px 4px; }"
        "QToolBar#MainToolbar QToolButton[execSize=\"large\"] { padding: 3px 7px; }"
        "QToolBar#MainToolbar QToolButton[popupMode=\"1\"][execSize=\"compact\"] { padding: 1px 19px 1px 4px; }"
        "QToolBar#MainToolbar QToolButton[popupMode=\"1\"][execSize=\"standard\"] { padding: 2px 20px 2px 5px; }"
        "QToolBar#MainToolbar QToolButton[popupMode=\"1\"][execSize=\"large\"] { padding: 3px 23px 3px 8px; }")
        .arg(pal.headerHex, pal.borderHex, pal.textHex, pal.canvasHex, pal.accentHex,
             isDark ? pal.successBgHex : pal.accentHex, pal.disabledTextHex,
             isDark ? pal.contrastLightTextHex : pal.accentTextHex, uiStack)
        .arg(pal.accentTextHex, runCheckedBg, runCheckedFg, uiPtStr, perspPtStr)
        .arg(tbBarH).arg(tbBtnH));
    for (QToolButton* btn : mainToolBar->findChildren<QToolButton*>()) { btn->setFixedHeight(tbFixedH); btn->setAttribute(Qt::WA_AlwaysShowToolTips, true); }
    for (QPushButton* btn : mainToolBar->findChildren<QPushButton*>()) {
      btn->setFixedHeight(tbFixedH);
      btn->setAttribute(Qt::WA_AlwaysShowToolTips, true);
    }
    if (m_rankCountSpin) { m_rankCountSpin->setFont(selFont); m_rankCountSpin->setFixedSize(rankSpinW, tbFixedH); }
    if (m_targetSelector) { m_targetSelector->setFont(selFont); m_targetSelector->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed); m_targetSelector->setFixedSize(targetSelW, tbFixedH); }
    if (m_launchConfigSelector) { m_launchConfigSelector->setFont(selFont); m_launchConfigSelector->setFixedSize(launchCfgW, tbFixedH); }
    if (m_executionScopeCombo) { m_executionScopeCombo->setFont(selFont); m_executionScopeCombo->setFixedSize(execScopeW, tbFixedH); }
    if (m_runAction) if (QWidget* runBtn = mainToolBar->widgetForAction(m_runAction)) { runBtn->setObjectName(QStringLiteral("toolbarRunTargetBtn")); runBtn->setFixedHeight(tbFixedH); }
    applyExecutionToolbarStyle();
    if (QLayout* tbLay = mainToolBar->layout()) { tbLay->invalidate(); tbLay->activate(); }
  }

  const int navBarH = DynamicAddressRibbonFilter::ribbonBarHeight();
  if (auto* navToolBar = findChild<QToolBar*>(QStringLiteral("AddressNavToolbar"))) {
    navToolBar->setMovable(true);
    navToolBar->setMinimumHeight(navBarH + 2);
    navToolBar->setMaximumHeight(QWIDGETSIZE_MAX);
    navToolBar->setStyleSheet(QStringLiteral("QToolBar#AddressNavToolbar { background-color: %1; border-bottom: 1px solid %2; padding: 0px; margin: 0px; } QToolBar#AddressNavToolbar::handle { background-color: %2; width: 4px; margin: 3px 2px; border-radius: 1px; }").arg(pal.headerHex, pal.borderHex));
  }
  if (m_addressNavBar) {
    m_addressNavBar->setFixedHeight(navBarH);
    QPalette np = m_addressNavBar->palette();
    np.setColor(QPalette::Window, QColor(pal.headerHex));
    np.setColor(QPalette::Base, QColor(pal.canvasHex));
    np.setColor(QPalette::WindowText, QColor(pal.textHex));
    m_addressNavBar->setPalette(np);
    m_addressNavBar->setStyleSheet(QStringLiteral("#addressNavBar { background-color: %1; color: %2; border-bottom: 1px solid %3; } #addressNavBar:focus { border: 1.5px solid %4; outline: none; }").arg(pal.headerHex, pal.textHex, pal.borderHex, pal.accentHex));
    m_addressNavBar->update();
  }

  for (QPushButton* btn : {m_navBackBtn, m_navForwardBtn}) {
    if (btn && !btn->styleSheet().isEmpty()) btn->setStyleSheet(QString());
  }
  if (m_seekBar) {
    m_seekBar->setFont(selFont);
    m_seekBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_seekBar->setMinimumWidth(seekMinW);
    m_seekBar->setMaximumWidth(seekMaxW);
    m_seekBar->setFixedHeight(tbFixedH);
    m_seekBar->setStyleSheet(QStringLiteral(
        "QLineEdit#cutterSeekBar { background-color: %1; color: %2; border: 1px solid %3; border-radius: 3px; padding: 0px 5px; margin: 0px; font-size: %5pt; } "
        "QLineEdit#cutterSeekBar:focus { border: 1.5px solid %4; outline: none; }")
                                 .arg(pal.canvasHex, pal.textHex, pal.borderHex, pal.accentHex, uiPtStr));
  }

  for (QPushButton* btn : {m_perspSourceBtn, m_perspDebugBtn, m_perspBinaryBtn}) {
    if (btn && !btn->styleSheet().isEmpty()) btn->setStyleSheet(QString());
  }
  if (m_bottomToolRail) {
    m_bottomToolRail->setStyleSheet(QStringLiteral(
        "#bottomToolWindowRail { background-color: %1; border-right: 1px solid %2; } "
        "#bottomToolWindowRail QToolButton { background-color: transparent; color: %3; border: 1px solid transparent; border-radius: 4px; min-width: 28px; max-width: 28px; min-height: 28px; max-height: 28px; padding: 2px; margin: 0px; } "
        "#bottomToolWindowRail QToolButton:hover { background-color: %4; color: %3; border: 1px solid %2; } "
        "#bottomToolWindowRail QToolButton:checked { background-color: %4; color: %5; border: 1px solid %5; border-left: 2px solid %5; } "
        "#bottomToolWindowRail QToolButton:focus { border: 1.5px solid %5; outline: none; }")
                                        .arg(pal.headerHex, pal.borderHex, pal.textHex, pal.canvasHex, pal.accentHex));
  }
  refreshBottomRailIcons();
  refreshDockPanelMenuIcons();
  if (auto* launchPanel = findChild<QWidget*>(QStringLiteral("toolbarLaunchOptionsPanel"))) {
    launchPanel->setStyleSheet(QStringLiteral(
        "QWidget#toolbarLaunchOptionsPanel, QWidget#toolbarLaunchOptionsPanel QLabel, "
        "QWidget#toolbarLaunchOptionsPanel QCheckBox { background: %1; color: %2; font-family: %6; font-size: %7pt; } "
        "QWidget#toolbarLaunchOptionsPanel QLineEdit { background: %3; color: %2; border: 1px solid %4; border-radius: 3px; padding: 2px 6px; min-height: 22px; font-family: %6; font-size: %7pt; } "
        "QWidget#toolbarLaunchOptionsPanel QPushButton { background: %5; color: %2; border: 1px solid %4; border-radius: 3px; padding: 2px 8px; min-height: 22px; font-family: %6; font-size: %7pt; } "
        "QWidget#toolbarLaunchOptionsPanel QCheckBox { spacing: 6px; }")
                                   .arg(pal.headerHex, pal.textHex, pal.inputHex, pal.borderHex,
                                        pal.surfaceHex, uiStack, uiPtStr));
  }
  if (m_asmStepBadge) {
    m_asmStepBadge->setStyleSheet(QStringLiteral(
        "QLabel#toolbarAsmStepBadge { background-color: %1; color: %2; border: 1px solid %3; "
        "border-radius: 3px; padding: 1px 5px; font-family: %4; font-size: %5pt; font-weight: 700; }")
                                      .arg(pal.surfaceHex, pal.infoHex, pal.borderHex, codeStack, perspPtStr));
  }
  if (auto* restartBanner = findChild<QFrame*>(QStringLiteral("mainWindowPluginRestartBanner"))) {
    restartBanner->setStyleSheet(QStringLiteral(
        "QFrame#mainWindowPluginRestartBanner { background-color: %1; border: 1px solid %2; border-radius: 4px; } "
        "QFrame#mainWindowPluginRestartBanner QLabel { color: %3; background: transparent; font-family: %6; font-size: %7pt; font-weight: 600; } "
        "QFrame#mainWindowPluginRestartBanner QPushButton { background-color: %4; color: %3; border: 1px solid %5; border-radius: 3px; padding: 0px 8px; font-family: %6; font-size: %7pt; }")
                                     .arg(pal.warningBgHex, pal.warningHex, pal.textHex, pal.surfaceHex,
                                          pal.borderHex, uiStack, uiPtStr));
  }
  updateVimStatusIndicator();
  if (m_bottomTabs) {
    m_bottomTabs->setStyleSheet(QStringLiteral(
        "QTabWidget::pane { border: 0px; margin: 0px; padding: 0px; background-color: %1; } "
        "QTabBar { background-color: %2; border-bottom: 1px solid %3; font-family: %6; font-size: %8pt; } "
        "QTabBar::tab { background-color: %2; color: %4; padding: 3px 10px; min-height: %10px; border-right: 1px solid %3; border-bottom: 1px solid %3; font-family: %6; font-size: %8pt; font-weight: 600; text-transform: none; } "
        "QTabBar::tab:selected { background-color: %1; color: %4; border-bottom: 2px solid %5; } "
        "QTabBar::tab:hover:!selected { background-color: %3; color: %4; } "
        "QLineEdit, QComboBox, QSpinBox { background-color: %1; color: %4; border: 1px solid %3; border-radius: 3px; padding: 0px 6px; min-height: %11px; font-family: %6; font-size: %8pt; } "
        "QLineEdit:focus, QComboBox:focus, QSpinBox:focus { border: 1.5px solid %5; outline: none; background-color: %1; } "
        "QPushButton { background-color: %2; color: %4; border: 1px solid %3; border-radius: 3px; padding: 1px 8px; min-height: %11px; font-family: %6; font-size: %8pt; font-weight: 600; text-transform: none; } "
        "QPushButton:hover { background-color: %3; border: 1px solid %5; color: %4; } "
        "QPushButton:focus, QToolButton:focus { border: 1.5px solid %5; outline: none; } "
        "QCheckBox { color: %4; font-family: %6; font-size: %8pt; font-weight: 600; spacing: 5px; } "
        "QListWidget { background-color: %1; color: %4; border: none; font-family: %6; font-size: %8pt; } "
        "QPlainTextEdit, QTextEdit, QTextBrowser { background-color: %1; color: %4; border: none; font-family: %7; font-size: %9pt; }")
        .arg(pal.canvasHex, pal.headerHex, pal.borderHex, pal.textHex, pal.accentHex, uiStack, codeStack, uiPtStr, codePtStr)
        .arg(tabMinH).arg(bottomCtrlMinH));
  }
  const QString dockHeaderStyle = QStringLiteral(
      "#customDockHeader { background-color: %1; border-bottom: 1px solid %2; font-family: %4; } "
      "#customDockHeader[collapsed=\"true\"] { background-color: transparent; border: none; margin: 0px; padding: 0px; } "
      "#customDockHeader QLabel { color: %3; font-family: %4; font-size: %5pt; font-weight: 700; padding-left: 4px; } "
      "#dockFloatBtn, #dockCloseBtn { background-color: transparent; color: %3; border: none; font-family: %4; font-size: %5pt; "
      "font-weight: 700; min-width: %6px; max-width: %6px; min-height: %6px; max-height: %6px; padding: 0px; } "
      "#dockFloatBtn:hover, #dockCloseBtn:hover { background: %2; color: %3; border-radius: 2px; } "
      "#dockFloatBtn:focus, #dockCloseBtn:focus { border: 1.5px solid %7; outline: none; border-radius: 2px; }")
      .arg(pal.headerHex, pal.borderHex, pal.textHex, uiStack, uiPtStr)
      .arg(hdrBtnPx)
      .arg(pal.accentHex);
  for (auto* dock : findChildren<QDockWidget*>()) {
    if (dock && dock->titleBarWidget() && dock->titleBarWidget()->objectName() == QStringLiteral("customDockHeader")) {
      QWidget* header = dock->titleBarWidget();
      header->setStyleSheet(dockHeaderStyle);
      if (auto* titleLabel = header->findChild<QLabel*>()) {
        titleLabel->ensurePolished();
        QFont titleFont = titleLabel->font();
        titleFont.setPointSizeF(uiPt);
        titleFont.setWeight(QFont::Bold);
        const int minHeaderWidth = (std::max)(150, QFontMetrics(titleFont).horizontalAdvance(titleLabel->text()) + 2 * hdrBtnPx + 20);
        header->setMinimumWidth(minHeaderWidth);
        dock->setMinimumWidth(minHeaderWidth);
      }
    }
  }
  const QString dockTabStyle = QStringLiteral(
      "QTabBar { background-color: %1; border-bottom: 1px solid %2; font-family: %6; font-size: %7pt; } "
      "QTabBar::tab, QTabBar::tab:top, QTabBar::tab:bottom { background-color: %1; color: %3; padding: 3px 9px; margin: 0px; min-height: %8px; border-right: 1px solid %2; font-family: %6; font-size: %7pt; font-weight: 600; text-transform: none; } "
      "QTabBar::tab:selected { background-color: %4; color: %3; border-bottom: 2px solid %5; } "
      "QTabBar::tab:hover:!selected { background-color: %2; color: %3; } "
      "QTabBar QToolButton { background-color: %1; color: %3; border: 1px solid %2; width: 16px; padding: 0px; }")
      .arg(pal.headerHex, pal.borderHex, pal.textHex, pal.canvasHex, pal.accentHex, uiStack, uiPtStr)
      .arg(tabMinH);
  for (auto* tb : findChildren<QTabBar*>()) {
    tb->setUsesScrollButtons(true); tb->setElideMode(Qt::ElideNone); tb->setExpanding(false);
    if (tb->parentWidget() == this) tb->setStyleSheet(dockTabStyle);
  }
  if (m_watchCommCombo) m_watchCommCombo->setMinimumHeight(bottomCtrlMinH);
  if (m_serverRackCommCombo) m_serverRackCommCombo->setMinimumHeight(bottomCtrlMinH);
  if (!skipConstructedChildReload) {
    auto deferOrReload = [](auto* widget) {
      if (!widget) return;
      const QPointer<QWidget> guarded(widget);
      gridlock::core::ThemeManager::syncOrDeferTheme(widget, [guarded]() {
        if (guarded) {
          QMetaObject::invokeMethod(guarded.data(), "reloadStyle", Qt::DirectConnection);
        }
      });
    };
    deferOrReload(m_variablesDockWidget);
    deferOrReload(m_callStackDockWidget);
    deferOrReload(m_breakpointsDockWidget);
    deferOrReload(m_buildDiagnosticsDock);
    deferOrReload(m_findInFilesDock);
    deferOrReload(m_memView);
    deferOrReload(m_differentialGrid);
    deferOrReload(m_serverRackView);
    deferOrReload(m_serverRackCartGrid);
    deferOrReload(m_rackCollectiveWidget);
    deferOrReload(m_disassemblyView);
    if (m_editorTabManager) {
      m_editorTabManager->rehighlightAllTabs();
    } else if (SourceCodeView* sv = sourceCodeView()) {
      deferOrReload(sv);
    }
    deferOrReload(m_projectExplorerWidget);
    deferOrReload(m_symbolsDockWidget);
    deferOrReload(m_gdbConsoleWidget);
    deferOrReload(m_expressionEvaluatorWidget);
    deferOrReload(m_mpiDiagnosticsWidget);
    deferOrReload(m_openMpInspectorWidget);
    deferOrReload(m_referenceManualWidget);
    deferOrReload(m_terminalDock);
    if (m_spackManager) {
      const QPointer<QWidget> spackGuarded(m_spackManager);
      gridlock::core::ThemeManager::syncOrDeferTheme(
          m_spackManager, [spackGuarded, pal, uiStack, codeStack, uiPtStr, codePtStr]() {
            if (!spackGuarded) return;
            spackGuarded->setStyleSheet(QStringLiteral(
                "#HpcConsoleDock { background-color: %1; font-family: %5; } #HpcConsoleDock QLabel { color: %2; font-family: %5; font-size: %7pt; font-weight: 700; padding: 0px 4px; }"
                "#HpcConsoleDock QTableWidget { background-color: %3; alternate-background-color: %1; color: %2; border: none; border-top: 1px solid %4; border-bottom: 1px solid %4; font-family: %5; font-size: %7pt; padding: 2px 4px; }"
                "#HpcConsoleDock QTextBrowser, #HpcConsoleDock QPlainTextEdit { background-color: %3; alternate-background-color: %1; color: %2; border: none; border-top: 1px solid %4; border-bottom: 1px solid %4; font-family: %6; font-size: %8pt; padding: 2px 4px; }")
                                            .arg(pal.headerHex, pal.textHex, pal.canvasHex, pal.borderHex, uiStack, codeStack, uiPtStr, codePtStr));
          });
    }
  }
  if (m_statusGitBranchLabel) {
    const QColor infoFg = isDark ? QColor(pal.infoHex).lighter(108) : QColor(pal.infoHex).darker(125);
    m_statusGitBranchLabel->setStyleSheet(QStringLiteral(
        "QLabel#cutterStatusGitBranch { color: %1; background: transparent; border-left: 1px solid %2; "
        "padding: 0px 8px; font-family: %3; font-size: %4pt; font-weight: 600; }")
                                              .arg(infoFg.name(), pal.borderHex, uiStack, uiPtStr));
  }
  syncDockHeaderVisibility();
}

/** @brief Verifies that all chrome toolbars, ribbons, and dock headers align with the active theme. */
bool MainWindow::areAllChromeToolbarsAndDockHeadersThemeAligned() const {
  if (!gridlock::core::ThemeManager::instance().isDarkMode()) {
    if (auto* mtb = findChild<QToolBar*>(QStringLiteral("MainToolbar"))) {
      const QString ss = mtb->styleSheet();
      if (ss.contains(QStringLiteral("#16181d"), Qt::CaseInsensitive) || ss.contains(QStringLiteral("#1b1e24"), Qt::CaseInsensitive) || ss.contains(QStringLiteral("#1e2228"), Qt::CaseInsensitive)) return false;
    }
    if (m_bottomToolRail) {
      const QString ss = m_bottomToolRail->styleSheet();
      if (ss.contains(QStringLiteral("#181a1f"), Qt::CaseInsensitive) || ss.contains(QStringLiteral("#16181d"), Qt::CaseInsensitive)) return false;
    }
    for (auto* dock : findChildren<QDockWidget*>()) {
      if (dock && dock->titleBarWidget()) {
        const QString ss = dock->titleBarWidget()->styleSheet();
        if (ss.contains(QStringLiteral("#1e222a"), Qt::CaseInsensitive) || ss.contains(QStringLiteral("#16181d"), Qt::CaseInsensitive)) return false;
      }
    }
  }
  return true;
}

}  // namespace gridlock::ui
