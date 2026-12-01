/**
 * @file ProjectSettingsDialog.hpp
 * @brief Modal configuration dialog for active project target binary, CLI arguments, and working directory.
 */

#pragma once

#include <atomic>
#include <memory>

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QFutureWatcher>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QStringList>

namespace gridlock::ui {

class EnvVarsEditorWidget;

/**
 * @class ProjectSettingsDialog
 * @brief Form dialog for managing active project execution parameters and developer tool defaults.
 */
class ProjectSettingsDialog : public QDialog {
    Q_OBJECT

public:
    /**
     * @brief Constructs the project settings dialog and populates current values.
     * @param parent Optional parent widget.
     */
    explicit ProjectSettingsDialog(QWidget* parent = nullptr);
    ~ProjectSettingsDialog() override;

    /**
     * @brief Persists modified settings to ConfigManager and QSettings upon user confirmation and syncs toolbar state.
     */
    void accept() override;

private:
    QComboBox* m_targetBinaryCombo{nullptr};     ///< Editable combo pre-populated with discovered workspace ELFs.
    QPushButton* m_targetBrowseBtn{nullptr};     ///< Browse button opening workspace-aware executable picker.
    QLineEdit* m_binaryArguments{nullptr};       ///< Input field for program command-line arguments.
    QLineEdit* m_workingDirectory{nullptr};      ///< Input field for process working directory path.
    QPushButton* m_workingDirBrowseBtn{nullptr}; ///< Browse button opening workspace-aware directory picker.
    QSpinBox* m_mpiRanksSpin{nullptr};           ///< Spinbox for workspace MPI rank count (-np).
    QLineEdit* m_mpiArgsEdit{nullptr};           ///< Input field for extra mpirun / mpiexec flags.
    QComboBox* m_buildProfileCombo{nullptr};     ///< Build profile selector (Debug/Release/RelWithDebInfo/Sanitizers).
    QLineEdit* m_buildDirectoryEdit{nullptr};    ///< Optional custom build directory override.
    QPushButton* m_buildDirBrowseBtn{nullptr};   ///< Browse button for custom build directory.
    EnvVarsEditorWidget* m_envEditor{nullptr};   ///< Reusable KEY=VALUE environment variables editor.
    QComboBox* m_calcWidthCombo{nullptr};        ///< Default Programmer's Calculator word width selector (64/32/16/8-bit).
    QCheckBox* m_calcSignedCheck{nullptr};       ///< Default Programmer's Calculator signed decimal display toggle.
    QPushButton* m_openCalcBtn{nullptr};         ///< Inline launcher button opening the floating Programmer's Calculator.
    QFutureWatcher<QStringList>* m_binaryScanWatcher{nullptr}; ///< Async background workspace ELF discovery watcher.
    std::shared_ptr<std::atomic<bool>> m_scanCancelled{std::make_shared<std::atomic<bool>>(false)}; ///< Cancellation token for background scan.
};

}  // namespace gridlock::ui
