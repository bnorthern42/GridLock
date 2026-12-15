/**
 * @file LspDiagnosticHoverCard.hpp
 * @brief Non-activating diagnostic hint & hover card with clickable `Quick Fix...` and `Refactor...` actions.
 */

#pragma once

#include <QFrame>
#include <QPoint>
#include <QString>
#include <QVector>

#include <optional>

#include "../../../core/lsp/ClangdLspClient.hpp"

class QLabel;
class QPaintEvent;
class QToolButton;

namespace gridlock::ui {

/**
 * @class LspDiagnosticHoverCard
 * @brief Theme-aware floating diagnostic hover card offering direct `Quick Fix...` and `Refactor...` triggers.
 */
class LspDiagnosticHoverCard : public QFrame {
  Q_OBJECT

 public:
  explicit LspDiagnosticHoverCard(QWidget* parent = nullptr);
  ~LspDiagnosticHoverCard() override = default;

  /// @brief Populates and shows the hover card for `diagnostics` overlapping `lineOneBased` / `range`.
  void showForDiagnostics(const QString& filePath,
                          int lineOneBased,
                          const core::LspRange& range,
                          const QVector<core::LspDiagnostic>& diagnostics,
                          const QPoint& globalAnchor);

  /// @brief Re-applies active workstation palette colors and vector button icons.
  void reloadStyle();

  /// @brief Updates `Quick Fix...` and `Refactor...` enabled states when known (`std::nullopt` = unknown/enabled).
  void updateActionAvailability(std::optional<int> quickFixCount,
                                std::optional<int> refactorCount);

  [[nodiscard]] QToolButton* quickFixButton() const noexcept { return m_quickFixButton; }
  [[nodiscard]] QToolButton* refactorButton() const noexcept { return m_refactorButton; }
  [[nodiscard]] const QString& filePath() const noexcept { return m_filePath; }
  [[nodiscard]] int diagnosticLine() const noexcept { return m_lineOneBased; }
  [[nodiscard]] const core::LspRange& targetRange() const noexcept { return m_targetRange; }
  [[nodiscard]] const QVector<core::LspDiagnostic>& diagnostics() const noexcept {
    return m_diagnostics;
  }

 signals:
  void quickFixRequested(const QString& filePath,
                         int lineOneBased,
                         const gridlock::core::LspRange& range,
                         const QVector<gridlock::core::LspDiagnostic>& diagnostics,
                         const QPoint& anchorGlobalPos);

  void refactorRequested(const QString& filePath,
                         int lineOneBased,
                         const gridlock::core::LspRange& range,
                         const QVector<gridlock::core::LspDiagnostic>& diagnostics,
                         const QPoint& anchorGlobalPos);

 protected:
  void paintEvent(QPaintEvent* event) override;

 private:
  void onQuickFixClicked();
  void onRefactorClicked();

  QString m_filePath;
  QVector<core::LspDiagnostic> m_diagnostics;
  QLabel* m_severityLabel = nullptr;
  QLabel* m_messageLabel = nullptr;
  QToolButton* m_quickFixButton = nullptr;
  QToolButton* m_refactorButton = nullptr;
  core::LspRange m_targetRange{};
  int m_lineOneBased = 1;
  int m_primarySeverity = 1;
};

}  // namespace gridlock::ui
