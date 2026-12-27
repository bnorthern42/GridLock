#pragma once

/**
 * @file MakeAutotoolsProviderSettingsWidget.hpp
 * @brief Embeddable GNU Make & Autotools build settings panel for `LaunchConfigDialog`.
 */

#include "../../../core/managers/LaunchConfigManager.hpp"
#include "../../../core/project/BuildProfileManager.hpp"
#include "../../../core/project/MakeAutotoolsTypes.hpp"

#include <QString>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QTabWidget;
class QTableWidget;

namespace gridlock::ui {

/// @brief Embeddable GNU Make / Autotools settings widget embedded inside `LaunchConfigDialog`.
class MakeAutotoolsProviderSettingsWidget : public QWidget {
  Q_OBJECT

 public:
  explicit MakeAutotoolsProviderSettingsWidget(const QString& workspaceRoot,
                                               const QString& targetPath = QString(),
                                               QWidget* parent = nullptr);

  /// @brief Loads per-configuration overrides overlaid on `[make_autotools]` workspace settings.
  void loadFromConfig(const core::LaunchConfiguration& cfg);

  /// @brief Writes UI values back into `cfg.providerOptions` and `cfg.buildTarget`.
  void applyToConfig(core::LaunchConfiguration& cfg) const;

  /// @brief Persists UI settings to `.gridlock/settings.toml` (`[make_autotools]`).
  void saveWorkspaceSettings();

  /// @brief Refreshes static Makefile targets, project mode badge, and trust-gated controls.
  void refreshProjectState();

  /// @brief Updates trust-gated buttons after workspace trust changes.
  void setWorkspaceTrusted(bool trusted);

  /// @brief Returns true when the active workspace is trusted for subprocess execution.
  [[nodiscard]] bool isWorkspaceTrusted() const;

  /// @brief Returns the latest Make/Autotools detection snapshot.
  [[nodiscard]] const core::MakeAutotoolsDetection& detection() const noexcept { return m_detection; }

 signals:
  /// @brief Requests jumping to `filePath:line` in the editor when a Make target row is double-clicked.
  void jumpToFileLineRequested(const QString& filePath, int line);

  /// @brief Requests running @p spec via Build Output (`BuildDiagnosticsDockWidget`).
  void runBuildCommandRequested(const gridlock::core::BuildCommandSpec& spec,
                                const QString& statusLabel,
                                const QString& compileDbDirOnSuccess);

  /// @brief Emitted when a status or error message should be shown in the parent dialog footer.
  void statusMessageChanged(const QString& text, bool isError);

 private:
  void setupUi();
  void applyThemeStyle();
  void applyWorkspaceSettingsToUi(const core::MakeAutotoolsWorkspaceSettings& s);
  [[nodiscard]] core::MakeAutotoolsWorkspaceSettings collectSettingsFromUi() const;
  void updateTrustUiState();
  void populateTargetsTable(const core::MakeParseResult& parsed, const QString& preferredGoal);
  void applyTargetFilter();
  void populateOptionsTable(const core::AutotoolsConfigureHelp& help);
  [[nodiscard]] QStringList collectSelectedOptionFlags() const;
  void showStatusMessage(const QString& text, bool isError = false);

  void onBrowseBuildDir();
  void onBuildLayoutChanged(int idx);
  void onIntrospectTargets();
  void onProbeUpToDate();
  void onBuildSelectedTarget();
  void onRunAutoreconf();
  void onLoadConfigureHelp();
  void onShowConfigStatus();
  void onRunConfigStatusRecheck();
  void onRunConfigure();
  void onGenerateCompileDb();

  QString m_workspaceRoot;
  QString m_targetPath;
  QString m_preferredGoal;
  core::MakeAutotoolsDetection m_detection;
  core::MakeAutotoolsToolAvailability m_tools;
  core::MakeParseResult m_lastParse;

  QLabel* m_modeBadge = nullptr;
  QLabel* m_rootLabel = nullptr;

  QComboBox* m_buildLayoutCombo = nullptr;
  QLineEdit* m_buildDirEdit = nullptr;
  QPushButton* m_buildDirBrowseBtn = nullptr;
  QLineEdit* m_makefileEdit = nullptr;
  QSpinBox* m_jobsSpin = nullptr;
  QLineEdit* m_varsEdit = nullptr;
  QCheckBox* m_traceCheck = nullptr;
  QCheckBox* m_dryRunCheck = nullptr;

  QTabWidget* m_tabs = nullptr;
  QLineEdit* m_targetFilterEdit = nullptr;
  QTableWidget* m_targetsTable = nullptr;
  QPushButton* m_introspectBtn = nullptr;
  QPushButton* m_probeBtn = nullptr;
  QPushButton* m_buildBtn = nullptr;

  QPushButton* m_autoreconfBtn = nullptr;
  QCheckBox* m_forceCheck = nullptr;
  QCheckBox* m_symlinkCheck = nullptr;
  QPushButton* m_helpBtn = nullptr;
  QCheckBox* m_helpRecursiveCheck = nullptr;
  QTableWidget* m_optionsTable = nullptr;
  QLineEdit* m_configureArgsEdit = nullptr;
  QLineEdit* m_configureEnvEdit = nullptr;
  QPushButton* m_showConfigBtn = nullptr;
  QPushButton* m_recheckBtn = nullptr;
  QPushButton* m_configureBtn = nullptr;
  QPlainTextEdit* m_configStatusView = nullptr;

  QLabel* m_toolStatusLabel = nullptr;
  QComboBox* m_compileDbToolCombo = nullptr;
  QCheckBox* m_bearDryRunCheck = nullptr;
  QPushButton* m_compileDbBtn = nullptr;
};

}  // namespace gridlock::ui
