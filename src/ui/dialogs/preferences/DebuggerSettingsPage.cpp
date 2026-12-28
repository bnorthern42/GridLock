/**
 * @file DebuggerSettingsPage.cpp
 * @brief Implementation of the Debugger settings page widget.
 */

#include "DebuggerSettingsPage.hpp"
#include "../../../core/mpi/MpiLimits.hpp"
#include "PreferencesFormHelpers.hpp"
#include "../../../core/managers/ConfigManager.hpp"

#include <QAbstractItemView>
#include <QComboBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QPushButton>
#include <QVBoxLayout>

namespace gridlock::ui {

using prefs_detail::addBrowsePathRow;
using prefs_detail::addFormNote;
using prefs_detail::createStandardPageForm;

/**
 * @brief Constructs the debugging backend and MPI execution configuration page.
 * @param parent Optional parent widget.
 */
DebuggerSettingsPage::DebuggerSettingsPage(QWidget* parent)
    : QWidget(parent) {
    auto* form = createStandardPageForm(this, tr("<b>Debugger</b>"));

    // Local debugger backend engine selector (GDB, LLDB-DAP, CUDA-GDB, ROCm GDB).
    auto* engineCombo = new QComboBox(this);
    engineCombo->setObjectName(QStringLiteral("debuggerEngineCombo"));
    engineCombo->addItem(tr("GNU GDB (gdb)"), QStringLiteral("gdb"));
    engineCombo->addItem(tr("LLVM LLDB-DAP (lldb-dap)"), QStringLiteral("lldb-dap"));
    engineCombo->addItem(tr("NVIDIA CUDA-GDB (cuda-gdb)"), QStringLiteral("cuda-gdb"));
    engineCombo->addItem(tr("AMD ROCm GDB (rocgdb)"), QStringLiteral("rocgdb"));
    engineCombo->setToolTip(
        tr("Select the local debugger backend engine used for target attachment and MI/DAP sessions."));
    form->addRow(tr("Debugger Engine:"), engineCombo);

    // Default disassembly presentation view mode selector (CFG Map, Linear Assembly, Split CFG + Decompiler).
    auto* defModeCombo = new QComboBox(this);
    defModeCombo->setObjectName(QStringLiteral("defaultDisassemblyModeCombo"));
    defModeCombo->addItem(tr("Control Flow Graph (Map)"), QStringLiteral("cfg"));
    defModeCombo->addItem(tr("Linear Assembly List"), QStringLiteral("linear"));
    defModeCombo->addItem(tr("Split CFG + Pseudo-C (Heuristic)"), QStringLiteral("split"));
    defModeCombo->setToolTip(
        tr("Default presentation mode for DisassemblyView across debugging sessions."));
    form->addRow(tr("Default Disassembly View:"), defModeCombo);

    // Language server and adapter executable path browse inputs.
    m_clangdPathEdit = addBrowsePathRow(
        this, form, tr("Clangd Path:"), QStringLiteral("clangd"),
        tr("Path to the clangd language server executable."),
        tr("Select Clangd Executable"));
    m_clangdPathEdit->setObjectName(QStringLiteral("debuggerClangdPathEdit"));
    m_dapAdapterEdit = addBrowsePathRow(
        this, form, tr("DAP Adapter Path:"), QStringLiteral("lldb-dap"),
        tr("Path to the DAP server (e.g. lldb-dap)."),
        tr("Select DAP Adapter"));
    m_gdbPathEdit = addBrowsePathRow(
        this, form, tr("GDB Path:"), QStringLiteral("gdb"),
        tr("Full path to the GDB binary (e.g. gdb, rocgdb, cuda-gdb, or a custom build)."),
        tr("Select GDB Path"));

    connect(engineCombo, &QComboBox::currentIndexChanged, this, [this, engineCombo](int) {
        if (!m_gdbPathEdit) return;
        const QString eng = engineCombo->currentData().toString().trimmed().toLower();
        if (eng != QStringLiteral("gdb") && eng != QStringLiteral("cuda-gdb") &&
            eng != QStringLiteral("rocgdb")) {
            return;
        }
        m_gdbPathEdit->setPlaceholderText(eng);
        const QString cur = m_gdbPathEdit->text().trimmed();
        if (cur.isEmpty() || cur == QStringLiteral("gdb") ||
            cur == QStringLiteral("cuda-gdb") || cur == QStringLiteral("rocgdb")) {
            m_gdbPathEdit->setText(eng);
        }
    });

    // MPI launcher executable command.
    m_mpiExecEdit = new QLineEdit(this);
    m_mpiExecEdit->setPlaceholderText(tr("mpiexec"));
    m_mpiExecEdit->setToolTip(
        tr("MPI launcher used when attaching the debugger to MPI ranks."));
    form->addRow(tr("MPI Executable:"), m_mpiExecEdit);

    // MPI launcher dialect selector (Auto-detect, OpenMPI, MPICH / Intel MPI, Custom).
    m_mpiLauncherFamilyCombo = new QComboBox(this);
    m_mpiLauncherFamilyCombo->setObjectName(QStringLiteral("mpiLauncherFamilyCombo"));
    m_mpiLauncherFamilyCombo->addItem(tr("Auto-detect (mpirun --version)"), QStringLiteral("auto"));
    m_mpiLauncherFamilyCombo->addItem(tr("OpenMPI"), QStringLiteral("openmpi"));
    m_mpiLauncherFamilyCombo->addItem(tr("MPICH / Intel MPI"), QStringLiteral("mpich"));
    m_mpiLauncherFamilyCombo->addItem(tr("Custom (Raw Flags Only)"), QStringLiteral("custom"));
    m_mpiLauncherFamilyCombo->setToolTip(
        tr("Select how GridLock translates hostfile, node mapping, and oversubscription flags for your MPI launcher."));
    form->addRow(tr("MPI Launcher Family:"), m_mpiLauncherFamilyCombo);

    // Forwarded MPI command line arguments.
    m_mpiArgsEdit = new QLineEdit(this);
    m_mpiArgsEdit->setPlaceholderText(tr("e.g. --oversubscribe (OpenMPI) or raw launcher flags"));
    m_mpiArgsEdit->setToolTip(
        tr("Extra or raw launcher flags forwarded to the MPI launcher on every debug session."));
    form->addRow(tr("MPI Raw / Extra Flags:"), m_mpiArgsEdit);

    // Initial rank allocation count.
    m_rankBox = new QSpinBox(this);
    m_rankBox->setObjectName(QStringLiteral("defaultRanksSpin"));
    m_rankBox->setRange(1, gridlock::core::mpi::kMaxMpiRanks);
    m_rankBox->setToolTip(
        tr("Default number of MPI ranks for debugger sessions (minimum 1)."));
    form->addRow(tr("Default Rank Count:"), m_rankBox);

    // Floating point exception trapping checkbox.
    m_trapFpeCheck = new QCheckBox(tr("Trap FPE (NaN/Overflow)"), this);
    m_trapFpeCheck->setToolTip(
        tr("Automatically set GDB to catch floating-point traps."));
    form->addRow(QString(), m_trapFpeCheck);

    // Opt-in toggle controlling whether GDB skips ~/.gdbinit via --nx.
    m_loadUserGdbInitCheck = new QCheckBox(tr("Load user .gdbinit / Python pretty-printers"), this);
    m_loadUserGdbInitCheck->setObjectName(QStringLiteral("loadUserGdbInitCheck"));
    m_loadUserGdbInitCheck->setToolTip(
        tr("When unchecked (default), GridLock passes --nx to GDB so untrusted or incompatible "
           "~/.gdbinit scripts and Python pretty-printers cannot alter MI output or run code on launch. "
           "Enable to load your ~/.gdbinit and custom Python pretty-printers."));
    form->addRow(QString(), m_loadUserGdbInitCheck);

    // Toggle for theme-aware GDB console ANSI and semantic output colorization.
    m_colorizeGdbOutputCheck = new QCheckBox(tr("Colorize GDB Console Output (ANSI and semantic highlights)"), this);
    m_colorizeGdbOutputCheck->setObjectName(QStringLiteral("prefsColorizeGdbOutputCheck"));
    m_colorizeGdbOutputCheck->setAccessibleName(tr("Colorize GDB Console Output"));
    m_colorizeGdbOutputCheck->setToolTip(
        tr("Colorize GDB console prompts, hex addresses, frame headers, breakpoints, errors, and ANSI styling "
           "using contrast-safe active theme colors. When unchecked, ANSI escapes are stripped cleanly."));
    form->addRow(QString(), m_colorizeGdbOutputCheck);

    // Toggle for displaying the Pseudo-C (Heuristic) pane when the C++ Source Editor is also open.
    auto* showDecompCheck = new QCheckBox(tr("Show Pseudo-C (Heuristic) pane when Source Editor is visible"), this);
    showDecompCheck->setObjectName(QStringLiteral("showDecompilerWithSourceCheck"));
    showDecompCheck->setToolTip(
        tr("When unchecked, Disassembly displays pure assembly in CODE and MPI perspectives."));
    form->addRow(QString(), showDecompCheck);

    // Localhost-only (127.0.0.1) opt-in Model Context Protocol (MCP) SSE server settings.
    m_mcpSseEnabledCheck = new QCheckBox(tr("Enable Localhost MCP Server (127.0.0.1 SSE)"), this);
    m_mcpSseEnabledCheck->setObjectName(QStringLiteral("mcpSseEnabledCheck"));
    m_mcpSseEnabledCheck->setToolTip(
        tr("Opt-in JSON-RPC 2.0 Model Context Protocol SSE server bound strictly to 127.0.0.1. "
           "Defaults to read-only inspection mode."));
    form->addRow(tr("MCP Server:"), m_mcpSseEnabledCheck);

    m_mcpSsePortSpin = new QSpinBox(this);
    m_mcpSsePortSpin->setObjectName(QStringLiteral("mcpSsePortSpin"));
    m_mcpSsePortSpin->setRange(1024, 65535);
    m_mcpSsePortSpin->setValue(7331);
    m_mcpSsePortSpin->setToolTip(
        tr("Localhost TCP port (127.0.0.1) for the MCP SSE endpoint (/sse, /message, /discover)."));
    form->addRow(tr("MCP Localhost Port:"), m_mcpSsePortSpin);

    m_mcpAllowWriteCheck = new QCheckBox(tr("Allow Mutating MCP Tools (Read-Write Mode)"), this);
    m_mcpAllowWriteCheck->setObjectName(QStringLiteral("mcpAllowWriteCheck"));
    m_mcpAllowWriteCheck->setToolTip(
        tr("Explicit opt-in allowing MCP clients to install/remove breakpoints, step/pause execution, "
           "and evaluate side-effecting expressions. Leave unchecked for safe read-only diagnostics."));
    form->addRow(QString(), m_mcpAllowWriteCheck);

    // DWARF source-path remapping table (From Prefix -> Local Directory).
    auto* mapContainer = new QWidget(this);
    auto* mapLayout = new QVBoxLayout(mapContainer);
    mapLayout->setContentsMargins(0, 0, 0, 0);
    mapLayout->setSpacing(6);

    m_sourceMapTable = new QTableWidget(0, 2, mapContainer);
    m_sourceMapTable->setObjectName(QStringLiteral("sourcePathMapTable"));
    m_sourceMapTable->setHorizontalHeaderLabels({tr("From Prefix (DWARF)"), tr("Local Directory")});
    m_sourceMapTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_sourceMapTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_sourceMapTable->verticalHeader()->setVisible(false);
    m_sourceMapTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_sourceMapTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_sourceMapTable->setMinimumHeight(110);
    m_sourceMapTable->setMaximumHeight(160);
    m_sourceMapTable->setToolTip(
        tr("Translate build-time DWARF paths (e.g. /tmp/spack-stage/mfem-4.9) to local source trees.\n"
           "Applied in the editor and synced to all MPI ranks via GDB set substitute-path."));
    mapLayout->addWidget(m_sourceMapTable);

    auto* mapBtnRow = new QHBoxLayout();
    mapBtnRow->setContentsMargins(0, 0, 0, 0);
    mapBtnRow->setSpacing(6);
    auto* addBtn = new QPushButton(tr("Add"), mapContainer);
    addBtn->setObjectName(QStringLiteral("addSourceMapBtn"));
    auto* removeBtn = new QPushButton(tr("Remove"), mapContainer);
    removeBtn->setObjectName(QStringLiteral("removeSourceMapBtn"));
    auto* browseBtn = new QPushButton(tr("Browse..."), mapContainer);
    browseBtn->setObjectName(QStringLiteral("browseSourceMapBtn"));
    mapBtnRow->addWidget(addBtn);
    mapBtnRow->addWidget(removeBtn);
    mapBtnRow->addWidget(browseBtn);
    mapBtnRow->addStretch();
    mapLayout->addLayout(mapBtnRow);
    form->addRow(tr("Source Path Mappings:"), mapContainer);

    connect(addBtn, &QPushButton::clicked, this, [this]() {
        const int row = m_sourceMapTable->rowCount();
        m_sourceMapTable->insertRow(row);
        m_sourceMapTable->setItem(row, 0, new QTableWidgetItem());
        m_sourceMapTable->setItem(row, 1, new QTableWidgetItem());
        m_sourceMapTable->setCurrentCell(row, 0);
        m_sourceMapTable->editItem(m_sourceMapTable->item(row, 0));
    });
    connect(removeBtn, &QPushButton::clicked, this, [this]() {
        const int row = m_sourceMapTable->currentRow();
        if (row >= 0) m_sourceMapTable->removeRow(row);
    });
    connect(browseBtn, &QPushButton::clicked, this, [this]() {
        int row = m_sourceMapTable->currentRow();
        if (row < 0) {
            row = m_sourceMapTable->rowCount();
            m_sourceMapTable->insertRow(row);
            m_sourceMapTable->setItem(row, 0, new QTableWidgetItem());
            m_sourceMapTable->setItem(row, 1, new QTableWidgetItem());
        }
        const QString initial = m_sourceMapTable->item(row, 1) ? m_sourceMapTable->item(row, 1)->text().trimmed() : QString();
        const QString dir = QFileDialog::getExistingDirectory(this, tr("Select Local Source Directory"), initial);
        if (!dir.isEmpty()) {
            if (!m_sourceMapTable->item(row, 1)) m_sourceMapTable->setItem(row, 1, new QTableWidgetItem());
            m_sourceMapTable->item(row, 1)->setText(dir);
        }
    });

    addFormNote(this, form,
                tr("GDB must support the MI2 protocol "
                   "(<code>--interpreter=mi2</code>).<br>Changes take effect on "
                   "the next debug session launch."));

    loadFromSettings();
}

QString DebuggerSettingsPage::clangdPath() const { return m_clangdPathEdit->text(); }
QString DebuggerSettingsPage::dapAdapterPath() const { return m_dapAdapterEdit->text(); }
QString DebuggerSettingsPage::gdbPath() const { return m_gdbPathEdit->text(); }
QString DebuggerSettingsPage::mpiExecutable() const { return m_mpiExecEdit->text(); }
QString DebuggerSettingsPage::mpiLauncherFamily() const {
    return m_mpiLauncherFamilyCombo ? m_mpiLauncherFamilyCombo->currentData().toString() : QStringLiteral("auto");
}
QString DebuggerSettingsPage::mpiArgs() const { return m_mpiArgsEdit->text(); }
int DebuggerSettingsPage::defaultRanks() const { return m_rankBox->value(); }
bool DebuggerSettingsPage::trapFpe() const { return m_trapFpeCheck->isChecked(); }
bool DebuggerSettingsPage::loadUserGdbInit() const { return m_loadUserGdbInitCheck && m_loadUserGdbInitCheck->isChecked(); }
bool DebuggerSettingsPage::colorizeGdbOutput() const {
    return m_colorizeGdbOutputCheck ? m_colorizeGdbOutputCheck->isChecked() : true;
}
bool DebuggerSettingsPage::mcpSseEnabled() const { return m_mcpSseEnabledCheck && m_mcpSseEnabledCheck->isChecked(); }
int DebuggerSettingsPage::mcpSsePort() const { return m_mcpSsePortSpin ? m_mcpSsePortSpin->value() : 7331; }
bool DebuggerSettingsPage::mcpAllowWriteTools() const { return m_mcpAllowWriteCheck && m_mcpAllowWriteCheck->isChecked(); }

std::vector<std::pair<QString, QString>> DebuggerSettingsPage::sourceSubstitutions() const {
    std::vector<std::pair<QString, QString>> rules;
    if (!m_sourceMapTable) return rules;
    for (int row = 0; row < m_sourceMapTable->rowCount(); ++row) {
        const QString from = m_sourceMapTable->item(row, 0) ? m_sourceMapTable->item(row, 0)->text().trimmed() : QString();
        const QString to = m_sourceMapTable->item(row, 1) ? m_sourceMapTable->item(row, 1)->text().trimmed() : QString();
        if (!from.isEmpty() && !to.isEmpty()) {
            rules.emplace_back(from, to);
        }
    }
    return rules;
}

/**
 * @brief Restores debugger settings from global ConfigManager singleton.
 */
void DebuggerSettingsPage::loadFromSettings() {
    auto& cfg = gridlock::core::ConfigManager::instance();
    const auto ds = cfg.debuggerSettings();
    (void)cfg.loadProjectSettings();
    if (auto* engineCombo = findChild<QComboBox*>(QStringLiteral("debuggerEngineCombo"))) {
        const int idx = engineCombo->findData(cfg.debuggerEngine());
        if (idx >= 0) engineCombo->setCurrentIndex(idx);
    }
    if (auto* defModeCombo = findChild<QComboBox*>(QStringLiteral("defaultDisassemblyModeCombo"))) {
        const int idx = defModeCombo->findData(cfg.defaultDisassemblyMode());
        if (idx >= 0) defModeCombo->setCurrentIndex(idx);
    }
    if (auto* showDecompCheck = findChild<QCheckBox*>(QStringLiteral("showDecompilerWithSourceCheck"))) {
        showDecompCheck->setChecked(cfg.showDecompilerWithSource());
    }
    m_clangdPathEdit->setText(cfg.globalClangdPath());
    m_dapAdapterEdit->setText(cfg.globalDapAdapterPath());
    const QString eng = cfg.debuggerEngine().trimmed().toLower();
    QString effectiveGdb = ds.gdbPath.trimmed();
    if ((eng == QStringLiteral("rocgdb") || eng == QStringLiteral("cuda-gdb")) &&
        (effectiveGdb.isEmpty() || effectiveGdb == QStringLiteral("gdb"))) {
        effectiveGdb = eng;
    }
    m_gdbPathEdit->setText(effectiveGdb.isEmpty() ? ds.gdbPath : effectiveGdb);
    m_mpiExecEdit->setText(ds.mpiExecutable);
    if (m_mpiLauncherFamilyCombo) {
        const int idx = m_mpiLauncherFamilyCombo->findData(ds.mpiLauncherFamily);
        m_mpiLauncherFamilyCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    m_mpiArgsEdit->setText(ds.mpiArgs);
    m_rankBox->setValue(ds.defaultRanks);
    m_trapFpeCheck->setChecked(ds.trapFpe);
    if (m_loadUserGdbInitCheck) m_loadUserGdbInitCheck->setChecked(ds.loadUserGdbInit);
    if (m_colorizeGdbOutputCheck) m_colorizeGdbOutputCheck->setChecked(cfg.colorizeGdbOutput());
    if (m_mcpSseEnabledCheck) m_mcpSseEnabledCheck->setChecked(ds.mcpSseEnabled);
    if (m_mcpSsePortSpin) m_mcpSsePortSpin->setValue(ds.mcpSsePort);
    if (m_mcpAllowWriteCheck) m_mcpAllowWriteCheck->setChecked(ds.mcpAllowWriteTools);
    if (m_sourceMapTable) {
        m_sourceMapTable->setRowCount(0);
        for (const auto& [from, to] : ds.sourceSubstitutions) {
            const int row = m_sourceMapTable->rowCount();
            m_sourceMapTable->insertRow(row);
            m_sourceMapTable->setItem(row, 0, new QTableWidgetItem(from));
            m_sourceMapTable->setItem(row, 1, new QTableWidgetItem(to));
        }
    }
}

}  // namespace gridlock::ui
