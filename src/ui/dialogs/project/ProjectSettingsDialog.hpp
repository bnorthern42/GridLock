/**
 * @file ProjectSettingsDialog.hpp
 * @brief Modal configuration dialog for active project target binary, CLI arguments, and working directory.
 */

#pragma once

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>

namespace gridlock::ui {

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
    QComboBox* m_calcWidthCombo{nullptr};        ///< Default Programmer's Calculator word width selector (64/32/16/8-bit).
    QCheckBox* m_calcSignedCheck{nullptr};       ///< Default Programmer's Calculator signed decimal display toggle.
    QPushButton* m_openCalcBtn{nullptr};         ///< Inline launcher button opening the floating Programmer's Calculator.
};

}  // namespace gridlock::ui
