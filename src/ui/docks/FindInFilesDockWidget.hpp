/**
 * @file FindInFilesDockWidget.hpp
 * @brief Workspace-wide Find & Replace dock panel with glob filtering, tri-state match tree, and atomic commits.
 */

#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>

#include <QFutureWatcher>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QString>
#include <QStringList>
#include <QToolButton>
#include <QTreeWidget>
#include <QWidget>

#include "../../core/utils/WorkspaceReplaceEngine.hpp"

namespace gridlock::ui {

/**
 * @class FindInFilesDockWidget
 * @brief Bottom-dock workspace search and selective/bulk replacement panel (`Ctrl+Shift+F` / `Ctrl+Shift+H`).
 */
class FindInFilesDockWidget : public QWidget {
  Q_OBJECT

 public:
  /** @brief Constructs the workspace Find & Replace panel. */
  explicit FindInFilesDockWidget(QWidget* parent = nullptr);

  /** @brief Cancels any active background scan on destruction. */
  ~FindInFilesDockWidget() override;

  /** @brief Sets the active workspace root directory for searches and replacements. */
  void setWorkspaceRoot(const QString& rootPath);

  /** @brief Registers a fallback resolver invoked when no explicit workspace root is set. */
  void setWorkspaceRootResolver(std::function<QString()> resolver);

  /** @brief Returns the active workspace root directory. */
  QString workspaceRoot() const { return m_workspaceRoot; }

  /** @brief Returns the active workspace root, falling back to the resolver if unset. */
  QString effectiveWorkspaceRoot() const;

  /** @brief Focuses the search query input (or replace input when @p focusReplace is true). */
  void focusInputs(bool focusReplace = false, const QString& seedQuery = QString());

  /** @brief Applies query and match flags (`Aa`/`W`/`.*`), focuses inputs, and triggers search. */
  void searchWithOptions(const QString& query,
                         const gridlock::core::utils::SearchMatchOptions& options,
                         gridlock::core::utils::FindFocusTarget focusTarget =
                             gridlock::core::utils::FindFocusTarget::SearchInput);

  /** @brief Triggers a non-blocking workspace search using the current inputs and toggles. */
  void runSearch();

  /** @brief Atomically replaces only checked matches in the results tree via `QSaveFile`. */
  void replaceChecked();

  /** @brief Atomically replaces all matches in the results tree via `QSaveFile`. */
  void replaceAll();

  /** @brief Refreshes theme palette and `ThemeManager::uiFont()`/`codeFont()` typography. */
  Q_INVOKABLE void reloadStyle();

 signals:
  /** @brief Emitted when the user activates a match row to jump to `(absPath, line, column)`. */
  void navigateToMatchRequested(const QString& absPath, int oneBasedLine, int zeroBasedColumn);

  /** @brief Emitted after `QSaveFile` commits so `EditorTabManager` can synchronize open buffers. */
  void filesModified(const QStringList& absPaths);

 private:
  void applyResultToTree(const gridlock::core::utils::WorkspaceReplaceResult& result);
  void executeReplace(bool onlyChecked);
  void setStatusMessage(const QString& text, bool isError = false);
  void syncEmptyState();
  void updateActionStates();

  QString m_workspaceRoot;
  std::function<QString()> m_workspaceRootResolver;
  bool m_hasCompletedSearch = false;
  QLineEdit* m_queryEdit = nullptr;
  QLineEdit* m_replaceEdit = nullptr;
  QLineEdit* m_includeEdit = nullptr;
  QLineEdit* m_excludeEdit = nullptr;
  QToolButton* m_caseBtn = nullptr;
  QToolButton* m_wholeWordBtn = nullptr;
  QToolButton* m_regexBtn = nullptr;
  QPushButton* m_findBtn = nullptr;
  QPushButton* m_replaceCheckedBtn = nullptr;
  QPushButton* m_replaceAllBtn = nullptr;
  QLabel* m_statusLabel = nullptr;
  QTreeWidget* m_resultsTree = nullptr;

  gridlock::core::utils::WorkspaceReplaceRequest m_lastRequest;
  gridlock::core::utils::WorkspaceReplaceResult m_lastPreview;
  std::shared_ptr<std::atomic<uint64_t>> m_generation = std::make_shared<std::atomic<uint64_t>>(0);
  uint64_t m_inFlightGen = 0;
  bool m_replaceInFlight = false;
  QFutureWatcher<gridlock::core::utils::WorkspaceReplaceResult>* m_searchWatcher = nullptr;
  QFutureWatcher<gridlock::core::utils::WorkspaceReplaceResult>* m_replaceWatcher = nullptr;
};

}  // namespace gridlock::ui
