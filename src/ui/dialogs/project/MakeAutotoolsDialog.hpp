#pragma once

/**
 * @file MakeAutotoolsDialog.hpp
 * @brief Interactive GNU Make & GNU Autotools project manager dialog: project classification,
 *        VPATH/in-tree build directory selection, static + trusted target/variable discovery,
 *        Autotools `autoreconf`/`./configure`/`config.status` lifecycle, and `bear`/`compiledb`
 *        compilation database generation.
 */

#include "../../../core/project/BuildProfileManager.hpp"
#include "../../../core/project/MakeAutotoolsTypes.hpp"

#include <QDialog>
#include <QString>

class QCheckBox;
class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QTabWidget;
class QTableWidget;

namespace gridlock::ui {

class MakeAutotoolsDialog : public QDialog {
  Q_OBJECT

 public:
  explicit MakeAutotoolsDialog(const QString& workspaceRoot,
                               const QString& targetPath = QString(),
                               QWidget* parent = nullptr);

  /// @brief Refreshes project detection, trust state, static targets, and tool status.
  void refreshProjectState();

  /// @brief Returns the active project detection snapshot.
  [[nodiscard]] const core::MakeAutotoolsDetection& detection() const noexcept { return m_detection; }

  /// @brief Returns true when the current workspace is trusted for subprocess execution.
  [[nodiscard]] bool isWorkspaceTrusted() const;

 signals:
  /// @brief Requests jumping to `filePath:line` in the editor.
  void jumpToFileLineRequested(const QString& filePath, int line);

  /// @brief Requests running `spec` via Build Output (`BuildDiagnosticsDockWidget`).
  ///        When `compileDbDirOnSuccess` is non-empty, triggers `clangd` reload on exit 0.
  void runBuildCommandRequested(const gridlock::core::BuildCommandSpec& spec,
                                const QString& statusLabel,
                                const QString& compileDbDirOnSuccess);

 private:
  void setupUi();
  void loadWorkspaceSettingsToUi();
  [[nodiscard]] core::MakeAutotoolsWorkspaceSettings collectSettingsFromUi() const;
  void saveSettingsFromUi();
  void updateTrustUiState();
  void populateTargetsTable(const core::MakeParseResult& parsed);
  void applyTargetFilter();
  void populateOptionsTable(const core::AutotoolsConfigureHelp& help);
  [[nodiscard]] QStringList collectSelectedOptionFlags() const;
  void showStatusMessage(const QString& text, bool isError = false);

  void onTrustWorkspaceClicked();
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
  core::MakeAutotoolsDetection m_detection;
  core::MakeAutotoolsToolAvailability m_tools;
  core::MakeParseResult m_lastParse;

  QLabel* m_modeBadge = nullptr;
  QLabel* m_rootLabel = nullptr;
  QFrame* m_trustBanner = nullptr;
  QLabel* m_trustLabel = nullptr;
  QPushButton* m_trustBtn = nullptr;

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
  QLabel* m_statusLabel = nullptr;
};

}  // namespace gridlock::ui
