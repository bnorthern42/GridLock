/**
 * @file GitBranchesTagsRemotesTab.hpp
 * @brief Qt6 Widgets Branches, Tags, Remotes, Merge, Reset, Restore, and Inspection tab for GitDockWidget.
 */

#pragma once

#include "../../../core/git/GitWorkflowService.hpp"

#include <QString>
#include <QVector>
#include <QWidget>

#include <cstdint>

class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;
class QTableWidget;

namespace gridlock::ui {

/**
 * @class GitBranchesTagsRemotesTab
 * @brief Manages branches, switch/merge/mergetool, tags, remotes, fetch/pull/push,
 *        restore/reset, and shortlog/describe/range-diff/grep inspection asynchronously.
 */
class GitBranchesTagsRemotesTab final : public QWidget {
  Q_OBJECT

 public:
  explicit GitBranchesTagsRemotesTab(QWidget* parent = nullptr);
  ~GitBranchesTagsRemotesTab() override = default;

  void setRepositoryRoot(const QString& repoRoot, bool loadNow = true);
  [[nodiscard]] QString repositoryRoot() const { return m_repoRoot; }

  void refresh();
  void scheduleRefresh();
  void focusGrepInput();
  void reloadStyle();

  [[nodiscard]] QTableWidget* branchesTable() const noexcept { return m_branchesTable; }
  [[nodiscard]] QTableWidget* tagsTable() const noexcept { return m_tagsTable; }
  [[nodiscard]] QTableWidget* remotesTable() const noexcept { return m_remotesTable; }
  [[nodiscard]] QPlainTextEdit* outputView() const noexcept { return m_outputView; }
  [[nodiscard]] core::git::GitWorkflowService* workflowService() const noexcept { return m_service; }
  [[nodiscard]] QWidget* topBar() const noexcept { return m_topBar; }
  [[nodiscard]] QWidget* branchesBar() const noexcept { return m_branchesBar; }
  [[nodiscard]] QWidget* secondaryBar() const noexcept { return m_secondaryBar; }
  void selectSecondaryPage(int index);

 signals:
  void statusMessage(const QString& message);

 private:
  void onCreateBranch();
  void onRenameBranch();
  void onDeleteBranch();
  void onSetUpstream();
  void onMergeBranch();
  void onResetPrompt();
  void onCreateTag();
  void onDeleteTag();
  void onPushTag();
  void onAddRemote();
  void onRenameRemote();
  void onSetRemoteUrl();
  void onRemoveRemote();
  void onRangeDiffPrompt();
  [[nodiscard]] QString selectedBranchName() const;
  [[nodiscard]] QString selectedTagName() const;
  [[nodiscard]] QString selectedRemoteName() const;

  QString m_repoRoot;
  uint64_t m_generation = 1;
  bool m_refreshScheduled = false;
  bool m_branchesInFlight = false;
  bool m_tagsInFlight = false;
  bool m_remotesInFlight = false;
  core::git::GitWorkflowService* m_service = nullptr;

  QWidget* m_topBar = nullptr;
  QWidget* m_branchesBar = nullptr;
  QWidget* m_secondaryBar = nullptr;
  QPushButton* m_tagsPageBtn = nullptr;
  QPushButton* m_remotesPageBtn = nullptr;
  QPushButton* m_inspectPageBtn = nullptr;
  QStackedWidget* m_secondaryActionsStack = nullptr;
  QStackedWidget* m_secondaryContentStack = nullptr;
  QTableWidget* m_branchesTable = nullptr;
  QTableWidget* m_tagsTable = nullptr;
  QTableWidget* m_remotesTable = nullptr;
  QLineEdit* m_grepEdit = nullptr;
  QPlainTextEdit* m_outputView = nullptr;
  QLabel* m_statusLabel = nullptr;
};

}  // namespace gridlock::ui
