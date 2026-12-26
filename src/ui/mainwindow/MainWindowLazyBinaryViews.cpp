/**
 * @file MainWindowLazyBinaryViews.cpp
 * @brief Binary, disassembly, register, symbol, and hierarchy view factories for `MainWindowLazyRegistry`.
 */

#include "MainWindow.hpp"
#include "MainWindowLazyRegistry.hpp"
#include "MainWindowState.hpp"

#include <QDockWidget>
#include <QFileInfo>
#include <QPointer>
#include <QPushButton>
#include <QSplitter>
#include <QStatusBar>
#include <QTabWidget>
#include <algorithm>
#include <vector>

#include "../../core/analyzers/FloatingPointDiagnostics.hpp"
#include "../../core/binary/ElfBinaryInspector.hpp"
#include "../../core/execution_control/EventPointRegistry.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../EditorTabManager.hpp"
#include "../docks/HierarchyExplorerWidget.hpp"
#include "../docks/ReferencesResultsWidget.hpp"
#include "../docks/SymbolsDockWidget.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/memory/RegisterView.hpp"
#include "../widgets/DetachablePaneHost.hpp"
#include "../widgets/ExpressionEvaluatorWidget.hpp"
#include "../widgets/LazyWidgetHost.hpp"
#include "../widgets/PaneLayoutController.hpp"
#include "../widgets/mpi/DifferentialGrid.hpp"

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
// Lazy Register, Symbols & Hierarchy Dock Factories
// ---------------------------------------------------------------------------

QWidget* MainWindowLazyRegistry::buildLazyRegisterView() {
  if (m_state.chrome.registerView) return m_state.chrome.registerView;
  m_state.chrome.registerView = new RegisterView(&m_mw);
  m_state.chrome.registerView->setObjectName(QStringLiteral("RegisterViewWidget"));
  {
    const auto ds = core::ConfigManager::instance().debuggerSettings();
    uint32_t initMask = core::analyzers::kFpTrapNone;
    if (ds.trapFpe) {
      if (ds.trapFpInvalid) initMask |= core::analyzers::kFpTrapInvalid;
      if (ds.trapFpDivByZero) initMask |= core::analyzers::kFpTrapDivByZero;
      if (ds.trapFpOverflow) initMask |= core::analyzers::kFpTrapOverflow;
      if (ds.trapFpUnderflow) initMask |= core::analyzers::kFpTrapUnderflow;
    }
    m_state.chrome.registerView->setFpTrapMask(initMask, false);
  }
  QObject::connect(m_state.chrome.registerView, &RegisterView::fpTrapMaskChanged, &m_mw,
                   [this](int rankId, uint32_t trapMask) {
                     if (!m_state.debug.coordinator) return;
                     const int targetRank = (std::max)(0, rankId);
                     if (m_state.debug.coordinator->activeEngineName().compare(QLatin1String("gdb"), Qt::CaseInsensitive) != 0) {
                       if (m_mw.statusBar()) {
                         m_mw.statusBar()->showMessage(
                             MainWindow::tr("FP Traps (Rank %1): only supported under GDB/MI3 (unsupported on %2)")
                                 .arg(targetRank)
                                 .arg(m_state.debug.coordinator->activeEngineName()),
                             3500);
                       }
                       return;
                     }
                     if (trapMask != core::analyzers::kFpTrapNone) {
                       m_state.debug.coordinator->setSignalDisposition(QStringLiteral("SIGFPE"),
                                                                       SignalDispositionFlag::StopAndPrint);
                     }
                     const auto arch = m_state.chrome.registerView
                                           ? m_state.chrome.registerView->effectiveArchitecture()
                                           : core::hpc::CpuArch::X86_64;
                     const QStringList cmds =
                         core::analyzers::FloatingPointDiagnostics::buildGdbTrapCommands(trapMask, arch);
                     if (cmds.isEmpty()) {
                       if (m_mw.statusBar()) {
                         m_mw.statusBar()->showMessage(
                             MainWindow::tr("FP Traps (Rank %1): unsupported architecture (%2)")
                                 .arg(targetRank)
                                 .arg(core::hpc::RegisterCatalog::architectureLabel(arch)),
                             3500);
                       }
                       return;
                     }
                     for (const QString& cmd : cmds) {
                       m_state.debug.coordinator->sendDebuggerCommand(targetRank, cmd);
                     }
                     if (m_mw.statusBar()) {
                       m_mw.statusBar()->showMessage(
                           MainWindow::tr("FP Traps (Rank %1): %2")
                               .arg(targetRank)
                               .arg(core::analyzers::FloatingPointDiagnostics::formatTrapMaskSummary(trapMask)),
                           3500);
                     }
                   });
  QObject::connect(m_state.chrome.registerView, &RegisterView::addressActivated, &m_mw, [this](uint64_t addr) {
    m_mw.seekToAddressOrExpression(QStringLiteral("0x%1").arg(addr, 8, 16, QChar('0')));
  });
  QObject::connect(m_state.chrome.registerView, &RegisterView::openMemoryAtAddressRequested, &m_mw,
                   [this](uint64_t addr) {
                     const QString hex = QStringLiteral("0x%1").arg(addr, 0, 16);
                     m_mw.seekToAddressOrExpression(hex);
                     if (MemView* mv = ensureMemView()) {
                       m_mw.activateBottomTab(mv);
                       mv->setFocus();
                     }
                   });
  QObject::connect(m_state.chrome.registerView, &RegisterView::castRegisterAsTypeRequested, &m_mw,
                   [this](const QString&, const QString&, const QString& castExpr) {
                     if (castExpr.isEmpty()) return;
                     if (ExpressionEvaluatorWidget* ev = ensureExpressionEvaluatorWidget()) {
                       ev->setExpression(castExpr);
                       m_mw.activateBottomTab(ev);
                     }
                     if (m_state.chrome.differentialGrid) {
                       m_state.chrome.differentialGrid->addVariableColumn(castExpr);
                       emit m_state.chrome.differentialGrid->watchVariableAdded(castExpr);
                     }
                     if (m_state.debug.coordinator) {
                       m_state.debug.coordinator->evaluateExpression(m_state.debug.focusedRank, castExpr);
                     }
                   });
  QObject::connect(m_state.chrome.registerView, &RegisterView::openTypedMemoryAtAddressRequested, &m_mw,
                   [this](uint64_t addr, const QString& xFmt) {
                     if (xFmt == QLatin1String("x/16i")) {
                       if (DisassemblyView* dv = ensureDisassemblyView()) dv->seekToAddress(addr);
                       return;
                     }
                     if (MemView* mv = ensureMemView()) {
                       (void)mv->applyExamineFormat(addr, xFmt);
                       m_mw.activateBottomTab(mv);
                     }
                   });
  QObject::connect(m_state.chrome.registerView, &RegisterView::setAddressWatchpointRequested, &m_mw,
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
                     if (m_state.debug.coordinator) {
                       m_state.debug.coordinator->setDataWatchpoint(expr, mode, (std::max)(0, rankId));
                     }
                     if (m_mw.statusBar()) {
                       m_mw.statusBar()->showMessage(
                           MainWindow::tr("Hardware watchpoint (%1) set on %2 (Rank %3)")
                               .arg(accessMode, expr)
                               .arg((std::max)(0, rankId)),
                           4500);
                     }
                   });
  QObject::connect(m_state.chrome.registerView, &RegisterView::sendToCalculatorRequested, &m_mw,
                   &MainWindow::openProgrammerCalculatorWithText, Qt::UniqueConnection);
  m_state.chrome.registerView->setProperty("gl_reg_edit_bound", true);
  m_state.chrome.registerView->setFocusedRank(m_state.debug.focusedRank);
  QObject::connect(m_state.chrome.registerView, &RegisterView::registerEditRequested, &m_mw,
                   [this](int rankId, const QString& regName, const QString& newVal) {
                     if (m_state.debug.coordinator) {
                       m_state.debug.coordinator->writeRegisterValue(
                           rankId >= 0 ? rankId : m_state.debug.focusedRank, regName, newVal);
                     }
                   });

  if (m_state.debug.elfInspector && m_state.debug.elfInspector->isValid()) {
    m_state.chrome.registerView->setTargetElfMachine(m_state.debug.elfInspector->elfMachine());
  }
  if (const auto snapIt = m_state.debug.cachedRegisterSnapshots.constFind(m_state.debug.focusedRank);
      snapIt != m_state.debug.cachedRegisterSnapshots.constEnd() && !snapIt.value().isEmpty()) {
    m_state.chrome.registerView->updateRegisters(snapIt.value());
  } else if (const auto it = m_state.debug.latestStates.find(m_state.debug.focusedRank);
             it != m_state.debug.latestStates.end() && !it->second.registers.isEmpty()) {
    m_state.chrome.registerView->updateRegisters(it->second);
  }
  QList<int> ftzRanks = m_state.debug.cachedFtzDazSamples.keys();
  std::sort(ftzRanks.begin(), ftzRanks.end());
  for (int rk : ftzRanks) {
    const auto& sample = m_state.debug.cachedFtzDazSamples.value(rk);
    m_state.chrome.registerView->recordFtzDazSample(rk, QStringLiteral("Rank %1").arg(rk), sample.first, sample.second);
  }
  if (const auto fpeIt = m_state.debug.cachedSigfpeHighlights.constFind(m_state.debug.focusedRank);
      fpeIt != m_state.debug.cachedSigfpeHighlights.constEnd() && !fpeIt.value().regName.isEmpty()) {
    m_state.chrome.registerView->highlightFaultingSimdLane(fpeIt.value().regName, fpeIt.value().laneIndex,
                                                         fpeIt.value().summary);
  }
  return m_state.chrome.registerView;
}

QWidget* MainWindowLazyRegistry::buildLazySymbolsDockWidget() {
  if (m_state.chrome.symbolsDockWidget) return m_state.chrome.symbolsDockWidget;
  m_state.chrome.symbolsDockWidget = new SymbolsDockWidget(&m_mw);
  QObject::connect(m_state.chrome.symbolsDockWidget, &SymbolsDockWidget::symbolEntryActivated, &m_mw,
                   [this](uint64_t address, const QString&, bool isStringEntry) {
                     bool isData = isStringEntry;
                     if (!isData && m_state.debug.elfInspector && m_state.debug.elfInspector->isValid()) {
                       for (const auto& sym : m_state.debug.elfInspector->symbols()) {
                         if (sym.address == address) {
                           isData = !sym.isFunction;
                           break;
                         }
                       }
                     }
                     m_mw.seekToAddressOrExpression(QStringLiteral("0x%1").arg(address, 8, 16, QChar('0')));
                     if (isData) {
                       if (MemView* mv = ensureMemView()) {
                         (void)mv->seekToAddress(address);
                         m_mw.activateBottomTab(mv);
                         mv->setFocus();
                       }
                     } else if (DisassemblyView* dv = ensureDisassemblyView()) {
                       if (dv->isHidden()) m_mw.setDisassemblySplitVisible(true);
                       (void)dv->seekToAddress(address);
                       dv->setFocus();
                     }
                   });
  if (m_state.debug.elfInspector && m_state.debug.elfInspector->isValid()) {
    std::vector<SymbolEntry> syms;
    syms.reserve(m_state.debug.elfInspector->symbols().size());
    for (const auto& s : m_state.debug.elfInspector->symbols()) {
      syms.push_back({s.name, s.address, static_cast<uint32_t>(s.size)});
    }
    m_state.chrome.symbolsDockWidget->setSymbols(syms);
    std::vector<StringEntry> strs;
    strs.reserve(m_state.debug.elfInspector->strings().size());
    for (const auto& str : m_state.debug.elfInspector->strings()) {
      strs.push_back({str.address, str.section, str.value});
    }
    m_state.chrome.symbolsDockWidget->setStrings(strs);
  }
  m_state.chrome.symbolsDockWidget->reloadStyle();
  return m_state.chrome.symbolsDockWidget;
}

HierarchyExplorerWidget* MainWindowLazyRegistry::ensureHierarchyExplorerWidget() {
  if (!m_state.chrome.hierarchyExplorerWidget) {
    m_state.chrome.hierarchyDock = new QDockWidget(MainWindow::tr("Hierarchy"), &m_mw);
    m_state.chrome.hierarchyDock->setObjectName(QStringLiteral("HierarchyDock"));
    m_state.chrome.hierarchyExplorerWidget = new HierarchyExplorerWidget(m_state.chrome.hierarchyDock);
    m_state.chrome.hierarchyDock->setWidget(m_state.chrome.hierarchyExplorerWidget);
    m_mw.setupDockTitleBar(m_state.chrome.hierarchyDock, QStringLiteral("HIERARCHY"));
    m_state.zen.dockHomeSlots.insert(m_state.chrome.hierarchyDock, {nullptr, -1, Qt::RightDockWidgetArea});
    m_mw.registerManagedSidebarDock(m_state.chrome.hierarchyDock, QStringLiteral("lsp.hierarchy"),
                                    MainWindow::tr("Hierarchy"));
    if (auto* symbolsDock = m_mw.findChild<QDockWidget*>(QStringLiteral("SymbolsDock"))) {
      m_mw.tabifyDockWidget(symbolsDock, m_state.chrome.hierarchyDock);
    } else {
      m_mw.addDockWidget(Qt::RightDockWidgetArea, m_state.chrome.hierarchyDock);
    }
    QObject::connect(m_state.chrome.hierarchyExplorerWidget, &HierarchyExplorerWidget::locationPreviewRequested,
                     &m_mw, [this](const QString& filePath, int lineOneBased, int colZeroBased) {
                       if (m_state.chrome.editorTabManager) {
                         m_state.chrome.editorTabManager->navigateToLocation(filePath, lineOneBased, colZeroBased);
                       }
                     });
    QObject::connect(m_state.chrome.hierarchyExplorerWidget, &HierarchyExplorerWidget::locationJumpRequested, &m_mw,
                     [this](const QString& filePath, int lineOneBased, int colZeroBased) {
                       if (m_state.chrome.editorTabManager) {
                         m_state.chrome.editorTabManager->navigateToLocation(filePath, lineOneBased, colZeroBased);
                       }
                     });
  }
  if (m_state.chrome.hierarchyDock) {
    m_state.chrome.hierarchyDock->show();
    m_state.chrome.hierarchyDock->raise();
  }
  return m_state.chrome.hierarchyExplorerWidget;
}

ReferencesResultsWidget* MainWindowLazyRegistry::ensureReferencesResultsWidget() {
  if (!m_state.chrome.referencesResultsWidget) {
    m_state.chrome.referencesResultsWidget =
        new ReferencesResultsWidget(m_state.chrome.bottomTabs ? static_cast<QWidget*>(m_state.chrome.bottomTabs)
                                                              : static_cast<QWidget*>(&m_mw));
    m_state.chrome.referencesResultsWidget->setObjectName(QStringLiteral("ReferencesResultsWidget"));
    if (m_state.chrome.bottomTabs) {
      m_state.chrome.bottomTabs->addTab(m_state.chrome.referencesResultsWidget,
                                        MainWindow::tr("References"));
      if (m_state.chrome.gitPaneLayoutController &&
          !m_state.chrome.gitPaneLayoutController->hasRegisteredPane(QStringLiteral("search.references"))) {
        auto* host = new DetachablePaneHost(QStringLiteral("search.references"), MainWindow::tr("References"),
                                            m_state.chrome.referencesResultsWidget, &m_mw);
        host->setPreferredFloatingSize(QSize(820, 520));
        host->setHomeTabMetadata(QStringLiteral("ReferencesResultsWidget"), QStringLiteral("Build"));
        host->attachToTabSlot(m_state.chrome.bottomTabs, MainWindow::tr("References"), PaneDockArea::Bottom);
        QObject::connect(host, &DetachablePaneHost::locationChanged, &m_mw,
                         [this](const QString&, PaneDockArea) {
                           m_mw.syncBottomTabsCornerControls();
                           m_mw.syncViewMenuCheckStates();
                         });
        m_state.chrome.gitPaneLayoutController->registerPane(host);
      }
      bindMaterializedBottomTabHost(m_state.chrome.referencesResultsWidget);
    }
    QObject::connect(m_state.chrome.referencesResultsWidget,
                     &ReferencesResultsWidget::referenceActivated, &m_mw,
                     [this](const QString& filePath, int lineOneBased, int colZeroBased, int) {
                       if (m_state.chrome.editorTabManager) {
                         m_state.chrome.editorTabManager->navigateToLocation(
                             filePath, lineOneBased, colZeroBased);
                       }
                     });
    QObject::connect(m_state.chrome.referencesResultsWidget,
                     &ReferencesResultsWidget::statusMessageRequested, &m_mw,
                     [this](const QString& message, int timeoutMs) {
                       if (m_mw.statusBar()) m_mw.statusBar()->showMessage(message, timeoutMs);
                     });
  }
  if (m_state.chrome.bottomTabs &&
      m_state.chrome.bottomTabs->indexOf(m_state.chrome.referencesResultsWidget) >= 0) {
    m_mw.activateBottomTab(m_state.chrome.referencesResultsWidget);
  }
  return m_state.chrome.referencesResultsWidget;
}

// ---------------------------------------------------------------------------
// Lazy Central DisassemblyView Factory
// ---------------------------------------------------------------------------

DisassemblyView* MainWindowLazyRegistry::ensureDisassemblyView() {
  if (m_state.chrome.disassemblyView) return m_state.chrome.disassemblyView;
  auto* masterHorizontalSplitter = m_mw.findChild<QSplitter*>(QStringLiteral("MasterHorizontalSplitter"));
  // Construct with MainWindow as temporary parent so QSplitter::replaceWidget() reparents cleanly.
  m_state.chrome.disassemblyView = new DisassemblyView(&m_mw);
  m_state.chrome.disassemblyView->setMinimumWidth(120);
  m_state.chrome.disassemblyView->setMaximumWidth(QWIDGETSIZE_MAX);
  m_state.chrome.disassemblyView->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  m_state.chrome.disassemblyView->setContentsMargins(0, 0, 0, 0);

  QObject::connect(m_state.chrome.disassemblyView, &DisassemblyView::closeRequested, &m_mw, [this]() {
    if (m_state.zen.disassemblySplitPinned) {
      m_mw.setDisassemblySplitVisible(false);
    } else if (m_state.zen.workspacePerspective == WorkspacePerspective::Binary) {
      m_mw.setWorkspacePerspective(WorkspacePerspective::Source);
    } else {
      m_mw.setDisassemblySplitVisible(false);
    }
  });
  QObject::connect(m_state.chrome.disassemblyView, &DisassemblyView::patchesChanged, &m_mw, [this](bool hasPatches) {
    if (m_state.chrome.revertAllPatchesAction) m_state.chrome.revertAllPatchesAction->setEnabled(hasPatches);
  });
  QObject::connect(m_state.chrome.disassemblyView, &DisassemblyView::addressSelected, &m_mw, [this](uint64_t addr) {
    m_mw.seekToAddressOrExpression(QStringLiteral("0x%1").arg(addr, 8, 16, QChar('0')));
    QString targetFile;
    int targetLine = -1;
    if (m_state.debug.elfInspector && m_state.debug.elfInspector->isValid()) {
      const auto loc = m_state.debug.elfInspector->addressToSourceLocation(addr);
      if (loc.isValid()) {
        targetFile = loc.filePath;
        targetLine = loc.line;
      }
    }
    if (targetLine <= 0) targetLine = m_mw.addressToSourceLine(addr);
    if (targetLine <= 0) return;
    if (!targetFile.isEmpty() && m_state.chrome.editorTabManager) {
      QList<SourceCodeView*> matches = m_state.chrome.editorTabManager->viewsForFile(targetFile);
      if (matches.isEmpty()) {
        const QString targetBase = QFileInfo(targetFile).fileName();
        for (SourceCodeView* sv : m_state.chrome.editorTabManager->openViews()) {
          if (sv && !targetBase.isEmpty() &&
              QFileInfo(sv->currentFile()).fileName().compare(targetBase, Qt::CaseInsensitive) == 0) {
            matches.append(sv);
          }
        }
      }
      if (!matches.isEmpty()) {
        auto* priTabs = m_state.chrome.editorTabManager->primaryTabWidget();
        auto* secTabs = m_state.chrome.editorTabManager->secondaryTabWidget();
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
          const bool preferSecondary =
              (m_state.chrome.editorTabManager->focusedPane() == EditorTabManager::SplitPane::Secondary);
          for (SourceCodeView* sv : matches) {
            if (!sv) continue;
            if (preferSecondary && secTabs && secTabs->indexOf(sv) >= 0) {
              preferred = sv;
              break;
            }
            if (!preferSecondary && priTabs && priTabs->indexOf(sv) >= 0) {
              preferred = sv;
              break;
            }
          }
          if (preferred) {
            if (priTabs && priTabs->indexOf(preferred) >= 0) {
              priTabs->setCurrentWidget(preferred);
            } else if (secTabs && secTabs->indexOf(preferred) >= 0) {
              secTabs->setCurrentWidget(preferred);
            }
          }
        }
        for (SourceCodeView* sv : matches) {
          if (sv) sv->highlightExecutionLine(targetLine);
        }
        return;
      }
      if (QFileInfo::exists(targetFile)) {
        SourceCodeView* opened =
            (m_state.chrome.editorTabManager->focusedPane() == EditorTabManager::SplitPane::Secondary)
                ? m_state.chrome.editorTabManager->openFileInSplit(targetFile,
                                                                   m_state.chrome.editorTabManager->splitOrientation())
                : m_state.chrome.editorTabManager->openFile(targetFile);
        if (opened) opened->highlightExecutionLine(targetLine);
        return;
      }
    }
    if (SourceCodeView* srcView = m_mw.sourceCodeView()) srcView->highlightExecutionLine(targetLine);
  });
  QObject::connect(m_state.chrome.disassemblyView, &DisassemblyView::instructionPatched, &m_mw,
                   [this](uint64_t addr, const QByteArray& bytes) {
                     if (m_state.debug.elfInspector && m_state.debug.elfInspector->isValid()) {
                       if (!m_state.debug.savedInstBytes.contains(addr)) {
                         m_state.debug.savedInstBytes.insert(
                             addr, m_state.debug.elfInspector->readVirtualMemory(addr, bytes.size()));
                       }
                       m_state.debug.elfInspector->writeVirtualMemory(addr, bytes);
                     }
                     if (m_state.debug.coordinator &&
                         (m_state.debug.debugSessionActive || m_state.debug.coordinator->processCount() > 0)) {
                       const int rk = m_mw.activeSteppingRank();
                       m_state.debug.patchedRanks.insert(rk);
                       m_state.debug.coordinator->writeMemory(rk, addr, bytes);
                     }
                   });
  QObject::connect(m_state.chrome.disassemblyView, &DisassemblyView::patchesReverted, &m_mw, [this]() {
    for (auto it = m_state.debug.savedInstBytes.cbegin(); it != m_state.debug.savedInstBytes.cend(); ++it) {
      if (it.value().isEmpty()) continue;
      if (m_state.debug.elfInspector && m_state.debug.elfInspector->isValid()) {
        m_state.debug.elfInspector->writeVirtualMemory(it.key(), it.value());
      }
      if (m_state.debug.coordinator &&
          (m_state.debug.debugSessionActive || m_state.debug.coordinator->processCount() > 0)) {
        if (m_state.debug.patchedRanks.isEmpty()) {
          m_state.debug.coordinator->writeMemory(m_mw.activeSteppingRank(), it.key(), it.value());
        } else {
          for (int rk : m_state.debug.patchedRanks) {
            m_state.debug.coordinator->writeMemory(rk, it.key(), it.value());
          }
        }
      }
    }
    m_state.debug.savedInstBytes.clear();
    m_state.debug.patchedRanks.clear();
  });
  QObject::connect(m_state.chrome.disassemblyView, &DisassemblyView::documentationRequested, &m_mw,
                   &MainWindow::lookupSymbolDocumentation);
  QObject::connect(m_state.chrome.disassemblyView, &DisassemblyView::seekInMemoryViewRequested, &m_mw,
                   [this](uint64_t addr) {
                     m_mw.selectBottomToolGroup(QStringLiteral("Debug"));
                     if (MemView* mv = ensureMemView()) {
                       if (m_state.chrome.bottomTabs) m_state.chrome.bottomTabs->setCurrentWidget(mv);
                     }
                     m_mw.seekToAddressOrExpression(QStringLiteral("0x%1").arg(addr, 8, 16, QLatin1Char('0')));
                   });
  QObject::connect(m_state.chrome.disassemblyView, &DisassemblyView::sendToCalculatorRequested, &m_mw,
                   &MainWindow::openProgrammerCalculatorWithText, Qt::UniqueConnection);
  m_state.chrome.disassemblyView->setProperty("gl_exec_wired", true);
  QObject::connect(m_state.chrome.disassemblyView, &DisassemblyView::addressBreakpointToggled, &m_mw,
                   &MainWindow::onDisassemblyAddressBreakpointToggled, Qt::UniqueConnection);
  QObject::connect(m_state.chrome.disassemblyView, &DisassemblyView::stepInstructionRequested, &m_mw,
                   &MainWindow::stepInstructionWorkflow);
  QObject::connect(m_state.chrome.disassemblyView, &DisassemblyView::nextInstructionRequested, &m_mw,
                   &MainWindow::nextInstructionWorkflow);
  QObject::connect(m_state.chrome.disassemblyView, &DisassemblyView::runToAddressRequested, &m_mw,
                   &MainWindow::runToAddressWorkflow);
  QObject::connect(m_state.chrome.disassemblyView, &DisassemblyView::jumpToAddressRequested, &m_mw,
                   [this](uint64_t a) { m_mw.jumpToAddressWorkflow(a); });

  QSet<uint64_t> initialBpAddrs = m_state.debug.addressBreakpoints;
  for (auto it = m_state.debug.resolvedBpAddrByLoc.cbegin();
       it != m_state.debug.resolvedBpAddrByLoc.cend(); ++it) {
    if (it.value() != 0ULL) initialBpAddrs.insert(it.value());
  }
  if (!initialBpAddrs.isEmpty()) {
    m_state.chrome.disassemblyView->setBreakpointAddresses(initialBpAddrs);
  }
  if (!m_state.debug.latestStates.empty()) {
    QHash<int, uint64_t> rankPcs;
    for (const auto& [rk, st] : m_state.debug.latestStates) {
      const QString pcTok = st.registers.value(16).section(QLatin1Char(' '), 0, 0);
      bool ok = false;
      const uint64_t pcVal =
          pcTok.mid(pcTok.startsWith(QLatin1String("0x"), Qt::CaseInsensitive) ? 2 : 0).toULongLong(&ok, 16);
      if (ok && pcVal != 0ULL) rankPcs.insert(rk, pcVal);
    }
    if (!rankPcs.isEmpty()) {
      m_state.chrome.disassemblyView->setRankAddresses(rankPcs);
      if (const uint64_t focusPc = rankPcs.value(m_state.debug.focusedRank, 0ULL); focusPc != 0ULL) {
        m_state.chrome.disassemblyView->setActiveSteppingRank(m_state.debug.focusedRank, focusPc);
      }
    }
  }
  m_mw.refreshDisassemblyForFocusedRankIfNeeded();
  {
    const bool active = m_state.debug.debugSessionActive ||
                        (m_state.debug.coordinator && m_state.debug.coordinator->processCount() > 0);
    if (auto* stepiBtn =
            m_state.chrome.disassemblyView->findChild<QPushButton*>(QStringLiteral("disasmStepiBtn"))) {
      stepiBtn->setEnabled(active);
    }
    if (auto* nextiBtn =
            m_state.chrome.disassemblyView->findChild<QPushButton*>(QStringLiteral("disasmNextiBtn"))) {
      nextiBtn->setEnabled(active);
    }
  }

  if (masterHorizontalSplitter) {
    const int phIdx = m_state.zen.disassemblyPlaceholder
                          ? masterHorizontalSplitter->indexOf(m_state.zen.disassemblyPlaceholder)
                          : -1;
    if (phIdx >= 0) {
      QWidget* oldPh = masterHorizontalSplitter->replaceWidget(phIdx, m_state.chrome.disassemblyView);
      if (oldPh) oldPh->deleteLater();
      m_state.zen.disassemblyPlaceholder = nullptr;
    } else {
      masterHorizontalSplitter->addWidget(m_state.chrome.disassemblyView);
    }
    masterHorizontalSplitter->setStretchFactor(0, 45);
    masterHorizontalSplitter->setStretchFactor(1, 55);
  }
  if (m_state.chrome.editorTabManager) {
    m_state.chrome.editorTabManager->installEventFilter(
        new LazySourceEditorVisibilitySync(m_state.chrome.editorTabManager, m_state.chrome.disassemblyView));
    m_state.chrome.disassemblyView->setSourceEditorActive(!m_state.chrome.editorTabManager->isHidden());
  }
  if (m_state.zen.editorViewMode == EditorViewMode::SourceOnly && !m_state.zen.disassemblySplitPinned) {
    m_state.chrome.disassemblyView->setMinimumWidth(0);
    m_state.chrome.disassemblyView->hide();
  }
  m_state.chrome.disassemblyView->reloadStyle();
  return m_state.chrome.disassemblyView;
}

}  // namespace gridlock::ui
