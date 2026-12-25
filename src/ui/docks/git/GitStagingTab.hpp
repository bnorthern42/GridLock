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
#include <optional>

class QCheckBox;
class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProcess;
class QPushButton;
class QTableWidget;

namespace gridlock::ui {

class GitDiffHighlighter;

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
  [[nodiscard]] QFrame* mergeBanner() const noexcept { return m_mergeBanner; }
  [[nodiscard]] int conflictCount() const noexcept { return m_conflictCount; }
  [[nodiscard]] QString firstConflictedFilePath() const;
  void openConflictResolverForFile(const QString& relativeFilePath);

 signals:
  void openFileRequested(const QString& absFilePath);

 private:
  enum class PreviewSource {
    None,
    FileDiff,
    StashPatch,
  };

  struct ParsedPatchHunk {
    QString header;
    QString fullPatch;
  };

  void setupUi();
  void runGitAsync(const QString& op, const QStringList& args, const QByteArray& stdinData,
                   std::function<void(bool, const QString&, const QString&)> onDone,
                   QPointer<QProcess>* slot = nullptr);
  void refreshStatus();
  void updateMergeBannerState();
  void clearFileDiffPreview();
  void loadDiffForSelectedFile(bool cached,
                               std::optional<int> preservedScroll = std::nullopt,
                               std::optional<int> preferredHunkIndex = std::nullopt);
  void stageOrUnstageFile(const QString& relPath, bool unstage);
  void stageOrUnstageSelectedHunk(bool unstage);
  void openSelectedFileInEditor();
  void showFilesContextMenu(const QPoint& pos);
  void onContinueMergeClicked();
  void onAbortMergeClicked();
  void onCommitClicked();
  void setStatusText(const QString& text, bool isError = false);
  [[nodiscard]] QString selectedFilePath() const;
  [[nodiscard]] bool selectedFileIsConflicted() const;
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
  PreviewSource m_previewSource = PreviewSource::None;
  QString m_previewFilePath;
  bool m_showingCachedDiff = false;
  bool m_statusIsError = false;
  int m_conflictCount = 0;

  QFrame* m_mergeBanner = nullptr;
  QLabel* m_mergeBannerLabel = nullptr;
  QPushButton* m_resolveConflictBtn = nullptr;
  QPushButton* m_continueMergeBtn = nullptr;
  QPushButton* m_abortMergeBtn = nullptr;
  GitDiffHighlighter* m_diffHighlighter = nullptr;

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
