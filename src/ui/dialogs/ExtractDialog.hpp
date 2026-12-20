/**
 * @file ExtractDialog.hpp
 * @brief Compact themed modal dialog for ExtractRefactorEngine with live C/C++ identifier
 *        validation, inferred signature preview, and placement selection.
 */

#pragma once

#include "../../core/refactor/ExtractRefactorEngine.hpp"

#include <QDialog>
#include <QString>

class QComboBox;
class QDialogButtonBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;

namespace gridlock::ui {

/**
 * @class ExtractDialog
 * @brief Modal dialog prompting for an extracted function/method name and placement while
 *        validating C/C++ identifier rules and rendering a live monospace signature preview.
 */
class ExtractDialog final : public QDialog {
  Q_OBJECT

 public:
  explicit ExtractDialog(const core::refactor::ExtractAnalysis& analysis,
                         const QString& initialName = QStringLiteral("extracted"),
                         core::refactor::ExtractPlacement initialPlacement =
                             core::refactor::ExtractPlacement::Auto,
                         QWidget* parent = nullptr);
  ~ExtractDialog() override = default;

  /**
   * @brief Validates @p candidate against C/C++ identifier rules and reserved keywords.
   * @return Empty QString when valid, otherwise a user-facing validation error message.
   */
  [[nodiscard]] static QString validateIdentifier(const QString& candidate);

  [[nodiscard]] QString functionName() const;
  [[nodiscard]] core::refactor::ExtractPlacement placement() const;
  [[nodiscard]] core::refactor::ExtractOptions extractOptions() const;
  [[nodiscard]] QString signaturePreviewText() const;
  [[nodiscard]] QString validationErrorText() const;
  [[nodiscard]] bool isNameValid() const noexcept { return m_isValid; }

  [[nodiscard]] QLineEdit* nameEdit() const noexcept { return m_nameEdit; }
  [[nodiscard]] QComboBox* placementCombo() const noexcept { return m_placementCombo; }
  [[nodiscard]] QPlainTextEdit* previewEdit() const noexcept { return m_previewEdit; }
  [[nodiscard]] QLabel* errorLabel() const noexcept { return m_errorLabel; }
  [[nodiscard]] QPushButton* acceptButton() const noexcept { return m_acceptButton; }
  [[nodiscard]] QPushButton* cancelButton() const noexcept { return m_cancelButton; }

  Q_INVOKABLE void reloadStyle();

 private:
  void refreshValidationAndPreview();
  [[nodiscard]] QString formatSignaturePreview(const QString& name) const;

  core::refactor::ExtractAnalysis m_analysis;
  bool m_isValid = false;

  QLabel* m_titleLabel = nullptr;
  QLabel* m_summaryLabel = nullptr;
  QLabel* m_nameLabel = nullptr;
  QLineEdit* m_nameEdit = nullptr;
  QLabel* m_errorLabel = nullptr;
  QLabel* m_placementLabel = nullptr;
  QComboBox* m_placementCombo = nullptr;
  QLabel* m_previewLabel = nullptr;
  QPlainTextEdit* m_previewEdit = nullptr;
  QDialogButtonBox* m_buttonBox = nullptr;
  QPushButton* m_acceptButton = nullptr;
  QPushButton* m_cancelButton = nullptr;
};

}  // namespace gridlock::ui
