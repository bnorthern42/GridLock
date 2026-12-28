/**
 * @file BuildDiagnosticsDockWidget.hpp
 * @brief Interactive build output & compiler diagnostics dock widget with non-blocking QProcess runner.
 */

#pragma once

#include <QPointer>
#include <QProcess>
#include <QVector>
#include <QWidget>

#include "../../core/project/BuildProfileManager.hpp"
#include "../../core/text/AnsiColorParser.hpp"

class QProcessEnvironment;

class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QShowEvent;
class QSplitter;
class QTableWidget;

namespace gridlock::ui {

/**
 * @class BuildDiagnosticsDockWidget
 * @brief Runs Meson/CMake/Make/SingleFileMPI builds asynchronously and displays filterable diagnostics.
 */
class BuildDiagnosticsDockWidget : public QWidget {
  Q_OBJECT

 public:
  /// @brief Constructs the Build Diagnostics dock widget.
  explicit BuildDiagnosticsDockWidget(QWidget* parent = nullptr);
  /// @brief Terminates any active build subprocess and destroys the widget.
  ~BuildDiagnosticsDockWidget() override;

  /// @brief Returns true while a build or reconfigure subprocess is executing.
  bool isBuildRunning() const;
  /// @brief Returns the number of parsed error diagnostics.
  int errorCount() const { return m_errorCount; }
  /// @brief Returns the number of parsed warning diagnostics.
  int warningCount() const { return m_warningCount; }
  /// @brief Returns all parsed compiler diagnostics from the last build.
  QVector<core::CompilerDiagnostic> diagnostics() const;
  /// @brief Returns executable artifact paths captured from Cargo `--message-format=json*` output.
  QStringList lastBuiltExecutables() const { return m_parser.builtExecutables(); }
  /// @brief Injects plugin-supplied compiler diagnostics into the table.
  void setPluginDiagnostics(const QVector<core::CompilerDiagnostic>& diagnostics);
  /// @brief Returns the captured raw build stdout/stderr log.
  QString rawLogText() const;
  /// @brief Returns the raw log text edit widget.
  QPlainTextEdit* rawLogView() const { return m_rawLogView; }
  /// @brief Returns the diagnostics table widget.
  QTableWidget* diagnosticsTable() const { return m_table; }
  /// @brief Enables or disables live ANSI color rendering in the Build Raw Log pane.
  void setColorizeRawLog(bool enabled);
  /// @brief Returns true when Build Raw Log ANSI color rendering is enabled.
  bool isColorizeRawLogEnabled() const { return m_colorizeRawLog; }
  /// @brief Enables or disables semantic severity tinting in the Build Diagnostics table.
  void setColorizeDiagnosticsTable(bool enabled);
  /// @brief Returns true when Build Diagnostics table severity tinting is enabled.
  bool isColorizeDiagnosticsTableEnabled() const { return m_colorizeDiagnosticsTable; }
  /// @brief Synchronizes raw-log and diagnostics-table colorization flags from `ConfigManager` and refreshes live.
  void refreshColorizationSettings();
  /// @brief Feeds a build stdout/stderr chunk through the ANSI renderer and ANSI-stripped diagnostic parser.
  void feedBuildOutput(const QString& chunk) { handleProcessOutput(chunk); }
  /// @brief Injects safe, trust-gated color env vars/flags into build subprocesses (honoring `NO_COLOR`).
  static void applyBuildColorEnvironment(QProcessEnvironment& env,
                                         QStringList& args,
                                         const QString& program,
                                         bool colorizeEnabled,
                                         bool workspaceTrusted);
  /// @brief Returns the splitter separating the diagnostics table and raw log.
  QSplitter* contentSplitter() const { return m_contentSplitter; }
  /// @brief Returns true if the user has manually dragged the content splitter.
  bool isUserAdjustedSplitter() const { return m_userAdjustedSplitter; }

  /// @brief Returns the currently selected build profile name.
  QString selectedProfile() const;
  /// @brief Selects `profileName` in the build profile selector.
  void setSelectedProfile(const QString& profileName);

  /// @brief Updates the active workspace root and build directory paths.
  void setWorkspaceContext(const QString& workspaceRoot, const QString& configuredBuildDir = QString());
  /// @brief Returns the active workspace root path.
  QString workspaceRoot() const { return m_workspaceRoot; }
  /// @brief Returns the active build output directory path.
  QString configuredBuildDirectory() const { return m_configuredBuildDir; }

  /// @brief Runs build-system reconfiguration targeting `targetPath`.
  bool reconfigureProject(const QString& targetPath = QString());
  /// @brief Displays a synthetic status diagnostic row in the table.
  void showStatusDiagnostic(const QString& statusText,
                            const QString& detailMessage,
                            const QString& filePath = QString());
  /// @brief Launches `spec` asynchronously (expanding any `chainedSteps`) and streams compiler diagnostics.
  void startBuildCommand(const core::BuildCommandSpec& spec, const QString& statusLabel = QString());
  /// @brief Launches a sequence of build steps via direct argv (no `/bin/sh -c`), aborting on first failure or cancel.
  void startBuildQueue(const QVector<core::BuildCommandSpec>& steps, const QString& statusLabel = QString());
  /// @brief Appends fallback system/MPI directories after existing user `PATH` entries without shadowing user toolchains.
  [[nodiscard]] static QString buildSubprocessPath(const QString& currentPath);
  /// @brief Terminates the active build subprocess if running.
  void cancelBuild();
  /// @brief Clears parsed diagnostics and resets error/warning counters.
  void clearDiagnostics();
  /// @brief Re-applies active `ThemeManager` colors and severity highlights.
  Q_INVOKABLE void reloadStyle();

 signals:
  /// @brief Emitted when a build subprocess starts.
  void buildStarted(const QString& statusLabel);
  /// @brief Emitted when a build subprocess exits.
  void buildFinished(bool success, int exitCode, const gridlock::core::BuildCommandSpec& spec);
  /// @brief Emitted whenever the parsed diagnostics list updates.
  void diagnosticsUpdated(const QVector<gridlock::core::CompilerDiagnostic>& diagnostics);
  /// @brief Emitted when the user activates a diagnostic row to jump to source.
  void diagnosticActivated(const QString& filePath, int line, int column);
  /// @brief Emitted when the user picks a different build profile.
  void profileSelected(const QString& profileName);
  /// @brief Emitted when the Build toolbar button is clicked.
  void buildActionRequested();
  /// @brief Emitted when the Rebuild toolbar button is clicked.
  void rebuildActionRequested();
  /// @brief Emitted when the Reconfigure toolbar button is clicked.
  void reconfigureActionRequested();
  /// @brief Emitted when the Clean toolbar button is clicked.
  void cleanActionRequested();

 protected:
  void showEvent(QShowEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;

 private slots:
  void applyFilter();

 private:
  enum class SeverityFilter { All, ErrorsOnly, WarningsOnly };

  void setupUi();
  void applyDynamicSplitterProportions(bool force = false);
  void appendRawLogChunk(const QString& rawChunk, bool appendNewline = true);
  void rerenderRawLog();
  void handleProcessOutput(const QString& chunk);
  void startNextQueuedStep();
  void finishBuild(int exitCode, QProcess::ExitStatus exitStatus, bool failedToStart,
                   const QString& startErrorText = QString());
  void updateRunningUiState(bool running);
  void updateSummaryCounts();

  QComboBox* m_profileCombo = nullptr;
  QPushButton* m_buildBtn = nullptr;
  QPushButton* m_rebuildBtn = nullptr;
  QPushButton* m_reconfigureBtn = nullptr;
  QPushButton* m_cleanBtn = nullptr;
  QPushButton* m_cancelBtn = nullptr;

  QPushButton* m_errFilterBtn = nullptr;
  QPushButton* m_warnFilterBtn = nullptr;
  QPushButton* m_allFilterBtn = nullptr;
  QLineEdit* m_textFilterEdit = nullptr;
  QLabel* m_statusLabel = nullptr;

  QSplitter* m_contentSplitter = nullptr;
  QTableWidget* m_table = nullptr;
  QPushButton* m_rawLogToggleBtn = nullptr;
  QPlainTextEdit* m_rawLogView = nullptr;
  bool m_userAdjustedSplitter = false;
  bool m_applyingDynamicSplit = false;
  int m_lastRightPaneWidth = 0;

  QPointer<QProcess> m_process;
  core::BuildCommandSpec m_activeSpec;
  QVector<core::BuildCommandSpec> m_pendingSteps;
  QString m_activeStatusLabel;
  bool m_queueActive = false;
  core::CompilerDiagnosticParser m_parser;
  QVector<core::CompilerDiagnostic> m_allDiagnostics;
  QVector<core::CompilerDiagnostic> m_pluginDiagnostics;
  SeverityFilter m_severityFilter = SeverityFilter::All;
  int m_errorCount = 0;
  int m_warningCount = 0;
  bool m_buildSettled = false;
  QString m_workspaceRoot;
  QString m_configuredBuildDir;
  QStringList m_rawLogChunks;
  bool m_colorizeRawLog = true;
  bool m_colorizeDiagnosticsTable = true;
  core::text::AnsiStyle m_rawLogAnsiState;
};

}  // namespace gridlock::ui
