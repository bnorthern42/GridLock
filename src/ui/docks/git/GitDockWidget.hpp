/**
 * @file GitDockWidget.hpp
 * @brief Qt6 Widgets Git Dock shell hosting Notes, Staging & Hunks, and extensible power-ops tabs.
 */

#pragma once

#include "../../widgets/IDetachablePane.hpp"

#include <QPointer>
#include <QString>
#include <QWidget>

class QListWidget;
class QPushButton;
class QStackedWidget;
class QTabWidget;
class QToolButton;

namespace gridlock::ui {

class DetachablePaneHost;
class GitBranchesTagsRemotesTab;
class GitHistoryBisectTab;
class GitNotesTab;
class PaneLayoutController;
using GitPaneLayoutController = PaneLayoutController;
class GitPlumbingInspectorDialog;
class GitStagingTab;
class GitWorktreesMaintenanceTab;

/**
 * @class GitDockWidget
 * @brief Dockable Git workbench shell with empty-repo state, live ThemeManager sync,
 *        Notes, Staging & Hunks, History/Reflog/Bisect, Worktrees/Maintenance, and
 *        Branches/Tags/Remotes tabs.
 */
class GitDockWidget final : public QWidget, public IDetachablePane {
  Q_OBJECT

 public:
  explicit GitDockWidget(QWidget* parent = nullptr);
  ~GitDockWidget() override = default;

  // --- IDetachablePane contract ---
  [[nodiscard]] QString paneId() const override { return QStringLiteral("git.dock"); }
  [[nodiscard]] QString paneTitle() const override { return tr("Git"); }
  [[nodiscard]] QSize preferredFloatingSize() const override { return QSize(980, 640); }
  void onThemeChanged() override { reloadStyle(); }

  /** @brief Sets the active Git repository root (empty or non-repo shows empty state). */
  void setRepositoryRoot(const QString& repoRoot);
  [[nodiscard]] QString repositoryRoot() const { return m_repoRoot; }

  /** @brief Switches to the Notes tab and loads/focuses the note for `commitHash`. */
  void openCommitNotes(const QString& commitHash, const QString& ref = QString());
  void openNotesTab();
  void openHistoryTab(bool focusReflog = false, bool focusBisect = false);
  void openWorktreesTab();
  void openBranchesTab(bool focusGrep = false);
  void openPatchEmailDialog(int initialTab = 0);
  void openPlumbingInspectorDialog(int initialTab = 0, bool focusRunner = false);

  /** @brief Reapplies active ThemeManager colors and fonts across the dock and child tabs. */
  void reloadStyle();

  /** @brief Registers all 6 detachable Git panes with @p controller. */
  void registerPanesWith(GitPaneLayoutController* controller);

  [[nodiscard]] QTabWidget* tabWidget() const noexcept { return m_tabs; }
  [[nodiscard]] QToolButton* popOutButton() const noexcept { return m_tabPopOutBtn; }
  [[nodiscard]] QToolButton* moveButton() const noexcept { return m_tabMoveBtn; }
  [[nodiscard]] DetachablePaneHost* paneHostForTabIndex(int index) const noexcept;
  [[nodiscard]] QStackedWidget* contentStack() const noexcept { return m_stack; }
  [[nodiscard]] QListWidget* emptyStateView() const noexcept { return m_emptyStateView; }
  [[nodiscard]] GitNotesTab* notesTab() const noexcept { return m_notesTab; }
  [[nodiscard]] GitStagingTab* stagingTab() const noexcept { return m_stagingTab; }
  [[nodiscard]] GitHistoryBisectTab* historyTab() const noexcept { return m_historyTab; }
  [[nodiscard]] GitWorktreesMaintenanceTab* worktreesTab() const noexcept { return m_worktreesTab; }
  [[nodiscard]] GitBranchesTagsRemotesTab* branchesTab() const noexcept { return m_branchesTab; }

 signals:
  void openFileRequested(const QString& absFilePath);
  void openWorktreeRequested(const QString& worktreePath);
  void initRepoRequested();
  void cloneRepoRequested();

 protected:
  void showEvent(QShowEvent* event) override;

 private:
  void scheduleActiveTabLoad();
  void ensureTabLoaded(int index);
  void syncActiveTabPopOutButton();

  QString m_repoRoot;
  uint64_t m_repoGeneration = 1;
  bool m_tabLoaded[5] = {false, false, false, false, false};
  QStackedWidget* m_stack = nullptr;
  QListWidget* m_emptyStateView = nullptr;
  QWidget* m_emptyActionsBar = nullptr;
  QPushButton* m_emptyInitRepoBtn = nullptr;
  QTabWidget* m_tabs = nullptr;
  QWidget* m_leftCorner = nullptr;
  QToolButton* m_tabPopOutBtn = nullptr;
  QToolButton* m_tabMoveBtn = nullptr;
  GitNotesTab* m_notesTab = nullptr;
  GitStagingTab* m_stagingTab = nullptr;
  GitHistoryBisectTab* m_historyTab = nullptr;
  GitWorktreesMaintenanceTab* m_worktreesTab = nullptr;
  GitBranchesTagsRemotesTab* m_branchesTab = nullptr;
  DetachablePaneHost* m_notesHost = nullptr;
  DetachablePaneHost* m_stagingHost = nullptr;
  DetachablePaneHost* m_historyHost = nullptr;
  DetachablePaneHost* m_worktreesHost = nullptr;
  DetachablePaneHost* m_branchesHost = nullptr;
  QPointer<GitPlumbingInspectorDialog> m_plumbingDialog;
};

}  // namespace gridlock::ui
