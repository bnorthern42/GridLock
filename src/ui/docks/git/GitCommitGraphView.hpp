/**
 * @file GitCommitGraphView.hpp
 * @brief Composite Git Commit Graph view (top virtualized multi-lane table, bottom split commit inspector).
 */

#pragma once

#include "../../../core/git/GitCommitGraph.hpp"
#include "../../../core/git/GitWorkflowService.hpp"
#include "../../widgets/IDetachablePane.hpp"

#include <QPointer>
#include <QString>
#include <QWidget>

#include <cstdint>

class QLabel;
class QLineEdit;
class QPoint;
class QProcess;
class QPushButton;
class QResizeEvent;
class QSplitter;
class QTableView;
class QToolButton;

namespace gridlock::ui {

class DetachablePaneHost;
class GitCommitGraphDelegate;
class GitCommitInspectorWidget;

/**
 * @class GitCommitGraphView
 * @brief Vertical split view hosting a bounded, custom-painted multi-lane Git commit graph
 *        above a split commit inspector (changed files + dual-gutter diff viewer).
 */
class GitCommitGraphView final : public QWidget, public IDetachablePane {
  Q_OBJECT

 public:
  static constexpr int kPageSize = 500;

  explicit GitCommitGraphView(QWidget* parent = nullptr);
  ~GitCommitGraphView() override;

  // --- IDetachablePane contract ---
  [[nodiscard]] QString paneId() const override { return QStringLiteral("git.graph"); }
  [[nodiscard]] QString paneTitle() const override { return tr("Commit Graph"); }
  [[nodiscard]] QSize preferredFloatingSize() const override { return QSize(920, 620); }
  void onThemeChanged() override { reloadStyle(); }

  void setRepositoryRoot(const QString& repoRoot, bool loadNow = true);
  [[nodiscard]] QString repositoryRoot() const { return m_repoRoot; }

  void refresh();
  void scheduleRefresh();
  void loadMore();
  void setBisectActive(bool active, const QString& summary = QString());
  void reloadStyle();

  [[nodiscard]] core::git::GitCommitGraphModel* model() const noexcept { return m_model; }
  [[nodiscard]] QTableView* tableView() const noexcept { return m_tableView; }
  [[nodiscard]] GitCommitInspectorWidget* inspector() const noexcept { return m_inspector; }
  [[nodiscard]] DetachablePaneHost* inspectorPaneHost() const noexcept { return m_inspectorHost; }
  [[nodiscard]] QToolButton* popOutButton() const noexcept { return m_popOutBtn; }
  [[nodiscard]] QWidget* headerBar() const noexcept { return m_headerBar; }
  [[nodiscard]] QPushButton* loadMoreButton() const noexcept { return m_loadMoreBtn; }
  [[nodiscard]] QPushButton* bisectActiveChip() const noexcept { return m_bisectActiveChip; }
  [[nodiscard]] QSplitter* splitter() const noexcept { return m_splitter; }

 signals:
  void openCommitNoteRequested(const QString& commitHash);
  void openFileRequested(const QString& absFilePath);
  void openBisectRequested();
  void moveMenuRequested(const QPoint& globalPos);
  void statusMessage(const QString& message);

 protected:
  void resizeEvent(QResizeEvent* event) override;

 private:
  void fetchLogPage(int skipCount, bool append);
  void applyFilter();
  void onSelectionChanged();
  void showContextMenu(const QPoint& pos);
  void checkoutCommit(const QString& sha);
  void createBranchAtCommit(const QString& sha);
  void createTagAtCommit(const QString& sha);
  [[nodiscard]] const core::git::GitCommitNode* selectedCommit() const;

  QString m_repoRoot;
  uint64_t m_generation = 1;
  bool m_refreshScheduled = false;
  int m_loadedCount = 0;
  QPointer<QProcess> m_logProc;
  core::git::GitWorkflowService* m_workflow = nullptr;
  core::git::GitCommitGraphModel* m_model = nullptr;
  GitCommitGraphDelegate* m_delegate = nullptr;
  QVector<core::git::GitCommitNode> m_allCommits;
  bool m_allHasMore = false;

  QWidget* m_headerBar = nullptr;
  QToolButton* m_popOutBtn = nullptr;
  QLineEdit* m_filterEdit = nullptr;
  QPushButton* m_bisectActiveChip = nullptr;
  QPushButton* m_refreshBtn = nullptr;
  QPushButton* m_loadMoreBtn = nullptr;
  QLabel* m_countLabel = nullptr;
  QSplitter* m_splitter = nullptr;
  QTableView* m_tableView = nullptr;
  GitCommitInspectorWidget* m_inspector = nullptr;
  DetachablePaneHost* m_inspectorHost = nullptr;
};

}  // namespace gridlock::ui
