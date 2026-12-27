/**
 * @file MainWindowStatusAndConsole.cpp
 * @brief Status bar setup, seek-history navigation, bottom tool rail routing, screen placement, CLI launch, and Program Output console.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"

#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../../core/project/ProjectBuildFileResolver.hpp"
#include "../../core/utils/WorkspaceGitBranchProbe.hpp"
#include "../../core/utils/WorkspaceSecurityGuard.hpp"
#include "../EditorTabManager.hpp"
#include "../docks/BuildDiagnosticsDockWidget.hpp"
#include "../docks/FindInFilesDockWidget.hpp"
#include "../docks/ReferencesResultsWidget.hpp"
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
  if (m_state->debug.currentSeekOrPc == QStringLiteral("0x00000000") || m_state->debug.currentSeekOrPc.isEmpty()) m_state->debug.currentSeekOrPc = QStringLiteral("\u2014");
  m_state->chrome.statusTelemetryLabel = new ElidingStatusLabel(bar);
  m_state->chrome.statusTelemetryLabel->setObjectName(QStringLiteral("cutterStatusTelemetry"));
  m_state->chrome.statusTelemetryLabel->setAlignment(Qt::AlignVCenter | Qt::AlignLeft);
  m_state->chrome.statusTelemetryLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  m_state->chrome.statusTelemetryLabel->setMinimumWidth(0);
  bar->addWidget(m_state->chrome.statusTelemetryLabel, 1);

  m_state->chrome.statusVimPendingLabel = new QLabel(bar); m_state->chrome.statusVimPendingLabel->setObjectName(QStringLiteral("statusVimPendingKeys"));
  m_state->chrome.statusVimPendingLabel->setVisible(false); bar->addPermanentWidget(m_state->chrome.statusVimPendingLabel, 0);
  m_state->chrome.statusVimModeLabel = new QLabel(bar); m_state->chrome.statusVimModeLabel->setObjectName(QStringLiteral("statusVimModePill"));
  m_state->chrome.statusVimModeLabel->setVisible(false); bar->addPermanentWidget(m_state->chrome.statusVimModeLabel, 0);

  m_state->chrome.statusDiagnosticsBtn = new QToolButton(bar);
  m_state->chrome.statusDiagnosticsBtn->setObjectName(QStringLiteral("statusCodeDiagnosticsPill"));
  m_state->chrome.statusDiagnosticsBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  m_state->chrome.statusDiagnosticsBtn->setIconSize(QSize(13, 13));
  m_state->chrome.statusDiagnosticsBtn->setCursor(Qt::PointingHandCursor);
  m_state->chrome.statusDiagnosticsBtn->setFocusPolicy(Qt::NoFocus);
  connect(m_state->chrome.statusDiagnosticsBtn, &QToolButton::clicked, this, &MainWindow::toggleCodeDiagnosticsPanel);
  bar->addPermanentWidget(m_state->chrome.statusDiagnosticsBtn, 0);

  m_state->chrome.statusGitBranchLabel = new QLabel(bar); m_state->chrome.statusGitBranchLabel->setObjectName(QStringLiteral("cutterStatusGitBranch"));
  m_state->chrome.statusGitBranchLabel->setAlignment(Qt::AlignVCenter | Qt::AlignRight);
  m_state->chrome.statusGitBranchLabel->setVisible(false); bar->addPermanentWidget(m_state->chrome.statusGitBranchLabel, 0);

  m_state->chrome.gitBranchProbe = new gridlock::core::utils::WorkspaceGitBranchProbe(this);
  connect(m_state->chrome.gitBranchProbe, &gridlock::core::utils::WorkspaceGitBranchProbe::branchChanged,
          this, &MainWindow::updateGitBranchStatusBadge);
  syncVcsStatusConfig();
  m_state->chrome.gitBranchProbe->setWorkspaceRoot(m_state->debug.activeWorkspaceDir.isEmpty() ? QDir::currentPath() : m_state->debug.activeWorkspaceDir);

  updateStatusTelemetry(m_state->debug.currentSeekOrPc, m_state->debug.currentTargetState);
  updateVimStatusIndicator();
  updateCodeDiagnosticsUi();
}

/** @brief Returns true if backward address or editor jump history traversal is possible. */
bool MainWindow::canNavigateBack() const {
  const bool hasAddressBack = m_state->debug.seekHistoryIndex > 0;
  const bool hasEditorBack =
      m_state->chrome.editorTabManager != nullptr && m_state->chrome.editorTabManager->canJumpBack();
  return hasAddressBack || hasEditorBack;
}

/** @brief Returns true if forward address or editor jump history traversal is possible. */
bool MainWindow::canNavigateForward() const {
  const bool hasAddressForward =
      m_state->debug.seekHistoryIndex >= 0 &&
      m_state->debug.seekHistoryIndex + 1 < m_state->debug.seekHistory.size();
  const bool hasEditorForward =
      m_state->chrome.editorTabManager != nullptr && m_state->chrome.editorTabManager->canJumpForward();
  return hasAddressForward || hasEditorForward;
}

/** @brief Synchronizes enabled/disabled state of toolbar navigation buttons. */
void MainWindow::updateNavigationButtons() {
  if (m_state->chrome.navBackBtn) m_state->chrome.navBackBtn->setEnabled(canNavigateBack());
  if (m_state->chrome.navForwardBtn) m_state->chrome.navForwardBtn->setEnabled(canNavigateForward());
}

/** @brief Navigates backward in editor jump history (in Source mode) or address seek history. */
bool MainWindow::navigateBack() {
  const bool hasAddressBack = m_state->debug.seekHistoryIndex > 0;
  const bool hasEditorBack =
      m_state->chrome.editorTabManager != nullptr && m_state->chrome.editorTabManager->canJumpBack();
  if (!hasAddressBack && !hasEditorBack) return false;

  bool preferEditor = (m_state->zen.editorViewMode == EditorViewMode::SourceOnly);
  if (!preferEditor && m_state->zen.editorViewMode == EditorViewMode::SplitSourceAsm &&
      m_state->chrome.editorTabManager) {
    QWidget* fw = QApplication::focusWidget();
    if (fw && (fw == m_state->chrome.editorTabManager || m_state->chrome.editorTabManager->isAncestorOf(fw))) {
      preferEditor = true;
    }
  }
  if (hasEditorBack && (preferEditor || !hasAddressBack)) {
    const bool ok = m_state->chrome.editorTabManager->jumpBack();
    updateNavigationButtons();
    return ok;
  }

  --m_state->debug.seekHistoryIndex;
  m_state->debug.isNavigatingHistory = true;
  const bool ok = seekToAddressOrExpression(m_state->debug.seekHistory.at(m_state->debug.seekHistoryIndex));
  m_state->debug.isNavigatingHistory = false;
  updateNavigationButtons();
  return ok;
}

/** @brief Navigates forward in editor jump history (in Source mode) or address seek history. */
bool MainWindow::navigateForward() {
  const bool hasAddressForward =
      m_state->debug.seekHistoryIndex >= 0 &&
      m_state->debug.seekHistoryIndex + 1 < m_state->debug.seekHistory.size();
  const bool hasEditorForward =
      m_state->chrome.editorTabManager != nullptr && m_state->chrome.editorTabManager->canJumpForward();
  if (!hasAddressForward && !hasEditorForward) return false;

  bool preferEditor = (m_state->zen.editorViewMode == EditorViewMode::SourceOnly);
  if (!preferEditor && m_state->zen.editorViewMode == EditorViewMode::SplitSourceAsm &&
      m_state->chrome.editorTabManager) {
    QWidget* fw = QApplication::focusWidget();
    if (fw && (fw == m_state->chrome.editorTabManager || m_state->chrome.editorTabManager->isAncestorOf(fw))) {
      preferEditor = true;
    }
  }
  if (hasEditorForward && (preferEditor || !hasAddressForward)) {
    const bool ok = m_state->chrome.editorTabManager->jumpForward();
    updateNavigationButtons();
    return ok;
  }

  ++m_state->debug.seekHistoryIndex;
  m_state->debug.isNavigatingHistory = true;
  const bool ok = seekToAddressOrExpression(m_state->debug.seekHistory.at(m_state->debug.seekHistoryIndex));
  m_state->debug.isNavigatingHistory = false;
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
  if (!m_state->chrome.bottomTabs || tabIndex < 0 || tabIndex >= m_state->chrome.bottomTabs->count()) return {};
  const QWidget* page = m_state->chrome.bottomTabs->widget(tabIndex);
  if (const QString lazyGroup = effectiveTabToolGroup(page); !lazyGroup.isEmpty()) return lazyGroup;
  if (page == m_state->chrome.terminalDock) return QStringLiteral("Terminal");
  if (page == m_state->chrome.gitDockWidget ||
      (page && page->objectName() == QStringLiteral("GitDockWidget"))) {
    return QStringLiteral("Git");
  }
  if (page == m_state->chrome.referenceManualWidget || page == m_state->chrome.spackManager) {
    return QStringLiteral("Docs");
  }
  if (page == m_state->chrome.openMpInspectorWidget || page == m_state->chrome.osThreadsView) return QStringLiteral("Threading");
  if (page == m_state->chrome.mpiDiagnosticsWidget) return QStringLiteral("MPI");
  if (page == m_state->chrome.buildDiagnosticsDock || page == m_state->chrome.codeDiagnosticsPanel ||
      page == m_state->chrome.findInFilesDock || page == m_state->chrome.referencesResultsWidget ||
      (page && (page->objectName() == QStringLiteral("BuildDiagnosticsDock") ||
                page->objectName() == QStringLiteral("CodeDiagnosticsDock") ||
                page->objectName() == QStringLiteral("FindInFilesDock") ||
                page->objectName() == QStringLiteral("ReferencesResultsWidget") ||
                page->objectName() == QStringLiteral("ProgramOutputDock")))) {
    return QStringLiteral("Build");
  }
  if (page == m_state->chrome.gdbConsoleWidget || page == m_state->chrome.memView || page == m_state->chrome.expressionEvaluatorWidget ||
      (page && (page->objectName() == QStringLiteral("GdbConsoleWidget") ||
                page->objectName() == QStringLiteral("MemViewDock") ||
                page->objectName() == QStringLiteral("ExpressionEvaluatorDock")))) {
    return QStringLiteral("Debug");
  }
  const QString title = m_state->chrome.bottomTabs->tabText(tabIndex);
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
      title.compare(QStringLiteral("References"), Qt::CaseInsensitive) == 0 ||
      title.contains(QStringLiteral("Program Output"), Qt::CaseInsensitive)) {
    return QStringLiteral("Build");
  }
  return QStringLiteral("Debug");
}

/**
 * @brief Updates the Build tab title inside BottomConsoleTabs with live error/warning count badge.
 */
void MainWindow::updateBuildTabTitle() {
  if (!m_state->chrome.bottomTabs || !m_state->chrome.buildDiagnosticsDock) return;
  const int idx = m_state->chrome.bottomTabs->indexOf(m_state->chrome.buildDiagnosticsDock);
  if (idx < 0) return;
  const int total = m_state->chrome.buildDiagnosticsDock->errorCount() + m_state->chrome.buildDiagnosticsDock->warningCount();
  m_state->chrome.bottomTabs->setTabText(idx, total > 0 ? tr("Build (%1)").arg(total) : tr("Build"));
}

/**
 * @brief Synchronizes the bottom tool rail button state with the specified tab index.
 * @param tabIndex Selected tab index in m_bottomTabs.
 */
void MainWindow::syncBottomToolRailToTab(int tabIndex) {
  const QString grp = bottomToolGroupForTabIndex(tabIndex);
  if (!grp.isEmpty() && grp != m_state->zen.activeBottomToolGroup) {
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
  m_state->zen.preferredMonitorHint = monitorHint.trimmed();
  if (m_state->zen.preferredMonitorHint.isEmpty()) { setAttribute(Qt::WA_ShowWithoutActivating, false); return; }
  setAttribute(Qt::WA_ShowWithoutActivating, openUnfocused);
  if (QScreen* target = resolvePreferredScreen(m_state->zen.preferredMonitorHint)) {
    if (target != QGuiApplication::primaryScreen()) {
      setScreen(target);
      if (windowHandle()) windowHandle()->setScreen(target);
      move(target->availableGeometry().topLeft());
    }
  }
}

/** @brief Updates automatic `Stop at main()` launch behavior and syncs `#launchOptionsStopAtMainCheck`. */
void MainWindow::setStopAtMainOnLaunch(bool enabled) {
  m_state->debug.stopAtMainOnLaunch = enabled; m_state->debug.stopAtMainExplicit = true; m_state->debug.sessionRestoredEmptyBps = false;
  if (m_state->chrome.launchOptionsStopAtMainCheck) { QSignalBlocker b(m_state->chrome.launchOptionsStopAtMainCheck); m_state->chrome.launchOptionsStopAtMainCheck->setChecked(enabled); }
  QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat); s.setValue(QStringLiteral("debugger/stopOnEntry"), enabled);
}

/** @brief Applies CLI `<binary_or_workspace_dir>` and `-- <program_args...>` into the active workspace and `ProjectSettings`. */
bool MainWindow::applyCliLaunchOptions(const QString& targetPath, const QStringList& programArgs) {
  bool ok = false; const QString rawTarget = targetPath.trimmed(); QString resolvedFile;
  if (!rawTarget.isEmpty()) {
    const QFileInfo rawFi(rawTarget); const QFileInfo fi(rawFi.exists() ? rawFi.absoluteFilePath() : resolveWorkspacePath(rawTarget));
    if (fi.exists() && fi.isDir()) { ok = switchWorkspaceDirectory(fi.absoluteFilePath()); }
    else if (fi.exists() && fi.isFile() && programArgs.isEmpty() &&
             gridlock::core::ProjectBuildFileResolver::isKnownBuildFileName(fi.absoluteFilePath())) {
      ok = openProjectFromBuildFile(fi.absoluteFilePath());
      return ok;
    }
    else if (fi.exists() && fi.isFile()) {
      resolvedFile = fi.absoluteFilePath(); QDir wsDir = fi.dir();
      if (wsDir.dirName().startsWith(QStringLiteral("build"), Qt::CaseInsensitive)) wsDir.cdUp();
      if (wsDir.exists() && m_state->debug.activeWorkspaceDir != wsDir.absolutePath()) switchWorkspaceDirectory(wsDir.absolutePath());
      if (m_state->chrome.targetSelector && !selectTargetByName(resolvedFile)) {
        const QString lbl = QStringLiteral("%1 (%2)").arg(fi.fileName(), fi.suffix().isEmpty() ? QStringLiteral("ELF") : QStringLiteral("Source"));
        m_state->chrome.targetSelector->blockSignals(true); m_state->chrome.targetSelector->insertItem(0, lbl, resolvedFile); m_state->chrome.targetSelector->blockSignals(false);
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
    if (!programArgs.isEmpty() && m_state->chrome.launchOptionsArgsEdit) { QSignalBlocker b(m_state->chrome.launchOptionsArgsEdit); m_state->chrome.launchOptionsArgsEdit->setText(ps.targetArguments); }
    syncCoordinatorWithConfig(); ok = true;
  }
  return ok;
}

/** @brief Launches a multi-rank MPI debugging session through the unified `startTargetWorkflow()` pipeline. */
void MainWindow::startDebuggingSession(const QString &binaryPath, int ranks) {
  m_state->debug.sessionRestoredEmptyBps = false;
  if (ranks > 0 && m_state->chrome.rankCountSpin) { m_state->chrome.rankCountSpin->setValue(std::clamp(ranks, 1, 256)); }
  const QString resolvedBin = binaryPath.trimmed().isEmpty() ? QString() : resolveWorkspacePath(binaryPath.trimmed());
  if (!resolvedBin.isEmpty() && QFileInfo::exists(resolvedBin) && QFileInfo(resolvedBin).isFile()) {
    m_state->debug.previewFixtureOnly = false;
    auto &cfg = gridlock::core::ConfigManager::instance(); auto ps = cfg.loadProjectSettings();
    ps.targetBinary = resolvedBin.toStdString(); if (ranks > 0) ps.mpiRanks = ranks; cfg.saveProjectSettings(ps);
    if (m_state->chrome.targetSelector && !selectTargetByName(resolvedBin)) {
      m_state->chrome.targetSelector->blockSignals(true); m_state->chrome.targetSelector->insertItem(0, QStringLiteral("%1 (ELF)").arg(QFileInfo(resolvedBin).fileName()), resolvedBin); m_state->chrome.targetSelector->blockSignals(false);
      selectTargetByName(resolvedBin);
    }
  }
  startTargetWorkflow();
  updateDebugToolbarState();
}

/** @brief Builds the Program Output bottom tab with read-only launch command banner and batched stdout view. */
QWidget* MainWindow::createProgramOutputTab() {
  auto* page = new QWidget(m_state->chrome.bottomTabs); page->setObjectName(QStringLiteral("ProgramOutputDock")); auto* lay = new QVBoxLayout(page); lay->setContentsMargins(0, 0, 0, 0); lay->setSpacing(0);
  const int barMinH = (std::max)(28, QFontMetrics(gridlock::core::ThemeManager::uiFont()).height() + 10);
  auto* bar = new QWidget(page); bar->setMinimumHeight(barMinH); auto* hb = new QHBoxLayout(bar); hb->setContentsMargins(6, 2, 6, 2); hb->setSpacing(6);
  m_state->chrome.programLaunchCommandEdit = new QLineEdit(bar); m_state->chrome.programLaunchCommandEdit->setObjectName(QStringLiteral("programLaunchCommandEdit")); m_state->chrome.programLaunchCommandEdit->setReadOnly(true);
  m_state->chrome.programLaunchCommandEdit->setToolTip(tr("Resolved MPI / debugger launch command for the current session"));
  auto* copyBtn = new QPushButton(tr("Copy Cmd"), bar); copyBtn->setObjectName(QStringLiteral("programOutputCopyCmdBtn")); copyBtn->setToolTip(tr("Copy launch command to clipboard"));
  auto* clearBtn = new QPushButton(tr("Clear"), bar); clearBtn->setObjectName(QStringLiteral("programOutputClearBtn")); clearBtn->setToolTip(tr("Clear program output log"));
  m_state->chrome.programOutputRankFilter = new QComboBox(bar); m_state->chrome.programOutputRankFilter->addItem(QStringLiteral("All Ranks"), -1); m_state->chrome.programOutputRankFilter->setToolTip(tr("Filter program stdout/stderr by MPI rank"));
  hb->addWidget(new QLabel(tr("CMD:"), bar)); hb->addWidget(m_state->chrome.programLaunchCommandEdit, 1); hb->addWidget(copyBtn); hb->addWidget(m_state->chrome.programOutputRankFilter); hb->addWidget(clearBtn);
  m_state->chrome.programOutputView = new QPlainTextEdit(page); m_state->chrome.programOutputView->setObjectName(QStringLiteral("programOutputView")); m_state->chrome.programOutputView->setReadOnly(true);
  // Disable undo/redo and wrapping and coalesce burst inserts at 60 FPS so 8-rank stdout never jitters.
  m_state->chrome.programOutputView->setUndoRedoEnabled(false); m_state->chrome.programOutputView->setMaximumBlockCount(10000); m_state->chrome.programOutputView->setWordWrapMode(QTextOption::NoWrap); m_state->chrome.programOutputView->setFont(gridlock::core::ThemeManager::codeFont());
  m_state->chrome.programOutputFlushTimer = new QTimer(this); m_state->chrome.programOutputFlushTimer->setSingleShot(true); m_state->chrome.programOutputFlushTimer->setInterval(16);
  connect(m_state->chrome.programOutputFlushTimer, &QTimer::timeout, this, &MainWindow::flushProgramOutputBatch);
  connect(copyBtn, &QPushButton::clicked, this, [this]() { if (m_state->chrome.programLaunchCommandEdit) QApplication::clipboard()->setText(m_state->chrome.programLaunchCommandEdit->text()); });
  connect(clearBtn, &QPushButton::clicked, this, [this]() { m_state->chrome.programOutputLines.clear(); m_state->chrome.pendingProgramOutputBatch.clear(); if (m_state->chrome.programOutputFlushTimer) m_state->chrome.programOutputFlushTimer->stop(); if (m_state->chrome.programOutputView) m_state->chrome.programOutputView->clear(); });
  // Rebuild filtered viewport in one pass while preserving user scroll position when scrolled up.
  connect(m_state->chrome.programOutputRankFilter, &QComboBox::currentIndexChanged, this, [this]() {
    if (!m_state->chrome.programOutputView || !m_state->chrome.programOutputRankFilter) return;
    if (m_state->chrome.programOutputFlushTimer) m_state->chrome.programOutputFlushTimer->stop();
    m_state->chrome.pendingProgramOutputBatch.clear(); QStringList match; const int w = m_state->chrome.programOutputRankFilter->currentData().toInt();
    for (const auto& e : m_state->chrome.programOutputLines) if (w < 0 || e.first == w) match << e.second;
    QScrollBar* sb = m_state->chrome.programOutputView->verticalScrollBar(); const int pv = sb ? sb->value() : 0; const bool stick = sb && (pv >= sb->maximum() - 8);
    m_state->chrome.programOutputView->setUpdatesEnabled(false); m_state->chrome.programOutputView->setPlainText(match.join(QLatin1Char('\n')));
    m_state->chrome.programOutputView->setUpdatesEnabled(true); if (sb) sb->setValue(stick ? sb->maximum() : pv);
  });
  lay->addWidget(bar); lay->addWidget(m_state->chrome.programOutputView, 1); return page;
}

/** @brief Clears buffered Program Output and populates the rank filter for a new launch. */
void MainWindow::syncProgramOutputForLaunch(int rankCount) {
  m_state->chrome.programOutputLines.clear(); m_state->chrome.pendingProgramOutputBatch.clear(); if (m_state->chrome.programOutputFlushTimer) m_state->chrome.programOutputFlushTimer->stop(); if (m_state->chrome.programOutputView) m_state->chrome.programOutputView->clear();
  if (m_state->chrome.programLaunchCommandEdit && m_state->debug.coordinator) m_state->chrome.programLaunchCommandEdit->setText(m_state->debug.coordinator->lastLaunchCommandSummary());
  if (!m_state->chrome.programOutputRankFilter) return;
  m_state->chrome.programOutputRankFilter->blockSignals(true); m_state->chrome.programOutputRankFilter->clear(); m_state->chrome.programOutputRankFilter->addItem(QStringLiteral("All Ranks"), -1);
  for (int r = 0; r < (std::max)(1, rankCount); ++r) { m_state->chrome.programOutputRankFilter->addItem(QStringLiteral("Rank %1").arg(r), r); } m_state->chrome.programOutputRankFilter->blockSignals(false);
  m_state->chrome.programOutputRankFilter->setVisible(rankCount > 1);
}

/** @brief Queues one or more cleaned rank stdout/stderr lines and arms the 16ms coalescing timer. */
void MainWindow::appendProgramOutput(int rank, const QString& text, bool isError) {
  const QString sanitized = gridlock::core::utils::WorkspaceSecurityGuard::sanitizeProcessOutput(text);
  const int filterRank = m_state->chrome.programOutputRankFilter ? m_state->chrome.programOutputRankFilter->currentData().toInt() : -1; bool queued = false;
  for (const QString& ln : sanitized.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
    const QString clean = ln.trimmed(); if (clean.isEmpty()) continue;
    const QString fmt = (rank < 0)
                            ? (clean.startsWith(QLatin1Char('[')) ? clean : QStringLiteral("[Diagnostics] %1").arg(clean))
                            : QStringLiteral("[Rank %1%2] %3").arg(rank).arg(isError ? QStringLiteral(" stderr") : QString()).arg(clean);
    m_state->chrome.programOutputLines.append(std::make_pair(rank, fmt));
    if (m_state->chrome.programOutputView && (filterRank < 0 || rank < 0 || filterRank == rank)) { m_state->chrome.pendingProgramOutputBatch.append(fmt); queued = true; }
  }
  // Cap retained line history and start the single-shot 60 FPS flush timer once per burst.
  if (m_state->chrome.programOutputLines.size() > 12000) m_state->chrome.programOutputLines.remove(0, m_state->chrome.programOutputLines.size() - 10000);
  if (queued && m_state->chrome.programOutputFlushTimer && !m_state->chrome.programOutputFlushTimer->isActive()) m_state->chrome.programOutputFlushTimer->start();
}

/** @brief Flushes pending Program Output lines in a single cursor insert while preserving scroll position. */
void MainWindow::flushProgramOutputBatch() {
  if (m_state->chrome.programOutputFlushTimer) m_state->chrome.programOutputFlushTimer->stop();
  if (!m_state->chrome.programOutputView || m_state->chrome.pendingProgramOutputBatch.isEmpty()) return;
  QScrollBar* sb = m_state->chrome.programOutputView->verticalScrollBar(); const int pv = sb ? sb->value() : 0; const bool stick = sb && (pv >= sb->maximum() - 8);
  const QString batch = m_state->chrome.pendingProgramOutputBatch.join(QLatin1Char('\n')); m_state->chrome.pendingProgramOutputBatch.clear();
  // Lock repaint during cursor insertion and keep scrolled-up viewport offsets pinned.
  m_state->chrome.programOutputView->setUpdatesEnabled(false); QTextCursor cur(m_state->chrome.programOutputView->document()); cur.movePosition(QTextCursor::End);
  cur.insertText(m_state->chrome.programOutputView->document()->isEmpty() ? batch : (QLatin1Char('\n') + batch));
  m_state->chrome.programOutputView->setUpdatesEnabled(true); if (sb) sb->setValue(stick ? sb->maximum() : pv);
}

}  // namespace gridlock::ui
