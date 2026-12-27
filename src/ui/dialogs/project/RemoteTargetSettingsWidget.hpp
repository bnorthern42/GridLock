#pragma once

/**
 * @file RemoteTargetSettingsWidget.hpp
 * @brief Embeddable Remote SSH / gdbserver execution target settings form with trust-gated
 *        async connection testing via `IProcessRunner`.
 */

#include "ExecutionTargetSettingsWidget.hpp"
#include "../../../core/process/ProcessTypes.hpp"

#include <memory>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QWidget;

namespace gridlock::ui {

/// @brief Contextual settings widget for Remote SSH / gdbserver execution targets.
class RemoteTargetSettingsWidget final : public ExecutionTargetSettingsWidget {
  Q_OBJECT

 public:
  explicit RemoteTargetSettingsWidget(QWidget* parent = nullptr);
  ~RemoteTargetSettingsWidget() override;

  void setWorkspaceTrusted(bool trusted) override;
  void loadFromConfig(const core::LaunchConfiguration& cfg) override;
  void applyToConfig(core::LaunchConfiguration& cfg) const override;

 private:
  void updateAuthVisibility();
  void updateValidationHints();
  void onTestConnection();
  void cancelActiveTest();

  QLineEdit* m_hostEdit = nullptr;
  QLabel* m_hostHintLabel = nullptr;
  QSpinBox* m_sshPortSpin = nullptr;
  QLineEdit* m_userEdit = nullptr;
  QLineEdit* m_remoteWorkDirEdit = nullptr;
  QComboBox* m_authCombo = nullptr;
  QWidget* m_identityRowWidget = nullptr;
  QLineEdit* m_identityFileEdit = nullptr;
  QPushButton* m_identityBrowseBtn = nullptr;
  QLineEdit* m_remoteBinaryEdit = nullptr;
  QComboBox* m_deployCombo = nullptr;
  QComboBox* m_debugModeCombo = nullptr;
  QSpinBox* m_debugPortSpin = nullptr;
  QPushButton* m_testConnBtn = nullptr;
  QPushButton* m_cancelTestBtn = nullptr;
  QLabel* m_connStatusLabel = nullptr;
  std::shared_ptr<core::process::ProcessHandle> m_activeTestHandle;
  bool m_loading = false;
};

}  // namespace gridlock::ui
