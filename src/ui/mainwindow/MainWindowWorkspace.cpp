/**
 * @file MainWindowWorkspace.cpp
 * @brief Implements the four-zone docking architecture and workspace layout choreography.
 *
 * Constructs and arranges the left symbol/project explorer dock, central source and
 * disassembly/CFG splitters, right-hand CPU state inspection docks (Variables, Registers,
 * Watch Expressions, Server Rack), and bottom console/memory tabs.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"
#include "MainWindowChromeStyles.hpp"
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
#include "../docks/git/GitDockWidget.hpp"
#include "../docks/git/GitPaneLayoutController.hpp"
#include "../docks/PluginReportDockWidget.hpp"
#include "../docks/SymbolsDockWidget.hpp"
#include "../docks/TerminalDockWidget.hpp"
#include "../docks/TerminalSessionContainer.hpp"
#include "../docks/VariablesDockWidget.hpp"
#include "../views/CodeDiagnosticsPanel.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/memory/MemoryRankDiffCoordinator.hpp"
#include "../views/memory/RegisterView.hpp"
#include "../views/mpi/ServerRackView.hpp"
#include "../views/editor/EditorBreadcrumbBar.hpp"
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
  m_state->chrome.projectExplorerWidget = new ProjectExplorerWidget(this);
  m_state->chrome.projectExplorerWidget->setObjectName("ProjectExplorerDock");
  m_state->chrome.projectExplorerWidget->setBinaryTabsVisible(false);
  addDockWidget(Qt::LeftDockWidgetArea, m_state->chrome.projectExplorerWidget);
  setupDockTitleBar(m_state->chrome.projectExplorerWidget, QStringLiteral("PROJECT / FILES"));
  m_state->zen.dockHomeSlots.insert(m_state->chrome.projectExplorerWidget, {nullptr, -1, Qt::LeftDockWidgetArea});

  connect(&gridlock::core::managers::SessionManager::instance(), &gridlock::core::managers::SessionManager::sessionLoaded,
          this, [this](const QString& dir) { switchWorkspaceDirectory(dir); m_state->debug.sessionRestoredEmptyBps = m_state->debug.persistentBreakpoints.isEmpty(); });
  connect(m_state->chrome.projectExplorerWidget, &ProjectExplorerWidget::workspaceRootChanged, this, &MainWindow::switchWorkspaceDirectory);
  connect(m_state->chrome.projectExplorerWidget, &ProjectExplorerWidget::openFolderRequested, this,
          [this](const QString& dir) { (void)openWorkspaceWithWindowChoice(dir); });
  connect(m_state->chrome.projectExplorerWidget, &ProjectExplorerWidget::fileDoubleClicked, this,
          [this](const QString& filePath) {
            if (gridlock::core::CaliperQueryParser::isCaliFilePath(filePath)) {
              openCaliperReport(filePath);
            } else if (m_state->chrome.editorTabManager) {
              loadSourceFile(filePath);
            }
          });
  connect(m_state->chrome.projectExplorerWidget, &ProjectExplorerWidget::openCaliperReportRequested, this,
          &MainWindow::openCaliperReport);
  connect(m_state->chrome.projectExplorerWidget, &ProjectExplorerWidget::runCaliQueryInTerminalRequested, this,
          &MainWindow::runCaliQueryInTerminal);
  connect(m_state->chrome.projectExplorerWidget, &ProjectExplorerWidget::makeAutotoolsProjectRequested, this,
          &MainWindow::openMakeAutotoolsDialog);
  connect(m_state->chrome.projectExplorerWidget, &ProjectExplorerWidget::rustOdinZigProjectRequested, this,
          &MainWindow::openRustOdinZigDialog);
  connect(m_state->chrome.projectExplorerWidget, &ProjectExplorerWidget::openFileRequested, this,
          [this](const QString& filePath) { if (m_state->chrome.editorTabManager) loadSourceFile(filePath); });
  connect(m_state->chrome.projectExplorerWidget, &ProjectExplorerWidget::splitFileRequested, this,
          [this](const QString& filePath, Qt::Orientation orientation) {
            if (!m_state->chrome.editorTabManager) return;
            if (auto* view = m_state->chrome.editorTabManager->openFileInSplit(filePath, orientation)) {
              m_state->debug.currentFile = !view->currentFile().isEmpty() ? view->currentFile() : filePath;
              syncTabBreakpointMetadata(view);
              view->setActiveFocusRank(m_state->debug.focusedRank);
              const QString absolutePath = QFileInfo(m_state->debug.currentFile).absoluteFilePath();
              const auto cachedDiags =
                  gridlock::core::ClangdLspClient::instance().cachedDiagnosticsForFile(absolutePath);
              if (!cachedDiags.isEmpty() && view->diagnostics().isEmpty()) {
                view->setDiagnostics(cachedDiags);
              }
              syncDisassemblyDecompilerVisibility(false);
            }
          });
  connect(m_state->chrome.projectExplorerWidget, &ProjectExplorerWidget::symbolAddressSelected, this,
          [this](uint64_t address, const QString&) { seekToAddressOrExpression(QStringLiteral("0x%1").arg(address, 8, 16, QChar('0'))); });
  m_state->chrome.projectExplorerWidget->setProperty("crudWired", true);
  m_state->chrome.projectExplorerWidget->setBuildFileModifiedChecker([this](const QString& buildFilePath) -> bool {
    if (!m_state->chrome.editorTabManager) return false;
    for (SourceCodeView* view : m_state->chrome.editorTabManager->viewsForFile(buildFilePath)) {
      if (view && view->isModified()) return true;
    }
    return false;
  });
  connect(m_state->chrome.projectExplorerWidget, &ProjectExplorerWidget::buildFileSourceRegistered, this,
          [this](const QString& buildFilePath, const QString&) {
            if (!m_state->chrome.editorTabManager) return;
            const auto views = m_state->chrome.editorTabManager->viewsForFile(buildFilePath);
            if (views.isEmpty()) return;
            for (SourceCodeView* view : views) {
              if (view && view->isModified()) return;
            }
            QFile f(buildFilePath);
            if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return;
            const QString updated = QString::fromUtf8(f.readAll());
            QSet<const void*> reloadedEngines;
            for (SourceCodeView* view : views) {
              if (!view) continue;
              const void* engineKey = view->sharedBufferEngine().get();
              if (engineKey && !reloadedEngines.contains(engineKey)) {
                reloadedEngines.insert(engineKey);
                view->setSourceCode(updated);
              }
              view->setModified(false);
            }
          });
  connect(m_state->chrome.projectExplorerWidget, &ProjectExplorerWidget::buildFileRegistrationFeedback, this,
          [this](bool success, const QString& message) {
            if (statusBar() && !message.isEmpty()) {
              statusBar()->showMessage(message, success ? 4000 : 6000);
            }
          });
  connect(m_state->chrome.projectExplorerWidget, &ProjectExplorerWidget::fileCreated, this,
          [this](const QString& path) { loadSourceFile(path); });
  connect(m_state->chrome.projectExplorerWidget, &ProjectExplorerWidget::fileRenamed, this,
          [this](const QString& oldPath, const QString& newPath) {
            if (!m_state->chrome.editorTabManager) return;
            const auto views = m_state->chrome.editorTabManager->viewsForFile(oldPath);
            bool hadPrimary = false;
            bool hadSecondary = false;
            for (SourceCodeView* v : views) {
              if (m_state->chrome.editorTabManager->primaryTabWidget() &&
                  m_state->chrome.editorTabManager->primaryTabWidget()->indexOf(v) >= 0) {
                hadPrimary = true;
              }
              if (m_state->chrome.editorTabManager->secondaryTabWidget() &&
                  m_state->chrome.editorTabManager->secondaryTabWidget()->indexOf(v) >= 0) {
                hadSecondary = true;
              }
            }
            if (m_state->chrome.editorTabManager->closeTabsForFile(oldPath)) {
              if (hadPrimary || !hadSecondary) loadSourceFile(newPath);
              if (hadSecondary) {
                m_state->chrome.editorTabManager->openFileInSplit(
                    newPath, m_state->chrome.editorTabManager->splitOrientation());
              }
            }
          });
  connect(m_state->chrome.projectExplorerWidget, &ProjectExplorerWidget::fileDeleted, this,
          [this](const QString& path) {
            if (m_state->chrome.editorTabManager) {
              (void)m_state->chrome.editorTabManager->closeTabsForFile(path);
            }
          });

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
  m_state->chrome.editorTabManager = new EditorTabManager(masterHorizontalSplitter);
  m_state->chrome.editorTabManager->setBreakpointRestoreHook([this](bool restoring) { setRestoringBreakpoints(restoring); });
  m_state->chrome.editorTabManager->setMinimumWidth(120);
  m_state->chrome.editorTabManager->setMaximumWidth(QWIDGETSIZE_MAX);
  m_state->chrome.editorTabManager->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  m_state->chrome.editorTabManager->setDocumentMode(true);
  m_state->chrome.editorTabManager->setContentsMargins(0, 0, 0, 0);
  if (m_state->chrome.editorTabManager->tabBar()) {
    m_state->chrome.editorTabManager->tabBar()->setUsesScrollButtons(true);
    m_state->chrome.editorTabManager->tabBar()->setElideMode(Qt::ElideNone);
  }
  if (auto* crumb = m_state->chrome.editorTabManager->breadcrumbBar()) {
    connect(crumb, &EditorBreadcrumbBar::quickOpenRequested, this,
            [this]() { openCommandPalette(QString()); });
    connect(crumb, &EditorBreadcrumbBar::goToSymbolRequested, this,
            [this]() { openCommandPalette(QStringLiteral("@")); });
  }
  connect(m_state->chrome.editorTabManager, &EditorTabManager::toggleBreakpointRequested, this, [this](const QString& loc) {
    if (m_state->debug.coordinator) m_state->debug.coordinator->insertBreakpoint(loc);
  });
  connect(m_state->chrome.editorTabManager, &EditorTabManager::breakpointToggled, this,
          [this](const QString& file, int line, bool isSet, const QString& condition) {
            const QFileInfo fi(file);
            const QString absoluteFilePath = fi.absoluteFilePath();
            const QString canonPath = fi.canonicalFilePath().isEmpty() ? absoluteFilePath : fi.canonicalFilePath();
            if (!isSet) {
              m_state->debug.persistentBreakpoints[absoluteFilePath].remove(line);
              m_state->debug.breakpointRankMeta[absoluteFilePath].remove(line);
              if (canonPath != absoluteFilePath) m_state->debug.breakpointRankMeta[canonPath].remove(line);
            } else {
              m_state->debug.persistentBreakpoints[absoluteFilePath].insert(line);
              const bool existed = m_state->debug.breakpointRankMeta.value(absoluteFilePath).contains(line);
              auto& meta = m_state->debug.breakpointRankMeta[absoluteFilePath][line];
              if (!condition.trimmed().isEmpty() || !existed) {
                meta.condition = condition.trimmed();
              }
              if (canonPath != absoluteFilePath) m_state->debug.breakpointRankMeta[canonPath][line] = meta;
            }
            gridlock::core::ConfigManager::instance().saveBreakpoints(m_state->debug.persistentBreakpoints);
            persistBreakpointMetadataToConfig();
            refreshBreakpointsDock();
            const QString locKey = QStringLiteral("%1:%2").arg(absoluteFilePath).arg(line);
            uint64_t bpAddr = isSet ? 0ULL : m_state->debug.resolvedBpAddrByLoc.take(locKey);
            if (bpAddr == 0ULL && m_state->debug.elfInspector && m_state->debug.elfInspector->isValid()) {
              bpAddr = m_state->debug.elfInspector->sourceLocationToAddress(absoluteFilePath, line);
            }
            if (bpAddr != 0ULL) {
              if (m_state->chrome.disassemblyView) {
                m_state->chrome.disassemblyView->setBreakpointAddress(bpAddr, isSet);
              }
              if (isSet) m_state->debug.resolvedBpAddrByLoc.insert(locKey, bpAddr);
              else m_state->debug.addressBreakpoints.remove(bpAddr);
            }
            if (m_state->debug.coordinator) {
              m_state->debug.coordinator->broadcastBreakpoint(absoluteFilePath, line, isSet, condition);
            }
          });
  connect(m_state->chrome.editorTabManager, &EditorTabManager::openExecutionControlRequested, this,
          [this](const QString& f, int ln) { openExecutionControlCenter(f, ln); });
  m_state->chrome.editorTabManager->setDebugHoverActiveQuery([this]() {
    if (!m_state->debug.debugSessionActive || !m_state->debug.coordinator ||
        !m_state->debug.coordinator->supportsHoverEvaluation()) {
      return false;
    }
    const auto it = m_state->debug.latestStates.find(m_state->debug.focusedRank);
    return it != m_state->debug.latestStates.end() && it->second.isStopped();
  });
  connect(m_state->chrome.editorTabManager, &EditorTabManager::hoverVariableRequested, this,
          [this](const QString& varName, const QPoint& globalPos) {
            if (m_state->debug.coordinator && m_state->debug.coordinator->supportsHoverEvaluation()) {
              m_state->debug.coordinator->requestHoverEvaluation(m_state->debug.focusedRank, varName, globalPos);
            }
          });
  connect(m_state->chrome.editorTabManager, &EditorTabManager::hideHoverTooltip, this, &MainWindow::hideHoverTooltipPopup);

  // Right Inspection Zone: Variables, Registers, Watch Expressions, and Server Rack
  m_state->chrome.variablesDockWidget = new VariablesDockWidget(this);
  m_state->chrome.variablesDockWidget->setObjectName("VariablesWidget");
  connect(m_state->chrome.variablesDockWidget, &VariablesDockWidget::plotArrayRequested, this,
          [this](const QString& expr, const QString& typ) { openArrayPlotter(expr, typ); });
  connect(m_state->chrome.variablesDockWidget, &VariablesDockWidget::visualizeInPointerGraphRequested, this,
          [this](const QString& expr, const QString&, const QString& val, const QString& typ) { openPointerGraphVisualizer(expr, val, typ); });
  connect(m_state->chrome.variablesDockWidget, &VariablesDockWidget::inspectStructLayoutRequested, this,
          [this](const QString& typeName) { openStructLayoutInspector(typeName); });
  const QPointer<MainWindow> selfOmpDiff(this);
  connect(m_state->chrome.variablesDockWidget, &VariablesDockWidget::trackAcrossOmpTeamThreadsRequested, this,
          [selfOmpDiff](const QString& expr) {
            if (!selfOmpDiff || !selfOmpDiff->m_state->chrome.differentialGrid || expr.trimmed().isEmpty()) return;
            const int rank = selfOmpDiff->m_state->chrome.variablesDockWidget ? selfOmpDiff->m_state->chrome.variablesDockWidget->currentRankId() : 0;
            int threads = 0;
            if (selfOmpDiff->m_state->chrome.openMpInspectorWidget) {
              const auto& snap = selfOmpDiff->m_state->chrome.openMpInspectorWidget->currentSnapshot();
              if (!snap.regions.isEmpty() && !snap.regions.first().teams.isEmpty()) {
                threads = static_cast<int>(snap.regions.first().teams.first().threads.size());
              }
            }
            if (threads <= 0) {
              const auto cached = selfOmpDiff->m_state->debug.cachedThreads.value(rank);
              threads = static_cast<int>(cached.size());
            }
            threads = (std::max)(1, threads);
            selfOmpDiff->m_state->chrome.differentialGrid->setOpenMpTeamThreadMode(rank, 1, threads);
            selfOmpDiff->m_state->chrome.differentialGrid->addVariableColumn(expr);
            if (auto* watchDock = selfOmpDiff->findChild<QDockWidget*>(QStringLiteral("WatchExpressionsDock"))) {
              watchDock->setVisible(true);
              watchDock->raise();
            }
          });
  auto* variablesDock = new QDockWidget("Variables", this);
  variablesDock->setObjectName("VariablesDock");
  variablesDock->setWidget(m_state->chrome.variablesDockWidget);
  setupDockTitleBar(variablesDock, QStringLiteral("VARIABLES"));
  m_state->zen.dockHomeSlots.insert(variablesDock, {nullptr, -1, Qt::RightDockWidgetArea});

  auto* registersDock = new QDockWidget("Registers", this);
  registersDock->setObjectName("RegisterViewDock");
  auto* regLazyHost = new LazyDockHost(
      QStringLiteral("RegisterViewDock"), [this]() { return m_state->lazyRegistry->buildLazyRegisterView(); }, registersDock);
  m_state->zen.lazyDockHosts.insert(QStringLiteral("RegisterViewDock"), regLazyHost);
  registersDock->setWidget(regLazyHost);
  setupDockTitleBar(registersDock, QStringLiteral("REGISTERS"));
  m_state->zen.dockHomeSlots.insert(registersDock, {nullptr, -1, Qt::RightDockWidgetArea});

  // Differential Grid: Cross-rank tabular matrix comparing watched variable values.
  m_state->chrome.differentialGrid = new DifferentialGrid(this);
  m_state->chrome.differentialGrid->setObjectName("DifferentialGrid");
  m_state->chrome.differentialGrid->verticalHeader()->setDefaultSectionSize(20);
  m_state->chrome.differentialGrid->horizontalHeader()->setDefaultSectionSize(96);
  connect(m_state->chrome.differentialGrid, &DifferentialGrid::watchVariableAdded, this, [this](const QString& name) {
    if (m_state->debug.coordinator) m_state->debug.coordinator->registerWatchVariable(name);
  });
  connect(m_state->chrome.differentialGrid, &DifferentialGrid::watchVariableRemoved, this, [this](const QString& name) {
    if (m_state->debug.coordinator) m_state->debug.coordinator->unregisterWatchVariable(name);
  });
  connect(m_state->chrome.differentialGrid, &DifferentialGrid::plotArrayRequested, this, [this](const QString& expr) { openArrayPlotter(expr); });
  connect(m_state->chrome.differentialGrid, &DifferentialGrid::graphPointerRequested, this,
          [this](const QString& expr, const QString& val) { openPointerGraphVisualizer(expr, val); });
  connect(m_state->chrome.differentialGrid, &DifferentialGrid::rankFocusRequested, this, &MainWindow::setFocusedRank);

  m_state->chrome.differentialGrid->setColumnHidden(0, true);
  m_state->chrome.differentialGrid->setRowHidden(0, true);
  m_state->chrome.differentialGrid->horizontalHeader()->setVisible(false);
  m_state->chrome.differentialGrid->verticalHeader()->setVisible(false);
  m_state->chrome.differentialGrid->horizontalHeader()->setMinimumSectionSize(64);
  m_state->chrome.differentialGrid->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
  m_state->chrome.differentialGrid->horizontalHeader()->setStretchLastSection(true);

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
  watchInput->setAccessibleName(tr("Watch expression"));
  watchInput->setPlaceholderText("New watch expression...");
  watchInput->setToolTip(tr("Enter a C/C++ expression to evaluate across all MPI ranks (press Enter to add)"));
  watchInput->setMinimumWidth(80);
  auto* addWatchBtn = new QPushButton("+ Watch", watchToolbar);
  addWatchBtn->setObjectName("addWatchBtn");
  addWatchBtn->setToolTip(tr("Add watch expression column to the MPI Watch table"));
  addWatchBtn->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  auto submitWatch = [this, watchInput]() {
    if (const QString expr = watchInput->text().trimmed(); !expr.isEmpty() && m_state->chrome.differentialGrid) {
      m_state->chrome.differentialGrid->addVariableColumn(expr);
      emit m_state->chrome.differentialGrid->watchVariableAdded(expr);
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
  m_state->chrome.watchCommCombo = new QComboBox(watchToolbar);
  m_state->chrome.watchCommCombo->setObjectName(QStringLiteral("watchCommFilterCombo"));
  m_state->chrome.watchCommCombo->setToolTip(tr("Filter Differential Watch rows by MPI communicator"));
  m_state->chrome.watchCommCombo->setMinimumHeight(commCtrlMinH);
  m_state->chrome.watchCommCombo->setMinimumContentsLength(6);
  m_state->chrome.watchCommCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  m_state->chrome.watchCommCombo->addItem(tr("All (MPI_COMM_WORLD)"), QStringLiteral("MPI_COMM_WORLD"));
  connect(m_state->chrome.watchCommCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
    if (!m_state->chrome.watchCommCombo || idx < 0) return;
    applyWatchCommunicatorFilter(m_state->chrome.watchCommCombo->itemData(idx).toString());
  });
  watchControlsRow->addWidget(m_state->chrome.watchCommCombo, 1);
  watchBarRoot->addLayout(watchControlsRow);
  watchLayout->addWidget(watchToolbar);
  watchLayout->addWidget(m_state->chrome.differentialGrid, 1);
  auto* watchDock = new QDockWidget("Watch", this);
  watchDock->setObjectName("WatchExpressionsDock");
  watchDock->setWidget(watchContainer);
  setupDockTitleBar(watchDock, QStringLiteral("WATCH"));
  m_state->zen.dockHomeSlots.insert(watchDock, {nullptr, -1, Qt::RightDockWidgetArea});

  auto* symbolsDock = new QDockWidget("Symbols", this);
  symbolsDock->setObjectName("SymbolsDock");
  auto* symLazyHost = new LazyDockHost(
      QStringLiteral("SymbolsDock"), [this]() { return m_state->lazyRegistry->buildLazySymbolsDockWidget(); }, symbolsDock);
  m_state->zen.lazyDockHosts.insert(QStringLiteral("SymbolsDock"), symLazyHost);
  symbolsDock->setWidget(symLazyHost);
  setupDockTitleBar(symbolsDock, QStringLiteral("SYMBOLS / STRINGS"));
  m_state->zen.dockHomeSlots.insert(symbolsDock, {nullptr, -1, Qt::RightDockWidgetArea});

  m_state->debug.commRegistry = new gridlock::core::mpi::MpiCommunicatorRegistry(this);
  connect(m_state->debug.commRegistry, &gridlock::core::mpi::MpiCommunicatorRegistry::communicatorsChanged, this,
          &MainWindow::syncCommunicatorViews, Qt::UniqueConnection);

  auto* serverRackDock = new QDockWidget("Server Rack", this);
  serverRackDock->setObjectName("ServerRackDock");
  auto* rackLazyHost = new LazyDockHost(
      QStringLiteral("ServerRackDock"), [this]() { return m_state->lazyRegistry->buildLazyServerRackContainer(); }, serverRackDock);
  m_state->zen.lazyDockHosts.insert(QStringLiteral("ServerRackDock"), rackLazyHost);
  serverRackDock->setWidget(rackLazyHost);
  setupDockTitleBar(serverRackDock, QStringLiteral("SERVER RACK"));
  m_state->zen.dockHomeSlots.insert(serverRackDock, {nullptr, -1, Qt::RightDockWidgetArea});

  // Consolidate right sidebar into two balanced vertical zones before setCentralWidget():
  // Upper (Variables | Registers | Watch | hidden PluginReportDock) over Lower (Call Stack | Server Rack).
  if (!m_state->chrome.pluginReportDock) {
    m_state->chrome.pluginReportDock = new PluginReportDockWidget(this);
    m_state->chrome.pluginReportDock->installEventFilter(this);
    setupDockTitleBar(m_state->chrome.pluginReportDock, QStringLiteral("PLUGIN REPORTS"));
    m_state->zen.dockHomeSlots.insert(m_state->chrome.pluginReportDock, {nullptr, -1, Qt::RightDockWidgetArea});
    m_state->chrome.pluginReportDock->hide();
  }
  setupCallStackDock();
  for (auto* tb : findChildren<QTabBar*>()) {
    tb->setUsesScrollButtons(true);
    tb->setElideMode(Qt::ElideNone);
    tb->setExpanding(false);
  }

  connect(m_state->chrome.editorTabManager, &EditorTabManager::pinVariableRequested, this, [this, watchDock](const QString& varName) {
    if (m_state->debug.coordinator) m_state->debug.coordinator->registerWatchVariable(varName);
    if (m_state->chrome.differentialGrid) m_state->chrome.differentialGrid->addVariableColumn(varName);
    if (watchDock) { watchDock->show(); watchDock->raise(); }
  });
  connect(m_state->chrome.editorTabManager, &EditorTabManager::disassemblySplitRequested, this, [this](Qt::Orientation orientation) {
    setDisassemblySplitVisible(true, orientation);
  });
  connect(m_state->chrome.editorTabManager, &EditorTabManager::splitStateChanged, this, [this](bool, Qt::Orientation) {
    if (m_state->zen.disassemblySplitPinned && !m_state->zen.disassemblySplitOrientationOverride.has_value()) {
      syncDisassemblySplitLayout();
    }
  });
  connect(m_state->chrome.editorTabManager, &EditorTabManager::fileLoadWarning, this, [this](const QString& path, const QString& msg) {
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
  m_state->zen.disassemblyPlaceholder = disasmPlaceholder;

  masterHorizontalSplitter->addWidget(m_state->chrome.editorTabManager);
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

  m_state->chrome.bottomToolRail = new QWidget(bottomDockContainer);
  m_state->chrome.bottomToolRail->setObjectName(QStringLiteral("bottomToolWindowRail"));
  m_state->chrome.bottomToolRail->setFixedWidth(36);
  m_state->chrome.bottomToolRail->setAttribute(Qt::WA_StyledBackground, true);

  m_state->chrome.bottomTabs = new QTabWidget(bottomDockContainer);
  m_state->chrome.bottomTabs->setObjectName("BottomConsoleTabs");
  m_state->chrome.bottomTabs->setMinimumWidth(200);
  m_state->chrome.bottomTabs->setMinimumHeight(180);
  m_state->chrome.bottomTabs->setDocumentMode(true);
  m_state->chrome.bottomTabs->setContentsMargins(0, 0, 0, 0);
  if (m_state->chrome.bottomTabs->tabBar()) {
    m_state->chrome.bottomTabs->tabBar()->setUsesScrollButtons(true);
    m_state->chrome.bottomTabs->tabBar()->setElideMode(Qt::ElideNone);
  }
  bottomRowLayout->addWidget(m_state->chrome.bottomToolRail);
  bottomRowLayout->addWidget(m_state->chrome.bottomTabs, 1);

  m_state->chrome.buildDiagnosticsDock = new BuildDiagnosticsDockWidget(m_state->chrome.bottomTabs);
  m_state->chrome.buildDiagnosticsDock->setSelectedProfile(gridlock::core::ConfigManager::instance().loadProjectSettings().buildProfile);
  connect(m_state->chrome.buildDiagnosticsDock, &BuildDiagnosticsDockWidget::profileSelected, this, [](const QString& prof) {
    auto& cfg = gridlock::core::ConfigManager::instance();
    auto ps = cfg.loadProjectSettings();
    ps.buildProfile = prof;
    cfg.saveProjectSettings(ps);
  });
  connect(m_state->chrome.buildDiagnosticsDock, &BuildDiagnosticsDockWidget::buildActionRequested, this, &MainWindow::buildTargetWorkflow);
  connect(m_state->chrome.buildDiagnosticsDock, &BuildDiagnosticsDockWidget::rebuildActionRequested, this, &MainWindow::rebuildTargetWorkflow);
  connect(m_state->chrome.buildDiagnosticsDock, &BuildDiagnosticsDockWidget::reconfigureActionRequested, this, &MainWindow::reconfigureTargetWorkflow);
  connect(m_state->chrome.buildDiagnosticsDock, &BuildDiagnosticsDockWidget::cleanActionRequested, this, &MainWindow::cleanTargetWorkflow);
  connect(m_state->chrome.buildDiagnosticsDock, &BuildDiagnosticsDockWidget::diagnosticsUpdated, this,
          [this](const QVector<gridlock::core::CompilerDiagnostic>& diagnostics) {
            m_state->buildLauncher->pushBuildDiagnosticsToEditors(diagnostics);
            updateBuildTabTitle();
          });
  connect(m_state->chrome.buildDiagnosticsDock, &BuildDiagnosticsDockWidget::diagnosticActivated, this, [this](const QString& path, int line, int col) {
    loadSourceFile(path);
    if (auto* sv = sourceCodeView()) {
      sv->setCursorPosition((std::max)(1, line), (std::max)(0, col));
      sv->centerCursor();
      sv->setFocus();
    }
  });
  connect(m_state->chrome.buildDiagnosticsDock, &BuildDiagnosticsDockWidget::buildFinished, this, [this](bool ok, int exitCode, const gridlock::core::BuildCommandSpec& spec) {
    updateBuildTabTitle(); updateDebugToolbarState();
    updateStatusTelemetry(m_state->debug.currentSeekOrPc, ok ? QStringLiteral("BUILD SUCCEEDED [%1]").arg(gridlock::core::BuildProfileManager::buildSystemName(spec.buildSystem))
                                                : QStringLiteral("BUILD FAILED [%1]").arg(gridlock::core::BuildProfileManager::buildSystemName(spec.buildSystem)));
    if (m_state->debug.pluginManager && m_state->debug.pluginManager->hostBridge()) {
      m_state->debug.pluginManager->hostBridge()->autocmdDispatcher()->dispatchBuildFinished(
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

  m_state->chrome.codeDiagnosticsPanel = new CodeDiagnosticsPanel(m_state->chrome.bottomTabs);
  connect(m_state->chrome.codeDiagnosticsPanel, &CodeDiagnosticsPanel::diagnosticActivated, this,
          [jumpToCodeDiagnostic](const QString& path, int line, int col, int endCol) {
            jumpToCodeDiagnostic(path, line, col, endCol, false);
          });
  connect(m_state->chrome.codeDiagnosticsPanel, &CodeDiagnosticsPanel::fixDiagnosticRequested, this,
          [jumpToCodeDiagnostic](const QString& path, int line, int col, int endCol) {
            jumpToCodeDiagnostic(path, line, col, endCol, true);
          });
  connect(m_state->chrome.codeDiagnosticsPanel, &CodeDiagnosticsPanel::countsChanged, this,
          [this](int, int, int) { updateCodeDiagnosticsUi(); });
  connect(m_state->chrome.codeDiagnosticsPanel, &CodeDiagnosticsPanel::statusMessageRequested, this,
          [this](const QString& msg) {
            if (statusBar()) statusBar()->showMessage(msg, 4500);
          });
  if (m_state->chrome.editorTabManager) {
    connect(m_state->chrome.editorTabManager, &EditorTabManager::fileClosed, m_state->chrome.codeDiagnosticsPanel,
            &CodeDiagnosticsPanel::clearDiagnosticsForFile);
  }

  auto addLazyBottomTab = [&](const QString& targetObjName, const QString& label, const QString& group,
                              std::function<QWidget*()> factory) {
    auto* ph = new LazyTabPlaceholder(targetObjName, group, std::move(factory), m_state->chrome.bottomTabs);
    m_state->zen.lazyBottomTabs.insert(targetObjName, ph);
    m_state->chrome.bottomTabs->addTab(ph, label);
  };

  m_state->chrome.bottomTabs->addTab(m_state->chrome.buildDiagnosticsDock, tr("Build"));
  m_state->chrome.bottomTabs->addTab(m_state->chrome.codeDiagnosticsPanel, tr("Code Diagnostics"));
  addLazyBottomTab(QStringLiteral("FindInFilesDock"), tr("Find in Files"), QStringLiteral("Build"),
                   [this]() { return m_state->lazyRegistry->buildLazyFindInFilesDock(); });
  m_state->chrome.bottomTabs->addTab(createProgramOutputTab(), QStringLiteral("Program Output"));
  addLazyBottomTab(QStringLiteral("GdbConsoleWidget"), QStringLiteral("GDB Console"), QStringLiteral("Debug"),
                   [this]() { return m_state->lazyRegistry->buildLazyGdbConsoleWidget(); });
  addLazyBottomTab(QStringLiteral("MemViewDock"), QStringLiteral("Memory View"), QStringLiteral("Debug"),
                   [this]() { return m_state->lazyRegistry->buildLazyMemView(); });
  addLazyBottomTab(QStringLiteral("ExpressionEvaluatorDock"), QStringLiteral("Evaluator"), QStringLiteral("Debug"),
                   [this]() { return m_state->lazyRegistry->buildLazyExpressionEvaluatorWidget(); });
  addLazyBottomTab(QStringLiteral("MpiDiagnosticsWidget"), QStringLiteral("MPI Diagnostics"), QStringLiteral("MPI"),
                   [this]() { return m_state->lazyRegistry->buildLazyMpiDiagnosticsWidget(); });
  addLazyBottomTab(QStringLiteral("CaliperReportWidget"), tr("Caliper Report"), QStringLiteral("MPI"),
                   [this]() { return m_state->lazyRegistry->buildLazyCaliperReportWidget(); });
  addLazyBottomTab(QStringLiteral("OpenMpInspectorWidget"), tr("OpenMP Inspector"), QStringLiteral("Threading"),
                   [this]() { return m_state->lazyRegistry->buildLazyOpenMpInspectorWidget(); });
  addLazyBottomTab(QStringLiteral("OsThreadsView"), tr("OS Threads & Locks"), QStringLiteral("Threading"),
                   [this]() { return m_state->lazyRegistry->buildLazyOsThreadsView(); });
  addLazyBottomTab(QStringLiteral("HpcConsoleDock"), QStringLiteral("Package Manager"), QStringLiteral("Docs"),
                   [this]() { return m_state->lazyRegistry->buildLazyHpcConsoleWidget(); });
  addLazyBottomTab(QStringLiteral("TerminalDock"), QStringLiteral("Terminal"), QStringLiteral("Terminal"),
                   [this]() { return m_state->lazyRegistry->buildLazyTerminalDock(); });
  addLazyBottomTab(QStringLiteral("GitDockWidget"), tr("Git"), QStringLiteral("Git"),
                   [this]() { return m_state->lazyRegistry->buildLazyGitDockWidget(); });
  if (!m_state->chrome.gitPaneLayoutController) {
    m_state->chrome.gitPaneLayoutController = new GitPaneLayoutController(this, this);
    m_state->chrome.gitPaneLayoutController->setEnsurePanesCallback([this]() { (void)m_state->lazyRegistry->ensureGitDockWidget(); });
  }
  addLazyBottomTab(QStringLiteral("ReferenceManualWidget"), QStringLiteral("Reference Manual"), QStringLiteral("Docs"),
                   [this]() { return m_state->lazyRegistry->buildLazyReferenceManualWidget(); });
  m_state->chrome.bottomTabs->setCurrentWidget(m_state->chrome.buildDiagnosticsDock);
  connect(m_state->chrome.bottomTabs, &QTabWidget::currentChanged, this, [this](int idx) {
    QWidget* activeTab = m_state->lazyRegistry->materializeBottomTabAt(idx);
    if (activeTab == m_state->chrome.terminalDock && m_state->chrome.terminalDock) m_state->chrome.terminalDock->ensureShellStarted();
    else if (activeTab == m_state->chrome.spackManager && m_state->chrome.spackManager) static_cast<HpcConsoleWidget*>(m_state->chrome.spackManager)->ensurePackagesLoaded();
    else if (activeTab == m_state->chrome.referenceManualWidget && m_state->chrome.referenceManualWidget) m_state->chrome.referenceManualWidget->ensureDocsetsInitialized();
    else if (activeTab == m_state->chrome.memView && m_state->chrome.memView && m_state->debug.coordinator &&
             m_state->chrome.memView->isMemoryMapMode() && m_state->debug.coordinator->processCount() > 0) {
      const int rk = m_state->debug.focusedRank;
      m_state->chrome.memView->notifyRankStoppedOrSelected(
          rk, m_state->debug.coordinator->pidForRank(rk), (std::max)(1, m_state->debug.coordinator->processCount()));
    }
    syncViewMenuCheckStates();
  });

  harmonizeBottomConsoleTabs();
  mainVerticalSplitter->addWidget(bottomDockContainer);
  mainVerticalSplitter->setStretchFactor(0, 68);
  mainVerticalSplitter->setStretchFactor(1, 32);
  mainVerticalSplitter->setSizes({600, 260});
  setCentralWidget(mainVerticalSplitter);

  const QList<QDockWidget*> sideDocks = {
      m_state->chrome.projectExplorerWidget, variablesDock, registersDock, watchDock, serverRackDock};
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
  const int explorerWidth = (std::max)(230, m_state->chrome.projectExplorerWidget ? m_state->chrome.projectExplorerWidget->minimumWidth() : 230);
  resizeDocks({m_state->chrome.projectExplorerWidget, variablesDock}, {explorerWidth, 310}, Qt::Horizontal);
  if (auto* callStackDock = findChild<QDockWidget*>(QStringLiteral("CallStackDock"))) {
    resizeDocks({variablesDock, callStackDock}, {550, 450}, Qt::Vertical);
  }
}

/** @brief Saves the active workspace session and project settings to workspace.toml. */
bool MainWindow::saveSession(bool showStatusMessage) {
  const QString wsRoot = !m_state->debug.activeWorkspaceDir.isEmpty()
                             ? m_state->debug.activeWorkspaceDir
                             : (m_state->chrome.projectExplorerWidget ? m_state->chrome.projectExplorerWidget->rootPath() : QDir::currentPath());
  const QString targetPath = !m_state->debug.activeSessionFilePath.isEmpty()
                                 ? m_state->debug.activeSessionFilePath
                                 : QDir(wsRoot).filePath(QStringLiteral(".gridlock/workspace.toml"));
  QDir().mkpath(QFileInfo(targetPath).absolutePath());
  gridlock::core::managers::SessionState state;
  if (m_state->chrome.differentialGrid) {
    for (const auto& w : m_state->chrome.differentialGrid->getWatchExpressions()) state.watchedVariables.push_back(QString::fromStdString(w));
  }
  QStringList sortedFiles = m_state->debug.persistentBreakpoints.keys();
  std::sort(sortedFiles.begin(), sortedFiles.end());
  for (const QString& fileKey : sortedFiles) {
    QList<int> sortedLines = m_state->debug.persistentBreakpoints.value(fileKey).values();
    std::sort(sortedLines.begin(), sortedLines.end());
    for (int line : sortedLines) state.activeBreakpoints.push_back(QStringLiteral("%1:%2").arg(fileKey).arg(line));
  }
  state.selectedRanks.push_back(m_state->debug.focusedRank);
  auto& cfg = gridlock::core::ConfigManager::instance();
  cfg.saveProjectSettings(cfg.projectSettings());
  const bool ok = gridlock::core::managers::SessionManager::instance().saveSession(targetPath, state);
  if (ok) {
    m_state->debug.sessionDirty = false;
    m_state->debug.activeSessionFilePath = targetPath;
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
  bool openedInNewWindow = false;
  if (!openWorkspaceWithWindowChoice(result.resolvedProjectRoot, result.primarySourcePath, &openedInNewWindow)) {
    return false;
  }
  if (openedInNewWindow) {
    const QString msg = tr("Created project and opened it in a new GridLock window.");
    if (statusBar()) statusBar()->showMessage(msg, 6000);
    return true;
  }

  const int clampedRanks = (std::max)(1, ranks);
  if (m_state->chrome.rankCountSpin) {
    m_state->chrome.rankCountSpin->setValue(
        std::clamp(clampedRanks, m_state->chrome.rankCountSpin->minimum(), m_state->chrome.rankCountSpin->maximum()));
  }
  if (!m_state->debug.debugSessionActive && m_state->chrome.serverRackView) {
    m_state->chrome.serverRackView->setSessionIdle(m_state->chrome.rankCountSpin ? m_state->chrome.rankCountSpin->value() : clampedRanks);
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
  updateStatusTelemetry(m_state->debug.currentSeekOrPc, msg);
  return true;
}

void MainWindow::openNewProjectWizard() {
  dialogs::ProjectWizard dialog(this);
  if (dialog.exec() != QDialog::Accepted) return;
  const auto result = gridlock::core::ProjectScaffolder::scaffoldProject(dialog.scaffoldSpec());
  (void)applyScaffoldedProject(result, dialog.ranks());
}

GitDockWidget* MainWindow::gitDockWidget() { return m_state->lazyRegistry->ensureGitDockWidget(); }

void MainWindow::openGitDock(int tabIndex, bool focusReflog, bool focusBisect) {
  GitDockWidget* gitDock = m_state->lazyRegistry->ensureGitDockWidget();
  if (!gitDock) return;
  const QString wsRoot = !m_state->debug.activeWorkspaceDir.isEmpty()
                             ? m_state->debug.activeWorkspaceDir
                             : (m_state->chrome.projectExplorerWidget ? m_state->chrome.projectExplorerWidget->rootPath() : QString());
  if (!wsRoot.isEmpty() && gitDock->repositoryRoot() != wsRoot) {
    gitDock->setRepositoryRoot(wsRoot);
  }
  activateBottomTab(gitDock);
  if (focusBisect) {
    gitDock->openBisectTab();
  } else if (focusReflog) {
    gitDock->openReflogTab();
  } else if (tabIndex == GitDockWidget::TabChanges) {
    gitDock->openChangesTab();
  } else if (tabIndex == GitDockWidget::TabStashes) {
    gitDock->openStashesTab();
  } else if (tabIndex == GitDockWidget::TabGraph) {
    gitDock->openGraphTab();
  } else if (tabIndex == GitDockWidget::TabReflog) {
    gitDock->openReflogTab();
  } else if (tabIndex == GitDockWidget::TabBisect) {
    gitDock->openBisectTab();
  } else if (tabIndex == GitDockWidget::TabBranches) {
    gitDock->openBranchesTab();
  } else if (tabIndex == GitDockWidget::TabWorktrees) {
    gitDock->openWorktreesTab();
  } else if (tabIndex == GitDockWidget::TabNotes) {
    gitDock->openNotesTab();
  } else if (tabIndex >= 0 && gitDock->tabWidget() && tabIndex < gitDock->tabWidget()->count()) {
    gitDock->tabWidget()->setCurrentIndex(tabIndex);
  }
}

}  // namespace gridlock::ui

