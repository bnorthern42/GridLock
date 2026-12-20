/**
 * @file GitDockWidget.hpp
 * @brief Qt6 Widgets Git Dock shell hosting Notes, Staging & Hunks, and extensible power-ops tabs.
 */

#pragma once

#include <QString>
#include <QWidget>

class QListWidget;
class QStackedWidget;
class QTabWidget;

namespace gridlock::ui {

class GitNotesTab;
class GitStagingTab;

/**
 * @class GitDockWidget
 * @brief Dockable Git workbench shell with empty-repo state, live ThemeManager sync,
 *        Notes tab, and Staging & Hunks tab.
 */
class GitDockWidget final : public QWidget {
  Q_OBJECT

 public:
  explicit GitDockWidget(QWidget* parent = nullptr);
  ~GitDockWidget() override = default;

  /** @brief Sets the active Git repository root (empty or non-repo shows empty state). */
  void setRepositoryRoot(const QString& repoRoot);
  [[nodiscard]] QString repositoryRoot() const { return m_repoRoot; }

  /** @brief Switches to the Notes tab and loads/focuses the note for `commitHash`. */
  void openCommitNotes(const QString& commitHash, const QString& ref = QString());

  /** @brief Reapplies active ThemeManager colors and fonts across the dock and child tabs. */
  void reloadStyle();

  [[nodiscard]] QTabWidget* tabWidget() const noexcept { return m_tabs; }
  [[nodiscard]] QStackedWidget* contentStack() const noexcept { return m_stack; }
  [[nodiscard]] QListWidget* emptyStateView() const noexcept { return m_emptyStateView; }
  [[nodiscard]] GitNotesTab* notesTab() const noexcept { return m_notesTab; }
  [[nodiscard]] GitStagingTab* stagingTab() const noexcept { return m_stagingTab; }

 private:
  QString m_repoRoot;
  QStackedWidget* m_stack = nullptr;
  QListWidget* m_emptyStateView = nullptr;
  QTabWidget* m_tabs = nullptr;
  GitNotesTab* m_notesTab = nullptr;
  GitStagingTab* m_stagingTab = nullptr;
};

}  // namespace gridlock::ui
