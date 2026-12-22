/**
 * @file MainWindowStatusAndConsole.cpp
 * @brief Status bar setup, seek-history navigation, bottom tool rail routing, screen placement, CLI launch, and Program Output console.
 */

#include "MainWindow.hpp"

#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../../core/utils/WorkspaceGitBranchProbe.hpp"
#include "../../core/utils/WorkspaceSecurityGuard.hpp"
#include "../docks/BuildDiagnosticsDockWidget.hpp"
#include "../docks/FindInFilesDockWidget.hpp"
#include "../docks/TerminalDockWidget.hpp"
#include "../docks/git/GitDockWidget.hpp"
#include "../views/CodeDiagnosticsPanel.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/threads/OsThreadsView.hpp"
#include "../widgets/ExpressionEvaluatorWidget.hpp"
#include "../widgets/LazyWidgetHost.hpp"
#include "../widgets/OpenMpInspectorWidget.hpp"
#include "../widgets/ReferenceManualWidget.hpp"
#include "../widgets/console/GdbConsoleWidget.hpp"
#include "../widgets/explorer/SpackManager.hpp"
#include "../widgets/mpi/MpiDiagnosticsWidget.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QResizeEvent>
#include <QScreen>
#include <QScrollBar>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStatusBar>
#include <QStyleOption>
#include <QTabWidget>
#include <QTextCursor>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWindow>
#include <algorithm>
#include <cmath>
#include <utility>

namespace gridlock::ui {

namespace {
class ElidingStatusLabel final : public QLabel {
 public:
  using QLabel::QLabel;
  QSize minimumSizeHint() const override { return QSize(0, QLabel::minimumSizeHint().height()); }
 protected:
  void updateElidedProperty() {
    setProperty("gl_elided_text", fontMetrics().elidedText(text(), Qt::ElideRight, (std::max)(0, contentsRect().width())));
  }
  void resizeEvent(QResizeEvent* e) override {
    QLabel::resizeEvent(e);
    updateElidedProperty();
  }
  void changeEvent(QEvent* e) override {
    QLabel::changeEvent(e);
    if (e && (e->type() == QEvent::FontChange || e->type() == QEvent::StyleChange)) {
      updateElidedProperty();
    }
  }
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    QStyleOption opt;
    opt.initFrom(this);
    const QString elided = fontMetrics().elidedText(text(), Qt::ElideRight, (std::max)(0, contentsRect().width()));
    style()->drawItemText(&p, contentsRect(), static_cast<int>(alignment()), opt.palette, isEnabled(), elided, foregroundRole());
  }
};
}  // namespace

/** @brief Constructs status bar telemetry, Vim mode indicator, and Git branch labels. */
void MainWindow::setupStatusBar() {
  QStatusBar *bar = statusBar();
  bar->setObjectName(QStringLiteral("cutterStatusBar"));
  bar->setSizeGripEnabled(false); bar->setContentsMargins(6, 0, 6, 0);
  if (m_currentSeekOrPc == QStringLiteral("0x00000000") || m_currentSeekOrPc.isEmpty()) m_currentSeekOrPc = QStringLiteral("\u2014");
  m_statusTelemetryLabel = new ElidingStatusLabel(bar);
  m_statusTelemetryLabel->setObjectName(QStringLiteral("cutterStatusTelemetry"));
  m_statusTelemetryLabel->setAlignment(Qt::AlignVCenter | Qt::AlignLeft);
  m_statusTelemetryLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  m_statusTelemetryLabel->setMinimumWidth(0);
  bar->addWidget(m_statusTelemetryLabel, 1);

  m_statusVimPendingLabel = new QLabel(bar); m_statusVimPendingLabel->setObjectName(QStringLiteral("statusVimPendingKeys"));
  m_statusVimPendingLabel->setVisible(false); bar->addPermanentWidget(m_statusVimPendingLabel, 0);
  m_statusVimModeLabel = new QLabel(bar); m_statusVimModeLabel->setObjectName(QStringLiteral("statusVimModePill"));
  m_statusVimModeLabel->setVisible(false); bar->addPermanentWidget(m_statusVimModeLabel, 0);

  m_statusDiagnosticsBtn = new QToolButton(bar);
  m_statusDiagnosticsBtn->setObjectName(QStringLiteral("statusCodeDiagnosticsPill"));
  m_statusDiagnosticsBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  m_statusDiagnosticsBtn->setIconSize(QSize(13, 13));
  m_statusDiagnosticsBtn->setCursor(Qt::PointingHandCursor);
  m_statusDiagnosticsBtn->setFocusPolicy(Qt::NoFocus);
  connect(m_statusDiagnosticsBtn, &QToolButton::clicked, this, &MainWindow::toggleCodeDiagnosticsPanel);
  bar->addPermanentWidget(m_statusDiagnosticsBtn, 0);

  m_statusGitBranchLabel = new QLabel(bar); m_statusGitBranchLabel->setObjectName(QStringLiteral("cutterStatusGitBranch"));
  m_statusGitBranchLabel->setAlignment(Qt::AlignVCenter | Qt::AlignRight);
  m_statusGitBranchLabel->setVisible(false); bar->addPermanentWidget(m_statusGitBranchLabel, 0);

  m_gitBranchProbe = new gridlock::core::utils::WorkspaceGitBranchProbe(this);
  connect(m_gitBranchProbe, &gridlock::core::utils::WorkspaceGitBranchProbe::branchChanged,
          this, &MainWindow::updateGitBranchStatusBadge);
  syncVcsStatusConfig();
  m_gitBranchProbe->setWorkspaceRoot(m_activeWorkspaceDir.isEmpty() ? QDir::currentPath() : m_activeWorkspaceDir);

  updateStatusTelemetry(m_currentSeekOrPc, m_currentTargetState);
  updateVimStatusIndicator();
  updateCodeDiagnosticsUi();
}

/** @brief Returns true if backward address history traversal is possible. */
bool MainWindow::canNavigateBack() const { return m_seekHistoryIndex > 0; }

/** @brief Returns true if forward address history traversal is possible. */
bool MainWindow::canNavigateForward() const {
  return m_seekHistoryIndex >= 0 && m_seekHistoryIndex + 1 < m_seekHistory.size();
}

/** @brief Synchronizes enabled/disabled state of toolbar navigation buttons. */
void MainWindow::updateNavigationButtons() {
  if (m_navBackBtn) m_navBackBtn->setEnabled(canNavigateBack());
  if (m_navForwardBtn) m_navForwardBtn->setEnabled(canNavigateForward());
}

/** @brief Navigates backward in the address seek history stack. */
bool MainWindow::navigateBack() {
  if (!canNavigateBack()) return false;
  --m_seekHistoryIndex;
  m_isNavigatingHistory = true;
  const bool ok = seekToAddressOrExpression(m_seekHistory.at(m_seekHistoryIndex));
  m_isNavigatingHistory = false;
  updateNavigationButtons();
  return ok;
}

/** @brief Navigates forward in the address seek history stack. */
bool MainWindow::navigateForward() {
  if (!canNavigateForward()) return false;
  ++m_seekHistoryIndex;
  m_isNavigatingHistory = true;
  const bool ok = seekToAddressOrExpression(m_seekHistory.at(m_seekHistoryIndex));
  m_isNavigatingHistory = false;
  updateNavigationButtons();
  return ok;
}

/** @brief Returns the ordered list of bottom tool-window icon rail group identifiers. */
QStringList MainWindow::bottomToolGroups() const {
  return {QStringLiteral("Build"), QStringLiteral("Debug"), QStringLiteral("MPI"),
          QStringLiteral("Threading"), QStringLiteral("Terminal"), QStringLiteral("Git"),
          QStringLiteral("Docs")};
}

/** @brief Maps a BottomConsoleTabs index to its parent tool-window rail group name. */
QString MainWindow::bottomToolGroupForTabIndex(int tabIndex) const {
  if (!m_bottomTabs || tabIndex < 0 || tabIndex >= m_bottomTabs->count()) return {};
  const QWidget* page = m_bottomTabs->widget(tabIndex);
  if (const QString lazyGroup = effectiveTabToolGroup(page); !lazyGroup.isEmpty()) return lazyGroup;
  if (page == m_terminalDock) return QStringLiteral("Terminal");
  if (page == m_gitDockWidget ||
      (page && page->objectName() == QStringLiteral("GitDockWidget"))) {
    return QStringLiteral("Git");
  }
  if (page == m_referenceManualWidget || page == m_spackManager) {
    return QStringLiteral("Docs");
  }
  if (page == m_openMpInspectorWidget || page == m_osThreadsView) return QStringLiteral("Threading");
  if (page == m_mpiDiagnosticsWidget) return QStringLiteral("MPI");
  if (page == m_buildDiagnosticsDock || page == m_codeDiagnosticsPanel || page == m_findInFilesDock ||
      (page && (page->objectName() == QStringLiteral("BuildDiagnosticsDock") ||
                page->objectName() == QStringLiteral("CodeDiagnosticsDock") ||
                page->objectName() == QStringLiteral("FindInFilesDock") ||
                page->objectName() == QStringLiteral("ProgramOutputDock")))) {
    return QStringLiteral("Build");
  }
  if (page == m_gdbConsoleWidget || page == m_memView || page == m_expressionEvaluatorWidget ||
      (page && (page->objectName() == QStringLiteral("GdbConsoleWidget") ||
                page->objectName() == QStringLiteral("MemViewDock") ||
                page->objectName() == QStringLiteral("ExpressionEvaluatorDock")))) {
    return QStringLiteral("Debug");
  }
  const QString title = m_bottomTabs->tabText(tabIndex);
  if (title.contains(QStringLiteral("Terminal"), Qt::CaseInsensitive)) return QStringLiteral("Terminal");
  if (title.compare(QStringLiteral("Git"), Qt::CaseInsensitive) == 0) return QStringLiteral("Git");
  if (title.contains(QStringLiteral("Reference"), Qt::CaseInsensitive) ||
      title.contains(QStringLiteral("Package"), Qt::CaseInsensitive)) {
    return QStringLiteral("Docs");
  }
  if (title.contains(QStringLiteral("OpenMP"), Qt::CaseInsensitive) ||
      title.contains(QStringLiteral("Thread"), Qt::CaseInsensitive)) return QStringLiteral("Threading");
  if (title.contains(QStringLiteral("MPI"), Qt::CaseInsensitive) ||
      title.contains(QStringLiteral("HPC"), Qt::CaseInsensitive)) return QStringLiteral("MPI");
  if (title.contains(QStringLiteral("Build"), Qt::CaseInsensitive) ||
      title.contains(QStringLiteral("Code Diagnostics"), Qt::CaseInsensitive) ||
      title.contains(QStringLiteral("Find in Files"), Qt::CaseInsensitive) ||
      title.contains(QStringLiteral("Program Output"), Qt::CaseInsensitive)) {
    return QStringLiteral("Build");
  }
  return QStringLiteral("Debug");
}

/**
 * @brief Updates the Build tab title inside BottomConsoleTabs with live error/warning count badge.
 */
void MainWindow::updateBuildTabTitle() {
  if (!m_bottomTabs || !m_buildDiagnosticsDock) return;
  const int idx = m_bottomTabs->indexOf(m_buildDiagnosticsDock);
  if (idx < 0) return;
  const int total = m_buildDiagnosticsDock->errorCount() + m_buildDiagnosticsDock->warningCount();
  m_bottomTabs->setTabText(idx, total > 0 ? tr("Build (%1)").arg(total) : tr("Build"));
}

/**
 * @brief Synchronizes the bottom tool rail button state with the specified tab index.
 * @param tabIndex Selected tab index in m_bottomTabs.
 */
void MainWindow::syncBottomToolRailToTab(int tabIndex) {
  const QString grp = bottomToolGroupForTabIndex(tabIndex);
  if (!grp.isEmpty() && grp != m_activeBottomToolGroup) {
    selectBottomToolGroup(grp);
  }
}

/**
 * @brief Resolves a monitor hint string to an active QScreen display.
 * @param monitorHint Substring match for screen name, manufacturer, or geometry.
 * @return Matched QScreen pointer or primaryScreen() fallback.
 */
QScreen* MainWindow::resolvePreferredScreen(const QString& monitorHint) const {
  const QList<QScreen*> screens = QGuiApplication::screens();
  if (screens.isEmpty()) return nullptr;
  const QString hint = monitorHint.trimmed();
  if (hint.isEmpty()) return QGuiApplication::primaryScreen();
  for (QScreen* scr : screens) {
    if (!scr) continue;
    const QRect geom = scr->geometry();
    const QSizeF phys = scr->physicalSize();
    const int diagInches = qRound(std::hypot(phys.width(), phys.height()) / 25.4);
    const QString meta = QString("%1 %2 %3 %4x%5 %6\" %6in")
                             .arg(scr->name(), scr->model(), scr->manufacturer())
                             .arg(geom.width()).arg(geom.height()).arg(diagInches);
    if (meta.contains(hint, Qt::CaseInsensitive)) return scr;
  }
  return QGuiApplication::primaryScreen();
}

/**
 * @brief Moves and routes window placement to a preferred secondary monitor.
 * @param monitorHint Display descriptor query string.
 * @param openUnfocused Whether window should remain unfocused on launch.
 */
void MainWindow::applyPreferredScreenRouting(const QString& monitorHint, bool openUnfocused) {
  m_preferredMonitorHint = monitorHint.trimmed();
  if (m_preferredMonitorHint.isEmpty()) { setAttribute(Qt::WA_ShowWithoutActivating, false); return; }
  setAttribute(Qt::WA_ShowWithoutActivating, openUnfocused);
  if (QScreen* target = resolvePreferredScreen(m_preferredMonitorHint)) {
    if (target != QGuiApplication::primaryScreen()) {
      setScreen(target);
      if (windowHandle()) windowHandle()->setScreen(target);
      move(target->availableGeometry().topLeft());
    }
  }
}

/** @brief Updates automatic `Stop at main()` launch behavior and syncs `#launchOptionsStopAtMainCheck`. */
void MainWindow::setStopAtMainOnLaunch(bool enabled) {
  m_stopAtMainOnLaunch = enabled; m_stopAtMainExplicit = true; m_sessionRestoredEmptyBps = false;
  if (m_launchOptionsStopAtMainCheck) { QSignalBlocker b(m_launchOptionsStopAtMainCheck); m_launchOptionsStopAtMainCheck->setChecked(enabled); }
  QSettings s(QStringLiteral("gridlock"), QStringLiteral("gridlock")); s.setValue(QStringLiteral("debugger/stopOnEntry"), enabled);
}

/** @brief Applies CLI `<binary_or_workspace_dir>` and `-- <program_args...>` into the active workspace and `ProjectSettings`. */
bool MainWindow::applyCliLaunchOptions(const QString& targetPath, const QStringList& programArgs) {
  bool ok = false; const QString rawTarget = targetPath.trimmed(); QString resolvedFile;
  if (!rawTarget.isEmpty()) {
    const QFileInfo rawFi(rawTarget); const QFileInfo fi(rawFi.exists() ? rawFi.absoluteFilePath() : resolveWorkspacePath(rawTarget));
    if (fi.exists() && fi.isDir()) { ok = switchWorkspaceDirectory(fi.absoluteFilePath()); }
    else if (fi.exists() && fi.isFile()) {
      resolvedFile = fi.absoluteFilePath(); QDir wsDir = fi.dir();
      if (wsDir.dirName().startsWith(QStringLiteral("build"), Qt::CaseInsensitive)) wsDir.cdUp();
      if (wsDir.exists() && m_activeWorkspaceDir != wsDir.absolutePath()) switchWorkspaceDirectory(wsDir.absolutePath());
      if (m_targetSelector && !selectTargetByName(resolvedFile)) {
        const QString lbl = QStringLiteral("%1 (%2)").arg(fi.fileName(), fi.suffix().isEmpty() ? QStringLiteral("ELF") : QStringLiteral("Source"));
        m_targetSelector->blockSignals(true); m_targetSelector->insertItem(0, lbl, resolvedFile); m_targetSelector->blockSignals(false);
        selectTargetByName(resolvedFile);
      }
      gridlock::core::ConfigManager::instance().recordRecentSession(resolvedFile);
      ok = true;
    }
  }
  if (!programArgs.isEmpty() || !resolvedFile.isEmpty()) {
    QStringList qArgs; for (const QString& t : programArgs) { QString e = t; if (t.isEmpty() || t.contains(QLatin1Char(' ')) || t.contains(QLatin1Char('"'))) { e.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('"'), QStringLiteral("\\\"")); qArgs << QStringLiteral("\"%1\"").arg(e); } else qArgs << t; }
    auto& cfg = gridlock::core::ConfigManager::instance(); auto ps = cfg.loadProjectSettings();
    if (!resolvedFile.isEmpty()) ps.targetBinary = activeTargetBinaryPath().toStdString();
    if (!programArgs.isEmpty()) { ps.targetArguments = qArgs.join(QLatin1Char(' ')); ps.programArguments = ps.targetArguments.toStdString(); }
    cfg.saveProjectSettings(ps);
    if (!programArgs.isEmpty() && m_launchOptionsArgsEdit) { QSignalBlocker b(m_launchOptionsArgsEdit); m_launchOptionsArgsEdit->setText(ps.targetArguments); }
    syncCoordinatorWithConfig(); ok = true;
  }
  return ok;
}

/** @brief Launches a multi-rank MPI debugging session through the unified `startTargetWorkflow()` pipeline. */
void MainWindow::startDebuggingSession(const QString &binaryPath, int ranks) {
  m_sessionRestoredEmptyBps = false;
  if (ranks > 0 && m_rankCountSpin) { m_rankCountSpin->setValue(std::clamp(ranks, 1, 256)); }
  const QString resolvedBin = binaryPath.trimmed().isEmpty() ? QString() : resolveWorkspacePath(binaryPath.trimmed());
  if (!resolvedBin.isEmpty() && QFileInfo::exists(resolvedBin) && QFileInfo(resolvedBin).isFile()) {
    m_previewFixtureOnly = false;
    auto &cfg = gridlock::core::ConfigManager::instance(); auto ps = cfg.loadProjectSettings();
    ps.targetBinary = resolvedBin.toStdString(); if (ranks > 0) ps.mpiRanks = ranks; cfg.saveProjectSettings(ps);
    if (m_targetSelector && !selectTargetByName(resolvedBin)) {
      m_targetSelector->blockSignals(true); m_targetSelector->insertItem(0, QStringLiteral("%1 (ELF)").arg(QFileInfo(resolvedBin).fileName()), resolvedBin); m_targetSelector->blockSignals(false);
      selectTargetByName(resolvedBin);
    }
  }
  startTargetWorkflow();
  updateDebugToolbarState();
}

/** @brief Builds the Program Output bottom tab with read-only launch command banner and batched stdout view. */
QWidget* MainWindow::createProgramOutputTab() {
  auto* page = new QWidget(m_bottomTabs); page->setObjectName(QStringLiteral("ProgramOutputDock")); auto* lay = new QVBoxLayout(page); lay->setContentsMargins(0, 0, 0, 0); lay->setSpacing(0);
  const int barMinH = (std::max)(28, QFontMetrics(gridlock::core::ThemeManager::uiFont()).height() + 10);
  auto* bar = new QWidget(page); bar->setMinimumHeight(barMinH); auto* hb = new QHBoxLayout(bar); hb->setContentsMargins(6, 2, 6, 2); hb->setSpacing(6);
  m_programLaunchCommandEdit = new QLineEdit(bar); m_programLaunchCommandEdit->setObjectName(QStringLiteral("programLaunchCommandEdit")); m_programLaunchCommandEdit->setReadOnly(true);
  m_programLaunchCommandEdit->setToolTip(tr("Resolved MPI / debugger launch command for the current session"));
  auto* copyBtn = new QPushButton(tr("Copy Cmd"), bar); copyBtn->setObjectName(QStringLiteral("programOutputCopyCmdBtn")); copyBtn->setToolTip(tr("Copy launch command to clipboard"));
  auto* clearBtn = new QPushButton(tr("Clear"), bar); clearBtn->setObjectName(QStringLiteral("programOutputClearBtn")); clearBtn->setToolTip(tr("Clear program output log"));
  m_programOutputRankFilter = new QComboBox(bar); m_programOutputRankFilter->addItem(QStringLiteral("All Ranks"), -1); m_programOutputRankFilter->setToolTip(tr("Filter program stdout/stderr by MPI rank"));
  hb->addWidget(new QLabel(tr("CMD:"), bar)); hb->addWidget(m_programLaunchCommandEdit, 1); hb->addWidget(copyBtn); hb->addWidget(m_programOutputRankFilter); hb->addWidget(clearBtn);
  m_programOutputView = new QPlainTextEdit(page); m_programOutputView->setObjectName(QStringLiteral("programOutputView")); m_programOutputView->setReadOnly(true);
  // Disable undo/redo and wrapping and coalesce burst inserts at 60 FPS so 8-rank stdout never jitters.
  m_programOutputView->setUndoRedoEnabled(false); m_programOutputView->setMaximumBlockCount(10000); m_programOutputView->setWordWrapMode(QTextOption::NoWrap); m_programOutputView->setFont(gridlock::core::ThemeManager::codeFont());
  m_programOutputFlushTimer = new QTimer(this); m_programOutputFlushTimer->setSingleShot(true); m_programOutputFlushTimer->setInterval(16);
  connect(m_programOutputFlushTimer, &QTimer::timeout, this, &MainWindow::flushProgramOutputBatch);
  connect(copyBtn, &QPushButton::clicked, this, [this]() { if (m_programLaunchCommandEdit) QApplication::clipboard()->setText(m_programLaunchCommandEdit->text()); });
  connect(clearBtn, &QPushButton::clicked, this, [this]() { m_programOutputLines.clear(); m_pendingProgramOutputBatch.clear(); if (m_programOutputFlushTimer) m_programOutputFlushTimer->stop(); if (m_programOutputView) m_programOutputView->clear(); });
  // Rebuild filtered viewport in one pass while preserving user scroll position when scrolled up.
  connect(m_programOutputRankFilter, &QComboBox::currentIndexChanged, this, [this]() {
    if (!m_programOutputView || !m_programOutputRankFilter) return;
    if (m_programOutputFlushTimer) m_programOutputFlushTimer->stop();
    m_pendingProgramOutputBatch.clear(); QStringList match; const int w = m_programOutputRankFilter->currentData().toInt();
    for (const auto& e : m_programOutputLines) if (w < 0 || e.first == w) match << e.second;
    QScrollBar* sb = m_programOutputView->verticalScrollBar(); const int pv = sb ? sb->value() : 0; const bool stick = sb && (pv >= sb->maximum() - 8);
    m_programOutputView->setUpdatesEnabled(false); m_programOutputView->setPlainText(match.join(QLatin1Char('\n')));
    m_programOutputView->setUpdatesEnabled(true); if (sb) sb->setValue(stick ? sb->maximum() : pv);
  });
  lay->addWidget(bar); lay->addWidget(m_programOutputView, 1); return page;
}

/** @brief Clears buffered Program Output and populates the rank filter for a new launch. */
void MainWindow::syncProgramOutputForLaunch(int rankCount) {
  m_programOutputLines.clear(); m_pendingProgramOutputBatch.clear(); if (m_programOutputFlushTimer) m_programOutputFlushTimer->stop(); if (m_programOutputView) m_programOutputView->clear();
  if (m_programLaunchCommandEdit && m_coordinator) m_programLaunchCommandEdit->setText(m_coordinator->lastLaunchCommandSummary());
  if (!m_programOutputRankFilter) return;
  m_programOutputRankFilter->blockSignals(true); m_programOutputRankFilter->clear(); m_programOutputRankFilter->addItem(QStringLiteral("All Ranks"), -1);
  for (int r = 0; r < (std::max)(1, rankCount); ++r) { m_programOutputRankFilter->addItem(QStringLiteral("Rank %1").arg(r), r); } m_programOutputRankFilter->blockSignals(false);
  m_programOutputRankFilter->setVisible(rankCount > 1);
}

/** @brief Queues one or more cleaned rank stdout/stderr lines and arms the 16ms coalescing timer. */
void MainWindow::appendProgramOutput(int rank, const QString& text, bool isError) {
  const QString sanitized = gridlock::core::utils::WorkspaceSecurityGuard::sanitizeProcessOutput(text);
  const int filterRank = m_programOutputRankFilter ? m_programOutputRankFilter->currentData().toInt() : -1; bool queued = false;
  for (const QString& ln : sanitized.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
    const QString clean = ln.trimmed(); if (clean.isEmpty()) continue;
    const QString fmt = (rank < 0)
                            ? (clean.startsWith(QLatin1Char('[')) ? clean : QStringLiteral("[Diagnostics] %1").arg(clean))
                            : QStringLiteral("[Rank %1%2] %3").arg(rank).arg(isError ? QStringLiteral(" stderr") : QString()).arg(clean);
    m_programOutputLines.append(std::make_pair(rank, fmt));
    if (m_programOutputView && (filterRank < 0 || rank < 0 || filterRank == rank)) { m_pendingProgramOutputBatch.append(fmt); queued = true; }
  }
  // Cap retained line history and start the single-shot 60 FPS flush timer once per burst.
  if (m_programOutputLines.size() > 12000) m_programOutputLines.remove(0, m_programOutputLines.size() - 10000);
  if (queued && m_programOutputFlushTimer && !m_programOutputFlushTimer->isActive()) m_programOutputFlushTimer->start();
}

/** @brief Flushes pending Program Output lines in a single cursor insert while preserving scroll position. */
void MainWindow::flushProgramOutputBatch() {
  if (m_programOutputFlushTimer) m_programOutputFlushTimer->stop();
  if (!m_programOutputView || m_pendingProgramOutputBatch.isEmpty()) return;
  QScrollBar* sb = m_programOutputView->verticalScrollBar(); const int pv = sb ? sb->value() : 0; const bool stick = sb && (pv >= sb->maximum() - 8);
  const QString batch = m_pendingProgramOutputBatch.join(QLatin1Char('\n')); m_pendingProgramOutputBatch.clear();
  // Lock repaint during cursor insertion and keep scrolled-up viewport offsets pinned.
  m_programOutputView->setUpdatesEnabled(false); QTextCursor cur(m_programOutputView->document()); cur.movePosition(QTextCursor::End);
  cur.insertText(m_programOutputView->document()->isEmpty() ? batch : (QLatin1Char('\n') + batch));
  m_programOutputView->setUpdatesEnabled(true); if (sb) sb->setValue(stick ? sb->maximum() : pv);
}

void MainWindow::setVulkanInstance([[maybe_unused]] QVulkanInstance *inst) {}

}  // namespace gridlock::ui
