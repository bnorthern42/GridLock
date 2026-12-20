/**
 * @file GitHistoryBisectTab.hpp
 * @brief History, Reflog & interactive Bisect tab for the Git Dock.
 */

#pragma once

#include "../../../core/git/GitNotesService.hpp"
#include "../../../core/git/GitPowerOpsService.hpp"

#include <QPointer>
#include <QSet>
#include <QString>
#include <QVector>
#include <QWidget>

#include <cstdint>

class QFrame;
class QLabel;
class QProcess;
class QPushButton;
class QTabWidget;
class QTableWidget;

namespace gridlock::ui {

class DetachablePaneHost;
class GitCommitGraphView;

/**
 * @struct GitHistoryCommitRow
 * @brief Parsed commit row with signature verification info for the History table.
 */
struct GitHistoryCommitRow {
  QString hash;
  QString shortHash;
  QChar sigStatus = QLatin1Char('N');
  QString signer;
  QString author;
  QString dateIso;
  QString subject;
};

/**
 * @class GitHistoryBisectTab
 * @brief Displays repository commit history with signature badges and note indicators,
 *        a reflog viewer with branch recovery/detached checkout, and an interactive bisect bar.
 */
class GitHistoryBisectTab final : public QWidget {
  Q_OBJECT

 public:
  explicit GitHistoryBisectTab(QWidget* parent = nullptr);
  ~GitHistoryBisectTab() override;

  void setRepositoryRoot(const QString& repoRoot, bool loadNow = true);
  [[nodiscard]] QString repositoryRoot() const { return m_repoRoot; }

  void refresh();
  void scheduleRefresh();
  void focusBisectSection();
  void focusReflogSection();
  void reloadStyle();

  [[nodiscard]] QFrame* bisectBar() const noexcept { return m_bisectBar; }
  [[nodiscard]] QLabel* bisectStatusLabel() const noexcept { return m_bisectStatusLabel; }
  [[nodiscard]] QTableWidget* historyTable() const noexcept { return m_historyTable; }
  [[nodiscard]] QTableWidget* reflogTable() const noexcept { return m_reflogTable; }
  [[nodiscard]] GitCommitGraphView* graphView() const noexcept { return m_graphView; }
  [[nodiscard]] DetachablePaneHost* graphPaneHost() const noexcept { return m_graphHost; }
  [[nodiscard]] DetachablePaneHost* reflogPaneHost() const noexcept { return m_reflogHost; }
  [[nodiscard]] QTabWidget* subTabWidget() const noexcept { return m_subTabs; }

  /** @brief Pure parser for formatted `git log` output (`%H`, `%h`, `%G?`, `%GS`, `%an`, `%ad`, `%s`). */
  [[nodiscard]] static QVector<GitHistoryCommitRow> parseHistoryLogOutput(const QString& stdoutText);

 signals:
  void openCommitNoteRequested(const QString& commitHash);
  void openFileRequested(const QString& absFilePath);
  void statusMessage(const QString& message);

 private:
  void refreshHistoryLog();
  void refreshNotesIndex();
  void refreshBisect();
  void refreshReflog();
  void rebuildHistoryTable();
  void updateBisectUi(const core::git::GitBisectState& state);
  void showHistoryContextMenu(const QPoint& pos);
  void showReflogContextMenu(const QPoint& pos);
  void promptCreateBranchFromCommit(const QString& commitHash);
  void promptCreateBranchFromReflog(const QString& selector);
  void runGitAsync(const QStringList& args, const QString& label);
  [[nodiscard]] QString selectedHistoryHash() const;
  [[nodiscard]] QString selectedReflogSelector() const;

  QString m_repoRoot;
  uint64_t m_generation = 1;
  bool m_refreshScheduled = false;
  bool m_bisectInFlight = false;
  bool m_reflogInFlight = false;
  bool m_notesInFlight = false;
  core::git::GitPowerOpsService* m_powerOps = nullptr;
  core::git::GitNotesService* m_notesService = nullptr;
  QPointer<QProcess> m_logProc;
  QPointer<QProcess> m_auxProc;

  QVector<GitHistoryCommitRow> m_commits;
  QVector<core::git::GitReflogEntry> m_reflogEntries;
  QSet<QString> m_notedCommits;
  core::git::GitBisectState m_bisectState;

  QFrame* m_bisectBar = nullptr;
  QLabel* m_bisectStatusLabel = nullptr;
  QPushButton* m_bisectStartBtn = nullptr;
  QPushButton* m_bisectGoodBtn = nullptr;
  QPushButton* m_bisectBadBtn = nullptr;
  QPushButton* m_bisectSkipBtn = nullptr;
  QPushButton* m_bisectResetBtn = nullptr;
  QPushButton* m_refreshBtn = nullptr;

  QTabWidget* m_subTabs = nullptr;
  GitCommitGraphView* m_graphView = nullptr;
  DetachablePaneHost* m_graphHost = nullptr;
  DetachablePaneHost* m_reflogHost = nullptr;
  QTableWidget* m_historyTable = nullptr;
  QTableWidget* m_reflogTable = nullptr;
  QPushButton* m_reflogBranchBtn = nullptr;
  QPushButton* m_reflogDetachBtn = nullptr;
  QLabel* m_statusLabel = nullptr;
};

}  // namespace gridlock::ui
