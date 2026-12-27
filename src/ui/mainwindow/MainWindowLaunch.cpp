/**
 * @file MainWindowLaunch.cpp
 * @brief Named launch configuration toolbar selector, dialog launcher, and non-debugger execution (`Ctrl+F5`).
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"
#include "../../core/hpc/threads/GridlockPthreadTrace.h"
#include "../../core/hpc/threads/OsThreadTracker.hpp"
#include "../docks/BuildDiagnosticsDockWidget.hpp"
#include "../views/threads/OsThreadsView.hpp"

#include <algorithm>

#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLayout>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabWidget>
#include <QToolBar>

#include "../../core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "../../core/hpc/analysis/MpiQueueAnalyzer.hpp"
#include "../../core/hpc/system/HpcIpcCleaner.hpp"
#include "../../core/mpi/MpiDeterministicReplay.hpp"
#include "../../core/hpc/dap/DapCoordinator.hpp"
#include "../../core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../core/hpc/gdb/MpiLauncherCommandBuilder.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/LaunchConfigManager.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../../core/utils/ErrorLog.hpp"
#include "../../core/plugins/PluginHostBridge.hpp"
#include "../../core/plugins/loader/PluginManager.hpp"
#include "../EditorTabManager.hpp"
#include "../dialogs/debugger/AttachProcessDialog.hpp"
#include "../dialogs/project/LaunchConfigDialog.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../views/memory/MemView.hpp"
#include "../../core/mpi/MpiCommunicatorRegistry.hpp"
#include "../views/mpi/MpiCartesianGridWidget.hpp"
#include "../views/mpi/ServerRackView.hpp"
#include "../widgets/mpi/DifferentialGrid.hpp"
#include "../docks/CallStackDockWidget.hpp"
#include "../widgets/console/GdbConsoleWidget.hpp"
#include "../widgets/mpi/CollectiveAlignmentWidget.hpp"
#include "../widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../widgets/mpi/MpiMessageQueueWidget.hpp"
#include "../widgets/mpi/MpiNetworkLogWidget.hpp"

#include <QSplitter>

namespace gridlock::ui {

QString findSiblingSourceFile(const QString& targetPath);
bool validateTargetExecutableForLaunch(const QString& targetPath, bool wasJustCompiled, QString* errorOut);

namespace {
class CompactToolbarComboBox final : public QComboBox {
public:
    CompactToolbarComboBox(int width, QWidget* parent = nullptr)
        : QComboBox(parent), m_preferredWidth(width) {
        const int h = (std::max)(26, QFontMetrics(core::managers::ThemeManager::uiFont()).height() + 10);
        setMinimumWidth((std::min)(width, (std::max)(84, width - 48)));
        setMaximumWidth(width);
        setFixedHeight(h);
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    }
    QSize sizeHint() const override { return QSize(m_preferredWidth, height()); }
    QSize minimumSizeHint() const override { return QSize(minimumWidth(), height()); }
private:
    int m_preferredWidth = 120;
};

class CompactToolbarSpinBox final : public QSpinBox {
public:
    CompactToolbarSpinBox(int width, QWidget* parent = nullptr) : QSpinBox(parent) {
        const int h = (std::max)(26, QFontMetrics(core::managers::ThemeManager::uiFont()).height() + 10);
        setFixedSize(width, h);
    }
    QSize sizeHint() const override { return QSize(minimumWidth(), minimumHeight()); }
    QSize minimumSizeHint() const override { return QSize(minimumWidth(), minimumHeight()); }
};
/** @brief Returns true when @p workspacePath persists at least one explicit `[[launch_config]]` entry. */
bool hasExplicitWorkspaceLaunchConfigs(const QString& workspacePath) {
    const QString wsClean = workspacePath.trimmed();
    if (wsClean.isEmpty()) return false;
    QFile f(QDir(wsClean).filePath(QStringLiteral(".gridlock/settings.toml")));
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return false;
    const QString text = QString::fromUtf8(f.readAll());
    return text.contains(QStringLiteral("[[launch_config]]"));
}

}  // namespace

QComboBox* createCompactToolbarComboBox(QWidget* parent, int width) { return new CompactToolbarComboBox(width, parent); }
QSpinBox* createCompactToolbarSpinBox(QWidget* parent, int width) { return new CompactToolbarSpinBox(width, parent); }

QComboBox* MainWindow::createLaunchConfigSelector(QToolBar* toolbar) {
    QFont selFont = core::managers::ThemeManager::uiFont();
    selFont.setItalic(false);
    selFont.setWeight(QFont::Medium);
    const int lcW = (std::max)(96, QFontMetrics(selFont).horizontalAdvance(QStringLiteral("Debug MPI (8)")) + 28);
    m_state->chrome.launchConfigSelector = createCompactToolbarComboBox(toolbar, lcW);
    m_state->chrome.launchConfigSelector->setFont(selFont);
    m_state->chrome.launchConfigSelector->setObjectName(QStringLiteral("toolbarLaunchConfigSelector"));
    if (m_state->chrome.launchConfigSelector->view()) { m_state->chrome.launchConfigSelector->view()->setTextElideMode(Qt::ElideRight); m_state->chrome.launchConfigSelector->view()->setMinimumWidth(220); }
    m_state->chrome.launchConfigSelector->setToolTip(tr("Active Run / Debug Configuration"));
    connect(m_state->chrome.launchConfigSelector, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (!m_state->chrome.launchConfigSelector || index < 0) return;
        const QString data = m_state->chrome.launchConfigSelector->itemData(index).toString();
        if (data == QStringLiteral("__edit_launch_configs__")) {
            refreshLaunchConfigSelector();
            openLaunchConfigurationsDialog();
            return;
        }
        if (data.isEmpty()) return;
        const QString ws = !m_state->debug.activeWorkspaceDir.isEmpty()
                               ? m_state->debug.activeWorkspaceDir
                               : gridlock::core::ConfigManager::instance().workspacePath();
        auto& lcm = gridlock::core::LaunchConfigManager::instance();
        if (lcm.setActiveConfigId(ws, data)) {
            const auto active = lcm.activeConfig(ws);
            if (m_state->chrome.rankCountSpin && active.mpiRanks > 0) m_state->chrome.rankCountSpin->setValue(active.mpiRanks);
            if (!active.targetBinary.isEmpty()) (void)selectTargetByName(active.targetBinary);
            if (m_state->chrome.buildDiagnosticsDock && !active.buildProfile.trimmed().isEmpty()) {
                m_state->chrome.buildDiagnosticsDock->setSelectedProfile(active.buildProfile.trimmed());
            }
            if (m_state->chrome.mpiDiagnosticsWidget) {
                m_state->chrome.mpiDiagnosticsWidget->setReplayMode(
                    gridlock::core::mpi::MpiDeterministicReplay::modeFromString(active.mpiReplayMode));
            }
            syncCoordinatorWithConfig();
            markSessionDirty();
        }
    });
    refreshLaunchConfigSelector();
    return m_state->chrome.launchConfigSelector;
}

void MainWindow::refreshLaunchConfigSelector() {
    if (!m_state->chrome.launchConfigSelector) return;
    const QString ws = !m_state->debug.activeWorkspaceDir.isEmpty()
                           ? m_state->debug.activeWorkspaceDir
                           : gridlock::core::ConfigManager::instance().workspacePath();
    const bool hasExplicit = hasExplicitWorkspaceLaunchConfigs(ws);
    auto* mainTb = findChild<QToolBar*>(QStringLiteral("MainToolbar"));
    const bool onToolbar = !mainTb || !m_state->chrome.launchConfigSelectorAct || mainTb->actions().contains(m_state->chrome.launchConfigSelectorAct);
    const bool shouldShow = onToolbar;
    {
        const QSignalBlocker blocker(m_state->chrome.launchConfigSelector);
        m_state->chrome.launchConfigSelector->clear();
        if (hasExplicit) {
            auto& lcm = gridlock::core::LaunchConfigManager::instance();
            const auto configs = lcm.loadForWorkspace(ws);
            const QString activeId = lcm.activeConfigId(ws);
            int activeIdx = 0;
            for (int i = 0; i < configs.size(); ++i) {
                m_state->chrome.launchConfigSelector->addItem(configs.at(i).name, configs.at(i).id);
                if (configs.at(i).id == activeId) activeIdx = i;
            }
            m_state->chrome.launchConfigSelector->addItem(tr("Edit Configurations..."), QStringLiteral("__edit_launch_configs__"));
            if (m_state->chrome.launchConfigSelector->count() > 1) m_state->chrome.launchConfigSelector->setCurrentIndex(activeIdx);
            if (activeIdx >= 0 && activeIdx < configs.size() && m_state->chrome.rankCountSpin &&
                configs.at(activeIdx).mpiRanks > 0) {
                m_state->chrome.rankCountSpin->setValue(configs.at(activeIdx).mpiRanks);
            }
        } else {
            m_state->chrome.launchConfigSelector->addItem(tr("Default Config"), QString());
            m_state->chrome.launchConfigSelector->addItem(tr("New / Edit Configurations..."), QStringLiteral("__edit_launch_configs__"));
            m_state->chrome.launchConfigSelector->setCurrentIndex(0);
        }
    }
    if (m_state->chrome.launchConfigSelectorAct) m_state->chrome.launchConfigSelectorAct->setVisible(shouldShow);
    m_state->chrome.launchConfigSelector->setVisible(shouldShow);
    if (mainTb && mainTb->layout()) {
        mainTb->layout()->invalidate();
        mainTb->layout()->activate();
    }
}

void MainWindow::openLaunchConfigurationsDialog() {
    const QString ws = !m_state->debug.activeWorkspaceDir.isEmpty()
                           ? m_state->debug.activeWorkspaceDir
                           : gridlock::core::ConfigManager::instance().workspacePath();
    LaunchConfigDialog dlg(ws, this);
    if (dlg.exec() == QDialog::Accepted) {
        refreshLaunchConfigSelector();
        const auto active = gridlock::core::LaunchConfigManager::instance().activeConfig(ws);
        if (m_state->chrome.rankCountSpin && active.mpiRanks > 0) m_state->chrome.rankCountSpin->setValue(active.mpiRanks);
        if (!active.targetBinary.isEmpty()) (void)selectTargetByName(active.targetBinary);
        if (m_state->chrome.mpiDiagnosticsWidget) {
            m_state->chrome.mpiDiagnosticsWidget->setReplayMode(
                gridlock::core::mpi::MpiDeterministicReplay::modeFromString(active.mpiReplayMode));
        }
        syncCoordinatorWithConfig();
        markSessionDirty();
    }
}

bool MainWindow::isNonDebugRunActive() const {
    return m_state->debug.nonDebugRunProcess && m_state->debug.nonDebugRunProcess->state() != QProcess::NotRunning;
}

void MainWindow::stopNonDebugRunProcess() {
    if (!m_state->debug.nonDebugRunProcess) return;
    QProcess* proc = m_state->debug.nonDebugRunProcess.data();
    m_state->debug.nonDebugRunProcess.clear();
    proc->disconnect(this);
    if (proc->state() != QProcess::NotRunning) {
        proc->terminate();
        if (!proc->waitForFinished(300)) {
            proc->kill();
            proc->waitForFinished(300);
        }
    }
    proc->deleteLater();
}

bool MainWindow::runTargetWithoutDebuggerWorkflow() {
    if (!m_state->debug.previewFixtureOnly && !ensureTargetBinaryCompiled()) return false;
    stopNonDebugRunProcess();

    auto& cfg = gridlock::core::ConfigManager::instance();
    const auto ps = cfg.loadProjectSettings();
    QString binPath = activeTargetBinaryPath();
    if (binPath.isEmpty()) binPath = resolveWorkspacePath(QString::fromStdString(ps.targetBinary));
    if (QString err; !validateTargetExecutableForLaunch(binPath, false, &err)) {
        appendProgramOutput(-1, QStringLiteral("[Run] %1").arg(err), true);
        flushProgramOutputBatch();
        return false;
    }

    const int ranks = (std::max)(1, m_state->chrome.rankCountSpin ? m_state->chrome.rankCountSpin->value() : ps.mpiRanks);
    const QString rawArgs = !cfg.programArgs(binPath).isEmpty()
                                ? cfg.programArgs(binPath)
                                : (!ps.targetArguments.isEmpty()
                                       ? ps.targetArguments
                                       : QString::fromStdString(ps.programArguments));
    const QString wd = QString::fromStdString(ps.workingDirectory).trimmed();
    const QString activeWsRoot = cfg.workspacePath().trimmed();
    const QString trustRoot = !activeWsRoot.isEmpty()
                                  ? activeWsRoot
                                  : (!wd.isEmpty() ? wd : QFileInfo(binPath).absolutePath());
    const bool workspaceTrusted = !trustRoot.isEmpty() && cfg.isWorkspaceTrusted(trustRoot);

    const QStringList progArgs = QProcess::splitCommand(rawArgs);
    QString program = binPath;
    QStringList execArgs = progArgs;
    bool blockedMpiArgs = false;
    if (ranks > 1) {
        QString mpirun = QStandardPaths::findExecutable(QStringLiteral("mpirun"));
        if (mpirun.isEmpty()) mpirun = QStandardPaths::findExecutable(QStringLiteral("mpiexec"));
        if (!mpirun.isEmpty()) {
            gridlock::core::MpiLaunchOptions opts;
            opts.launcherExecutable = mpirun;
            opts.ranks = ranks;
            opts.rawExtraFlags = gridlock::GdbRankCoordinator::resolveEffectiveMpiArgs(
                ps.mpiArgs, workspaceTrusted, &blockedMpiArgs);
            if (blockedMpiArgs) {
                glLogWarn("launch", QStringLiteral("Blocked workspace mpiArgs in untrusted workspace"),
                          QStringLiteral("root=%1").arg(trustRoot));
            }
            opts.targetBinary = binPath;
            const auto fam = gridlock::core::MpiLauncherCommandBuilder::resolveEffectiveFamily(
                gridlock::core::MpiLauncherFamily::Auto, mpirun);
            opts.oversubscribe = (fam == gridlock::core::MpiLauncherFamily::OpenMpi);
            QStringList cmd = gridlock::core::MpiLauncherCommandBuilder::buildLaunchCommand(opts, fam);
            cmd.append(progArgs);
            if (!cmd.isEmpty()) {
                program = cmd.first();
                execArgs = cmd.mid(1);
            }
        }
    }

    auto* proc = new QProcess(this);
    m_state->debug.nonDebugRunProcess = proc;
    if (!wd.isEmpty() && QDir(wd).exists()) proc->setWorkingDirectory(wd);
    bool blockedEnv = false;
    QProcessEnvironment env = gridlock::core::LaunchConfigManager::buildEffectiveProcessEnvironment(
        QProcessEnvironment::systemEnvironment(),
        QString::fromStdString(ps.environmentVariables),
        workspaceTrusted, &blockedEnv);
    if (blockedEnv) {
        glLogWarn("launch", QStringLiteral("Blocked workspace environmentVariables in untrusted workspace"),
                  QStringLiteral("root=%1").arg(trustRoot));
        if (statusBar()) {
            statusBar()->showMessage(
                tr("Untrusted workspace: skipped workspace environment variables on Run (Ctrl+F5)."), 5000);
        }
    }
    const auto replayMode = gridlock::core::mpi::MpiDeterministicReplay::modeFromString(ps.mpiReplayMode);
    const bool needPmpi = ps.enablePmpiQueueSidecar || replayMode != gridlock::core::mpi::MpiReplayMode::Off;
    if (needPmpi) {
        const QString pmpiSo = gridlock::core::MpiQueueAnalyzer::resolvePmpiLibraryPath();
        if (!pmpiSo.isEmpty()) {
            const QString prevPreload = env.value(QStringLiteral("LD_PRELOAD")).trimmed();
            env.insert(QStringLiteral("LD_PRELOAD"),
                       prevPreload.isEmpty() ? pmpiSo : (prevPreload + QLatin1Char(':') + pmpiSo));
        }
        const auto replayEnv = gridlock::core::mpi::MpiDeterministicReplay::buildPmpiEnvironment(
            replayMode, gridlock::core::ConfigManager::instance().workspacePath());
        for (auto it = replayEnv.constBegin(); it != replayEnv.constEnd(); ++it) {
            env.insert(it.key(), it.value());
        }
    }
    if (ps.enablePthreadTracing) {
        const QString pthreadSo = gridlock::core::hpc::threads::OsThreadTracker::resolvePthreadLibraryPath();
        if (!pthreadSo.isEmpty()) {
            const QString prevDir = property("gridlock_last_pthread_run_dir").toString();
            if (!prevDir.isEmpty()) QDir(prevDir).removeRecursively();
            const QString runTraceDir = gridlock::core::HpcIpcCleaner::createPrivateSessionDirectory(
                QStringLiteral("gridlock_pthread_run"));
            if (!runTraceDir.isEmpty()) {
                setProperty("gridlock_last_pthread_run_dir", runTraceDir);
                const QString prevPreload = env.value(QStringLiteral("LD_PRELOAD")).trimmed();
                env.insert(QStringLiteral("LD_PRELOAD"),
                           prevPreload.isEmpty() ? pthreadSo : (prevPreload + QLatin1Char(':') + pthreadSo));
                const QString traceFile = QDir(runTraceDir).filePath(QStringLiteral("events.trace"));
                env.insert(QStringLiteral(GRIDLOCK_PTHREAD_TRACE_FILE_ENV), traceFile);
                env.insert(QStringLiteral(GRIDLOCK_PTHREAD_RANK_ENV), QStringLiteral("0"));
                m_state->debug.lastNonDebugPthreadTraceFile = traceFile;
                if (m_state->chrome.osThreadsView) {
                    m_state->chrome.osThreadsView->clearData();
                    m_state->chrome.osThreadsView->setTraceFilePath(traceFile);
                }
            }
        }
    }
    gridlock::core::applyCaliperEnv(env, gridlock::core::ConfigManager::instance().caliperConfig());
    if (m_state->debug.pluginManager && m_state->debug.pluginManager->hostBridge()) {
        QStringList pluginWrapperArgs;
        QStringList pluginTargetArgs;
        const uint32_t launchFlags =
            static_cast<uint32_t>(GRIDLOCK_LAUNCH_FLAG_NO_DEBUG) |
            (ranks > 1 ? static_cast<uint32_t>(GRIDLOCK_LAUNCH_FLAG_MPI) : 0u);
        m_state->debug.pluginManager->hostBridge()->debuggerRegistry()->runLaunchHooks(
            binPath, wd, static_cast<int32_t>(ranks), launchFlags, env,
            pluginWrapperArgs, pluginTargetArgs);
        if (!pluginTargetArgs.isEmpty()) execArgs.append(pluginTargetArgs);
        if (!pluginWrapperArgs.isEmpty()) {
            QStringList wrapped = pluginWrapperArgs;
            wrapped.append(program);
            wrapped.append(execArgs);
            program = wrapped.first();
            execArgs = wrapped.mid(1);
        }
    }
    proc->setProcessEnvironment(env);
    proc->setProcessChannelMode(QProcess::MergedChannels);

    if (auto* po = findChild<QWidget*>(QStringLiteral("ProgramOutputDock"))) {
        activateBottomTab(po);
    }
    syncProgramOutputForLaunch(ranks);
    if (m_state->chrome.programLaunchCommandEdit) {
        m_state->chrome.programLaunchCommandEdit->setText(program + QLatin1Char(' ') + execArgs.join(QLatin1Char(' ')));
    }

    connect(proc, &QProcess::readyReadStandardOutput, this, [this, proc]() {
        const QString chunk = QString::fromUtf8(proc->readAllStandardOutput());
        if (!chunk.isEmpty()) {
            appendProgramOutput(0, chunk, false);
            flushProgramOutputBatch();
        }
    });
    auto finalizeFailedStart = [this, proc, program](const QString& reason) {
        if (!proc || proc->property("gridlock_start_failed_handled").toBool()) return;
        proc->setProperty("gridlock_start_failed_handled", true);
        appendProgramOutput(-1, QStringLiteral("[Failed to launch '%1': %2]").arg(program, reason), true);
        flushProgramOutputBatch();
        updateStatusTelemetry(m_state->debug.currentSeekOrPc, QStringLiteral("IDLE"));
        if (m_state->debug.nonDebugRunProcess == proc) m_state->debug.nonDebugRunProcess.clear();
        proc->deleteLater();
    };
    connect(proc, &QProcess::errorOccurred, this,
            [finalizeFailedStart, proc](QProcess::ProcessError err) {
                if (err == QProcess::FailedToStart || proc->state() == QProcess::NotRunning) {
                    finalizeFailedStart(proc->errorString());
                }
            });
    connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this, proc](int code, QProcess::ExitStatus) {
                const QString tail = QString::fromUtf8(proc->readAllStandardOutput());
                if (!tail.isEmpty()) appendProgramOutput(0, tail, false);
                appendProgramOutput(-1, QStringLiteral("[Process exited with code %1]").arg(code), code != 0);
                flushProgramOutputBatch();
                updateStatusTelemetry(m_state->debug.currentSeekOrPc, QStringLiteral("IDLE"));
                if (m_state->debug.nonDebugRunProcess == proc) m_state->debug.nonDebugRunProcess.clear();
                proc->deleteLater();
            });
    updateStatusTelemetry(m_state->debug.currentSeekOrPc, QStringLiteral("RUNNING (NO DEBUG)"));
    QPointer<QProcess> procGuard(proc);
    proc->start(program, execArgs);
    if (!proc->waitForStarted(1500)) {
        if (procGuard && procGuard->state() == QProcess::NotRunning) {
            const QString errStr = procGuard->errorString().isEmpty()
                                       ? QStringLiteral("Process failed to start within timeout")
                                       : procGuard->errorString();
            finalizeFailedStart(errStr);
        } else if (procGuard) {
            procGuard->kill();
            finalizeFailedStart(QStringLiteral("Process start timed out"));
        }
        return false;
    }
    return true;
}

bool MainWindow::attachToProcessWorkflow(qint64 explicitPid) { return attachToRunningProcesses(explicitPid > 0 ? QList<qint64>{explicitPid} : QList<qint64>{}); }

bool MainWindow::attachToRunningProcesses(const QList<qint64>& explicitPids) {
    QList<ProcessEntry> targets;
    if (explicitPids.isEmpty()) {
        AttachProcessDialog dlg(this);
        if (dlg.exec() != QDialog::Accepted) return false;
        if (dlg.isRemoteTargetTabActive()) return attachToRemoteTargets(dlg.selectedRemoteTargets());
        targets = dlg.selectedProcesses();
    } else {
        for (int i = 0; i < explicitPids.size(); ++i) {
            if (explicitPids[i] <= 0) continue;
            ProcessEntry e; e.pid = static_cast<pid_t>(explicitPids[i]); e.mpiRank = i; e.mpiWorldSize = static_cast<int>(explicitPids.size());
            e.executablePath = QFileInfo(QStringLiteral("/proc/%1/exe").arg(e.pid)).symLinkTarget(); targets.append(e);
        }
    }
    if (targets.isEmpty()) return false;
    for (auto& t : targets) {
        if (t.executablePath.trimmed().isEmpty() && t.pid > 0) {
            t.executablePath = QFileInfo(QStringLiteral("/proc/%1/exe").arg(t.pid)).symLinkTarget();
        }
    }
    if (m_state->debug.debugSessionActive || m_state->debug.remoteAttachSession) stopTargetWorkflow();
    m_state->debug.remoteAttachSession = false;
    if (!m_state->debug.coordinator || m_state->debug.coordinator == m_state->debug.ownedCoordinator) {
        syncCoordinatorWithConfig();
    }
    if (!m_state->debug.coordinator) return false;

    const QString exePath = targets.first().executablePath.trimmed();
    if (!exePath.isEmpty() && QFileInfo::exists(exePath) && QFileInfo(exePath).isFile()) {
        loadBinaryTarget(exePath);
        if (const QString sibSrc = findSiblingSourceFile(exePath); !sibSrc.isEmpty() && QFileInfo::exists(sibSrc)) {
            loadSourceFile(sibSrc);
        }
    }

    const bool attached = m_state->debug.coordinator->attachToProcesses(targets);
    if (!attached) return false;

    if (m_state->chrome.editorTabManager) {
        for (SourceCodeView* sv : m_state->chrome.editorTabManager->openViews()) {
            if (!sv || sv->currentFile().isEmpty()) continue;
            for (int bpLine : sv->breakpoints()) {
                const auto bm = sv->breakpointInfoForLine(bpLine);
                if (bm.temporary) m_state->debug.coordinator->insertTemporaryBreakpoint(sv->currentFile(), bpLine, sv->breakpointCondition(bpLine), sv->breakpointRankFilterForLine(bpLine));
                else m_state->debug.coordinator->setBreakpoint(sv->currentFile(), bpLine, sv->breakpointCondition(bpLine), sv->breakpointRankFilterForLine(bpLine));
                if (!bm.enabled) m_state->debug.coordinator->setBreakpointEnabled(sv->currentFile(), bpLine, false);
            }
        }
    }
    syncRegisteredEventPointsToCoordinator();

    const int rankCount = targets.size(); m_state->debug.debugSessionActive = true; m_state->debug.focusedRank = 0; m_state->debug.latestStates.clear(); QList<RankState> rankStates;
    if (m_state->chrome.mpiDiagnosticsWidget) m_state->chrome.mpiDiagnosticsWidget->beginLiveSession(rankCount);
    for (int r = 0; r < rankCount; ++r) {
        RankState st; st.rankId = r; st.currentState = gridlock::RankExecutionState::Stopped; m_state->debug.latestStates[r] = st; rankStates.append(st);
        if (m_state->chrome.mpiDiagnosticsWidget) m_state->chrome.mpiDiagnosticsWidget->updateLiveRankRow(r, static_cast<qint64>(targets[r].pid), QStringLiteral("PAUSED"), QStringLiteral("attached"), QStringLiteral("LOCAL PID"), QStringLiteral("0x00000000"), rankCount);
    }
    if (m_state->chrome.serverRackView) { m_state->chrome.serverRackView->updateRanks(rankStates); m_state->chrome.serverRackView->selectRank(0); }
    if (m_state->zen.workspacePerspective == WorkspacePerspective::Source) setWorkspacePerspective(WorkspacePerspective::Debug);
    if (m_state->chrome.memView) m_state->chrome.memView->setSourceModeLabel(QStringLiteral("LIVE RANK 0 (PID %1)").arg(targets.first().pid));
    if (m_state->chrome.gdbConsoleWidget) m_state->chrome.gdbConsoleWidget->ensureRankCount(rankCount);
    m_state->debug.coordinator->requestStackAndThreads(0);
    updateDebugToolbarState();
    syncRankCountChrome(rankCount);
    syncExecutionScopeUi();
    updateStatusTelemetry(QStringLiteral("0x00000000"), QStringLiteral("ATTACHED (%1 RANK%2)").arg(rankCount).arg(rankCount > 1 ? QStringLiteral("S") : QString()));
    refreshStatusBarMemoryTelemetry(); return true;
}

bool MainWindow::attachToRemoteTargets(const QList<RemoteTargetSpec>& explicitTargets) {
    if (explicitTargets.isEmpty()) return false;
    if (m_state->debug.debugSessionActive || m_state->debug.remoteAttachSession) stopTargetWorkflow();
    gridlock::core::ConfigManager::instance().setDebuggerEngine(QStringLiteral("gdb")); syncCoordinatorWithConfig();
    if (!m_state->debug.coordinator) return false;

    if (m_state->chrome.editorTabManager) {
        for (int i = m_state->chrome.editorTabManager->count() - 1; i >= 0; --i) {
            if (m_state->chrome.editorTabManager->isTabModified(i)) continue;
            const QWidget* w = m_state->chrome.editorTabManager->widget(i);
            const QString tabPath = w ? w->property("absolutePath").toString() : QString();
            const QString title = m_state->chrome.editorTabManager->tabText(i);
            if (tabPath.contains(QStringLiteral("/tutorial/")) || tabPath.startsWith(QStringLiteral("tutorial/")) ||
                title.contains(QStringLiteral("Welcome"), Qt::CaseInsensitive) ||
                title.contains(QStringLiteral("Tutorial"), Qt::CaseInsensitive)) {
                emit m_state->chrome.editorTabManager->tabCloseRequested(i);
            }
        }
    }

    const QString symBin = explicitTargets.first().localSymbolBinary.trimmed();
    if (!symBin.isEmpty() && QFileInfo::exists(symBin)) {
        loadBinaryTarget(symBin);
        if (const QString sibSrc = findSiblingSourceFile(symBin); !sibSrc.isEmpty() && QFileInfo::exists(sibSrc)) {
            loadSourceFile(sibSrc);
        }
    } else if (symBin.isEmpty()) {
        m_state->debug.useRealBinaryTarget = false;
        m_state->debug.loadedBinaryPath.clear();
    }
    if (!symBin.isEmpty() && m_state->chrome.editorTabManager) {
        for (SourceCodeView* sv : m_state->chrome.editorTabManager->openViews()) {
            if (!sv || sv->currentFile().isEmpty()) continue;
            for (int bpLine : sv->breakpoints()) {
                const auto bm = sv->breakpointInfoForLine(bpLine);
                if (bm.temporary) m_state->debug.coordinator->insertTemporaryBreakpoint(sv->currentFile(), bpLine, sv->breakpointCondition(bpLine), sv->breakpointRankFilterForLine(bpLine));
                else m_state->debug.coordinator->setBreakpoint(sv->currentFile(), bpLine, sv->breakpointCondition(bpLine), sv->breakpointRankFilterForLine(bpLine));
                if (!bm.enabled) m_state->debug.coordinator->setBreakpointEnabled(sv->currentFile(), bpLine, false);
            }
        }
    }
    syncRegisteredEventPointsToCoordinator();
    if (!m_state->debug.coordinator->attachToRemoteTargets(explicitTargets)) return false;

    const int rankCount = explicitTargets.size();
    m_state->debug.debugSessionActive = true; m_state->debug.remoteAttachSession = true; m_state->debug.focusedRank = 0; m_state->debug.latestStates.clear();
    QList<RankState> rankStates;
    if (m_state->chrome.mpiDiagnosticsWidget) m_state->chrome.mpiDiagnosticsWidget->beginLiveSession(rankCount);
    for (int r = 0; r < rankCount; ++r) {
        RankState st; st.rankId = r; st.currentState = gridlock::RankExecutionState::Stopped; m_state->debug.latestStates[r] = st; rankStates.append(st);
        if (m_state->chrome.mpiDiagnosticsWidget) m_state->chrome.mpiDiagnosticsWidget->updateLiveRankRow(r, 0, QStringLiteral("PAUSED"), QStringLiteral("remote"), explicitTargets[r].endpoint, QStringLiteral("0x00000000"), rankCount);
    }
    if (m_state->chrome.serverRackView) { m_state->chrome.serverRackView->updateRanks(rankStates); m_state->chrome.serverRackView->selectRank(0); }
    if (m_state->zen.workspacePerspective == WorkspacePerspective::Source) setWorkspacePerspective(WorkspacePerspective::Debug);
    if (m_state->chrome.disassemblyView) {
        m_state->chrome.disassemblyView->setVisible(true);
        if (auto* ms = findChild<QSplitter*>(QStringLiteral("MasterHorizontalSplitter")); ms && ms->count() >= 2 && ms->sizes().value(1) == 0)
            ms->setSizes({440, 520});
    }
    if (m_state->chrome.memView) m_state->chrome.memView->setSourceModeLabel(QStringLiteral("REMOTE RANK 0 (%1)").arg(explicitTargets.first().endpoint));
    if (m_state->chrome.gdbConsoleWidget) m_state->chrome.gdbConsoleWidget->ensureRankCount(rankCount);
    updateDebugToolbarState(); syncRankCountChrome(rankCount); syncExecutionScopeUi();
    updateStatusTelemetry(QStringLiteral("0x00000000"), QStringLiteral("REMOTE (%1)").arg(explicitTargets.first().endpoint));
    refreshStatusBarMemoryTelemetry(); return true;
}

bool MainWindow::loadCoreDumpWorkflow(const QString& coreFilePath,
                                      const QString& executablePath,
                                      QString* outError) {
    const QString cleanCore = coreFilePath.trimmed();
    const QFileInfo coreFi(cleanCore);
    if (cleanCore.isEmpty() || !coreFi.exists() || !coreFi.isFile() || !coreFi.isReadable()) {
        const QString err = QStringLiteral("Invalid core dump path (file does not exist or is not readable): %1").arg(cleanCore);
        if (outError) *outError = err;
        m_state->debug.lastCliAutomationError = err;
        appendProgramOutput(-1, QStringLiteral("[Core Dump] %1").arg(err), true);
        flushProgramOutputBatch();
        if (statusBar()) statusBar()->showMessage(err, 5000);
        return false;
    }
    if (m_state->debug.debugSessionActive || m_state->debug.remoteAttachSession) stopTargetWorkflow();
    m_state->debug.remoteAttachSession = false;
    if (!m_state->debug.coordinator || m_state->debug.coordinator == m_state->debug.ownedCoordinator) {
        syncCoordinatorWithConfig();
    }
    if (!m_state->debug.coordinator) {
        const QString err = QStringLiteral("No debugger coordinator available for core dump inspection.");
        if (outError) *outError = err;
        m_state->debug.lastCliAutomationError = err;
        if (statusBar()) statusBar()->showMessage(err, 5000);
        return false;
    }
    QString effectiveExe = executablePath.trimmed();
    if (effectiveExe.isEmpty()) effectiveExe = m_state->debug.loadedBinaryPath.trimmed();
    if (effectiveExe.isEmpty()) {
        effectiveExe = QString::fromStdString(gridlock::core::ConfigManager::instance().loadProjectSettings().targetBinary).trimmed();
    }
    if (!effectiveExe.isEmpty() && QFileInfo::exists(effectiveExe) && QFileInfo(effectiveExe).isFile()) {
        loadBinaryTarget(effectiveExe);
    }
    QString err;
    if (!m_state->debug.coordinator->loadCoreDump(coreFi.absoluteFilePath(), effectiveExe, &err)) {
        if (err.isEmpty()) err = QStringLiteral("Failed to load core dump: %1").arg(coreFi.fileName());
        if (outError) *outError = err;
        m_state->debug.lastCliAutomationError = err;
        appendProgramOutput(-1, QStringLiteral("[Core Dump] %1").arg(err), true);
        flushProgramOutputBatch();
        if (statusBar()) statusBar()->showMessage(err, 5000);
        return false;
    }
    m_state->debug.debugSessionActive = true;
    m_state->debug.focusedRank = 0;
    m_state->debug.latestStates.clear();
    RankState st;
    st.rankId = 0;
    st.currentState = gridlock::RankExecutionState::Stopped;
    m_state->debug.latestStates[0] = st;
    if (m_state->zen.workspacePerspective == WorkspacePerspective::Source) {
        setWorkspacePerspective(WorkspacePerspective::Debug);
    }
    if (m_state->chrome.gdbConsoleWidget) m_state->chrome.gdbConsoleWidget->ensureRankCount(1);
    updateDebugToolbarState();
    syncRankCountChrome(1);
    syncExecutionScopeUi();
    updateStatusTelemetry(QStringLiteral("0x00000000"), QStringLiteral("CORE DUMP (%1)").arg(coreFi.fileName()));
    return true;
}

void MainWindow::teardownMpiQueueRoutes() {
    if (m_state->debug.pluginManager && m_state->debug.pluginManager->hostBridge()) {
        m_state->debug.pluginManager->hostBridge()->setQueueAnalyzer(nullptr);
    }
    if (m_state->debug.queueAnalyzer) {
        delete m_state->debug.queueAnalyzer;
        m_state->debug.queueAnalyzer = nullptr;
    }
    if (!m_state->debug.isShuttingDown && !m_state->debug.isClosing) {
        if (m_state->debug.commRegistry) m_state->debug.commRegistry->reset(0);
        if (m_state->chrome.rackCollectiveWidget) {
            m_state->chrome.rackCollectiveWidget->clearMatrix();
            m_state->chrome.rackCollectiveWidget->setVisible(false);
        }
    }
}

void MainWindow::onMpiReplayModeChanged(gridlock::core::mpi::MpiReplayMode mode) {
    if (m_state->debug.isShuttingDown || m_state->debug.isClosing) return;
    auto ps = gridlock::core::ConfigManager::instance().loadProjectSettings();
    ps.mpiReplayMode = gridlock::core::mpi::MpiDeterministicReplay::modeToString(mode);
    if (mode != gridlock::core::mpi::MpiReplayMode::Off) {
        ps.enablePmpiQueueSidecar = true;
    }
    gridlock::core::ConfigManager::instance().saveProjectSettings(ps);
}

void MainWindow::onMpiMessageQueueJumpRequested(int rank, const QString& file, int line) {
    if (m_state->debug.isShuttingDown || m_state->debug.isClosing) return;
    setFocusedRank(rank);
    if (!file.isEmpty() && line > 0) (void)openFileAtLine(file, line);
}

void MainWindow::bindMpiDiagnosticsWidget(MpiDiagnosticsWidget* widget) {
    if (!widget) return;
    const auto curPs = gridlock::core::ConfigManager::instance().loadProjectSettings();
    widget->setReplayMode(gridlock::core::mpi::MpiDeterministicReplay::modeFromString(curPs.mpiReplayMode));
    connect(widget, &MpiDiagnosticsWidget::replayModeChanged, this,
            &MainWindow::onMpiReplayModeChanged, Qt::UniqueConnection);
    if (auto* qw = widget->messageQueueWidget()) {
        connect(qw, &MpiMessageQueueWidget::jumpToCallsiteRequested, this,
                &MainWindow::onMpiMessageQueueJumpRequested, Qt::UniqueConnection);
    }
    if (m_state->debug.queueAnalyzer) {
        const auto snap = m_state->debug.queueAnalyzer->snapshot();
        if (auto* qw = widget->messageQueueWidget()) qw->updateSnapshot(snap);
        if (auto* ca = widget->collectiveAlignmentWidget()) {
            ca->updateSemanticValidation(snap.collectiveFindings, snap.lateRank);
        }
        widget->updateRmaReport(snap.rmaReport);
    }
    if (m_state->debug.coordinator && widget->networkLogWidget()) {
        connect(m_state->debug.coordinator, &IBackendCoordinator::targetOutputReceived,
                widget->networkLogWidget(),
                qOverload<const QString&, const QString&>(&MpiNetworkLogWidget::appendText),
                Qt::UniqueConnection);
    }
}

void MainWindow::bindMpiQueueRoutes() {
    teardownMpiQueueRoutes();
    if (!m_state->debug.coordinator) return;
    m_state->debug.queueAnalyzer = new gridlock::core::MpiQueueAnalyzer(m_state->debug.coordinator, this);
    m_state->debug.queueAnalyzer->setElfInspector(m_state->debug.elfInspector.get());
    if (m_state->debug.pluginManager && m_state->debug.pluginManager->hostBridge()) {
        m_state->debug.pluginManager->hostBridge()->setQueueAnalyzer(m_state->debug.queueAnalyzer);
    }
    const QPointer<MainWindow> self(this);
    connect(m_state->debug.queueAnalyzer, &gridlock::core::MpiQueueAnalyzer::queuesUpdated, this, [self]() {
        if (!self || self->m_state->debug.isShuttingDown || self->m_state->debug.isClosing || !self->m_state->debug.queueAnalyzer) return;
        const auto snap = self->m_state->debug.queueAnalyzer->snapshot();
        if (self->m_state->chrome.mpiDiagnosticsWidget && self->m_state->chrome.mpiDiagnosticsWidget->messageQueueWidget()) {
            self->m_state->chrome.mpiDiagnosticsWidget->messageQueueWidget()->updateSnapshot(snap);
        }
        if (self->m_state->chrome.mpiDiagnosticsWidget && self->m_state->chrome.mpiDiagnosticsWidget->collectiveAlignmentWidget()) {
            self->m_state->chrome.mpiDiagnosticsWidget->collectiveAlignmentWidget()->updateSemanticValidation(
                snap.collectiveFindings, snap.lateRank);
        }
        if (self->m_state->chrome.mpiDiagnosticsWidget) {
            self->m_state->chrome.mpiDiagnosticsWidget->updateRmaReport(snap.rmaReport);
        }
        if (self->m_state->chrome.rackCollectiveWidget) {
            self->m_state->chrome.rackCollectiveWidget->updateSemanticValidation(
                snap.collectiveFindings, snap.lateRank);
            self->m_state->chrome.rackCollectiveWidget->setVisible(
                self->m_state->chrome.rackCollectiveWidget->groupRowCount() > 0 ||
                self->m_state->chrome.rackCollectiveWidget->semanticFindingCount() > 0 ||
                self->m_state->chrome.rackCollectiveWidget->lateRankId() >= 0);
        }
        const QString pmpiPrefix = self->m_state->debug.queueAnalyzer->activeSharedMemoryPrefix();
        if (self->m_state->debug.commRegistry && !pmpiPrefix.isEmpty()) {
            const int maxR = self->m_state->debug.coordinator
                                 ? (std::clamp)(self->m_state->debug.coordinator->processCount(), 8,
                                                gridlock::core::mpi::kMaxSingleHostMpiRanks)
                                 : gridlock::core::mpi::kMaxSingleHostMpiRanks;
            (void)self->m_state->debug.commRegistry->ingestSharedMemorySession(pmpiPrefix, maxR);
        }
    });
    bindMpiDiagnosticsWidget(m_state->chrome.mpiDiagnosticsWidget);
    if (m_state->debug.deadlockAnalyzer) {
        connect(m_state->debug.deadlockAnalyzer, &gridlock::core::DeadlockAnalyzer::rankFinalizingDetected, this,
                [self](int rankId, const QString&, const QString&, int) {
                    if (self && self->m_state->debug.queueAnalyzer) self->m_state->debug.queueAnalyzer->markRankFinalizing(rankId);
                });
    }
}

void MainWindow::syncCommunicatorViews() {
    if (m_state->debug.isShuttingDown || m_state->debug.isClosing || !m_state->debug.commRegistry) return;
    const QVector<gridlock::core::mpi::MpiCommunicatorInfo> comms = m_state->debug.commRegistry->communicators();

    auto repopulateCombo = [&](QComboBox* combo) -> QString {
        if (!combo) return QStringLiteral("MPI_COMM_WORLD");
        const QSignalBlocker sb(combo);
        const QString prev = combo->currentData().toString();
        combo->clear();
        bool hasWorld = false;
        for (const auto& c : comms) {
            if (c.id == QLatin1String("MPI_COMM_WORLD")) { hasWorld = true; break; }
        }
        if (!hasWorld) combo->addItem(tr("All (MPI_COMM_WORLD)"), QStringLiteral("MPI_COMM_WORLD"));
        for (const auto& c : comms) combo->addItem(c.label, c.id);
        const int idx = prev.isEmpty() ? 0 : combo->findData(prev);
        combo->setCurrentIndex(idx >= 0 ? idx : 0);
        return combo->currentData().toString();
    };

    const QString rackComm = repopulateCombo(m_state->chrome.serverRackCommCombo);
    const QString watchComm = repopulateCombo(m_state->chrome.watchCommCombo);
    applyServerRackCommunicatorFilter(rackComm);
    applyWatchCommunicatorFilter(watchComm);
    if (m_state->chrome.callStackDockWidget) {
        m_state->chrome.callStackDockWidget->setCommunicators(comms);
    }
}

void MainWindow::applyServerRackCommunicatorFilter(const QString& commId) {
    const auto comm = (m_state->debug.commRegistry && !commId.isEmpty())
                          ? m_state->debug.commRegistry->communicatorById(commId)
                          : std::nullopt;
    if (m_state->chrome.serverRackView) {
        m_state->chrome.serverRackView->setCommunicatorFilter(comm);
    }
    if (m_state->chrome.serverRackCartGrid) {
        if (comm.has_value() && comm->cart.isValid()) {
            m_state->chrome.serverRackCartGrid->setCommunicator(comm);
            if (m_state->chrome.serverRackView) {
                m_state->chrome.serverRackCartGrid->setRankStateStrings(m_state->chrome.serverRackView->rankStateStrings());
                m_state->chrome.serverRackCartGrid->setSelectedWorldRank(m_state->chrome.serverRackView->selectedRank());
            }
        } else {
            m_state->chrome.serverRackCartGrid->setCommunicator(std::nullopt);
        }
    }
}

void MainWindow::applyWatchCommunicatorFilter(const QString& commId) {
    if (!m_state->chrome.differentialGrid) return;
    if (!m_state->debug.commRegistry || commId.isEmpty() || commId == QLatin1String("MPI_COMM_WORLD")) {
        m_state->chrome.differentialGrid->clearRankFilter();
        return;
    }
    const auto comm = m_state->debug.commRegistry->communicatorById(commId);
    if (!comm.has_value()) {
        m_state->chrome.differentialGrid->clearRankFilter();
        return;
    }
    m_state->chrome.differentialGrid->setRankFilter(comm->worldRankSet(), comm->id);
}

QString MainWindow::checkJumpLexicalScopeHazard(const QString& sourceText, int currentLine,
                                                int targetLine, const QString& currentFunction) {
    if (sourceText.isEmpty() || targetLine <= 0) return QString();
    const QStringList rawLines = sourceText.split(QLatin1Char('\n'));
    if (targetLine > rawLines.size()) return QString();

    // Strip comments and string literals line-by-line while tracking brace depth and scope stacks.
    bool inBlockComment = false;
    QStringList cleanLines;
    cleanLines.reserve(rawLines.size());
    for (const QString& rl : rawLines) {
        QString out;
        bool inStr = false;
        for (int i = 0; i < rl.size(); ++i) {
            if (inBlockComment) {
                if (i + 1 < rl.size() && rl[i] == QLatin1Char('*') && rl[i + 1] == QLatin1Char('/')) {
                    inBlockComment = false;
                    ++i;
                }
                continue;
            }
            if (inStr) {
                if (rl[i] == QLatin1Char('\\') && i + 1 < rl.size()) { ++i; continue; }
                if (rl[i] == QLatin1Char('"')) inStr = false;
                continue;
            }
            if (i + 1 < rl.size() && rl[i] == QLatin1Char('/') && rl[i + 1] == QLatin1Char('/')) break;
            if (i + 1 < rl.size() && rl[i] == QLatin1Char('/') && rl[i + 1] == QLatin1Char('*')) {
                inBlockComment = true;
                ++i;
                continue;
            }
            if (rl[i] == QLatin1Char('"')) { inStr = true; out.append(QLatin1Char(' ')); continue; }
            out.append(rl[i]);
        }
        cleanLines.append(out.trimmed());
    }

    struct FuncRange { QString name; int startLine = 0; int endLine = 0; int bodyDepth = 1; };
    QVector<FuncRange> funcs;
    QVector<int> braceStack, curScopeStack, tgtScopeStack;
    QString pendingFuncName;
    int pendingFuncLine = -1, activeFuncIdx = -1;
    static const QRegularExpression kFuncHdrRe(
        QStringLiteral("(?:^|[\\s*&>])([~A-Za-z_][A-Za-z0-9_:]*)\\s*\\([^;]*\\)\\s*(?:const|noexcept|override|final|\\s)*\\{?$"));
    static const QSet<QString> kCtrlWords = {
        QStringLiteral("if"), QStringLiteral("else"), QStringLiteral("for"), QStringLiteral("while"),
        QStringLiteral("switch"), QStringLiteral("catch"), QStringLiteral("return"), QStringLiteral("sizeof")};

    for (int i = 0; i < cleanLines.size(); ++i) {
        const int ln = i + 1;
        const QString& cl = cleanLines.at(i);
        if (ln == currentLine) curScopeStack = braceStack;
        if (ln == targetLine) tgtScopeStack = braceStack;

        if (activeFuncIdx < 0 && !cl.isEmpty() && !cl.endsWith(QLatin1Char(';'))) {
            if (const auto fm = kFuncHdrRe.match(cl); fm.hasMatch() && !kCtrlWords.contains(fm.captured(1))) {
                pendingFuncName = fm.captured(1);
                pendingFuncLine = ln;
            }
        }
        for (qsizetype ci = 0; ci < cl.size(); ++ci) {
            const char16_t ch = cl.at(ci).unicode();
            if (ch == u'{') {
                braceStack.append(ln);
                if (activeFuncIdx < 0 && pendingFuncLine > 0 && ln - pendingFuncLine <= 3) {
                    funcs.append({pendingFuncName, pendingFuncLine, static_cast<int>(rawLines.size()),
                                  static_cast<int>(braceStack.size())});
                    activeFuncIdx = funcs.size() - 1;
                    pendingFuncLine = -1;
                }
            } else if (ch == u'}' && !braceStack.isEmpty()) {
                if (activeFuncIdx >= 0 && static_cast<int>(braceStack.size()) == funcs[activeFuncIdx].bodyDepth) {
                    funcs[activeFuncIdx].endLine = ln;
                    activeFuncIdx = -1;
                }
                braceStack.removeLast();
            }
        }
    }

    // 1. Check whether targetLine leaves the enclosing function frame.
    const FuncRange* curFunc = nullptr;
    for (const auto& fr : funcs) {
        if (currentLine > 0 && currentLine >= fr.startLine && currentLine <= fr.endLine) { curFunc = &fr; break; }
        if (currentLine <= 0 && !currentFunction.isEmpty() && fr.name.endsWith(currentFunction)) { curFunc = &fr; break; }
    }
    if (curFunc && (targetLine < curFunc->startLine || targetLine > curFunc->endLine)) {
        return QStringLiteral("Target line %1 lies outside the current function '%2' (lines %3-%4). Jumping across function frames can corrupt the call stack, saved registers, and C++ destructors.")
            .arg(targetLine).arg(curFunc->name).arg(curFunc->startLine).arg(curFunc->endLine);
    }
    if (currentLine <= 0 || targetLine == currentLine) return QString();

    // 2. Check whether jumping crosses nested lexical { ... } block boundaries.
    if (curScopeStack != tgtScopeStack) {
        return QStringLiteral("Jumping from line %1 to line %2 crosses a lexical block scope boundary. Skipping block entry/exit may bypass C++ constructors or RAII destructors.")
            .arg(currentLine).arg(targetLine);
    }

    // 3. Check whether jumping crosses local variable declarations/initializations in the same block.
    static const QRegularExpression kVarDeclRe(
        QStringLiteral("^(?:(?:const|constexpr|static|volatile|mutable|unsigned|signed|long|short|struct|class)\\s+)*"
                       "(auto|bool|char|short|int|long|float|double|size_t|int\\d+_t|uint\\d+_t|[A-Za-z_][A-Za-z0-9_:<>]*)\\s*"
                       "(?:[*&]+\\s*)*([A-Za-z_][A-Za-z0-9_]*)\\s*(?:=|\\{|\\(|\\[|;)"));
    static const QSet<QString> kNonTypeWords = {
        QStringLiteral("return"), QStringLiteral("if"), QStringLiteral("else"), QStringLiteral("for"),
        QStringLiteral("while"), QStringLiteral("do"), QStringLiteral("switch"), QStringLiteral("case"),
        QStringLiteral("break"), QStringLiteral("continue"), QStringLiteral("goto"), QStringLiteral("throw"),
        QStringLiteral("delete"), QStringLiteral("typedef"), QStringLiteral("using"), QStringLiteral("co_return")};
    const int scanStart = (std::min)(currentLine, targetLine);
    const int scanEnd = (std::max)(currentLine, targetLine) - 1;
    QStringList crossedDecls;
    for (int ln = scanStart; ln <= scanEnd && ln <= cleanLines.size(); ++ln) {
        const QString& cl = cleanLines.at(ln - 1);
        if (cl.isEmpty() || cl.startsWith(QLatin1Char('#'))) continue;
        if (const auto dm = kVarDeclRe.match(cl); dm.hasMatch() && !kNonTypeWords.contains(dm.captured(1))) {
            crossedDecls.append(QString::number(ln));
        }
    }
    if (!crossedDecls.isEmpty()) {
        return QStringLiteral("Jumping from line %1 to line %2 crosses local variable initialization(s) on line(s) %3. Uninitialized stack variables or skipped C++ destructors may cause undefined behavior.")
            .arg(currentLine).arg(targetLine).arg(crossedDecls.join(QStringLiteral(", ")));
    }
    return QString();
}

}  // namespace gridlock::ui
