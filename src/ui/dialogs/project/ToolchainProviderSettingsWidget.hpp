#pragma once

/**
 * @file ToolchainProviderSettingsWidget.hpp
 * @brief Embeddable Rust/Cargo, Odin, and Zig build settings panel for the unified
 *        `LaunchConfigDialog` hub: static manifest inspection, trust-gated tool probes,
 *        and per-configuration + workspace settings synchronization.
 */

#include "../../../core/managers/LaunchConfigManager.hpp"
#include "../../../core/project/ExternalToolchainTypes.hpp"

#include <QString>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;
class QTableWidget;

namespace gridlock::ui {

/// @brief Embeddable settings panel for Cargo (Rust), Odin, and Zig build providers.
class ToolchainProviderSettingsWidget : public QWidget {
  Q_OBJECT

 public:
  explicit ToolchainProviderSettingsWidget(const QString& workspaceRoot,
                                           const QString& targetPath = QString(),
                                           QWidget* parent = nullptr);

  /// @brief Switches the active subpage (`"cargo"`, `"odin"`, or `"zig"`) and refreshes detection.
  void setActiveProvider(const QString& providerId);

  /// @brief Loads per-configuration `providerOptions` overlaid on `[toolchain_build]` workspace settings.
  void loadFromConfig(const core::LaunchConfiguration& cfg);

  /// @brief Writes current UI settings back into `cfg.providerOptions`, `cfg.buildTarget`, and `cfg.extraBuildArgs`.
  void applyToConfig(core::LaunchConfiguration& cfg) const;

  /// @brief Persists the current UI values to `.gridlock/settings.toml` (`[toolchain_build]`).
  void saveWorkspaceSettings();

  /// @brief Refreshes static project detection, manifest summaries, trust UI state, and safe tool detection.
  void refreshProjectState();

  /// @brief Updates trust-gated button enabled states without re-reading disk when trust changes.
  void setWorkspaceTrusted(bool trusted);

  /// @brief Returns true when the current workspace is trusted for subprocess execution.
  [[nodiscard]] bool isWorkspaceTrusted() const;

  /// @brief Returns the active pure-filesystem detection snapshot.
  [[nodiscard]] const core::ToolchainProjectDetection& detection() const noexcept { return m_detection; }

 signals:
  /// @brief Requests running @p spec in Build Output (`BuildDiagnosticsDockWidget`).
  void runBuildCommandRequested(const gridlock::core::BuildCommandSpec& spec,
                                const QString& statusLabel,
                                const QString& expectedBinaryPath);

  /// @brief Emitted when a status or error message should be shown in the parent dialog footer.
  void statusMessageChanged(const QString& text, bool isError);

 private:
  void setupUi();
  QWidget* buildRustPage();
  QWidget* buildOdinPage();
  QWidget* buildZigPage();
  void applyWorkspaceSettingsToUi(const core::ToolchainWorkspaceSettings& s);
  [[nodiscard]] core::ToolchainWorkspaceSettings collectSettingsFromUi() const;
  void updateTrustUiState();
  void updatePageFromDetection();
  void populateStaticManifestViews();
  void updateOdinVersionBanner();
  void updateZigVersionBanner();
  void showStatusMessage(const QString& text, bool isError = false);

  void onSubprojectChanged(int idx);
  void onOverrideChanged(int idx);
  void onRefreshRustMetadata();
  void onRunCargoAction(core::ToolchainBuildAction action);
  void onBrowseOdinExecutable();
  void onRunOdinAction(core::ToolchainBuildAction action);
  void onBrowseZigExecutable();
  void onRefreshZigSteps();
  void onRunZigAction(core::ToolchainBuildAction action);

  QString m_workspaceRoot;
  QString m_targetPath;
  QString m_activeProviderId;
  bool m_trusted = false;
  core::ToolchainProjectDetection m_detection;
  core::ToolchainAvailability m_tools;
  core::ToolchainWorkspaceSettings m_loadedSettings;

  QLabel* m_modeBadge = nullptr;
  QLabel* m_rootLabel = nullptr;
  QComboBox* m_subprojectCombo = nullptr;
  QComboBox* m_overrideCombo = nullptr;
  QStackedWidget* m_pages = nullptr;

  // Rust page
  QComboBox* m_rustToolchainCombo = nullptr;
  QPushButton* m_rustRefreshBtn = nullptr;
  QLabel* m_rustShadowWarnLabel = nullptr;
  QComboBox* m_rustPackageCombo = nullptr;
  QComboBox* m_rustBinCombo = nullptr;
  QComboBox* m_rustProfileCombo = nullptr;
  QLineEdit* m_rustFeaturesEdit = nullptr;
  QCheckBox* m_rustNoDefaultFeatCheck = nullptr;
  QLineEdit* m_rustTargetEdit = nullptr;
  QLineEdit* m_rustExtraArgsEdit = nullptr;
  QLineEdit* m_rustDebuggerEdit = nullptr;
  QLabel* m_rustManifestSummary = nullptr;
  QPushButton* m_rustCheckBtn = nullptr;
  QPushButton* m_rustBuildBtn = nullptr;
  QPushButton* m_rustBuildTestsBtn = nullptr;
  QPushButton* m_rustCleanBtn = nullptr;

  // Odin page
  QLineEdit* m_odinExeEdit = nullptr;
  QPushButton* m_odinBrowseBtn = nullptr;
  QLabel* m_odinVersionBadge = nullptr;
  QComboBox* m_odinModeCombo = nullptr;
  QLineEdit* m_odinSingleFileEdit = nullptr;
  QCheckBox* m_odinDebugPresetCheck = nullptr;
  QComboBox* m_odinOptCombo = nullptr;
  QComboBox* m_odinBuildModeCombo = nullptr;
  QTableWidget* m_odinCollectionsTable = nullptr;
  QLineEdit* m_odinExtraCollectionsEdit = nullptr;
  QLineEdit* m_odinExtraArgsEdit = nullptr;
  QCheckBox* m_odinVetCheck = nullptr;
  QCheckBox* m_odinStrictStyleCheck = nullptr;
  QCheckBox* m_odinJsonErrorsCheck = nullptr;
  QCheckBox* m_odinKeepTestExeCheck = nullptr;
  QLineEdit* m_odinOutputEdit = nullptr;
  QPushButton* m_odinCheckBtn = nullptr;
  QPushButton* m_odinBuildBtn = nullptr;
  QPushButton* m_odinBuildTestsBtn = nullptr;
  QPushButton* m_odinCleanBtn = nullptr;

  // Zig page
  QLineEdit* m_zigExeEdit = nullptr;
  QPushButton* m_zigBrowseBtn = nullptr;
  QLabel* m_zigVersionBadge = nullptr;
  QComboBox* m_zigStepCombo = nullptr;
  QPushButton* m_zigRefreshStepsBtn = nullptr;
  QComboBox* m_zigOptimizeCombo = nullptr;
  QLineEdit* m_zigTargetEdit = nullptr;
  QLineEdit* m_zigExtraArgsEdit = nullptr;
  QLabel* m_zigZonSummaryLabel = nullptr;
  QPushButton* m_zigBuildBtn = nullptr;
  QPushButton* m_zigTestBtn = nullptr;
  QPushButton* m_zigCleanBtn = nullptr;
};

}  // namespace gridlock::ui
