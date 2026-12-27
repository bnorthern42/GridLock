#pragma once

/**
 * @file PolyglotBuildDialog.hpp
 * @brief Interactive Rust/Cargo, Odin, and Zig project build dialog: mode badge, trust banner,
 *        static manifest inspection (`Cargo.toml`, `ols.json`, `build.zig.zon`), trust-gated
 *        `rustup`/metadata/`zig build --list-steps` discovery, and `.gridlock/settings.toml`
 *        persistence.
 */

#include "../../../core/project/ExternalToolchainTypes.hpp"

#include <QDialog>
#include <QString>

class QCheckBox;
class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;
class QTableWidget;

namespace gridlock::ui {

class PolyglotBuildDialog : public QDialog {
  Q_OBJECT

 public:
  explicit PolyglotBuildDialog(const QString& workspaceRoot,
                               const QString& targetPath = QString(),
                               QWidget* parent = nullptr);

  /// @brief Refreshes static project detection, trust state, and tool version/shadow status.
  void refreshProjectState();

  /// @brief Returns the active pure-filesystem detection snapshot.
  [[nodiscard]] const core::ToolchainProjectDetection& detection() const noexcept { return m_detection; }

  /// @brief Returns true when the current workspace is trusted for subprocess execution.
  [[nodiscard]] bool isWorkspaceTrusted() const;

 signals:
  /// @brief Requests running `spec` in Build Output (`BuildDiagnosticsDockWidget`).
  ///        `expectedBinaryPath` may be populated for Odin / standalone builds; Cargo builds
  ///        extract `.executable` directly from `--message-format=json-render-diagnostics`.
  void runBuildCommandRequested(const gridlock::core::BuildCommandSpec& spec,
                                const QString& statusLabel,
                                const QString& expectedBinaryPath);

 private:
  void setupUi();
  QWidget* buildRustPage();
  QWidget* buildOdinPage();
  QWidget* buildZigPage();
  void loadWorkspaceSettingsToUi();
  [[nodiscard]] core::ToolchainWorkspaceSettings collectSettingsFromUi() const;
  void saveSettingsFromUi();
  void updateTrustUiState();
  void updatePageFromDetection();
  void populateStaticManifestViews();
  void updateOdinVersionBanner();
  void updateZigVersionBanner();
  void showStatusMessage(const QString& text, bool isError = false);

  void onTrustWorkspaceClicked();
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
  core::ToolchainProjectDetection m_detection;
  core::ToolchainAvailability m_tools;
  core::ToolchainWorkspaceSettings m_loadedSettings;

  QLabel* m_modeBadge = nullptr;
  QLabel* m_rootLabel = nullptr;
  QComboBox* m_subprojectCombo = nullptr;
  QComboBox* m_overrideCombo = nullptr;

  QFrame* m_trustBanner = nullptr;
  QLabel* m_trustLabel = nullptr;
  QPushButton* m_trustBtn = nullptr;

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

  QLabel* m_statusLabel = nullptr;
};

}  // namespace gridlock::ui
