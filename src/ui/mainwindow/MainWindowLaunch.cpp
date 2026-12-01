/**
 * @file MainWindowLaunch.cpp
 * @brief Named launch configuration toolbar selector, dialog launcher, and non-debugger execution (`Ctrl+F5`).
 */

#include "MainWindow.hpp"

#include <algorithm>

#include <QComboBox>
#include <QDir>
#include <QFileInfo>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTabWidget>
#include <QToolBar>

#include "../../core/hpc/gdb/MpiLauncherCommandBuilder.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/LaunchConfigManager.hpp"
#include "../dialogs/project/LaunchConfigDialog.hpp"

namespace gridlock::ui {

bool validateTargetExecutableForLaunch(const QString& targetPath, bool wasJustCompiled, QString* errorOut);

namespace {
class CompactToolbarComboBox final : public QComboBox {
public:
    CompactToolbarComboBox(int width, QWidget* parent = nullptr) : QComboBox(parent), m_width(width) {
        setFixedSize(width, 26);
    }
    QSize sizeHint() const override { return QSize(m_width, 26); }
    QSize minimumSizeHint() const override { return QSize(m_width, 26); }
private:
    int m_width;
};

class CompactToolbarSpinBox final : public QSpinBox {
public:
    CompactToolbarSpinBox(int width, QWidget* parent = nullptr) : QSpinBox(parent), m_width(width) {
        setFixedSize(width, 26);
    }
    QSize sizeHint() const override { return QSize(m_width, 26); }
    QSize minimumSizeHint() const override { return QSize(m_width, 26); }
private:
    int m_width;
};
}  // namespace

QComboBox* createCompactToolbarComboBox(QWidget* parent, int width) { return new CompactToolbarComboBox(width, parent); }
QSpinBox* createCompactToolbarSpinBox(QWidget* parent, int width) { return new CompactToolbarSpinBox(width, parent); }

QComboBox* MainWindow::createLaunchConfigSelector(QToolBar* toolbar) {
    m_launchConfigSelector = createCompactToolbarComboBox(toolbar, 74);
    m_launchConfigSelector->setObjectName(QStringLiteral("toolbarLaunchConfigSelector"));
    if (m_launchConfigSelector->view()) { m_launchConfigSelector->view()->setTextElideMode(Qt::ElideRight); m_launchConfigSelector->view()->setMinimumWidth(220); }
    m_launchConfigSelector->setToolTip(tr("Active Run / Debug Configuration"));
    connect(m_launchConfigSelector, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (!m_launchConfigSelector || index < 0) return;
        const QString data = m_launchConfigSelector->itemData(index).toString();
        if (data == QStringLiteral("__edit_launch_configs__")) {
            refreshLaunchConfigSelector();
            openLaunchConfigurationsDialog();
            return;
        }
        const QString ws = !m_activeWorkspaceDir.isEmpty()
                               ? m_activeWorkspaceDir
                               : gridlock::core::ConfigManager::instance().workspacePath();
        auto& lcm = gridlock::core::LaunchConfigManager::instance();
        if (lcm.setActiveConfigId(ws, data)) {
            const auto active = lcm.activeConfig(ws);
            if (m_rankCountSpin && active.mpiRanks > 0) m_rankCountSpin->setValue(active.mpiRanks);
            if (!active.targetBinary.isEmpty()) (void)selectTargetByName(active.targetBinary);
            syncCoordinatorWithConfig();
        }
    });
    refreshLaunchConfigSelector();
    return m_launchConfigSelector;
}

void MainWindow::refreshLaunchConfigSelector() {
    if (!m_launchConfigSelector) return;
    const QString ws = !m_activeWorkspaceDir.isEmpty()
                           ? m_activeWorkspaceDir
                           : gridlock::core::ConfigManager::instance().workspacePath();
    auto& lcm = gridlock::core::LaunchConfigManager::instance();
    const auto configs = lcm.loadForWorkspace(ws);
    const QString activeId = lcm.activeConfigId(ws);
    const QSignalBlocker blocker(m_launchConfigSelector);
    m_launchConfigSelector->clear();
    int activeIdx = 0;
    for (int i = 0; i < configs.size(); ++i) {
        m_launchConfigSelector->addItem(configs.at(i).name, configs.at(i).id);
        if (configs.at(i).id == activeId) activeIdx = i;
    }
    m_launchConfigSelector->addItem(tr("Edit Configurations..."), QStringLiteral("__edit_launch_configs__"));
    if (m_launchConfigSelector->count() > 1) m_launchConfigSelector->setCurrentIndex(activeIdx);
}

void MainWindow::openLaunchConfigurationsDialog() {
    const QString ws = !m_activeWorkspaceDir.isEmpty()
                           ? m_activeWorkspaceDir
                           : gridlock::core::ConfigManager::instance().workspacePath();
    LaunchConfigDialog dlg(ws, this);
    if (dlg.exec() == QDialog::Accepted) {
        refreshLaunchConfigSelector();
        const auto active = gridlock::core::LaunchConfigManager::instance().activeConfig(ws);
        if (m_rankCountSpin && active.mpiRanks > 0) m_rankCountSpin->setValue(active.mpiRanks);
        if (!active.targetBinary.isEmpty()) (void)selectTargetByName(active.targetBinary);
        syncCoordinatorWithConfig();
    }
}

bool MainWindow::isNonDebugRunActive() const {
    return m_nonDebugRunProcess && m_nonDebugRunProcess->state() != QProcess::NotRunning;
}

void MainWindow::stopNonDebugRunProcess() {
    if (!m_nonDebugRunProcess) return;
    QProcess* proc = m_nonDebugRunProcess.data();
    m_nonDebugRunProcess.clear();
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
    if (!m_previewFixtureOnly && !ensureTargetBinaryCompiled()) return false;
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

    const int ranks = std::max(1, m_rankCountSpin ? m_rankCountSpin->value() : ps.mpiRanks);
    const QString rawArgs = !cfg.programArgs(binPath).isEmpty()
                                ? cfg.programArgs(binPath)
                                : (!ps.targetArguments.isEmpty()
                                       ? ps.targetArguments
                                       : QString::fromStdString(ps.programArguments));
    const QStringList progArgs = QProcess::splitCommand(rawArgs);
    QString program = binPath;
    QStringList execArgs = progArgs;
    if (ranks > 1) {
        QString mpirun = QStandardPaths::findExecutable(QStringLiteral("mpirun"));
        if (mpirun.isEmpty()) mpirun = QStandardPaths::findExecutable(QStringLiteral("mpiexec"));
        if (!mpirun.isEmpty()) {
            gridlock::core::MpiLaunchOptions opts;
            opts.launcherExecutable = mpirun;
            opts.ranks = ranks;
            opts.rawExtraFlags = ps.mpiArgs;
            opts.targetBinary = binPath;
            const auto fam = gridlock::core::MpiLauncherCommandBuilder::resolveEffectiveFamily(
                gridlock::core::MpiLauncherFamily::Auto, mpirun);
            QStringList cmd = gridlock::core::MpiLauncherCommandBuilder::buildLaunchCommand(opts, fam);
            cmd.append(progArgs);
            if (!cmd.isEmpty()) {
                program = cmd.first();
                execArgs = cmd.mid(1);
            }
        }
    }

    auto* proc = new QProcess(this);
    m_nonDebugRunProcess = proc;
    const QString wd = QString::fromStdString(ps.workingDirectory).trimmed();
    if (!wd.isEmpty() && QDir(wd).exists()) proc->setWorkingDirectory(wd);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    const auto envMap = gridlock::core::LaunchConfigManager::parseEnvironmentLines(
        QString::fromStdString(ps.environmentVariables));
    for (auto it = envMap.constBegin(); it != envMap.constEnd(); ++it) env.insert(it.key(), it.value());
    proc->setProcessEnvironment(env);
    proc->setProcessChannelMode(QProcess::MergedChannels);

    selectBottomToolGroup(QStringLiteral("Debug"));
    if (auto* po = findChild<QWidget*>(QStringLiteral("ProgramOutputDock")); po && m_bottomTabs) {
        m_bottomTabs->setCurrentWidget(po);
    }
    syncProgramOutputForLaunch(ranks);
    if (m_programLaunchCommandEdit) {
        m_programLaunchCommandEdit->setText(program + QLatin1Char(' ') + execArgs.join(QLatin1Char(' ')));
    }

    connect(proc, &QProcess::readyReadStandardOutput, this, [this, proc]() {
        const QString chunk = QString::fromUtf8(proc->readAllStandardOutput());
        if (!chunk.isEmpty()) {
            appendProgramOutput(0, chunk, false);
            flushProgramOutputBatch();
        }
    });
    connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this, proc](int code, QProcess::ExitStatus) {
                const QString tail = QString::fromUtf8(proc->readAllStandardOutput());
                if (!tail.isEmpty()) appendProgramOutput(0, tail, false);
                appendProgramOutput(-1, QStringLiteral("[Process exited with code %1]").arg(code), code != 0);
                flushProgramOutputBatch();
                updateStatusTelemetry(m_currentSeekOrPc, QStringLiteral("IDLE"));
                if (m_nonDebugRunProcess == proc) m_nonDebugRunProcess.clear();
                proc->deleteLater();
            });
    updateStatusTelemetry(m_currentSeekOrPc, QStringLiteral("RUNNING (NO DEBUG)"));
    proc->start(program, execArgs);
    return proc->waitForStarted(1500);
}

}  // namespace gridlock::ui
