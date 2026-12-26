/**
 * @file MainWindowCohesion.cpp
 * @brief Workstation UI cohesion harmonizer, F1 symbol documentation lookup, tab snapshotter,
 *        ELF binary target loader, workspace search engine, and deadlock cycle propagator.
 *
 * Implements the two-tier workstation layout normalization across all bottom console
 * tabs, context-sensitive F1 documentation lookup into the Reference Manual tab,
 * offscreen tab PNG snapshot rendering, binary inspection orchestration, and edit actions.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"
#include "MainWindowChromeStyles.hpp"
#include "QtAwesome.h"
#include "../EditorTabManager.hpp"
#include "../views/CodeDiagnosticsPanel.hpp"
#include "../widgets/LazyWidgetHost.hpp"
#include "../docks/ExecutionControlDock.hpp"
#include "../views/memory/MemoryRankDiffCoordinator.hpp"
#include "../views/memory/RegisterView.hpp"
#include "../../core/plugins/loader/PluginManager.hpp"

#include <algorithm>
#include <memory>

#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QFileInfo>
#include <QFrame>
#include <QInputDialog>
#include <QKeySequence>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QShortcut>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableView>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextEdit>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>

#include "../../core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "../../core/hpc/analysis/MpiQueueAnalyzer.hpp"
#include "../../core/hpc/IBackendCoordinator.hpp"
#include "../../core/managers/DocsetManager.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../docks/SymbolsDockWidget.hpp"
#include "../widgets/explorer/SpackManager.hpp"
#include "../../core/models/VariableTreeModel.hpp"
#include "../../core/binary/ElfBinaryInspector.hpp"
#include "../EditorTabManager.hpp"
#include "../widgets/console/GdbConsoleWidget.hpp"
#include "../dialogs/plotter/ArrayPlotDialog.hpp"
#include "../dialogs/debugger/CheckpointDialog.hpp"
#include "../dialogs/graph/PointerGraphDialog.hpp"
#include "../dialogs/debugger/SignalCatchpointDialog.hpp"
#include "../docks/CallStackDockWidget.hpp"
#include "../docks/VariablesDockWidget.hpp"
#include "../utils/FileDialogHelper.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/memory/RegisterView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../widgets/mpi/DifferentialGrid.hpp"
#include "../widgets/ExpressionEvaluatorWidget.hpp"
#include "../widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../widgets/mpi/MpiNetworkLogWidget.hpp"
#include "../widgets/explorer/ProjectExplorerWidget.hpp"
#include "../widgets/ReferenceManualWidget.hpp"
#include <utility>

namespace gridlock::ui {

/** @brief Harmonizes all bottom console tab pages into the unified two-tier workstation layout. */
void MainWindow::harmonizeBottomConsoleTabs() {
    if (!m_state->chrome.bottomTabs) return;

    // 1. Harmonize GdbConsoleWidget outer layout and control bar metrics.
    if (m_state->chrome.gdbConsoleWidget) {
        m_state->chrome.gdbConsoleWidget->setAttribute(Qt::WA_StyledBackground, true);
        m_state->chrome.gdbConsoleWidget->setContentsMargins(0, 0, 0, 0);
        if (QLayout* l = m_state->chrome.gdbConsoleWidget->layout()) { l->setContentsMargins(0, 0, 0, 0); l->setSpacing(0); }
        m_state->chrome.gdbConsoleWidget->reloadStyle();
    }

    // 2. Harmonize SpackManager (HPC Console tab) outer layout and control bar metrics.
    if (m_state->chrome.spackManager) {
        m_state->chrome.spackManager->setAttribute(Qt::WA_StyledBackground, true);
        m_state->chrome.spackManager->setContentsMargins(0, 0, 0, 0);
        if (QLayout* l = m_state->chrome.spackManager->layout()) {
            l->setContentsMargins(0, 0, 0, 0); l->setSpacing(0);
            if (auto* vbox = qobject_cast<QVBoxLayout*>(l)) {
                for (int i = 0; i < vbox->count(); ++i) {
                    if (QLayout* sub = vbox->itemAt(i)->layout()) { sub->setContentsMargins(6, 2, 6, 2); sub->setSpacing(6); }
                }
            }
        }
    }

    // 3. Enforce zero-gutter outer margins and borderless frames on all bottom console tabs.
    for (int i = 0; i < m_state->chrome.bottomTabs->count(); ++i) {
        QWidget* page = m_state->chrome.bottomTabs->widget(i);
        if (!page) continue;
        page->setContentsMargins(0, 0, 0, 0);
        if (QLayout* pl = page->layout()) { pl->setContentsMargins(0, 0, 0, 0); pl->setSpacing(0); }
        for (auto* f : page->findChildren<QFrame*>()) {
            if (qobject_cast<QPlainTextEdit*>(f) || qobject_cast<QTextEdit*>(f) ||
                qobject_cast<QTextBrowser*>(f) || qobject_cast<QListWidget*>(f) ||
                qobject_cast<QTreeView*>(f) || qobject_cast<QTableView*>(f)) f->setFrameShape(QFrame::NoFrame);
        }
    }

    // 4. Context-sensitive F1 shortcut is registered via ShortcutManager::initialize() ("docs.lookup_symbol").

    // 5. Wire cross-pane workflow bridges between Evaluator/Variables -> Watch Expressions and Disassembly -> RefMan.
    auto addPromotedWatch = [this](const QString& expr) {
        const QString trimmed = expr.trimmed();
        if (trimmed.isEmpty() || !m_state->chrome.differentialGrid) return;
        m_state->chrome.differentialGrid->addVariableColumn(trimmed);
        if (m_state->debug.coordinator) m_state->debug.coordinator->registerWatchVariable(trimmed);
    };
    if (m_state->chrome.expressionEvaluatorWidget) connect(m_state->chrome.expressionEvaluatorWidget, &ExpressionEvaluatorWidget::watchExpressionRequested, this, addPromotedWatch);
    if (m_state->chrome.variablesDockWidget) {
        connect(m_state->chrome.variablesDockWidget, &gridlock::VariablesDockWidget::watchExpressionRequested, this, addPromotedWatch);
        connect(m_state->chrome.variablesDockWidget, &gridlock::VariablesDockWidget::openMemoryAtAddressRequested, this,
                [this](uint64_t addr) {
                    if (addr == 0ULL) return;
                    if (MemView* mv = m_state->lazyRegistry->ensureMemView()) {
                        mv->setPinnedWatchAddress(true);
                        (void)mv->seekToAddress(addr);
                        activateBottomTab(mv);
                    }
                });
    }
    if (m_state->chrome.disassemblyView) {
        connect(m_state->chrome.disassemblyView, &DisassemblyView::documentationRequested, this, &MainWindow::lookupSymbolDocumentation);
        connect(m_state->chrome.disassemblyView, &DisassemblyView::seekInMemoryViewRequested, this, [this](uint64_t addr) {
            selectBottomToolGroup(QStringLiteral("Debug"));
            if (m_state->chrome.bottomTabs && m_state->chrome.memView) m_state->chrome.bottomTabs->setCurrentWidget(m_state->chrome.memView);
            seekToAddressOrExpression(QStringLiteral("0x%1").arg(addr, 8, 16, QLatin1Char('0')));
        });
    }

    // 6. Wire bidirectional SourceCodeView::sourceLineSelected -> DisassemblyView seek choreography via bindSourceCodeViewSignals.
    if (m_state->chrome.editorTabManager) {
        for (SourceCodeView* sv : m_state->chrome.editorTabManager->openViews()) bindSourceCodeViewSignals(sv);
        connect(m_state->chrome.editorTabManager, &EditorTabManager::sourceViewCreated, this,
                &MainWindow::bindSourceCodeViewSignals, Qt::UniqueConnection);
        connect(m_state->chrome.editorTabManager, &EditorTabManager::currentChanged, this, [this](int) {
            bindSourceCodeViewSignals(sourceCodeView());
            syncDisassemblyDecompilerVisibility(false);
        });
    } else {
        bindSourceCodeViewSignals(sourceCodeView());
    }

    // 7. Workspace Perspective Switcher buttons (SOURCE | DEBUG | BINARY | MPI) are initialized in setupToolbar().

    // 8. Alt+1/2/3/8 perspective shortcuts and Ctrl+M bottom console maximize toggle are registered in ShortcutManager.

    // 9. Populate the 36px left vertical tool-window icon rail (#bottomToolWindowRail) with 4 linked tool groups.
    if (m_state->chrome.bottomToolRail && !m_state->chrome.bottomToolRail->layout()) {
        const auto pal = core::ThemeManager::activePalette();
        m_state->chrome.bottomToolRail->setStyleSheet(chrome_styles::bottomToolRailStyle(pal));
        auto* railLayout = new QVBoxLayout(m_state->chrome.bottomToolRail);
        railLayout->setContentsMargins(3, 4, 3, 4); railLayout->setSpacing(4);

        struct RailSpec { const char* id; const char* tip; Qt::Key key; };
        static const RailSpec kSpecs[] = {
            {"Build", "Build, Diagnostics & Search: Build, Code Diagnostics, Find in Files & Program Output", Qt::Key_3},
            {"Debug", "Debugger Consoles & Memory: GDB Console, Memory View & Evaluator (Alt+4)", Qt::Key_4},
            {"MPI", "MPI Telemetry: Deadlock Analyzer, Collective Alignment, Message Queues & Network Log (Alt+5)", Qt::Key_5},
            {"Threading", "Threading & OpenMP Inspector: Nested Teams, Barriers, Tasks/DAG, ICV Scopes & CPU/NUMA", Qt::Key_0},
            {"Terminal", "Interactive Shell Terminal (Alt+6)", Qt::Key_6},
            {"Git", "Git Workbench: Notes, Staging & Hunks, Commit Graph, History, Bisect, Worktrees & Branches (Alt+9)", Qt::Key_9},
            {"Docs", "Offline Reference Manual & Package Manager (Alt+7)", Qt::Key_7},
        };
        for (const auto& sp : kSpecs) {
            const QString groupId = QString::fromLatin1(sp.id);
            auto* btn = new QToolButton(m_state->chrome.bottomToolRail);
            btn->setObjectName(QStringLiteral("bottomRailBtn_") + groupId);
            btn->setCheckable(true);
            btn->setCursor(Qt::PointingHandCursor);
            btn->setFocusPolicy(Qt::StrongFocus);
            btn->setIconSize(QSize(16, 16));
            btn->setToolTip(QString::fromLatin1(sp.tip));
            btn->setAccessibleName(groupId == QLatin1String("Git") ? tr("Git") : groupId);
            connect(btn, &QToolButton::clicked, this, [this, groupId]() {
                if (auto* bottomContainer = findChild<QWidget*>(QStringLiteral("bottomDockContainer"))) {
                    bottomContainer->setVisible(true);
                }
                selectBottomToolGroup(groupId);
                syncBottomRailVisibility();
                syncViewMenuCheckStates();
            });
            m_state->chrome.bottomRailButtons.insert(groupId, btn);
            railLayout->addWidget(btn, 0, Qt::AlignHCenter);
        }
        railLayout->addStretch(1);
        refreshBottomRailIcons();
    }

    connect(m_state->chrome.bottomTabs, &QTabWidget::currentChanged, this, [this](int index) {
        if (m_state->zen.syncingBottomToolGroup || index < 0) return;
        const QString grp = bottomToolGroupForTabIndex(index);
        if (!grp.isEmpty() && grp != m_state->zen.activeBottomToolGroup) selectBottomToolGroup(grp);
        syncViewMenuCheckStates();
    });
    selectBottomToolGroup(QStringLiteral("Build"));
    syncBottomRailVisibility();
}

/** @brief Renders 2x HiDPI bottom rail icons using polarity-aware active ThemePalette tokens. */
void MainWindow::refreshBottomRailIcons() {
    if (m_state->chrome.bottomRailButtons.isEmpty()) return;
    const auto pal = core::ThemeManager::activePalette();
    const QColor railBg(pal.headerHex);
    const QColor activeBg(pal.canvasHex);
    auto contrastStroke = [&](const QString& rawHex) -> QColor {
        auto meetsAa = [&](const QColor& c) {
            return core::ThemeManager::ThemePalette::wcagContrastRatio(c, railBg) >= 4.5 &&
                   core::ThemeManager::ThemePalette::wcagContrastRatio(c, activeBg) >= 4.5;
        };
        QColor col(rawHex);
        if (meetsAa(col)) return col;
        const QColor target = pal.isDark ? QColor(0xff, 0xff, 0xff) : QColor(0x00, 0x00, 0x00);
        for (int step = 1; step <= 32; ++step) {
            const double t = static_cast<double>(step) / 32.0;
            const QColor cand = QColor::fromRgbF(
                col.redF() * (1.0 - t) + target.redF() * t,
                col.greenF() * (1.0 - t) + target.greenF() * t,
                col.blueF() * (1.0 - t) + target.blueF() * t);
            if (meetsAa(cand)) return cand;
        }
        return QColor(pal.textHex);
    };
    const QColor buildCol = contrastStroke(pal.accentHex);
    const QColor debugCol = contrastStroke(pal.infoHex);
    const QColor mpiCol = contrastStroke(pal.successHex);
    const QColor threadCol = contrastStroke(pal.isDark ? QStringLiteral("#2dd4bf") : QStringLiteral("#0f766e"));
    const QColor termCol = contrastStroke(pal.warningHex);
    const QColor gitCol = contrastStroke(pal.isDark ? QStringLiteral("#fb923c") : QStringLiteral("#c2410c"));
    const QColor docsCol = contrastStroke(pal.isDark ? QStringLiteral("#c678dd") : QStringLiteral("#7c3aed"));

    // All 5 bottom-rail icons share a unified 11x11 logical optical bounding box (2.5..13.5) and 1.5px stroke.
    auto makeRailIcon = [&](int kind) -> QIcon {
        QPixmap px(32, 32);
        px.setDevicePixelRatio(2.0);
        px.fill(Qt::transparent);
        QPainter p(&px);
        p.setRenderHint(QPainter::Antialiasing, true);
        QPen pen(QColor(pal.textHex), 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        if (kind == 0) {
            pen.setColor(debugCol); p.setPen(pen); p.drawEllipse(QRectF(3.5, 3.5, 9.0, 9.0));
            p.drawLine(QPointF(8.0, 2.5), QPointF(8.0, 4.2)); p.drawLine(QPointF(8.0, 11.8), QPointF(8.0, 13.5));
            p.setBrush(debugCol); p.drawEllipse(QPointF(8.0, 8.0), 1.4, 1.4);
        } else if (kind == 1) {
            pen.setColor(mpiCol); p.setPen(pen);
            p.drawLine(QPointF(8.0, 4.2), QPointF(4.0, 11.8));
            p.drawLine(QPointF(8.0, 4.2), QPointF(12.0, 11.8));
            p.drawLine(QPointF(4.0, 11.8), QPointF(12.0, 11.8));
            p.setBrush(railBg);
            p.drawEllipse(QPointF(8.0, 4.2), 1.9, 1.9);
            p.drawEllipse(QPointF(4.0, 11.8), 1.9, 1.9);
            p.drawEllipse(QPointF(12.0, 11.8), 1.9, 1.9);
        } else if (kind == 4) {
            // Parallel fork-join threads icon for Threading / OpenMP (2.5..13.5 optical bounds)
            pen.setColor(threadCol); p.setPen(pen);
            p.drawLine(QPointF(2.5, 8.0), QPointF(5.2, 8.0));
            p.drawLine(QPointF(5.2, 3.6), QPointF(5.2, 12.4));
            p.drawLine(QPointF(5.2, 3.6), QPointF(10.8, 3.6));
            p.drawLine(QPointF(5.2, 8.0), QPointF(10.8, 8.0));
            p.drawLine(QPointF(5.2, 12.4), QPointF(10.8, 12.4));
            p.drawLine(QPointF(10.8, 3.6), QPointF(10.8, 12.4));
            p.drawLine(QPointF(10.8, 8.0), QPointF(13.5, 8.0));
        } else if (kind == 2) {
            pen.setColor(termCol); p.setPen(pen);
            p.drawLine(QPointF(3.0, 4.6), QPointF(7.2, 8.0));
            p.drawLine(QPointF(7.2, 8.0), QPointF(3.0, 11.4));
            p.drawLine(QPointF(8.8, 11.4), QPointF(13.2, 11.4));
        } else {
            pen.setColor(docsCol); p.setPen(pen);
            p.drawRoundedRect(QRectF(2.5, 3.0, 11.0, 10.0), 1.5, 1.5);
            p.drawLine(QPointF(8.0, 3.2), QPointF(8.0, 12.8));
        }
        return QIcon(px);
    };

    if (QToolButton* buildBtn = m_state->chrome.bottomRailButtons.value(QStringLiteral("Build"))) {
        buildBtn->setIcon(core::ThemeManager::faIcon(fa::fa_solid, fa::fa_hammer, buildCol));
        buildBtn->setIconSize(QSize(15, 15));
    }
    if (QToolButton* gitBtn = m_state->chrome.bottomRailButtons.value(QStringLiteral("Git"))) {
        gitBtn->setIcon(core::ThemeManager::faIcon(fa::fa_solid, fa::fa_code_branch, gitCol));
        gitBtn->setIconSize(QSize(15, 15));
    }
    static const std::pair<QLatin1StringView, int> kGroups[] = {
        {QLatin1StringView("Debug"), 0},
        {QLatin1StringView("MPI"), 1},
        {QLatin1StringView("Threading"), 4},
        {QLatin1StringView("Terminal"), 2},
        {QLatin1StringView("Docs"), 3},
    };
    for (const auto& [id, kind] : kGroups) {
        if (QToolButton* btn = m_state->chrome.bottomRailButtons.value(QString::fromLatin1(id.data(), id.size()))) {
            btn->setIcon(makeRailIcon(kind));
            btn->setIconSize(QSize(16, 16));
        }
    }
}

/** @brief Resolves symbol documentation (stripping @plt/@got suffixes) and activates Reference Manual. */
bool MainWindow::lookupSymbolDocumentation(const QString& rawSymbol) {
    const QString normalized = gridlock::core::DocsetManager::normalizeSymbolName(rawSymbol);
    if (normalized.isEmpty() || !m_state->chrome.bottomTabs) return false;
    ReferenceManualWidget* ref = m_state->lazyRegistry->ensureReferenceManualWidget();
    if (!ref || !ref->lookupSymbol(normalized)) return false;

    activateBottomTab(ref);
    QCoreApplication::processEvents();
    return true;
}

/** @brief Switches to the specified bottom console tab index and captures a PNG audit snapshot. */
bool MainWindow::captureTabAuditSnapshot(int tabIndex, const QString& outputPath) {
    if (!m_state->chrome.bottomTabs || tabIndex < 0 || tabIndex >= m_state->chrome.bottomTabs->count() || outputPath.trimmed().isEmpty()) {
        return false;
    }
    if (qEnvironmentVariableIsSet("GRIDLOCK_AUDIT_SNAPSHOTS")) {
        const QList<std::pair<int, QString>> targets = {
            {1, QStringLiteral("/tmp/gridlock_tab_gdb.png")}, {3, QStringLiteral("/tmp/gridlock_tab_mpidiag.png")},
            {5, QStringLiteral("/tmp/gridlock_tab_eval.png")}, {6, QStringLiteral("/tmp/gridlock_tab_refman.png")}};
        for (const auto& tgt : targets) {
            if (tgt.first >= 0 && tgt.first < m_state->chrome.bottomTabs->count()) {
                m_state->chrome.bottomTabs->setCurrentIndex(tgt.first); QCoreApplication::processEvents(); grab().save(tgt.second, "PNG");
            }
        }
    }
    m_state->chrome.bottomTabs->setCurrentIndex(tabIndex);
    QCoreApplication::processEvents();
    const QPixmap pixmap = grab();
    return !pixmap.isNull() && pixmap.save(outputPath, "PNG");
}

void MainWindow::setElfInspector(std::unique_ptr<gridlock::core::ElfBinaryInspector> inspector) {
    if (m_state->debug.queueAnalyzer) m_state->debug.queueAnalyzer->setElfInspector(nullptr);
    if (m_state->chrome.variablesDockWidget) m_state->chrome.variablesDockWidget->setElfInspector(nullptr);
    m_state->debug.elfInspector = std::move(inspector);
    if (m_state->debug.queueAnalyzer) m_state->debug.queueAnalyzer->setElfInspector(m_state->debug.elfInspector.get());
    if (m_state->chrome.variablesDockWidget) m_state->chrome.variablesDockWidget->setElfInspector(m_state->debug.elfInspector.get());
    if (m_state->chrome.registerView) {
        m_state->chrome.registerView->setTargetElfMachine(
            (m_state->debug.elfInspector && m_state->debug.elfInspector->isValid()) ? m_state->debug.elfInspector->elfMachine() : 0);
    }
}

/** @brief Loads a 64-bit ELF binary executable or shared object for static inspection. */
bool MainWindow::loadBinaryTarget(const QString& binaryPath) {
    struct ScopedWaitCursor {
        ScopedWaitCursor() { QApplication::setOverrideCursor(Qt::WaitCursor); }
        ~ScopedWaitCursor() { QApplication::restoreOverrideCursor(); }
    } const waitCursor;
    auto inspector = std::make_unique<gridlock::core::ElfBinaryInspector>();
    if (!inspector->loadFile(binaryPath)) return false;

    const QFileInfo binInfo(binaryPath);
    QString sourceFilter;
    if (QFileInfo::exists(binaryPath + QStringLiteral(".cpp"))) sourceFilter = binInfo.fileName() + QStringLiteral(".cpp");
    else if (QFileInfo::exists(binaryPath + QStringLiteral(".c"))) sourceFilter = binInfo.fileName() + QStringLiteral(".c");
    else if (QFileInfo::exists(binaryPath + QStringLiteral(".s"))) sourceFilter = binInfo.fileName() + QStringLiteral(".s");
    else if (QFileInfo::exists(binaryPath + QStringLiteral(".S"))) sourceFilter = binInfo.fileName() + QStringLiteral(".S");
    else if (QFileInfo::exists(binaryPath + QStringLiteral(".asm"))) sourceFilter = binInfo.fileName() + QStringLiteral(".asm");
    else if (!m_state->debug.currentFile.isEmpty() && QFileInfo(m_state->debug.currentFile).completeBaseName() == binInfo.fileName()) {
        sourceFilter = QFileInfo(m_state->debug.currentFile).fileName();
    }
    inspector->setSourceFileFilter(sourceFilter);
    setElfInspector(std::move(inspector));
    m_state->debug.loadedBinaryPath = binInfo.absoluteFilePath();
    m_state->debug.savedInstBytes.clear();
    m_state->debug.patchedRanks.clear();
    if (m_state->chrome.targetSelector && m_state->debug.loadedBinaryPath != activeTargetBinaryPath()) {
        QSignalBlocker sb(m_state->chrome.targetSelector);
        int existingIdx = -1;
        for (int i = 0; i < m_state->chrome.targetSelector->count(); ++i) {
            if (resolveWorkspacePath(m_state->chrome.targetSelector->itemData(i).toString()) == m_state->debug.loadedBinaryPath) {
                existingIdx = i;
                break;
            }
        }
        if (existingIdx < 0) {
            const int insertAt = (m_state->chrome.targetSelector->count() > 0 &&
                                  m_state->chrome.targetSelector->itemData(m_state->chrome.targetSelector->count() - 1).toString() == QStringLiteral("__open_binary__"))
                                     ? (m_state->chrome.targetSelector->count() - 1)
                                     : m_state->chrome.targetSelector->count();
            m_state->chrome.targetSelector->insertItem(insertAt, binInfo.fileName(), m_state->debug.loadedBinaryPath);
            existingIdx = insertAt;
        }
        m_state->chrome.targetSelector->setCurrentIndex(existingIdx);
        m_state->chrome.targetSelector->setProperty("gl_confirmed_idx", existingIdx);
    }

    uint64_t mainAddr = 0ULL;
    QString mainSymName;
    if (m_state->chrome.symbolsDockWidget) {
        std::vector<SymbolEntry> syms; syms.reserve(m_state->debug.elfInspector->symbols().size());
        for (const auto& s : m_state->debug.elfInspector->symbols()) syms.push_back({s.name, s.address, static_cast<uint32_t>(s.size)});
        m_state->chrome.symbolsDockWidget->setSymbols(syms);
        std::vector<StringEntry> strs; strs.reserve(m_state->debug.elfInspector->strings().size());
        for (const auto& str : m_state->debug.elfInspector->strings()) strs.push_back({str.address, str.section, str.value});
        m_state->chrome.symbolsDockWidget->setStrings(strs);
    }
    for (const auto& s : m_state->debug.elfInspector->symbols()) {
        if (s.isFunction && (s.name == QStringLiteral("main") || s.name == QStringLiteral("sym.main"))) { mainAddr = s.address; mainSymName = s.name; break; }
    }
    (void)m_state->lazyRegistry->ensureDisassemblyView();
    (void)m_state->lazyRegistry->ensureMemView();
    if (m_state->chrome.memView && !m_state->debug.debugSessionActive) m_state->chrome.memView->clear();
    if (mainAddr != 0ULL && !sourceFilter.isEmpty()) {
        const QString disasm = m_state->debug.elfInspector->disassembleSymbol(mainSymName, sourceFilter, &m_state->debug.dwarfLineToAddress, &m_state->debug.dwarfAddressToLine);
        if (m_state->chrome.disassemblyView && !disasm.isEmpty()) m_state->chrome.disassemblyView->updateDisassembly(disasm, m_state->debug.elfInspector->lastDecodedInstructions());
        const bool keepLinear = m_state->chrome.disassemblyView && !m_state->chrome.disassemblyView->isGraphMode() &&
                                !m_state->chrome.disassemblyView->isDecompilerMode() && !m_state->chrome.disassemblyView->isSplitGraphDecompilerMode() &&
                                !m_state->debug.forceDecompilerFallback && m_state->zen.workspacePerspective != WorkspacePerspective::Binary;
        seekToAddressOrExpression(QStringLiteral("0x%1").arg(mainAddr, 8, 16, QChar('0')));
        if (keepLinear && m_state->chrome.disassemblyView) { m_state->debug.showingDecompilerFallback = false; m_state->chrome.disassemblyView->setSplitGraphDecompilerMode(false); m_state->chrome.disassemblyView->setGraphMode(false); }
        rebuildDynamicSourceLineMap();
    } else {
        m_state->debug.dwarfLineToAddress.clear(); m_state->debug.dwarfAddressToLine.clear();
        const uint64_t entry = (mainAddr != 0ULL) ? mainAddr : m_state->debug.elfInspector->entryPoint();
        if (entry != 0ULL) seekToAddressOrExpression(QStringLiteral("0x%1").arg(entry, 0, 16));
    }
    if (m_state->chrome.memView && !m_state->debug.debugSessionActive && m_state->debug.elfInspector->isValid()) m_state->chrome.memView->setSourceModeLabel(QStringLiteral("STATIC ELF (READ-ONLY)"));
    const bool showBinNav = (m_state->zen.workspacePerspective == WorkspacePerspective::Binary) ||
                            (m_state->chrome.disassemblyView && !m_state->chrome.disassemblyView->isHidden());
    if (auto* nt = findChild<QToolBar*>(QStringLiteral("AddressNavToolbar"))) nt->setVisible(showBinNav);
    if (auto* rf = DynamicAddressRibbonFilter::fromNavBar(m_state->chrome.addressNavBar)) rf->updateFromBinaryAndSession(m_state->debug.elfInspector.get(), m_state->debug.debugSessionActive);
    syncDisassemblyDecompilerVisibility(true);
    return true;
}

/** @brief Exports the in-memory patched ELF binary image to disk. */
bool MainWindow::exportPatchedBinary(const QString& outputPath) const {
    return (m_state->debug.elfInspector && m_state->debug.elfInspector->isValid()) ? m_state->debug.elfInspector->savePatchedBinary(outputPath) : false;
}

/** @brief Performs unified multi-domain case-insensitive search across the workspace. */
QVector<MainWindow::WorkspaceSearchResult> MainWindow::searchWorkspace(const QString& query) const {
    QVector<WorkspaceSearchResult> matches;
    const QString q = query.trimmed();
    if (q.isEmpty()) return matches;

    if (m_state->debug.elfInspector && m_state->debug.elfInspector->isValid()) {
        for (const auto& s : m_state->debug.elfInspector->symbols()) {
            if (s.name.contains(q, Qt::CaseInsensitive)) {
                matches.append({QStringLiteral("Symbol"), s.address, s.name, QStringLiteral("Symbol %1 (size %2 bytes)").arg(s.name).arg(s.size)});
            }
        }
        for (const auto& str : m_state->debug.elfInspector->strings()) {
            if (str.value.contains(q, Qt::CaseInsensitive)) {
                matches.append({QStringLiteral("String"), str.address, str.value, QStringLiteral("Section %1: \"%2\"").arg(str.section, str.value)});
            }
        }
    }

    if (m_state->chrome.disassemblyView) {
        const QStringList lines = m_state->chrome.disassemblyView->toPlainText().split('\n');
        for (int i = 0; i < lines.size(); ++i) {
            if (lines[i].contains(q, Qt::CaseInsensitive)) {
                const uint64_t a = m_state->chrome.disassemblyView->addressForLine(i);
                matches.append({QStringLiteral("Disassembly"), a, QStringLiteral("0x%1").arg(a, 8, 16, QChar('0')), lines[i].trimmed()});
            }
        }
        const QString decompilerText = m_state->chrome.disassemblyView->decompiledPseudocode();
        if (!decompilerText.isEmpty()) {
            const QStringList dLines = decompilerText.split('\n');
            for (int i = 0; i < dLines.size(); ++i) {
                if (dLines[i].contains(q, Qt::CaseInsensitive)) {
                    matches.append({QStringLiteral("Decompiler"), m_state->chrome.disassemblyView->decompilerLineToAddress(i + 1), QStringLiteral("Line %1").arg(i + 1), dLines[i].trimmed()});
                }
            }
        }
    }
    return matches;
}

/** @brief Detects wait-for cycle among MPI ranks and highlights deadlocked nodes. */
QVector<int> MainWindow::detectAndHighlightDeadlock(const QHash<int, int>& waitForGraph) {
    QVector<int> cycleNodes;
    QSet<int> inCycle;
    for (auto it = waitForGraph.cbegin(); it != waitForGraph.cend(); ++it) {
        int curr = it.key();
        QVector<int> path;
        QSet<int> visited;
        while (waitForGraph.contains(curr) && !visited.contains(curr)) {
            visited.insert(curr);
            path.append(curr);
            curr = waitForGraph.value(curr);
        }
        if (waitForGraph.contains(curr)) {
            const int cycleStartIdx = path.indexOf(curr);
            for (int i = cycleStartIdx; cycleStartIdx != -1 && i < path.size(); ++i) {
                if (!inCycle.contains(path[i])) {
                    inCycle.insert(path[i]);
                    cycleNodes.append(path[i]);
                }
            }
        }
    }
    std::sort(cycleNodes.begin(), cycleNodes.end());

    if (m_state->chrome.disassemblyView) m_state->chrome.disassemblyView->setDeadlockCycleRanks(cycleNodes);
    if (auto* telemetryLabel = findChild<QLabel*>(QStringLiteral("cutterStatusTelemetry"))) {
        QString txt = telemetryLabel->text();
        if (!cycleNodes.isEmpty() && !txt.contains(QStringLiteral("DEADLOCK"))) {
            txt += QStringLiteral(" | STATUS: DEADLOCK DETECTED");
        }
        telemetryLabel->setText(txt);
    }
    return cycleNodes;
}

/** @brief Dispatches an Edit menu action to the currently focused or active source editor. */
bool MainWindow::triggerEditMenuAction(const QString& actionName) {
    const QString act = actionName.trimmed();
    if (act.isEmpty()) return false;
    if (act.contains(QStringLiteral("Preferences"), Qt::CaseInsensitive)) { openPreferences(); return true; }

    SourceCodeView* srcView = sourceCodeView();
    QWidget* fw = QApplication::focusWidget();
    for (QWidget* p = fw; p; p = p->parentWidget()) {
        if (auto* focusedSv = qobject_cast<SourceCodeView*>(p)) { srcView = focusedSv; break; }
    }
    auto* lineEdit = qobject_cast<QLineEdit*>(fw);
    auto* textEdit = qobject_cast<QTextEdit*>(fw);
    auto* plainEdit = qobject_cast<QPlainTextEdit*>(fw);

    if (act.contains(QStringLiteral("Undo"), Qt::CaseInsensitive)) {
        if (lineEdit) { if (!lineEdit->isReadOnly()) lineEdit->undo(); return true; }
        if (textEdit) { if (!textEdit->isReadOnly()) textEdit->undo(); return true; }
        if (plainEdit) { if (!plainEdit->isReadOnly()) plainEdit->undo(); return true; }
        if (srcView) { srcView->undo(); return true; }
        return false;
    }
    if (act.contains(QStringLiteral("Redo"), Qt::CaseInsensitive)) {
        if (lineEdit) { if (!lineEdit->isReadOnly()) lineEdit->redo(); return true; }
        if (textEdit) { if (!textEdit->isReadOnly()) textEdit->redo(); return true; }
        if (plainEdit) { if (!plainEdit->isReadOnly()) plainEdit->redo(); return true; }
        if (srcView) { srcView->redo(); return true; }
        return false;
    }
    if (act.contains(QStringLiteral("Cut"), Qt::CaseInsensitive)) {
        if (lineEdit) { if (!lineEdit->isReadOnly()) lineEdit->cut(); return true; }
        if (textEdit) { if (!textEdit->isReadOnly()) textEdit->cut(); return true; }
        if (plainEdit) { if (!plainEdit->isReadOnly()) plainEdit->cut(); return true; }
        if (srcView) { srcView->cut(); return true; }
        return false;
    }
    if (act.contains(QStringLiteral("Copy"), Qt::CaseInsensitive)) {
        if (lineEdit) { lineEdit->copy(); return true; }
        if (textEdit) { textEdit->copy(); return true; }
        if (plainEdit) { plainEdit->copy(); return true; }
        if (srcView) { srcView->copy(); return true; }
        return false;
    }
    if (act.contains(QStringLiteral("Paste"), Qt::CaseInsensitive)) {
        if (lineEdit) { if (!lineEdit->isReadOnly()) lineEdit->paste(); return true; }
        if (textEdit) { if (!textEdit->isReadOnly()) textEdit->paste(); return true; }
        if (plainEdit) { if (!plainEdit->isReadOnly()) plainEdit->paste(); return true; }
        if (srcView) { srcView->paste(); return true; }
        return false;
    }
    if (act.contains(QStringLiteral("Select All"), Qt::CaseInsensitive)) {
        if (lineEdit) { lineEdit->selectAll(); return true; }
        if (textEdit) { textEdit->selectAll(); return true; }
        if (plainEdit) { plainEdit->selectAll(); return true; }
        if (srcView) { srcView->selectAll(); return true; }
        return false;
    }
    if (act.contains(QStringLiteral("Comment"), Qt::CaseInsensitive)) { if (!srcView) return false; srcView->toggleLineComment(); return true; }
    if (act.contains(QStringLiteral("Go to Line"), Qt::CaseInsensitive)) {
        if (!srcView) return false;
        const int maxLine = (std::max)(1, srcView->blockCount());
        const int curLine = std::clamp(srcView->currentLineNumber(), 1, maxLine);
        bool ok = false;
        const int targetLine = QInputDialog::getInt(
            this, tr("Go to Line"), tr("Line number (1 - %1):").arg(maxLine),
            curLine, 1, maxLine, 1, &ok);
        if (!ok) return false;
        if (m_state->chrome.editorTabManager &&
            std::abs(targetLine - curLine) > core::editor::CursorJumpHistory::kCoalesceLineRadius) {
            m_state->chrome.editorTabManager->recordCurrentCursorJump();
        }
        srcView->goToLine(targetLine);
        srcView->setFocus();
        return true;
    }
    if (act.contains(QStringLiteral("Go to Address"), Qt::CaseInsensitive) && m_state->chrome.seekBar) {
        if (auto* sbAct = findChild<QAction*>(QStringLiteral("actionToolbarSeekBar"))) sbAct->setVisible(true);
        if (!m_state->chrome.seekBar->isVisible()) m_state->chrome.seekBar->show();
        m_state->chrome.seekBar->setFocus(Qt::ShortcutFocusReason); m_state->chrome.seekBar->selectAll(); return true;
    }
    if (act.contains(QStringLiteral("Find"), Qt::CaseInsensitive)) {
        QWidget* fw = QApplication::focusWidget();
        if (m_state->chrome.gdbConsoleWidget && fw && (fw == m_state->chrome.gdbConsoleWidget || m_state->chrome.gdbConsoleWidget->isAncestorOf(fw))) { m_state->chrome.gdbConsoleWidget->openFindBar(); return true; }
        for (QWidget* p = fw; p; p = p->parentWidget()) if (auto* fsv = qobject_cast<SourceCodeView*>(p)) { fsv->openFindBar(); return true; }
        if (srcView) { srcView->openFindBar(); return true; }
    }
    return false;
}

/** @brief Clears variable, register, call-stack, MPI diagnostics, network log, and memory docks to idle. */
void clearAllInspectionDocks(VariablesDockWidget* varsDock, RegisterView* regView, CallStackDockWidget* csDock,
                             MpiDiagnosticsWidget* mpiDiag, MpiNetworkLogWidget* netLog, MemView* memView,
                             DifferentialGrid* diffGrid) {
    if (varsDock) varsDock->clear();
    if (regView) regView->clearRegisters();
    if (csDock) csDock->clearFrames();
    if (mpiDiag) mpiDiag->clear();
    if (netLog) netLog->clear();
    if (memView) memView->clear();
    if (diffGrid) diffGrid->resetWatchValues(0);
}

/** @brief Disconnects all child docks/dialogs from the active coordinator and stops live ranks synchronously. */
void MainWindow::shutdownActiveSessionSync() {
    m_state->debug.isShuttingDown = true; m_state->debug.isClosing = true;
    if (m_state->chrome.telemetryTimer) m_state->chrome.telemetryTimer->stop();
    if (m_state->chrome.programOutputFlushTimer) m_state->chrome.programOutputFlushTimer->stop();
    if (m_state->debug.deadlockAnalyzer) {
        QObject::disconnect(m_state->debug.deadlockAnalyzer, nullptr, this, nullptr);
        if (m_state->chrome.mpiDiagnosticsWidget) QObject::disconnect(m_state->debug.deadlockAnalyzer, nullptr, m_state->chrome.mpiDiagnosticsWidget, nullptr);
    }
    if (m_state->debug.collectiveAnalyzer) {
        QObject::disconnect(m_state->debug.collectiveAnalyzer, nullptr, this, nullptr);
        if (m_state->debug.pluginManager && m_state->debug.pluginManager->hostBridge()) m_state->debug.pluginManager->hostBridge()->setCollectiveAnalyzer(nullptr);
    }
    if (m_state->debug.coordinator) {
        QObject::disconnect(m_state->debug.tbreakHitConn);
        m_state->debug.tbreakHitConn = {};
        m_state->debug.coordinator->setProperty("gl_inline_eval_bound", false);
        for (QObject* child : {static_cast<QObject*>(this), static_cast<QObject*>(m_state->chrome.variablesDockWidget), static_cast<QObject*>(m_state->chrome.callStackDockWidget),
                               static_cast<QObject*>(m_state->chrome.disassemblyView), static_cast<QObject*>(m_state->chrome.memView), static_cast<QObject*>(m_state->chrome.registerView),
                               static_cast<QObject*>(m_state->chrome.differentialGrid), static_cast<QObject*>(m_state->dialogs.arrayPlotDialog), static_cast<QObject*>(m_state->dialogs.pointerGraphDialog),
                               static_cast<QObject*>(m_state->chrome.gdbConsoleWidget), static_cast<QObject*>(m_state->chrome.expressionEvaluatorWidget),
                               static_cast<QObject*>(m_state->dialogs.signalCatchpointDialog), static_cast<QObject*>(m_state->dialogs.checkpointDialog),
                               static_cast<QObject*>(m_state->chrome.executionControlDock), static_cast<QObject*>(m_state->debug.deadlockAnalyzer),
                               static_cast<QObject*>(m_state->debug.collectiveAnalyzer)}) {
            if (child) { QObject::disconnect(m_state->debug.coordinator, nullptr, child, nullptr); QObject::disconnect(child, nullptr, m_state->debug.coordinator, nullptr); }
        }
        if (m_state->chrome.variablesDockWidget) m_state->chrome.variablesDockWidget->setCoordinator(nullptr);
        if (m_state->chrome.memDiffCoordinator) m_state->chrome.memDiffCoordinator->setBackendCoordinator(nullptr);
        if (m_state->dialogs.arrayPlotDialog) m_state->dialogs.arrayPlotDialog->setCoordinator(nullptr);
        if (m_state->dialogs.pointerGraphDialog) m_state->dialogs.pointerGraphDialog->setCoordinator(nullptr);
        if (m_state->dialogs.signalCatchpointDialog) m_state->dialogs.signalCatchpointDialog->setCoordinator(nullptr);
        if (m_state->dialogs.checkpointDialog) m_state->dialogs.checkpointDialog->setCoordinator(nullptr);
        if (m_state->chrome.executionControlDock) m_state->chrome.executionControlDock->setCoordinator(nullptr);
    }
    if (m_state->debug.debugSessionActive || (m_state->debug.coordinator && m_state->debug.coordinator->processCount() > 0)) stopTargetWorkflow();
    else if (m_state->debug.coordinator) m_state->debug.coordinator->terminateSession();
}

void MainWindow::appendHpcConsoleMessage(const QString& msg, bool isErr) {
    if (m_state->debug.isShuttingDown || m_state->debug.isClosing) return;
    if (m_state->chrome.spackManager) {
        m_state->chrome.spackManager->appendMessage(msg, isErr);
        return;
    }
    auto& buf = m_state->debug.pendingSpackConsoleReplay;
    while (buf.size() >= 500) buf.removeFirst();
    buf.append({msg, isErr});
}

void MainWindow::toggleCodeDiagnosticsPanel() {
  if (!m_state->chrome.codeDiagnosticsPanel || !m_state->chrome.bottomTabs) return;
  const bool currentlyActive =
      isBottomTabCurrentlyShown(QStringLiteral("CodeDiagnosticsDock")) &&
      m_state->chrome.bottomTabs->currentWidget() == m_state->chrome.codeDiagnosticsPanel;
  if (currentlyActive) {
    setBottomTabVisibleByName(QStringLiteral("CodeDiagnosticsDock"), QStringLiteral("Build"), false);
    return;
  }
  setBottomTabVisibleByName(QStringLiteral("CodeDiagnosticsDock"), QStringLiteral("Build"), true);
  activateBottomTab(m_state->chrome.codeDiagnosticsPanel);
  if (m_state->chrome.codeDiagnosticsPanel->treeWidget()) {
    m_state->chrome.codeDiagnosticsPanel->treeWidget()->setFocus();
  } else {
    m_state->chrome.codeDiagnosticsPanel->focusFilterInput();
  }
}

void MainWindow::updateCodeDiagnosticsUi() {
  const int errs = m_state->chrome.codeDiagnosticsPanel ? m_state->chrome.codeDiagnosticsPanel->errorCount() : 0;
  const int warns = m_state->chrome.codeDiagnosticsPanel ? m_state->chrome.codeDiagnosticsPanel->warningCount() : 0;
  const int infos = m_state->chrome.codeDiagnosticsPanel ? m_state->chrome.codeDiagnosticsPanel->infoHintCount() : 0;
  const int total = errs + warns + infos;

  if (m_state->chrome.bottomTabs && m_state->chrome.codeDiagnosticsPanel) {
    const int idx = m_state->chrome.bottomTabs->indexOf(m_state->chrome.codeDiagnosticsPanel);
    if (idx >= 0) {
      m_state->chrome.bottomTabs->setTabText(
          idx, total > 0 ? tr("Code Diagnostics (%1)").arg(total) : tr("Code Diagnostics"));
    }
  }

  if (m_state->chrome.statusDiagnosticsBtn) {
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const QString uiFamily = gridlock::core::ThemeManager::uiFont().family();
    const int uiPt = (std::max)(8, gridlock::core::ThemeManager::uiFont().pointSize() - 1);

    const QColor iconCol = (errs > 0)    ? QColor(pal.errorHex)
                           : (warns > 0) ? QColor(pal.warningHex)
                                         : QColor(pal.mutedTextHex);
    const auto iconGlyph = (errs > 0)    ? fa::fa_circle_exclamation
                           : (warns > 0) ? fa::fa_triangle_exclamation
                                         : fa::fa_circle_check;
    m_state->chrome.statusDiagnosticsBtn->setIcon(
        gridlock::core::ThemeManager::faIcon(fa::fa_solid, iconGlyph, iconCol));
    m_state->chrome.statusDiagnosticsBtn->setText(tr("%1 Errors  %2 Warnings").arg(errs).arg(warns));
    m_state->chrome.statusDiagnosticsBtn->setToolTip(
        tr("Code Diagnostics: %1 Errors, %2 Warnings, %3 Info/Hints (Click to toggle dock)")
            .arg(errs)
            .arg(warns)
            .arg(infos));

    const QString fgHex = (errs > 0)    ? pal.errorHex
                          : (warns > 0) ? pal.warningHex
                                        : pal.mutedTextHex;
    m_state->chrome.statusDiagnosticsBtn->setStyleSheet(QStringLiteral(
        "QToolButton#statusCodeDiagnosticsPill { color: %1; background: %2; border: 1px solid %3; "
        "border-radius: 3px; padding: 1px 8px; margin: 0px 4px; font-family: '%4'; font-size: %5pt; "
        "font-weight: 600; }\n"
        "QToolButton#statusCodeDiagnosticsPill:hover { background: %6; border-color: %7; color: %8; }")
                                              .arg(fgHex, pal.surfaceHex, pal.borderHex, uiFamily)
                                              .arg(uiPt)
                                              .arg(pal.headerHex, pal.accentHex, pal.textHex));
  }
}

}  // namespace gridlock::ui
