/**
 * @file LspSignaturePopup.cpp
 * @brief Implementation of `LspSignaturePopup`.
 */

#include "LspSignaturePopup.hpp"

#include "QtAwesome.h"

#include "../../../core/managers/ThemeManager.hpp"

#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QScreen>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

LspSignaturePopup::LspSignaturePopup(QWidget* parent) : QFrame(parent) {
  setObjectName(QStringLiteral("lspSignaturePopup"));
  setWindowFlags(Qt::ToolTip | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
  setAttribute(Qt::WA_ShowWithoutActivating, true);
  setFocusPolicy(Qt::NoFocus);

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(8, 6, 8, 6);
  root->setSpacing(4);

  auto* topRow = new QHBoxLayout();
  topRow->setContentsMargins(0, 0, 0, 0);
  topRow->setSpacing(6);

  m_overloadBar = new QWidget(this);
  m_overloadBar->setObjectName(QStringLiteral("lspSignatureOverloadBar"));
  auto* ovLayout = new QHBoxLayout(m_overloadBar);
  ovLayout->setContentsMargins(0, 0, 0, 0);
  ovLayout->setSpacing(2);

  const int navBtnPx = (std::max)(18, QFontMetrics(core::ThemeManager::uiFont()).height() + 4);
  m_prevBtn = new QToolButton(m_overloadBar);
  m_prevBtn->setObjectName(QStringLiteral("lspSigPrevBtn"));
  m_prevBtn->setAutoRaise(true);
  m_prevBtn->setFocusPolicy(Qt::NoFocus);
  m_prevBtn->setFixedSize(navBtnPx, navBtnPx);
  m_prevBtn->setToolTip(tr("Previous Overload (Alt+Up)"));
  m_prevBtn->setAccessibleName(tr("Previous Overload"));
  connect(m_prevBtn, &QToolButton::clicked, this, [this]() { cycleOverload(-1); });

  m_overloadCountLabel = new QLabel(m_overloadBar);
  m_overloadCountLabel->setObjectName(QStringLiteral("lspSigOverloadCount"));
  m_overloadCountLabel->setAlignment(Qt::AlignCenter);

  m_nextBtn = new QToolButton(m_overloadBar);
  m_nextBtn->setObjectName(QStringLiteral("lspSigNextBtn"));
  m_nextBtn->setAutoRaise(true);
  m_nextBtn->setFocusPolicy(Qt::NoFocus);
  m_nextBtn->setFixedSize(navBtnPx, navBtnPx);
  m_nextBtn->setToolTip(tr("Next Overload (Alt+Down)"));
  m_nextBtn->setAccessibleName(tr("Next Overload"));
  connect(m_nextBtn, &QToolButton::clicked, this, [this]() { cycleOverload(+1); });

  ovLayout->addWidget(m_prevBtn);
  ovLayout->addWidget(m_overloadCountLabel);
  ovLayout->addWidget(m_nextBtn);
  topRow->addWidget(m_overloadBar, 0, Qt::AlignTop);

  m_signatureLabel = new QLabel(this);
  m_signatureLabel->setObjectName(QStringLiteral("lspSignatureLabel"));
  m_signatureLabel->setTextFormat(Qt::RichText);
  m_signatureLabel->setWordWrap(true);
  m_signatureLabel->setMaximumWidth(540);
  topRow->addWidget(m_signatureLabel, 1);
  root->addLayout(topRow);

  m_docLabel = new QLabel(this);
  m_docLabel->setObjectName(QStringLiteral("lspSignatureDoc"));
  m_docLabel->setTextFormat(Qt::PlainText);
  m_docLabel->setWordWrap(true);
  m_docLabel->setMaximumWidth(560);
  m_docLabel->setVisible(false);
  root->addWidget(m_docLabel);

  reloadStyle();
  connect(&core::ThemeManager::instance(), &core::ThemeManager::themeModeChanged,
          this, [this](bool) {
            reloadStyle();
            refreshDisplay();
          });
}

void LspSignaturePopup::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QFont uiF = core::ThemeManager::uiFont();
  const qreal baseUiPt = uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.0;
  const QString uiPtStr = QString::number((std::max)(8.0, baseUiPt), 'f', 1);
  const QString countPtStr = QString::number((std::max)(8.0, baseUiPt - 0.5), 'f', 1);
  const int navBtnPx = (std::max)(18, QFontMetrics(uiF).height() + 4);
  setStyleSheet(QStringLiteral(
      "#lspSignaturePopup { background: %1; border: 1px solid %2; border-radius: 6px; }\n"
      "#lspSignatureLabel { color: %3; background: transparent; }\n"
      "#lspSigOverloadCount { color: %4; font-size: %6pt; padding: 0px 2px; }\n"
      "#lspSignatureDoc { color: %4; border-top: 1px solid %5; padding-top: 4px; font-size: %7pt; }\n")
                    .arg(pal.canvasHex, pal.accentHex, pal.textHex, pal.mutedTextHex, pal.borderHex,
                         countPtStr, uiPtStr));

  if (m_signatureLabel) {
    QFont codeF = core::ThemeManager::codeFont();
    if (codeF.pointSizeF() > 0.0) codeF.setPointSizeF((std::max)(8.5, codeF.pointSizeF() - 0.5));
    m_signatureLabel->setFont(codeF);
  }
  if (m_docLabel) m_docLabel->setFont(uiF);
  if (m_prevBtn) {
    m_prevBtn->setFixedSize(navBtnPx, navBtnPx);
    m_prevBtn->setIcon(core::ThemeManager::faIcon(fa::fa_solid, fa::fa_chevron_up, QColor(pal.textHex)));
  }
  if (m_nextBtn) {
    m_nextBtn->setFixedSize(navBtnPx, navBtnPx);
    m_nextBtn->setIcon(core::ThemeManager::faIcon(fa::fa_solid, fa::fa_chevron_down, QColor(pal.textHex)));
  }
}

void LspSignaturePopup::setSignatureHelp(const core::LspSignatureHelp& help) {
  m_help = help;
  m_hasLocalParamOverride = false;
  if (m_help.signatures.isEmpty()) {
    m_activeSignature = 0;
    m_activeParameter = 0;
    hide();
    return;
  }
  m_activeSignature = m_help.clampedActiveSignature();
  m_activeParameter = m_help.effectiveActiveParameter(m_activeSignature);
  refreshDisplay();
}

void LspSignaturePopup::setActiveParameterIndex(int paramIndex) {
  if (m_help.signatures.isEmpty()) return;
  m_hasLocalParamOverride = true;
  const auto& sig = m_help.signatures.at(m_activeSignature);
  m_activeParameter = sig.parameters.isEmpty()
                          ? (std::max)(0, paramIndex)
                          : std::clamp(paramIndex, 0, static_cast<int>(sig.parameters.size()) - 1);
  refreshDisplay();
}

void LspSignaturePopup::cycleOverload(int delta) {
  const int count = overloadCount();
  if (count <= 1) return;
  m_activeSignature = (m_activeSignature + delta % count + count) % count;
  if (!m_hasLocalParamOverride) {
    m_activeParameter = m_help.effectiveActiveParameter(m_activeSignature);
  } else {
    const auto& sig = m_help.signatures.at(m_activeSignature);
    if (!sig.parameters.isEmpty()) {
      m_activeParameter = std::clamp(m_activeParameter, 0, static_cast<int>(sig.parameters.size()) - 1);
    }
  }
  refreshDisplay();
  emit activeOverloadChanged(m_activeSignature);
}

core::LspSignatureHelp LspSignaturePopup::signatureHelp() const {
  core::LspSignatureHelp copy = m_help;
  copy.activeSignature = m_activeSignature;
  copy.activeParameter = m_activeParameter;
  return copy;
}

QString LspSignaturePopup::renderedSignatureHtml() const {
  if (m_activeSignature < 0 || m_activeSignature >= m_help.signatures.size()) return {};
  const auto& sig = m_help.signatures.at(m_activeSignature);
  const auto pal = core::ThemeManager::activePalette();

  if (m_activeParameter < 0 || m_activeParameter >= sig.parameters.size()) {
    return QStringLiteral("<span style=\"color:%1;\">%2</span>")
        .arg(pal.textHex, sig.label.toHtmlEscaped());
  }

  int searchFrom = 0;
  for (int i = 0; i < m_activeParameter; ++i) {
    const auto prevRange = sig.parameters.at(i).resolveRangeInSignature(sig.label, searchFrom);
    if (prevRange.second > searchFrom) searchFrom = prevRange.second;
  }
  const auto [start, end] =
      sig.parameters.at(m_activeParameter).resolveRangeInSignature(sig.label, searchFrom);
  if (start < 0 || end <= start || end > sig.label.size()) {
    return QStringLiteral("<span style=\"color:%1;\">%2</span>")
        .arg(pal.textHex, sig.label.toHtmlEscaped());
  }

  const QString prefix = sig.label.left(start).toHtmlEscaped();
  const QString active = sig.label.mid(start, end - start).toHtmlEscaped();
  const QString suffix = sig.label.mid(end).toHtmlEscaped();
  return QStringLiteral(
             "<span style=\"color:%1;\">%2</span>"
             "<span style=\"color:%3; font-weight:bold; text-decoration:underline;\">%4</span>"
             "<span style=\"color:%1;\">%5</span>")
      .arg(pal.textHex, prefix, pal.accentHex, active, suffix);
}

void LspSignaturePopup::refreshDisplay() {
  if (m_help.signatures.isEmpty()) return;
  const int count = overloadCount();
  if (m_overloadBar) m_overloadBar->setVisible(count > 1);
  if (m_overloadCountLabel) {
    m_overloadCountLabel->setText(QStringLiteral("%1/%2").arg(m_activeSignature + 1).arg(count));
  }

  if (m_signatureLabel) {
    m_signatureLabel->setText(renderedSignatureHtml());
  }

  const auto& sig = m_help.signatures.at(m_activeSignature);
  QStringList docParts;
  if (m_activeParameter >= 0 && m_activeParameter < sig.parameters.size()) {
    const QString pDoc = sig.parameters.at(m_activeParameter).documentation.trimmed();
    if (!pDoc.isEmpty()) docParts.append(pDoc);
  }
  if (!sig.documentation.trimmed().isEmpty()) {
    docParts.append(sig.documentation.trimmed());
  }
  const QString fullDoc = docParts.join(QStringLiteral("\n"));
  if (m_docLabel) {
    m_docLabel->setVisible(!fullDoc.isEmpty());
    m_docLabel->setText(fullDoc);
  }
  adjustSize();
}

void LspSignaturePopup::positionNearAnchor(const QPoint& globalAnchorTopLeft,
                                             int lineHeightPx,
                                             const QRect& avoidGlobalRect) {
  if (m_help.signatures.isEmpty()) return;
  adjustSize();
  QScreen* screen = QGuiApplication::screenAt(globalAnchorTopLeft);
  if (!screen) screen = QGuiApplication::primaryScreen();
  const QRect avail = (screen && screen->availableGeometry().isValid())
                          ? screen->availableGeometry()
                          : QRect(0, 0, 1600, 960);

  const int w = (std::min)(width(), (std::max)(120, avail.width() - 16));
  const int h = (std::min)(height(), (std::max)(60, avail.height() - 16));
  const int minX = avail.left() + 8;
  const int maxX = (std::max)(minX, avail.right() - w - 8);
  const int x = std::clamp(globalAnchorTopLeft.x(), minX, maxX);

  const int minY = avail.top() + 8;
  const int maxY = (std::max)(minY, avail.bottom() - h - 8);
  const int aboveY = globalAnchorTopLeft.y() - h - 4;
  const int belowY = globalAnchorTopLeft.y() + (std::max)(14, lineHeightPx) + 4;

  const auto fitsCleanly = [&](int candY) {
    if (candY < minY || candY > maxY) return false;
    return avoidGlobalRect.isNull() || !QRect(x, candY, w, h).intersects(avoidGlobalRect);
  };

  int y = aboveY;
  if (fitsCleanly(aboveY)) {
    y = aboveY;
  } else if (fitsCleanly(belowY)) {
    y = belowY;
  } else if (!avoidGlobalRect.isNull()) {
    const int aboveAvoidY = avoidGlobalRect.top() - h - 4;
    const int belowAvoidY = avoidGlobalRect.bottom() + 4;
    if (aboveAvoidY >= minY) {
      y = aboveAvoidY;
    } else if (belowAvoidY <= maxY) {
      y = belowAvoidY;
    } else {
      y = std::clamp(aboveY, minY, maxY);
    }
  } else {
    y = std::clamp(belowY, minY, maxY);
  }
  move(x, y);
}

}  // namespace gridlock::ui
