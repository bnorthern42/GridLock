/**
 * @file NewProjectDialog.hpp
 * @brief Streamlined single-card MPI project creation modal dialog.
 */

#pragma once

#include <QComboBox>
#include <QDialog>
#include <QLineEdit>
#include <QString>

namespace gridlock::ui {

/**
 * @class NewProjectDialog
 * @brief Streamlined dark-slate modal dialog for creating a new MPI debugging project.
 */
class NewProjectDialog : public QDialog {
    Q_OBJECT
public:
    /**
     * @brief Constructs the new project configuration dialog.
     * @param parent Optional parent widget.
     */
    explicit NewProjectDialog(QWidget* parent = nullptr);

    /** @brief Returns the configured project name. */
    QString projectName() const;

    /** @brief Returns the configured workspace directory path. */
    QString workspaceDirectory() const;

    /** @brief Returns the configured target executable binary path. */
    QString targetExecutable() const;

private:
    QLineEdit* m_projectNameEdit{nullptr};   ///< Input field for project identifier.
    QLineEdit* m_workspaceDirEdit{nullptr};  ///< Input field for root workspace path.
    QLineEdit* m_targetBinaryEdit{nullptr};  ///< Input field for MPI target binary.
    QComboBox* m_launcherCombo{nullptr};     ///< Dropdown selector for MPI process launcher.
};

}  // namespace gridlock::ui
