/**
 * @file ProjectWizard.hpp
 * @brief Multi-step wizard dialog for creating and initializing new MPI projects.
 *
 * Guides users through project workspace folder selection, binary executable paths,
 * runtime arguments, MPI rank counts, CPU core binding rules, and OpenMPI flags.
 */

#pragma once

#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QSpinBox>
#include <QString>
#include <QWizard>
#include <QWizardPage>

namespace gridlock::ui::dialogs {

/**
 * @class ProjectWizard
 * @brief Multi-page wizard dialog configuring MPI project creation.
 */
class ProjectWizard : public QWizard {
  Q_OBJECT

public:
  /**
   * @brief Constructs wizard pages and initializes default MPI launcher settings.
   * @param parent Optional parent widget.
   */
  explicit ProjectWizard(QWidget *parent = nullptr);

  /**
   * @brief Default virtual destructor.
   */
  ~ProjectWizard() override = default;

  /** @brief Validates that the Workspace Directory is non-empty before advancing or finishing. */
  bool validateCurrentPage() override;

  /** @brief Returns the configured Project Name label (trimmed). */
  QString getProjectName() const;

  /**
   * @brief Constructs the synthesized `mpirun` command string based on wizard selections.
   * @return Shell command line string.
   */
  QString getMpiLaunchCommand() const;

  /**
   * @brief Returns only the translated launcher flags (excluding executable, rank count, and binary).
   * @return Space-joined extra launcher flags suitable for `ProjectSettings::mpiArgs`.
   */
  QString getMpiExtraFlags() const;

  /**
   * @brief Returns the selected MPI launcher family key (`auto`, `openmpi`, `mpich`, or `custom`).
   */
  QString getMpiLauncherFamily() const;

  /**
   * @brief Retrieves the chosen project root workspace directory.
   * @return Filesystem directory path.
   */
  QString getProjectRoot() const;

  /**
   * @brief Retrieves the target executable binary path.
   * @return Absolute binary path.
   */
  QString getTargetBinary() const;

  /**
   * @brief Retrieves user-specified target command-line arguments.
   * @return Argument string.
   */
  QString getExecutableArguments() const;

  /**
   * @brief Retrieves the number of MPI ranks configured in the wizard.
   * @return Integer rank count.
   */
  int getRanks() const;

private:
  /**
   * @brief Constructs Page 1: Workspace root, project name, target executable, and args.
   * @return Configured wizard page instance.
   */
  QWizardPage *createWorkspacePage();

  /**
   * @brief Constructs Page 2: MPI ranks, launcher dialect, CPU binding, hostfile, and raw flags.
   * @return Configured wizard page instance.
   */
  QWizardPage *createMpiPage();

  /**
   * @brief Updates family-specific checkbox labels, enabled state, and live command preview text.
   */
  void updateMpiPreviewAndLabels();

  // Page 1 Controls: Workspace & Executable
  QLineEdit *m_projectNameEdit{nullptr};    ///< Name label for new project.
  QLineEdit *m_workspaceDirEdit{nullptr};   ///< Target root directory path.
  QLineEdit *m_targetExecEdit{nullptr};     ///< Target binary path.
  QLineEdit *m_execArgsEdit{nullptr};       ///< Program execution arguments.
  QLabel *m_workspaceValidationLabel{nullptr}; ///< Inline error label when workspace directory is empty.

  // Page 2 Controls: MPI Topology & Flags
  QComboBox *m_launcherFamilyCombo{nullptr};        ///< MPI launcher dialect preset (`auto`, `openmpi`, `mpich`, `custom`).
  QSpinBox *m_ranksBox{nullptr};                    ///< Number of MPI ranks (-np / -n).
  QLineEdit *m_hostfileEdit{nullptr};               ///< Optional MPI hostfile path (--hostfile / -f).
  QCheckBox *m_bindToCoreCheck{nullptr};            ///< Bind ranks to CPU cores.
  QCheckBox *m_mapByNodeCheck{nullptr};             ///< Map ranks by node (--map-by node / -ppn 1).
  QCheckBox *m_useHwThreadsCheck{nullptr};          ///< Treat hardware hyperthreads as independent CPUs (OpenMPI).
  QCheckBox *m_oversubscribeCheck{nullptr};         ///< Allow rank count to exceed physical slots (OpenMPI).
  QCheckBox *m_reportBindingsCheck{nullptr};        ///< Report rank-to-core CPU bindings (OpenMPI).
  QCheckBox *m_displayMapCheck{nullptr};            ///< Display process allocation map (OpenMPI).
  QCheckBox *m_tagOutputCheck{nullptr};             ///< Prefix stdout lines with rank IDs (--tag-output / -l).
  QCheckBox *m_timestampOutputCheck{nullptr};       ///< Prefix stdout lines with timestamps (OpenMPI).
  QLineEdit *m_customMpiArgsEdit{nullptr};          ///< Raw / extra MPI launcher arguments escape hatch.
  QLineEdit *m_commandPreviewEdit{nullptr};         ///< Read-only live synthesized launcher command preview.
};

}  // namespace gridlock::ui::dialogs
