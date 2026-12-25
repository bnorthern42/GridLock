/**
 * @file GitDockWidget.hpp
 * @brief Qt6 Widgets Git Dock shell hosting focused single-purpose Git workflow tabs.
 */

#pragma once

#include "../../widgets/IDetachablePane.hpp"

#include <QPointer>
#include <QString>
#include <QWidget>

class QListWidget;
class QMenu;
class QPushButton;
class QStackedWidget;
class QTabWidget;
class QToolButton;

namespace gridlock::ui {

class DetachablePaneHost;
class GitBisectTab;
class GitBranchesTagsRemotesTab;
class GitCommitGraphView;
class GitHistoryBisectTab;
class GitNotesTab;
class PaneLayoutController;
using GitPaneLayoutController = PaneLayoutController;
class GitPlumbingInspectorDialog;
class GitStagingTab;
class GitStashesTab;
class GitWorktreesMaintenanceTab;

/**
 * @class GitDockWidget
 * @brief Dockable Git workbench shell with empty-repo state, live ThemeManager sync,
 *        and focused tabs: Changes, Stashes, Graph, Reflog, Bisect, Branches, Worktrees, and Notes.
 */
class GitDockWidget final : public QWidget, public IDetachablePane {
  Q_OBJECT

 public:
  enum TabIndex : int {
    TabChanges = 0,
    TabStashes = 1,
    TabGraph = 2,
    TabReflog = 3,
    TabBisect = 4,
    TabBranches = 5,
    TabWorktrees = 6,
    TabNotes = 7,
    TabCount = 8,
  };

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
  void openChangesTab();
  void openStashesTab();
  void openGraphTab();
  void openReflogTab();
  void openBisectTab();
  void openNotesTab();
  void openHistoryTab(bool focusReflog = false, bool focusBisect = false);
  void openWorktreesTab();
  void openBranchesTab(bool focusGrep = false);
  void openPatchEmailDialog(int initialTab = 0);
  void openPlumbingInspectorDialog(int initialTab = 0, bool focusRunner = false);

  /** @brief Reapplies active ThemeManager colors and fonts across the dock and child tabs. */
  void reloadStyle();

  /** @brief Registers all detachable Git panes with @p controller. */
  void registerPanesWith(GitPaneLayoutController* controller);

  [[nodiscard]] QTabWidget* tabWidget() const noexcept { return m_tabs; }
  [[nodiscard]] QToolButton* popOutButton() const noexcept { return m_tabPopOutBtn; }
  [[nodiscard]] QToolButton* moreButton() const noexcept { return m_moreBtn; }
  [[nodiscard]] QMenu* moreMenu() const noexcept { return m_moreMenu; }
  [[nodiscard]] DetachablePaneHost* paneHostForTabIndex(int index) const noexcept;
  [[nodiscard]] QStackedWidget* contentStack() const noexcept { return m_stack; }
  [[nodiscard]] QListWidget* emptyStateView() const noexcept { return m_emptyStateView; }
  [[nodiscard]] GitStagingTab* stagingTab() const noexcept { return m_stagingTab; }
  [[nodiscard]] GitStashesTab* stashesTab() const noexcept { return m_stashesTab; }
  [[nodiscard]] GitCommitGraphView* graphView() const noexcept { return m_graphView; }
  [[nodiscard]] GitHistoryBisectTab* reflogTab() const noexcept { return m_reflogTab; }
  [[nodiscard]] GitHistoryBisectTab* historyTab() const noexcept { return m_reflogTab; }
  [[nodiscard]] GitBisectTab* bisectTab() const noexcept { return m_bisectTab; }
  [[nodiscard]] GitBranchesTagsRemotesTab* branchesTab() const noexcept { return m_branchesTab; }
  [[nodiscard]] GitWorktreesMaintenanceTab* worktreesTab() const noexcept { return m_worktreesTab; }
  [[nodiscard]] GitNotesTab* notesTab() const noexcept { return m_notesTab; }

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
  bool m_tabLoaded[TabCount] = {false, false, false, false, false, false, false, false};
  QStackedWidget* m_stack = nullptr;
  QListWidget* m_emptyStateView = nullptr;
  QWidget* m_emptyActionsBar = nullptr;
  QPushButton* m_emptyInitRepoBtn = nullptr;
  QTabWidget* m_tabs = nullptr;
  QWidget* m_leftCorner = nullptr;
  QToolButton* m_tabPopOutBtn = nullptr;
  QWidget* m_rightCorner = nullptr;
  QToolButton* m_moreBtn = nullptr;
  QMenu* m_moreMenu = nullptr;

  GitStagingTab* m_stagingTab = nullptr;
  GitStashesTab* m_stashesTab = nullptr;
  GitCommitGraphView* m_graphView = nullptr;
  GitHistoryBisectTab* m_reflogTab = nullptr;
  GitBisectTab* m_bisectTab = nullptr;
  GitBranchesTagsRemotesTab* m_branchesTab = nullptr;
  GitWorktreesMaintenanceTab* m_worktreesTab = nullptr;
  GitNotesTab* m_notesTab = nullptr;

  DetachablePaneHost* m_stagingHost = nullptr;
  DetachablePaneHost* m_stashesHost = nullptr;
  DetachablePaneHost* m_graphHost = nullptr;
  DetachablePaneHost* m_reflogHost = nullptr;
  DetachablePaneHost* m_bisectHost = nullptr;
  DetachablePaneHost* m_branchesHost = nullptr;
  DetachablePaneHost* m_worktreesHost = nullptr;
  DetachablePaneHost* m_notesHost = nullptr;
  QPointer<GitPlumbingInspectorDialog> m_plumbingDialog;
};

}  // namespace gridlock::ui
