/**
 * @file HpcSettingsPages.cpp
 * @brief Implementations of HpcSettingsPage and HpcIntegrationSettingsPage UI construction and settings sync.
 */

#include "HpcSettingsPages.hpp"
#include "PreferencesFormHelpers.hpp"
#include "../../../core/managers/ConfigManager.hpp"

#include <QDir>
#include <QFileDialog>
#include <QFont>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>
#include <algorithm>

namespace gridlock::ui {

using prefs_detail::addFormNote;
using prefs_detail::createStandardPageForm;
using prefs_detail::setComboTextValue;

// ============================================================================
// HpcSettingsPage Implementation
// ============================================================================

/**
 * @brief Constructs local cluster topology and environment settings page.
 * @param parent Optional parent widget.
 */
HpcSettingsPage::HpcSettingsPage(QWidget* parent)
    : QWidget(parent) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(20, 16, 20, 20);
    root->setSpacing(14);

    auto* pageHeading = new QLabel(tr("<b>HPC / Cluster</b>"), this);
    pageHeading->setObjectName(QStringLiteral("heading"));
    root->addWidget(pageHeading);

    auto* pageSep = new QLabel(this);
    pageSep->setFixedHeight(1);
    pageSep->setObjectName(QStringLiteral("separator"));
    root->addWidget(pageSep);

    auto makeSection = [&](const QString& title, const QString& subtitle) -> QFormLayout* {
        auto* card = new QWidget(this);
        card->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        auto* cardLayout = new QVBoxLayout(card);
        cardLayout->setContentsMargins(0, 4, 0, 4);
        cardLayout->setSpacing(6);

        auto* titleLbl = new QLabel(tr("<b>%1</b>").arg(title), card);
        titleLbl->setObjectName(QStringLiteral("heading"));
        cardLayout->addWidget(titleLbl);

        const auto subPal = gridlock::core::ThemeManager::activePalette();
        const qreal subPt = (std::max)(9.5, gridlock::core::ThemeManager::uiFont().pointSizeF() - 0.5);
        auto* subLbl = new QLabel(subtitle, card);
        subLbl->setStyleSheet(QStringLiteral("color: %1; font-size: %2pt;")
                                  .arg(subPal.textHex, QString::number(subPt, 'g', 4)));
        subLbl->setWordWrap(true);
        cardLayout->addWidget(subLbl);

        auto* form = new QFormLayout();
        form->setContentsMargins(0, 6, 0, 0);
        form->setSpacing(10);
        form->setLabelAlignment(Qt::AlignRight | Qt::AlignTop);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        cardLayout->addLayout(form);

        root->addWidget(card);
        return form;
    };

    // Section 1: MPI Runtime & Rank Placement.
    auto* mpiForm = makeSection(
        tr("MPI Runtime &amp; Rank Placement"),
        tr("Configure optional MPI hostfiles, per-rank environment variables, and node affinity pinning."));

    auto* hostsContainer = new QWidget(this);
    hostsContainer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto* hostsCol = new QVBoxLayout(hostsContainer);
    hostsCol->setContentsMargins(0, 0, 0, 0);
    hostsCol->setSpacing(3);

    auto* hostsRow = new QHBoxLayout();
    hostsRow->setContentsMargins(0, 0, 0, 0);
    hostsRow->setSpacing(6);
    m_hostsFileEdit = new QLineEdit(hostsContainer);
    m_hostsFileEdit->setPlaceholderText(tr("(not set - use default hosts)"));
    m_hostsFileEdit->setToolTip(
        tr("Path to an MPI hostfile. When set, --hostfile <path> is passed to the\n"
           "MPI launcher. Leave empty to let the launcher choose nodes automatically."));
    auto* browseBtn = new QPushButton(tr("Browse…"), hostsContainer);
    browseBtn->setMinimumWidth(92);
    connect(browseBtn, &QPushButton::clicked, this, [this]() {
        const QString path = QFileDialog::getOpenFileName(
            this, tr("Select MPI Hosts File"),
            m_hostsFileEdit->text().isEmpty() ? QDir::homePath() : m_hostsFileEdit->text(),
            tr("All Files (*)"), nullptr, QFileDialog::DontUseNativeDialog);
        if (!path.isEmpty()) m_hostsFileEdit->setText(path);
    });
    hostsRow->addWidget(m_hostsFileEdit, 1);
    hostsRow->addWidget(browseBtn);
    hostsCol->addLayout(hostsRow);

    const auto hpcPal = gridlock::core::ThemeManager::activePalette();
    const qreal hintPt = (std::max)(9.5, gridlock::core::ThemeManager::uiFont().pointSizeF() - 0.5);
    auto* hostsHint = new QLabel(
        tr("Optional hostfile override passed to mpirun via --hostfile."),
        hostsContainer);
    hostsHint->setStyleSheet(QStringLiteral("color: %1; font-size: %2pt; margin-top: 2px;")
                                 .arg(hpcPal.textHex, QString::number(hintPt, 'g', 4)));
    hostsHint->setWordWrap(true);
    hostsCol->addWidget(hostsHint);
    mpiForm->addRow(tr("MPI Hosts File:"), hostsContainer);

    m_envVarsEdit = new QPlainTextEdit(this);
    m_envVarsEdit->setFixedHeight(88);
    m_envVarsEdit->setPlaceholderText(
        tr("One key=value pair per line\ne.g.  OMPI_MCA_btl=tcp,self\n      UCX_NET_DEVICES=eth0"));
    m_envVarsEdit->setToolTip(
        tr("MPI environment variables injected into launched rank processes.\nOne entry per line: KEY=VALUE"));
    mpiForm->addRow(tr("MPI Env Vars:"), m_envVarsEdit);

    m_strictAffinityBox = new QCheckBox(tr("Bind ranks to individual nodes (--map-by node)"), this);
    m_strictAffinityBox->setToolTip(
        tr("Passes --map-by node to the MPI launcher so each rank is pinned to\n"
           "a separate physical node. Useful for NUMA-sensitive workloads."));
    mpiForm->addRow(tr("Strict Node Affinity:"), m_strictAffinityBox);

    auto* midSep = new QLabel(this);
    midSep->setFixedHeight(1);
    midSep->setObjectName(QStringLiteral("separator"));
    root->addWidget(midSep);

    // Section 2: Remote & Slurm Attach Defaults.
    auto* remoteForm = makeSection(
        tr("Remote &amp; Slurm Attach Defaults"),
        tr("Control per-rank gdbserver port allocation, socket startup retries, and experimental Slurm menu access."));

    m_baseGdbserverPortBox = new QSpinBox(this);
    m_baseGdbserverPortBox->setObjectName(QStringLiteral("baseGdbserverPortSpin"));
    m_baseGdbserverPortBox->setRange(1024, 65000);
    m_baseGdbserverPortBox->setValue(2345);
    m_baseGdbserverPortBox->setMinimumWidth(120);
    m_baseGdbserverPortBox->setToolTip(
        tr("Starting TCP port for per-rank gdbserver listeners (rank r binds base_port + r)."));
    remoteForm->addRow(tr("Base GDBServer Port:"), m_baseGdbserverPortBox);

    m_portValidationLabel = new QLabel(this);
    m_portValidationLabel->setObjectName(QStringLiteral("baseGdbserverPortValidationLabel"));
    m_portValidationLabel->setStyleSheet(QStringLiteral("color: %1; font-weight: bold;").arg(hpcPal.errorHex));
    m_portValidationLabel->setWordWrap(true);
    m_portValidationLabel->setVisible(false);
    remoteForm->addRow(QString(), m_portValidationLabel);
    connect(m_baseGdbserverPortBox, qOverload<int>(&QSpinBox::valueChanged), this, [this](int) {
        auto& cfg = gridlock::core::ConfigManager::instance();
        const int ranks = (std::max)(1, (std::max)(cfg.defaultRanks(), cfg.loadProjectSettings().mpiRanks));
        validatePortRange(ranks);
    });

    m_attachRetryTimeoutBox = new QSpinBox(this);
    m_attachRetryTimeoutBox->setObjectName(QStringLiteral("attachRetryTimeoutSpin"));
    m_attachRetryTimeoutBox->setRange(2, 120);
    m_attachRetryTimeoutBox->setValue(15);
    m_attachRetryTimeoutBox->setSuffix(tr(" s"));
    m_attachRetryTimeoutBox->setMinimumWidth(120);
    m_attachRetryTimeoutBox->setToolTip(
        tr("How long GridLock retries remote gdbserver connections while srun/mpirun starts ranks."));
    remoteForm->addRow(tr("Attach Retry Timeout (s):"), m_attachRetryTimeoutBox);

    auto* slurmOptInWidget = new QWidget(this);
    slurmOptInWidget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto* slurmOptInLayout = new QVBoxLayout(slurmOptInWidget);
    slurmOptInLayout->setContentsMargins(0, 0, 0, 0);
    slurmOptInLayout->setSpacing(3);

    m_enableSlurmMenuBox = new QCheckBox(tr("Show \"Submit Slurm Job...\" in File menu"), slurmOptInWidget);
    m_enableSlurmMenuBox->setObjectName(QStringLiteral("enableSlurmMenuCheck"));
    m_enableSlurmMenuBox->setChecked(false);
    slurmOptInLayout->addWidget(m_enableSlurmMenuBox);

    m_slurmWarningLabel = new QLabel(tr("Experimental, untested, not responsible for breakage"), slurmOptInWidget);
    m_slurmWarningLabel->setObjectName(QStringLiteral("slurmExperimentalWarningLabel"));
    m_slurmWarningLabel->setStyleSheet(QStringLiteral("color: %1; font-weight: bold;").arg(hpcPal.errorHex));
    m_slurmWarningLabel->setContentsMargins(0, 0, 0, 0);
    m_slurmWarningLabel->setWordWrap(true);
    slurmOptInLayout->addWidget(m_slurmWarningLabel);

    auto* configSlurmRow = new QHBoxLayout();
    configSlurmRow->setContentsMargins(0, 4, 0, 0);
    auto* configSlurmBtn = new QPushButton(tr("Configure Slurm Script && Paths..."), slurmOptInWidget);
    configSlurmBtn->setObjectName(QStringLiteral("configureSlurmIntegrationButton"));
    configSlurmBtn->setToolTip(tr("Open the HPC Integration page to edit #SBATCH directives and Slurm tool paths."));
    connect(configSlurmBtn, &QPushButton::clicked, this, &HpcSettingsPage::openHpcIntegrationRequested);
    configSlurmRow->addWidget(configSlurmBtn);
    configSlurmRow->addStretch(1);
    slurmOptInLayout->addLayout(configSlurmRow);

    remoteForm->addRow(tr("Slurm Integration:"), slurmOptInWidget);

    auto* footerNote = new QLabel(
        tr("Changes are applied on the <b>next</b> debug session launch."),
        this);
    footerNote->setStyleSheet(QStringLiteral("color: %1; font-size: %2pt; margin-top: 6px;")
                                  .arg(hpcPal.textHex, QString::number(hintPt, 'g', 4)));
    footerNote->setWordWrap(true);
    root->addWidget(footerNote);
    root->addStretch(1);

    loadFromSettings();
}

QString HpcSettingsPage::hostsFile() const { return m_hostsFileEdit->text().trimmed(); }
QString HpcSettingsPage::envVars() const { return m_envVarsEdit->toPlainText().trimmed(); }
bool HpcSettingsPage::strictAffinity() const { return m_strictAffinityBox->isChecked(); }
bool HpcSettingsPage::enableSlurmMenu() const { return m_enableSlurmMenuBox && m_enableSlurmMenuBox->isChecked(); }
int HpcSettingsPage::baseGdbserverPort() const { return m_baseGdbserverPortBox ? m_baseGdbserverPortBox->value() : 2345; }
std::chrono::seconds HpcSettingsPage::attachRetryTimeout() const {
    return std::chrono::seconds(m_attachRetryTimeoutBox ? m_attachRetryTimeoutBox->value() : 15);
}

bool HpcSettingsPage::validatePortRange(int configuredRanks) {
    const int ranks = (std::max)(1, configuredRanks);
    const int basePort = baseGdbserverPort();
    const bool ok = (basePort + ranks <= 65535);
    if (m_portValidationLabel) {
        if (!ok) {
            m_portValidationLabel->setText(
                tr("Base port %1 + %2 ranks exceeds TCP port 65535 (max base port for %2 ranks: %3).")
                    .arg(basePort)
                    .arg(ranks)
                    .arg(65535 - ranks));
        } else {
            m_portValidationLabel->clear();
        }
        m_portValidationLabel->setVisible(!ok);
    }
    return ok;
}

QString HpcSettingsPage::portValidationText() const {
    return m_portValidationLabel ? m_portValidationLabel->text() : QString();
}

/**
 * @brief Restores cluster settings from ConfigManager.
 */
void HpcSettingsPage::loadFromSettings() {
    const auto hs = gridlock::core::ConfigManager::instance().hpcSettings();
    m_hostsFileEdit->setText(hs.hostsFile);
    m_envVarsEdit->setPlainText(hs.envVars);
    m_strictAffinityBox->setChecked(hs.strictAffinity);
    if (m_baseGdbserverPortBox) m_baseGdbserverPortBox->setValue(std::clamp(hs.baseGdbserverPort, 1024, 65000));
    if (m_attachRetryTimeoutBox) {
        m_attachRetryTimeoutBox->setValue(static_cast<int>(
            std::clamp(hs.attachRetryTimeout, std::chrono::seconds(2), std::chrono::seconds(120)) /
            std::chrono::seconds(1)));
    }
    if (m_enableSlurmMenuBox) m_enableSlurmMenuBox->setChecked(hs.enableSlurmMenu);
}

// ============================================================================
// HpcIntegrationSettingsPage Implementation
// ============================================================================

/**
 * @brief Constructs remote SSH, 16-directive SLURM batch, and Spack integration page.
 * @param parent Optional parent widget.
 */
HpcIntegrationSettingsPage::HpcIntegrationSettingsPage(QWidget* parent)
    : QWidget(parent) {
    auto* form = new QFormLayout(this);
    form->setContentsMargins(20, 16, 20, 24);
    form->setSpacing(10);
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    auto addSectionHeading = [&](const QString& title) {
        auto* lbl = new QLabel(title, this);
        lbl->setObjectName(QStringLiteral("heading"));
        form->addRow(lbl);
    };

    // 1. SSH Remote node credentials section.
    addSectionHeading(tr("<b>Remote SSH Connection</b>"));

    m_sshHostEdit = new QLineEdit(this);
    m_sshHostEdit->setPlaceholderText(tr("e.g. login.hpc.university.edu"));
    m_sshHostEdit->setToolTip(tr("Hostname or IP of the HPC login node."));
    form->addRow(tr("SSH Host:"), m_sshHostEdit);

    m_sshUserEdit = new QLineEdit(this);
    m_sshUserEdit->setPlaceholderText(tr("your_hpc_username"));
    form->addRow(tr("SSH User:"), m_sshUserEdit);

    auto* keyRow = new QHBoxLayout();
    m_sshKeyEdit = new QLineEdit(this);
    m_sshKeyEdit->setPlaceholderText(tr("~/.ssh/id_rsa"));
    m_sshKeyEdit->setToolTip(tr("Path to the private SSH key file used for authentication."));
    auto* keyBrowse = new QPushButton(tr("Browse…"), this);
    keyBrowse->setMinimumWidth(92);
    connect(keyBrowse, &QPushButton::clicked, this, [this]() {
        const QString path = QFileDialog::getOpenFileName(
            this, tr("Select SSH Private Key"), QDir::homePath(),
            tr("SSH Keys (id_rsa id_ed25519 *.pem);; All Files (*)"), nullptr,
            QFileDialog::DontUseNativeDialog);
        if (!path.isEmpty()) m_sshKeyEdit->setText(path);
    });
    keyRow->addWidget(m_sshKeyEdit, 1);
    keyRow->addWidget(keyBrowse);
    form->addRow(tr("SSH Key Path:"), keyRow);

    // 2. SLURM Batch Configuration section with responsive script loader and 16 full-width directives.
    addSectionHeading(tr("<b>SLURM Batch Configuration</b>"));

    auto* sbatchContainer = new QVBoxLayout();
    sbatchContainer->setSpacing(6);
    m_sbatchFilePathEdit = new QLineEdit(this);
    m_sbatchFilePathEdit->setPlaceholderText(
        tr("Select an existing .sbatch / .slurm / .sh script to auto-populate fields..."));
    sbatchContainer->addWidget(m_sbatchFilePathEdit);

    auto* sbatchBtnRow = new QHBoxLayout();
    sbatchBtnRow->setSpacing(8);
    auto* loadSbatchBtn = new QPushButton(tr("Load && Auto-Detect .sbatch Script..."), this);
    loadSbatchBtn->setObjectName(QStringLiteral("loadSlurmScriptButton"));
    auto* syncPreviewBtn = new QPushButton(tr("Sync Fields -> Script Preview"), this);
    connect(loadSbatchBtn, &QPushButton::clicked, this, [this]() {
        const QString path = QFileDialog::getOpenFileName(
            this, tr("Select SLURM Batch Script"), QDir::currentPath(),
            tr("SLURM Batch Scripts (*.sbatch *.slurm *.job *.sh);;All Files (*)"),
            nullptr, QFileDialog::DontUseNativeDialog);
        if (!path.isEmpty()) loadSlurmBatchScriptFile(path);
    });
    sbatchBtnRow->addWidget(loadSbatchBtn);
    sbatchBtnRow->addWidget(syncPreviewBtn);
    sbatchBtnRow->addStretch(1);
    sbatchContainer->addLayout(sbatchBtnRow);
    form->addRow(tr("Batch Script:"), sbatchContainer);

    m_jobNameEdit = new QLineEdit(this);
    m_jobNameEdit->setPlaceholderText(tr("gridlock_debug"));
    m_jobNameEdit->setToolTip(tr("SLURM job name (--job-name / -J)."));
    form->addRow(tr("Job Name:"), m_jobNameEdit);

    m_accountEdit = new QLineEdit(this);
    m_accountEdit->setPlaceholderText(tr("(optional allocation / project)"));
    m_accountEdit->setToolTip(tr("SLURM allocation or project account (--account / -A)."));
    form->addRow(tr("Account:"), m_accountEdit);

    m_partitionCombo = new QComboBox(this);
    m_partitionCombo->setEditable(true);
    m_partitionCombo->addItems({QStringLiteral("batch"), QStringLiteral("debug"), QStringLiteral("gpu"),
                                QStringLiteral("compute"), QStringLiteral("interactive"), QStringLiteral("highmem"), QStringLiteral("long")});
    m_partitionCombo->setToolTip(tr("Target SLURM queue or partition (--partition / -p)."));
    form->addRow(tr("Partition:"), m_partitionCombo);

    m_qosCombo = new QComboBox(this);
    m_qosCombo->setEditable(true);
    m_qosCombo->addItems({QStringLiteral("(default)"), QStringLiteral("normal"), QStringLiteral("debug"),
                          QStringLiteral("high"), QStringLiteral("long"), QStringLiteral("standby")});
    m_qosCombo->setToolTip(tr("Quality of Service tier (--qos / -q)."));
    form->addRow(tr("QoS:"), m_qosCombo);

    m_timeCombo = new QComboBox(this);
    m_timeCombo->setEditable(true);
    m_timeCombo->addItems({QStringLiteral("00:15:00"), QStringLiteral("00:30:00"), QStringLiteral("01:00:00"), QStringLiteral("02:00:00"),
                           QStringLiteral("04:00:00"), QStringLiteral("08:00:00"), QStringLiteral("12:00:00"), QStringLiteral("24:00:00"),
                           QStringLiteral("48:00:00"), QStringLiteral("72:00:00")});
    m_timeCombo->setCurrentText(QStringLiteral("01:00:00"));
    m_timeCombo->setToolTip(tr("Maximum job wall-clock time (--time / -t)."));
    form->addRow(tr("Wall Time:"), m_timeCombo);

    m_nodesBox = new QSpinBox(this); m_nodesBox->setRange(1, 9999); m_nodesBox->setValue(1);
    m_nodesBox->setToolTip(tr("Number of compute nodes (--nodes / -N)."));
    form->addRow(tr("Nodes:"), m_nodesBox);

    m_tasksBox = new QSpinBox(this); m_tasksBox->setRange(1, 1024); m_tasksBox->setValue(4);
    m_tasksBox->setToolTip(tr("MPI tasks per compute node (--ntasks-per-node / -n)."));
    form->addRow(tr("Tasks / Node:"), m_tasksBox);

    m_cpusPerTaskBox = new QSpinBox(this); m_cpusPerTaskBox->setRange(1, 256); m_cpusPerTaskBox->setValue(1);
    m_cpusPerTaskBox->setToolTip(tr("CPU cores allocated per MPI task (--cpus-per-task)."));
    form->addRow(tr("CPUs / Task:"), m_cpusPerTaskBox);

    m_memCombo = new QComboBox(this);
    m_memCombo->setEditable(true);
    m_memCombo->setMinimumWidth(120);
    m_memCombo->addItems({QString(), QStringLiteral("4G"), QStringLiteral("8G"), QStringLiteral("16G"), QStringLiteral("32G"),
                          QStringLiteral("64G"), QStringLiteral("128G"), QStringLiteral("256G"), QStringLiteral("512G"),
                          QStringLiteral("0 (All Node Memory)")});
    m_memCombo->setCurrentText(QString());
    if (m_memCombo->lineEdit()) {
        m_memCombo->lineEdit()->setPlaceholderText(tr("(optional, e.g. 16G or per-cpu:4G)"));
    }
    m_memCombo->setToolTip(tr("Optional memory limit (--mem, or per-cpu:<size> for --mem-per-cpu). Leave blank for partition default."));
    form->addRow(tr("Memory:"), m_memCombo);

    auto* gpuRow = new QHBoxLayout(); gpuRow->setSpacing(8);
    m_gpuCheck = new QCheckBox(tr("Request GPUs"), this);
    m_gpuTypeEdit = new QLineEdit(this);
    m_gpuTypeEdit->setMinimumWidth(120);
    m_gpuTypeEdit->setPlaceholderText(tr("GPU model (e.g. a100, v100)"));
    m_gpuTypeEdit->setToolTip(tr("Optional GPU accelerator type for --gres=gpu:<type>:<count>."));
    m_gpuTypeEdit->setEnabled(false);
    m_gpusBox = new QSpinBox(this); m_gpusBox->setRange(1, 16); m_gpusBox->setMinimumWidth(110);
    m_gpusBox->setToolTip(tr("Number of GPUs per node."));
    m_gpusBox->setEnabled(false);
    connect(m_gpuCheck, &QCheckBox::toggled, m_gpuTypeEdit, &QLineEdit::setEnabled);
    connect(m_gpuCheck, &QCheckBox::toggled, m_gpusBox, &QSpinBox::setEnabled);
    gpuRow->addWidget(m_gpuCheck); gpuRow->addWidget(m_gpuTypeEdit, 1); gpuRow->addWidget(m_gpusBox);
    form->addRow(tr("GRES GPUs:"), gpuRow);

    m_constraintEdit = new QLineEdit(this);
    m_constraintEdit->setPlaceholderText(tr("e.g. rome, hdr, nvlink"));
    m_constraintEdit->setToolTip(tr("Node hardware feature constraint (--constraint / -C)."));
    form->addRow(tr("Constraint:"), m_constraintEdit);

    m_mpiLauncherCombo = new QComboBox(this);
    m_mpiLauncherCombo->setEditable(true);
    m_mpiLauncherCombo->addItems({QStringLiteral("srun"), QStringLiteral("mpirun"), QStringLiteral("mpiexec"), QStringLiteral("srun --mpi=pmix")});
    m_mpiLauncherCombo->setToolTip(tr("MPI job launcher command invoked inside the batch script."));
    form->addRow(tr("MPI Launcher:"), m_mpiLauncherCombo);

    m_modulesEdit = new QLineEdit(this);
    m_modulesEdit->setPlaceholderText(tr("e.g. gcc/13.2 openmpi/5.0 cuda/12.2"));
    m_modulesEdit->setToolTip(tr("Space-separated environment modules loaded via 'module load'."));
    form->addRow(tr("Modules:"), m_modulesEdit);

    m_outputLogEdit = new QLineEdit(this);
    m_outputLogEdit->setText(QStringLiteral("gridlock_%j.log"));
    m_outputLogEdit->setToolTip(tr("SLURM stdout log file pattern (--output / -o)."));
    form->addRow(tr("Output Log:"), m_outputLogEdit);

    m_errorLogEdit = new QLineEdit(this);
    m_errorLogEdit->setMinimumWidth(120);
    m_errorLogEdit->setPlaceholderText(tr("(optional --error / -e pattern, e.g. gridlock_%j.err)"));
    m_errorLogEdit->setToolTip(tr("Optional SLURM stderr log file pattern (--error / -e)."));
    form->addRow(tr("Error Log:"), m_errorLogEdit);

    m_mailTypeCombo = new QComboBox(this);
    m_mailTypeCombo->setEditable(true);
    m_mailTypeCombo->addItems({QStringLiteral("NONE"), QStringLiteral("END,FAIL"), QStringLiteral("ALL"), QStringLiteral("BEGIN,END,FAIL"), QStringLiteral("FAIL")});
    m_mailTypeCombo->setToolTip(tr("Email notification triggers (--mail-type)."));
    form->addRow(tr("Mail Type:"), m_mailTypeCombo);

    m_mailUserEdit = new QLineEdit(this);
    m_mailUserEdit->setPlaceholderText(tr("user@university.edu"));
    m_mailUserEdit->setToolTip(tr("Email address for SLURM job notifications (--mail-user)."));
    form->addRow(tr("Mail User:"), m_mailUserEdit);

    m_sbatchPathEdit = new QLineEdit(this);
    m_sbatchPathEdit->setMinimumWidth(120);
    m_sbatchPathEdit->setPlaceholderText(tr("sbatch"));
    m_sbatchPathEdit->setToolTip(tr("Path or command name for the Slurm sbatch executable."));
    form->addRow(tr("sbatch Path:"), m_sbatchPathEdit);

    m_squeuePathEdit = new QLineEdit(this);
    m_squeuePathEdit->setMinimumWidth(120);
    m_squeuePathEdit->setPlaceholderText(tr("squeue"));
    m_squeuePathEdit->setToolTip(tr("Path or command name for the Slurm squeue executable."));
    form->addRow(tr("squeue Path:"), m_squeuePathEdit);

    m_scontrolPathEdit = new QLineEdit(this);
    m_scontrolPathEdit->setMinimumWidth(120);
    m_scontrolPathEdit->setPlaceholderText(tr("scontrol"));
    m_scontrolPathEdit->setToolTip(tr("Path or command name for the Slurm scontrol executable."));
    form->addRow(tr("scontrol Path:"), m_scontrolPathEdit);

    auto* tplLabel = new QLabel(
        tr("Script Template (Use <tt>{FILE}</tt> as a placeholder for the target binary):"), this);
    tplLabel->setTextFormat(Qt::RichText);
    tplLabel->setWordWrap(true);
    tplLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    form->addRow(tplLabel);

    m_templateEdit = new QPlainTextEdit(this);
    m_templateEdit->setMinimumHeight(120);
    QFont mono(QStringLiteral("Monospace"), 9);
    mono.setStyleHint(QFont::TypeWriter);
    m_templateEdit->setFont(mono);
    form->addRow(m_templateEdit);

    // 3. Spack package manager environment configuration.
    addSectionHeading(tr("<b>Spack Package Manager</b>"));

    m_spackRootEdit = new QLineEdit(this);
    m_spackRootEdit->setPlaceholderText(tr("/opt/spack"));
    m_spackRootEdit->setToolTip(
        tr("Absolute path to the Spack installation on the remote node.\n"
           "GridLock will source \"<path>/share/spack/setup-env.sh\" before\n"
           "running any spack commands."));
    form->addRow(tr("Spack Install Path:"), m_spackRootEdit);

    connect(syncPreviewBtn, &QPushButton::clicked, this, [this]() {
        m_templateManuallyEdited = false;
        m_updatingWidgets = true;
        m_templateEdit->setPlainText(generateSlurmBatchScript());
        m_updatingWidgets = false;
    });

    auto bindAutoSyncLine = [this](QLineEdit* w) {
        connect(w, &QLineEdit::textEdited, this, [this]() { syncTemplateFromFieldsIfAuto(); });
    };
    auto bindAutoSyncCombo = [this](QComboBox* c) {
        connect(c, &QComboBox::currentTextChanged, this, [this, c](const QString&) {
            if (m_updatingWidgets) return;
            if (c == m_memCombo) m_parsedMemPerCpu.clear();
            syncTemplateFromFieldsIfAuto();
        });
    };
    for (QLineEdit* le : {m_jobNameEdit, m_accountEdit, m_gpuTypeEdit, m_constraintEdit,
                          m_modulesEdit, m_outputLogEdit, m_errorLogEdit, m_mailUserEdit}) {
        bindAutoSyncLine(le);
    }
    for (QComboBox* cb : {m_partitionCombo, m_qosCombo, m_timeCombo, m_memCombo, m_mpiLauncherCombo, m_mailTypeCombo}) {
        bindAutoSyncCombo(cb);
    }
    for (QSpinBox* sb : {m_nodesBox, m_tasksBox, m_cpusPerTaskBox, m_gpusBox}) {
        connect(sb, &QSpinBox::valueChanged, this, [this, sb](int) {
            if (m_updatingWidgets) return;
            if (sb == m_nodesBox || sb == m_tasksBox) m_parsedExplicitNtasks = 0;
            syncTemplateFromFieldsIfAuto();
        });
    }
    connect(m_gpuCheck, &QCheckBox::toggled, this, [this](bool) {
        if (!m_updatingWidgets) syncTemplateFromFieldsIfAuto();
    });
    connect(m_templateEdit, &QPlainTextEdit::textChanged, this, [this]() {
        if (m_updatingWidgets) return;
        m_templateManuallyEdited = true;
        m_updatingWidgets = true;
        parseDirectivesIntoFields(m_templateEdit->toPlainText(), false);
        m_updatingWidgets = false;
    });

    loadFromSettings();
}

void HpcIntegrationSettingsPage::syncTemplateFromFieldsIfAuto() {
    if (m_updatingWidgets || m_templateManuallyEdited) return;
    m_updatingWidgets = true;
    m_templateEdit->setPlainText(generateSlurmBatchScript());
    m_updatingWidgets = false;
}

QString HpcIntegrationSettingsPage::sshHost() const { return m_sshHostEdit->text().trimmed(); }
QString HpcIntegrationSettingsPage::sshUser() const { return m_sshUserEdit->text().trimmed(); }
QString HpcIntegrationSettingsPage::sshKeyPath() const { return m_sshKeyEdit->text().trimmed(); }
QString HpcIntegrationSettingsPage::slurmTemplate() const {
    return m_templateManuallyEdited ? m_templateEdit->toPlainText() : generateSlurmBatchScript();
}
QString HpcIntegrationSettingsPage::slurmPartition() const { return m_partitionCombo->currentText().trimmed(); }
int HpcIntegrationSettingsPage::slurmNodes() const { return m_nodesBox->value(); }
int HpcIntegrationSettingsPage::slurmTasks() const { return m_tasksBox->value(); }
bool HpcIntegrationSettingsPage::requestGpus() const { return m_gpuCheck->isChecked(); }
int HpcIntegrationSettingsPage::gpusPerNode() const { return m_gpusBox->value(); }
QString HpcIntegrationSettingsPage::jobName() const { return m_jobNameEdit->text().trimmed(); }
QString HpcIntegrationSettingsPage::account() const { return m_accountEdit->text().trimmed(); }
QString HpcIntegrationSettingsPage::qos() const { return m_qosCombo->currentText().trimmed(); }
QString HpcIntegrationSettingsPage::wallTime() const { return m_timeCombo->currentText().trimmed(); }
int HpcIntegrationSettingsPage::cpusPerTask() const { return m_cpusPerTaskBox->value(); }
QString HpcIntegrationSettingsPage::memory() const {
    if (!m_parsedMemPerCpu.isEmpty() && m_memCombo->currentText().trimmed().isEmpty()) {
        return QStringLiteral("per-cpu:%1").arg(m_parsedMemPerCpu);
    }
    return m_memCombo->currentText().trimmed();
}
QString HpcIntegrationSettingsPage::gpuType() const { return m_gpuTypeEdit->text().trimmed(); }
QString HpcIntegrationSettingsPage::constraint() const { return m_constraintEdit->text().trimmed(); }
QString HpcIntegrationSettingsPage::mpiLauncher() const { return m_mpiLauncherCombo->currentText().trimmed(); }
QString HpcIntegrationSettingsPage::modules() const { return m_modulesEdit->text().trimmed(); }
QString HpcIntegrationSettingsPage::outputLog() const { return m_outputLogEdit->text().trimmed(); }
QString HpcIntegrationSettingsPage::errorLog() const { return m_errorLogEdit->text().trimmed(); }
QString HpcIntegrationSettingsPage::mailType() const { return m_mailTypeCombo->currentText().trimmed(); }
QString HpcIntegrationSettingsPage::mailUser() const { return m_mailUserEdit->text().trimmed(); }
QString HpcIntegrationSettingsPage::scriptPath() const { return m_sbatchFilePathEdit->text().trimmed(); }
QString HpcIntegrationSettingsPage::sbatchPath() const {
    const QString v = m_sbatchPathEdit->text().trimmed();
    return v.isEmpty() ? QStringLiteral("sbatch") : v;
}
QString HpcIntegrationSettingsPage::squeuePath() const {
    const QString v = m_squeuePathEdit->text().trimmed();
    return v.isEmpty() ? QStringLiteral("squeue") : v;
}
QString HpcIntegrationSettingsPage::scontrolPath() const {
    const QString v = m_scontrolPathEdit->text().trimmed();
    return v.isEmpty() ? QStringLiteral("scontrol") : v;
}
QString HpcIntegrationSettingsPage::spackRoot() const { return m_spackRootEdit->text().trimmed(); }

gridlock::core::SlurmSettings HpcIntegrationSettingsPage::toSlurmSettings() const {
    gridlock::core::SlurmSettings sl;
    sl.scriptTemplate = slurmTemplate();
    sl.partition = slurmPartition();
    sl.nodes = slurmNodes();
    sl.tasksPerNode = slurmTasks();
    sl.requestGpus = requestGpus();
    sl.gpusPerNode = gpusPerNode();
    sl.spackRoot = spackRoot();
    sl.jobName = jobName();
    sl.account = account();
    sl.qos = qos();
    sl.wallTime = wallTime();
    sl.cpusPerTask = cpusPerTask();
    sl.memory = memory();
    sl.gpuType = gpuType();
    sl.constraint = constraint();
    sl.mpiLauncher = mpiLauncher();
    sl.modules = modules();
    sl.outputLog = outputLog();
    sl.errorLog = errorLog();
    sl.mailType = mailType();
    sl.mailUser = mailUser();
    sl.scriptPath = scriptPath();
    sl.sbatchPath = sbatchPath();
    sl.squeuePath = squeuePath();
    sl.scontrolPath = scontrolPath();
    return sl;
}

void HpcIntegrationSettingsPage::loadFromSettings() {
    auto& mgr = gridlock::core::ConfigManager::instance();
    const auto ssh = mgr.sshSettings();
    const auto slurm = mgr.slurmSettings();

    m_updatingWidgets = true;
    m_parsedExplicitNtasks = 0;
    m_parsedMemPerCpu.clear();
    m_parsedChdir.clear();
    m_parsedExclusive = false;

    m_sshHostEdit->setText(ssh.host);
    m_sshUserEdit->setText(ssh.user);
    m_sshKeyEdit->setText(ssh.keyPath);

    m_sbatchFilePathEdit->setText(slurm.scriptPath);
    m_jobNameEdit->setText(slurm.jobName.isEmpty() ? QStringLiteral("gridlock_debug") : slurm.jobName);
    m_accountEdit->setText(slurm.account);
    setComboTextValue(m_partitionCombo, slurm.partition.isEmpty() ? QStringLiteral("batch") : slurm.partition);
    setComboTextValue(m_qosCombo, slurm.qos.isEmpty() ? QStringLiteral("(default)") : slurm.qos);
    setComboTextValue(m_timeCombo, slurm.wallTime.isEmpty() ? QStringLiteral("01:00:00") : slurm.wallTime);
    m_nodesBox->setValue((std::max)(1, slurm.nodes));
    m_tasksBox->setValue((std::max)(1, slurm.tasksPerNode));
    m_cpusPerTaskBox->setValue((std::max)(1, slurm.cpusPerTask));
    if (slurm.memory.startsWith(QStringLiteral("per-cpu:"), Qt::CaseInsensitive)) {
        m_parsedMemPerCpu = slurm.memory.mid(8).trimmed();
        setComboTextValue(m_memCombo, QString());
    } else {
        setComboTextValue(m_memCombo, slurm.memory);
    }
    m_gpuCheck->setChecked(slurm.requestGpus);
    m_gpuTypeEdit->setText(slurm.gpuType);
    m_gpuTypeEdit->setEnabled(slurm.requestGpus);
    m_gpusBox->setValue((std::max)(1, slurm.gpusPerNode));
    m_gpusBox->setEnabled(slurm.requestGpus);
    m_constraintEdit->setText(slurm.constraint);
    setComboTextValue(m_mpiLauncherCombo, slurm.mpiLauncher.isEmpty() ? QStringLiteral("srun") : slurm.mpiLauncher);
    m_modulesEdit->setText(slurm.modules);
    m_outputLogEdit->setText(slurm.outputLog);
    m_errorLogEdit->setText(slurm.errorLog);
    setComboTextValue(m_mailTypeCombo, slurm.mailType.isEmpty() ? QStringLiteral("NONE") : slurm.mailType);
    m_mailUserEdit->setText(slurm.mailUser);
    m_sbatchPathEdit->setText(slurm.sbatchPath.isEmpty() ? QStringLiteral("sbatch") : slurm.sbatchPath);
    m_squeuePathEdit->setText(slurm.squeuePath.isEmpty() ? QStringLiteral("squeue") : slurm.squeuePath);
    m_scontrolPathEdit->setText(slurm.scontrolPath.isEmpty() ? QStringLiteral("scontrol") : slurm.scontrolPath);
    m_spackRootEdit->setText(slurm.spackRoot);

    const QString generated = generateSlurmBatchScript();
    if (!slurm.scriptTemplate.trimmed().isEmpty()) {
        m_templateEdit->setPlainText(slurm.scriptTemplate);
        m_templateManuallyEdited = (slurm.scriptTemplate.trimmed() != generated.trimmed());
    } else {
        m_templateEdit->setPlainText(generated);
        m_templateManuallyEdited = false;
    }
    m_updatingWidgets = false;
}

}  // namespace gridlock::ui
