/**
 * @file GitGutterPopovers.hpp
 * @brief Rounded-corner floating popovers for Git Blame commit details and Git Diff hunk revert.
 */

#pragma once

#include <QFrame>
#include <QPoint>
#include <QString>

#include "../../../core/git/GitGutterWorker.hpp"

class QLabel;
class QPlainTextEdit;
class QPushButton;

namespace gridlock::core::git {
class GitNotesService;
}

namespace gridlock::ui {

class GitBlameCommitCard : public QFrame {
  Q_OBJECT
 public:
  explicit GitBlameCommitCard(QWidget* parent = nullptr);

  void showCommit(const core::git::GitBlameLine& info, const QPoint& globalPos,
                  const QString& repoRoot = QString());

  /** @brief Shows or hides the subtle commit note indicator badge with a tooltip preview. */
  void setCommitNotePreview(const QString& noteText);

  [[nodiscard]] QPushButton* noteBadgeButton() const noexcept { return m_noteBadgeBtn; }

 signals:
  /** @brief Emitted when the user clicks the note indicator badge to open it in the Notes tab. */
  void openCommitNoteRequested(const QString& commitHash);

 protected:
  void paintEvent(QPaintEvent* event) override;

 private:
  QLabel* m_hashLabel = nullptr;
  QLabel* m_authorLabel = nullptr;
  QLabel* m_summaryLabel = nullptr;
  QPushButton* m_noteBadgeBtn = nullptr;
  QPushButton* m_copyBtn = nullptr;
  core::git::GitNotesService* m_notesService = nullptr;
  QString m_fullHash;
};

class GitHunkPopover : public QFrame {
  Q_OBJECT
 public:
  explicit GitHunkPopover(QWidget* parent = nullptr);

  void showHunk(const core::git::GitDiffHunk& hunk, const QPoint& globalPos);

 signals:
  void revertRequested(const gridlock::core::git::GitDiffHunk& hunk);

 protected:
  void paintEvent(QPaintEvent* event) override;

 private:
  QLabel* m_titleLabel = nullptr;
  QPlainTextEdit* m_oldLinesView = nullptr;
  QPushButton* m_revertBtn = nullptr;
  QPushButton* m_copyBtn = nullptr;
  core::git::GitDiffHunk m_hunk;
};

}  // namespace gridlock::ui
