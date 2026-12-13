/**
 * @file HpcSettingsPages.hpp
 * @brief Declarations of HpcSettingsPage and HpcIntegrationSettingsPage widgets.
 */

#pragma once

#include "../../../core/managers/ConfigManager.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QSpinBox>
#include <QString>
#include <QTextEdit>
#include <QWidget>

namespace gridlock::ui {

/**
 * @class HpcSettingsPage
 * @brief Configuration panel for cluster hostfiles, environment variables, and node pinning.
 */
class HpcSettingsPage : public QWidget {
    Q_OBJECT

public:
    explicit HpcSettingsPage(QWidget* parent = nullptr);

    QString hostsFile() const;
    QString envVars() const;
    bool strictAffinity() const;
    bool enableSlurmMenu() const;
    int baseGdbserverPort() const;
    std::chrono::seconds attachRetryTimeout() const;
    bool validatePortRange(int configuredRanks);
    QString portValidationText() const;

    void loadFromSettings();

signals:
    void openHpcIntegrationRequested();

private:
    QLineEdit* m_hostsFileEdit = nullptr;
    QPlainTextEdit* m_envVarsEdit = nullptr;
    QCheckBox* m_strictAffinityBox = nullptr;
    QSpinBox* m_baseGdbserverPortBox = nullptr;
    QLabel* m_portValidationLabel = nullptr;
    QSpinBox* m_attachRetryTimeoutBox = nullptr;
    QCheckBox* m_enableSlurmMenuBox = nullptr;
    QLabel* m_slurmWarningLabel = nullptr;
};

/**
 * @class HpcIntegrationSettingsPage
 * @brief Configuration panel for remote SSH connections, SLURM templates, tool paths, and Spack roots.
 */
class HpcIntegrationSettingsPage : public QWidget {
    Q_OBJECT

public:
    explicit HpcIntegrationSettingsPage(QWidget* parent = nullptr);

    /// @name SSH settings
    /// @{
    /// @brief Returns the configured SSH host.
    QString sshHost() const;
    /// @brief Returns the configured SSH user name.
    QString sshUser() const;
    /// @brief Returns the configured SSH identity key path.
    QString sshKeyPath() const;
    /// @}

    /// @name SLURM batch settings
    /// @{
    /// @brief Returns the raw SLURM batch script template.
    QString slurmTemplate() const;
    /// @brief Returns the target SLURM partition.
    QString slurmPartition() const;
    /// @brief Returns the requested node count.
    int slurmNodes() const;
    /// @brief Returns the requested MPI task count.
    int slurmTasks() const;
    /// @brief Returns true if GPU resources are requested.
    bool requestGpus() const;
    /// @brief Returns the requested GPU count per node.
    int gpusPerNode() const;
    /// @brief Returns the SLURM job name.
    QString jobName() const;
    /// @brief Returns the SLURM accounting group.
    QString account() const;
    /// @brief Returns the SLURM QoS name.
    QString qos() const;
    /// @brief Returns the SLURM wall-time limit.
    QString wallTime() const;
    /// @brief Returns CPUs per task.
    int cpusPerTask() const;
    /// @brief Returns memory limit per node or task.
    QString memory() const;
    /// @brief Returns requested GPU architecture/type.
    QString gpuType() const;
    /// @brief Returns SLURM node feature constraint string.
    QString constraint() const;
    /// @brief Returns the configured MPI launcher executable.
    QString mpiLauncher() const;
    /// @brief Returns environment modules to load before execution.
    QString modules() const;
    /// @brief Returns the SLURM stdout log path pattern.
    QString outputLog() const;
    /// @brief Returns the SLURM stderr log path pattern.
    QString errorLog() const;
    /// @brief Returns the SLURM mail notification type.
    QString mailType() const;
    /// @brief Returns the SLURM notification email address.
    QString mailUser() const;
    /// @brief Returns the path to an external `.sbatch` script file.
    QString scriptPath() const;
    /// @brief Returns the `sbatch` binary path.
    QString sbatchPath() const;
    /// @brief Returns the `squeue` binary path.
    QString squeuePath() const;
    /// @brief Returns the `scontrol` binary path.
    QString scontrolPath() const;
    /// @brief Serializes UI fields into a `SlurmSettings` value struct.
    gridlock::core::SlurmSettings toSlurmSettings() const;
    /// @}

    /// @name SLURM batch script auto-detection and directive accessors
    /// @{
    /// @brief Parses `#SBATCH` directives from `scriptText` into form fields.
    bool parseSlurmBatchScript(const QString& scriptText);
    /// @brief Loads and parses a `.sbatch` script file from `filePath`.
    bool loadSlurmBatchScriptFile(const QString& filePath);
    /// @brief Generates a `.sbatch` script from current form fields.
    QString generateSlurmBatchScript() const;
    /// @brief Returns the current value of SLURM directive `key`.
    QString slurmFieldValue(const QString& key) const;
    /// @brief Sets the SLURM directive `key` to `value`.
    void setSlurmFieldValue(const QString& key, const QString& value);
    /// @brief Substitutes target binary path and extra arguments into `scriptTemplate`.
    static QString substituteTargetBinary(const QString& scriptTemplate,
                                          const QString& binaryPath,
                                          const QString& extraArgs = QString());
    /// @}

    /// @name Spack environment
    /// @{
    /// @brief Returns the configured Spack installation root path.
    QString spackRoot() const;
    /// @}

    /// @brief Reloads all HPC settings from `ConfigManager`.
    void loadFromSettings();

private:
    void syncTemplateFromFieldsIfAuto();
    bool parseDirectivesIntoFields(const QString& scriptText, bool updateTemplateBox);

    QLineEdit* m_sshHostEdit = nullptr;
    QLineEdit* m_sshUserEdit = nullptr;
    QLineEdit* m_sshKeyEdit = nullptr;

    /// @name SLURM Batch Configuration & CLI path controls
    /// @{
    QLineEdit* m_sbatchFilePathEdit = nullptr;
    QLineEdit* m_jobNameEdit = nullptr;
    QLineEdit* m_accountEdit = nullptr;
    QComboBox* m_partitionCombo = nullptr;
    QComboBox* m_qosCombo = nullptr;
    QComboBox* m_timeCombo = nullptr;
    QSpinBox* m_nodesBox = nullptr;
    QSpinBox* m_tasksBox = nullptr;
    QSpinBox* m_cpusPerTaskBox = nullptr;
    QComboBox* m_memCombo = nullptr;
    QCheckBox* m_gpuCheck = nullptr;
    QLineEdit* m_gpuTypeEdit = nullptr;
    QSpinBox* m_gpusBox = nullptr;
    QLineEdit* m_constraintEdit = nullptr;
    QComboBox* m_mpiLauncherCombo = nullptr;
    QLineEdit* m_modulesEdit = nullptr;
    QLineEdit* m_outputLogEdit = nullptr;
    QLineEdit* m_errorLogEdit = nullptr;
    QComboBox* m_mailTypeCombo = nullptr;
    QLineEdit* m_mailUserEdit = nullptr;
    QLineEdit* m_sbatchPathEdit = nullptr;
    QLineEdit* m_squeuePathEdit = nullptr;
    QLineEdit* m_scontrolPathEdit = nullptr;
    QPlainTextEdit* m_templateEdit = nullptr;
    QLineEdit* m_spackRootEdit = nullptr;
    /// @}

    /// @name Preserved extra directives from imported scripts for lossless round-tripping
    /// @{
    int m_parsedExplicitNtasks = 0;
    QString m_parsedMemPerCpu;
    QString m_parsedChdir;
    bool m_parsedExclusive = false;
    bool m_templateManuallyEdited = false;
    bool m_updatingWidgets = false;
    /// @}
};

}  // namespace gridlock::ui
