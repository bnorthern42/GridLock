/**
 * @file DebuggerSettingsPage.hpp
 * @brief Declaration of the Debugger settings page widget.
 */

#pragma once

#include <QCheckBox>
#include <QComboBox>
#include <QLineEdit>
#include <QSpinBox>
#include <QString>
#include <QTableWidget>
#include <QWidget>
#include <utility>
#include <vector>

namespace gridlock::ui {

/**
 * @class DebuggerSettingsPage
 * @brief Configuration panel for GDB, DAP adapter, Clangd LSP, and MPI launcher flags.
 */
class DebuggerSettingsPage : public QWidget {
    Q_OBJECT

public:
    /// @brief Constructs the Debugger preferences page.
    explicit DebuggerSettingsPage(QWidget* parent = nullptr);

    /// @brief Returns the configured `clangd` executable path.
    QString clangdPath() const;
    /// @brief Returns the configured DAP adapter executable path.
    QString dapAdapterPath() const;
    /// @brief Returns the configured `gdb` executable path.
    QString gdbPath() const;
    /// @brief Returns the configured MPI launcher executable.
    QString mpiExecutable() const;
    /// @brief Returns the selected MPI launcher family (`OpenMPI`/`MPICH`/`Slurm`).
    QString mpiLauncherFamily() const;
    /// @brief Returns extra MPI launcher CLI arguments.
    QString mpiArgs() const;
    /// @brief Returns the default MPI rank count.
    int defaultRanks() const;
    /// @brief Returns true if floating-point exception trapping is enabled.
    bool trapFpe() const;
    /// @brief Returns true if GDB should load `~/.gdbinit`.
    bool loadUserGdbInit() const;
    /// @brief Returns true if GDB console ANSI and semantic output colorization is enabled.
    bool colorizeGdbOutput() const;
    /// @brief Returns true if the localhost (127.0.0.1) MCP SSE server is opted in.
    bool mcpSseEnabled() const;
    /// @brief Returns the localhost TCP port for the MCP SSE server (`1024..65535`).
    int mcpSsePort() const;
    /// @brief Returns true if execution-mutating MCP tools are explicitly opted in.
    bool mcpAllowWriteTools() const;
    /// @brief Returns `(fromPrefix, toPrefix)` DWARF source path substitution rules.
    std::vector<std::pair<QString, QString>> sourceSubstitutions() const;

    /// @brief Populates controls from `ConfigManager`.
    void loadFromSettings();

private:
    QLineEdit* m_clangdPathEdit = nullptr;
    QLineEdit* m_dapAdapterEdit = nullptr;
    QLineEdit* m_gdbPathEdit = nullptr;
    QLineEdit* m_mpiExecEdit = nullptr;
    QComboBox* m_mpiLauncherFamilyCombo = nullptr;
    QLineEdit* m_mpiArgsEdit = nullptr;
    QSpinBox* m_rankBox = nullptr;
    QCheckBox* m_trapFpeCheck = nullptr;
    QCheckBox* m_loadUserGdbInitCheck = nullptr;
    QCheckBox* m_colorizeGdbOutputCheck = nullptr;
    QCheckBox* m_mcpSseEnabledCheck = nullptr;
    QSpinBox* m_mcpSsePortSpin = nullptr;
    QCheckBox* m_mcpAllowWriteCheck = nullptr;
    QTableWidget* m_sourceMapTable = nullptr;
};

}  // namespace gridlock::ui
