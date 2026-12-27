#pragma once

/**
 * @file NativeProviderSettingsWidget.hpp
 * @brief Embeddable build settings widget for CMake, Meson, Ninja, Bazel, Xmake, Spack,
 *        Fortran (FPM), Single-File MPI, Custom Build Script, plugin providers, and Attach/Remote.
 */

#include "../../../core/managers/LaunchConfigManager.hpp"

#include <QString>
#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;

namespace gridlock::ui {

/// @brief Provider settings panel embedded in `LaunchConfigDialog` for non-Make/non-Cargo/Odin/Zig configs.
class NativeProviderSettingsWidget : public QWidget {
  Q_OBJECT

 public:
  explicit NativeProviderSettingsWidget(QWidget* parent = nullptr);

  /// @brief Populates controls from @p cfg and adapts visible fields for `cfg.providerId`.
  void loadFromConfig(const core::LaunchConfiguration& cfg);

  /// @brief Writes current control values back into @p cfg.
  void applyToConfig(core::LaunchConfiguration& cfg) const;

  /// @brief Updates trust-sensitive notices (e.g., for custom build scripts).
  void setWorkspaceTrusted(bool trusted);

  /// @brief Returns the build profile combo (`#launchConfigBuildProfileCombo`).
  [[nodiscard]] QComboBox* buildProfileCombo() const noexcept { return m_buildProfileCombo; }

 private:
  void updateFieldVisibility();
  void updateProviderInfoLabel();

  QString m_providerId = QStringLiteral("native");
  bool m_workspaceTrusted = false;

  QLabel* m_providerInfoLabel = nullptr;
  QLabel* m_subtypeLabel = nullptr;
  QComboBox* m_subtypeCombo = nullptr;
  QLabel* m_profileLabel = nullptr;
  QComboBox* m_buildProfileCombo = nullptr;
  QLabel* m_targetLabel = nullptr;
  QLineEdit* m_buildTargetEdit = nullptr;
  QLabel* m_extraArgsLabel = nullptr;
  QLineEdit* m_extraArgsEdit = nullptr;
  QLabel* m_scriptCmdLabel = nullptr;
  QLineEdit* m_scriptCmdEdit = nullptr;
  QLabel* m_remoteEndpointLabel = nullptr;
  QLineEdit* m_remoteEndpointEdit = nullptr;
  QLabel* m_attachPidLabel = nullptr;
  QLineEdit* m_attachPidEdit = nullptr;
};

}  // namespace gridlock::ui
