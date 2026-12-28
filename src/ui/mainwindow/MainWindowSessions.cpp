/**
 * @file MainWindowSessions.cpp
 * @brief TOML session I/O, periodic auto-save, recent-session history, named snapshots, and CLI automation options.
 *
 * Implements explicit TOML session save/load, dirty-tracked 5-minute periodic session
 * auto-save, File -> Recent Sessions menu rebuilding, named workspace session snapshots,
 * and startup CLI automation option application.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"

#include <algorithm>
#include <optional>

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QMenu>
#include <QProcess>
#include <QScopedValueRollback>
#include <QSpinBox>
#include <QStatusBar>
#include <QTabBar>
#include <QTimer>

#include "../../core/execution_control/EventPointRegistry.hpp"
#include "../../core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../core/managers/BreakpointManager.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/project/ProjectBuildFileResolver.hpp"
#include "../../core/managers/SessionManager.hpp"
#include "../EditorTabManager.hpp"
#include "../dialogs/graph/PointerGraphDialog.hpp"
#include "../dialogs/project/OpenProjectWindowDialog.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../widgets/explorer/ProjectExplorerWidget.hpp"
#include "../widgets/mpi/DifferentialGrid.hpp"

namespace gridlock::ui {

namespace {
bool parseSessionBreakpointSpec(const QString& spec, QString* outFile, int* outLine) {
    const int colon = spec.lastIndexOf(QLatin1Char(':'));
    if (colon <= 0 || colon + 1 >= spec.size()) return false;
    const QString file = spec.left(colon).trimmed();
    bool ok = false;
    const int line = spec.mid(colon + 1).trimmed().toInt(&ok);
    if (file.isEmpty() || !ok || line <= 0) return false;
    if (outFile) *outFile = file;
    if (outLine) *outLine = line;
    return true;
}
}  // namespace

/** @brief Saves current session breakpoints, watch variables, and active ranks to TOML. */
void MainWindow::saveSessionAs() {
    const QString filePath = QFileDialog::getSaveFileName(
        this, "Save Session", QDir::currentPath(), "TOML Files (*.toml)");
    if (filePath.isEmpty()) return;

    gridlock::core::managers::SessionState state;
    if (m_state->chrome.differentialGrid) {
        for (const auto& w : m_state->chrome.differentialGrid->getWatchExpressions()) {
            state.watchedVariables.push_back(QString::fromStdString(w));
        }
    }
    QStringList sortedBpFiles = m_state->debug.persistentBreakpoints.keys();
    std::sort(sortedBpFiles.begin(), sortedBpFiles.end());
    for (const QString& fileKey : sortedBpFiles) {
        QList<int> sortedLines = m_state->debug.persistentBreakpoints.value(fileKey).values();
        std::sort(sortedLines.begin(), sortedLines.end());
        for (int line : sortedLines) {
            state.activeBreakpoints.push_back(QString("%1:%2").arg(fileKey).arg(line));
        }
    }
    state.selectedRanks.push_back(m_state->debug.focusedRank);
    if (!gridlock::core::managers::SessionManager::instance().saveSession(filePath, state)) {
        if (statusBar()) {
            statusBar()->showMessage(tr("Failed to save session to '%1'.").arg(filePath), 5000);
        }
        return;
    }
    m_state->debug.sessionDirty = false;
    if (statusBar()) {
        statusBar()->showMessage(tr("Saved session to '%1'.").arg(filePath), 3000);
    }
}

void MainWindow::setupSessionAutoSaveTimer() {
    if (m_state->debug.sessionAutoSaveTimer) return;
    m_state->debug.sessionAutoSaveTimer = new QTimer(this);
    m_state->debug.sessionAutoSaveTimer->setObjectName(QStringLiteral("sessionAutoSaveTimer"));
    m_state->debug.sessionAutoSaveTimer->setInterval(5 * 60 * 1000);
    connect(m_state->debug.sessionAutoSaveTimer, &QTimer::timeout, this, &MainWindow::runSessionAutoSaveTick);

    if (m_state->chrome.editorTabManager) {
        connect(m_state->chrome.editorTabManager, &EditorTabManager::currentChanged, this, [this](int) { markSessionDirty(); });
        connect(m_state->chrome.editorTabManager, &EditorTabManager::sourceViewCreated, this, [this](SourceCodeView*) { markSessionDirty(); });
        connect(m_state->chrome.editorTabManager, &EditorTabManager::splitStateChanged, this, [this](bool, Qt::Orientation) { markSessionDirty(); });
        connect(m_state->chrome.editorTabManager, &EditorTabManager::breakpointToggled, this, [this](const QString&, int, bool, const QString&) { markSessionDirty(); });
        for (QTabBar* tb : m_state->chrome.editorTabManager->findChildren<QTabBar*>()) {
            if (!tb) continue;
            connect(tb, &QTabBar::tabMoved, this, [this](int, int) { markSessionDirty(); });
            connect(tb, &QTabBar::tabCloseRequested, this, [this](int) { markSessionDirty(); });
        }
    }
    if (m_state->chrome.differentialGrid) {
        connect(m_state->chrome.differentialGrid, &DifferentialGrid::watchVariableAdded, this, [this](const QString&) { markSessionDirty(); });
        connect(m_state->chrome.differentialGrid, &DifferentialGrid::watchVariableRemoved, this, [this](const QString&) { markSessionDirty(); });
    }
    connect(&gridlock::core::execution::EventPointRegistry::instance(),
            &gridlock::core::execution::EventPointRegistry::registryChanged, this, [this]() { markSessionDirty(); });
    connect(&gridlock::core::BreakpointManager::instance(),
            &gridlock::core::BreakpointManager::breakpointsChanged, this, [this]() { markSessionDirty(); });
    if (m_state->chrome.executionScopeCombo) {
        connect(m_state->chrome.executionScopeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) { markSessionDirty(); });
    }
    m_state->debug.sessionDirty = false;
    m_state->debug.sessionAutoSaveTimer->start();
}

void MainWindow::markSessionDirty() {
    if (m_state->debug.isShuttingDown || m_state->debug.isClosing || m_state->debug.switchingWorkspace ||
        m_state->debug.restoringEventPoints || m_state->debug.restoringSessionState) {
        return;
    }
    m_state->debug.sessionDirty = true;
}

bool MainWindow::runSessionAutoSaveTick() {
    if (!m_state->debug.sessionDirty || m_state->debug.activeWorkspaceDir.trimmed().isEmpty() ||
        m_state->debug.isShuttingDown || m_state->debug.isClosing || m_state->debug.switchingWorkspace) {
        return false;
    }
    if (saveSession(false)) {
        m_state->debug.sessionDirty = false;
        return true;
    }
    return false;
}

/** @brief Loads a persisted TOML debug session file and synchronizes views. */
void MainWindow::loadSession() {
    const QString filePath = QFileDialog::getOpenFileName(
        this, "Load Session", QDir::currentPath(), "TOML Files (*.toml)");
    if (filePath.isEmpty()) return;

    const auto optState = gridlock::core::managers::SessionManager::instance().loadSession(filePath);
    if (!optState) return;
    QScopedValueRollback<bool> restoreGuard(m_state->debug.restoringSessionState, true);
    const auto& state = *optState;

    if (m_state->chrome.differentialGrid) {
        m_state->chrome.differentialGrid->clearWatches();
        for (const auto& w : state.watchedVariables) {
            m_state->chrome.differentialGrid->addVariableColumn(w);
        }
    }

    m_state->debug.persistentBreakpoints.clear();
    m_state->debug.breakpointRankMeta.clear();
    if (m_state->debug.coordinator) m_state->debug.coordinator->clearBreakpoints();
    for (const auto& bp : state.activeBreakpoints) {
        QString file;
        int line = 0;
        if (parseSessionBreakpointSpec(bp, &file, &line)) {
            const QString absFile = QFileInfo(file).absoluteFilePath();
            m_state->debug.persistentBreakpoints[absFile].insert(line);
            if (m_state->debug.coordinator) m_state->debug.coordinator->setBreakpoint(absFile, line, QString(), -1);
        }
    }
    if (m_state->chrome.editorTabManager) {
        for (SourceCodeView* view : m_state->chrome.editorTabManager->openViews()) {
            if (!view || view->currentFile().isEmpty()) continue;
            const QString absPath = QFileInfo(view->currentFile()).absoluteFilePath();
            view->setBreakpoints(m_state->debug.persistentBreakpoints.value(absPath));
            syncTabBreakpointMetadata(view);
        }
    }
    refreshBreakpointsDock();

    if (!state.selectedRanks.empty()) {
        setFocusedRank(state.selectedRanks.front());
    }
    m_state->debug.sessionDirty = false;
}

/** @brief Records a workspace or TOML session path into recent-session history and refreshes File -> Recent Sessions. */
void MainWindow::recordRecentWorkspace(const QString& path) {
    if (!path.isEmpty()) {
        gridlock::core::ConfigManager::instance().recordRecentSession(path);
        gridlock::core::managers::SessionManager::instance().addRecentSession(path);
    }
    rebuildRecentSessionsMenu();
}

/** @brief Rebuilds the File -> Recent Sessions submenu from ConfigManager and SessionManager history. */
void MainWindow::rebuildRecentSessionsMenu() {
    if (!m_state->chrome.recentSessionsMenu) return;
    m_state->chrome.recentSessionsMenu->clear();
    QStringList entries = gridlock::core::ConfigManager::instance().recentSessions();
    for (const QString& p : gridlock::core::managers::SessionManager::instance().recentSessions()) {
        if (QFileInfo::exists(p) && !entries.contains(p) && entries.size() < 10) entries.append(p);
    }
    for (const QString& path : entries) {
        const QFileInfo fi(path);
        QString label = fi.isDir() ? QDir(path).dirName() : fi.completeBaseName();
        label.replace(QLatin1Char('_'), QLatin1Char(' '));
        if (label.trimmed().isEmpty()) label = QStringLiteral("Workspace Session");
        QAction* act = m_state->chrome.recentSessionsMenu->addAction(label);
        act->setData(path);
        act->setToolTip(path);
        connect(act, &QAction::triggered, this, [this, path]() {
            const QFileInfo fiPath(path);
            if (fiPath.isFile() && !path.endsWith(QStringLiteral(".toml"), Qt::CaseInsensitive)) {
                if (!loadBinaryTarget(path)) {
                    loadSourceFile(path);
                }
                return;
            }
            bool openedInNewWindow = false;
            if (!openWorkspaceWithWindowChoice(path, QString(), &openedInNewWindow) || openedInNewWindow) {
                return;
            }
            const QString toml = fiPath.isDir() ? QDir(path).filePath(QStringLiteral(".gridlock/workspace.toml")) : path;
            const auto opt = QFileInfo::exists(toml) ? gridlock::core::managers::SessionManager::instance().loadSession(toml) : std::nullopt;
            if (!opt.has_value()) {
                return;
            }
            if (m_state->chrome.differentialGrid) {
                m_state->chrome.differentialGrid->clearWatches();
                for (const auto& w : opt->watchedVariables) m_state->chrome.differentialGrid->addVariableColumn(w);
            }
            m_state->debug.persistentBreakpoints.clear();
            m_state->debug.breakpointRankMeta.clear();
            for (const auto& bp : opt->activeBreakpoints) {
                QString file;
                int line = 0;
                if (!parseSessionBreakpointSpec(bp, &file, &line)) continue;
                m_state->debug.persistentBreakpoints[QFileInfo(file).absoluteFilePath()].insert(line);
            }
            if (m_state->chrome.editorTabManager) {
                for (SourceCodeView* v : m_state->chrome.editorTabManager->openViews()) {
                    if (!v || v->currentFile().isEmpty()) continue;
                    v->setBreakpoints(m_state->debug.persistentBreakpoints.value(QFileInfo(v->currentFile()).absoluteFilePath()));
                    syncTabBreakpointMetadata(v);
                }
            }
            refreshBreakpointsDock();
        });
    }
    if (entries.isEmpty()) {
        m_state->chrome.recentSessionsMenu->addAction(tr("(No Recent Sessions)"))->setEnabled(false);
        return;
    }
    m_state->chrome.recentSessionsMenu->addSeparator();
    connect(m_state->chrome.recentSessionsMenu->addAction(tr("Clear Recent Sessions")), &QAction::triggered, this, [this]() {
        gridlock::core::ConfigManager::instance().clearRecentSessions();
        gridlock::core::managers::SessionManager::instance().clearRecentSessions();
        rebuildRecentSessionsMenu();
    });
}

bool MainWindow::saveNamedSessionSnapshot(const QString& name, bool showStatusMessage) {
    if (!gridlock::core::managers::SessionManager::isValidSnapshotName(name)) return false;
    const QString wsRoot = !m_state->debug.activeWorkspaceDir.isEmpty()
                               ? m_state->debug.activeWorkspaceDir
                               : (m_state->chrome.projectExplorerWidget ? m_state->chrome.projectExplorerWidget->rootPath() : QDir::currentPath());
    gridlock::core::managers::SessionState state;
    if (m_state->chrome.differentialGrid) {
        for (const auto& w : m_state->chrome.differentialGrid->getWatchExpressions()) state.watchedVariables.push_back(QString::fromStdString(w));
    }
    QStringList sortedSnapFiles = m_state->debug.persistentBreakpoints.keys();
    std::sort(sortedSnapFiles.begin(), sortedSnapFiles.end());
    for (const QString& fileKey : sortedSnapFiles) {
        const QFileInfo fi(fileKey);
        const QString absPath = fi.absoluteFilePath();
        const QString canonPath = fi.canonicalFilePath().isEmpty() ? absPath : fi.canonicalFilePath();
        const auto metaMap = m_state->debug.breakpointRankMeta.contains(absPath) ? m_state->debug.breakpointRankMeta.value(absPath)
                                                                    : m_state->debug.breakpointRankMeta.value(canonPath);
        QList<int> sortedLines = m_state->debug.persistentBreakpoints.value(fileKey).values();
        std::sort(sortedLines.begin(), sortedLines.end());
        for (int line : sortedLines) {
            state.activeBreakpoints.push_back(QStringLiteral("%1:%2").arg(absPath).arg(line));
            const auto m = metaMap.value(line);
            gridlock::core::managers::SessionBreakpoint bp;
            bp.file = absPath;
            bp.line = line;
            bp.enabled = m.enabled;
            bp.condition = m.condition;
            bp.ignoreCount = m.ignoreCount;
            bp.logMessage = m.logMessage;
            if (m.rankFilter >= 0) bp.rankFilter.push_back(m.rankFilter);
            state.breakpoints.push_back(std::move(bp));
        }
    }
    if (m_state->dialogs.pointerGraphDialog) {
        for (const QString& root : m_state->dialogs.pointerGraphDialog->pinnedRootExpressions()) state.pinnedGraphRoots.push_back(root);
    }
    state.selectedRanks.push_back(m_state->debug.focusedRank);
    const auto proj = gridlock::core::ConfigManager::instance().projectSettings();
    state.targetBinary = QString::fromStdString(proj.targetBinary);
    state.workingDirectory = QString::fromStdString(proj.workingDirectory);
    state.rankCount = m_state->chrome.rankCountSpin ? m_state->chrome.rankCountSpin->value() : (std::max)(1, proj.mpiRanks);
    const bool ok = gridlock::core::managers::SessionManager::instance().saveNamedSnapshot(wsRoot, name, state);
    if (ok && showStatusMessage && statusBar()) {
        statusBar()->showMessage(QStringLiteral("Saved session snapshot '%1'").arg(name), 3000);
    }
    return ok;
}

bool MainWindow::loadNamedSessionSnapshot(const QString& name, bool showStatusMessage) {
    const QString wsRoot = !m_state->debug.activeWorkspaceDir.isEmpty()
                               ? m_state->debug.activeWorkspaceDir
                               : (m_state->chrome.projectExplorerWidget ? m_state->chrome.projectExplorerWidget->rootPath() : QDir::currentPath());
    const auto opt = gridlock::core::managers::SessionManager::instance().loadNamedSnapshot(wsRoot, name);
    if (!opt) return false;
    const auto& state = *opt;
    if (m_state->chrome.differentialGrid) {
        m_state->chrome.differentialGrid->clearWatches();
        for (const auto& w : state.watchedVariables) m_state->chrome.differentialGrid->addVariableColumn(w);
    }
    m_state->debug.persistentBreakpoints.clear();
    m_state->debug.breakpointRankMeta.clear();
    if (m_state->debug.coordinator) m_state->debug.coordinator->clearBreakpoints();
    if (!state.breakpoints.empty()) {
        for (const auto& bp : state.breakpoints) {
            if (!bp.file.isEmpty() && bp.line > 0) {
                const QFileInfo fi(bp.file);
                const QString absPath = fi.absoluteFilePath();
                const QString canonPath = fi.canonicalFilePath().isEmpty() ? absPath : fi.canonicalFilePath();
                m_state->debug.persistentBreakpoints[absPath].insert(bp.line);
                const int targetRank = bp.rankFilter.empty() ? -1 : bp.rankFilter.front();
                const BreakpointRankMeta meta{bp.condition, bp.logMessage, targetRank, bp.ignoreCount, bp.enabled};
                m_state->debug.breakpointRankMeta[absPath][bp.line] = meta;
                if (canonPath != absPath) m_state->debug.breakpointRankMeta[canonPath][bp.line] = meta;
                if (m_state->debug.coordinator && bp.enabled) {
                    m_state->debug.coordinator->setBreakpoint(absPath, bp.line, bp.condition, targetRank);
                }
            }
        }
    } else {
        for (const auto& bp : state.activeBreakpoints) {
            QString file;
            int line = 0;
            if (parseSessionBreakpointSpec(bp, &file, &line)) {
                const QString absPath = QFileInfo(file).absoluteFilePath();
                m_state->debug.persistentBreakpoints[absPath].insert(line);
                if (m_state->debug.coordinator) m_state->debug.coordinator->setBreakpoint(absPath, line, QString(), -1);
            }
        }
    }
    if (m_state->chrome.editorTabManager) {
        for (SourceCodeView* v : m_state->chrome.editorTabManager->openViews()) {
            if (!v || v->currentFile().isEmpty()) continue;
            const QString absPath = QFileInfo(v->currentFile()).absoluteFilePath();
            v->setBreakpoints(m_state->debug.persistentBreakpoints.value(absPath));
            syncTabBreakpointMetadata(v);
        }
    }
    refreshBreakpointsDock();
    if (m_state->dialogs.pointerGraphDialog) {
        for (const QString& root : state.pinnedGraphRoots) m_state->dialogs.pointerGraphDialog->pinRootExpression(root);
    }
    if (state.rankCount >= 1 && m_state->chrome.rankCountSpin) m_state->chrome.rankCountSpin->setValue((std::min)(state.rankCount, m_state->chrome.rankCountSpin->maximum()));
    if (!state.selectedRanks.empty()) {
        setFocusedRank(state.selectedRanks.front());
    }
    if (showStatusMessage && statusBar()) {
        statusBar()->showMessage(QStringLiteral("Loaded session snapshot '%1'").arg(name), 3000);
    }
    return true;
}

void MainWindow::rebuildSessionSnapshotsMenu() {
    if (!m_state->chrome.sessionSnapshotsMenu) return;
    m_state->chrome.sessionSnapshotsMenu->clear();
    QAction* saveSnapAct = m_state->chrome.sessionSnapshotsMenu->addAction(tr("Save Named Snapshot..."));
    connect(saveSnapAct, &QAction::triggered, this, [this]() {
        bool ok = false;
        const QString name = QInputDialog::getText(
            this, QStringLiteral("Save Session Snapshot"),
            QStringLiteral("Snapshot name (letters, digits, '.', '_', '-'):"),
            QLineEdit::Normal, QStringLiteral("default"), &ok).trimmed();
        if (ok && !name.isEmpty()) saveNamedSessionSnapshot(name, true);
    });
    m_state->chrome.sessionSnapshotsMenu->addSeparator();
    const QString wsRoot = !m_state->debug.activeWorkspaceDir.isEmpty()
                               ? m_state->debug.activeWorkspaceDir
                               : (m_state->chrome.projectExplorerWidget ? m_state->chrome.projectExplorerWidget->rootPath() : QDir::currentPath());
    auto& sm = gridlock::core::managers::SessionManager::instance();
    QStringList names = sm.listNamedSnapshots(wsRoot);
    if (names.isEmpty()) {
        m_state->chrome.sessionSnapshotsMenu->addAction(tr("(No Named Snapshots)"))->setEnabled(false);
    } else {
        // Order most recent first by snapshot file modification time.
        QVector<std::pair<qint64, QString>> dated;
        dated.reserve(names.size());
        for (const QString& n : names) {
            const QFileInfo fi(sm.namedSnapshotPath(wsRoot, n));
            dated.push_back({fi.exists() ? fi.lastModified().toMSecsSinceEpoch() : 0, n});
        }
        std::sort(dated.begin(), dated.end(), [](const auto& a, const auto& b) {
            if (a.first != b.first) return a.first > b.first;
            return a.second.compare(b.second, Qt::CaseInsensitive) > 0;
        });
        QStringList orderedNames;
        orderedNames.reserve(dated.size());
        for (const auto& [ts, n] : dated) {
            Q_UNUSED(ts);
            orderedNames.append(n);
        }

        constexpr int kMaxVisibleSnapshots = 10;
        const int shown = (std::min)(static_cast<int>(orderedNames.size()), kMaxVisibleSnapshots);
        for (int i = 0; i < shown; ++i) {
            const QString n = orderedNames[i];
            connect(m_state->chrome.sessionSnapshotsMenu->addAction(n), &QAction::triggered, this,
                    [this, n]() { loadNamedSessionSnapshot(n, true); });
        }
        if (orderedNames.size() > kMaxVisibleSnapshots) {
            m_state->chrome.sessionSnapshotsMenu->addSeparator();
            QAction* manageAct =
                m_state->chrome.sessionSnapshotsMenu->addAction(tr("Manage / Load Snapshot..."));
            manageAct->setObjectName(QStringLiteral("actionManageLoadSessionSnapshot"));
            connect(manageAct, &QAction::triggered, this, [this, orderedNames]() {
                bool ok = false;
                const QString chosen = QInputDialog::getItem(
                    this, tr("Manage / Load Session Snapshot"),
                    tr("Select a named session snapshot to load:"), orderedNames, 0, false, &ok);
                if (ok && !chosen.isEmpty()) loadNamedSessionSnapshot(chosen, true);
            });
        }
    }
}

QString MainWindow::lastCliAutomationError() const {
    return m_state->debug.lastCliAutomationError;
}

bool MainWindow::applyCliAutomationOptions(int ranks, qint64 attachPid, const QString& remoteEndpoint,
                                           const QString& coreFilePath, const QString& sessionName,
                                           QString* outError) {
    m_state->debug.lastCliAutomationError.clear();
    auto fail = [&](const QString& msg) {
        m_state->debug.lastCliAutomationError = msg;
        if (outError) *outError = msg;
        appendProgramOutput(-1, QStringLiteral("[CLI] %1").arg(msg), true);
        flushProgramOutputBatch();
        if (statusBar()) statusBar()->showMessage(msg, 5000);
        return false;
    };

    if (ranks >= 1 && m_state->chrome.rankCountSpin) {
        m_state->chrome.rankCountSpin->setValue((std::min)(ranks, m_state->chrome.rankCountSpin->maximum()));
    }
    if (!sessionName.isEmpty()) {
        (void)loadNamedSessionSnapshot(sessionName, true);
    }

    if (attachPid != 0) {
        if (attachPid < 0) {
            return fail(QStringLiteral("Invalid --attach PID (%1): expected positive integer > 0.").arg(attachPid));
        }
        if (!attachToProcessWorkflow(attachPid)) {
            return fail(QStringLiteral("Failed to attach to PID %1 (process missing, permission denied, or backend error).").arg(attachPid));
        }
        return true;
    }

    const QString cleanRemote = remoteEndpoint.trimmed();
    if (!cleanRemote.isEmpty()) {
        const qsizetype colon = cleanRemote.lastIndexOf(QLatin1Char(':'));
        const QString host = (colon > 0) ? cleanRemote.left(colon).trimmed() : QString();
        bool portOk = false;
        const int port = (colon > 0) ? cleanRemote.mid(colon + 1).trimmed().toInt(&portOk) : -1;
        if (host.isEmpty() || !portOk || port < 1 || port > 65535 || cleanRemote.contains(QLatin1Char(' ')) ||
            cleanRemote.contains(QLatin1Char('\n')) || cleanRemote.contains(QLatin1Char('\r'))) {
            return fail(QStringLiteral("Invalid --remote endpoint '%1': expected <host:port> with port 1..65535.").arg(cleanRemote));
        }
        const QString configuredEng = gridlock::core::ConfigManager::instance().debuggerEngine().toLower();
        if (configuredEng.contains(QLatin1String("lldb"))) {
            return fail(QStringLiteral("CLI --remote target '%1' is unsupported on LLDB-DAP; switch debugger engine to GDB/MI3.").arg(cleanRemote));
        }
        RemoteTargetSpec spec;
        spec.endpoint = cleanRemote;
        spec.extendedRemote = true;
        spec.localSymbolBinary = m_state->debug.loadedBinaryPath;
        if (!attachToRemoteTargets({spec})) {
            return fail(QStringLiteral("Failed to connect to remote target '%1'.").arg(cleanRemote));
        }
        return true;
    }

    const QString cleanCore = coreFilePath.trimmed();
    if (!cleanCore.isEmpty()) {
        QString err;
        if (!loadCoreDumpWorkflow(cleanCore, m_state->debug.loadedBinaryPath, &err)) {
            m_state->debug.lastCliAutomationError = err;
            if (outError && outError->isEmpty()) *outError = err;
            return false;
        }
        return true;
    }

    return true;
}

void MainWindow::setNewWindowLauncherForTesting(std::function<bool(const QString& targetPath)> launcher) {
    m_state->dialogs.newWindowLauncherForTesting = std::move(launcher);
}

void MainWindow::setOpenProjectWindowPromptForTesting(
    std::function<std::pair<int, bool>(const QString& targetPath)> promptHook) {
    m_state->dialogs.openProjectPromptForTesting = std::move(promptHook);
}

bool MainWindow::openWorkspaceWithWindowChoice(const QString& dirPath,
                                               const QString& optionalOpenFile,
                                               bool* openedInNewWindowOut,
                                               bool* canceledOut) {
    if (openedInNewWindowOut) *openedInNewWindowOut = false;
    if (canceledOut) *canceledOut = false;
    const QString trimmed = dirPath.trimmed();
    if (trimmed.isEmpty()) return false;

    const QFileInfo rawInfo(trimmed);
    QDir dir = rawInfo.exists()
                   ? (rawInfo.isDir() ? QDir(rawInfo.absoluteFilePath()) : rawInfo.dir())
                   : (rawInfo.fileName().endsWith(QStringLiteral(".toml"), Qt::CaseInsensitive)
                          ? rawInfo.dir()
                          : QDir(rawInfo.absoluteFilePath()));
    if (dir.dirName() == QStringLiteral("sessions")) {
        QDir parent(dir);
        if (parent.cdUp() && parent.dirName() == QStringLiteral(".gridlock")) {
            dir = parent;
        }
    }
    if (dir.dirName() == QStringLiteral(".gridlock")) dir.cdUp();
    if (!dir.exists()) return false;

    const QFileInfo targetInfo(dir.absolutePath());
    const QString targetCanon = !targetInfo.canonicalFilePath().isEmpty()
                                    ? QDir::cleanPath(targetInfo.canonicalFilePath())
                                    : QDir::cleanPath(targetInfo.absoluteFilePath());

    auto canonicalizePath = [](const QString& p) -> QString {
        const QString t = p.trimmed();
        if (t.isEmpty()) return {};
        const QFileInfo fi(t);
        if (!fi.exists()) return QDir::cleanPath(t);
        return !fi.canonicalFilePath().isEmpty() ? QDir::cleanPath(fi.canonicalFilePath())
                                                 : QDir::cleanPath(fi.absoluteFilePath());
    };

    const QString currentCanon = canonicalizePath(m_state->debug.activeWorkspaceDir);

    // 1. No workspace open yet -> open directly in this window without prompting.
    if (currentCanon.isEmpty()) {
        if (!switchWorkspaceDirectory(targetCanon)) return false;
        if (!optionalOpenFile.isEmpty()) loadSourceFile(optionalOpenFile);
        return true;
    }

    // 2. Target is already open in this window -> keep/focus current window cleanly.
    if (currentCanon == targetCanon) {
        raise();
        activateWindow();
        if (!optionalOpenFile.isEmpty()) loadSourceFile(optionalOpenFile);
        recordRecentWorkspace(targetCanon);
        if (statusBar()) {
            const QString projName = QFileInfo(targetCanon).fileName();
            statusBar()->showMessage(
                tr("Workspace '%1' is already open in this window.").arg(projName.isEmpty() ? targetCanon : projName),
                3500);
        }
        return true;
    }

    // 3. Target is already open in another live GridLock window -> raise/activate that window.
    for (QWidget* top : QApplication::topLevelWidgets()) {
        auto* sibling = qobject_cast<MainWindow*>(top);
        if (!sibling || sibling == this) continue;
        if (canonicalizePath(sibling->activeWorkspaceDirectory()) == targetCanon) {
            sibling->raise();
            sibling->activateWindow();
            if (!optionalOpenFile.isEmpty()) sibling->loadSourceFile(optionalOpenFile);
            const QString projName = QFileInfo(targetCanon).fileName();
            const QString hint = tr("Switched to existing window for '%1'.").arg(projName.isEmpty() ? targetCanon : projName);
            if (statusBar()) statusBar()->showMessage(hint, 4000);
            if (sibling->statusBar()) sibling->statusBar()->showMessage(hint, 4000);
            if (openedInNewWindowOut) *openedInNewWindowOut = true;
            return true;
        }
    }

    // 4. Different workspace is open -> consult ConfigManager::openProjectWindowMode().
    auto& cfg = gridlock::core::ConfigManager::instance();
    const auto mode = cfg.openProjectWindowMode();
    OpenProjectWindowDialog::Choice choice = OpenProjectWindowDialog::Choice::Cancel;
    bool dontAsk = false;

    if (mode == gridlock::core::ConfigManager::OpenProjectWindowMode::ThisWindow) {
        choice = OpenProjectWindowDialog::Choice::ThisWindow;
    } else if (mode == gridlock::core::ConfigManager::OpenProjectWindowMode::NewWindow) {
        choice = OpenProjectWindowDialog::Choice::NewWindow;
    } else {
        if (m_state->dialogs.openProjectPromptForTesting) {
            const auto [rawChoice, rawDontAsk] = m_state->dialogs.openProjectPromptForTesting(targetCanon);
            choice = static_cast<OpenProjectWindowDialog::Choice>(rawChoice);
            dontAsk = rawDontAsk;
        } else {
            OpenProjectWindowDialog dlg(targetCanon, this);
            if (dlg.exec() == QDialog::Accepted) {
                choice = dlg.choice();
                dontAsk = dlg.doNotAskAgain();
            } else {
                choice = OpenProjectWindowDialog::Choice::Cancel;
                dontAsk = false;
            }
        }
        // Only persist "Do not ask again" when the user explicitly confirms This Window or New Window.
        if (choice == OpenProjectWindowDialog::Choice::Cancel) {
            if (canceledOut) *canceledOut = true;
            return false;
        }
        if (dontAsk) {
            cfg.setOpenProjectWindowMode(
                choice == OpenProjectWindowDialog::Choice::NewWindow
                    ? gridlock::core::ConfigManager::OpenProjectWindowMode::NewWindow
                    : gridlock::core::ConfigManager::OpenProjectWindowMode::ThisWindow);
        }
    }

    if (choice == OpenProjectWindowDialog::Choice::ThisWindow) {
        if (!switchWorkspaceDirectory(targetCanon)) return false;
        if (!optionalOpenFile.isEmpty()) loadSourceFile(optionalOpenFile);
        return true;
    }

    if (choice == OpenProjectWindowDialog::Choice::NewWindow) {
        // Never auto-trust workspaces opened in a new window. Pass optionalOpenFile only when
        // it is a known build file so child windows never root at a nested source directory (e.g. src/).
        const bool passKnownBuildFile =
            !optionalOpenFile.isEmpty() &&
            gridlock::core::ProjectBuildFileResolver::isKnownBuildFileName(optionalOpenFile);
        const QString launchTarget = passKnownBuildFile ? optionalOpenFile : targetCanon;
        bool launched = false;
        if (m_state->dialogs.newWindowLauncherForTesting) {
            launched = m_state->dialogs.newWindowLauncherForTesting(launchTarget);
        } else {
            const QString appPath = QCoreApplication::applicationFilePath();
            launched = !appPath.isEmpty() && QProcess::startDetached(appPath, QStringList{launchTarget});
        }
        if (launched) {
            recordRecentWorkspace(targetCanon);
            if (openedInNewWindowOut) *openedInNewWindowOut = true;
            if (statusBar()) {
                const QString projName = QFileInfo(targetCanon).fileName();
                statusBar()->showMessage(
                    tr("Opened '%1' in a new GridLock window.").arg(projName.isEmpty() ? targetCanon : projName),
                    4000);
            }
        }
        return launched;
    }

    return false;
}

}  // namespace gridlock::ui
