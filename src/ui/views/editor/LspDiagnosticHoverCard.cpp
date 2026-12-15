/**
 * @file LspDiagnosticHoverCard.cpp
 * @brief Implementation of `LspDiagnosticHoverCard`.
 */

#include "LspDiagnosticHoverCard.hpp"

#include "QtAwesome.h"

#include "../../../core/managers/ThemeManager.hpp"

#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QScreen>
#include <QStringList>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

LspDiagnosticHoverCard::LspDiagnosticHoverCard(QWidget* parent) : QFrame(parent) {
  setObjectName(QStringLiteral("lspDiagnosticHoverCard"));
  setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
  setAttribute(Qt::WA_ShowWithoutActivating, true);
  setFocusPolicy(Qt::NoFocus);

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(10, 8, 10, 8);
  root->setSpacing(6);

  auto* headerRow = new QHBoxLayout();
  headerRow->setContentsMargins(0, 0, 0, 0);
  headerRow->setSpacing(6);

  m_severityLabel = new QLabel(this);
  m_severityLabel->setObjectName(QStringLiteral("diagHoverSeverityLabel"));
  headerRow->addWidget(m_severityLabel, 0);
  headerRow->addStretch(1);
  root->addLayout(headerRow);

  m_messageLabel = new QLabel(this);
  m_messageLabel->setObjectName(QStringLiteral("diagHoverMessageLabel"));
  m_messageLabel->setWordWrap(true);
  m_messageLabel->setTextFormat(Qt::PlainText);
  m_messageLabel->setMaximumWidth(440);
  root->addWidget(m_messageLabel);

  auto* actionRow = new QHBoxLayout();
  actionRow->setContentsMargins(0, 2, 0, 0);
  actionRow->setSpacing(6);

  m_quickFixButton = new QToolButton(this);
  m_quickFixButton->setObjectName(QStringLiteral("diagHoverQuickFixBtn"));
  m_quickFixButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  m_quickFixButton->setIconSize(QSize(13, 13));
  m_quickFixButton->setText(tr("Quick Fix..."));
  m_quickFixButton->setCursor(Qt::PointingHandCursor);
  m_quickFixButton->setFocusPolicy(Qt::NoFocus);

  m_refactorButton = new QToolButton(this);
  m_refactorButton->setObjectName(QStringLiteral("diagHoverRefactorBtn"));
  m_refactorButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  m_refactorButton->setIconSize(QSize(13, 13));
  m_refactorButton->setText(tr("Refactor..."));
  m_refactorButton->setCursor(Qt::PointingHandCursor);
  m_refactorButton->setFocusPolicy(Qt::NoFocus);

  actionRow->addWidget(m_quickFixButton, 0);
  actionRow->addWidget(m_refactorButton, 0);
  actionRow->addStretch(1);
  root->addLayout(actionRow);

  connect(m_quickFixButton, &QToolButton::clicked, this, &LspDiagnosticHoverCard::onQuickFixClicked);
  connect(m_refactorButton, &QToolButton::clicked, this, &LspDiagnosticHoverCard::onRefactorClicked);

  reloadStyle();
  connect(&core::ThemeManager::instance(), &core::ThemeManager::themeModeChanged,
          this, [this](bool) { reloadStyle(); });
}

void LspDiagnosticHoverCard::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QString sevColor = (m_primarySeverity == 1)   ? pal.errorHex
                           : (m_primarySeverity == 2) ? pal.warningHex
                                                      : pal.accentHex;
  const QColor btnHover = pal.isDark ? QColor(pal.accentHex).darker(175)
                                     : QColor(pal.accentHex).lighter(175);

  setStyleSheet(QStringLiteral(
      "#lspDiagnosticHoverCard { background: %1; border: 1px solid %2; border-radius: 6px; }\n"
      "#diagHoverSeverityLabel { color: %3; font-weight: 700; font-size: 8.5pt; }\n"
      "#diagHoverMessageLabel { color: %4; font-size: 9.5pt; background: transparent; }\n"
      "QToolButton#diagHoverQuickFixBtn, QToolButton#diagHoverRefactorBtn {"
      "  background: %5; color: %4; border: 1px solid %6; border-radius: 4px;"
      "  padding: 3px 8px; font-size: 9pt; font-weight: 600;"
      "}\n"
      "QToolButton#diagHoverQuickFixBtn:hover, QToolButton#diagHoverRefactorBtn:hover {"
      "  background: %7; border-color: %8;"
      "}\n")
                    .arg(pal.surfaceHex, sevColor, sevColor, pal.textHex, pal.headerHex,
                         pal.borderHex, btnHover.name(), pal.accentHex));

  if (m_quickFixButton) {
    m_quickFixButton->setIcon(
        core::ThemeManager::faIcon(fa::fa_solid, fa::fa_lightbulb, QColor(pal.warningHex)));
  }
  if (m_refactorButton) {
    m_refactorButton->setIcon(
        core::ThemeManager::faIcon(fa::fa_solid, fa::fa_screwdriver_wrench, QColor(pal.accentHex)));
  }
}

void LspDiagnosticHoverCard::showForDiagnostics(const QString& filePath,
                                                int lineOneBased,
                                                const core::LspRange& range,
                                                const QVector<core::LspDiagnostic>& diagnostics,
                                                const QPoint& globalAnchor) {
  if (diagnostics.isEmpty()) {
    hide();
    return;
  }

  m_filePath = filePath;
  m_lineOneBased = (std::max)(1, lineOneBased);
  m_targetRange = range;
  m_diagnostics = diagnostics;

  int minSev = 4;
  QStringList lines;
  lines.reserve(diagnostics.size());
  for (const auto& d : diagnostics) {
    if (d.severity > 0) minSev = (std::min)(minSev, d.severity);
    const QString trimmed = d.message.trimmed();
    if (!trimmed.isEmpty() && !lines.contains(trimmed)) {
      lines.append(trimmed);
    }
  }
  m_primarySeverity = std::clamp(minSev, 1, 4);

  const QString sevName = (m_primarySeverity == 1)   ? tr("ERROR")
                          : (m_primarySeverity == 2) ? tr("WARNING")
                          : (m_primarySeverity == 3) ? tr("INFO")
                                                     : tr("HINT");
  m_severityLabel->setText(tr("%1  •  Line %2").arg(sevName).arg(m_lineOneBased));
  m_messageLabel->setText(lines.join(QLatin1Char('\n')));
  reloadStyle();
  adjustSize();

  QPoint pos = globalAnchor + QPoint(8, 12);
  if (QScreen* screen = QGuiApplication::screenAt(globalAnchor)) {
    const QRect avail = screen->availableGeometry();
    if (pos.x() + width() > avail.right() - 6) {
      pos.setX((std::max)(avail.left() + 6, avail.right() - width() - 6));
    }
    if (pos.y() + height() > avail.bottom() - 6) {
      pos.setY((std::max)(avail.top() + 6, globalAnchor.y() - height() - 8));
    }
  }
  move(pos);
  show();
  raise();
}

void LspDiagnosticHoverCard::onQuickFixClicked() {
  const QString capturedFile = m_filePath;
  const int capturedLine = m_lineOneBased;
  const core::LspRange capturedRange = m_targetRange;
  const QVector<core::LspDiagnostic> capturedDiags = m_diagnostics;
  const QPoint anchorPos = m_quickFixButton
                               ? m_quickFixButton->mapToGlobal(QPoint(0, m_quickFixButton->height() + 4))
                               : mapToGlobal(QPoint(0, height() + 4));
  emit quickFixRequested(capturedFile, capturedLine, capturedRange, capturedDiags, anchorPos);
  QTimer::singleShot(0, this, &QWidget::hide);
}

void LspDiagnosticHoverCard::onRefactorClicked() {
  const QString capturedFile = m_filePath;
  const int capturedLine = m_lineOneBased;
  const core::LspRange capturedRange = m_targetRange;
  const QVector<core::LspDiagnostic> capturedDiags = m_diagnostics;
  const QPoint anchorPos = m_refactorButton
                               ? m_refactorButton->mapToGlobal(QPoint(0, m_refactorButton->height() + 4))
                               : mapToGlobal(QPoint(0, height() + 4));
  emit refactorRequested(capturedFile, capturedLine, capturedRange, capturedDiags, anchorPos);
  QTimer::singleShot(0, this, &QWidget::hide);
}

}  // namespace gridlock::ui
