#pragma once

/**
 * @file ContainerTargetSettingsWidget.hpp
 * @brief Embeddable Docker / Podman container execution target settings form.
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
class QTableWidget;
class QWidget;

namespace gridlock::ui {

/// @brief Contextual settings widget for Docker / Podman execution targets.
class ContainerTargetSettingsWidget final : public ExecutionTargetSettingsWidget {
  Q_OBJECT

 public:
  explicit ContainerTargetSettingsWidget(QWidget* parent = nullptr);
  ~ContainerTargetSettingsWidget() override;

  void setWorkspaceTrusted(bool trusted) override;
  void loadFromConfig(const core::LaunchConfiguration& cfg) override;
  void applyToConfig(core::LaunchConfiguration& cfg) const override;

 private:
  void updateSourceModeVisibility();
  void updateValidationHints();
  void addMountRow(const QString& hostPath, const QString& containerPath, bool readOnly);
  void onProbeRuntime();
  void probeNextCandidate(const QStringList& candidates, int index, uint64_t gen);
  void cancelActiveProbe(bool reportCanceled);

  QComboBox* m_runtimeCombo = nullptr;
  QLabel* m_availBadge = nullptr;
  QPushButton* m_probeBtn = nullptr;
  QPushButton* m_cancelProbeBtn = nullptr;
  QComboBox* m_sourceModeCombo = nullptr;
  QLineEdit* m_imageEdit = nullptr;
  QLabel* m_imageHintLabel = nullptr;
  QWidget* m_dockerfileRowWidget = nullptr;
  QLineEdit* m_dockerfileEdit = nullptr;
  QLineEdit* m_buildContextEdit = nullptr;
  QLineEdit* m_buildTargetEdit = nullptr;
  QTableWidget* m_mountsTable = nullptr;
  QPushButton* m_addMountBtn = nullptr;
  QPushButton* m_mountWsBtn = nullptr;
  QPushButton* m_removeMountBtn = nullptr;
  QLineEdit* m_portsEdit = nullptr;
  QLabel* m_portsHintLabel = nullptr;
  QLineEdit* m_workDirEdit = nullptr;
  QLineEdit* m_userEdit = nullptr;
  QLineEdit* m_extraFlagsEdit = nullptr;
  QCheckBox* m_runBuildInsideCheck = nullptr;
  QComboBox* m_debugServerCombo = nullptr;
  QSpinBox* m_debugPortSpin = nullptr;
  std::shared_ptr<core::process::ProcessHandle> m_activeProbeHandle;
  uint64_t m_probeGeneration = 0;
  bool m_loading = false;
};

}  // namespace gridlock::ui
