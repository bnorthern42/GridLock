#pragma once

/**
 * @file LxdLxcTargetSettingsWidget.hpp
 * @brief Embeddable LXD (`lxc exec`) and LXC (`lxc-attach`) execution target settings form.
 */

#include "ExecutionTargetSettingsWidget.hpp"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QWidget;

namespace gridlock::ui {

/// @brief Contextual settings widget for LXD / LXC container execution targets.
class LxdLxcTargetSettingsWidget final : public ExecutionTargetSettingsWidget {
  Q_OBJECT

 public:
  explicit LxdLxcTargetSettingsWidget(QWidget* parent = nullptr);

  void setWorkspaceTrusted(bool trusted) override;
  void loadFromConfig(const core::LaunchConfiguration& cfg) override;
  void applyToConfig(core::LaunchConfiguration& cfg) const override;

 private:
  void updateModeVisibility();
  void onProbeLxdLxc();

  QComboBox* m_modeCombo = nullptr;
  QLabel* m_availBadge = nullptr;
  QPushButton* m_probeBtn = nullptr;
  QLineEdit* m_instanceEdit = nullptr;
  QWidget* m_lxdScopeRowWidget = nullptr;
  QLineEdit* m_remoteEdit = nullptr;
  QLineEdit* m_projectEdit = nullptr;
  QLineEdit* m_workDirEdit = nullptr;
  QLineEdit* m_remoteBinaryEdit = nullptr;
  QCheckBox* m_pushBinaryCheck = nullptr;
  QLineEdit* m_userEdit = nullptr;
  QLineEdit* m_extraFlagsEdit = nullptr;
  QComboBox* m_debugModeCombo = nullptr;
  QSpinBox* m_debugPortSpin = nullptr;
  bool m_loading = false;
};

}  // namespace gridlock::ui
