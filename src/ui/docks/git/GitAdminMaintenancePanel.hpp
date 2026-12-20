/**
 * @file GitAdminMaintenancePanel.hpp
 * @brief Compact Qt6 Widgets administration and maintenance control bar embedded in GitWorktreesMaintenanceTab.
 */

#pragma once

#include "../../../core/git/GitAdminService.hpp"

#include <QString>
#include <QVector>
#include <QWidget>

class QPushButton;

namespace gridlock::ui {

/**
 * @class GitAdminMaintenancePanel
 * @brief Exposes async Git clean, gc, repack, prune, fsck, count-objects, maintenance,
 *        commit-graph, replace refs, sparse-checkout, and history-rewrite info via compact grouped menus.
 */
class GitAdminMaintenancePanel final : public QWidget {
  Q_OBJECT

 public:
  explicit GitAdminMaintenancePanel(QWidget* parent = nullptr);
  ~GitAdminMaintenancePanel() override = default;

  void setRepositoryRoot(const QString& repoRoot);
  [[nodiscard]] core::git::GitAdminService* adminService() const noexcept { return m_admin; }

 signals:
  void outputProduced(const QString& text);
  void statusMessage(const QString& message);

 private:
  void updateRepoButtonStates();
  void onRunCleanWithPreview();
  void onRunPruneConfirmed();
  void onCreateReplacePrompt();
  void onDeleteReplacePrompt();
  void onSparseSetPrompt();
  void onSparseAddPrompt();

  QString m_repoRoot;
  uint64_t m_pendingCleanConfirmReq = 0;
  core::git::GitAdminService* m_admin = nullptr;
  QVector<QPushButton*> m_menuButtons;
};

}  // namespace gridlock::ui
