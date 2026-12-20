/**
 * @file GitCommitInspectorWidget.hpp
 * @brief Split commit inspector with summary bar, Info metadata toggle, changed-files list,
 *        and dual line-number gutter diff viewer.
 */

#pragma once

#include "../../widgets/IDetachablePane.hpp"

#include <QPlainTextEdit>
#include <QPointer>
#include <QString>
#include <QVector>
#include <QWidget>

#include <cstdint>

class QFrame;
class QLabel;
class QListWidget;
class QPoint;
class QProcess;
class QPushButton;
class QSpinBox;
class QToolButton;

namespace gridlock::ui {

class GitDiffHighlighter;

/** @brief Changed file entry parsed from `git diff-tree --name-status`. */
struct GitCommitFileChange {
  QChar status = QLatin1Char('M');
  QString path;
  QString oldPath;
};

/**
 * @class GitDiffCodeView
 * @brief Read-only unified diff viewer with dual old/new line-number gutters and colored
 *        hunk, added, and removed line bands.
 */
class GitDiffCodeView final : public QPlainTextEdit {
  Q_OBJECT

 public:
  explicit GitDiffCodeView(QWidget* parent = nullptr);
  ~GitDiffCodeView() override = default;

  void setUnifiedDiff(const QString& diffText);
  void setSoftWrapEnabled(bool enabled);
  void setShowWhitespace(bool enabled);
  void reloadStyle();

  [[nodiscard]] int gutterWidth() const;
  void paintGutterEvent(QPaintEvent* event);

 protected:
  void resizeEvent(QResizeEvent* event) override;

 private:
  struct DiffLineNumbers {
    int oldLine = 0;
    int newLine = 0;
    QChar kind = QLatin1Char(' ');  // '@', '+', '-', ' ', 'h' (file header)
  };

  void updateGutterWidth();
  void updateGutterRegion(const QRect& rect, int dy);
  void applyDiffHighlighting();

  QWidget* m_gutter = nullptr;
  GitDiffHighlighter* m_highlighter = nullptr;
  QVector<DiffLineNumbers> m_lineNumbers;
};

/**
 * @class GitCommitInspectorWidget
 * @brief Bottom-pane split commit inspector: summary bar + Info metadata toggle, left changed-files
 *        list with colored M/A/D/R badges, and right dual-gutter diff viewer with toolbar toggles.
 */
class GitCommitInspectorWidget final : public QWidget, public IDetachablePane {
  Q_OBJECT

 public:
  explicit GitCommitInspectorWidget(QWidget* parent = nullptr);
  ~GitCommitInspectorWidget() override;

  // --- IDetachablePane contract ---
  [[nodiscard]] QString paneId() const override { return QStringLiteral("git.inspector"); }
  [[nodiscard]] QString paneTitle() const override { return tr("Commit Diff Inspector"); }
  [[nodiscard]] QSize preferredFloatingSize() const override { return QSize(860, 560); }
  void onThemeChanged() override { reloadStyle(); }

  void clear();
  void inspectCommit(const QString& repoRoot,
                     const QString& fullSha,
                     const QString& shortSha,
                     const QString& subject);
  void reloadStyle();

  [[nodiscard]] QFrame* summaryBar() const noexcept { return m_summaryBar; }
  [[nodiscard]] QToolButton* popOutButton() const noexcept { return m_popOutBtn; }
  [[nodiscard]] QLabel* summaryLabel() const noexcept { return m_summaryLabel; }
  [[nodiscard]] QPushButton* infoToggleButton() const noexcept { return m_infoToggleBtn; }
  [[nodiscard]] QPlainTextEdit* metadataPane() const noexcept { return m_metadataPane; }
  [[nodiscard]] QListWidget* filesList() const noexcept { return m_filesList; }
  [[nodiscard]] GitDiffCodeView* diffView() const noexcept { return m_diffView; }

  /** @brief Pure parser for `git diff-tree --no-commit-id --name-status -r --root <sha>`. */
  [[nodiscard]] static QVector<GitCommitFileChange> parseNameStatusOutput(
      const QString& stdoutText);

 signals:
  void openFileRequested(const QString& absFilePath);
  void moveMenuRequested(const QPoint& globalPos);

 private:
  void fetchCommitMetadata();
  void fetchChangedFiles();
  void fetchDiffForFile(const QString& filePath);
  void cancelAllProcesses();
  void openChangedFileAtRow(int row);
  void showFilesContextMenu(const QPoint& pos);
  [[nodiscard]] QString resolveWorkingTreeFilePath(int row, bool* isDeletedOut = nullptr) const;

  QString m_repoRoot;
  QString m_currentSha;
  QString m_selectedFile;
  uint64_t m_generation = 1;
  QPointer<QProcess> m_metaProc;
  QPointer<QProcess> m_filesProc;
  QPointer<QProcess> m_diffProc;
  QVector<GitCommitFileChange> m_changes;

  QFrame* m_summaryBar = nullptr;
  QToolButton* m_popOutBtn = nullptr;
  QLabel* m_summaryLabel = nullptr;
  QPushButton* m_infoToggleBtn = nullptr;
  QPlainTextEdit* m_metadataPane = nullptr;
  QLabel* m_changesCountLabel = nullptr;
  QListWidget* m_filesList = nullptr;
  QSpinBox* m_contextSpin = nullptr;
  QPushButton* m_wrapBtn = nullptr;
  QPushButton* m_wsBtn = nullptr;
  GitDiffCodeView* m_diffView = nullptr;
};

}  // namespace gridlock::ui
