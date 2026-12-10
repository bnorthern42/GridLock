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
  explicit BuildDiagnosticsDockWidget(QWidget* parent = nullptr);
  ~BuildDiagnosticsDockWidget() override;

  bool isBuildRunning() const;
  int errorCount() const { return m_errorCount; }
  int warningCount() const { return m_warningCount; }
  QVector<core::CompilerDiagnostic> diagnostics() const;
  void setPluginDiagnostics(const QVector<core::CompilerDiagnostic>& diagnostics);
  QString rawLogText() const;
  QSplitter* contentSplitter() const { return m_contentSplitter; }
  bool isUserAdjustedSplitter() const { return m_userAdjustedSplitter; }

  QString selectedProfile() const;
  void setSelectedProfile(const QString& profileName);

  void setWorkspaceContext(const QString& workspaceRoot, const QString& configuredBuildDir = QString());
  QString workspaceRoot() const { return m_workspaceRoot; }
  QString configuredBuildDirectory() const { return m_configuredBuildDir; }

  bool reconfigureProject(const QString& targetPath = QString());
  void showStatusDiagnostic(const QString& statusText,
                            const QString& detailMessage,
                            const QString& filePath = QString());
  void startBuildCommand(const core::BuildCommandSpec& spec, const QString& statusLabel = QString());
  void cancelBuild();
  void clearDiagnostics();
  Q_INVOKABLE void reloadStyle();

 signals:
  void buildStarted(const QString& statusLabel);
  void buildFinished(bool success, int exitCode, const gridlock::core::BuildCommandSpec& spec);
  void diagnosticsUpdated(const QVector<gridlock::core::CompilerDiagnostic>& diagnostics);
  void diagnosticActivated(const QString& filePath, int line, int column);
  void profileSelected(const QString& profileName);
  void buildActionRequested();
  void rebuildActionRequested();
  void reconfigureActionRequested();
  void cleanActionRequested();

 protected:
  void showEvent(QShowEvent* event) override;

 private slots:
  void applyFilter();

 private:
  enum class SeverityFilter { All, ErrorsOnly, WarningsOnly };

  void setupUi();
  void applyDynamicSplitterProportions(bool force = false);
  void handleProcessOutput(const QString& chunk);
  void finishBuild(int exitCode, QProcess::ExitStatus exitStatus, bool failedToStart);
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
  core::CompilerDiagnosticParser m_parser;
  QVector<core::CompilerDiagnostic> m_allDiagnostics;
  QVector<core::CompilerDiagnostic> m_pluginDiagnostics;
  SeverityFilter m_severityFilter = SeverityFilter::All;
  int m_errorCount = 0;
  int m_warningCount = 0;
  bool m_buildSettled = false;
  QString m_workspaceRoot;
  QString m_configuredBuildDir;
};

}  // namespace gridlock::ui
