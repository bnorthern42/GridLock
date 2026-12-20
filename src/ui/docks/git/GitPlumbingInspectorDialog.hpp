/**
 * @file GitPlumbingInspectorDialog.hpp
 * @brief Non-modal Qt6 Widgets Git Plumbing Inspector and dynamic Command Catalog dialog.
 */

#pragma once

#include "../../../core/git/GitPlumbingService.hpp"

#include <QDialog>
#include <QString>
#include <QVector>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QTabWidget;
class QTableWidget;

namespace gridlock::ui {

/**
 * @class GitPlumbingInspectorDialog
 * @brief Provides typed Git plumbing inspection helpers (`cat-file`, `check-ignore`, `check-attr`,
 *        `for-each-ref`, `ls-files`, `ls-tree`, `rev-parse`, `rev-list`, `show-ref`, `symbolic-ref`,
 *        `verify-commit`, `verify-tag`) plus a dynamically discovered command catalog and safe
 *        zero-shell argument-array runner.
 */
class GitPlumbingInspectorDialog final : public QDialog {
  Q_OBJECT

 public:
  explicit GitPlumbingInspectorDialog(const QString& repoRoot,
                                      int initialTab = 0,
                                      QWidget* parent = nullptr);
  ~GitPlumbingInspectorDialog() override = default;

  void setRepositoryRoot(const QString& repoRoot);
  void selectTab(int tabIndex, bool focusRunner = false);
  void reloadStyle();

  [[nodiscard]] QTabWidget* tabWidget() const noexcept { return m_tabs; }
  [[nodiscard]] QTableWidget* catalogTable() const noexcept { return m_catalogTable; }
  [[nodiscard]] QLineEdit* commandInput() const noexcept { return m_cmdInput; }
  [[nodiscard]] QPlainTextEdit* outputView() const noexcept { return m_outputView; }
  [[nodiscard]] QLabel* exitCodeBadge() const noexcept { return m_exitBadge; }
  [[nodiscard]] core::git::GitPlumbingService* service() const noexcept { return m_service; }

 private:
  QWidget* buildPlumbingPage();
  QWidget* buildCatalogRunnerPage();
  void applyCatalogFilter();
  void updateExitBadge(bool ok, int exitCode);
  void onRunCustomCommand();
  void onFetchHelp();
  void registerRepoActionButton(QPushButton* btn);
  void updateRepoActionStates();

  QString m_repoRoot;
  bool m_catalogLoaded = false;
  core::git::GitPlumbingService* m_service = nullptr;
  QVector<core::git::GitCommandCatalogEntry> m_allCommands;
  QVector<QPushButton*> m_repoActionButtons;

  QLabel* m_repoLabel = nullptr;
  QTabWidget* m_tabs = nullptr;
  QPlainTextEdit* m_outputView = nullptr;
  QLabel* m_exitBadge = nullptr;
  QLabel* m_statusLabel = nullptr;
  QPushButton* m_cancelBtn = nullptr;

  // Tab 0: Plumbing Inspector
  QLineEdit* m_revEdit = nullptr;
  QCheckBox* m_lsTreeRecursive = nullptr;
  QLineEdit* m_pathsEdit = nullptr;
  QLineEdit* m_attrEdit = nullptr;
  QLineEdit* m_refFormatEdit = nullptr;

  // Tab 1: Command Catalog & Runner
  QLineEdit* m_filterEdit = nullptr;
  QTableWidget* m_catalogTable = nullptr;
  QLineEdit* m_cmdInput = nullptr;
};

}  // namespace gridlock::ui
