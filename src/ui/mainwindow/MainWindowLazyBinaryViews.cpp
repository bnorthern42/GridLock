/**
 * @file MainWindowLazyBinaryViews.cpp
 * @brief On-demand materialization factories for binary, disassembly, register, symbol, and hierarchy views.
 */

#include "MainWindow.hpp"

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

}  // namespace gridlock::ui
