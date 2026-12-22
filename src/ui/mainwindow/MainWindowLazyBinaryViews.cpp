/**
 * @file MainWindowLazyBinaryViews.cpp
 * @brief On-demand materialization factories for binary, disassembly, register, symbol, and hierarchy views.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"

#include <QDockWidget>
#include <QFileInfo>
#include <QPointer>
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
#include "../docks/SymbolsDockWidget.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/memory/RegisterView.hpp"
#include "../widgets/ExpressionEvaluatorWidget.hpp"
#include "../widgets/LazyWidgetHost.hpp"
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

RegisterView* MainWindow::ensureRegisterView() {
  if (m_state->chrome.registerView) return m_state->chrome.registerView;
  if (auto host = m_state->zen.lazyDockHosts.value(QStringLiteral("RegisterViewDock"))) {
    (void)host->ensureMaterialized();
  }
  return m_state->chrome.registerView;
}

QWidget* MainWindow::buildLazyRegisterView() {
  if (m_state->chrome.registerView) return m_state->chrome.registerView;
  m_state->chrome.registerView = new RegisterView(this);
  m_state->chrome.registerView->setObjectName(QStringLiteral("RegisterViewWidget"));
  {
    const auto ds = core::ConfigManager::instance().debuggerSettings();
    uint32_t initMask = core::analyzers::kFpTrapNone;
    if (ds.trapFpe) {
      if (ds.trapFpInvalid) initMask |= core::analyzers::kFpTrapInvalid;
      if (ds.trapFpDivByZero) initMask |= core::analyzers::kFpTrapDivByZero;
      if (ds.trapFpOverflow) initMask |= core::analyzers::kFpTrapOverflow;
      if (ds.trapFpUnderflow) initMask |= core::analyzers::kFpTrapUnderflow;
    }
    m_state->chrome.registerView->setFpTrapMask(initMask, false);
  }
  connect(m_state->chrome.registerView, &RegisterView::fpTrapMaskChanged, this,
          [this](int rankId, uint32_t trapMask) {
            if (!m_state->debug.coordinator) return;
            if (trapMask != core::analyzers::kFpTrapNone) {
              m_state->debug.coordinator->setSignalDisposition(QStringLiteral("SIGFPE"),
                                                  SignalDispositionFlag::StopAndPrint);
            }
            const auto arch = m_state->chrome.registerView ? m_state->chrome.registerView->effectiveArchitecture()
                                             : core::hpc::CpuArch::X86_64;
            const QStringList cmds =
                core::analyzers::FloatingPointDiagnostics::buildGdbTrapCommands(trapMask, arch);
            const int targetRank = (std::max)(0, rankId);
            for (const QString& cmd : cmds) {
              m_state->debug.coordinator->sendDebuggerCommand(targetRank, cmd);
            }
            if (statusBar()) {
              statusBar()->showMessage(
                  tr("FP Traps (Rank %1): %2")
                      .arg(targetRank)
                      .arg(core::analyzers::FloatingPointDiagnostics::formatTrapMaskSummary(trapMask)),
                  3500);
            }
          });
  connect(m_state->chrome.registerView, &RegisterView::addressActivated, this,
          [this](uint64_t addr) { seekToAddressOrExpression(QStringLiteral("0x%1").arg(addr, 8, 16, QChar('0'))); });
  connect(m_state->chrome.registerView, &RegisterView::openMemoryAtAddressRequested, this, [this](uint64_t addr) {
    const QString hex = QStringLiteral("0x%1").arg(addr, 0, 16);
    seekToAddressOrExpression(hex);
    if (MemView* mv = ensureMemView()) {
      activateBottomTab(mv);
      mv->setFocus();
    }
  });
  connect(m_state->chrome.registerView, &RegisterView::castRegisterAsTypeRequested, this,
          [this](const QString&, const QString&, const QString& castExpr) {
            if (castExpr.isEmpty()) return;
            if (ExpressionEvaluatorWidget* ev = ensureExpressionEvaluatorWidget()) {
              ev->setExpression(castExpr);
              activateBottomTab(ev);
            }
            if (m_state->chrome.differentialGrid) {
              m_state->chrome.differentialGrid->addVariableColumn(castExpr);
              emit m_state->chrome.differentialGrid->watchVariableAdded(castExpr);
            }
            if (m_state->debug.coordinator) {
              m_state->debug.coordinator->evaluateExpression(m_state->debug.focusedRank, castExpr);
            }
          });
  connect(m_state->chrome.registerView, &RegisterView::openTypedMemoryAtAddressRequested, this,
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
            if (m_state->debug.coordinator) m_state->debug.coordinator->setDataWatchpoint(expr, mode, (std::max)(0, rankId));
            if (statusBar()) {
              statusBar()->showMessage(
                  tr("Hardware watchpoint (%1) set on %2 (Rank %3)")
                      .arg(accessMode, expr)
                      .arg((std::max)(0, rankId)),
                  4500);
            }
          });
  connect(m_state->chrome.registerView, &RegisterView::sendToCalculatorRequested, this,
          &MainWindow::openProgrammerCalculatorWithText, Qt::UniqueConnection);
  m_state->chrome.registerView->setProperty("gl_reg_edit_bound", true);
  m_state->chrome.registerView->setFocusedRank(m_state->debug.focusedRank);
  connect(m_state->chrome.registerView, &RegisterView::registerEditRequested, this,
          [this](int rankId, const QString& regName, const QString& newVal) {
            if (m_state->debug.coordinator) m_state->debug.coordinator->writeRegisterValue(rankId >= 0 ? rankId : m_state->debug.focusedRank, regName, newVal);
          });

  if (m_state->debug.elfInspector && m_state->debug.elfInspector->isValid()) {
    m_state->chrome.registerView->setTargetElfMachine(m_state->debug.elfInspector->elfMachine());
  }
  if (const auto it = m_state->debug.latestStates.find(m_state->debug.focusedRank); it != m_state->debug.latestStates.end() && !it->second.registers.isEmpty()) {
    m_state->chrome.registerView->updateRegisters(it->second);
  }
  return m_state->chrome.registerView;
}

SymbolsDockWidget* MainWindow::ensureSymbolsDockWidget() {
  if (m_state->chrome.symbolsDockWidget) return m_state->chrome.symbolsDockWidget;
  if (auto host = m_state->zen.lazyDockHosts.value(QStringLiteral("SymbolsDock"))) {
    (void)host->ensureMaterialized();
  }
  return m_state->chrome.symbolsDockWidget;
}

QWidget* MainWindow::buildLazySymbolsDockWidget() {
  if (m_state->chrome.symbolsDockWidget) return m_state->chrome.symbolsDockWidget;
  m_state->chrome.symbolsDockWidget = new SymbolsDockWidget(this);
  connect(m_state->chrome.symbolsDockWidget, &SymbolsDockWidget::symbolEntryActivated, this,
          [this](uint64_t address, const QString&, bool isStringEntry) {
            bool isData = isStringEntry;
            if (!isData && m_state->debug.elfInspector && m_state->debug.elfInspector->isValid()) {
              for (const auto& sym : m_state->debug.elfInspector->symbols()) {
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
  if (m_state->debug.elfInspector && m_state->debug.elfInspector->isValid()) {
    std::vector<SymbolEntry> syms;
    syms.reserve(m_state->debug.elfInspector->symbols().size());
    for (const auto& s : m_state->debug.elfInspector->symbols()) {
      syms.push_back({s.name, s.address, static_cast<uint32_t>(s.size)});
    }
    m_state->chrome.symbolsDockWidget->setSymbols(syms);
    std::vector<StringEntry> strs;
    strs.reserve(m_state->debug.elfInspector->strings().size());
    for (const auto& str : m_state->debug.elfInspector->strings()) {
      strs.push_back({str.address, str.section, str.value});
    }
    m_state->chrome.symbolsDockWidget->setStrings(strs);
  }
  m_state->chrome.symbolsDockWidget->reloadStyle();
  return m_state->chrome.symbolsDockWidget;
}

HierarchyExplorerWidget* MainWindow::ensureHierarchyExplorerWidget() {
  if (!m_state->chrome.hierarchyExplorerWidget) {
    m_state->chrome.hierarchyDock = new QDockWidget(tr("Hierarchy"), this);
    m_state->chrome.hierarchyDock->setObjectName(QStringLiteral("HierarchyDock"));
    m_state->chrome.hierarchyExplorerWidget = new HierarchyExplorerWidget(m_state->chrome.hierarchyDock);
    m_state->chrome.hierarchyDock->setWidget(m_state->chrome.hierarchyExplorerWidget);
    setupDockTitleBar(m_state->chrome.hierarchyDock, QStringLiteral("HIERARCHY"));
    m_state->zen.dockHomeSlots.insert(m_state->chrome.hierarchyDock, {nullptr, -1, Qt::RightDockWidgetArea});
    registerManagedSidebarDock(m_state->chrome.hierarchyDock, QStringLiteral("lsp.hierarchy"), tr("Hierarchy"));
    if (auto* symbolsDock = findChild<QDockWidget*>(QStringLiteral("SymbolsDock"))) {
      tabifyDockWidget(symbolsDock, m_state->chrome.hierarchyDock);
    } else {
      addDockWidget(Qt::RightDockWidgetArea, m_state->chrome.hierarchyDock);
    }
    connect(m_state->chrome.hierarchyExplorerWidget, &HierarchyExplorerWidget::locationPreviewRequested, this,
            [this](const QString& filePath, int lineOneBased, int colZeroBased) {
              if (m_state->chrome.editorTabManager) {
                m_state->chrome.editorTabManager->navigateToLocation(filePath, lineOneBased, colZeroBased);
              }
            });
    connect(m_state->chrome.hierarchyExplorerWidget, &HierarchyExplorerWidget::locationJumpRequested, this,
            [this](const QString& filePath, int lineOneBased, int colZeroBased) {
              if (m_state->chrome.editorTabManager) {
                m_state->chrome.editorTabManager->navigateToLocation(filePath, lineOneBased, colZeroBased);
              }
            });
  }
  if (m_state->chrome.hierarchyDock) {
    m_state->chrome.hierarchyDock->show();
    m_state->chrome.hierarchyDock->raise();
  }
  return m_state->chrome.hierarchyExplorerWidget;
}

// ---------------------------------------------------------------------------
// Lazy Central DisassemblyView Factory
// ---------------------------------------------------------------------------

DisassemblyView* MainWindow::ensureDisassemblyView() {
  if (m_state->chrome.disassemblyView) return m_state->chrome.disassemblyView;
  auto* masterHorizontalSplitter = findChild<QSplitter*>(QStringLiteral("MasterHorizontalSplitter"));
  // Construct with MainWindow as temporary parent so QSplitter::replaceWidget() reparents cleanly.
  m_state->chrome.disassemblyView = new DisassemblyView(this);
  m_state->chrome.disassemblyView->setMinimumWidth(120);
  m_state->chrome.disassemblyView->setMaximumWidth(QWIDGETSIZE_MAX);
  m_state->chrome.disassemblyView->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  m_state->chrome.disassemblyView->setContentsMargins(0, 0, 0, 0);

  connect(m_state->chrome.disassemblyView, &DisassemblyView::closeRequested, this, [this]() {
    if (m_state->zen.disassemblySplitPinned) setDisassemblySplitVisible(false);
    else if (m_state->zen.workspacePerspective == WorkspacePerspective::Binary) setWorkspacePerspective(WorkspacePerspective::Source);
    else setDisassemblySplitVisible(false);
  });
  connect(m_state->chrome.disassemblyView, &DisassemblyView::patchesChanged, this, [this](bool hasPatches) {
    if (m_state->chrome.revertAllPatchesAction) m_state->chrome.revertAllPatchesAction->setEnabled(hasPatches);
  });
  connect(m_state->chrome.disassemblyView, &DisassemblyView::addressSelected, this, [this](uint64_t addr) {
    seekToAddressOrExpression(QStringLiteral("0x%1").arg(addr, 8, 16, QChar('0')));
    QString targetFile;
    int targetLine = -1;
    if (m_state->debug.elfInspector && m_state->debug.elfInspector->isValid()) {
      const auto loc = m_state->debug.elfInspector->addressToSourceLocation(addr);
      if (loc.isValid()) {
        targetFile = loc.filePath;
        targetLine = loc.line;
      }
    }
    if (targetLine <= 0) targetLine = addressToSourceLine(addr);
    if (targetLine <= 0) return;
    if (!targetFile.isEmpty() && m_state->chrome.editorTabManager) {
      QList<SourceCodeView*> matches = m_state->chrome.editorTabManager->viewsForFile(targetFile);
      if (matches.isEmpty()) {
        const QString targetBase = QFileInfo(targetFile).fileName();
        for (SourceCodeView* sv : m_state->chrome.editorTabManager->openViews()) {
          if (sv && !targetBase.isEmpty() &&
              QFileInfo(sv->currentFile()).fileName().compare(targetBase, Qt::CaseInsensitive) == 0) {
            matches.append(sv);
          }
        }
      }
      if (!matches.isEmpty()) {
        auto* priTabs = m_state->chrome.editorTabManager->primaryTabWidget();
        auto* secTabs = m_state->chrome.editorTabManager->secondaryTabWidget();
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
          const bool preferSecondary = (m_state->chrome.editorTabManager->focusedPane() == EditorTabManager::SplitPane::Secondary);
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
        SourceCodeView* opened = (m_state->chrome.editorTabManager->focusedPane() == EditorTabManager::SplitPane::Secondary)
                                     ? m_state->chrome.editorTabManager->openFileInSplit(targetFile, m_state->chrome.editorTabManager->splitOrientation())
                                     : m_state->chrome.editorTabManager->openFile(targetFile);
        if (opened) opened->highlightExecutionLine(targetLine);
        return;
      }
    }
    if (SourceCodeView* srcView = sourceCodeView()) srcView->highlightExecutionLine(targetLine);
  });
  connect(m_state->chrome.disassemblyView, &DisassemblyView::instructionPatched, this, [this](uint64_t addr, const QByteArray& bytes) {
    if (m_state->debug.elfInspector && m_state->debug.elfInspector->isValid()) {
      if (!m_state->debug.savedInstBytes.contains(addr)) m_state->debug.savedInstBytes.insert(addr, m_state->debug.elfInspector->readVirtualMemory(addr, bytes.size()));
      m_state->debug.elfInspector->writeVirtualMemory(addr, bytes);
    }
    if (m_state->debug.coordinator && (m_state->debug.debugSessionActive || m_state->debug.coordinator->processCount() > 0)) {
      const int rk = activeSteppingRank();
      m_state->debug.patchedRanks.insert(rk);
      m_state->debug.coordinator->writeMemory(rk, addr, bytes);
    }
  });
  connect(m_state->chrome.disassemblyView, &DisassemblyView::patchesReverted, this, [this]() {
    for (auto it = m_state->debug.savedInstBytes.cbegin(); it != m_state->debug.savedInstBytes.cend(); ++it) {
      if (it.value().isEmpty()) continue;
      if (m_state->debug.elfInspector && m_state->debug.elfInspector->isValid()) m_state->debug.elfInspector->writeVirtualMemory(it.key(), it.value());
      if (m_state->debug.coordinator && (m_state->debug.debugSessionActive || m_state->debug.coordinator->processCount() > 0)) {
        if (m_state->debug.patchedRanks.isEmpty()) {
          m_state->debug.coordinator->writeMemory(activeSteppingRank(), it.key(), it.value());
        } else {
          for (int rk : m_state->debug.patchedRanks) m_state->debug.coordinator->writeMemory(rk, it.key(), it.value());
        }
      }
    }
    m_state->debug.savedInstBytes.clear();
    m_state->debug.patchedRanks.clear();
  });
  connect(m_state->chrome.disassemblyView, &DisassemblyView::documentationRequested, this, &MainWindow::lookupSymbolDocumentation);
  connect(m_state->chrome.disassemblyView, &DisassemblyView::seekInMemoryViewRequested, this, [this](uint64_t addr) {
    selectBottomToolGroup(QStringLiteral("Debug"));
    if (MemView* mv = ensureMemView()) {
      if (m_state->chrome.bottomTabs) m_state->chrome.bottomTabs->setCurrentWidget(mv);
    }
    seekToAddressOrExpression(QStringLiteral("0x%1").arg(addr, 8, 16, QLatin1Char('0')));
  });
  connect(m_state->chrome.disassemblyView, &DisassemblyView::sendToCalculatorRequested, this,
          &MainWindow::openProgrammerCalculatorWithText, Qt::UniqueConnection);
  m_state->chrome.disassemblyView->setProperty("gl_exec_wired", true);
  connect(m_state->chrome.disassemblyView, &DisassemblyView::stepInstructionRequested, this, &MainWindow::stepInstructionWorkflow);
  connect(m_state->chrome.disassemblyView, &DisassemblyView::nextInstructionRequested, this, &MainWindow::nextInstructionWorkflow);
  connect(m_state->chrome.disassemblyView, &DisassemblyView::runToAddressRequested, this, &MainWindow::runToAddressWorkflow);
  connect(m_state->chrome.disassemblyView, &DisassemblyView::jumpToAddressRequested, this,
          [this](uint64_t a) { jumpToAddressWorkflow(a); });

  if (masterHorizontalSplitter) {
    const int phIdx = m_state->zen.disassemblyPlaceholder ? masterHorizontalSplitter->indexOf(m_state->zen.disassemblyPlaceholder) : -1;
    if (phIdx >= 0) {
      QWidget* oldPh = masterHorizontalSplitter->replaceWidget(phIdx, m_state->chrome.disassemblyView);
      if (oldPh) oldPh->deleteLater();
      m_state->zen.disassemblyPlaceholder = nullptr;
    } else {
      masterHorizontalSplitter->addWidget(m_state->chrome.disassemblyView);
    }
    masterHorizontalSplitter->setStretchFactor(0, 45);
    masterHorizontalSplitter->setStretchFactor(1, 55);
  }
  if (m_state->chrome.editorTabManager) {
    m_state->chrome.editorTabManager->installEventFilter(new LazySourceEditorVisibilitySync(m_state->chrome.editorTabManager, m_state->chrome.disassemblyView));
    m_state->chrome.disassemblyView->setSourceEditorActive(!m_state->chrome.editorTabManager->isHidden());
  }
  if (m_state->zen.editorViewMode == EditorViewMode::SourceOnly && !m_state->zen.disassemblySplitPinned) {
    m_state->chrome.disassemblyView->setMinimumWidth(0);
    m_state->chrome.disassemblyView->hide();
  }
  m_state->chrome.disassemblyView->reloadStyle();
  return m_state->chrome.disassemblyView;
}

}  // namespace gridlock::ui
