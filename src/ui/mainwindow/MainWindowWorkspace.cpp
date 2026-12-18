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
#include "../views/CodeDiagnosticsPanel.hpp"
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
#include "../widgets/mpi/MpiMessageQueueWidget.hpp"
#include "../../core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "../../core/mpi/MpiCommunicatorRegistry.hpp"
#include "../views/mpi/MpiCartesianGridWidget.hpp"
#include "../widgets/OpenMpInspectorWidget.hpp"
#include "../widgets/CaliperReportWidget.hpp"
#include "../../core/hpc/analysis/CaliperQueryParser.hpp"
#include "../widgets/LazyWidgetHost.hpp"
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
          [this](const QString& filePath) {
            if (gridlock::core::CaliperQueryParser::isCaliFilePath(filePath)) {
              openCaliperReport(filePath);
            } else if (m_editorTabManager) {
              loadSourceFile(filePath);
            }
          });
  connect(m_projectExplorerWidget, &ProjectExplorerWidget::openCaliperReportRequested, this,
          &MainWindow::openCaliperReport);
  connect(m_projectExplorerWidget, &ProjectExplorerWidget::runCaliQueryInTerminalRequested, this,
          &MainWindow::runCaliQueryInTerminal);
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
            const QString locKey = QStringLiteral("%1:%2").arg(absoluteFilePath).arg(line);
            if (m_disassemblyView) {
              uint64_t bpAddr = isSet ? 0ULL : m_resolvedBpAddrByLoc.take(locKey);
              if (bpAddr == 0ULL && m_elfInspector && m_elfInspector->isValid()) {
                bpAddr = m_elfInspector->sourceLocationToAddress(absoluteFilePath, line);
              }
              if (bpAddr != 0ULL) {
                m_disassemblyView->setBreakpointAddress(bpAddr, isSet);
                if (isSet) m_resolvedBpAddrByLoc.insert(locKey, bpAddr);
                else m_addressBreakpoints.remove(bpAddr);
              }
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
  const QPointer<MainWindow> selfOmpDiff(this);
  connect(m_variablesDockWidget, &VariablesDockWidget::trackAcrossOmpTeamThreadsRequested, this,
          [selfOmpDiff](const QString& expr) {
            if (!selfOmpDiff || !selfOmpDiff->m_differentialGrid || expr.trimmed().isEmpty()) return;
            const int rank = selfOmpDiff->m_variablesDockWidget ? selfOmpDiff->m_variablesDockWidget->currentRankId() : 0;
            int threads = 4;
            if (selfOmpDiff->m_openMpInspectorWidget) {
              const auto& snap = selfOmpDiff->m_openMpInspectorWidget->currentSnapshot();
              if (!snap.regions.isEmpty() && !snap.regions.first().teams.isEmpty()) {
                threads = (std::max)(1, static_cast<int>(snap.regions.first().teams.first().threads.size()));
              }
            }
            selfOmpDiff->m_differentialGrid->setOpenMpTeamThreadMode(rank, 1, threads);
            selfOmpDiff->m_differentialGrid->addVariableColumn(expr);
            if (auto* watchDock = selfOmpDiff->findChild<QDockWidget*>(QStringLiteral("WatchExpressionsDock"))) {
              watchDock->setVisible(true);
              watchDock->raise();
            }
          });
  auto* variablesDock = new QDockWidget("Variables", this);
  variablesDock->setObjectName("VariablesDock");
  variablesDock->setWidget(m_variablesDockWidget);
  setupDockTitleBar(variablesDock, QStringLiteral("VARIABLES"));
  m_dockHomeSlots.insert(variablesDock, {nullptr, -1, Qt::RightDockWidgetArea});

  auto* registersDock = new QDockWidget("Registers", this);
  registersDock->setObjectName("RegisterViewDock");
  auto* regLazyHost = new LazyDockHost(
      QStringLiteral("RegisterViewDock"), [this]() { return buildLazyRegisterView(); }, registersDock);
  m_lazyDockHosts.insert(QStringLiteral("RegisterViewDock"), regLazyHost);
  registersDock->setWidget(regLazyHost);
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
  auto* watchBarRoot = new QVBoxLayout(watchToolbar);
  watchBarRoot->setContentsMargins(4, 3, 4, 3);
  watchBarRoot->setSpacing(3);
  auto* watchInputRow = new QHBoxLayout();
  watchInputRow->setObjectName(QStringLiteral("watchInputRowLayout"));
  watchInputRow->setContentsMargins(0, 0, 0, 0);
  watchInputRow->setSpacing(4);
  auto* watchInput = new QLineEdit(watchToolbar);
  watchInput->setObjectName("watchExpressionInput");
  watchInput->setPlaceholderText("New watch expression...");
  watchInput->setToolTip(tr("Enter a C/C++ expression to evaluate across all MPI ranks (press Enter to add)"));
  watchInput->setMinimumWidth(80);
  auto* addWatchBtn = new QPushButton("+ Watch", watchToolbar);
  addWatchBtn->setObjectName("addWatchBtn");
  addWatchBtn->setToolTip(tr("Add watch expression column to the MPI Watch table"));
  addWatchBtn->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  auto submitWatch = [this, watchInput]() {
    if (const QString expr = watchInput->text().trimmed(); !expr.isEmpty() && m_differentialGrid) {
      m_differentialGrid->addVariableColumn(expr);
      emit m_differentialGrid->watchVariableAdded(expr);
      watchInput->clear();
    }
  };
  connect(addWatchBtn, &QPushButton::clicked, this, submitWatch);
  connect(watchInput, &QLineEdit::returnPressed, this, submitWatch);
  watchInputRow->addWidget(watchInput, 1);
  watchInputRow->addWidget(addWatchBtn);
  watchBarRoot->addLayout(watchInputRow);

  auto* watchControlsRow = new QHBoxLayout();
  watchControlsRow->setObjectName(QStringLiteral("watchControlsRowLayout"));
  watchControlsRow->setContentsMargins(0, 0, 0, 0);
  watchControlsRow->setSpacing(4);
  const int commCtrlMinH = (std::max)(22, QFontMetrics(gridlock::core::ThemeManager::uiFont()).height() + 6);
  m_watchCommCombo = new QComboBox(watchToolbar);
  m_watchCommCombo->setObjectName(QStringLiteral("watchCommFilterCombo"));
  m_watchCommCombo->setToolTip(tr("Filter Differential Watch rows by MPI communicator"));
  m_watchCommCombo->setMinimumHeight(commCtrlMinH);
  m_watchCommCombo->setMinimumContentsLength(6);
  m_watchCommCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  m_watchCommCombo->addItem(tr("All (MPI_COMM_WORLD)"), QStringLiteral("MPI_COMM_WORLD"));
  connect(m_watchCommCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
    if (!m_watchCommCombo || idx < 0) return;
    applyWatchCommunicatorFilter(m_watchCommCombo->itemData(idx).toString());
  });
  watchControlsRow->addWidget(m_watchCommCombo, 1);
  watchBarRoot->addLayout(watchControlsRow);
  watchLayout->addWidget(watchToolbar);
  watchLayout->addWidget(m_differentialGrid, 1);
  auto* watchDock = new QDockWidget("Watch", this);
  watchDock->setObjectName("WatchExpressionsDock");
  watchDock->setWidget(watchContainer);
  setupDockTitleBar(watchDock, QStringLiteral("WATCH"));
  m_dockHomeSlots.insert(watchDock, {nullptr, -1, Qt::RightDockWidgetArea});

  auto* symbolsDock = new QDockWidget("Symbols", this);
  symbolsDock->setObjectName("SymbolsDock");
  auto* symLazyHost = new LazyDockHost(
      QStringLiteral("SymbolsDock"), [this]() { return buildLazySymbolsDockWidget(); }, symbolsDock);
  m_lazyDockHosts.insert(QStringLiteral("SymbolsDock"), symLazyHost);
  symbolsDock->setWidget(symLazyHost);
  setupDockTitleBar(symbolsDock, QStringLiteral("SYMBOLS / STRINGS"));
  m_dockHomeSlots.insert(symbolsDock, {nullptr, -1, Qt::RightDockWidgetArea});

  m_commRegistry = new gridlock::core::mpi::MpiCommunicatorRegistry(this);
  connect(m_commRegistry, &gridlock::core::mpi::MpiCommunicatorRegistry::communicatorsChanged, this,
          &MainWindow::syncCommunicatorViews, Qt::UniqueConnection);

  auto* serverRackDock = new QDockWidget("Server Rack", this);
  serverRackDock->setObjectName("ServerRackDock");
  auto* rackLazyHost = new LazyDockHost(
      QStringLiteral("ServerRackDock"), [this]() { return buildLazyServerRackContainer(); }, serverRackDock);
  m_lazyDockHosts.insert(QStringLiteral("ServerRackDock"), rackLazyHost);
  serverRackDock->setWidget(rackLazyHost);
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

  // Disassembly & CFG Graph View: lazily materialized on first non-SourceOnly view mode or accessor call.
  auto* disasmPlaceholder = new QWidget(masterHorizontalSplitter);
  disasmPlaceholder->setObjectName(QStringLiteral("LazyDisassemblyPlaceholder"));
  disasmPlaceholder->setMinimumWidth(0);
  disasmPlaceholder->setMaximumWidth(QWIDGETSIZE_MAX);
  disasmPlaceholder->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  disasmPlaceholder->hide();
  m_disassemblyPlaceholder = disasmPlaceholder;

  masterHorizontalSplitter->addWidget(m_editorTabManager);
  masterHorizontalSplitter->addWidget(disasmPlaceholder);
  connect(masterHorizontalSplitter, &QSplitter::splitterMoved, this, [this](int, int) {
    recordCurrentSplitRatio();
  });

  masterHorizontalSplitter->setStretchFactor(0, 45);
  masterHorizontalSplitter->setStretchFactor(1, 55);
  masterHorizontalSplitter->setSizes({430, 0});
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

  auto jumpToCodeDiagnostic = [this](const QString& path, int line, int col, int endCol, bool openFixes) {
    loadSourceFile(path);
    if (auto* sv = sourceCodeView()) {
      sv->setCursorPosition((std::max)(1, line), (std::max)(0, col));
      if (endCol > col && line >= 1 && static_cast<size_t>(line) <= sv->bufferEngine().line_count()) {
        const size_t ln0 = static_cast<size_t>(line - 1);
        const QString lineQ = sv->lineText(line);
        const int s16 = std::clamp(col, 0, static_cast<int>(lineQ.size()));
        const int e16 = std::clamp(endCol, s16, static_cast<int>(lineQ.size()));
        const size_t lineStart = sv->bufferEngine().line_range(ln0).start_byte;
        const size_t sByte = lineStart + static_cast<size_t>(lineQ.left(s16).toUtf8().size());
        const size_t eByte = lineStart + static_cast<size_t>(lineQ.left(e16).toUtf8().size());
        if (eByte > sByte) {
          sv->bufferEngine().set_selection(gridlock::core::editor::SelectionRange{sByte, eByte});
        }
      }
      sv->centerCursor();
      sv->setFocus();
      if (openFixes) {
        const QPoint anchor = sv->mapToGlobal(sv->lineCursorRect((std::max)(1, line)).bottomLeft() + QPoint(0, 4));
        (void)sv->triggerCodeActionsAtLine((std::max)(1, line), anchor);
      }
    }
  };

  m_codeDiagnosticsPanel = new CodeDiagnosticsPanel(m_bottomTabs);
  connect(m_codeDiagnosticsPanel, &CodeDiagnosticsPanel::diagnosticActivated, this,
          [jumpToCodeDiagnostic](const QString& path, int line, int col, int endCol) {
            jumpToCodeDiagnostic(path, line, col, endCol, false);
          });
  connect(m_codeDiagnosticsPanel, &CodeDiagnosticsPanel::fixDiagnosticRequested, this,
          [jumpToCodeDiagnostic](const QString& path, int line, int col, int endCol) {
            jumpToCodeDiagnostic(path, line, col, endCol, true);
          });
  connect(m_codeDiagnosticsPanel, &CodeDiagnosticsPanel::countsChanged, this,
          [this](int, int, int) { updateCodeDiagnosticsUi(); });
  connect(m_codeDiagnosticsPanel, &CodeDiagnosticsPanel::statusMessageRequested, this,
          [this](const QString& msg) {
            if (statusBar()) statusBar()->showMessage(msg, 4500);
          });
  if (m_editorTabManager) {
    connect(m_editorTabManager, &EditorTabManager::fileClosed, m_codeDiagnosticsPanel,
            &CodeDiagnosticsPanel::clearDiagnosticsForFile);
  }

  auto addLazyBottomTab = [&](const QString& targetObjName, const QString& label, const QString& group,
                              std::function<QWidget*()> factory) {
    auto* ph = new LazyTabPlaceholder(targetObjName, group, std::move(factory), m_bottomTabs);
    m_lazyBottomTabs.insert(targetObjName, ph);
    m_bottomTabs->addTab(ph, label);
  };

  m_bottomTabs->addTab(m_buildDiagnosticsDock, tr("Build"));
  m_bottomTabs->addTab(m_codeDiagnosticsPanel, tr("Code Diagnostics"));
  addLazyBottomTab(QStringLiteral("FindInFilesDock"), tr("Find in Files"), QStringLiteral("Build"),
                   [this]() { return buildLazyFindInFilesDock(); });
  m_bottomTabs->addTab(createProgramOutputTab(), QStringLiteral("Program Output"));
  addLazyBottomTab(QStringLiteral("GdbConsoleWidget"), QStringLiteral("GDB Console"), QStringLiteral("Debug"),
                   [this]() { return buildLazyGdbConsoleWidget(); });
  addLazyBottomTab(QStringLiteral("MemViewDock"), QStringLiteral("Memory View"), QStringLiteral("Debug"),
                   [this]() { return buildLazyMemView(); });
  addLazyBottomTab(QStringLiteral("ExpressionEvaluatorDock"), QStringLiteral("Evaluator"), QStringLiteral("Debug"),
                   [this]() { return buildLazyExpressionEvaluatorWidget(); });
  addLazyBottomTab(QStringLiteral("MpiDiagnosticsWidget"), QStringLiteral("MPI Diagnostics"), QStringLiteral("MPI"),
                   [this]() { return buildLazyMpiDiagnosticsWidget(); });
  addLazyBottomTab(QStringLiteral("CaliperReportWidget"), tr("Caliper Report"), QStringLiteral("MPI"),
                   [this]() { return buildLazyCaliperReportWidget(); });
  addLazyBottomTab(QStringLiteral("OpenMpInspectorWidget"), tr("OpenMP Inspector"), QStringLiteral("Threading"),
                   [this]() { return buildLazyOpenMpInspectorWidget(); });
  addLazyBottomTab(QStringLiteral("HpcConsoleDock"), QStringLiteral("Package Manager"), QStringLiteral("Docs"),
                   [this]() { return buildLazyHpcConsoleWidget(); });
  addLazyBottomTab(QStringLiteral("TerminalDock"), QStringLiteral("Terminal"), QStringLiteral("Terminal"),
                   [this]() { return buildLazyTerminalDock(); });
  addLazyBottomTab(QStringLiteral("ReferenceManualWidget"), QStringLiteral("Reference Manual"), QStringLiteral("Docs"),
                   [this]() { return buildLazyReferenceManualWidget(); });
  m_bottomTabs->setCurrentWidget(m_buildDiagnosticsDock);
  connect(m_bottomTabs, &QTabWidget::currentChanged, this, [this](int idx) {
    QWidget* activeTab = materializeBottomTabAt(idx);
    if (activeTab == m_terminalDock && m_terminalDock) m_terminalDock->ensureShellStarted();
    else if (activeTab == m_spackManager && m_spackManager) static_cast<HpcConsoleWidget*>(m_spackManager)->ensurePackagesLoaded();
    else if (activeTab == m_referenceManualWidget && m_referenceManualWidget) m_referenceManualWidget->ensureDocsetsInitialized();
    syncViewMenuCheckStates();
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

MemView* MainWindow::ensureMemView() {
  if (m_memView) return m_memView;
  if (auto ph = m_lazyBottomTabs.value(QStringLiteral("MemViewDock"))) {
    (void)ph->ensureMaterialized();
  }
  return m_memView;
}

QWidget* MainWindow::buildLazyMemView() {
  if (m_memView) return m_memView;
  m_memView = new MemView(m_bottomTabs);
  m_memView->setObjectName(QStringLiteral("MemViewDock"));
  m_memView->setStructLayoutResolver([this](const QString& typeName) {
    const QString bin = !m_loadedBinaryPath.isEmpty() ? m_loadedBinaryPath : activeTargetBinaryPath();
    return gridlock::core::hpc::DwarfStructLayoutAnalyzer::analyzeStructFromBinary(bin, typeName);
  });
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
  connect(m_memView, &MemView::sendToCalculatorRequested, this,
          &MainWindow::openProgrammerCalculatorWithText, Qt::UniqueConnection);
  connect(m_memView, &MemView::rankSelected, this, &MainWindow::setFocusedRank, Qt::UniqueConnection);
  bindLiveMemViewHandlers();
  m_memView->setFocusedRank(m_focusedRank, configuredRankCount());
  m_memView->reloadStyle();
  return m_memView;
}

ExpressionEvaluatorWidget* MainWindow::ensureExpressionEvaluatorWidget() {
  if (m_expressionEvaluatorWidget) return m_expressionEvaluatorWidget;
  if (auto ph = m_lazyBottomTabs.value(QStringLiteral("ExpressionEvaluatorDock"))) {
    (void)ph->ensureMaterialized();
  }
  return m_expressionEvaluatorWidget;
}

QWidget* MainWindow::buildLazyExpressionEvaluatorWidget() {
  if (m_expressionEvaluatorWidget) return m_expressionEvaluatorWidget;
  m_expressionEvaluatorWidget = new ExpressionEvaluatorWidget(m_bottomTabs);
  m_expressionEvaluatorWidget->setObjectName(QStringLiteral("ExpressionEvaluatorDock"));
  auto* emptyEvalTitle = new QWidget(m_expressionEvaluatorWidget);
  emptyEvalTitle->setFixedSize(0, 0);
  m_expressionEvaluatorWidget->setTitleBarWidget(emptyEvalTitle);
  connect(m_expressionEvaluatorWidget, &ExpressionEvaluatorWidget::evaluateRequested,
          this, &MainWindow::evaluateExpressionFromWidget);
  connect(m_expressionEvaluatorWidget, &ExpressionEvaluatorWidget::watchExpressionRequested, this,
          [this](const QString& expr) {
            const QString trimmed = expr.trimmed();
            if (trimmed.isEmpty() || !m_differentialGrid) return;
            m_differentialGrid->addVariableColumn(trimmed);
            if (m_coordinator) m_coordinator->registerWatchVariable(trimmed);
          });
  if (m_coordinator) {
    connect(m_coordinator, &IBackendCoordinator::expressionEvaluated,
            m_expressionEvaluatorWidget, &ExpressionEvaluatorWidget::appendResult, Qt::UniqueConnection);
  }
  const int ranks = (m_coordinator && m_coordinator->processCount() > 0)
                        ? m_coordinator->processCount()
                        : configuredRankCount();
  m_expressionEvaluatorWidget->setAvailableRankCount(ranks);
  if (QWidget* w = m_expressionEvaluatorWidget->findChild<QWidget*>(QStringLiteral("evaluatorRankCombo"))) {
    w->setVisible(ranks > 1 || m_remoteAttachSession);
  }
  m_expressionEvaluatorWidget->reloadStyle();
  return m_expressionEvaluatorWidget;
}

MpiDiagnosticsWidget* MainWindow::ensureMpiDiagnosticsWidget() {
  if (m_mpiDiagnosticsWidget) return m_mpiDiagnosticsWidget;
  if (auto ph = m_lazyBottomTabs.value(QStringLiteral("MpiDiagnosticsWidget"))) {
    (void)ph->ensureMaterialized();
  }
  return m_mpiDiagnosticsWidget;
}

QWidget* MainWindow::buildLazyMpiDiagnosticsWidget() {
  if (m_mpiDiagnosticsWidget) return m_mpiDiagnosticsWidget;
  m_mpiDiagnosticsWidget = new MpiDiagnosticsWidget(m_bottomTabs);
  m_mpiDiagnosticsWidget->setObjectName(QStringLiteral("MpiDiagnosticsWidget"));
  m_mpiDiagnosticsWidget->setOpenMpTabVisible(false);
  connect(m_mpiDiagnosticsWidget, &MpiDiagnosticsWidget::jumpToFrameRequested, this, &MainWindow::onRankSelected);
  if (auto* ca = m_mpiDiagnosticsWidget->collectiveAlignmentWidget()) {
    connect(ca, &CollectiveAlignmentWidget::jumpToCallerRequested,
            this, [this](int repRank, const QString& file, int line) {
              setFocusedRank(repRank);
              if (!file.isEmpty() && line > 0) (void)openFileAtLine(file, line);
            });
  }
  if (auto* mq = m_mpiDiagnosticsWidget->messageQueueWidget()) {
    const QPointer<MainWindow> self(this);
    connect(mq, &MpiMessageQueueWidget::openMemoryAtAddressRequested, this,
            [this](int rankId, uint64_t addr) {
              if (addr == 0ULL) return;
              const int targetRank = (std::max)(0, rankId);
              setFocusedRank(targetRank);
              if (MemView* mv = ensureMemView()) {
                mv->setFocusedRank(targetRank);
                (void)mv->seekToAddress(addr);
                activateBottomTab(mv);
              }
            });
    connect(mq, &MpiMessageQueueWidget::jumpToCallsiteRequested, this,
            [self](int rank, const QString& file, int line) {
              if (!self || self->m_isShuttingDown || self->m_isClosing) return;
              self->setFocusedRank(rank);
              if (!file.isEmpty() && line > 0) (void)self->openFileAtLine(file, line);
            });
    if (m_queueAnalyzer) {
      const auto snap = m_queueAnalyzer->snapshot();
      mq->updateSnapshot(snap);
      if (auto* ca = m_mpiDiagnosticsWidget->collectiveAlignmentWidget()) {
        ca->updateSemanticValidation(snap.collectiveFindings, snap.lateRank);
      }
    }
  }
  if (m_collectiveAnalyzer) {
    if (auto* ca = m_mpiDiagnosticsWidget->collectiveAlignmentWidget()) {
      ca->updateGroups(m_collectiveAnalyzer->alignmentGroups(),
                       m_collectiveAnalyzer->hasCollectiveMismatch());
    }
  }
  if (m_deadlockAnalyzer) {
    connect(m_deadlockAnalyzer, &gridlock::core::DeadlockAnalyzer::deadlockDetected,
            m_mpiDiagnosticsWidget, &MpiDiagnosticsWidget::onDeadlockDetected, Qt::UniqueConnection);
    connect(m_deadlockAnalyzer, &gridlock::core::DeadlockAnalyzer::rankCleared,
            m_mpiDiagnosticsWidget, &MpiDiagnosticsWidget::onRankCleared, Qt::UniqueConnection);
    connect(m_deadlockAnalyzer, &gridlock::core::DeadlockAnalyzer::rankFinalizingDetected,
            m_mpiDiagnosticsWidget, &MpiDiagnosticsWidget::onRankFinalizing, Qt::UniqueConnection);
  }
  if (m_coordinator && m_coordinator->processCount() > 0) {
    const int ranks = m_coordinator->processCount();
    m_mpiDiagnosticsWidget->beginLiveSession(ranks);
    for (int r = 0; r < ranks; ++r) {
      const qint64 livePid = m_coordinator->pidForRank(r);
      const auto it = m_latestStates.find(r);
      const QString stateLabel = (it != m_latestStates.end())
                                     ? (it->second.isStopped() ? QStringLiteral("PAUSED")
                                                               : (it->second.isExited() ? QStringLiteral("EXITED")
                                                                                        : QStringLiteral("RUNNING")))
                                     : QStringLiteral("RUNNING");
      const QString fn = (it != m_latestStates.end() && !it->second.currentFunction.isEmpty())
                             ? it->second.currentFunction
                             : QStringLiteral("main");
      const QString pcStr = (it != m_latestStates.end() && !it->second.registers.value(16).isEmpty())
                                ? it->second.registers.value(16)
                                : QStringLiteral("0x00000000");
      m_mpiDiagnosticsWidget->updateLiveRankRow(r, livePid, stateLabel, fn, QStringLiteral("LIVE"), pcStr, ranks);
    }
  }
  m_mpiDiagnosticsWidget->reloadStyle();
  return m_mpiDiagnosticsWidget;
}

SpackManager* MainWindow::ensureHpcConsoleWidget() {
  if (m_spackManager) return m_spackManager;
  if (auto ph = m_lazyBottomTabs.value(QStringLiteral("HpcConsoleDock"))) {
    (void)ph->ensureMaterialized();
  }
  return m_spackManager;
}

QWidget* MainWindow::buildLazyHpcConsoleWidget() {
  if (m_spackManager) return m_spackManager;
  m_spackManager = new HpcConsoleWidget(m_hpcBackend, m_bottomTabs);
  m_spackManager->setObjectName(QStringLiteral("HpcConsoleDock"));
  m_spackManager->setAttribute(Qt::WA_StyledBackground, true);
  m_spackManager->setContentsMargins(0, 0, 0, 0);
  if (QLayout* l = m_spackManager->layout()) {
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(0);
    if (auto* vbox = qobject_cast<QVBoxLayout*>(l)) {
      for (int i = 0; i < vbox->count(); ++i) {
        if (QLayout* sub = vbox->itemAt(i)->layout()) {
          sub->setContentsMargins(6, 2, 6, 2);
          sub->setSpacing(6);
        }
      }
    }
  }
  const auto pal = gridlock::core::ThemeManager::activePalette();
  const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
  const QString codeStack = gridlock::core::ThemeManager::codeFontCssStack();
  const QString uiPtStr = QString::number(gridlock::core::ThemeManager::uiFont().pointSizeF(), 'g', 4);
  const QString codePtStr = QString::number(gridlock::core::ThemeManager::codeFont().pointSizeF(), 'g', 4);
  m_spackManager->setStyleSheet(QStringLiteral(
      "#HpcConsoleDock { background-color: %1; font-family: %5; } "
      "#HpcConsoleDock QLabel { color: %2; font-family: %5; font-size: %7pt; font-weight: 700; padding: 0px 4px; } "
      "#HpcConsoleDock QTableWidget { background-color: %3; alternate-background-color: %1; color: %2; "
      "border: none; border-top: 1px solid %4; border-bottom: 1px solid %4; font-family: %5; font-size: %7pt; padding: 2px 4px; } "
      "#HpcConsoleDock QTextBrowser, #HpcConsoleDock QPlainTextEdit { background-color: %3; alternate-background-color: %1; "
      "color: %2; border: none; border-top: 1px solid %4; border-bottom: 1px solid %4; font-family: %6; font-size: %8pt; padding: 2px 4px; }")
                                    .arg(pal.headerHex, pal.textHex, pal.canvasHex, pal.borderHex, uiStack, codeStack, uiPtStr, codePtStr));
  return m_spackManager;
}

TerminalDockWidget* MainWindow::ensureTerminalDock() {
  if (m_terminalDock) return m_terminalDock;
  if (auto ph = m_lazyBottomTabs.value(QStringLiteral("TerminalDock"))) {
    (void)ph->ensureMaterialized();
  }
  return m_terminalDock;
}

QWidget* MainWindow::buildLazyTerminalDock() {
  if (m_terminalDock) return m_terminalDock;
  m_terminalDock = new TerminalSessionContainer(m_bottomTabs);
  m_terminalDock->setObjectName(QStringLiteral("TerminalDock"));
  if (!m_activeWorkspaceDir.isEmpty()) {
    m_terminalDock->setWorkingDirectory(m_activeWorkspaceDir);
  }
  m_terminalDock->reloadStyle();
  return m_terminalDock;
}

ReferenceManualWidget* MainWindow::ensureReferenceManualWidget() {
  if (m_referenceManualWidget) return m_referenceManualWidget;
  if (auto ph = m_lazyBottomTabs.value(QStringLiteral("ReferenceManualWidget"))) {
    (void)ph->ensureMaterialized();
  }
  return m_referenceManualWidget;
}

QWidget* MainWindow::buildLazyReferenceManualWidget() {
  if (m_referenceManualWidget) return m_referenceManualWidget;
  m_referenceManualWidget = new ReferenceManualWidget(m_bottomTabs);
  m_referenceManualWidget->setObjectName(QStringLiteral("ReferenceManualWidget"));
  m_referenceManualWidget->reloadStyle();
  return m_referenceManualWidget;
}

}  // namespace gridlock::ui

