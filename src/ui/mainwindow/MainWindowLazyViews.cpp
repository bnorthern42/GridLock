/**
 * @file MainWindowLazyViews.cpp
 * @brief On-demand materialization factories and accessors for hidden docks, bottom tabs, and DisassemblyView.
 */

#include "MainWindow.hpp"

#include <QApplication>
#include <QButtonGroup>
#include <QComboBox>
#include <QCoreApplication>
#include <QDockWidget>
#include <QFileInfo>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QPointer>
#include <QSplitter>
#include <QStatusBar>
#include <QTabWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrent>
#include <algorithm>
#include <utility>
#include <vector>

#include "../../core/analyzers/FloatingPointDiagnostics.hpp"
#include "../../core/binary/ElfBinaryInspector.hpp"
#include "../../core/execution_control/EventPointRegistry.hpp"
#include "../../core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "../../core/hpc/analysis/MpiCollectiveAnalyzer.hpp"
#include "../docks/CallStackDockWidget.hpp"
#include "../docks/VariablesDockWidget.hpp"
#include "../../core/analyzers/HybridMpiOmpAnalyzer.hpp"
#include "../../core/hpc/analysis/MpiQueueAnalyzer.hpp"
#include "../../core/hpc/dwarf/DwarfStructLayoutAnalyzer.hpp"
#include "../../core/hpc/memory/MemoryDiffer.hpp"
#include "../../core/hpc/openmp/OmpdInspector.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../../core/mpi/MpiCommunicatorRegistry.hpp"
#include "../../core/plugins/PluginHostBridge.hpp"
#include "../../core/plugins/loader/PluginManager.hpp"
#include "../EditorTabManager.hpp"
#include "../docks/ExecutionControlDock.hpp"
#include "../docks/FindInFilesDockWidget.hpp"
#include "../docks/PluginReportDockWidget.hpp"
#include "../docks/HierarchyExplorerWidget.hpp"
#include "../docks/SymbolsDockWidget.hpp"
#include "../docks/TerminalDockWidget.hpp"
#include "../docks/TerminalSessionContainer.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/memory/RegisterView.hpp"
#include "../widgets/DetachablePaneHost.hpp"
#include "../widgets/PaneLayoutController.hpp"
#include "../views/mpi/MpiCartesianGridWidget.hpp"
#include "../views/mpi/ServerRackView.hpp"
#include "../widgets/ExpressionEvaluatorWidget.hpp"
#include "../widgets/LazyWidgetHost.hpp"
#include "../../core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../widgets/OpenMpInspectorWidget.hpp"
#include "../views/threads/OsThreadsView.hpp"
#include "../widgets/CaliperReportWidget.hpp"
#include "../widgets/ReferenceManualWidget.hpp"
#include "../widgets/console/GdbConsoleWidget.hpp"
#include "../widgets/console/HpcConsoleWidget.hpp"
#include "../widgets/explorer/ProjectExplorerWidget.hpp"
#include "../widgets/explorer/SpackManager.hpp"
#include "../widgets/mpi/CollectiveAlignmentWidget.hpp"
#include "../widgets/mpi/DifferentialGrid.hpp"
#include "../widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../widgets/mpi/MpiMessageQueueWidget.hpp"

namespace gridlock::ui {

namespace {

class LazySourceEditorVisibilitySync final : public QObject {
 public:
  LazySourceEditorVisibilitySync(QWidget* ed, DisassemblyView* dv) : QObject(ed), m_ed(ed), m_dv(dv) {}
  bool eventFilter(QObject* w, QEvent* ev) override {
    if (w == m_ed && m_dv &&
        (ev->type() == QEvent::Show || ev->type() == QEvent::ShowToParent ||
         ev->type() == QEvent::Hide || ev->type() == QEvent::HideToParent)) {
      m_dv->setSourceEditorActive(!m_ed->isHidden());
      if (auto* mw = qobject_cast<MainWindow*>(m_ed->window())) {
        mw->syncDisassemblyDecompilerVisibility(false);
      }
    }
    return QObject::eventFilter(w, ev);
  }

 private:
  QPointer<QWidget> m_ed;
  QPointer<DisassemblyView> m_dv;
};

}  // namespace

// ---------------------------------------------------------------------------
// Introspection & Public On-Demand Accessors
// ---------------------------------------------------------------------------

bool MainWindow::isDockMaterialized(const QString& dockObjectName) const {
  if (dockObjectName == QLatin1String("RegisterViewDock")) return m_registerView != nullptr;
  if (dockObjectName == QLatin1String("ServerRackDock")) return m_serverRackView != nullptr;
  if (dockObjectName == QLatin1String("SymbolsDock")) return m_symbolsDockWidget != nullptr;
  if (dockObjectName == QLatin1String("PluginReportDock")) {
    return m_pluginReportDock != nullptr && m_pluginReportDock->isUiBuilt();
  }
  if (dockObjectName == QLatin1String("ExecutionControlDock")) {
    return m_executionControlDock != nullptr && m_executionControlDock->isUiBuilt();
  }
  auto* dock = findChild<QDockWidget*>(dockObjectName);
  return dock != nullptr && !isLazyPlaceholderWidget(dock->widget());
}

bool MainWindow::isBottomTabMaterialized(const QString& tabObjectName) const {
  if (tabObjectName == QLatin1String("TerminalDock")) return m_terminalDock != nullptr;
  if (tabObjectName == QLatin1String("MemViewDock")) return m_memView != nullptr;
  if (tabObjectName == QLatin1String("ReferenceManualWidget")) return m_referenceManualWidget != nullptr;
  if (tabObjectName == QLatin1String("HpcConsoleDock")) return m_spackManager != nullptr;
  if (tabObjectName == QLatin1String("MpiDiagnosticsWidget")) return m_mpiDiagnosticsWidget != nullptr;
  if (tabObjectName == QLatin1String("OpenMpInspectorWidget")) return m_openMpInspectorWidget != nullptr;
  if (tabObjectName == QLatin1String("OsThreadsView")) return m_osThreadsView != nullptr;
  if (tabObjectName == QLatin1String("CaliperReportWidget")) return m_caliperReportWidget != nullptr;
  if (tabObjectName == QLatin1String("GdbConsoleWidget")) return m_gdbConsoleWidget != nullptr;
  if (tabObjectName == QLatin1String("ExpressionEvaluatorDock")) return m_expressionEvaluatorWidget != nullptr;
  if (tabObjectName == QLatin1String("FindInFilesDock")) return m_findInFilesDock != nullptr;
  if (tabObjectName == QLatin1String("GitDockWidget")) return m_gitDockWidget != nullptr;
  if (!m_bottomTabs) return false;
  for (int i = 0; i < m_bottomTabs->count(); ++i) {
    QWidget* w = m_bottomTabs->widget(i);
    if (effectiveTabObjectName(w) == tabObjectName) return !isLazyPlaceholderWidget(w);
  }
  return false;
}

ServerRackView* MainWindow::serverRackView() { return ensureServerRackView(); }
MpiCartesianGridWidget* MainWindow::serverRackCartesianGrid() {
  (void)ensureServerRackView();
  return m_serverRackCartGrid;
}
DisassemblyView* MainWindow::disassemblyView() { return ensureDisassemblyView(); }
ReferenceManualWidget* MainWindow::referenceManualWidget() { return ensureReferenceManualWidget(); }
TerminalDockWidget* MainWindow::terminalDock() { return ensureTerminalDock(); }
TerminalSessionContainer* MainWindow::terminalSessionContainer() {
  return qobject_cast<TerminalSessionContainer*>(ensureTerminalDock());
}
const TerminalSessionContainer* MainWindow::terminalSessionContainer() const noexcept {
  return qobject_cast<const TerminalSessionContainer*>(m_terminalDock);
}
GdbConsoleWidget* MainWindow::gdbConsoleWidget() { return ensureGdbConsoleWidget(); }
MemView* MainWindow::memView() { return ensureMemView(); }
RegisterView* MainWindow::registerView() { return ensureRegisterView(); }
SymbolsDockWidget* MainWindow::symbolsDockWidget() { return ensureSymbolsDockWidget(); }
MpiDiagnosticsWidget* MainWindow::mpiDiagnosticsWidget() { return ensureMpiDiagnosticsWidget(); }
OpenMpInspectorWidget* MainWindow::openMpInspectorWidget() { return ensureOpenMpInspectorWidget(); }
CaliperReportWidget* MainWindow::caliperReportWidget() { return ensureCaliperReportWidget(); }
FindInFilesDockWidget* MainWindow::findInFilesDock() { return ensureFindInFilesDock(); }
ExpressionEvaluatorWidget* MainWindow::expressionEvaluatorWidget() { return ensureExpressionEvaluatorWidget(); }

void MainWindow::openTerminal() {
  if (auto* term = ensureTerminalDock()) {
    activateBottomTab(term);
    term->ensureShellStarted();
    term->setFocus();
  }
}

void MainWindow::openMemoryView() {
  if (auto* mv = ensureMemView()) {
    activateBottomTab(mv);
    mv->setFocus();
  }
}

void MainWindow::openReferenceManual() {
  if (auto* ref = ensureReferenceManualWidget()) {
    activateBottomTab(ref);
    ref->ensureDocsetsInitialized();
    ref->setFocus();
  }
}

// ---------------------------------------------------------------------------
// Tab & Dock Lazy Materialization Helpers
// ---------------------------------------------------------------------------

QWidget* MainWindow::materializeBottomTabAt(int index) {
  if (!m_bottomTabs || index < 0 || index >= m_bottomTabs->count()) return nullptr;
  QWidget* page = m_bottomTabs->widget(index);
  if (auto* ph = dynamic_cast<LazyTabPlaceholder*>(page)) {
    QWidget* created = ph->ensureMaterialized();
    if (created && m_gitPaneLayoutController) {
      const QList<DetachablePaneHost*> hosts =
          findChildren<DetachablePaneHost*>(QString(), Qt::FindDirectChildrenOnly);
      for (DetachablePaneHost* h : hosts) {
        if (h && h->matchesTabWidgetPage(created)) {
          h->bindMaterializedContent(created);
        }
      }
    }
    syncBottomTabsCornerControls();
    return created;
  }
  return page;
}

QWidget* MainWindow::materializeBottomTabByName(const QString& targetObjectName) {
  if (targetObjectName.isEmpty() || !m_bottomTabs) return nullptr;
  if (auto ph = m_lazyBottomTabs.value(targetObjectName)) {
    return ph->ensureMaterialized();
  }
  for (int i = 0; i < m_bottomTabs->count(); ++i) {
    QWidget* w = m_bottomTabs->widget(i);
    if (effectiveTabObjectName(w) == targetObjectName) return materializeBottomTabAt(i);
  }
  return nullptr;
}

void MainWindow::materializeVisibleLazyDocksAfterRestore() {
  const auto keys = m_lazyDockHosts.keys();
  for (const QString& dockName : keys) {
    auto* dock = findChild<QDockWidget*>(dockName);
    auto host = m_lazyDockHosts.value(dockName);
    if (dock && host && !dock->isHidden()) {
      (void)host->ensureMaterialized();
    }
  }
}

// ---------------------------------------------------------------------------
// Lazy Dock Interior Factories
// ---------------------------------------------------------------------------

RegisterView* MainWindow::ensureRegisterView() {
  if (m_registerView) return m_registerView;
  if (auto host = m_lazyDockHosts.value(QStringLiteral("RegisterViewDock"))) {
    (void)host->ensureMaterialized();
  }
  return m_registerView;
}

QWidget* MainWindow::buildLazyRegisterView() {
  if (m_registerView) return m_registerView;
  m_registerView = new RegisterView(this);
  m_registerView->setObjectName(QStringLiteral("RegisterViewWidget"));
  {
    const auto ds = core::ConfigManager::instance().debuggerSettings();
    uint32_t initMask = core::analyzers::kFpTrapNone;
    if (ds.trapFpe) {
      if (ds.trapFpInvalid) initMask |= core::analyzers::kFpTrapInvalid;
      if (ds.trapFpDivByZero) initMask |= core::analyzers::kFpTrapDivByZero;
      if (ds.trapFpOverflow) initMask |= core::analyzers::kFpTrapOverflow;
      if (ds.trapFpUnderflow) initMask |= core::analyzers::kFpTrapUnderflow;
    }
    m_registerView->setFpTrapMask(initMask, false);
  }
  connect(m_registerView, &RegisterView::fpTrapMaskChanged, this,
          [this](int rankId, uint32_t trapMask) {
            if (!m_coordinator) return;
            if (trapMask != core::analyzers::kFpTrapNone) {
              m_coordinator->setSignalDisposition(QStringLiteral("SIGFPE"),
                                                  SignalDispositionFlag::StopAndPrint);
            }
            const auto arch = m_registerView ? m_registerView->effectiveArchitecture()
                                             : core::hpc::CpuArch::X86_64;
            const QStringList cmds =
                core::analyzers::FloatingPointDiagnostics::buildGdbTrapCommands(trapMask, arch);
            const int targetRank = (std::max)(0, rankId);
            for (const QString& cmd : cmds) {
              m_coordinator->sendDebuggerCommand(targetRank, cmd);
            }
            if (statusBar()) {
              statusBar()->showMessage(
                  tr("FP Traps (Rank %1): %2")
                      .arg(targetRank)
                      .arg(core::analyzers::FloatingPointDiagnostics::formatTrapMaskSummary(trapMask)),
                  3500);
            }
          });
  connect(m_registerView, &RegisterView::addressActivated, this,
          [this](uint64_t addr) { seekToAddressOrExpression(QStringLiteral("0x%1").arg(addr, 8, 16, QChar('0'))); });
  connect(m_registerView, &RegisterView::openMemoryAtAddressRequested, this, [this](uint64_t addr) {
    const QString hex = QStringLiteral("0x%1").arg(addr, 0, 16);
    seekToAddressOrExpression(hex);
    if (MemView* mv = ensureMemView()) {
      activateBottomTab(mv);
      mv->setFocus();
    }
  });
  connect(m_registerView, &RegisterView::castRegisterAsTypeRequested, this,
          [this](const QString&, const QString&, const QString& castExpr) {
            if (castExpr.isEmpty()) return;
            if (ExpressionEvaluatorWidget* ev = ensureExpressionEvaluatorWidget()) {
              ev->setExpression(castExpr);
              activateBottomTab(ev);
            }
            if (m_differentialGrid) {
              m_differentialGrid->addVariableColumn(castExpr);
              emit m_differentialGrid->watchVariableAdded(castExpr);
            }
            if (m_coordinator) {
              m_coordinator->evaluateExpression(m_focusedRank, castExpr);
            }
          });
  connect(m_registerView, &RegisterView::openTypedMemoryAtAddressRequested, this,
          [this](uint64_t addr, const QString& xFmt) {
            if (xFmt == QLatin1String("x/16i")) {
              if (DisassemblyView* dv = ensureDisassemblyView()) dv->seekToAddress(addr);
              return;
            }
            if (MemView* mv = ensureMemView()) {
              (void)mv->applyExamineFormat(addr, xFmt);
              activateBottomTab(mv);
            }
          });
  connect(m_registerView, &RegisterView::setAddressWatchpointRequested, this,
          [this](int rankId, uint64_t addr, const QString& accessMode) {
            const QString expr = QStringLiteral("*(uint64_t*)0x%1").arg(addr, 0, 16);
            auto mode = IBackendCoordinator::WatchpointAccessMode::Write;
            if (accessMode == QLatin1String("read")) {
              mode = IBackendCoordinator::WatchpointAccessMode::Read;
            } else if (accessMode == QLatin1String("readwrite")) {
              mode = IBackendCoordinator::WatchpointAccessMode::ReadWrite;
            }
            gridlock::core::execution::EventPointSpec wp;
            wp.type = gridlock::core::execution::EventPointType::Watchpoint;
            wp.watchExpression = expr;
            wp.watchAccess = mode;
            wp.scope = gridlock::core::execution::TriggerScope::rankList({(std::max)(0, rankId)});
            wp.actions = {gridlock::core::execution::EventAction::suspend()};
            (void)gridlock::core::execution::EventPointRegistry::instance().addEventPoint(wp);
            if (m_coordinator) m_coordinator->setDataWatchpoint(expr, mode, (std::max)(0, rankId));
            if (statusBar()) {
              statusBar()->showMessage(
                  tr("Hardware watchpoint (%1) set on %2 (Rank %3)")
                      .arg(accessMode, expr)
                      .arg((std::max)(0, rankId)),
                  4500);
            }
          });
  connect(m_registerView, &RegisterView::sendToCalculatorRequested, this,
          &MainWindow::openProgrammerCalculatorWithText, Qt::UniqueConnection);
  m_registerView->setProperty("gl_reg_edit_bound", true);
  m_registerView->setFocusedRank(m_focusedRank);
  connect(m_registerView, &RegisterView::registerEditRequested, this,
          [this](int rankId, const QString& regName, const QString& newVal) {
            if (m_coordinator) m_coordinator->writeRegisterValue(rankId >= 0 ? rankId : m_focusedRank, regName, newVal);
          });

  if (m_elfInspector && m_elfInspector->isValid()) {
    m_registerView->setTargetElfMachine(m_elfInspector->elfMachine());
  }
  if (const auto it = m_latestStates.find(m_focusedRank); it != m_latestStates.end() && !it->second.registers.isEmpty()) {
    m_registerView->updateRegisters(it->second);
  }
  return m_registerView;
}

SymbolsDockWidget* MainWindow::ensureSymbolsDockWidget() {
  if (m_symbolsDockWidget) return m_symbolsDockWidget;
  if (auto host = m_lazyDockHosts.value(QStringLiteral("SymbolsDock"))) {
    (void)host->ensureMaterialized();
  }
  return m_symbolsDockWidget;
}

QWidget* MainWindow::buildLazySymbolsDockWidget() {
  if (m_symbolsDockWidget) return m_symbolsDockWidget;
  m_symbolsDockWidget = new SymbolsDockWidget(this);
  connect(m_symbolsDockWidget, &SymbolsDockWidget::symbolEntryActivated, this,
          [this](uint64_t address, const QString&, bool isStringEntry) {
            bool isData = isStringEntry;
            if (!isData && m_elfInspector && m_elfInspector->isValid()) {
              for (const auto& sym : m_elfInspector->symbols()) {
                if (sym.address == address) { isData = !sym.isFunction; break; }
              }
            }
            seekToAddressOrExpression(QStringLiteral("0x%1").arg(address, 8, 16, QChar('0')));
            if (isData) {
              if (MemView* mv = ensureMemView()) {
                (void)mv->seekToAddress(address);
                activateBottomTab(mv);
                mv->setFocus();
              }
            } else if (DisassemblyView* dv = ensureDisassemblyView()) {
              if (dv->isHidden()) setDisassemblySplitVisible(true);
              (void)dv->seekToAddress(address);
              dv->setFocus();
            }
          });
  if (m_elfInspector && m_elfInspector->isValid()) {
    std::vector<SymbolEntry> syms;
    syms.reserve(m_elfInspector->symbols().size());
    for (const auto& s : m_elfInspector->symbols()) {
      syms.push_back({s.name, s.address, static_cast<uint32_t>(s.size)});
    }
    m_symbolsDockWidget->setSymbols(syms);
    std::vector<StringEntry> strs;
    strs.reserve(m_elfInspector->strings().size());
    for (const auto& str : m_elfInspector->strings()) {
      strs.push_back({str.address, str.section, str.value});
    }
    m_symbolsDockWidget->setStrings(strs);
  }
  m_symbolsDockWidget->reloadStyle();
  return m_symbolsDockWidget;
}

HierarchyExplorerWidget* MainWindow::ensureHierarchyExplorerWidget() {
  if (!m_hierarchyExplorerWidget) {
    m_hierarchyDock = new QDockWidget(tr("Hierarchy"), this);
    m_hierarchyDock->setObjectName(QStringLiteral("HierarchyDock"));
    m_hierarchyExplorerWidget = new HierarchyExplorerWidget(m_hierarchyDock);
    m_hierarchyDock->setWidget(m_hierarchyExplorerWidget);
    setupDockTitleBar(m_hierarchyDock, QStringLiteral("HIERARCHY"));
    m_dockHomeSlots.insert(m_hierarchyDock, {nullptr, -1, Qt::RightDockWidgetArea});
    registerManagedSidebarDock(m_hierarchyDock, QStringLiteral("lsp.hierarchy"), tr("Hierarchy"));
    if (auto* symbolsDock = findChild<QDockWidget*>(QStringLiteral("SymbolsDock"))) {
      tabifyDockWidget(symbolsDock, m_hierarchyDock);
    } else {
      addDockWidget(Qt::RightDockWidgetArea, m_hierarchyDock);
    }
    connect(m_hierarchyExplorerWidget, &HierarchyExplorerWidget::locationPreviewRequested, this,
            [this](const QString& filePath, int lineOneBased, int colZeroBased) {
              if (m_editorTabManager) {
                m_editorTabManager->navigateToLocation(filePath, lineOneBased, colZeroBased);
              }
            });
    connect(m_hierarchyExplorerWidget, &HierarchyExplorerWidget::locationJumpRequested, this,
            [this](const QString& filePath, int lineOneBased, int colZeroBased) {
              if (m_editorTabManager) {
                m_editorTabManager->navigateToLocation(filePath, lineOneBased, colZeroBased);
              }
            });
  }
  if (m_hierarchyDock) {
    m_hierarchyDock->show();
    m_hierarchyDock->raise();
  }
  return m_hierarchyExplorerWidget;
}

ServerRackView* MainWindow::ensureServerRackView() {
  if (m_serverRackView) return m_serverRackView;
  if (auto host = m_lazyDockHosts.value(QStringLiteral("ServerRackDock"))) {
    (void)host->ensureMaterialized();
  }
  return m_serverRackView;
}

QWidget* MainWindow::buildLazyServerRackContainer() {
  if (m_serverRackView) return m_serverRackView->parentWidget();
  const int commCtrlMinH = (std::max)(22, QFontMetrics(gridlock::core::ThemeManager::uiFont()).height() + 6);
  auto* rackContainer = new QWidget(this);
  auto* rackLayout = new QVBoxLayout(rackContainer);
  rackLayout->setContentsMargins(0, 0, 0, 0);
  rackLayout->setSpacing(0);
  auto* rackFilterBar = new QWidget(rackContainer);
  rackFilterBar->setObjectName(QStringLiteral("serverRackFilterBar"));
  auto* rackFilterOuter = new QVBoxLayout(rackFilterBar);
  rackFilterOuter->setContentsMargins(3, 2, 3, 2);
  rackFilterOuter->setSpacing(2);
  auto* rackFilterLay = new QHBoxLayout();
  rackFilterLay->setContentsMargins(0, 0, 0, 0);
  rackFilterLay->setSpacing(3);
  auto* rackFilterGrp = new QButtonGroup(rackFilterBar);
  rackFilterGrp->setExclusive(true);

  m_serverRackView = new ServerRackView(rackContainer);
  m_serverRackView->setObjectName(QStringLiteral("ServerRackViewWidget"));
  auto addRackFilterBtn = [&](const QString& label, const QString& objName, const QString& filterKey,
                              const QString& tip, bool checked) {
    auto* b = new QToolButton(rackFilterBar);
    b->setObjectName(objName);
    b->setText(label);
    b->setToolTip(tip);
    b->setCheckable(true);
    b->setChecked(checked);
    b->setMinimumHeight(commCtrlMinH);
    b->setAutoRaise(false);
    rackFilterGrp->addButton(b);
    rackFilterLay->addWidget(b);
    connect(b, &QToolButton::toggled, this, [this, filterKey](bool on) {
      if (on && m_serverRackView) m_serverRackView->setStateFilter(filterKey);
    });
  };
  addRackFilterBtn(QStringLiteral("All"), QStringLiteral("serverRackFilterAllBtn"), QStringLiteral("all"), QStringLiteral("Show all MPI ranks"), true);
  addRackFilterBtn(QStringLiteral("Deadlock"), QStringLiteral("serverRackFilterDeadlockBtn"), QStringLiteral("deadlock"), QStringLiteral("Show deadlocked or diverged ranks"), false);
  addRackFilterBtn(QStringLiteral("Stopped"), QStringLiteral("serverRackFilterStoppedBtn"), QStringLiteral("stopped"), QStringLiteral("Show paused / breakpoint-stopped ranks"), false);
  addRackFilterBtn(QStringLiteral("Running"), QStringLiteral("serverRackFilterRunningBtn"), QStringLiteral("running"), QStringLiteral("Show actively running ranks"), false);
  rackFilterLay->addStretch(1);
  rackFilterOuter->addLayout(rackFilterLay);

  auto* rackCommRow = new QHBoxLayout();
  rackCommRow->setContentsMargins(0, 0, 0, 0);
  rackCommRow->setSpacing(4);
  auto* rackCommLabel = new QLabel(tr("Comm:"), rackFilterBar);
  rackCommLabel->setObjectName(QStringLiteral("serverRackCommFilterLabel"));
  m_serverRackCommCombo = new QComboBox(rackFilterBar);
  m_serverRackCommCombo->setObjectName(QStringLiteral("serverRackCommFilterCombo"));
  m_serverRackCommCombo->setToolTip(tr("Filter Server Rack ranks by MPI communicator and show Cartesian topology"));
  m_serverRackCommCombo->setMinimumHeight(commCtrlMinH);
  m_serverRackCommCombo->setMinimumContentsLength(8);
  m_serverRackCommCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  m_serverRackCommCombo->addItem(tr("All (MPI_COMM_WORLD)"), QStringLiteral("MPI_COMM_WORLD"));
  connect(m_serverRackCommCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
    if (!m_serverRackCommCombo || idx < 0) return;
    applyServerRackCommunicatorFilter(m_serverRackCommCombo->itemData(idx).toString());
  });
  rackCommRow->addWidget(rackCommLabel);
  rackCommRow->addWidget(m_serverRackCommCombo, 1);
  rackFilterOuter->addLayout(rackCommRow);
  rackLayout->addWidget(rackFilterBar);
  rackLayout->addWidget(m_serverRackView, 1);

  m_serverRackCartGrid = new MpiCartesianGridWidget(rackContainer);
  m_serverRackCartGrid->setObjectName(QStringLiteral("serverRackCartesianGrid"));
  m_serverRackCartGrid->setMaximumHeight(140);
  connect(m_serverRackCartGrid, &MpiCartesianGridWidget::rankSelected, this, [this](int worldRank) {
    if (m_serverRackView) m_serverRackView->selectRank(worldRank);
    setFocusedRank(worldRank);
  });
  rackLayout->addWidget(m_serverRackCartGrid);

  m_rackCollectiveWidget = new CollectiveAlignmentWidget(rackContainer);
  m_rackCollectiveWidget->setObjectName(QStringLiteral("serverRackCollectiveMatrix"));
  m_rackCollectiveWidget->setMaximumHeight(110);
  m_rackCollectiveWidget->setVisible(false);
  connect(m_rackCollectiveWidget, &CollectiveAlignmentWidget::jumpToCallerRequested,
          this, [this](int repRank, const QString& file, int line) {
            setFocusedRank(repRank);
            if (!file.isEmpty() && line > 0) (void)openFileAtLine(file, line);
          });
  rackLayout->addWidget(m_rackCollectiveWidget);

  connect(m_serverRackView, &ServerRackView::ranksUpdated, this, [this](const QHash<int, uint64_t>& rankPcMap) {
    if (m_disassemblyView) m_disassemblyView->setRankAddresses(rankPcMap);
    if (m_serverRackCartGrid && m_serverRackView) {
      m_serverRackCartGrid->setRankStateStrings(m_serverRackView->rankStateStrings());
    }
  });
  connect(m_serverRackView, &ServerRackView::rankSelected, this, [this](int rankId, uint64_t) {
    onRankSelected(rankId);
    if (m_disassemblyView) m_disassemblyView->setSelectedRank(rankId);
    if (m_serverRackCartGrid) m_serverRackCartGrid->setSelectedWorldRank(rankId);
  });
  connect(m_serverRackView, &ServerRackView::pauseRankRequested, this, [this](int rankId) {
    setFocusedRank(rankId);
    if (m_coordinator) m_coordinator->pauseRank(rankId);
  });
  connect(m_serverRackView, &ServerRackView::continueRankRequested, this, [this](int rankId) {
    setFocusedRank(rankId);
    if (m_coordinator) m_coordinator->continueExecution(rankId + 1);
  });
  connect(m_serverRackView, &ServerRackView::isolateRankScopeRequested, this, [this](int rankId) {
    setFocusedRank(rankId);
    setExecutionScopeAllRanks(false);
  });
  connect(m_serverRackView, &ServerRackView::openMemoryAtRankRequested, this, [this](int rankId) {
    setFocusedRank(rankId);
    if (MemView* mv = ensureMemView()) {
      mv->setFocusedRank(rankId);
      activateBottomTab(mv);
      mv->setFocus();
    }
  });

  if (!m_latestStates.empty()) {
    QList<RankState> snapshot;
    snapshot.reserve(static_cast<qsizetype>(m_latestStates.size()));
    for (const auto& [rk, st] : m_latestStates) snapshot.append(st);
    m_serverRackView->updateRanks(snapshot);
  } else {
    m_serverRackView->setSessionIdle(configuredRankCount());
  }
  if (m_pluginManager && m_pluginManager->hostBridge()) {
    m_serverRackView->setPluginHostBridge(m_pluginManager->hostBridge());
  }
  syncCommunicatorViews();
  m_serverRackView->reloadStyle();
  m_serverRackCartGrid->reloadStyle();
  m_rackCollectiveWidget->reloadStyle();
  return rackContainer;
}

OpenMpInspectorWidget* MainWindow::ensureOpenMpInspectorWidget() {
  if (m_openMpInspectorWidget) return m_openMpInspectorWidget;
  if (auto ph = m_lazyBottomTabs.value(QStringLiteral("OpenMpInspectorWidget"))) {
    (void)ph->ensureMaterialized();
  }
  return m_openMpInspectorWidget;
}

CaliperReportWidget* MainWindow::ensureCaliperReportWidget() {
  if (m_caliperReportWidget) return m_caliperReportWidget;
  if (auto ph = m_lazyBottomTabs.value(QStringLiteral("CaliperReportWidget"))) {
    (void)ph->ensureMaterialized();
  }
  return m_caliperReportWidget;
}

QWidget* MainWindow::buildLazyCaliperReportWidget() {
  if (m_caliperReportWidget) return m_caliperReportWidget;
  m_caliperReportWidget = new CaliperReportWidget(m_bottomTabs);
  m_caliperReportWidget->setObjectName(QStringLiteral("CaliperReportWidget"));
  return m_caliperReportWidget;
}

QWidget* MainWindow::buildLazyOpenMpInspectorWidget() {
  if (m_openMpInspectorWidget) return m_openMpInspectorWidget;
  m_openMpInspectorWidget = new OpenMpInspectorWidget(m_bottomTabs);
  m_openMpInspectorWidget->setObjectName(QStringLiteral("OpenMpInspectorWidget"));
  const QPointer<MainWindow> self(this);
  auto focusOpenMpThread = [self](int debuggerThreadId, const QString& file, int line, quint64 addr) {
    if (!self) return;
    if (self->m_coordinator && debuggerThreadId > 0) {
      self->m_coordinator->selectStackFrame(self->m_focusedRank, debuggerThreadId, 0);
    }
    const QString badge = gridlock::core::analyzers::HybridMpiOmpAnalyzer::formatCorrelationBadge(
        self->m_focusedRank, 1, (std::max)(0, debuggerThreadId - 1));
    if (self->m_callStackDockWidget) self->m_callStackDockWidget->setHybridContextLabel(badge);
    if (self->m_variablesDockWidget) self->m_variablesDockWidget->setHybridContextBadge(badge);
    if (!file.isEmpty() && QFileInfo::exists(file) && line > 0) (void)self->openFileAtLine(file, line);
    if (self->m_disassemblyView && addr != 0ULL) self->m_disassemblyView->setCurrentAddress(addr);
  };
  connect(m_openMpInspectorWidget, &OpenMpInspectorWidget::focusThreadRequested, this, focusOpenMpThread);
  connect(m_openMpInspectorWidget, &OpenMpInspectorWidget::jumpToStragglerRequested, this, focusOpenMpThread);
  connect(m_openMpInspectorWidget, &OpenMpInspectorWidget::taskCreationFrameActivated, this,
          [this](const QString& file, int line, quint64 addr) {
            if (!file.isEmpty() && QFileInfo::exists(file) && line > 0) (void)openFileAtLine(file, line);
            if (m_disassemblyView && addr != 0ULL) m_disassemblyView->setCurrentAddress(addr);
          });
  connect(m_openMpInspectorWidget, &OpenMpInspectorWidget::syncTeamThreadsRequested, this,
          [this](quint64 teamId, const QVector<int>& tids) {
            if (m_coordinator) {
              m_coordinator->sendDebuggerCommand(m_focusedRank, QStringLiteral("set scheduler-locking off"));
              if (!tids.isEmpty()) m_coordinator->selectStackFrame(m_focusedRank, tids.first(), 0);
            }
            if (statusBar()) {
              statusBar()->showMessage(
                  QStringLiteral("Aligned OpenMP Team #%1 (%2 thread(s); scheduler-locking off)").arg(teamId).arg(tids.size()),
                  3500);
            }
          });
  if (const auto thIt = m_cachedThreads.constFind(m_focusedRank);
      thIt != m_cachedThreads.constEnd() && !thIt.value().isEmpty()) {
    QHash<int, QVector<StackFrameEntry>> stacksByTid;
    const auto focusedFrames = m_cachedStackFrames.value(m_focusedRank);
    for (const auto& th : thIt.value()) {
      if (th.isCurrent && !focusedFrames.isEmpty()) stacksByTid.insert(th.threadId, focusedFrames);
    }
    const qint64 livePid = m_coordinator ? m_coordinator->pidForRank(m_focusedRank) : 0;
    const QString binPath = m_coordinator ? m_coordinator->currentBinaryPath() : QString();
    const bool hasOmpRuntime = gridlock::core::hpc::OmpdInspector::detectOpenMpRuntimeForTarget(binPath, livePid);
    m_openMpInspectorWidget->setTargetProcessId(hasOmpRuntime ? livePid : 0);
    m_openMpInspectorWidget->updateFromDebuggerThreads(thIt.value(), stacksByTid, hasOmpRuntime);
  }
  m_openMpInspectorWidget->reloadStyle();
  return m_openMpInspectorWidget;
}

OsThreadsView* MainWindow::ensureOsThreadsView() {
  if (m_osThreadsView) return m_osThreadsView;
  if (auto ph = m_lazyBottomTabs.value(QStringLiteral("OsThreadsView"))) {
    (void)ph->ensureMaterialized();
  }
  return m_osThreadsView;
}

QWidget* MainWindow::buildLazyOsThreadsView() {
  if (m_osThreadsView) return m_osThreadsView;
  m_osThreadsView = new OsThreadsView(m_bottomTabs);
  m_osThreadsView->setObjectName(QStringLiteral("OsThreadsView"));
  const auto ps = gridlock::core::ConfigManager::instance().loadProjectSettings();
  m_osThreadsView->setTracingEnabled(ps.enablePthreadTracing);
  connect(m_osThreadsView, &OsThreadsView::tracingToggled, this, [this](bool enabled) {
    auto proj = gridlock::core::ConfigManager::instance().loadProjectSettings();
    proj.enablePthreadTracing = enabled;
    gridlock::core::ConfigManager::instance().saveProjectSettings(proj);
    if (statusBar()) {
      statusBar()->showMessage(
          enabled ? tr("Pthread contention tracing (LD_PRELOAD) enabled for next launch.")
                  : tr("Pthread contention tracing disabled."),
          3000);
    }
  });
  connect(m_osThreadsView, &OsThreadsView::focusThreadRequested, this,
          [this](int rank, qint64, int debuggerThreadId) {
            if (m_coordinator && debuggerThreadId > 0) {
              m_coordinator->selectStackFrame(rank, debuggerThreadId, 0);
            }
          });
  if (auto* gdbCoord = dynamic_cast<GdbRankCoordinator*>(m_coordinator)) {
    if (!gdbCoord->activePthreadTraceFile().isEmpty()) {
      m_osThreadsView->setTraceFilePath(gdbCoord->activePthreadTraceFile());
    }
  }
  for (auto it = m_cachedThreads.cbegin(); it != m_cachedThreads.cend(); ++it) {
    m_osThreadsView->updateFromDebuggerThreads(it.key(), it.value());
  }
  m_osThreadsView->reloadStyle();
  return m_osThreadsView;
}

// ---------------------------------------------------------------------------
// Lazy Central DisassemblyView Factory
// ---------------------------------------------------------------------------

DisassemblyView* MainWindow::ensureDisassemblyView() {
  if (m_disassemblyView) return m_disassemblyView;
  auto* masterHorizontalSplitter = findChild<QSplitter*>(QStringLiteral("MasterHorizontalSplitter"));
  // Construct with MainWindow as temporary parent so QSplitter::replaceWidget() reparents cleanly.
  m_disassemblyView = new DisassemblyView(this);
  m_disassemblyView->setMinimumWidth(120);
  m_disassemblyView->setMaximumWidth(QWIDGETSIZE_MAX);
  m_disassemblyView->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  m_disassemblyView->setContentsMargins(0, 0, 0, 0);

  connect(m_disassemblyView, &DisassemblyView::closeRequested, this, [this]() {
    if (m_disassemblySplitPinned) setDisassemblySplitVisible(false);
    else if (m_workspacePerspective == WorkspacePerspective::Binary) setWorkspacePerspective(WorkspacePerspective::Source);
    else setDisassemblySplitVisible(false);
  });
  connect(m_disassemblyView, &DisassemblyView::patchesChanged, this, [this](bool hasPatches) {
    if (m_revertAllPatchesAction) m_revertAllPatchesAction->setEnabled(hasPatches);
  });
  connect(m_disassemblyView, &DisassemblyView::addressSelected, this, [this](uint64_t addr) {
    seekToAddressOrExpression(QStringLiteral("0x%1").arg(addr, 8, 16, QChar('0')));
    QString targetFile;
    int targetLine = -1;
    if (m_elfInspector && m_elfInspector->isValid()) {
      const auto loc = m_elfInspector->addressToSourceLocation(addr);
      if (loc.isValid()) {
        targetFile = loc.filePath;
        targetLine = loc.line;
      }
    }
    if (targetLine <= 0) targetLine = addressToSourceLine(addr);
    if (targetLine <= 0) return;
    if (!targetFile.isEmpty() && m_editorTabManager) {
      QList<SourceCodeView*> matches = m_editorTabManager->viewsForFile(targetFile);
      if (matches.isEmpty()) {
        const QString targetBase = QFileInfo(targetFile).fileName();
        for (SourceCodeView* sv : m_editorTabManager->openViews()) {
          if (sv && !targetBase.isEmpty() &&
              QFileInfo(sv->currentFile()).fileName().compare(targetBase, Qt::CaseInsensitive) == 0) {
            matches.append(sv);
          }
        }
      }
      if (!matches.isEmpty()) {
        auto* priTabs = m_editorTabManager->primaryTabWidget();
        auto* secTabs = m_editorTabManager->secondaryTabWidget();
        bool alreadyVisibleInAnyPane = false;
        for (SourceCodeView* sv : matches) {
          if (!sv) continue;
          if ((priTabs && priTabs->currentWidget() == sv) ||
              (secTabs && secTabs->isVisible() && secTabs->currentWidget() == sv)) {
            alreadyVisibleInAnyPane = true;
            break;
          }
        }
        if (!alreadyVisibleInAnyPane) {
          SourceCodeView* preferred = matches.first();
          const bool preferSecondary = (m_editorTabManager->focusedPane() == EditorTabManager::SplitPane::Secondary);
          for (SourceCodeView* sv : matches) {
            if (!sv) continue;
            if (preferSecondary && secTabs && secTabs->indexOf(sv) >= 0) { preferred = sv; break; }
            if (!preferSecondary && priTabs && priTabs->indexOf(sv) >= 0) { preferred = sv; break; }
          }
          if (preferred) {
            if (priTabs && priTabs->indexOf(preferred) >= 0) priTabs->setCurrentWidget(preferred);
            else if (secTabs && secTabs->indexOf(preferred) >= 0) secTabs->setCurrentWidget(preferred);
          }
        }
        for (SourceCodeView* sv : matches) {
          if (sv) sv->highlightExecutionLine(targetLine);
        }
        return;
      }
      if (QFileInfo::exists(targetFile)) {
        SourceCodeView* opened = (m_editorTabManager->focusedPane() == EditorTabManager::SplitPane::Secondary)
                                     ? m_editorTabManager->openFileInSplit(targetFile, m_editorTabManager->splitOrientation())
                                     : m_editorTabManager->openFile(targetFile);
        if (opened) opened->highlightExecutionLine(targetLine);
        return;
      }
    }
    if (SourceCodeView* srcView = sourceCodeView()) srcView->highlightExecutionLine(targetLine);
  });
  connect(m_disassemblyView, &DisassemblyView::instructionPatched, this, [this](uint64_t addr, const QByteArray& bytes) {
    if (m_elfInspector && m_elfInspector->isValid()) {
      if (!m_savedInstBytes.contains(addr)) m_savedInstBytes.insert(addr, m_elfInspector->readVirtualMemory(addr, bytes.size()));
      m_elfInspector->writeVirtualMemory(addr, bytes);
    }
    if (m_coordinator && (m_debugSessionActive || m_coordinator->processCount() > 0)) {
      const int rk = activeSteppingRank();
      m_patchedRanks.insert(rk);
      m_coordinator->writeMemory(rk, addr, bytes);
    }
  });
  connect(m_disassemblyView, &DisassemblyView::patchesReverted, this, [this]() {
    for (auto it = m_savedInstBytes.cbegin(); it != m_savedInstBytes.cend(); ++it) {
      if (it.value().isEmpty()) continue;
      if (m_elfInspector && m_elfInspector->isValid()) m_elfInspector->writeVirtualMemory(it.key(), it.value());
      if (m_coordinator && (m_debugSessionActive || m_coordinator->processCount() > 0)) {
        if (m_patchedRanks.isEmpty()) {
          m_coordinator->writeMemory(activeSteppingRank(), it.key(), it.value());
        } else {
          for (int rk : m_patchedRanks) m_coordinator->writeMemory(rk, it.key(), it.value());
        }
      }
    }
    m_savedInstBytes.clear();
    m_patchedRanks.clear();
  });
  connect(m_disassemblyView, &DisassemblyView::documentationRequested, this, &MainWindow::lookupSymbolDocumentation);
  connect(m_disassemblyView, &DisassemblyView::seekInMemoryViewRequested, this, [this](uint64_t addr) {
    selectBottomToolGroup(QStringLiteral("Debug"));
    if (MemView* mv = ensureMemView()) {
      if (m_bottomTabs) m_bottomTabs->setCurrentWidget(mv);
    }
    seekToAddressOrExpression(QStringLiteral("0x%1").arg(addr, 8, 16, QLatin1Char('0')));
  });
  connect(m_disassemblyView, &DisassemblyView::sendToCalculatorRequested, this,
          &MainWindow::openProgrammerCalculatorWithText, Qt::UniqueConnection);
  m_disassemblyView->setProperty("gl_exec_wired", true);
  connect(m_disassemblyView, &DisassemblyView::stepInstructionRequested, this, &MainWindow::stepInstructionWorkflow);
  connect(m_disassemblyView, &DisassemblyView::nextInstructionRequested, this, &MainWindow::nextInstructionWorkflow);
  connect(m_disassemblyView, &DisassemblyView::runToAddressRequested, this, &MainWindow::runToAddressWorkflow);
  connect(m_disassemblyView, &DisassemblyView::jumpToAddressRequested, this,
          [this](uint64_t a) { jumpToAddressWorkflow(a); });

  if (masterHorizontalSplitter) {
    const int phIdx = m_disassemblyPlaceholder ? masterHorizontalSplitter->indexOf(m_disassemblyPlaceholder) : -1;
    if (phIdx >= 0) {
      QWidget* oldPh = masterHorizontalSplitter->replaceWidget(phIdx, m_disassemblyView);
      if (oldPh) oldPh->deleteLater();
      m_disassemblyPlaceholder = nullptr;
    } else {
      masterHorizontalSplitter->addWidget(m_disassemblyView);
    }
    masterHorizontalSplitter->setStretchFactor(0, 45);
    masterHorizontalSplitter->setStretchFactor(1, 55);
  }
  if (m_editorTabManager) {
    m_editorTabManager->installEventFilter(new LazySourceEditorVisibilitySync(m_editorTabManager, m_disassemblyView));
    m_disassemblyView->setSourceEditorActive(!m_editorTabManager->isHidden());
  }
  if (m_editorViewMode == EditorViewMode::SourceOnly && !m_disassemblySplitPinned) {
    m_disassemblyView->setMinimumWidth(0);
    m_disassemblyView->hide();
  }
  m_disassemblyView->reloadStyle();
  return m_disassemblyView;
}

// ---------------------------------------------------------------------------
// Lazy Bottom-Console Tab Factories
// ---------------------------------------------------------------------------

FindInFilesDockWidget* MainWindow::ensureFindInFilesDock() {
  if (m_findInFilesDock) return m_findInFilesDock;
  if (auto ph = m_lazyBottomTabs.value(QStringLiteral("FindInFilesDock"))) {
    (void)ph->ensureMaterialized();
  }
  return m_findInFilesDock;
}

QWidget* MainWindow::buildLazyFindInFilesDock() {
  if (m_findInFilesDock) return m_findInFilesDock;
  m_findInFilesDock = new FindInFilesDockWidget(m_bottomTabs);
  m_findInFilesDock->setWorkspaceRootResolver([this]() -> QString {
    QString explorerRoot = m_projectExplorerWidget ? m_projectExplorerWidget->rootPath() : QString();
    if (explorerRoot.isEmpty() && !m_currentFile.isEmpty() && QFileInfo::exists(m_currentFile)) {
      explorerRoot = QFileInfo(m_currentFile).absolutePath();
    }
    return gridlock::core::utils::SearchEverywhereEngine::resolveWorkspaceRoot(
        m_activeWorkspaceDir, explorerRoot);
  });
  connect(m_findInFilesDock, &FindInFilesDockWidget::navigateToMatchRequested, this,
          [this](const QString& absPath, int line, int col) { (void)openFileAtLine(absPath, line, col + 1); });
  connect(m_findInFilesDock, &FindInFilesDockWidget::filesModified, this, [this](const QStringList& paths) {
    if (m_editorTabManager) m_editorTabManager->syncFilesFromDisk(paths);
  });
  m_findInFilesDock->reloadStyle();
  return m_findInFilesDock;
}

GdbConsoleWidget* MainWindow::ensureGdbConsoleWidget() {
  if (m_gdbConsoleWidget) return m_gdbConsoleWidget;
  if (auto ph = m_lazyBottomTabs.value(QStringLiteral("GdbConsoleWidget"))) {
    (void)ph->ensureMaterialized();
  }
  return m_gdbConsoleWidget;
}

QWidget* MainWindow::buildLazyGdbConsoleWidget() {
  if (m_gdbConsoleWidget) return m_gdbConsoleWidget;
  m_gdbConsoleWidget = new GdbConsoleWidget(m_bottomTabs);
  m_gdbConsoleWidget->setObjectName(QStringLiteral("GdbConsoleWidget"));
  m_gdbConsoleWidget->setAttribute(Qt::WA_StyledBackground, true);
  m_gdbConsoleWidget->setContentsMargins(0, 0, 0, 0);
  if (QLayout* l = m_gdbConsoleWidget->layout()) {
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(0);
  }
  m_gdbConsoleWidget->setProperty("gl_repl_bound", true);
  connect(m_gdbConsoleWidget, &GdbConsoleWidget::commandEntered, this,
          [this](int rank, const QString& cmd) { if (m_coordinator) m_coordinator->sendDebuggerCommand(rank, cmd); });
  if (m_coordinator) {
    connect(m_coordinator, &IBackendCoordinator::debuggerConsoleOutput,
            m_gdbConsoleWidget, &GdbConsoleWidget::appendDebuggerConsoleOutput, Qt::UniqueConnection);
  }
  const bool showMpi = configuredRankCount() > 1 || m_remoteAttachSession;
  for (const QString& id : {QStringLiteral("gdbConsoleTargetLabel"), QStringLiteral("gdbConsoleRankCombo")}) {
    if (QWidget* w = m_gdbConsoleWidget->findChild<QWidget*>(id)) w->setVisible(showMpi);
  }
  m_gdbConsoleWidget->reloadStyle();
  return m_gdbConsoleWidget;
}

}  // namespace gridlock::ui
