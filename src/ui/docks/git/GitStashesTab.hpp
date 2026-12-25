/**
 * @file GitStashesTab.hpp
 * @brief Dedicated Git Stashes tab for creating, inspecting, applying, popping, and dropping stashes.
 */

#pragma once

#include "../../../core/git/GitPowerOpsService.hpp"

#include <QString>
#include <QWidget>

#include <cstdint>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSplitter;
class QTableWidget;

namespace gridlock::ui {

class GitDiffHighlighter;

/**
 * @class GitStashesTab
 * @brief Dedicated tab for managing Git stashes with side-by-side stash list and patch preview.
 */
class GitStashesTab final : public QWidget {
  Q_OBJECT

 public:
  explicit GitStashesTab(QWidget* parent = nullptr);
  ~GitStashesTab() override;

  void setRepositoryRoot(const QString& repoRoot, bool loadNow = true);
  [[nodiscard]] QString repositoryRoot() const { return m_repoRoot; }

  void refresh();
  void scheduleRefresh();
  void reloadStyle();

  [[nodiscard]] QTableWidget* stashesTable() const noexcept { return m_stashesTable; }
  [[nodiscard]] QPlainTextEdit* patchPreview() const noexcept { return m_patchPreview; }
  [[nodiscard]] core::git::GitPowerOpsService* powerOps() const noexcept { return m_powerOps; }
  [[nodiscard]] QWidget* toolbar() const noexcept { return m_toolbar; }
  [[nodiscard]] QWidget* createBar() const noexcept { return m_toolbar; }
  [[nodiscard]] QWidget* actionsBar() const noexcept { return m_toolbar; }

 signals:
  void stashMutationCompleted();

 private:
  void setupUi();
  void setStatusText(const QString& text, bool isError = false);
  [[nodiscard]] QString selectedStashSelector() const;

  core::git::GitPowerOpsService* m_powerOps = nullptr;
  QString m_repoRoot;
  uint64_t m_generation = 1;
  bool m_refreshScheduled = false;
  bool m_stashListInFlight = false;
  bool m_statusIsError = false;

  QWidget* m_toolbar = nullptr;
  QLineEdit* m_stashMsgEdit = nullptr;
  QCheckBox* m_stashUntrackedCheck = nullptr;
  QCheckBox* m_stashKeepIndexCheck = nullptr;
  QPushButton* m_stashPushBtn = nullptr;
  QPushButton* m_stashApplyBtn = nullptr;
  QPushButton* m_stashPopBtn = nullptr;
  QPushButton* m_stashDropBtn = nullptr;
  QPushButton* m_stashBranchBtn = nullptr;
  QPushButton* m_refreshBtn = nullptr;
  QTableWidget* m_stashesTable = nullptr;
  QPlainTextEdit* m_patchPreview = nullptr;
  GitDiffHighlighter* m_diffHighlighter = nullptr;
  QLabel* m_statusLabel = nullptr;
};

}  // namespace gridlock::ui
