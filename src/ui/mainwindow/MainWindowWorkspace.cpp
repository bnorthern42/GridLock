/**
 * @file MainWindowWorkspace.cpp
 * @brief Implements the four-zone docking architecture and workspace layout choreography.
 *
 * Constructs and arranges the left symbol/project explorer dock, central source and
 * disassembly/CFG splitters, right-hand CPU state inspection docks (Variables, Registers,
 * Watch Expressions, Server Rack), and bottom console/memory tabs.
 */

#include "MainWindow.hpp"
#include <QCoreApplication>
#include "../../core/binary/ElfBinaryInspector.hpp"
#include "../../core/hpc/dap/DapCoordinator.hpp"
#include "../../core/hpc/dwarf/DwarfStructLayoutAnalyzer.hpp"
#include "../../core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../core/hpc/memory/MemoryDiffer.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/SessionManager.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../../core/plugins/PluginHostBridge.hpp"
#include "../../core/plugins/loader/PluginManager.hpp"
#include "../../core/project/ProjectScaffolder.hpp"
#include "../dialogs/project/ProjectWizard.hpp"
#include "../widgets/explorer/SpackManager.hpp"
#include "../EditorTabManager.hpp"
#include "../widgets/console/GdbConsoleWidget.hpp"
#include "../docks/BuildDiagnosticsDockWidget.hpp"
#include "../docks/FindInFilesDockWidget.hpp"
#include "../docks/PluginReportDockWidget.hpp"
#include "../docks/SymbolsDockWidget.hpp"
#include "../docks/TerminalDockWidget.hpp"
#include "../docks/TerminalSessionContainer.hpp"
#include "../docks/VariablesDockWidget.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/memory/RegisterView.hpp"
#include "../views/mpi/ServerRackView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../widgets/mpi/DifferentialGrid.hpp"
#include "../widgets/ExpressionEvaluatorWidget.hpp"
#include "../widgets/console/HpcConsoleWidget.hpp"
#include "../widgets/mpi/CollectiveAlignmentWidget.hpp"
#include "../widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../../core/mpi/MpiCommunicatorRegistry.hpp"
#include "../views/mpi/MpiCartesianGridWidget.hpp"
#include "../widgets/OpenMpInspectorWidget.hpp"
#include "../widgets/explorer/ProjectExplorerWidget.hpp"
#include "../widgets/ReferenceManualWidget.hpp"

#include <QButtonGroup>
#include <QDir>
#include <QDockWidget>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QSplitter>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrent>
#include <memory>

namespace gridlock::ui {

/** @brief Constructs and docks all secondary workspace inspection panels and editors. */
void MainWindow::setupDocks() {
  // Left Zone: Project Files explorer
  m_projectExplorerWidget = new ProjectExplorerWidget(this);
  m_projectExplorerWidget->setObjectName("ProjectExplorerDock");
  m_projectExplorerWidget->setBinaryTabsVisible(false);
  addDockWidget(Qt::LeftDockWidgetArea, m_projectExplorerWidget);
  setupDockTitleBar(m_projectExplorerWidget, QStringLiteral("PROJECT / FILES"));
  m_dockHomeSlots.insert(m_projectExplorerWidget, {nullptr, -1, Qt::LeftDockWidgetArea});

  connect(&gridlock::core::managers::SessionManager::instance(), &gridlock::core::managers::SessionManager::sessionLoaded,
          this, [this](const QString& dir) { switchWorkspaceDirectory(dir); m_sessionRestoredEmptyBps = m_persistentBreakpoints.isEmpty(); });
  connect(m_projectExplorerWidget, &ProjectExplorerWidget::workspaceRootChanged, this, &MainWindow::switchWorkspaceDirectory);
  connect(m_projectExplorerWidget, &ProjectExplorerWidget::fileDoubleClicked, this,
          [this](const QString& filePath) { if (m_editorTabManager) loadSourceFile(filePath); });
  connect(m_projectExplorerWidget, &ProjectExplorerWidget::openFileRequested, this,
          [this](const QString& filePath) { if (m_editorTabManager) loadSourceFile(filePath); });
  connect(m_projectExplorerWidget, &ProjectExplorerWidget::splitFileRequested, this,
          [this](const QString& filePath, Qt::Orientation orientation) {
            if (!m_editorTabManager) return;
            if (auto* view = m_editorTabManager->openFileInSplit(filePath, orientation)) {
              m_currentFile = !view->currentFile().isEmpty() ? view->currentFile() : filePath;
              syncTabBreakpointMetadata(view);
              view->setActiveFocusRank(m_focusedRank);
              const QString absolutePath = QFileInfo(m_currentFile).absoluteFilePath();
              const auto cachedDiags =
                  gridlock::core::ClangdLspClient::instance().cachedDiagnosticsForFile(absolutePath);
              if (!cachedDiags.isEmpty() && view->diagnostics().isEmpty()) {
                view->setDiagnostics(cachedDiags);
              }
              syncDisassemblyDecompilerVisibility(false);
            }
          });
  connect(m_projectExplorerWidget, &ProjectExplorerWidget::symbolAddressSelected, this,
          [this](uint64_t address, const QString&) { seekToAddressOrExpression(QStringLiteral("0x%1").arg(address, 8, 16, QChar('0'))); });

  // Center & Bottom Zone Splitter: Divides central code/disassembly from bottom tabs.
  auto* mainVerticalSplitter = new QSplitter(Qt::Vertical, this);
  mainVerticalSplitter->setObjectName("MainVerticalSplitter");
  mainVerticalSplitter->setMinimumWidth(240);
  mainVerticalSplitter->setContentsMargins(0, 0, 0, 0);
  mainVerticalSplitter->setHandleWidth(4);
  mainVerticalSplitter->setChildrenCollapsible(false);
  mainVerticalSplitter->setOpaqueResize(true);

  // Center Zone: Source Code (Left) & Disassembly View (Right) side-by-side
  auto* masterHorizontalSplitter = new QSplitter(Qt::Horizontal, mainVerticalSplitter);
  masterHorizontalSplitter->setObjectName("MasterHorizontalSplitter");
  masterHorizontalSplitter->setContentsMargins(0, 0, 0, 0);
  masterHorizontalSplitter->setHandleWidth(4);
  masterHorizontalSplitter->setChildrenCollapsible(false);
  masterHorizontalSplitter->setOpaqueResize(true);

  // Instantiate multi-tab source code editor manager.
  m_editorTabManager = new EditorTabManager(masterHorizontalSplitter);
  m_editorTabManager->setBreakpointRestoreHook([this](bool restoring) { setRestoringBreakpoints(restoring); });
  m_editorTabManager->setMinimumWidth(120);
  m_editorTabManager->setMaximumWidth(QWIDGETSIZE_MAX);
  m_editorTabManager->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  m_editorTabManager->setDocumentMode(true);
  m_editorTabManager->setContentsMargins(0, 0, 0, 0);
  if (m_editorTabManager->tabBar()) {
    m_editorTabManager->tabBar()->setUsesScrollButtons(true);
    m_editorTabManager->tabBar()->setElideMode(Qt::ElideNone);
  }
  connect(m_editorTabManager, &EditorTabManager::toggleBreakpointRequested, this, [this](const QString& loc) {
    if (auto* gdbCoord = dynamic_cast<gridlock::GdbRankCoordinator*>(m_coordinator)) gdbCoord->insertBreakpoint(loc);
  });
  connect(m_editorTabManager, &EditorTabManager::breakpointToggled, this,
          [this](const QString& file, int line, bool isSet, const QString& condition) {
            const QFileInfo fi(file);
            const QString absoluteFilePath = fi.absoluteFilePath();
            const QString canonPath = fi.canonicalFilePath().isEmpty() ? absoluteFilePath : fi.canonicalFilePath();
            if (!isSet) {
              m_persistentBreakpoints[absoluteFilePath].remove(line);
              m_breakpointRankMeta[absoluteFilePath].remove(line);
              if (canonPath != absoluteFilePath) m_breakpointRankMeta[canonPath].remove(line);
            } else {
              m_persistentBreakpoints[absoluteFilePath].insert(line);
              const bool existed = m_breakpointRankMeta.value(absoluteFilePath).contains(line);
              auto& meta = m_breakpointRankMeta[absoluteFilePath][line];
              if (!condition.trimmed().isEmpty() || !existed) {
                meta.condition = condition.trimmed();
              }
              if (canonPath != absoluteFilePath) m_breakpointRankMeta[canonPath][line] = meta;
            }
            gridlock::core::ConfigManager::instance().saveBreakpoints(m_persistentBreakpoints);
            persistBreakpointMetadataToConfig();
            refreshBreakpointsDock();
            if (m_disassemblyView) {
              const uint64_t bpAddr = sourceLineToAddress(line);
              if (bpAddr != 0ULL && m_disassemblyView->isBookmarked(bpAddr) != isSet) m_disassemblyView->toggleBookmark(bpAddr);
            }
            if (auto* gdbCoord = dynamic_cast<gridlock::GdbRankCoordinator*>(m_coordinator)) {
              gdbCoord->broadcastBreakpoint(absoluteFilePath, line, isSet, condition);
            } else if (auto* dapCoord = dynamic_cast<DapCoordinator*>(m_coordinator)) {
              dapCoord->toggleBreakpoint(absoluteFilePath, line);
            }
          });
  connect(m_editorTabManager, &EditorTabManager::openExecutionControlRequested, this,
          [this](const QString& f, int ln) { openExecutionControlCenter(f, ln); });
  connect(m_editorTabManager, &EditorTabManager::hoverVariableRequested, this,
          [this](const QString& varName, const QPoint& globalPos) {
            if (auto* gdbCoord = dynamic_cast<gridlock::GdbRankCoordinator*>(m_coordinator)) {
              gdbCoord->evaluateHoverVariable(m_focusedRank, varName, globalPos);
            }
          });
  connect(m_editorTabManager, &EditorTabManager::hideHoverTooltip, this, &MainWindow::hideHoverTooltipPopup);

  // Right Inspection Zone: Variables, Registers, Watch Expressions, and Server Rack
  m_variablesDockWidget = new VariablesDockWidget(this);
  m_variablesDockWidget->setObjectName("VariablesWidget");
  connect(m_variablesDockWidget, &VariablesDockWidget::plotArrayRequested, this,
          [this](const QString& expr, const QString& typ) { openArrayPlotter(expr, typ); });
  connect(m_variablesDockWidget, &VariablesDockWidget::visualizeInPointerGraphRequested, this,
          [this](const QString& expr, const QString&, const QString& val, const QString& typ) { openPointerGraphVisualizer(expr, val, typ); });
  connect(m_variablesDockWidget, &VariablesDockWidget::inspectStructLayoutRequested, this,
          [this](const QString& typeName) { openStructLayoutInspector(typeName); });
  auto* variablesDock = new QDockWidget("Variables", this);
  variablesDock->setObjectName("VariablesDock");
  variablesDock->setWidget(m_variablesDockWidget);
  setupDockTitleBar(variablesDock, QStringLiteral("VARIABLES"));
  m_dockHomeSlots.insert(variablesDock, {nullptr, -1, Qt::RightDockWidgetArea});

  m_registerView = new RegisterView(this);
  m_registerView->setObjectName("RegisterViewWidget");
  connect(m_registerView, &RegisterView::addressActivated, this,
          [this](uint64_t addr) { seekToAddressOrExpression(QStringLiteral("0x%1").arg(addr, 8, 16, QChar('0'))); });
  connect(m_registerView, &RegisterView::openMemoryAtAddressRequested, this, [this](uint64_t addr) {
    const QString hex = QStringLiteral("0x%1").arg(addr, 0, 16);
    seekToAddressOrExpression(hex);
    if (m_memView) {
      activateBottomTab(m_memView);
      m_memView->setFocus();
    }
  });
  connect(m_registerView, &RegisterView::castRegisterAsTypeRequested, this,
          [this](const QString&, const QString&, const QString& castExpr) {
            if (castExpr.isEmpty()) return;
            if (m_expressionEvaluatorWidget) {
              m_expressionEvaluatorWidget->setExpression(castExpr);
              activateBottomTab(m_expressionEvaluatorWidget);
            }
            if (m_differentialGrid) {
              m_differentialGrid->addVariableColumn(castExpr);
              emit m_differentialGrid->watchVariableAdded(castExpr);
            }
            if (m_coordinator) {
              m_coordinator->evaluateExpression(m_focusedRank, castExpr);
            }
          });
  auto* registersDock = new QDockWidget("Registers", this);
  registersDock->setObjectName("RegisterViewDock");
  registersDock->setWidget(m_registerView);
  setupDockTitleBar(registersDock, QStringLiteral("REGISTERS"));
  m_dockHomeSlots.insert(registersDock, {nullptr, -1, Qt::RightDockWidgetArea});

  // Differential Grid: Cross-rank tabular matrix comparing watched variable values.
  m_differentialGrid = new DifferentialGrid(this);
  m_differentialGrid->setObjectName("DifferentialGrid");
  m_differentialGrid->verticalHeader()->setDefaultSectionSize(20);
  m_differentialGrid->horizontalHeader()->setDefaultSectionSize(96);
  connect(m_differentialGrid, &DifferentialGrid::watchVariableAdded, this, [this](const QString& name) {
    if (m_coordinator) m_coordinator->registerWatchVariable(name);
  });
  connect(m_differentialGrid, &DifferentialGrid::watchVariableRemoved, this, [this](const QString& name) {
    if (m_coordinator) m_coordinator->unregisterWatchVariable(name);
  });
  connect(m_differentialGrid, &DifferentialGrid::plotArrayRequested, this, [this](const QString& expr) { openArrayPlotter(expr); });
  connect(m_differentialGrid, &DifferentialGrid::graphPointerRequested, this,
          [this](const QString& expr, const QString& val) { openPointerGraphVisualizer(expr, val); });
  connect(m_differentialGrid, &DifferentialGrid::rankFocusRequested, this, &MainWindow::setFocusedRank);

  m_differentialGrid->setColumnHidden(0, true);
  m_differentialGrid->setRowHidden(0, true);
  m_differentialGrid->horizontalHeader()->setVisible(false);
  m_differentialGrid->verticalHeader()->setVisible(false);
  m_differentialGrid->horizontalHeader()->setMinimumSectionSize(64);
  m_differentialGrid->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
  m_differentialGrid->horizontalHeader()->setStretchLastSection(true);

  auto* watchContainer = new QWidget(this);
  auto* watchLayout = new QVBoxLayout(watchContainer);
  watchLayout->setContentsMargins(0, 0, 0, 0);
  watchLayout->setSpacing(0);
  auto* watchToolbar = new QWidget(watchContainer);
  watchToolbar->setObjectName("watchToolbar");
  auto* watchBarLayout = new QHBoxLayout(watchToolbar);
  watchBarLayout->setContentsMargins(3, 2, 3, 2);
  watchBarLayout->setSpacing(3);
  auto* watchInput = new QLineEdit(watchToolbar);
  watchInput->setObjectName("watchExpressionInput");
  watchInput->setPlaceholderText("New watch expression...");
  watchInput->setToolTip(tr("Enter a C/C++ expression to evaluate across all MPI ranks (press Enter to add)"));
  watchInput->setFixedHeight(22);
  auto* addWatchBtn = new QPushButton("+ Watch", watchToolbar);
  addWatchBtn->setObjectName("addWatchBtn");
  addWatchBtn->setToolTip(tr("Add watch expression column to the MPI Watch table"));
  addWatchBtn->setFixedHeight(22);
  auto submitWatch = [this, watchInput]() {
    if (const QString expr = watchInput->text().trimmed(); !expr.isEmpty() && m_differentialGrid) {
      m_differentialGrid->addVariableColumn(expr);
      emit m_differentialGrid->watchVariableAdded(expr);
      watchInput->clear();
    }
  };
  connect(addWatchBtn, &QPushButton::clicked, this, submitWatch);
  connect(watchInput, &QLineEdit::returnPressed, this, submitWatch);
  watchBarLayout->addWidget(watchInput, 1);
  watchBarLayout->addWidget(addWatchBtn);
  const int commCtrlMinH = (std::max)(22, QFontMetrics(gridlock::core::ThemeManager::uiFont()).height() + 6);
  m_watchCommCombo = new QComboBox(watchToolbar);
  m_watchCommCombo->setObjectName(QStringLiteral("watchCommFilterCombo"));
  m_watchCommCombo->setToolTip(tr("Filter Differential Watch rows by MPI communicator"));
  m_watchCommCombo->setMinimumHeight(commCtrlMinH);
  m_watchCommCombo->setMinimumContentsLength(8);
  m_watchCommCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  m_watchCommCombo->addItem(tr("All (MPI_COMM_WORLD)"), QStringLiteral("MPI_COMM_WORLD"));
  connect(m_watchCommCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
    if (!m_watchCommCombo || idx < 0) return;
    applyWatchCommunicatorFilter(m_watchCommCombo->itemData(idx).toString());
  });
  watchBarLayout->addWidget(m_watchCommCombo);
  watchLayout->addWidget(watchToolbar);
  watchLayout->addWidget(m_differentialGrid, 1);
  auto* watchDock = new QDockWidget("Watch", this);
  watchDock->setObjectName("WatchExpressionsDock");
  watchDock->setWidget(watchContainer);
  setupDockTitleBar(watchDock, QStringLiteral("WATCH"));
  m_dockHomeSlots.insert(watchDock, {nullptr, -1, Qt::RightDockWidgetArea});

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
              if (m_memView) {
                (void)m_memView->seekToAddress(address);
                activateBottomTab(m_memView);
                m_memView->setFocus();
              }
            } else if (m_disassemblyView) {
              if (m_disassemblyView->isHidden()) setDisassemblySplitVisible(true);
              (void)m_disassemblyView->seekToAddress(address);
              m_disassemblyView->setFocus();
            }
          });
  auto* symbolsDock = new QDockWidget("Symbols", this);
  symbolsDock->setObjectName("SymbolsDock");
  symbolsDock->setWidget(m_symbolsDockWidget);
  setupDockTitleBar(symbolsDock, QStringLiteral("SYMBOLS / STRINGS"));
  m_dockHomeSlots.insert(symbolsDock, {nullptr, -1, Qt::RightDockWidgetArea});

  // Server Rack Overview with compact state filter strip (All, Deadlocked/Diverged, Stopped, Running).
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
  m_serverRackView->setObjectName("ServerRackViewWidget");
  auto addRackFilterBtn = [&](const QString& label, const QString& objName, const QString& filterKey,
                              const QString& tip, bool checked) {
    auto* b = new QToolButton(rackFilterBar);
    b->setObjectName(objName); b->setText(label); b->setToolTip(tip);
    b->setCheckable(true); b->setChecked(checked); b->setMinimumHeight(commCtrlMinH); b->setAutoRaise(false);
    rackFilterGrp->addButton(b); rackFilterLay->addWidget(b);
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
  m_commRegistry = new gridlock::core::mpi::MpiCommunicatorRegistry(this);
  connect(m_commRegistry, &gridlock::core::mpi::MpiCommunicatorRegistry::communicatorsChanged, this,
          &MainWindow::syncCommunicatorViews, Qt::UniqueConnection);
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
    if (m_memView) {
      m_memView->setFocusedRank(rankId);
      activateBottomTab(m_memView);
      m_memView->setFocus();
    }
  });
  auto* serverRackDock = new QDockWidget("Server Rack", this);
  serverRackDock->setObjectName("ServerRackDock");
  serverRackDock->setWidget(rackContainer);
  setupDockTitleBar(serverRackDock, QStringLiteral("SERVER RACK"));
  m_dockHomeSlots.insert(serverRackDock, {nullptr, -1, Qt::RightDockWidgetArea});

  // Consolidate right sidebar into two balanced vertical zones before setCentralWidget():
  // Upper (Variables | Registers | Watch | hidden PluginReportDock) over Lower (Call Stack | Server Rack).
  if (!m_pluginReportDock) {
    m_pluginReportDock = new PluginReportDockWidget(this);
    m_pluginReportDock->installEventFilter(this);
    setupDockTitleBar(m_pluginReportDock, QStringLiteral("PLUGIN REPORTS"));
    m_dockHomeSlots.insert(m_pluginReportDock, {nullptr, -1, Qt::RightDockWidgetArea});
    m_pluginReportDock->hide();
  }
  setupCallStackDock();
  for (auto* tb : findChildren<QTabBar*>()) {
    tb->setUsesScrollButtons(true);
    tb->setElideMode(Qt::ElideNone);
    tb->setExpanding(false);
  }

  connect(m_editorTabManager, &EditorTabManager::pinVariableRequested, this, [this, watchDock](const QString& varName) {
    if (auto* gdbCoord = dynamic_cast<gridlock::GdbRankCoordinator*>(m_coordinator)) gdbCoord->registerWatchVariable(varName);
    if (m_differentialGrid) m_differentialGrid->addVariableColumn(varName);
    if (watchDock) { watchDock->show(); watchDock->raise(); }
  });
  connect(m_editorTabManager, &EditorTabManager::disassemblySplitRequested, this, [this](Qt::Orientation orientation) {
    setDisassemblySplitVisible(true, orientation);
  });
  connect(m_editorTabManager, &EditorTabManager::splitStateChanged, this, [this](bool, Qt::Orientation) {
    if (m_disassemblySplitPinned && !m_disassemblySplitOrientationOverride.has_value()) {
      syncDisassemblySplitLayout();
    }
  });
  connect(m_editorTabManager, &EditorTabManager::fileLoadWarning, this, [this](const QString& path, const QString& msg) {
    const QString label = path.isEmpty() ? msg : QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(), msg);
    if (statusBar()) statusBar()->showMessage(label, 6000);
  });

  // Disassembly & CFG Graph View: Dual-mode linear assembly and basic-block graph renderer.
  m_disassemblyView = new DisassemblyView(masterHorizontalSplitter);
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

  masterHorizontalSplitter->addWidget(m_editorTabManager);
  masterHorizontalSplitter->addWidget(m_disassemblyView);
  connect(masterHorizontalSplitter, &QSplitter::splitterMoved, this, [this](int, int) {
    recordCurrentSplitRatio();
  });

  // Synchronize DisassemblyView decompiler suppression whenever Source Editor is shown or hidden.
  class SourceEditorVisibilitySync final : public QObject {
   public:
    SourceEditorVisibilitySync(QWidget* ed, DisassemblyView* dv) : QObject(ed), m_ed(ed), m_dv(dv) {}
    bool eventFilter(QObject* w, QEvent* ev) override {
      if (w == m_ed && m_dv && (ev->type() == QEvent::Show || ev->type() == QEvent::ShowToParent ||
                                ev->type() == QEvent::Hide || ev->type() == QEvent::HideToParent)) {
        m_dv->setSourceEditorActive(!m_ed->isHidden());
        if (auto* mw = qobject_cast<MainWindow*>(m_ed->window())) mw->syncDisassemblyDecompilerVisibility(false);
      }
      return QObject::eventFilter(w, ev);
    }
   private:
    QWidget* m_ed = nullptr;
    DisassemblyView* m_dv = nullptr;
  };
  m_editorTabManager->installEventFilter(new SourceEditorVisibilitySync(m_editorTabManager, m_disassemblyView));
  m_disassemblyView->setSourceEditorActive(!m_editorTabManager->isHidden());

  masterHorizontalSplitter->setStretchFactor(0, 45);
  masterHorizontalSplitter->setStretchFactor(1, 55);
  masterHorizontalSplitter->setSizes({430, 520});
  mainVerticalSplitter->addWidget(masterHorizontalSplitter);

  // Bottom Zone: Left 36px vertical tool-window icon rail paired with linked contextual sub-tabs.
  auto* bottomDockContainer = new QWidget(mainVerticalSplitter);
  bottomDockContainer->setObjectName(QStringLiteral("bottomDockContainer"));
  bottomDockContainer->setMinimumHeight(180);
  auto* bottomRowLayout = new QHBoxLayout(bottomDockContainer);
  bottomRowLayout->setContentsMargins(0, 0, 0, 0);
  bottomRowLayout->setSpacing(0);

  m_bottomToolRail = new QWidget(bottomDockContainer);
  m_bottomToolRail->setObjectName(QStringLiteral("bottomToolWindowRail"));
  m_bottomToolRail->setFixedWidth(36);
  m_bottomToolRail->setAttribute(Qt::WA_StyledBackground, true);

  m_bottomTabs = new QTabWidget(bottomDockContainer);
  m_bottomTabs->setObjectName("BottomConsoleTabs");
  m_bottomTabs->setMinimumWidth(200);
  m_bottomTabs->setMinimumHeight(180);
  m_bottomTabs->setDocumentMode(true);
  m_bottomTabs->setContentsMargins(0, 0, 0, 0);
  if (m_bottomTabs->tabBar()) {
    m_bottomTabs->tabBar()->setUsesScrollButtons(true);
    m_bottomTabs->tabBar()->setElideMode(Qt::ElideNone);
  }
  bottomRowLayout->addWidget(m_bottomToolRail);
  bottomRowLayout->addWidget(m_bottomTabs, 1);

  m_terminalDock = new TerminalSessionContainer(m_bottomTabs);
  m_terminalDock->setObjectName("TerminalDock");

  m_expressionEvaluatorWidget = new ExpressionEvaluatorWidget(m_bottomTabs);
  m_expressionEvaluatorWidget->setObjectName("ExpressionEvaluatorDock");
  auto* emptyEvalTitle = new QWidget(m_expressionEvaluatorWidget);
  emptyEvalTitle->setFixedSize(0, 0);
  m_expressionEvaluatorWidget->setTitleBarWidget(emptyEvalTitle);
  connect(m_expressionEvaluatorWidget, &ExpressionEvaluatorWidget::evaluateRequested, this,
          [this](const QString& expr) { if (m_coordinator) m_coordinator->evaluateExpression(m_focusedRank, expr); });

  m_referenceManualWidget = new ReferenceManualWidget(m_bottomTabs);
  m_referenceManualWidget->setObjectName("ReferenceManualWidget");

  m_gdbConsoleWidget = new GdbConsoleWidget(m_bottomTabs);
  m_gdbConsoleWidget->setObjectName("GdbConsoleWidget");

  m_memView = new MemView(m_bottomTabs);
  m_memView->setObjectName("MemViewDock");
  m_memView->setStructLayoutResolver([this](const QString& typeName) {
    const QString bin = !m_loadedBinaryPath.isEmpty() ? m_loadedBinaryPath : activeTargetBinaryPath();
    return gridlock::core::hpc::DwarfStructLayoutAnalyzer::analyzeStructFromBinary(bin, typeName);
  });

  m_spackManager = new HpcConsoleWidget(m_hpcBackend, m_bottomTabs);
  m_spackManager->setObjectName("HpcConsoleDock");

  connect(m_memView, &MemView::requestMemory, this, [this](const QString& address, int length) {
    seekToAddressOrExpression(address);
    if (m_coordinator) m_coordinator->readMemory(m_focusedRank, address, length);
  });
  connect(m_memView, &MemView::bytesPatched, this, [this](uint64_t addr, const QByteArray& bytes) {
    if (m_elfInspector && m_elfInspector->isValid()) m_elfInspector->writeVirtualMemory(addr, bytes);
    if (m_coordinator && (m_debugSessionActive || m_coordinator->processCount() > 0)) {
      m_coordinator->writeMemory(activeSteppingRank(), addr, bytes);
    }
  });
  connect(m_memView, &MemView::requestMemoryDiff, this,
          [this](int baseRank, int targetRank, const QString& addrStr, int length) {
            if (!m_coordinator) return;
            const pid_t basePid = m_coordinator->pidForRank(baseRank);
            const pid_t targetPid = m_coordinator->pidForRank(targetRank);
            bool ok = false;
            const quint64 addrInt = addrStr.toULongLong(&ok, 16);
            if (!ok) return;
            void* remoteAddr = reinterpret_cast<void*>(addrInt);
            QPointer<MainWindow> weakThis(this);
            (void)QtConcurrent::run([weakThis, basePid, targetPid, remoteAddr, length]() {
              auto result = gridlock::core::hpc::MemoryDiffer::compareMemory(basePid, targetPid, remoteAddr, length);
              if (QCoreApplication* app = QCoreApplication::instance()) {
                QMetaObject::invokeMethod(
                    app,
                    [weakThis, result, remoteAddr]() {
                      if (weakThis && weakThis->m_memView) weakThis->m_memView->displayMemoryDiff(result, remoteAddr);
                    },
                    Qt::QueuedConnection);
              }
            });
          });

  m_mpiDiagnosticsWidget = new MpiDiagnosticsWidget(m_bottomTabs);
  m_mpiDiagnosticsWidget->setOpenMpTabVisible(false);
  connect(m_mpiDiagnosticsWidget, &MpiDiagnosticsWidget::jumpToFrameRequested, this, &MainWindow::onRankSelected);
  if (auto* ca = m_mpiDiagnosticsWidget->collectiveAlignmentWidget()) {
    connect(ca, &CollectiveAlignmentWidget::jumpToCallerRequested,
            this, [this](int repRank, const QString& file, int line) {
              setFocusedRank(repRank);
              if (!file.isEmpty() && line > 0) (void)openFileAtLine(file, line);
            });
  }

  m_openMpInspectorDock = new QDockWidget(tr("OpenMP Inspector"), this);
  m_openMpInspectorDock->setObjectName(QStringLiteral("OpenMpInspectorDock"));
  m_openMpInspectorWidget = new OpenMpInspectorWidget(m_openMpInspectorDock);
  m_openMpInspectorWidget->setObjectName(QStringLiteral("OpenMpInspectorWidget"));
  m_openMpInspectorDock->setWidget(m_openMpInspectorWidget);
  setupDockTitleBar(m_openMpInspectorDock, QStringLiteral("OPENMP INSPECTOR"));
  addDockWidget(Qt::BottomDockWidgetArea, m_openMpInspectorDock);
  m_dockHomeSlots.insert(m_openMpInspectorDock, {nullptr, -1, Qt::BottomDockWidgetArea});
  m_openMpInspectorDock->setVisible(false);
  connect(m_openMpInspectorDock->toggleViewAction(), &QAction::triggered, this, [this](bool checked) {
    if (checked && m_openMpInspectorDock) m_openMpInspectorDock->raise();
    QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    s.setValue(QStringLiteral("MainWindow/OpenMpInspectorVisible"), checked);
  });
  auto focusOpenMpThread = [this](int debuggerThreadId, const QString& file, int line, quint64 addr) {
    if (m_coordinator && debuggerThreadId > 0) m_coordinator->selectStackFrame(m_focusedRank, debuggerThreadId, 0);
    if (!file.isEmpty() && QFileInfo::exists(file) && line > 0) (void)openFileAtLine(file, line);
    if (m_disassemblyView && addr != 0ULL) m_disassemblyView->setCurrentAddress(addr);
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
              statusBar()->showMessage(QStringLiteral("Aligned OpenMP Team #%1 (%2 thread(s); scheduler-locking off)").arg(teamId).arg(tids.size()), 3500);
            }
          });

  m_buildDiagnosticsDock = new BuildDiagnosticsDockWidget(m_bottomTabs);
  m_buildDiagnosticsDock->setSelectedProfile(gridlock::core::ConfigManager::instance().loadProjectSettings().buildProfile);
  connect(m_buildDiagnosticsDock, &BuildDiagnosticsDockWidget::profileSelected, this, [](const QString& prof) {
    auto& cfg = gridlock::core::ConfigManager::instance();
    auto ps = cfg.loadProjectSettings();
    ps.buildProfile = prof;
    cfg.saveProjectSettings(ps);
  });
  connect(m_buildDiagnosticsDock, &BuildDiagnosticsDockWidget::buildActionRequested, this, &MainWindow::buildTargetWorkflow);
  connect(m_buildDiagnosticsDock, &BuildDiagnosticsDockWidget::rebuildActionRequested, this, &MainWindow::rebuildTargetWorkflow);
  connect(m_buildDiagnosticsDock, &BuildDiagnosticsDockWidget::reconfigureActionRequested, this, &MainWindow::reconfigureTargetWorkflow);
  connect(m_buildDiagnosticsDock, &BuildDiagnosticsDockWidget::cleanActionRequested, this, &MainWindow::cleanTargetWorkflow);
  connect(m_buildDiagnosticsDock, &BuildDiagnosticsDockWidget::diagnosticsUpdated, this,
          [this](const QVector<gridlock::core::CompilerDiagnostic>& diagnostics) {
            pushBuildDiagnosticsToEditors(diagnostics);
            updateBuildTabTitle();
          });
  connect(m_buildDiagnosticsDock, &BuildDiagnosticsDockWidget::diagnosticActivated, this, [this](const QString& path, int line, int col) {
    loadSourceFile(path);
    if (auto* sv = sourceCodeView()) {
      sv->setCursorPosition((std::max)(1, line), (std::max)(0, col));
      sv->centerCursor();
      sv->setFocus();
    }
  });
  connect(m_buildDiagnosticsDock, &BuildDiagnosticsDockWidget::buildFinished, this, [this](bool ok, int exitCode, const gridlock::core::BuildCommandSpec& spec) {
    updateBuildTabTitle(); updateDebugToolbarState();
    updateStatusTelemetry(m_currentSeekOrPc, ok ? QStringLiteral("BUILD SUCCEEDED [%1]").arg(gridlock::core::BuildProfileManager::buildSystemName(spec.buildSystem))
                                                : QStringLiteral("BUILD FAILED [%1]").arg(gridlock::core::BuildProfileManager::buildSystemName(spec.buildSystem)));
    if (m_pluginManager && m_pluginManager->hostBridge()) {
      m_pluginManager->hostBridge()->autocmdDispatcher()->dispatchBuildFinished(
          spec.resolvedBuildDir.isEmpty() ? spec.workingDirectory : spec.resolvedBuildDir, exitCode);
    }
  });

  m_findInFilesDock = new FindInFilesDockWidget(m_bottomTabs);
  connect(m_findInFilesDock, &FindInFilesDockWidget::navigateToMatchRequested, this,
          [this](const QString& absPath, int line, int col) { (void)openFileAtLine(absPath, line, col + 1); });
  connect(m_findInFilesDock, &FindInFilesDockWidget::filesModified, this, [this](const QStringList& paths) {
    if (m_editorTabManager) m_editorTabManager->syncFilesFromDisk(paths);
  });

  m_bottomTabs->addTab(m_buildDiagnosticsDock, tr("Build"));
  m_bottomTabs->addTab(createProgramOutputTab(), QStringLiteral("Program Output"));
  m_bottomTabs->addTab(m_findInFilesDock, tr("Find in Files"));
  m_bottomTabs->addTab(m_gdbConsoleWidget, "GDB Console");
  m_bottomTabs->addTab(m_memView, "Memory View");
  m_bottomTabs->addTab(m_expressionEvaluatorWidget, "Evaluator");
  m_bottomTabs->addTab(m_mpiDiagnosticsWidget, "MPI Diagnostics");
  m_bottomTabs->addTab(m_spackManager, QStringLiteral("Package Manager"));
  m_bottomTabs->addTab(m_terminalDock, "Terminal");
  m_bottomTabs->addTab(m_referenceManualWidget, "Reference Manual");
  m_bottomTabs->setCurrentWidget(m_buildDiagnosticsDock);
  connect(m_bottomTabs, &QTabWidget::currentChanged, this, [this](int) {
    QWidget* activeTab = m_bottomTabs ? m_bottomTabs->currentWidget() : nullptr;
    if (activeTab == m_terminalDock && m_terminalDock) m_terminalDock->ensureShellStarted();
    else if (activeTab == m_spackManager && m_spackManager) static_cast<HpcConsoleWidget*>(m_spackManager)->ensurePackagesLoaded();
    else if (activeTab == m_referenceManualWidget && m_referenceManualWidget) m_referenceManualWidget->ensureDocsetsInitialized();
  });

  harmonizeBottomConsoleTabs();
  mainVerticalSplitter->addWidget(bottomDockContainer);
  mainVerticalSplitter->setStretchFactor(0, 68);
  mainVerticalSplitter->setStretchFactor(1, 32);
  mainVerticalSplitter->setSizes({600, 260});
  setCentralWidget(mainVerticalSplitter);

  const QList<QDockWidget*> sideDocks = {
      m_projectExplorerWidget, variablesDock, registersDock, watchDock, serverRackDock};
  for (QDockWidget* dock : sideDocks) {
    if (!dock) continue;
    dock->setMinimumWidth((std::max)(150, dock->minimumWidth()));
    dock->setMaximumWidth(QWIDGETSIZE_MAX);
    dock->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    if (QWidget* inner = dock->widget()) {
      inner->setMinimumWidth(150);
      inner->setMaximumWidth(QWIDGETSIZE_MAX);
      inner->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }
  }
  const int explorerWidth = (std::max)(230, m_projectExplorerWidget ? m_projectExplorerWidget->minimumWidth() : 230);
  resizeDocks({m_projectExplorerWidget, variablesDock}, {explorerWidth, 310}, Qt::Horizontal);
  if (auto* callStackDock = findChild<QDockWidget*>(QStringLiteral("CallStackDock"))) {
    resizeDocks({variablesDock, callStackDock}, {550, 450}, Qt::Vertical);
  }
}

/** @brief Saves the active workspace session and project settings to workspace.toml. */
bool MainWindow::saveSession(bool showStatusMessage) {
  const QString wsRoot = !m_activeWorkspaceDir.isEmpty()
                             ? m_activeWorkspaceDir
                             : (m_projectExplorerWidget ? m_projectExplorerWidget->rootPath() : QDir::currentPath());
  const QString targetPath = !m_activeSessionFilePath.isEmpty()
                                 ? m_activeSessionFilePath
                                 : QDir(wsRoot).filePath(QStringLiteral(".gridlock/workspace.toml"));
  QDir().mkpath(QFileInfo(targetPath).absolutePath());
  gridlock::core::managers::SessionState state;
  if (m_differentialGrid) {
    for (const auto& w : m_differentialGrid->getWatchExpressions()) state.watchedVariables.push_back(QString::fromStdString(w));
  }
  for (auto it = m_persistentBreakpoints.constBegin(); it != m_persistentBreakpoints.constEnd(); ++it) {
    for (int line : *it) state.activeBreakpoints.push_back(QStringLiteral("%1:%2").arg(it.key()).arg(line));
  }
  state.selectedRanks.push_back(m_focusedRank);
  auto& cfg = gridlock::core::ConfigManager::instance();
  cfg.saveProjectSettings(cfg.projectSettings());
  const bool ok = gridlock::core::managers::SessionManager::instance().saveSession(targetPath, state);
  if (ok) {
    m_sessionDirty = false;
    m_activeSessionFilePath = targetPath;
    gridlock::core::ConfigManager::instance().recordRecentSession(wsRoot);
    rebuildRecentSessionsMenu();
    if (showStatusMessage && statusBar()) {
      statusBar()->showMessage(QStringLiteral("Session saved to %1").arg(targetPath), 3000);
    }
  }
  return ok;
}

bool MainWindow::applyScaffoldedProject(const gridlock::core::ProjectScaffoldResult& result, int ranks) {
  if (!result.success || result.resolvedProjectRoot.isEmpty()) {
    if (!result.errorMessage.isEmpty()) {
      if (statusBar()) statusBar()->showMessage(result.errorMessage, 8000);
      appendProgramOutput(-1, QStringLiteral("[Project] %1").arg(result.errorMessage), true);
      flushProgramOutputBatch();
    }
    return false;
  }
  if (!switchWorkspaceDirectory(result.resolvedProjectRoot)) return false;

  const int clampedRanks = (std::max)(1, ranks);
  if (m_rankCountSpin) {
    m_rankCountSpin->setValue(
        std::clamp(clampedRanks, m_rankCountSpin->minimum(), m_rankCountSpin->maximum()));
  }
  if (!m_debugSessionActive && m_serverRackView) {
    m_serverRackView->setSessionIdle(m_rankCountSpin ? m_rankCountSpin->value() : clampedRanks);
  }
  if (!result.primarySourcePath.isEmpty() && QFileInfo::exists(result.primarySourcePath)) {
    loadSourceFile(result.primarySourcePath);
    if (SourceCodeView* sv = sourceCodeView()) {
      if (result.suggestedBreakpointLine > 0 && !sv->hasBreakpoint(result.suggestedBreakpointLine)) {
        sv->toggleBreakpoint(result.suggestedBreakpointLine);
      }
      sv->setFocus();
    }
  }
  const QString msg =
      tr("Project created. Press F5 to build and debug across %1 rank(s).").arg(clampedRanks);
  if (statusBar()) statusBar()->showMessage(msg, 8000);
  updateStatusTelemetry(m_currentSeekOrPc, msg);
  return true;
}

void MainWindow::openNewProjectWizard() {
  dialogs::ProjectWizard dialog(this);
  if (dialog.exec() != QDialog::Accepted) return;
  const auto result = gridlock::core::ProjectScaffolder::scaffoldProject(dialog.scaffoldSpec());
  (void)applyScaffoldedProject(result, dialog.ranks());
}

TerminalSessionContainer* MainWindow::terminalSessionContainer() noexcept {
  return qobject_cast<TerminalSessionContainer*>(m_terminalDock);
}

const TerminalSessionContainer* MainWindow::terminalSessionContainer() const noexcept {
  return qobject_cast<const TerminalSessionContainer*>(m_terminalDock);
}

}  // namespace gridlock::ui

