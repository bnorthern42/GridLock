/**
 * @file GitNotesTab.hpp
 * @brief Qt6 Widgets Notes tab for GitDockWidget backed by async GitNotesService.
 */

#pragma once

#include "../../../core/git/GitNotesService.hpp"

#include <QString>
#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;

namespace gridlock::ui {

/**
 * @class GitNotesTab
 * @brief Displays and edits `git notes` across custom namespaces with async fetch/push support.
 */
class GitNotesTab final : public QWidget {
  Q_OBJECT

 public:
  explicit GitNotesTab(QWidget* parent = nullptr);
  ~GitNotesTab() override = default;

  void setRepositoryRoot(const QString& repoRoot, bool loadNow = true);
  [[nodiscard]] QString repositoryRoot() const { return m_repoRoot; }

  /** @brief Selects a namespace (optional) and loads/shows the note for `commitHash`. */
  void focusCommitNote(const QString& commitHash, const QString& ref = QString());

  void refreshAll();
  void scheduleRefresh();
  void reloadStyle();

  [[nodiscard]] QTableWidget* notesTable() const noexcept { return m_notesTable; }
  [[nodiscard]] QPlainTextEdit* noteEditor() const noexcept { return m_noteEditor; }
  [[nodiscard]] QComboBox* namespaceCombo() const noexcept { return m_namespaceCombo; }
  [[nodiscard]] QWidget* listBar() const noexcept { return m_listBar; }
  [[nodiscard]] QWidget* editorBar() const noexcept { return m_editorBar; }
  [[nodiscard]] core::git::GitNotesService* notesService() const noexcept { return m_service; }

 private:
  void setupUi();
  [[nodiscard]] QString currentNamespace() const;
  void setStatusText(const QString& text, bool isError = false);

  core::git::GitNotesService* m_service = nullptr;
  QString m_repoRoot;
  uint64_t m_generation = 1;
  bool m_refreshScheduled = false;
  bool m_refsInFlight = false;
  bool m_listInFlight = false;

  QWidget* m_listBar = nullptr;
  QWidget* m_editorBar = nullptr;
  QComboBox* m_namespaceCombo = nullptr;
  QLineEdit* m_commitEdit = nullptr;
  QLineEdit* m_remoteEdit = nullptr;
  QPushButton* m_refreshBtn = nullptr;
  QPushButton* m_addSaveBtn = nullptr;
  QPushButton* m_appendBtn = nullptr;
  QPushButton* m_copyBtn = nullptr;
  QPushButton* m_removeBtn = nullptr;
  QPushButton* m_pruneBtn = nullptr;
  QPushButton* m_fetchBtn = nullptr;
  QPushButton* m_pushBtn = nullptr;
  QLabel* m_statusLabel = nullptr;
  QTableWidget* m_notesTable = nullptr;
  QPlainTextEdit* m_noteEditor = nullptr;
};

}  // namespace gridlock::ui
