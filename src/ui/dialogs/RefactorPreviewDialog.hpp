/**
 * @file RefactorPreviewDialog.hpp
 * @brief Lightweight modal preview dialog displaying affected files, diagnostics, and a themed
 *        before/after diff for multi-edit or confirmation-required RefactorPlans.
 */

#pragma once

#include "../../core/refactor/RefactorTypes.hpp"
#include "../../core/refactor/RefactorValidator.hpp"

#include <QDialog>
#include <QString>
#include <QVector>

class QDialogButtonBox;
class QFrame;
class QLabel;
class QListWidget;
class QPushButton;
class QSplitter;
class QTextEdit;

namespace gridlock::ui {

/**
 * @class RefactorPreviewDialog
 * @brief Modal confirmation dialog for inspecting and approving a RefactorPlan before execution.
 */
class RefactorPreviewDialog final : public QDialog {
  Q_OBJECT

 public:
  explicit RefactorPreviewDialog(
      const core::refactor::RefactorPlan& plan,
      const core::refactor::RefactorValidator::SnapshotLookup& snapshotLookup,
      QWidget* parent = nullptr);
  ~RefactorPreviewDialog() override = default;

  [[nodiscard]] int affectedFileCount() const noexcept;
  [[nodiscard]] QString diffPreviewText() const;
  [[nodiscard]] QString diffPreviewHtml() const;
  [[nodiscard]] bool hasDiagnosticsWarning() const noexcept { return !m_diagnostics.isEmpty(); }
  [[nodiscard]] QPushButton* applyButton() const noexcept { return m_applyButton; }
  [[nodiscard]] QPushButton* cancelButton() const noexcept { return m_cancelButton; }

  Q_INVOKABLE void reloadStyle();

 private:
  struct FileDiffPreview {
    QString displayPath;
    QString fullPath;
    int editCount = 0;
    QString unifiedDiffText;
  };

  void buildDiffPreviews(const core::refactor::RefactorPlan& plan,
                         const core::refactor::RefactorValidator::SnapshotLookup& snapshotLookup);
  void renderSelectedDiff(int row);

  QString m_planTitle;
  QString m_planDescription;
  QStringList m_diagnostics;
  QVector<FileDiffPreview> m_previews;

  QLabel* m_titleLabel = nullptr;
  QLabel* m_descLabel = nullptr;
  QLabel* m_summaryBadge = nullptr;
  QFrame* m_warningBanner = nullptr;
  QLabel* m_warningLabel = nullptr;
  QSplitter* m_splitter = nullptr;
  QListWidget* m_filesList = nullptr;
  QTextEdit* m_diffView = nullptr;
  QDialogButtonBox* m_buttonBox = nullptr;
  QPushButton* m_applyButton = nullptr;
  QPushButton* m_cancelButton = nullptr;
};

}  // namespace gridlock::ui
