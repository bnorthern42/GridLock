/**
 * @file WorkstationProxyStyle.cpp
 * @brief Implementation of HiDPI vector QCheckBox and QRadioButton indicator painting.
 */

#include "WorkstationProxyStyle.hpp"

#include "../../core/managers/ThemeManager.hpp"

#include <algorithm>

#include <QAbstractItemView>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QEvent>
#include <QGuiApplication>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QScreen>
#include <QStyleFactory>
#include <QStyleOption>
#include <QToolBar>
#include <QWidget>

namespace gridlock::ui {

namespace {

constexpr int kIndicatorBoxExtent = 19;  // 15px visual indicator + 2px focus-ring margin per side.
constexpr qreal kVisualIndicatorSize = 15.0;
constexpr qreal kCheckBoxCornerRadius = 3.5;
constexpr qreal kRadioInnerDotSize = 6.0;
constexpr int kLabelGapPx = 8;

QColor blendColors(const QColor &a, const QColor &b, qreal t) {
  const qreal clamped = std::clamp(t, 0.0, 1.0);
  return QColor::fromRgbF(
      a.redF() * (1.0 - clamped) + b.redF() * clamped,
      a.greenF() * (1.0 - clamped) + b.greenF() * clamped,
      a.blueF() * (1.0 - clamped) + b.blueF() * clamped,
      a.alphaF() * (1.0 - clamped) + b.alphaF() * clamped);
}

QRectF centeredIndicatorRect(const QRect &bounds) {
  const qreal cx = bounds.x() + bounds.width() * 0.5;
  const qreal cy = bounds.y() + bounds.height() * 0.5;
  return QRectF(cx - kVisualIndicatorSize * 0.5,
                cy - kVisualIndicatorSize * 0.5,
                kVisualIndicatorSize,
                kVisualIndicatorSize);
}

void drawCheckBoxVectorIndicator(const QStyleOption *option,
                                 QPainter *painter,
                                 const QWidget *widget) {
  if (!option || !painter) return;
  const auto pal = core::managers::ThemeManager::activePalette();

  const bool enabled = (option->state & QStyle::State_Enabled);
  const bool hovered = enabled && ((option->state & QStyle::State_MouseOver) ||
                                   (widget && (widget->underMouse() || widget->property("gl_force_hover").toBool())));
  const bool focused = enabled && ((option->state & QStyle::State_HasFocus) ||
                                   (widget && (widget->hasFocus() || widget->property("gl_force_focus").toBool())));
  const bool pressed = enabled && (option->state & QStyle::State_Sunken);
  const bool checked = (option->state & QStyle::State_On);
  const bool indeterminate = (option->state & QStyle::State_NoChange);

  const QColor accent(pal.accentHex);
  const QColor baseBorder = pal.isDark ? QColor(pal.borderHex).lighter(155)
                                       : QColor(pal.borderHex).darker(118);
  const QColor hoverBorder = blendColors(baseBorder, accent, 0.52);
  const QColor uncheckedBg = pressed ? QColor(pal.hoverHex) : QColor(pal.inputHex);
  const QColor glyphColor(pal.contrastTextFor(pal.accentHex));

  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);
  if (!enabled) painter->setOpacity(0.5);

  const QRectF box = centeredIndicatorRect(option->rect);

  if (focused) {
    QColor ringCol = accent;
    ringCol.setAlpha(pal.isDark ? 195 : 175);
    QPen focusPen(ringCol, 2.0);
    painter->setPen(focusPen);
    painter->setBrush(Qt::NoBrush);
    painter->drawRoundedRect(box.adjusted(-2.0, -2.0, 2.0, 2.0),
                             kCheckBoxCornerRadius + 1.8,
                             kCheckBoxCornerRadius + 1.8);
  }

  if (checked || indeterminate) {
    const QColor fillCol = !enabled ? blendColors(QColor(pal.disabledBgHex), accent, 0.55)
                                    : (pressed ? accent.darker(110) : (hovered ? accent.lighter(108) : accent));
    painter->setPen(QPen(fillCol, 1.0));
    painter->setBrush(fillCol);
    painter->drawRoundedRect(box.adjusted(0.5, 0.5, -0.5, -0.5),
                             kCheckBoxCornerRadius,
                             kCheckBoxCornerRadius);

    QPen markPen(glyphColor, 1.95, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter->setPen(markPen);
    painter->setBrush(Qt::NoBrush);
    if (indeterminate) {
      const qreal y = box.center().y();
      painter->drawLine(QPointF(box.left() + 3.8, y), QPointF(box.right() - 3.8, y));
    } else {
      QPainterPath checkPath;
      checkPath.moveTo(box.left() + 3.5, box.center().y() + 0.3);
      checkPath.lineTo(box.left() + 6.3, box.bottom() - 3.7);
      checkPath.lineTo(box.right() - 3.3, box.top() + 4.0);
      painter->drawPath(checkPath);
    }
  } else {
    const QColor fillCol = enabled ? uncheckedBg : QColor(pal.disabledBgHex);
    const QColor borderCol = hovered ? hoverBorder : baseBorder;
    painter->setPen(QPen(borderCol, 1.25));
    painter->setBrush(fillCol);
    painter->drawRoundedRect(box.adjusted(0.6, 0.6, -0.6, -0.6),
                             kCheckBoxCornerRadius,
                             kCheckBoxCornerRadius);
  }

  painter->restore();
}

void drawRadioVectorIndicator(const QStyleOption *option,
                              QPainter *painter,
                              const QWidget *widget) {
  if (!option || !painter) return;
  const auto pal = core::managers::ThemeManager::activePalette();

  const bool enabled = (option->state & QStyle::State_Enabled);
  const bool hovered = enabled && ((option->state & QStyle::State_MouseOver) ||
                                   (widget && (widget->underMouse() || widget->property("gl_force_hover").toBool())));
  const bool focused = enabled && ((option->state & QStyle::State_HasFocus) ||
                                   (widget && (widget->hasFocus() || widget->property("gl_force_focus").toBool())));
  const bool pressed = enabled && (option->state & QStyle::State_Sunken);
  const bool checked = (option->state & QStyle::State_On);

  const QColor accent(pal.accentHex);
  const QColor baseBorder = pal.isDark ? QColor(pal.borderHex).lighter(155)
                                       : QColor(pal.borderHex).darker(118);
  const QColor hoverBorder = blendColors(baseBorder, accent, 0.52);
  const QColor uncheckedBg = pressed ? QColor(pal.hoverHex) : QColor(pal.inputHex);
  const QColor glyphColor(pal.contrastTextFor(pal.accentHex));

  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);
  if (!enabled) painter->setOpacity(0.5);

  const QRectF box = centeredIndicatorRect(option->rect);

  if (focused) {
    QColor ringCol = accent;
    ringCol.setAlpha(pal.isDark ? 195 : 175);
    painter->setPen(QPen(ringCol, 2.0));
    painter->setBrush(Qt::NoBrush);
    painter->drawEllipse(box.adjusted(-2.0, -2.0, 2.0, 2.0));
  }

  if (checked) {
    const QColor fillCol = !enabled ? blendColors(QColor(pal.disabledBgHex), accent, 0.55)
                                    : (pressed ? accent.darker(110) : (hovered ? accent.lighter(108) : accent));
    painter->setPen(QPen(fillCol, 1.0));
    painter->setBrush(fillCol);
    painter->drawEllipse(box.adjusted(0.5, 0.5, -0.5, -0.5));

    const QPointF c = box.center();
    const QRectF dot(c.x() - kRadioInnerDotSize * 0.5,
                     c.y() - kRadioInnerDotSize * 0.5,
                     kRadioInnerDotSize,
                     kRadioInnerDotSize);
    painter->setPen(Qt::NoPen);
    painter->setBrush(glyphColor);
    painter->drawEllipse(dot);
  } else {
    const QColor fillCol = enabled ? uncheckedBg : QColor(pal.disabledBgHex);
    const QColor borderCol = hovered ? hoverBorder : baseBorder;
    painter->setPen(QPen(borderCol, 1.25));
    painter->setBrush(fillCol);
    painter->drawEllipse(box.adjusted(0.6, 0.6, -0.6, -0.6));
  }

  painter->restore();
}

}  // namespace

namespace {
QPointer<WorkstationProxyStyle> g_activeProxyStyle;
}  // namespace

WorkstationProxyStyle::WorkstationProxyStyle(QStyle *baseStyle)
    : QProxyStyle(baseStyle ? baseStyle : QStyleFactory::create(QStringLiteral("Fusion"))) {}

void WorkstationProxyStyle::ensureInstalled() {
  if (!qApp || !g_activeProxyStyle.isNull()) return;
  auto *proxy = new WorkstationProxyStyle(QStyleFactory::create(QStringLiteral("Fusion")));
  g_activeProxyStyle = proxy;
  qApp->setStyle(proxy);
}

bool WorkstationProxyStyle::isInstalled() {
  return qApp != nullptr && !g_activeProxyStyle.isNull();
}

int WorkstationProxyStyle::pixelMetric(PixelMetric metric,
                                       const QStyleOption *option,
                                       const QWidget *widget) const {
  switch (metric) {
    case PM_IndicatorWidth:
    case PM_IndicatorHeight:
    case PM_ExclusiveIndicatorWidth:
    case PM_ExclusiveIndicatorHeight:
      return kIndicatorBoxExtent;
    case PM_CheckBoxLabelSpacing:
    case PM_RadioButtonLabelSpacing:
      return kLabelGapPx;
    case PM_ButtonMargin:
      if (qobject_cast<const QPushButton *>(widget) &&
          widget->parentWidget() &&
          qobject_cast<const QToolBar *>(widget->parentWidget())) {
        return 0;
      }
      return QProxyStyle::pixelMetric(metric, option, widget);
    default:
      return QProxyStyle::pixelMetric(metric, option, widget);
  }
}

int WorkstationProxyStyle::styleHint(StyleHint hint,
                                     const QStyleOption *option,
                                     const QWidget *widget,
                                     QStyleHintReturn *returnData) const {
  if (hint == SH_UnderlineShortcut) {
    return (QApplication::keyboardModifiers() & Qt::AltModifier) ? 1 : 0;
  }
  if (hint == SH_ComboBox_Popup) {
    return 0;
  }
  return QProxyStyle::styleHint(hint, option, widget, returnData);
}

void WorkstationProxyStyle::drawPrimitive(PrimitiveElement element,
                                          const QStyleOption *option,
                                          QPainter *painter,
                                          const QWidget *widget) const {
  switch (element) {
    case PE_IndicatorCheckBox:
    case PE_IndicatorItemViewItemCheck:
      drawCheckBoxVectorIndicator(option, painter, widget);
      return;
    case PE_IndicatorRadioButton:
      drawRadioVectorIndicator(option, painter, widget);
      return;
    case PE_IndicatorMenuCheckMark: {
      const auto *menuOpt = qstyleoption_cast<const QStyleOptionMenuItem *>(option);
      QStyleOption normalizedOpt = *option;
      if (menuOpt && menuOpt->checked) {
        normalizedOpt.state |= QStyle::State_On;
      }
      if (menuOpt && menuOpt->checkType == QStyleOptionMenuItem::Exclusive) {
        drawRadioVectorIndicator(&normalizedOpt, painter, widget);
      } else {
        drawCheckBoxVectorIndicator(&normalizedOpt, painter, widget);
      }
      return;
    }
    case PE_IndicatorArrowDown:
      if (qobject_cast<const QComboBox *>(widget) &&
          ((qApp && !qApp->styleSheet().isEmpty()) || !widget->styleSheet().isEmpty())) {
        return;
      }
      break;
    case PE_FrameFocusRect:
      if (qobject_cast<const QCheckBox *>(widget) || qobject_cast<const QRadioButton *>(widget)) {
        return;
      }
      break;
    default:
      break;
  }
  QProxyStyle::drawPrimitive(element, option, painter, widget);
}

QSize WorkstationProxyStyle::sizeFromContents(ContentsType type,
                                              const QStyleOption *option,
                                              const QSize &size,
                                              const QWidget *widget) const {
  QSize result = QProxyStyle::sizeFromContents(type, option, size, widget);
  if (type == CT_MenuItem) {
    if (const auto *menuOpt = qstyleoption_cast<const QStyleOptionMenuItem *>(option)) {
      if (menuOpt->menuItemType != QStyleOptionMenuItem::Separator) {
        const QFontMetrics fm = widget ? widget->fontMetrics() : menuOpt->fontMetrics;
        const QString rawText = menuOpt->text;
        const int tabIdx = rawText.indexOf(QLatin1Char('\t'));
        QString labelText = (tabIdx >= 0) ? rawText.left(tabIdx) : rawText;
        labelText.remove(QLatin1Char('&'));
        const QString shortcutText = (tabIdx >= 0) ? rawText.mid(tabIdx + 1) : QString();

        const int leftPad = (std::max)(kIndicatorBoxExtent + 16, menuOpt->maxIconWidth + 12);
        const int labelW = fm.horizontalAdvance(labelText);
        const int shortcutW = shortcutText.isEmpty() ? 0 : (24 + fm.horizontalAdvance(shortcutText));
        const int rightPad = (menuOpt->menuItemType == QStyleOptionMenuItem::SubMenu) ? 24 : 18;
        result.setWidth((std::max)(result.width(), leftPad + labelW + shortcutW + rightPad));
        result.setHeight((std::max)(result.height(), (std::max)(24, fm.height() + 8)));
      }
    }
  }
  return result;
}

namespace {

void syncComboBoxPopupMetrics(QComboBox *combo) {
  if (!combo) return;
  QAbstractItemView *popupView = combo->view();
  if (!popupView) return;
  popupView->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

  const QFontMetrics fm(popupView->font());
  int maxContentW = combo->width();
  const int iconPad = combo->iconSize().isValid() ? (combo->iconSize().width() + 8) : 20;
  for (int i = 0; i < combo->count(); ++i) {
    const int extraIcon = combo->itemIcon(i).isNull() ? 0 : iconPad;
    const int itemW = fm.horizontalAdvance(combo->itemText(i)) + extraIcon + 36;
    maxContentW = (std::max)(maxContentW, itemW);
  }
  int maxPopupCap = QWIDGETSIZE_MAX;
  bool wasCapped = false;
  QScreen *scr = combo->screen();
  if (!scr) scr = QGuiApplication::primaryScreen();
  if (scr && scr->availableGeometry().width() > 0) {
    maxPopupCap = (std::max)(combo->width(), (scr->availableGeometry().width() * 60) / 100);
    if (maxContentW > maxPopupCap) {
      maxContentW = maxPopupCap;
      wasCapped = true;
    }
  }
  popupView->setTextElideMode(wasCapped ? Qt::ElideMiddle : Qt::ElideNone);
  popupView->setMinimumWidth(maxContentW);
  popupView->setMaximumWidth(maxPopupCap);
  if (QWidget *container = popupView->parentWidget()) {
    if (container != combo && container->isWindow()) {
      container->setMinimumWidth(maxContentW + 2);
      container->setMaximumWidth((maxPopupCap < QWIDGETSIZE_MAX) ? (maxPopupCap + 2) : QWIDGETSIZE_MAX);
    }
  }
}

}  // namespace

void WorkstationProxyStyle::polish(QWidget *widget) {
  QProxyStyle::polish(widget);
  if (auto *combo = qobject_cast<QComboBox *>(widget)) {
    if (!combo->property("gl_combo_popup_wired").toBool()) {
      combo->setProperty("gl_combo_popup_wired", true);
      combo->installEventFilter(this);
      if (QAbstractItemView *v = combo->view()) {
        v->installEventFilter(this);
        if (QWidget *win = v->parentWidget(); win && win != combo) {
          win->installEventFilter(this);
        }
      }
    }
    syncComboBoxPopupMetrics(combo);
  }
}

bool WorkstationProxyStyle::eventFilter(QObject *watched, QEvent *event) {
  if (event && (event->type() == QEvent::Show || event->type() == QEvent::Polish ||
                event->type() == QEvent::Resize)) {
    if (auto *combo = qobject_cast<QComboBox *>(watched)) {
      syncComboBoxPopupMetrics(combo);
    } else if (auto *view = qobject_cast<QAbstractItemView *>(watched)) {
      QWidget *p = view->parentWidget();
      while (p) {
        if (auto *ownerCombo = qobject_cast<QComboBox *>(p)) {
          syncComboBoxPopupMetrics(ownerCombo);
          break;
        }
        p = p->parentWidget();
      }
    } else if (auto *w = qobject_cast<QWidget *>(watched); w && w->isWindow()) {
      if (auto *ownerCombo = qobject_cast<QComboBox *>(w->parentWidget())) {
        syncComboBoxPopupMetrics(ownerCombo);
      }
    }
  }
  return QProxyStyle::eventFilter(watched, event);
}

}  // namespace gridlock::ui
