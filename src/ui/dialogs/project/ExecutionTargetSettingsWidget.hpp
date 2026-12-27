#pragma once

/**
 * @file ExecutionTargetSettingsWidget.hpp
 * @brief Common QWidget base class for embeddable Run On execution target settings panels.
 */

#include "../../../core/managers/LaunchConfigManager.hpp"

#include <QString>
#include <QWidget>

namespace gridlock::core::process {
class IProcessRunner;
}

namespace gridlock::ui {

/// @brief Base widget for target-specific forms embedded in `LaunchConfigDialog`.
class ExecutionTargetSettingsWidget : public QWidget {
  Q_OBJECT

 public:
  explicit ExecutionTargetSettingsWidget(QWidget* parent = nullptr) : QWidget(parent) {}
  ~ExecutionTargetSettingsWidget() override = default;

  /// @brief Updates the active workspace root used for trust checks and path defaults.
  virtual void setWorkspaceRoot(const QString& workspaceRoot) { m_workspaceRoot = workspaceRoot.trimmed(); }

  /// @brief Updates trust-gated probe and remote test button states.
  virtual void setWorkspaceTrusted(bool trusted) { m_workspaceTrusted = trusted; }

  /// @brief Optional process runner override for async probes (defaults to `TrustedProcessRunner::sharedDefault()`).
  virtual void setProcessRunner(core::process::IProcessRunner* runner) { m_processRunner = runner; }

  /// @brief Populates controls from @p cfg.
  virtual void loadFromConfig(const core::LaunchConfiguration& cfg) = 0;

  /// @brief Writes current control values into @p cfg.
  virtual void applyToConfig(core::LaunchConfiguration& cfg) const = 0;

 signals:
  /// @brief Emitted whenever any target setting changes.
  void settingsChanged();

  /// @brief Emitted when a setting that influences automatic Before Launch steps changes.
  void beforeLaunchHintChanged();

  /// @brief Requests displaying a transient status message in the host dialog footer.
  void statusMessageChanged(const QString& message, bool isError);

 protected:
  QString m_workspaceRoot;
  bool m_workspaceTrusted = false;
  core::process::IProcessRunner* m_processRunner = nullptr;
};

}  // namespace gridlock::ui
