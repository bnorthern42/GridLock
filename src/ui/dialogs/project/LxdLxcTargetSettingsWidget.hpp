#pragma once

/**
 * @file LxdLxcTargetSettingsWidget.hpp
 * @brief Embeddable LXD (`lxc exec`) and LXC (`lxc-attach`) execution target settings form.
 */

#include "ExecutionTargetSettingsWidget.hpp"
#include "../../../core/process/ProcessTypes.hpp"

#include <cstdint>
#include <memory>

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
  ~LxdLxcTargetSettingsWidget() override;

  void setWorkspaceTrusted(bool trusted) override;
  void loadFromConfig(const core::LaunchConfiguration& cfg) override;
  void applyToConfig(core::LaunchConfiguration& cfg) const override;

 private:
  void updateModeVisibility();
  void updateValidationHints();
  void onProbeLxdLxc();
  void probeNextCandidate(const QStringList& candidates, int index, uint64_t gen);
  void cancelActiveProbe(bool reportCanceled);

  QComboBox* m_modeCombo = nullptr;
  QLabel* m_availBadge = nullptr;
  QPushButton* m_probeBtn = nullptr;
  QPushButton* m_cancelProbeBtn = nullptr;
  QLineEdit* m_instanceEdit = nullptr;
  QLabel* m_instanceHintLabel = nullptr;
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
  std::shared_ptr<core::process::ProcessHandle> m_activeProbeHandle;
  uint64_t m_probeGeneration = 0;
  bool m_loading = false;
};

}  // namespace gridlock::ui
