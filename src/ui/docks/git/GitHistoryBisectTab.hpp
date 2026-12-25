/**
 * @file GitHistoryBisectTab.hpp
 * @brief Dedicated Reflog & Commit Signatures tab for the Git Dock.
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

class QLabel;
class QProcess;
class QPushButton;
class QTableWidget;

namespace gridlock::ui {

/**
 * @struct GitHistoryCommitRow
 * @brief Parsed commit row with signature verification info for the Commit Log table.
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
 * @brief Dedicated Reflog tab with side-by-side Reflog recovery viewer and signed Commit Log table.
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
  void focusReflogSection();
  void reloadStyle();

  [[nodiscard]] QTableWidget* historyTable() const noexcept { return m_historyTable; }
  [[nodiscard]] QTableWidget* reflogTable() const noexcept { return m_reflogTable; }
  [[nodiscard]] QWidget* reflogHeaderBar() const noexcept { return m_reflogBar; }
  [[nodiscard]] QWidget* historyHeaderBar() const noexcept { return m_historyBar; }

  /** @brief Pure parser for formatted `git log` output (`%H`, `%h`, `%G?`, `%GS`, `%an`, `%ad`, `%s`). */
  [[nodiscard]] static QVector<GitHistoryCommitRow> parseHistoryLogOutput(const QString& stdoutText);

 signals:
  void openCommitNoteRequested(const QString& commitHash);
  void startBisectRequested(const QString& commitHash);
  void statusMessage(const QString& message);

 private:
  void refreshHistoryLog();
  void refreshNotesIndex();
  void refreshReflog();
  void rebuildHistoryTable();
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
  bool m_reflogInFlight = false;
  bool m_notesInFlight = false;
  core::git::GitPowerOpsService* m_powerOps = nullptr;
  core::git::GitNotesService* m_notesService = nullptr;
  QPointer<QProcess> m_logProc;
  QPointer<QProcess> m_auxProc;

  QVector<GitHistoryCommitRow> m_commits;
  QVector<core::git::GitReflogEntry> m_reflogEntries;
  QSet<QString> m_notedCommits;

  QWidget* m_reflogBar = nullptr;
  QWidget* m_historyBar = nullptr;
  QTableWidget* m_historyTable = nullptr;
  QTableWidget* m_reflogTable = nullptr;
  QPushButton* m_reflogBranchBtn = nullptr;
  QPushButton* m_reflogDetachBtn = nullptr;
  QPushButton* m_refreshBtn = nullptr;
  QLabel* m_statusLabel = nullptr;
};

}  // namespace gridlock::ui
