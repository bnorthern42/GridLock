/**
 * @file LaunchConfigDialog.hpp
 * @brief Split-pane modal dialog for creating, editing, and selecting named Run/Debug launch configurations.
 */

#pragma once

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QLineEdit>
#include <QList>
#include <QListWidget>
#include <QPushButton>
#include <QSpinBox>
#include <QString>

#include "../../../core/managers/LaunchConfigManager.hpp"

namespace gridlock::ui {

class EnvVarsEditorWidget;

/**
 * @class LaunchConfigDialog
 * @brief Split-pane Run/Debug configuration editor persisted via LaunchConfigManager.
 */
class LaunchConfigDialog : public QDialog {
  Q_OBJECT

 public:
  /// @brief Constructs the launch configuration dialog for `workspacePath`.
  explicit LaunchConfigDialog(const QString& workspacePath, QWidget* parent = nullptr);
  /// @brief Default virtual destructor.
  ~LaunchConfigDialog() override = default;

  /// @brief Persists edited configurations via `LaunchConfigManager` and accepts the dialog.
  void accept() override;

  /// @brief Returns the active launch configuration ID selected on accept.
  QString activeConfigId() const;

 private:
  void loadCurrentSelectionToForm();
  void commitFormToSelected();
  void addNewConfiguration();
  void duplicateSelectedConfiguration();
  void removeSelectedConfiguration();
  void refreshListLabels();

  QString m_workspacePath;
  QList<gridlock::core::LaunchConfiguration> m_configs;
  int m_selectedIndex = -1;
  bool m_loadingForm = false;

  QListWidget* m_configList = nullptr;
  QPushButton* m_addBtn = nullptr;
  QPushButton* m_dupBtn = nullptr;
  QPushButton* m_removeBtn = nullptr;

  QLineEdit* m_nameEdit = nullptr;
  QComboBox* m_targetCombo = nullptr;
  QPushButton* m_targetBrowseBtn = nullptr;
  QLineEdit* m_argsEdit = nullptr;
  QLineEdit* m_workDirEdit = nullptr;
  QPushButton* m_workDirBrowseBtn = nullptr;
  QSpinBox* m_ranksSpin = nullptr;
  QLineEdit* m_mpiArgsEdit = nullptr;
  QCheckBox* m_pmpiSidecarCheck = nullptr;
  QCheckBox* m_pthreadTraceCheck = nullptr;
  QComboBox* m_replayModeCombo = nullptr;
  QComboBox* m_buildProfileCombo = nullptr;
  EnvVarsEditorWidget* m_envEditor = nullptr;
};

}  // namespace gridlock::ui
