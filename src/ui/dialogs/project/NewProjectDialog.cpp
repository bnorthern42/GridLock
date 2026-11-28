/**
 * @file NewProjectDialog.cpp
 * @brief Implementation of the streamlined single-card MPI project creation dialog.
 */

#include "NewProjectDialog.hpp"
#include "ProjectDialogStyle.hpp"

#include <QAbstractButton>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QPushButton>
#include <QVBoxLayout>

namespace gridlock::ui {

NewProjectDialog::NewProjectDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("New MPI Project"));
    setMinimumSize(460, 260);
    resize(500, 280);
    setStyleSheet(workstationDialogStyleSheet());

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(10, 10, 10, 10);
    rootLayout->setSpacing(8);

    auto* card = new QGroupBox(QStringLiteral("Workspace & MPI Target Configuration"), this);
    auto* form = new QFormLayout(card);
    form->setContentsMargins(10, 12, 10, 10);
    form->setSpacing(8);

    m_projectNameEdit = new QLineEdit(QStringLiteral("mpi_cluster_target"), card);
    m_projectNameEdit->setFixedHeight(24);
    m_workspaceDirEdit = new QLineEdit(QStringLiteral("/tmp/gridlock_workspace"), card);
    m_workspaceDirEdit->setFixedHeight(24);
    m_targetBinaryEdit = new QLineEdit(QStringLiteral("./build/mpi_target"), card);
    m_targetBinaryEdit->setFixedHeight(24);

    m_launcherCombo = new QComboBox(card);
    m_launcherCombo->addItems({QStringLiteral("mpirun"), QStringLiteral("mpiexec"), QStringLiteral("srun")});
    m_launcherCombo->setFixedHeight(24);

    form->addRow(QStringLiteral("Project Name:"), m_projectNameEdit);
    form->addRow(QStringLiteral("Workspace Path:"), m_workspaceDirEdit);
    form->addRow(QStringLiteral("Target Binary:"), m_targetBinaryEdit);
    form->addRow(QStringLiteral("MPI Launcher:"), m_launcherCombo);
    rootLayout->addWidget(card, 1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    if (QPushButton* okBtn = buttons->button(QDialogButtonBox::Ok)) {
        okBtn->setText(QStringLiteral("Create Project"));
    }
    for (QAbstractButton* btn : buttons->buttons()) {
        btn->setFixedHeight(24);
    }
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    rootLayout->addWidget(buttons);
}

QString NewProjectDialog::projectName() const {
    return m_projectNameEdit ? m_projectNameEdit->text().trimmed() : QString();
}

QString NewProjectDialog::workspaceDirectory() const {
    return m_workspaceDirEdit ? m_workspaceDirEdit->text().trimmed() : QString();
}

QString NewProjectDialog::targetExecutable() const {
    return m_targetBinaryEdit ? m_targetBinaryEdit->text().trimmed() : QString();
}

}  // namespace gridlock::ui
