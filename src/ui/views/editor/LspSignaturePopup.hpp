/**
 * @file LspSignaturePopup.hpp
 * @brief Floating LSP `textDocument/signatureHelp` overload and active-parameter assistance popup.
 */

#pragma once

#include <QFrame>
#include <QPoint>
#include <QRect>

#include "../../../core/lsp/LspSignatureHelpTypes.hpp"

class QLabel;
class QToolButton;
class QWidget;

namespace gridlock::ui {

/**
 * @class LspSignaturePopup
 * @brief Non-focus-stealing tooltip popup anchored above the opening `(` / `<` call site,
 *        highlighting the active parameter in bold accent color with `▲ 1/N ▼` overload switching.
 */
class LspSignaturePopup : public QFrame {
  Q_OBJECT

 public:
  explicit LspSignaturePopup(QWidget* parent = nullptr);
  ~LspSignaturePopup() override = default;

  /// @brief Populates `help` and selects `help.clampedActiveSignature()`.
  void setSignatureHelp(const core::LspSignatureHelp& help);

  /// @brief Updates the active parameter index locally (e.g., on comma count change) without waiting for LSP.
  void setActiveParameterIndex(int paramIndex);

  /// @brief Cycles `activeSignature` by `delta` (`-1` = previous overload, `+1` = next overload).
  void cycleOverload(int delta);

  /// @brief Returns the number of overloads currently loaded.
  [[nodiscard]] int overloadCount() const noexcept {
    return static_cast<int>(m_help.signatures.size());
  }

  /// @brief Returns the 0-based index of the currently displayed overload.
  [[nodiscard]] int activeSignatureIndex() const noexcept { return m_activeSignature; }

  /// @brief Returns the 0-based index of the currently highlighted parameter.
  [[nodiscard]] int activeParameterIndex() const noexcept { return m_activeParameter; }

  /// @brief Returns the active `LspSignatureHelp` snapshot (with current `activeSignature` / `activeParameter`).
  [[nodiscard]] core::LspSignatureHelp signatureHelp() const;

  /// @brief Returns the rich HTML string rendered for the active signature (used by tests).
  [[nodiscard]] QString renderedSignatureHtml() const;

  /// @brief Anchors the popup just above `globalAnchorTopLeft` (flipping below or avoiding `avoidGlobalRect`).
  void positionNearAnchor(const QPoint& globalAnchorTopLeft,
                          int lineHeightPx,
                          const QRect& avoidGlobalRect = {});

  /// @brief Re-applies active workstation theme colors and typography.
  void reloadStyle();

 signals:
  void activeOverloadChanged(int newActiveSignature);

 private:
  void refreshDisplay();

  core::LspSignatureHelp m_help;
  int m_activeSignature = 0;
  int m_activeParameter = 0;
  bool m_hasLocalParamOverride = false;

  QWidget* m_overloadBar = nullptr;
  QToolButton* m_prevBtn = nullptr;
  QToolButton* m_nextBtn = nullptr;
  QLabel* m_overloadCountLabel = nullptr;
  QLabel* m_signatureLabel = nullptr;
  QLabel* m_docLabel = nullptr;
};

}  // namespace gridlock::ui
