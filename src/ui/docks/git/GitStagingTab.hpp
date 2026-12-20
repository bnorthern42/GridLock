/**
 * @file GitStagingTab.hpp
 * @brief Qt6 Widgets Staging, Hunks, Commit, and Stash tab for GitDockWidget.
 */

#pragma once

#include "../../../core/git/GitPowerOpsService.hpp"

#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include <cstdint>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProcess;
class QPushButton;
class QTableWidget;

namespace gridlock::ui {

/**
 * @class GitStagingTab
 * @brief Provides async file/hunk staging, commit composition (amend/fixup/sign-off),
 *        and stash management wired to GitPowerOpsService.
 */
class GitStagingTab final : public QWidget {
  Q_OBJECT

 public:
  explicit GitStagingTab(QWidget* parent = nullptr);
  ~GitStagingTab() override;

  void setRepositoryRoot(const QString& repoRoot, bool loadNow = true);
  [[nodiscard]] QString repositoryRoot() const { return m_repoRoot; }

  void refreshAll();
  void scheduleRefresh();
  void reloadStyle();

  [[nodiscard]] QTableWidget* filesTable() const noexcept { return m_filesTable; }
  [[nodiscard]] QTableWidget* stashesTable() const noexcept { return m_stashesTable; }
  [[nodiscard]] QPlainTextEdit* hunkPreview() const noexcept { return m_hunkPreview; }
  [[nodiscard]] core::git::GitPowerOpsService* powerOps() const noexcept { return m_powerOps; }

 private:
  struct ParsedPatchHunk {
    QString header;
    QString fullPatch;
  };

  void setupUi();
  void runGitAsync(const QString& op, const QStringList& args, const QByteArray& stdinData,
                   std::function<void(bool, const QString&, const QString&)> onDone,
                   QPointer<QProcess>* slot = nullptr);
  void refreshStatus();
  void loadDiffForSelectedFile(bool cached);
  void stageOrUnstageSelectedHunk(bool unstage);
  void onCommitClicked();
  void setStatusText(const QString& text, bool isError = false);
  [[nodiscard]] QString selectedFilePath() const;
  [[nodiscard]] QString selectedStashSelector() const;

  core::git::GitPowerOpsService* m_powerOps = nullptr;
  QString m_repoRoot;
  uint64_t m_generation = 1;
  bool m_refreshScheduled = false;
  bool m_stashListInFlight = false;
  QPointer<QProcess> m_statusProc;
  QPointer<QProcess> m_diffProc;
  QPointer<QProcess> m_mutProc;
  QVector<ParsedPatchHunk> m_currentHunks;
  bool m_showingCachedDiff = false;

  QTableWidget* m_filesTable = nullptr;
  QPushButton* m_refreshBtn = nullptr;
  QPushButton* m_stageFileBtn = nullptr;
  QPushButton* m_unstageFileBtn = nullptr;
  QPushButton* m_viewUnstagedBtn = nullptr;
  QPushButton* m_viewStagedBtn = nullptr;
  QComboBox* m_hunkCombo = nullptr;
  QPushButton* m_stageHunkBtn = nullptr;
  QPushButton* m_unstageHunkBtn = nullptr;
  QPlainTextEdit* m_hunkPreview = nullptr;

  QPlainTextEdit* m_commitMsgEdit = nullptr;
  QLineEdit* m_fixupTargetEdit = nullptr;
  QCheckBox* m_amendCheck = nullptr;
  QCheckBox* m_fixupCheck = nullptr;
  QCheckBox* m_signoffCheck = nullptr;
  QCheckBox* m_noVerifyCheck = nullptr;
  QPushButton* m_commitBtn = nullptr;

  QLineEdit* m_stashMsgEdit = nullptr;
  QCheckBox* m_stashUntrackedCheck = nullptr;
  QCheckBox* m_stashKeepIndexCheck = nullptr;
  QPushButton* m_stashPushBtn = nullptr;
  QPushButton* m_stashApplyBtn = nullptr;
  QPushButton* m_stashPopBtn = nullptr;
  QPushButton* m_stashDropBtn = nullptr;
  QPushButton* m_stashBranchBtn = nullptr;
  QTableWidget* m_stashesTable = nullptr;
  QLabel* m_statusLabel = nullptr;
};

}  // namespace gridlock::ui
