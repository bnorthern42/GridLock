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
#include "QtAwesome.h"
#include "../views/CodeDiagnosticsPanel.hpp"
#include "../widgets/LazyWidgetHost.hpp"
#include "../docks/ExecutionControlDock.hpp"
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
    if (!m_bottomTabs) return;

    // 1. Harmonize GdbConsoleWidget outer layout and control bar metrics.
    if (m_gdbConsoleWidget) {
        m_gdbConsoleWidget->setAttribute(Qt::WA_StyledBackground, true);
        m_gdbConsoleWidget->setContentsMargins(0, 0, 0, 0);
        if (QLayout* l = m_gdbConsoleWidget->layout()) { l->setContentsMargins(0, 0, 0, 0); l->setSpacing(0); }
        m_gdbConsoleWidget->reloadStyle();
    }

    // 2. Harmonize SpackManager (HPC Console tab) outer layout and control bar metrics.
    if (m_spackManager) {
        m_spackManager->setAttribute(Qt::WA_StyledBackground, true);
        m_spackManager->setContentsMargins(0, 0, 0, 0);
        if (QLayout* l = m_spackManager->layout()) {
            l->setContentsMargins(0, 0, 0, 0); l->setSpacing(0);
            if (auto* vbox = qobject_cast<QVBoxLayout*>(l)) {
                for (int i = 0; i < vbox->count(); ++i) {
                    if (QLayout* sub = vbox->itemAt(i)->layout()) { sub->setContentsMargins(6, 2, 6, 2); sub->setSpacing(6); }
                }
            }
        }
    }

    // 3. Enforce zero-gutter outer margins and borderless frames on all bottom console tabs.
    for (int i = 0; i < m_bottomTabs->count(); ++i) {
        QWidget* page = m_bottomTabs->widget(i);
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
        if (trimmed.isEmpty() || !m_differentialGrid) return;
        m_differentialGrid->addVariableColumn(trimmed);
        if (m_coordinator) m_coordinator->registerWatchVariable(trimmed);
    };
    if (m_expressionEvaluatorWidget) connect(m_expressionEvaluatorWidget, &ExpressionEvaluatorWidget::watchExpressionRequested, this, addPromotedWatch);
    if (m_variablesDockWidget) {
        connect(m_variablesDockWidget, &gridlock::VariablesDockWidget::watchExpressionRequested, this, addPromotedWatch);
        connect(m_variablesDockWidget, &gridlock::VariablesDockWidget::openMemoryAtAddressRequested, this,
                [this](uint64_t addr) {
                    if (addr == 0ULL) return;
                    if (MemView* mv = ensureMemView()) {
                        mv->setPinnedWatchAddress(true);
                        (void)mv->seekToAddress(addr);
                        activateBottomTab(mv);
                    }
                });
    }
    if (m_disassemblyView) {
        connect(m_disassemblyView, &DisassemblyView::documentationRequested, this, &MainWindow::lookupSymbolDocumentation);
        connect(m_disassemblyView, &DisassemblyView::seekInMemoryViewRequested, this, [this](uint64_t addr) {
            selectBottomToolGroup(QStringLiteral("Debug"));
            if (m_bottomTabs && m_memView) m_bottomTabs->setCurrentWidget(m_memView);
            seekToAddressOrExpression(QStringLiteral("0x%1").arg(addr, 8, 16, QLatin1Char('0')));
        });
    }

    // 6. Wire bidirectional SourceCodeView::sourceLineSelected -> DisassemblyView seek choreography via bindSourceCodeViewSignals.
    if (m_editorTabManager) {
        for (SourceCodeView* sv : m_editorTabManager->openViews()) bindSourceCodeViewSignals(sv);
        connect(m_editorTabManager, &EditorTabManager::sourceViewCreated, this,
                &MainWindow::bindSourceCodeViewSignals, Qt::UniqueConnection);
        connect(m_editorTabManager, &EditorTabManager::currentChanged, this, [this](int) {
            bindSourceCodeViewSignals(sourceCodeView());
            syncDisassemblyDecompilerVisibility(false);
        });
    } else {
        bindSourceCodeViewSignals(sourceCodeView());
    }

    // 7. Workspace Perspective Switcher buttons (SOURCE | DEBUG | BINARY | MPI) are initialized in setupToolbar().

    // 8. Alt+1/2/3/8 perspective shortcuts and Ctrl+M bottom console maximize toggle are registered in ShortcutManager.

    // 9. Populate the 36px left vertical tool-window icon rail (#bottomToolWindowRail) with 4 linked tool groups.
    if (m_bottomToolRail && !m_bottomToolRail->layout()) {
        const auto pal = core::ThemeManager::activePalette();
        m_bottomToolRail->setStyleSheet(QStringLiteral(
            "#bottomToolWindowRail { background: %1; border-right: 1px solid %2; }"
            "#bottomToolWindowRail QToolButton { background: transparent; color: %3; border: 1px solid transparent; border-radius: 4px; min-width: 28px; max-width: 28px; min-height: 28px; max-height: 28px; padding: 2px; margin: 0px; }"
            "#bottomToolWindowRail QToolButton:hover { background: %4; color: %5; border: 1px solid %2; }"
            "#bottomToolWindowRail QToolButton:checked { background: %4; color: %6; border: 1px solid %6; border-left: 2px solid %6; }"
            "#bottomToolWindowRail QToolButton:focus { border: 1.5px solid %6; outline: none; }")
                .arg(pal.headerHex, pal.borderHex, pal.mutedTextHex, pal.canvasHex, pal.textHex, pal.accentHex));
        auto* railLayout = new QVBoxLayout(m_bottomToolRail);
        railLayout->setContentsMargins(3, 4, 3, 4); railLayout->setSpacing(4);

        struct RailSpec { const char* id; const char* tip; Qt::Key key; };
        static const RailSpec kSpecs[] = {
            {"Build", "Build, Diagnostics & Search: Build, Code Diagnostics, Find in Files & Program Output", Qt::Key_3},
            {"Debug", "Debugger Consoles & Memory: GDB Console, Memory View & Evaluator (Alt+4)", Qt::Key_4},
            {"MPI", "MPI Telemetry: Deadlock Analyzer, Collective Alignment, Message Queues & Network Log (Alt+5)", Qt::Key_5},
            {"Threading", "Threading & OpenMP Inspector: Nested Teams, Barriers, Tasks/DAG, ICV Scopes & CPU/NUMA", Qt::Key_0},
            {"Terminal", "Interactive Shell Terminal (Alt+6)", Qt::Key_6},
            {"Docs", "Offline Reference Manual & Package Manager (Alt+7)", Qt::Key_7},
        };
        for (const auto& sp : kSpecs) {
            const QString groupId = QString::fromLatin1(sp.id);
            auto* btn = new QToolButton(m_bottomToolRail);
            btn->setObjectName(QStringLiteral("bottomRailBtn_") + groupId);
            btn->setCheckable(true);
            btn->setCursor(Qt::PointingHandCursor);
            btn->setFocusPolicy(Qt::StrongFocus);
            btn->setIconSize(QSize(16, 16));
            btn->setToolTip(QString::fromLatin1(sp.tip));
            connect(btn, &QToolButton::clicked, this, [this, groupId]() {
                if (auto* bottomContainer = findChild<QWidget*>(QStringLiteral("bottomDockContainer"))) {
                    bottomContainer->setVisible(true);
                }
                selectBottomToolGroup(groupId);
                syncBottomRailVisibility();
                syncViewMenuCheckStates();
            });
            m_bottomRailButtons.insert(groupId, btn);
            railLayout->addWidget(btn, 0, Qt::AlignHCenter);
        }
        railLayout->addStretch(1);
        refreshBottomRailIcons();
    }

    connect(m_bottomTabs, &QTabWidget::currentChanged, this, [this](int index) {
        if (m_syncingBottomToolGroup || index < 0) return;
        const QString grp = bottomToolGroupForTabIndex(index);
        if (!grp.isEmpty() && grp != m_activeBottomToolGroup) selectBottomToolGroup(grp);
        syncViewMenuCheckStates();
    });
    selectBottomToolGroup(QStringLiteral("Build"));
    syncBottomRailVisibility();
}

/** @brief Renders 2x HiDPI bottom rail icons using polarity-aware active ThemePalette tokens. */
void MainWindow::refreshBottomRailIcons() {
    if (m_bottomRailButtons.isEmpty()) return;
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

    if (QToolButton* buildBtn = m_bottomRailButtons.value(QStringLiteral("Build"))) {
        buildBtn->setIcon(core::ThemeManager::faIcon(fa::fa_solid, fa::fa_hammer, buildCol));
        buildBtn->setIconSize(QSize(15, 15));
    }
    static const std::pair<QLatin1StringView, int> kGroups[] = {
        {QLatin1StringView("Debug"), 0},
        {QLatin1StringView("MPI"), 1},
        {QLatin1StringView("Threading"), 4},
        {QLatin1StringView("Terminal"), 2},
        {QLatin1StringView("Docs"), 3},
    };
    for (const auto& [id, kind] : kGroups) {
        if (QToolButton* btn = m_bottomRailButtons.value(QString::fromLatin1(id.data(), id.size()))) {
            btn->setIcon(makeRailIcon(kind));
            btn->setIconSize(QSize(16, 16));
        }
    }
}

/** @brief Resolves symbol documentation (stripping @plt/@got suffixes) and activates Reference Manual. */
bool MainWindow::lookupSymbolDocumentation(const QString& rawSymbol) {
    const QString normalized = gridlock::core::DocsetManager::normalizeSymbolName(rawSymbol);
    if (normalized.isEmpty() || !m_bottomTabs) return false;
    ReferenceManualWidget* ref = ensureReferenceManualWidget();
    if (!ref || !ref->lookupSymbol(normalized)) return false;

    activateBottomTab(ref);
    QCoreApplication::processEvents();
    return true;
}

/** @brief Switches to the specified bottom console tab index and captures a PNG audit snapshot. */
bool MainWindow::captureTabAuditSnapshot(int tabIndex, const QString& outputPath) {
    if (!m_bottomTabs || tabIndex < 0 || tabIndex >= m_bottomTabs->count() || outputPath.trimmed().isEmpty()) {
        return false;
    }
    if (qEnvironmentVariableIsSet("GRIDLOCK_AUDIT_SNAPSHOTS")) {
        const QList<std::pair<int, QString>> targets = {
            {1, QStringLiteral("/tmp/gridlock_tab_gdb.png")}, {3, QStringLiteral("/tmp/gridlock_tab_mpidiag.png")},
            {5, QStringLiteral("/tmp/gridlock_tab_eval.png")}, {6, QStringLiteral("/tmp/gridlock_tab_refman.png")}};
        for (const auto& tgt : targets) {
            if (tgt.first >= 0 && tgt.first < m_bottomTabs->count()) {
                m_bottomTabs->setCurrentIndex(tgt.first); QCoreApplication::processEvents(); grab().save(tgt.second, "PNG");
            }
        }
    }
    m_bottomTabs->setCurrentIndex(tabIndex);
    QCoreApplication::processEvents();
    const QPixmap pixmap = grab();
    return !pixmap.isNull() && pixmap.save(outputPath, "PNG");
}

void MainWindow::setElfInspector(std::unique_ptr<gridlock::core::ElfBinaryInspector> inspector) {
    if (m_queueAnalyzer) m_queueAnalyzer->setElfInspector(nullptr);
    if (m_variablesDockWidget) m_variablesDockWidget->setElfInspector(nullptr);
    m_elfInspector = std::move(inspector);
    if (m_queueAnalyzer) m_queueAnalyzer->setElfInspector(m_elfInspector.get());
    if (m_variablesDockWidget) m_variablesDockWidget->setElfInspector(m_elfInspector.get());
    if (m_registerView) {
        m_registerView->setTargetElfMachine(
            (m_elfInspector && m_elfInspector->isValid()) ? m_elfInspector->elfMachine() : 0);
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
    else if (!m_currentFile.isEmpty() && QFileInfo(m_currentFile).completeBaseName() == binInfo.fileName()) {
        sourceFilter = QFileInfo(m_currentFile).fileName();
    }
    inspector->setSourceFileFilter(sourceFilter);
    setElfInspector(std::move(inspector));
    m_loadedBinaryPath = binInfo.absoluteFilePath();
    m_savedInstBytes.clear();
    m_patchedRanks.clear();
    if (m_targetSelector && m_loadedBinaryPath != activeTargetBinaryPath()) {
        QSignalBlocker sb(m_targetSelector);
        int existingIdx = -1;
        for (int i = 0; i < m_targetSelector->count(); ++i) {
            if (resolveWorkspacePath(m_targetSelector->itemData(i).toString()) == m_loadedBinaryPath) {
                existingIdx = i;
                break;
            }
        }
        if (existingIdx < 0) {
            const int insertAt = (m_targetSelector->count() > 0 &&
                                  m_targetSelector->itemData(m_targetSelector->count() - 1).toString() == QStringLiteral("__open_binary__"))
                                     ? (m_targetSelector->count() - 1)
                                     : m_targetSelector->count();
            m_targetSelector->insertItem(insertAt, binInfo.fileName(), m_loadedBinaryPath);
            existingIdx = insertAt;
        }
        m_targetSelector->setCurrentIndex(existingIdx);
        m_targetSelector->setProperty("gl_confirmed_idx", existingIdx);
    }

    uint64_t mainAddr = 0ULL;
    QString mainSymName;
    if (m_symbolsDockWidget) {
        std::vector<SymbolEntry> syms; syms.reserve(m_elfInspector->symbols().size());
        for (const auto& s : m_elfInspector->symbols()) syms.push_back({s.name, s.address, static_cast<uint32_t>(s.size)});
        m_symbolsDockWidget->setSymbols(syms);
        std::vector<StringEntry> strs; strs.reserve(m_elfInspector->strings().size());
        for (const auto& str : m_elfInspector->strings()) strs.push_back({str.address, str.section, str.value});
        m_symbolsDockWidget->setStrings(strs);
    }
    for (const auto& s : m_elfInspector->symbols()) {
        if (s.isFunction && (s.name == QStringLiteral("main") || s.name == QStringLiteral("sym.main"))) { mainAddr = s.address; mainSymName = s.name; break; }
    }
    (void)ensureDisassemblyView();
    (void)ensureMemView();
    if (m_memView && !m_debugSessionActive) m_memView->clear();
    if (mainAddr != 0ULL && !sourceFilter.isEmpty()) {
        const QString disasm = m_elfInspector->disassembleSymbol(mainSymName, sourceFilter, &m_dwarfLineToAddress, &m_dwarfAddressToLine);
        if (m_disassemblyView && !disasm.isEmpty()) m_disassemblyView->updateDisassembly(disasm, m_elfInspector->lastDecodedInstructions());
        const bool keepLinear = m_disassemblyView && !m_disassemblyView->isGraphMode() &&
                                !m_disassemblyView->isDecompilerMode() && !m_disassemblyView->isSplitGraphDecompilerMode() &&
                                !m_forceDecompilerFallback && m_workspacePerspective != WorkspacePerspective::Binary;
        seekToAddressOrExpression(QStringLiteral("0x%1").arg(mainAddr, 8, 16, QChar('0')));
        if (keepLinear && m_disassemblyView) { m_showingDecompilerFallback = false; m_disassemblyView->setSplitGraphDecompilerMode(false); m_disassemblyView->setGraphMode(false); }
        rebuildDynamicSourceLineMap();
    } else {
        m_dwarfLineToAddress.clear(); m_dwarfAddressToLine.clear();
        const uint64_t entry = (mainAddr != 0ULL) ? mainAddr : m_elfInspector->entryPoint();
        if (entry != 0ULL) seekToAddressOrExpression(QStringLiteral("0x%1").arg(entry, 0, 16));
    }
    if (m_memView && !m_debugSessionActive && m_elfInspector->isValid()) m_memView->setSourceModeLabel(QStringLiteral("STATIC ELF (READ-ONLY)"));
    const bool showBinNav = (m_workspacePerspective == WorkspacePerspective::Binary) ||
                            (m_disassemblyView && !m_disassemblyView->isHidden());
    if (auto* nt = findChild<QToolBar*>(QStringLiteral("AddressNavToolbar"))) nt->setVisible(showBinNav);
    if (auto* rf = DynamicAddressRibbonFilter::fromNavBar(m_addressNavBar)) rf->updateFromBinaryAndSession(m_elfInspector.get(), m_debugSessionActive);
    syncDisassemblyDecompilerVisibility(true);
    return true;
}

/** @brief Exports the in-memory patched ELF binary image to disk. */
bool MainWindow::exportPatchedBinary(const QString& outputPath) const {
    return (m_elfInspector && m_elfInspector->isValid()) ? m_elfInspector->savePatchedBinary(outputPath) : false;
}

/** @brief Performs unified multi-domain case-insensitive search across the workspace. */
QVector<MainWindow::WorkspaceSearchResult> MainWindow::searchWorkspace(const QString& query) const {
    QVector<WorkspaceSearchResult> matches;
    const QString q = query.trimmed();
    if (q.isEmpty()) return matches;

    if (m_elfInspector && m_elfInspector->isValid()) {
        for (const auto& s : m_elfInspector->symbols()) {
            if (s.name.contains(q, Qt::CaseInsensitive)) {
                matches.append({QStringLiteral("Symbol"), s.address, s.name, QStringLiteral("Symbol %1 (size %2 bytes)").arg(s.name).arg(s.size)});
            }
        }
        for (const auto& str : m_elfInspector->strings()) {
            if (str.value.contains(q, Qt::CaseInsensitive)) {
                matches.append({QStringLiteral("String"), str.address, str.value, QStringLiteral("Section %1: \"%2\"").arg(str.section, str.value)});
            }
        }
    }

    if (m_disassemblyView) {
        const QStringList lines = m_disassemblyView->toPlainText().split('\n');
        for (int i = 0; i < lines.size(); ++i) {
            if (lines[i].contains(q, Qt::CaseInsensitive)) {
                const uint64_t a = m_disassemblyView->addressForLine(i);
                matches.append({QStringLiteral("Disassembly"), a, QStringLiteral("0x%1").arg(a, 8, 16, QChar('0')), lines[i].trimmed()});
            }
        }
        const QString decompilerText = m_disassemblyView->decompiledPseudocode();
        if (!decompilerText.isEmpty()) {
            const QStringList dLines = decompilerText.split('\n');
            for (int i = 0; i < dLines.size(); ++i) {
                if (dLines[i].contains(q, Qt::CaseInsensitive)) {
                    matches.append({QStringLiteral("Decompiler"), m_disassemblyView->decompilerLineToAddress(i + 1), QStringLiteral("Line %1").arg(i + 1), dLines[i].trimmed()});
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

    if (m_disassemblyView) m_disassemblyView->setDeadlockCycleRanks(cycleNodes);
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
        srcView->goToLine(targetLine);
        srcView->setFocus();
        return true;
    }
    if (act.contains(QStringLiteral("Go to Address"), Qt::CaseInsensitive) && m_seekBar) {
        if (auto* sbAct = findChild<QAction*>(QStringLiteral("actionToolbarSeekBar"))) sbAct->setVisible(true);
        if (!m_seekBar->isVisible()) m_seekBar->show();
        m_seekBar->setFocus(Qt::ShortcutFocusReason); m_seekBar->selectAll(); return true;
    }
    if (act.contains(QStringLiteral("Find"), Qt::CaseInsensitive)) {
        QWidget* fw = QApplication::focusWidget();
        if (m_gdbConsoleWidget && fw && (fw == m_gdbConsoleWidget || m_gdbConsoleWidget->isAncestorOf(fw))) { m_gdbConsoleWidget->openFindBar(); return true; }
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
    m_isShuttingDown = true; m_isClosing = true;
    if (m_telemetryTimer) m_telemetryTimer->stop();
    if (m_programOutputFlushTimer) m_programOutputFlushTimer->stop();
    if (m_deadlockAnalyzer) {
        QObject::disconnect(m_deadlockAnalyzer, nullptr, this, nullptr);
        if (m_mpiDiagnosticsWidget) QObject::disconnect(m_deadlockAnalyzer, nullptr, m_mpiDiagnosticsWidget, nullptr);
    }
    if (m_collectiveAnalyzer) {
        QObject::disconnect(m_collectiveAnalyzer, nullptr, this, nullptr);
        if (m_pluginManager && m_pluginManager->hostBridge()) m_pluginManager->hostBridge()->setCollectiveAnalyzer(nullptr);
    }
    if (m_coordinator) {
        for (QObject* child : {static_cast<QObject*>(this), static_cast<QObject*>(m_variablesDockWidget), static_cast<QObject*>(m_callStackDockWidget),
                               static_cast<QObject*>(m_disassemblyView), static_cast<QObject*>(m_memView), static_cast<QObject*>(m_registerView),
                               static_cast<QObject*>(m_differentialGrid), static_cast<QObject*>(m_arrayPlotDialog), static_cast<QObject*>(m_pointerGraphDialog),
                               static_cast<QObject*>(m_gdbConsoleWidget), static_cast<QObject*>(m_expressionEvaluatorWidget),
                               static_cast<QObject*>(m_signalCatchpointDialog), static_cast<QObject*>(m_checkpointDialog),
                               static_cast<QObject*>(m_executionControlDock), static_cast<QObject*>(m_deadlockAnalyzer),
                               static_cast<QObject*>(m_collectiveAnalyzer)}) {
            if (child) { QObject::disconnect(m_coordinator, nullptr, child, nullptr); QObject::disconnect(child, nullptr, m_coordinator, nullptr); }
        }
        if (m_variablesDockWidget) m_variablesDockWidget->setCoordinator(nullptr);
        if (m_arrayPlotDialog) m_arrayPlotDialog->setCoordinator(nullptr);
        if (m_pointerGraphDialog) m_pointerGraphDialog->setCoordinator(nullptr);
        if (m_signalCatchpointDialog) m_signalCatchpointDialog->setCoordinator(nullptr);
        if (m_checkpointDialog) m_checkpointDialog->setCoordinator(nullptr);
        if (m_executionControlDock) m_executionControlDock->setCoordinator(nullptr);
    }
    if (m_debugSessionActive || (m_coordinator && m_coordinator->processCount() > 0)) stopTargetWorkflow();
    else if (m_coordinator) m_coordinator->terminateSession();
}

void MainWindow::toggleCodeDiagnosticsPanel() {
  if (!m_codeDiagnosticsPanel || !m_bottomTabs) return;
  const bool currentlyActive =
      isBottomTabCurrentlyShown(QStringLiteral("CodeDiagnosticsDock")) &&
      m_bottomTabs->currentWidget() == m_codeDiagnosticsPanel;
  if (currentlyActive) {
    setBottomTabVisibleByName(QStringLiteral("CodeDiagnosticsDock"), QStringLiteral("Build"), false);
    return;
  }
  setBottomTabVisibleByName(QStringLiteral("CodeDiagnosticsDock"), QStringLiteral("Build"), true);
  activateBottomTab(m_codeDiagnosticsPanel);
  if (m_codeDiagnosticsPanel->treeWidget()) {
    m_codeDiagnosticsPanel->treeWidget()->setFocus();
  } else {
    m_codeDiagnosticsPanel->focusFilterInput();
  }
}

void MainWindow::updateCodeDiagnosticsUi() {
  const int errs = m_codeDiagnosticsPanel ? m_codeDiagnosticsPanel->errorCount() : 0;
  const int warns = m_codeDiagnosticsPanel ? m_codeDiagnosticsPanel->warningCount() : 0;
  const int infos = m_codeDiagnosticsPanel ? m_codeDiagnosticsPanel->infoHintCount() : 0;
  const int total = errs + warns + infos;

  if (m_bottomTabs && m_codeDiagnosticsPanel) {
    const int idx = m_bottomTabs->indexOf(m_codeDiagnosticsPanel);
    if (idx >= 0) {
      m_bottomTabs->setTabText(
          idx, total > 0 ? tr("Code Diagnostics (%1)").arg(total) : tr("Code Diagnostics"));
    }
  }

  if (m_statusDiagnosticsBtn) {
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const QString uiFamily = gridlock::core::ThemeManager::uiFont().family();
    const int uiPt = (std::max)(8, gridlock::core::ThemeManager::uiFont().pointSize() - 1);

    const QColor iconCol = (errs > 0)    ? QColor(pal.errorHex)
                           : (warns > 0) ? QColor(pal.warningHex)
                                         : QColor(pal.mutedTextHex);
    const auto iconGlyph = (errs > 0)    ? fa::fa_circle_exclamation
                           : (warns > 0) ? fa::fa_triangle_exclamation
                                         : fa::fa_circle_check;
    m_statusDiagnosticsBtn->setIcon(
        gridlock::core::ThemeManager::faIcon(fa::fa_solid, iconGlyph, iconCol));
    m_statusDiagnosticsBtn->setText(tr("%1 Errors  %2 Warnings").arg(errs).arg(warns));
    m_statusDiagnosticsBtn->setToolTip(
        tr("Code Diagnostics: %1 Errors, %2 Warnings, %3 Info/Hints (Click to toggle dock)")
            .arg(errs)
            .arg(warns)
            .arg(infos));

    const QString fgHex = (errs > 0)    ? pal.errorHex
                          : (warns > 0) ? pal.warningHex
                                        : pal.mutedTextHex;
    m_statusDiagnosticsBtn->setStyleSheet(QStringLiteral(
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
