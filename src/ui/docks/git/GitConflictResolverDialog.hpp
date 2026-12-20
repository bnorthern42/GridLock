/**
 * @file GitConflictResolverDialog.hpp
 * @brief Interactive merge conflict navigation, per-hunk/per-file resolution, and staging dialog.
 */

#pragma once

#include "../../../core/git/GitConflictResolver.hpp"

#include <QDialog>
#include <QPointer>
#include <QString>
#include <QVector>

#include <cstdint>

class QLabel;
class QPlainTextEdit;
class QProcess;
class QPushButton;

namespace gridlock::ui {

class GitDiffHighlighter;

/**
 * @class GitConflictResolverDialog
 * @brief Displays merge conflict markers with themed syntax coloring, Previous/Next navigation,
 *        Accept Ours / Theirs / Both (per-hunk and per-file), Open in Editor, and Mark Resolved & Stage.
 */
class GitConflictResolverDialog final : public QDialog {
  Q_OBJECT

 public:
  explicit GitConflictResolverDialog(const QString& repoRoot,
                                     const QString& relativeFilePath,
                                     QWidget* parent = nullptr);
  ~GitConflictResolverDialog() override;

  void reloadFromDisk();
  void reloadStyle();

  [[nodiscard]] int conflictCount() const noexcept { return static_cast<int>(m_conflicts.size()); }
  [[nodiscard]] int activeConflictIndex() const noexcept { return m_currentIndex; }
  [[nodiscard]] QPlainTextEdit* editorView() const noexcept { return m_editorView; }

  void applyChoiceToCurrent(core::git::ConflictChoice choice);
  void applyChoiceToAll(core::git::ConflictChoice choice);

 signals:
  void openFileRequested(const QString& absFilePath);
  void fileResolvedAndStaged(const QString& relativeFilePath);

 private:
  void refreshConflictState();
  void navigateConflict(int delta);
  void scrollToConflict(int index);
  void updateActiveConflictHighlight();
  void setStatusMessage(const QString& text, bool isError = false);
  void updateDynamicLabelColors();
  void onMarkResolvedAndStage();

  QString m_repoRoot;
  QString m_relPath;
  QString m_absPath;
  QVector<core::git::GitConflictBlock> m_conflicts;
  int m_currentIndex = -1;
  uint64_t m_stageGeneration = 1;
  bool m_statusIsError = false;

  QLabel* m_fileLabel = nullptr;
  QLabel* m_counterLabel = nullptr;
  QLabel* m_statusLabel = nullptr;
  QPlainTextEdit* m_editorView = nullptr;
  GitDiffHighlighter* m_highlighter = nullptr;

  QPushButton* m_prevBtn = nullptr;
  QPushButton* m_nextBtn = nullptr;
  QPushButton* m_oursBtn = nullptr;
  QPushButton* m_theirsBtn = nullptr;
  QPushButton* m_bothBtn = nullptr;
  QPushButton* m_allOursBtn = nullptr;
  QPushButton* m_allTheirsBtn = nullptr;
  QPushButton* m_allBothBtn = nullptr;
  QPushButton* m_openEditorBtn = nullptr;
  QPushButton* m_reloadBtn = nullptr;
  QPushButton* m_stageBtn = nullptr;
  QPointer<QProcess> m_stageProc;
};

}  // namespace gridlock::ui
