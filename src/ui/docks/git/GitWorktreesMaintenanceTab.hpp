/**
 * @file GitWorktreesMaintenanceTab.hpp
 * @brief Worktrees, Submodules/LFS status, rerere, blame-ignore-revs, and Bundle/Archive tab for the Git Dock.
 */

#pragma once

#include "../../../core/git/GitPowerOpsService.hpp"

#include <QString>
#include <QVector>
#include <QWidget>

class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;

namespace gridlock::ui {

class GitAdminMaintenancePanel;

/**
 * @class GitWorktreesMaintenanceTab
 * @brief Manages Git worktrees, read-only submodule and LFS status, rerere cache inspection/GC,
 *        `.git-blame-ignore-revs` detection, and `git bundle` / `git archive` export actions.
 */
class GitWorktreesMaintenanceTab final : public QWidget {
  Q_OBJECT

 public:
  explicit GitWorktreesMaintenanceTab(QWidget* parent = nullptr);
  ~GitWorktreesMaintenanceTab() override = default;

  void setRepositoryRoot(const QString& repoRoot, bool loadNow = true);
  [[nodiscard]] QString repositoryRoot() const { return m_repoRoot; }

  void refresh();
  void scheduleRefresh();
  void reloadStyle();

  [[nodiscard]] QTableWidget* worktreesTable() const noexcept { return m_worktreesTable; }
  [[nodiscard]] QTableWidget* submodulesTable() const noexcept { return m_submodulesTable; }
  [[nodiscard]] QLabel* lfsStatusLabel() const noexcept { return m_lfsStatusLabel; }
  [[nodiscard]] QLabel* blameIgnoreRevsLabel() const noexcept { return m_blameIgnoreRevsLabel; }
  [[nodiscard]] QPlainTextEdit* rerereOutput() const noexcept { return m_rerereOutput; }
  [[nodiscard]] GitAdminMaintenancePanel* adminPanel() const noexcept { return m_adminPanel; }

 signals:
  void openWorktreeRequested(const QString& worktreePath);
  void statusMessage(const QString& message);

 private:
  void updateBlameIgnoreIndicator();
  void onAddWorktree();
  void onToggleLockWorktree();
  void onRemoveWorktree();
  void onClearRerere();
  void onExportBundle();
  void onVerifyBundle();
  void onExportArchive();
  [[nodiscard]] int selectedWorktreeRow() const;

  QString m_repoRoot;
  uint64_t m_generation = 1;
  bool m_refreshScheduled = false;
  bool m_worktreesInFlight = false;
  bool m_submodulesInFlight = false;
  bool m_lfsInFlight = false;
  core::git::GitPowerOpsService* m_powerOps = nullptr;
  QVector<core::git::GitWorktreeEntry> m_worktrees;

  QPushButton* m_refreshBtn = nullptr;
  QPushButton* m_openWtBtn = nullptr;
  QPushButton* m_addWtBtn = nullptr;
  QPushButton* m_lockWtBtn = nullptr;
  QPushButton* m_removeWtBtn = nullptr;
  QPushButton* m_pruneWtBtn = nullptr;
  QTableWidget* m_worktreesTable = nullptr;

  QTableWidget* m_submodulesTable = nullptr;
  QLabel* m_lfsStatusLabel = nullptr;
  QLabel* m_blameIgnoreRevsLabel = nullptr;

  QPushButton* m_rerereStatusBtn = nullptr;
  QPushButton* m_rerereDiffBtn = nullptr;
  QPushButton* m_rerereGcBtn = nullptr;
  QPushButton* m_exportBundleBtn = nullptr;
  QPushButton* m_verifyBundleBtn = nullptr;
  QPushButton* m_exportArchiveBtn = nullptr;
  GitAdminMaintenancePanel* m_adminPanel = nullptr;
  QPlainTextEdit* m_rerereOutput = nullptr;
  QLabel* m_statusLabel = nullptr;
};

}  // namespace gridlock::ui
