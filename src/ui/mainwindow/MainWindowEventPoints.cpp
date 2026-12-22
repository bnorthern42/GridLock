/**
 * @file MainWindowEventPoints.cpp
 * @brief Breakpoints Dock, Execution Control Center dock wiring, and EventPoint/Timepoint lifecycle sync.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"
#include "../dialogs/debugger/EventPointEditorDialog.hpp"
#include "../docks/BreakpointsDockWidget.hpp"
#include "../docks/ExecutionControlDock.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/memory/RegisterView.hpp"
#include "../widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../widgets/mpi/MpiMessageQueueWidget.hpp"
#include "../EditorTabManager.hpp"
#include "../../core/execution_control/ActionPipeline.hpp"
#include "../../core/execution_control/TimepointTracker.hpp"
#include "../../core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../core/managers/BreakpointManager.hpp"
#include "../../core/managers/ConfigManager.hpp"

#include <algorithm>

#include <QDockWidget>
#include <QFileInfo>
#include <QGuiApplication>
#include <QScopedValueRollback>
#include <QScreen>
#include <QStatusBar>

namespace gridlock::ui {

void MainWindow::setupBreakpointsDock() {
  if (m_state->chrome.breakpointsDockWidget) return;
  m_state->chrome.breakpointsDockWidget = new BreakpointsDockWidget(this);
  auto* bpDock = new QDockWidget(QStringLiteral("Breakpoints"), this);
  bpDock->setObjectName(QStringLiteral("BreakpointsDock"));
  bpDock->setWidget(m_state->chrome.breakpointsDockWidget);
  bpDock->installEventFilter(this);
  setupDockTitleBar(bpDock, QStringLiteral("BREAKPOINTS"));
  m_state->zen.dockHomeSlots[bpDock] = {nullptr, -1, Qt::RightDockWidgetArea};

  if (auto* cstackDock = findChild<QDockWidget*>(QStringLiteral("CallStackDock"))) {
    auto* rackDock = findChild<QDockWidget*>(QStringLiteral("ServerRackDock"));
    const bool rackDocked = rackDock && !isDockFloating(rackDock);
    const bool rackVis = rackDocked && !rackDock->isHidden();
    if (rackDocked && dockWidgetArea(rackDock) != Qt::NoDockWidgetArea) removeDockWidget(rackDock);
    addDockWidget(Qt::RightDockWidgetArea, bpDock);
    tabifyDockWidget(cstackDock, bpDock);
    if (rackDocked) {
      addDockWidget(Qt::RightDockWidgetArea, rackDock);
      tabifyDockWidget(bpDock, rackDock);
      rackDock->setVisible(rackVis);
    }
    cstackDock->raise();
  } else {
    addDockWidget(Qt::RightDockWidgetArea, bpDock);
  }

  auto& bpMgr = gridlock::core::BreakpointManager::instance();
  connect(&bpMgr, &gridlock::core::BreakpointManager::breakpointsChanged, this, &MainWindow::refreshBreakpointsDock);
  connect(m_state->chrome.breakpointsDockWidget, &BreakpointsDockWidget::symbolicBreakpointAddRequested, this, [this](const QString& sym) {
    auto& mgr = gridlock::core::BreakpointManager::instance();
    if (mgr.addSymbolicBreakpoint(sym)) {
      mgr.saveToConfig();
      if (m_state->debug.coordinator) m_state->debug.coordinator->setSymbolicBreakpoint(sym, QString(), -1, true);
    }
  });
  connect(m_state->chrome.breakpointsDockWidget, &BreakpointsDockWidget::symbolicBreakpointRemoveRequested, this, [this](const QString& sym) {
    auto& mgr = gridlock::core::BreakpointManager::instance();
    if (mgr.removeSymbolicBreakpoint(sym)) {
      mgr.saveToConfig();
      if (m_state->debug.coordinator) m_state->debug.coordinator->removeSymbolicBreakpoint(sym);
    }
  });
  connect(m_state->chrome.breakpointsDockWidget, &BreakpointsDockWidget::symbolicBreakpointToggled, this, [this](const QString& sym, bool en) {
    auto& mgr = gridlock::core::BreakpointManager::instance();
    if (mgr.setSymbolicBreakpointEnabled(sym, en)) {
      mgr.saveToConfig();
      if (m_state->debug.coordinator) m_state->debug.coordinator->setSymbolicBreakpointEnabled(sym, en);
    }
  });
  connect(m_state->chrome.breakpointsDockWidget, &BreakpointsDockWidget::lineBreakpointNavigateRequested, this, [this](const QString& file, int line) {
    if (m_state->chrome.editorTabManager) m_state->chrome.editorTabManager->navigateToLocation(file, line, 0);
  });
  connect(m_state->chrome.breakpointsDockWidget, &BreakpointsDockWidget::lineBreakpointToggled, this, [this](const QString& file, int line, bool en) {
    const QFileInfo fi(file);
    const QString absPath = fi.absoluteFilePath();
    const QString canonPath = fi.canonicalFilePath().isEmpty() ? absPath : fi.canonicalFilePath();
    m_state->debug.breakpointRankMeta[absPath][line].enabled = en;
    if (canonPath != absPath) m_state->debug.breakpointRankMeta[canonPath][line].enabled = en;
    if (m_state->chrome.editorTabManager) {
      for (SourceCodeView* sv : m_state->chrome.editorTabManager->viewsForFile(absPath)) {
        if (sv) sv->setBreakpointEnabled(line, en);
      }
    }
    persistBreakpointMetadataToConfig();
    if (m_state->debug.coordinator) m_state->debug.coordinator->setBreakpointEnabled(absPath, line, en);
    refreshBreakpointsDock();
  });
  connect(m_state->chrome.breakpointsDockWidget, &BreakpointsDockWidget::lineBreakpointRemoveRequested, this, [this](const QString& file, int line) {
    const QFileInfo fi(file);
    const QString absPath = fi.absoluteFilePath();
    const QString canonPath = fi.canonicalFilePath().isEmpty() ? absPath : fi.canonicalFilePath();
    bool toggledOpenView = false;
    if (m_state->chrome.editorTabManager) {
      for (SourceCodeView* sv : m_state->chrome.editorTabManager->viewsForFile(absPath)) {
        if (sv && sv->hasBreakpoint(line)) {
          sv->toggleBreakpoint(line);
          toggledOpenView = true;
        }
      }
    }
    for (const QString& key : {file, absPath, canonPath}) {
      if (key.isEmpty()) continue;
      m_state->debug.persistentBreakpoints[key].remove(line);
      if (m_state->debug.persistentBreakpoints[key].isEmpty()) m_state->debug.persistentBreakpoints.remove(key);
      m_state->debug.breakpointRankMeta[key].remove(line);
      if (m_state->debug.breakpointRankMeta[key].isEmpty()) m_state->debug.breakpointRankMeta.remove(key);
    }
    if (!toggledOpenView) {
      auto& reg = gridlock::core::execution::EventPointRegistry::instance();
      for (const auto& ep : reg.allEventPoints()) {
        if ((ep.type == gridlock::core::execution::EventPointType::SourceBreakpoint ||
             ep.type == gridlock::core::execution::EventPointType::Tracepoint) &&
            ep.line == line &&
            (ep.file == absPath || ep.file == canonPath || ep.file == file)) {
          (void)reg.removeEventPoint(ep.id);
        }
      }
      if (m_state->debug.coordinator) m_state->debug.coordinator->removeBreakpoint(absPath, line);
    }
    gridlock::core::ConfigManager::instance().saveBreakpoints(m_state->debug.persistentBreakpoints);
    persistBreakpointMetadataToConfig();
    refreshBreakpointsDock();
  });

  refreshBreakpointsDock();
  setupExecutionControlDock();
  registerAllDetachablePanes();
}

void MainWindow::refreshBreakpointsDock() {
  if (!m_state->chrome.breakpointsDockWidget) return;
  m_state->chrome.breakpointsDockWidget->setSymbolicBreakpoints(gridlock::core::BreakpointManager::instance().symbolicBreakpoints());
  QList<gridlock::core::BreakpointConfig> lineConfigs;
  for (auto it = m_state->debug.persistentBreakpoints.constBegin(); it != m_state->debug.persistentBreakpoints.constEnd(); ++it) {
    const auto metaMap = m_state->debug.breakpointRankMeta.value(it.key());
    for (int ln : *it) {
      const auto m = metaMap.value(ln);
      const bool isLp = !m.logMessage.isEmpty();
      lineConfigs.append({it.key(), ln, m.rankFilter, m.condition, m.ignoreCount, m.logMessage, m.enabled, QString(), true, isLp, m.logMessage, isLp});
    }
  }
  m_state->chrome.breakpointsDockWidget->setLineBreakpoints(lineConfigs);
}

void MainWindow::setupExecutionControlDock() {
  if (m_state->chrome.executionControlDock) return;
  m_state->chrome.executionControlDock = new ExecutionControlDock(
      &gridlock::core::execution::EventPointRegistry::instance(),
      &gridlock::core::execution::HitHistoryStore::instance(), this);
  m_state->chrome.executionControlDock->installEventFilter(this);
  setupDockTitleBar(m_state->chrome.executionControlDock, QStringLiteral("EXECUTION CONTROL CENTER"));
  m_state->zen.dockHomeSlots[m_state->chrome.executionControlDock] = {nullptr, -1, Qt::RightDockWidgetArea};

  addDockWidget(Qt::RightDockWidgetArea, m_state->chrome.executionControlDock);
  m_state->chrome.executionControlDock->hide();
  m_state->chrome.executionControlDock->setFloating(true);
  m_state->chrome.executionControlDock->setWindowFlags(
      Qt::Window | Qt::CustomizeWindowHint | Qt::WindowTitleHint |
      Qt::WindowCloseButtonHint | Qt::WindowMaximizeButtonHint);
  const QScreen* initScr = screen() ? screen() : QGuiApplication::primaryScreen();
  const QRect initAvail = initScr ? initScr->availableGeometry() : QRect(0, 0, 1920, 1080);
  const int initMinW = (std::min)(760, (std::max)(420, initAvail.width() - 48));
  const int initMinH = (std::min)(520, (std::max)(320, initAvail.height() - 48));
  m_state->chrome.executionControlDock->setMinimumSize(initMinW, initMinH);
  m_state->chrome.executionControlDock->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
  m_state->chrome.executionControlDock->resize(m_state->chrome.executionControlDock->preferredFloatingSize());
  m_state->chrome.executionControlDock->hide();

  connect(m_state->chrome.executionControlDock, &ExecutionControlDock::navigateToSourceRequested, this,
          [this](const QString& file, int line) {
            if (m_state->chrome.editorTabManager) m_state->chrome.editorTabManager->navigateToLocation(file, line, 0);
          });
  connect(m_state->chrome.executionControlDock, &ExecutionControlDock::openSignalsDialogRequested,
          this, &MainWindow::openSignalsAndCatchpoints);
  connect(m_state->chrome.executionControlDock, &ExecutionControlDock::openCheckpointsDialogRequested,
          this, &MainWindow::openProcessCheckpoints);
  connect(m_state->chrome.executionControlDock, &ExecutionControlDock::executionScopePolicyChanged, this,
          [this](bool allRanks) { setExecutionScopeAllRanks(allRanks); });
  connect(m_state->chrome.executionControlDock, &ExecutionControlDock::newEventPointRequested, this,
          [this](gridlock::core::execution::EventPointType preferred) {
            openCreateEventPointDialog(static_cast<int>(preferred));
          });
  connect(m_state->chrome.executionControlDock, &ExecutionControlDock::openCaliperReportRequested, this,
          &MainWindow::openCaliperReport);

  connect(&gridlock::core::execution::TimepointTracker::instance(),
          &gridlock::core::execution::TimepointTracker::intervalRecorded, this,
          [this](uint64_t, const gridlock::core::execution::TimepointHitEntry& entry) {
            appendProgramOutput(entry.rank, entry.formattedLine, false);
            flushProgramOutputBatch();
            if (m_state->chrome.executionControlDock) m_state->chrome.executionControlDock->refreshFromRegistry();
          });
  connect(&gridlock::core::execution::TimepointTracker::instance(),
          &gridlock::core::execution::TimepointTracker::logMessageRecorded, this,
          [this](uint64_t, const gridlock::core::execution::TimepointHitEntry& entry) {
            appendProgramOutput(entry.rank, entry.formattedLine, false);
            flushProgramOutputBatch();
            if (m_state->chrome.executionControlDock) m_state->chrome.executionControlDock->refreshFromRegistry();
          });
  connect(&gridlock::core::BreakpointManager::instance(),
          &gridlock::core::BreakpointManager::traceTelemetryRecorded, this,
          [this](const gridlock::core::TraceTelemetryRecord& rec) {
            const QString line = QStringLiteral("[LOGPOINT] %1 | rank=%2 | %3")
                                     .arg(rec.target)
                                     .arg(rec.rank)
                                     .arg(rec.message);
            appendProgramOutput(rec.rank, line, false);
            flushProgramOutputBatch();
            if (m_state->chrome.executionControlDock) m_state->chrome.executionControlDock->refreshFromRegistry();
          });
  connect(&gridlock::core::execution::EventPointRegistry::instance(),
          &gridlock::core::execution::EventPointRegistry::eventPointSpecRemoved, this,
          [this](const gridlock::core::execution::EventPointSpec& spec) {
            using gridlock::core::execution::EventPointType;
            if (spec.type == EventPointType::Watchpoint) {
              const QString expr = spec.watchExpression.trimmed();
              if (m_state->debug.coordinator && !expr.isEmpty()) m_state->debug.coordinator->removeDataWatchpoint(expr);
            } else if (spec.type == EventPointType::SourceBreakpoint ||
                       spec.type == EventPointType::Tracepoint) {
              const QFileInfo fi(spec.file.trimmed());
              const QString absPath = fi.absoluteFilePath();
              const QString canonPath = fi.canonicalFilePath().isEmpty() ? absPath : fi.canonicalFilePath();
              bool otherRemains = false;
              for (const auto& ep : gridlock::core::execution::EventPointRegistry::instance().allEventPoints()) {
                if ((ep.type == EventPointType::SourceBreakpoint || ep.type == EventPointType::Tracepoint) &&
                    ep.line == spec.line && QFileInfo(ep.file.trimmed()).absoluteFilePath() == absPath) {
                  otherRemains = true;
                  break;
                }
              }
              if (!otherRemains && spec.line > 0) {
                for (const QString& key : {absPath, canonPath, spec.file}) {
                  if (key.isEmpty()) continue;
                  m_state->debug.persistentBreakpoints[key].remove(spec.line);
                  if (m_state->debug.persistentBreakpoints.value(key).isEmpty()) m_state->debug.persistentBreakpoints.remove(key);
                  m_state->debug.breakpointRankMeta[key].remove(spec.line);
                  if (m_state->debug.breakpointRankMeta.value(key).isEmpty()) m_state->debug.breakpointRankMeta.remove(key);
                }
                if (spec.type == EventPointType::Tracepoint) {
                  (void)gridlock::core::BreakpointManager::instance().removeLogpoint(spec.file, spec.line);
                }
                if (m_state->chrome.editorTabManager && !absPath.isEmpty()) {
                  for (SourceCodeView* v : m_state->chrome.editorTabManager->viewsForFile(absPath)) {
                    if (v && v->hasBreakpoint(spec.line)) v->removeBreakpointQuietly(spec.line, false);
                  }
                }
                if (m_state->debug.coordinator && !absPath.isEmpty()) m_state->debug.coordinator->removeBreakpoint(absPath, spec.line);
                if (!m_state->debug.restoringEventPoints && !m_state->debug.isShuttingDown && !m_state->debug.isClosing) {
                  gridlock::core::ConfigManager::instance().saveBreakpoints(m_state->debug.persistentBreakpoints);
                  persistBreakpointMetadataToConfig();
                }
                refreshBreakpointsDock();
              }
            } else if (spec.type == EventPointType::SymbolicBreakpoint) {
              const QString sym = spec.symbol.trimmed();
              if (!sym.isEmpty()) {
                (void)gridlock::core::BreakpointManager::instance().removeSymbolicBreakpoint(sym);
                if (m_state->debug.coordinator) m_state->debug.coordinator->removeSymbolicBreakpoint(sym);
                if (!m_state->debug.restoringEventPoints && !m_state->debug.isShuttingDown && !m_state->debug.isClosing) {
                  gridlock::core::BreakpointManager::instance().saveToConfig();
                }
                refreshBreakpointsDock();
              }
            } else if (spec.type == EventPointType::Timepoint) {
              gridlock::core::execution::TimepointTracker::instance().resetStats(spec.id);
              if (m_state->debug.coordinator) {
                const QString sf = QFileInfo(spec.file.trimmed()).absoluteFilePath();
                const QString efRaw = spec.endFile.trimmed().isEmpty() ? spec.file.trimmed() : spec.endFile.trimmed();
                const QString ef = QFileInfo(efRaw).absoluteFilePath();
                if (!sf.isEmpty() && spec.line > 0 && !m_state->debug.persistentBreakpoints.value(sf).contains(spec.line)) {
                  m_state->debug.coordinator->removeBreakpoint(sf, spec.line);
                }
                if (!ef.isEmpty() && spec.endLine > 0 && !m_state->debug.persistentBreakpoints.value(ef).contains(spec.endLine)) {
                  m_state->debug.coordinator->removeBreakpoint(ef, spec.endLine);
                }
              }
            }
          });
  auto syncEventPointToBreakpointsUi = [this](uint64_t epId) {
    if (m_state->debug.restoringEventPoints || m_state->debug.isShuttingDown || m_state->debug.isClosing) return;
    const auto opt = gridlock::core::execution::EventPointRegistry::instance().eventPoint(epId);
    if (!opt.has_value()) return;
    const auto& ep = *opt;
    using gridlock::core::execution::EventPointType;
    using gridlock::core::execution::EventActionKind;
    QScopedValueRollback<bool> guard(m_state->debug.restoringEventPoints, true);
    if ((ep.type == EventPointType::SourceBreakpoint || ep.type == EventPointType::Tracepoint) &&
        !ep.file.trimmed().isEmpty() && ep.line > 0) {
      const QFileInfo fi(ep.file.trimmed());
      const QString absPath = fi.absoluteFilePath();
      const QString canonPath = fi.canonicalFilePath().isEmpty() ? absPath : fi.canonicalFilePath();
      m_state->debug.persistentBreakpoints[absPath].insert(ep.line);
      QString logMsg;
      for (const auto& act : ep.actions) {
        if (act.kind == EventActionKind::LogMessage && !act.payload.trimmed().isEmpty()) {
          logMsg = act.payload.trimmed();
          break;
        }
      }
      auto& meta = m_state->debug.breakpointRankMeta[absPath][ep.line];
      meta.condition = ep.condition.trimmed();
      meta.rankFilter = ep.scope.toLegacyRankFilter();
      meta.enabled = ep.enabled;
      if (!logMsg.isEmpty()) meta.logMessage = logMsg;
      if (canonPath != absPath) m_state->debug.breakpointRankMeta[canonPath][ep.line] = meta;
      if (m_state->chrome.editorTabManager) {
        for (SourceCodeView* sv : m_state->chrome.editorTabManager->viewsForFile(absPath)) {
          if (!sv) continue;
          if (!sv->hasBreakpoint(ep.line)) {
            QSet<int> bps = sv->breakpoints();
            bps.insert(ep.line);
            sv->setBreakpoints(bps);
          }
          sv->setBreakpointEnabled(ep.line, ep.enabled);
          sv->setBreakpointOptions(ep.line, meta.condition, meta.ignoreCount, meta.logMessage);
        }
      }
      refreshBreakpointsDock();
    } else if (ep.type == EventPointType::SymbolicBreakpoint && !ep.symbol.trimmed().isEmpty()) {
      auto& bpMgr = gridlock::core::BreakpointManager::instance();
      bool exists = false;
      for (const auto& existing : bpMgr.symbolicBreakpoints()) {
        if (existing.symbol == ep.symbol.trimmed()) { exists = true; break; }
      }
      if (!exists) {
        (void)bpMgr.addSymbolicBreakpoint(ep.symbol.trimmed(), ep.scope.toLegacyRankFilter(), ep.condition, ep.pending);
      }
      (void)bpMgr.setSymbolicBreakpointEnabled(ep.symbol.trimmed(), ep.enabled);
      refreshBreakpointsDock();
    }
  };
  connect(&gridlock::core::execution::EventPointRegistry::instance(),
          &gridlock::core::execution::EventPointRegistry::eventPointAdded, this, syncEventPointToBreakpointsUi);
  connect(&gridlock::core::execution::EventPointRegistry::instance(),
          &gridlock::core::execution::EventPointRegistry::eventPointUpdated, this, syncEventPointToBreakpointsUi);
  connect(&gridlock::core::execution::EventPointRegistry::instance(),
          &gridlock::core::execution::EventPointRegistry::registryChanged, this, [this]() {
            if (!m_state->debug.restoringEventPoints && !m_state->debug.isShuttingDown && !m_state->debug.isClosing) {
              savePersistedTimepoints();
            }
            if (!m_state->chrome.editorTabManager) return;
            for (SourceCodeView* v : m_state->chrome.editorTabManager->openViews()) {
              if (!v) continue;
              v->updateLineNumberAreaWidth(0);
              v->update();
              if (auto* gutter = v->editorGutter()) {
                gutter->updateGeometry();
                gutter->update();
              }
            }
          });

  if (m_state->chrome.registerView) {
    connect(m_state->chrome.registerView, &RegisterView::openTypedMemoryAtAddressRequested, this,
            [this](uint64_t addr, const QString& xFmt) {
              if (xFmt == QLatin1String("x/16i")) {
                if (m_state->chrome.disassemblyView) m_state->chrome.disassemblyView->seekToAddress(addr);
                return;
              }
              if (m_state->chrome.memView) {
                (void)m_state->chrome.memView->applyExamineFormat(addr, xFmt);
                activateBottomTab(m_state->chrome.memView);
              }
            });
    connect(m_state->chrome.registerView, &RegisterView::setAddressWatchpointRequested, this,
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
              if (m_state->debug.coordinator) {
                m_state->debug.coordinator->setDataWatchpoint(expr, mode, (std::max)(0, rankId));
              }
              if (statusBar()) {
                statusBar()->showMessage(
                    tr("Hardware watchpoint (%1) set on %2 (Rank %3)")
                        .arg(accessMode, expr)
                        .arg((std::max)(0, rankId)),
                    4500);
              }
            });
  }
  if (m_state->chrome.mpiDiagnosticsWidget && m_state->chrome.mpiDiagnosticsWidget->messageQueueWidget()) {
    connect(m_state->chrome.mpiDiagnosticsWidget->messageQueueWidget(),
            &MpiMessageQueueWidget::openMemoryAtAddressRequested, this,
            [this](int rankId, uint64_t addr) {
              if (!m_state->chrome.memView || addr == 0ULL) return;
              const int targetRank = (std::max)(0, rankId);
              setFocusedRank(targetRank);
              m_state->chrome.memView->setFocusedRank(targetRank);
              (void)m_state->chrome.memView->seekToAddress(addr);
              activateBottomTab(m_state->chrome.memView);
            });
  }

  if (m_state->chrome.editorTabManager) {
    connect(m_state->chrome.editorTabManager, &EditorTabManager::openTimepointHitLogRequested, this,
            [this](uint64_t eventPointId) {
              openExecutionControlCenter(QString(), -1);
              if (!m_state->chrome.executionControlDock) return;
              if (eventPointId != 0) {
                (void)m_state->chrome.executionControlDock->openTimingMetricsForEventPoint(eventPointId);
              } else {
                m_state->chrome.executionControlDock->openHitHistoryFiltered();
              }
            });
    connect(m_state->chrome.editorTabManager, &EditorTabManager::timepointStatusMessage, this,
            [this](const QString& msg) {
              if (statusBar()) statusBar()->showMessage(msg, 4500);
            });
    connect(m_state->chrome.editorTabManager, &EditorTabManager::timepointPairCreated, this,
            [this](uint64_t, const QString& startFile, int startLine, const QString& endFile, int endLine) {
              if (auto* gdbCoord = dynamic_cast<gridlock::GdbRankCoordinator*>(m_state->debug.coordinator)) {
                const QString sf = QFileInfo(startFile).absoluteFilePath();
                const QString ef = QFileInfo(endFile).absoluteFilePath();
                if (startLine > 0) gdbCoord->broadcastBreakpoint(sf, startLine, true, QString());
                if (endLine > 0) gdbCoord->broadcastBreakpoint(ef, endLine, true, QString());
              }
              if (m_state->chrome.executionControlDock) m_state->chrome.executionControlDock->refreshFromRegistry();
            });
    connect(m_state->chrome.editorTabManager, &EditorTabManager::timepointRemoved, this,
            [this](uint64_t, const QString& file, int startLine, int endLine) {
              if (auto* gdbCoord = dynamic_cast<gridlock::GdbRankCoordinator*>(m_state->debug.coordinator)) {
                const QString af = QFileInfo(file).absoluteFilePath();
                const auto kept = m_state->debug.persistentBreakpoints.value(af);
                if (startLine > 0 && !kept.contains(startLine)) gdbCoord->broadcastBreakpoint(af, startLine, false);
                if (endLine > 0 && !kept.contains(endLine)) gdbCoord->broadcastBreakpoint(af, endLine, false);
              }
              if (m_state->chrome.executionControlDock) m_state->chrome.executionControlDock->refreshFromRegistry();
            });
  }
}

void MainWindow::openExecutionControlCenter(const QString& filePath, int lineOneBased) {
  setupExecutionControlDock();
  if (!m_state->chrome.executionControlDock) return;
  const QString eng = gridlock::core::ConfigManager::instance().debuggerEngine().toLower();
  const auto backend = eng.contains(QStringLiteral("lldb"))
                           ? gridlock::core::execution::DebuggerBackendKind::LldbDap
                           : gridlock::core::execution::DebuggerBackendKind::GdbMi3;
  m_state->chrome.executionControlDock->setCoordinator(m_state->debug.coordinator);
  m_state->chrome.executionControlDock->setCheckpointManager(&gridlock::core::execution::CheckpointManager::instance());
  m_state->chrome.executionControlDock->setBackendAndRankSummary(
      backend, static_cast<int>(m_state->debug.latestStates.size()));
  m_state->chrome.executionControlDock->refreshFromRegistry();
  if (m_state->chrome.executionControlDock->isFloating()) {
    const QScreen* scr = screen() ? screen() : QGuiApplication::primaryScreen();
    const QRect avail = scr ? scr->availableGeometry() : QRect(0, 0, 1920, 1080);
    const QSize targetSz = m_state->chrome.executionControlDock->preferredFloatingSize(avail.size());
    const int minW = (std::min)(760, (std::max)(420, avail.width() - 48));
    const int minH = (std::min)(520, (std::max)(320, avail.height() - 48));
    m_state->chrome.executionControlDock->setMinimumSize(minW, minH);
    m_state->chrome.executionControlDock->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
    m_state->chrome.executionControlDock->resize(targetSz);
    if (!m_state->chrome.executionControlDock->property("gl_exec_positioned").toBool()) {
      if (isVisible() && width() > 0 && height() > 0) {
        const QPoint center = frameGeometry().center();
        const int px = std::clamp(center.x() - targetSz.width() / 2, avail.left(),
                                  (std::max)(avail.left(), avail.right() - targetSz.width()));
        const int py = std::clamp(center.y() - targetSz.height() / 2, avail.top(),
                                  (std::max)(avail.top(), avail.bottom() - targetSz.height()));
        m_state->chrome.executionControlDock->move(px, py);
      }
      m_state->chrome.executionControlDock->setProperty("gl_exec_positioned", true);
    }
  }
  m_state->chrome.executionControlDock->show();
  m_state->chrome.executionControlDock->raise();
  m_state->chrome.executionControlDock->activateWindow();
  if (!filePath.trimmed().isEmpty() && lineOneBased > 0) {
    (void)m_state->chrome.executionControlDock->focusSourceLocation(filePath, lineOneBased);
  }
}

void MainWindow::openCreateEventPointDialog(int initialEventType) {
  EventPointEditorDialog dlg(&gridlock::core::execution::EventPointRegistry::instance(),
                             m_state->debug.coordinator, this);
  gridlock::core::execution::SessionRuntimeContext ctx;
  const QString eng = gridlock::core::ConfigManager::instance().debuggerEngine().toLower();
  ctx.backend = eng.contains(QStringLiteral("lldb"))
                    ? gridlock::core::execution::DebuggerBackendKind::LldbDap
                    : gridlock::core::execution::DebuggerBackendKind::GdbMi3;
  ctx.hasAttachedRankPid = m_state->debug.coordinator != nullptr && !m_state->debug.latestStates.empty();
  ctx.activeRankCount = static_cast<int>(m_state->debug.latestStates.size());
  dlg.setRuntimeContext(ctx);
  dlg.setEventType(static_cast<gridlock::core::execution::EventPointType>(initialEventType));
  if (dlg.exec() == QDialog::Accepted && m_state->chrome.executionControlDock && dlg.createdEventPointId() > 0) {
    (void)m_state->chrome.executionControlDock->focusEventPoint(dlg.createdEventPointId());
  }
}

void MainWindow::syncRegisteredEventPointsToCoordinator() {
  if (!m_state->debug.coordinator) return;
  gridlock::core::execution::TimepointTracker::instance().clearPendingRunStarts();
  const auto all = gridlock::core::execution::EventPointRegistry::instance().allEventPoints();
  for (const auto& ep : all) {
    if (!ep.enabled) continue;
    EventPointEditorDialog::syncSpecToCoordinator(ep, m_state->debug.coordinator);
  }
}

void MainWindow::savePersistedTimepoints(const QString& targetBinary) const {
  const QByteArray payload =
      gridlock::core::execution::EventPointRegistry::instance().exportTimepointsToJson();
  gridlock::core::ConfigManager::instance().saveEventPointsJson(payload, targetBinary);
}

void MainWindow::loadPersistedTimepoints(const QString& targetBinary) {
  const QByteArray payload =
      gridlock::core::ConfigManager::instance().eventPointsJson(targetBinary);
  if (payload.trimmed().isEmpty()) return;
  QScopedValueRollback<bool> guard(m_state->debug.restoringEventPoints, true);
  (void)gridlock::core::execution::EventPointRegistry::instance().importTimepointsFromJson(
      payload, /*replaceExistingTimepoints=*/true);
  if (m_state->chrome.executionControlDock && m_state->chrome.executionControlDock->isUiBuilt()) {
    m_state->chrome.executionControlDock->refreshFromRegistry();
  }
}

bool MainWindow::handleNonGdbTimepointStop(int rankId, const QString& file, int line) {
  if (!m_state->debug.coordinator || dynamic_cast<gridlock::GdbRankCoordinator*>(m_state->debug.coordinator) != nullptr) {
    return false;
  }
  const auto tpDisp =
      gridlock::core::execution::TimepointTracker::instance().handleBreakpointHit(rankId, file, line);
  if (tpDisp.matchedAny && !tpDisp.shouldSuspend && !tpDisp.hasCoLocatedSourceBreakpoint) {
    m_state->debug.coordinator->continueExecution(rankId + 1);
    return true;
  }
  return false;
}

}  // namespace gridlock::ui
