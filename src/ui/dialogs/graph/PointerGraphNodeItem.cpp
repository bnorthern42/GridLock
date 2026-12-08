/**
 * @file PointerGraphNodeItem.cpp
 * @brief QPainter card rendering, slot hit-testing, and context menus for PointerGraphNodeItem.
 */

#include "PointerGraphNodeItem.hpp"
#include "PointerGraphLayout.hpp"

#include "../../../core/managers/ThemeManager.hpp"

#include <QEvent>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QGraphicsScene>
#include <QGraphicsSceneContextMenuEvent>
#include <QGraphicsSceneHelpEvent>
#include <QGraphicsSceneHoverEvent>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsView>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QToolTip>
#include <algorithm>
#include <cmath>
#include <utility>

namespace gridlock::ui {

namespace {
constexpr qreal kCardWidth = 290.0;
constexpr qreal kMaxExpandedCardWidth = 900.0;
constexpr qreal kHorizColWidth = 152.0;
constexpr qreal kHorizBodyHeight = 44.0;
constexpr qreal kHeaderHeight = 30.0;
constexpr qreal kRowHeight = 24.0;
constexpr qreal kHiddenPillHeight = 22.0;
constexpr qreal kFooterPadding = 8.0;
}  // namespace

PointerGraphNodeItem::PointerGraphNodeItem(QString expr,
                                           QString type,
                                           QString addr,
                                           PointerNodeCallbacks callbacks)
    : m_expression(std::move(expr)),
      m_typeName(std::move(type)),
      m_address(std::move(addr)),
      m_cb(std::move(callbacks)) {
  setFlags(QGraphicsItem::ItemIsMovable | QGraphicsItem::ItemIsSelectable |
           QGraphicsItem::ItemSendsGeometryChanges);
  setAcceptHoverEvents(true);
  setCacheMode(QGraphicsItem::DeviceCoordinateCache);
}

void PointerGraphNodeItem::updateData(
    const QString& expr,
    const QString& type,
    const QString& addr,
    const QVector<PointerGraphDialog::StructFieldEntry>& fields) {
  prepareGeometryChange();
  if (!expr.isEmpty()) m_expression = expr;
  if (!type.isEmpty()) m_typeName = type;
  if (!addr.isEmpty()) m_address = addr;
  m_fields = fields;
  if (!m_fields.isEmpty()) m_placeholderState = PlaceholderState::Unexpanded;
  update();
}

void PointerGraphNodeItem::setIsRoot(bool isRoot) {
  if (m_isRoot == isRoot) return;
  prepareGeometryChange();
  m_isRoot = isRoot;
  update();
}

void PointerGraphNodeItem::setDisplayOptions(const PointerGraphDialog::NodeDisplayOptions& opts) {
  prepareGeometryChange();
  m_displayOptions = opts;
  update();
}

void PointerGraphNodeItem::setPlaceholderState(PlaceholderState state) {
  if (m_placeholderState == state) return;
  prepareGeometryChange();
  m_placeholderState = state;
  update();
}

QString PointerGraphNodeItem::placeholderStatusText() const {
  switch (m_placeholderState) {
    case PlaceholderState::Loading:     return QStringLiteral("(loading fields...)");
    case PlaceholderState::NullPointer: return QStringLiteral("(null pointer)");
    case PlaceholderState::NoFields:    return QStringLiteral("(no fields / opaque type)");
    case PlaceholderState::Unexpanded:  return QStringLiteral("(double-click or expand fields...)");
  }
  return QStringLiteral("(double-click or expand fields...)");
}

void PointerGraphNodeItem::setMutatedFields(const QHash<QString, QString>& transitions) {
  prepareGeometryChange();
  m_mutatedTransitions = transitions;
  setToolTip(headerText());
  update();
}

QVector<int> PointerGraphNodeItem::visibleFieldIndices() const {
  QVector<int> vis;
  vis.reserve(m_fields.size());
  for (int i = 0; i < m_fields.size(); ++i) {
    if (!m_displayOptions.hiddenFields.contains(m_fields[i].name)) vis.append(i);
  }
  return vis;
}

int PointerGraphNodeItem::hiddenFieldCount() const {
  return m_fields.size() - visibleFieldIndices().size();
}

QString PointerGraphNodeItem::hiddenBadgeText() const {
  const int hidden = hiddenFieldCount();
  return (hidden > 0) ? QStringLiteral("(+%1 hidden) click to restore").arg(hidden) : QString();
}

QString PointerGraphNodeItem::formattedFieldValue(int fieldIndex) const {
  if (fieldIndex < 0 || fieldIndex >= m_fields.size()) return QString();
  const auto& f = m_fields[fieldIndex];
  return formatScalarWithOverride(f.value, f.type, m_displayOptions.formatOverride);
}

QString PointerGraphNodeItem::headerText() const {
  QString hdr = m_expression;
  if (!m_typeName.isEmpty()) hdr += QStringLiteral(" : %1").arg(m_typeName);
  if (!m_address.isEmpty()) hdr += QStringLiteral(" @ %1").arg(m_address);
  if (!m_displayOptions.formatOverride.isEmpty()) {
    hdr += QStringLiteral(" [/%1]").arg(m_displayOptions.formatOverride);
  }
  return hdr;
}

QString PointerGraphNodeItem::fieldRowText(int fieldIndex) const {
  if (fieldIndex < 0 || fieldIndex >= m_fields.size()) return QString();
  const auto& f = m_fields[fieldIndex];
  const QString dispVal = formattedFieldValue(fieldIndex);
  QString txt = f.type.isEmpty()
                    ? QStringLiteral("%1 : %2").arg(f.name, dispVal)
                    : QStringLiteral("%1 : %2 (%3)").arg(f.name, dispVal, f.type);
  if (m_mutatedTransitions.contains(f.name)) {
    txt += QStringLiteral(" [%1]").arg(m_mutatedTransitions.value(f.name));
  }
  return txt;
}

QString PointerGraphNodeItem::tooltipForPosition(const QPointF& p) const {
  if (!boundingRect().contains(p)) return QString();
  if (p.y() >= 0.0 && p.y() < kHeaderHeight) {
    QStringList lines = {headerText()};
    for (auto it = m_mutatedTransitions.cbegin(); it != m_mutatedTransitions.cend(); ++it) {
      lines.append(QStringLiteral("%1.%2: %3").arg(m_expression, it.key(), it.value()));
    }
    return lines.join(QLatin1Char('\n'));
  }
  const int fIdx = hitTestVisibleSlot(p, nullptr);
  if (fIdx >= 0) return fieldRowText(fIdx);
  if (hitTestHiddenPill(p)) {
    QStringList hiddenNames;
    for (const auto& f : m_fields) {
      if (m_displayOptions.hiddenFields.contains(f.name)) hiddenNames.append(f.name);
    }
    return QStringLiteral("Hidden fields: %1 (click to restore)").arg(hiddenNames.join(QStringLiteral(", ")));
  }
  if (m_fields.isEmpty()) return QStringLiteral("%1\n%2").arg(headerText(), placeholderStatusText());
  return headerText();
}

int PointerGraphNodeItem::indexOfField(const QString& fieldName) const {
  for (int i = 0; i < m_fields.size(); ++i) {
    if (m_fields[i].name == fieldName) return i;
  }
  return -1;
}

qreal PointerGraphNodeItem::computeEffectiveWidth() const {
  const QVector<int> vis = visibleFieldIndices();
  if (!m_displayOptions.expandedWidth) {
    if (m_displayOptions.horizontal) {
      const int cols = (std::max)(1, static_cast<int>(vis.size()));
      return std::max<qreal>(220.0, cols * kHorizColWidth);
    }
    return kCardWidth;
  }

  QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
  mono.setPixelSize(11);
  mono.setBold(true);
  const QFontMetrics hdrFm(mono);
  const qreal hdrRightMargin = m_isRoot ? 52.0 : 30.0;
  qreal neededW = hdrFm.horizontalAdvance(headerText()) + 24.0 + hdrRightMargin;

  mono.setBold(false);
  const QFontMetrics rowFm(mono);
  if (m_displayOptions.horizontal) {
    const int cols = (std::max)(1, static_cast<int>(vis.size()));
    qreal maxColW = kHorizColWidth;
    for (int fIdx : vis) {
      const auto& f = m_fields[fIdx];
      const bool expandable = isExpandableOrPointerField(f);
      QString valTxt = formattedFieldValue(fIdx);
      if (m_mutatedTransitions.contains(f.name)) valTxt += QStringLiteral(" [%1]").arg(m_mutatedTransitions.value(f.name));
      maxColW = std::max<qreal>(maxColW, rowFm.horizontalAdvance(f.name) + (expandable ? 48.0 : 18.0));
      maxColW = std::max<qreal>(maxColW, rowFm.horizontalAdvance(valTxt) + 18.0);
    }
    neededW = (std::max)(neededW, cols * maxColW);
    const qreal minHorizW = std::max<qreal>(220.0, cols * kHorizColWidth);
    const qreal maxHorizW = std::max<qreal>(kMaxExpandedCardWidth, minHorizW);
    return std::clamp(std::ceil(neededW), minHorizW, maxHorizW);
  }

  if (m_fields.isEmpty()) {
    neededW = std::max<qreal>(neededW, rowFm.horizontalAdvance(placeholderStatusText()) + 28.0);
  } else {
    for (int fIdx : vis) {
      const auto& f = m_fields[fIdx];
      const bool expandable = isExpandableOrPointerField(f);
      const bool nullPtr = !expandable && (f.type.contains(QLatin1Char('*')) || isNullPointerValue(f.value));
      const qreal rightPad = (expandable || nullPtr) ? 68.0 : 10.0;
      neededW = std::max<qreal>(neededW, rowFm.horizontalAdvance(fieldRowText(fIdx)) + 26.0 + rightPad);
    }
  }
  return std::clamp(std::ceil(neededW), kCardWidth, kMaxExpandedCardWidth);
}

QRectF PointerGraphNodeItem::boundingRect() const {
  const QVector<int> vis = visibleFieldIndices();
  const qreal hiddenBar = (hiddenFieldCount() > 0) ? kHiddenPillHeight : 0.0;
  const qreal w = computeEffectiveWidth();
  if (m_displayOptions.horizontal) {
    return QRectF(0.0, 0.0, w, kHeaderHeight + kHorizBodyHeight + hiddenBar + kFooterPadding);
  }
  const int rows = m_fields.isEmpty() ? 1 : static_cast<int>(vis.size());
  return QRectF(0.0, 0.0, w, kHeaderHeight + rows * kRowHeight + hiddenBar + kFooterPadding);
}

QPointF PointerGraphNodeItem::fieldSourceAnchor(const QString& fieldName) const {
  const QRectF rect = boundingRect();
  const QVector<int> vis = visibleFieldIndices();
  int visPos = -1;
  for (int i = 0; i < vis.size(); ++i) {
    if (m_fields[vis[i]].name == fieldName) {
      visPos = i;
      break;
    }
  }
  if (m_displayOptions.horizontal) {
    if (visPos >= 0 && !vis.isEmpty()) {
      const qreal colW = rect.width() / static_cast<qreal>(vis.size());
      return mapToScene(QPointF((visPos + 1) * colW, kHeaderHeight + kHorizBodyHeight * 0.5));
    }
    return mapToScene(QPointF(rect.width(), kHeaderHeight * 0.5));
  }
  if (visPos >= 0) {
    return mapToScene(QPointF(rect.width(), kHeaderHeight + visPos * kRowHeight + kRowHeight * 0.5));
  }
  if (hiddenFieldCount() > 0 && indexOfField(fieldName) >= 0) {
    return mapToScene(QPointF(rect.width(), kHeaderHeight + vis.size() * kRowHeight + kHiddenPillHeight * 0.5));
  }
  return mapToScene(QPointF(rect.width(), kHeaderHeight * 0.5));
}

QPointF PointerGraphNodeItem::targetAnchor() const {
  return mapToScene(QPointF(0.0, kHeaderHeight * 0.5));
}

int PointerGraphNodeItem::hitTestVisibleSlot(const QPointF& p, bool* hitDerefBadgeOut) const {
  if (hitDerefBadgeOut) *hitDerefBadgeOut = false;
  const QVector<int> vis = visibleFieldIndices();
  if (vis.isEmpty()) return -1;
  const QRectF rect = boundingRect();

  if (m_displayOptions.horizontal) {
    if (p.y() < kHeaderHeight || p.y() >= kHeaderHeight + kHorizBodyHeight ||
        p.x() < 0.0 || p.x() >= rect.width()) {
      return -1;
    }
    const qreal colW = rect.width() / static_cast<qreal>(vis.size());
    const int col = std::clamp(static_cast<int>(p.x() / colW), 0, static_cast<int>(vis.size()) - 1);
    const qreal localX = p.x() - col * colW;
    if (hitDerefBadgeOut && p.y() <= kHeaderHeight + 22.0 && localX >= colW - 38.0) {
      *hitDerefBadgeOut = true;
    }
    return vis[col];
  }

  const qreal bodyH = vis.size() * kRowHeight;
  if (p.y() < kHeaderHeight || p.y() >= kHeaderHeight + bodyH || p.x() < 0.0 || p.x() >= rect.width()) {
    return -1;
  }
  const int row = std::clamp(static_cast<int>((p.y() - kHeaderHeight) / kRowHeight),
                             0, static_cast<int>(vis.size()) - 1);
  if (hitDerefBadgeOut && p.x() >= rect.width() - 64.0) *hitDerefBadgeOut = true;
  return vis[row];
}

bool PointerGraphNodeItem::hitTestHiddenPill(const QPointF& p) const {
  if (hiddenFieldCount() <= 0) return false;
  const QVector<int> vis = visibleFieldIndices();
  const qreal bodyH = m_displayOptions.horizontal
                          ? kHorizBodyHeight
                          : (m_fields.isEmpty() ? kRowHeight : vis.size() * kRowHeight);
  return p.x() >= 4.0 && p.x() <= boundingRect().width() - 4.0 &&
         p.y() >= kHeaderHeight + bodyH && p.y() <= kHeaderHeight + bodyH + kHiddenPillHeight;
}

void PointerGraphNodeItem::paint(QPainter* painter, const QStyleOptionGraphicsItem*, QWidget*) {
  painter->setRenderHint(QPainter::Antialiasing, true);
  const bool isDark = core::ThemeManager::instance().isDarkMode();
  const QRectF rect = boundingRect();
  const qreal cardW = rect.width();

  const QColor bgColor = isDark ? QColor(QStringLiteral("#181c24")) : QColor(QStringLiteral("#ffffff"));
  const QColor borderColor = isSelected() ? QColor(QStringLiteral("#38bdf8"))
                                          : (!m_mutatedTransitions.isEmpty()
                                                 ? QColor(QStringLiteral("#f59e0b"))
                                                 : (isDark ? QColor(QStringLiteral("#334155")) : QColor(QStringLiteral("#cbd5e1"))));
  painter->setPen(QPen(borderColor, (isSelected() || !m_mutatedTransitions.isEmpty()) ? 2.0 : 1.2));
  painter->setBrush(bgColor);
  painter->drawRoundedRect(rect, 7.0, 7.0);

  QPainterPath hdrPath;
  hdrPath.addRoundedRect(QRectF(0.0, 0.0, cardW, kHeaderHeight), 7.0, 7.0);
  painter->fillPath(hdrPath, isDark ? QColor(QStringLiteral("#1e293b")) : QColor(QStringLiteral("#e2e8f0")));
  QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
  mono.setPixelSize(11);
  mono.setBold(true);
  painter->setFont(mono);
  painter->setPen(isDark ? QColor(QStringLiteral("#f8fafc")) : QColor(QStringLiteral("#0f172a")));

  const QString hdrText = headerText();
  const qreal hdrRightMargin = m_isRoot ? 52.0 : 30.0;
  painter->drawText(QRectF(10.0, 0.0, cardW - 10.0 - hdrRightMargin, kHeaderHeight),
                    Qt::AlignVCenter | Qt::AlignLeft,
                    painter->fontMetrics().elidedText(hdrText, Qt::ElideRight,
                                                      static_cast<int>(cardW - 12.0 - hdrRightMargin)));

  // Header orientation badge `⇄` + optional root unpin `×`.
  const QRectF orientRect(cardW - (m_isRoot ? 46.0 : 24.0), 6.0, 18.0, 18.0);
  painter->setPen(QPen(isDark ? QColor(QStringLiteral("#475569")) : QColor(QStringLiteral("#94a3b8")), 1.0));
  painter->setBrush(m_displayOptions.horizontal
                        ? (isDark ? QColor(QStringLiteral("#0c4a6e")) : QColor(QStringLiteral("#e0f2fe")))
                        : (isDark ? QColor(QStringLiteral("#0f172a")) : QColor(QStringLiteral("#f8fafc"))));
  painter->drawRoundedRect(orientRect, 4.0, 4.0);
  painter->setPen(isDark ? QColor(QStringLiteral("#7dd3fc")) : QColor(QStringLiteral("#0369a1")));
  painter->drawText(orientRect, Qt::AlignCenter, QStringLiteral("⇄"));

  if (m_isRoot) {
    const QRectF unpinRect(cardW - 24.0, 6.0, 18.0, 18.0);
    painter->setPen(QPen(isDark ? QColor(QStringLiteral("#64748b")) : QColor(QStringLiteral("#94a3b8")), 1.0));
    painter->setBrush(isDark ? QColor(QStringLiteral("#0f172a")) : QColor(QStringLiteral("#f8fafc")));
    painter->drawRoundedRect(unpinRect, 4.0, 4.0);
    painter->setPen(isDark ? QColor(QStringLiteral("#f87171")) : QColor(QStringLiteral("#dc2626")));
    painter->drawText(unpinRect, Qt::AlignCenter, QStringLiteral("×"));
  }

  mono.setBold(false);
  painter->setFont(mono);
  if (m_fields.isEmpty()) {
    const QColor emptyColor = (m_placeholderState == PlaceholderState::Loading)
                                  ? QColor(QStringLiteral("#38bdf8"))
                                  : (isDark ? QColor(QStringLiteral("#94a3b8")) : QColor(QStringLiteral("#64748b")));
    painter->setPen(emptyColor);
    painter->drawText(QRectF(10.0, kHeaderHeight, cardW - 20.0, kRowHeight),
                      Qt::AlignVCenter | Qt::AlignLeft, placeholderStatusText());
    return;
  }

  const QVector<int> vis = visibleFieldIndices();
  qreal bodyBottomY = kHeaderHeight;

  if (m_displayOptions.horizontal) {
    bodyBottomY = kHeaderHeight + kHorizBodyHeight;
    if (!vis.isEmpty()) {
      const qreal colW = cardW / static_cast<qreal>(vis.size());
      for (int c = 0; c < vis.size(); ++c) {
        const qreal colX = c * colW;
        const int fIdx = vis[c];
        const auto& f = m_fields[fIdx];
        const bool isMutated = m_mutatedTransitions.contains(f.name);
        const bool expandable = isExpandableOrPointerField(f);
        if (isMutated) {
          painter->fillRect(QRectF(colX + 1.0, kHeaderHeight + 1.0, colW - 2.0, kHorizBodyHeight - 2.0),
                            isDark ? QColor(QStringLiteral("#451a03")) : QColor(QStringLiteral("#fef3c7")));
        }
        if (c > 0) {
          painter->setPen(QPen(isDark ? QColor(QStringLiteral("#334155")) : QColor(QStringLiteral("#cbd5e1")), 1.0));
          painter->drawLine(QPointF(colX, kHeaderHeight + 2.0), QPointF(colX, bodyBottomY - 2.0));
        }
        painter->setPen(isDark ? QColor(QStringLiteral("#94a3b8")) : QColor(QStringLiteral("#475569")));
        painter->drawText(QRectF(colX + 6.0, kHeaderHeight + 2.0, colW - (expandable ? 40.0 : 10.0), 18.0),
                          Qt::AlignVCenter | Qt::AlignLeft,
                          painter->fontMetrics().elidedText(f.name, Qt::ElideRight, static_cast<int>(colW - (expandable ? 42.0 : 12.0))));
        if (expandable) {
          const QRectF pill(colX + colW - 34.0, kHeaderHeight + 3.0, 28.0, 16.0);
          painter->setPen(QPen(QColor(QStringLiteral("#0284c7")), 1.0));
          painter->setBrush(isDark ? QColor(QStringLiteral("#0c4a6e")) : QColor(QStringLiteral("#e0f2fe")));
          painter->drawRoundedRect(pill, 3.0, 3.0);
          painter->setPen(isDark ? QColor(QStringLiteral("#7dd3fc")) : QColor(QStringLiteral("#0369a1")));
          painter->drawText(pill, Qt::AlignCenter, QStringLiteral("➔"));
        }
        painter->setPen(isMutated
                            ? (isDark ? QColor(QStringLiteral("#fbbf24")) : QColor(QStringLiteral("#b45309")))
                            : (isDark ? QColor(QStringLiteral("#e2e8f0")) : QColor(QStringLiteral("#1e293b"))));
        QString valTxt = formattedFieldValue(fIdx);
        if (isMutated) valTxt += QStringLiteral(" [%1]").arg(m_mutatedTransitions.value(f.name));
        painter->drawText(QRectF(colX + 6.0, kHeaderHeight + 21.0, colW - 12.0, 20.0),
                          Qt::AlignVCenter | Qt::AlignLeft,
                          painter->fontMetrics().elidedText(valTxt, Qt::ElideRight, static_cast<int>(colW - 12.0)));
      }
    }
  } else {
    bodyBottomY = kHeaderHeight + vis.size() * kRowHeight;
    for (int vIdx = 0; vIdx < vis.size(); ++vIdx) {
      const qreal y = kHeaderHeight + vIdx * kRowHeight;
      const int fIdx = vis[vIdx];
      const auto& f = m_fields[fIdx];
      const bool isMutated = m_mutatedTransitions.contains(f.name);
      const bool expandable = isExpandableOrPointerField(f);
      const bool nullPtr = !expandable && (f.type.contains(QLatin1Char('*')) || isNullPointerValue(f.value));
      const qreal rightPad = (expandable || nullPtr) ? 68.0 : 10.0;

      if (isMutated) {
        painter->fillRect(QRectF(2.0, y + 1.0, cardW - 4.0, kRowHeight - 2.0),
                          isDark ? QColor(QStringLiteral("#451a03")) : QColor(QStringLiteral("#fef3c7")));
      }
      painter->setPen(isMutated
                          ? (isDark ? QColor(QStringLiteral("#fbbf24")) : QColor(QStringLiteral("#b45309")))
                          : (isDark ? QColor(QStringLiteral("#e2e8f0")) : QColor(QStringLiteral("#1e293b"))));
      const QString rowTxt = fieldRowText(fIdx);
      painter->drawText(QRectF(10.0, y, cardW - 10.0 - rightPad, kRowHeight),
                        Qt::AlignVCenter | Qt::AlignLeft,
                        painter->fontMetrics().elidedText(rowTxt, Qt::ElideRight,
                                                          static_cast<int>(cardW - 14.0 - rightPad)));

      if (expandable || nullPtr) {
        const QRectF badgeRect(cardW - 62.0, y + 3.0, 54.0, kRowHeight - 6.0);
        painter->setPen(QPen(expandable ? QColor(QStringLiteral("#0284c7")) : QColor(QStringLiteral("#64748b")), 1.0));
        painter->setBrush(expandable ? (isDark ? QColor(QStringLiteral("#0c4a6e")) : QColor(QStringLiteral("#e0f2fe")))
                                     : (isDark ? QColor(QStringLiteral("#1e293b")) : QColor(QStringLiteral("#f1f5f9"))));
        painter->drawRoundedRect(badgeRect, 4.0, 4.0);
        painter->setPen(expandable ? (isDark ? QColor(QStringLiteral("#7dd3fc")) : QColor(QStringLiteral("#0369a1")))
                                   : QColor(QStringLiteral("#94a3b8")));
        painter->drawText(badgeRect, Qt::AlignCenter, expandable ? QStringLiteral("➔ Deref") : QStringLiteral("nullptr"));
      }
    }
  }

  // Render clickable `(+N hidden) click to restore` footer pill when fields are suppressed.
  if (hiddenFieldCount() > 0) {
    const QRectF pillRect(8.0, bodyBottomY + 2.0, cardW - 16.0, kHiddenPillHeight - 4.0);
    painter->setPen(QPen(isDark ? QColor(QStringLiteral("#475569")) : QColor(QStringLiteral("#94a3b8")), 1.0));
    painter->setBrush(isDark ? QColor(QStringLiteral("#1e293b")) : QColor(QStringLiteral("#f1f5f9")));
    painter->drawRoundedRect(pillRect, 4.0, 4.0);
    painter->setPen(isDark ? QColor(QStringLiteral("#7dd3fc")) : QColor(QStringLiteral("#0284c7")));
    painter->drawText(pillRect, Qt::AlignCenter, hiddenBadgeText());
  }
}

bool PointerGraphNodeItem::sceneEvent(QEvent* event) {
  if (event && event->type() == QEvent::GraphicsSceneHelp) {
    auto* helpEv = static_cast<QGraphicsSceneHelpEvent*>(event);
    const QString tip = tooltipForPosition(mapFromScene(helpEv->scenePos()));
    setToolTip(tip);
    if (!tip.isEmpty()) QToolTip::showText(helpEv->screenPos(), tip, helpEv->widget());
    else QToolTip::hideText();
    event->accept();
    return true;
  }
  return QGraphicsObject::sceneEvent(event);
}

void PointerGraphNodeItem::hoverMoveEvent(QGraphicsSceneHoverEvent* event) {
  if (event) {
    const QString tip = tooltipForPosition(event->pos());
    setToolTip(tip);
    if (tip != m_lastHoverTooltip) {
      m_lastHoverTooltip = tip;
      if (!tip.isEmpty() && scene() && !scene()->views().isEmpty() && scene()->views().constFirst()->isVisible()) {
        QToolTip::showText(event->screenPos(), tip, scene()->views().constFirst()->viewport());
      } else {
        QToolTip::hideText();
      }
    }
  }
  QGraphicsObject::hoverMoveEvent(event);
}

void PointerGraphNodeItem::hoverLeaveEvent(QGraphicsSceneHoverEvent* event) {
  m_lastHoverTooltip.clear();
  QToolTip::hideText();
  QGraphicsObject::hoverLeaveEvent(event);
}

QVariant PointerGraphNodeItem::itemChange(GraphicsItemChange change, const QVariant& value) {
  if (change == ItemPositionHasChanged && m_cb.onMoved) m_cb.onMoved(this);
  return QGraphicsObject::itemChange(change, value);
}

void PointerGraphNodeItem::mousePressEvent(QGraphicsSceneMouseEvent* event) {
  if (event && event->button() == Qt::LeftButton) {
    if (event->modifiers() & Qt::ShiftModifier) {
      if (m_cb.onToggleExpandedWidth) m_cb.onToggleExpandedWidth(this);
      event->accept();
      return;
    }
    const QPointF p = event->pos();
    const qreal cardW = boundingRect().width();
    if (p.y() >= 0.0 && p.y() <= kHeaderHeight) {
      if (m_isRoot && p.x() >= cardW - 26.0 && m_cb.onUnpinRoot) {
        auto unpinCb = m_cb.onUnpinRoot;
        const QString exprCopy = m_expression;
        QMetaObject::invokeMethod(
            this, [unpinCb = std::move(unpinCb), exprCopy]() { unpinCb(exprCopy); },
            Qt::QueuedConnection);
        event->accept();
        return;
      }
      const qreal orientLeft = cardW - (m_isRoot ? 48.0 : 26.0);
      const qreal orientRight = cardW - (m_isRoot ? 26.0 : 4.0);
      if (p.x() >= orientLeft && p.x() <= orientRight && m_cb.onToggleOrientation) {
        m_cb.onToggleOrientation(this);
        event->accept();
        return;
      }
    }
    if (hitTestHiddenPill(p) && m_cb.onRestoreHidden) {
      m_cb.onRestoreHidden(this);
      event->accept();
      return;
    }
    bool hitDeref = false;
    const int fIdx = hitTestVisibleSlot(p, &hitDeref);
    if (fIdx >= 0 && hitDeref && isExpandableOrPointerField(m_fields[fIdx]) && m_cb.onExpandField) {
      m_cb.onExpandField(m_expression, m_fields[fIdx].name);
      event->accept();
      return;
    }
  }
  QGraphicsObject::mousePressEvent(event);
}

bool PointerGraphNodeItem::handleDoubleClickAt(const QPointF& itemPos) {
  const int fIdx = hitTestVisibleSlot(itemPos, nullptr);
  if (fIdx >= 0 && m_cb.onExpandField) {
    if (isExpandableOrPointerField(m_fields[fIdx])) m_cb.onExpandField(m_expression, m_fields[fIdx].name);
    return true;
  }
  if (m_fields.isEmpty() && m_cb.onExpandNode) {
    m_cb.onExpandNode(m_expression);
    return true;
  }
  return false;
}

void PointerGraphNodeItem::mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) {
  if (event && event->button() == Qt::LeftButton && handleDoubleClickAt(event->pos())) {
    event->accept();
    return;
  }
  QGraphicsObject::mouseDoubleClickEvent(event);
}

void PointerGraphNodeItem::contextMenuEvent(QGraphicsSceneContextMenuEvent* event) {
  if (!event) return;
  QMenu menu;
  const int fIdx = hitTestVisibleSlot(event->pos(), nullptr);
  QAction* expandNodeAct = m_fields.isEmpty()
      ? menu.addAction(QObject::tr("Expand / Reload Node Fields"))
      : nullptr;
  QAction* hideFieldAct = (fIdx >= 0)
      ? menu.addAction(QObject::tr("Hide Field '%1'").arg(m_fields[fIdx].name))
      : nullptr;
  const int hiddenCnt = hiddenFieldCount();
  QAction* showHiddenAct = (hiddenCnt > 0)
      ? menu.addAction(QObject::tr("Show All Hidden Fields (%1)").arg(hiddenCnt))
      : nullptr;
  if (expandNodeAct || hideFieldAct || showHiddenAct) menu.addSeparator();

  QAction* expandWidthAct = menu.addAction(m_displayOptions.expandedWidth
      ? QStringLiteral("Compact Card Width (Shift+Click)")
      : QStringLiteral("Expand Card Width to Fit Values (Shift+Click)"));
  QAction* orientAct = menu.addAction(QObject::tr("Toggle Horizontal / Vertical Layout"));
  QMenu* fmtMenu = menu.addMenu(QObject::tr("Display Format"));
  QAction* fmtAuto = fmtMenu->addAction(QObject::tr("Auto"));
  QAction* fmtHex = fmtMenu->addAction(QObject::tr("Hex (/x)"));
  QAction* fmtDec = fmtMenu->addAction(QObject::tr("Decimal (/d)"));
  QAction* fmtBin = fmtMenu->addAction(QObject::tr("Binary (/b)"));
  for (auto* a : {fmtAuto, fmtHex, fmtDec, fmtBin}) a->setCheckable(true);
  const QString curFmt = m_displayOptions.formatOverride;
  fmtAuto->setChecked(curFmt.isEmpty());
  fmtHex->setChecked(curFmt == QLatin1String("x"));
  fmtDec->setChecked(curFmt == QLatin1String("d"));
  fmtBin->setChecked(curFmt == QLatin1String("b"));

  menu.addSeparator();
  QAction* unpinAct = m_isRoot ? menu.addAction(QObject::tr("Unpin Root (%1)").arg(m_expression)) : nullptr;
  QAction* resetPosAct = menu.addAction(QObject::tr("Reset Card Position"));

  const QString exprCopy = m_expression;
  const QString fieldNameCopy = (fIdx >= 0 && fIdx < m_fields.size()) ? m_fields[fIdx].name : QString();
  const QPointer<PointerGraphNodeItem> self(this);

  QAction* chosen = menu.exec(event->screenPos());
  if (!chosen || !self) return;
  if (chosen == expandNodeAct && m_cb.onExpandNode) m_cb.onExpandNode(exprCopy);
  else if (chosen == hideFieldAct && !fieldNameCopy.isEmpty() && m_cb.onHideField) m_cb.onHideField(self.data(), fieldNameCopy);
  else if (chosen == showHiddenAct && m_cb.onRestoreHidden) m_cb.onRestoreHidden(self.data());
  else if (chosen == expandWidthAct && m_cb.onToggleExpandedWidth) m_cb.onToggleExpandedWidth(self.data());
  else if (chosen == orientAct && m_cb.onToggleOrientation) m_cb.onToggleOrientation(self.data());
  else if (chosen == fmtAuto && m_cb.onSetFormat) m_cb.onSetFormat(self.data(), QString());
  else if (chosen == fmtHex && m_cb.onSetFormat) m_cb.onSetFormat(self.data(), QStringLiteral("x"));
  else if (chosen == fmtDec && m_cb.onSetFormat) m_cb.onSetFormat(self.data(), QStringLiteral("d"));
  else if (chosen == fmtBin && m_cb.onSetFormat) m_cb.onSetFormat(self.data(), QStringLiteral("b"));
  else if (chosen == unpinAct && m_cb.onUnpinRoot) {
    auto unpinCb = m_cb.onUnpinRoot;
    QMetaObject::invokeMethod(
        self.data(), [unpinCb = std::move(unpinCb), exprCopy]() { unpinCb(exprCopy); },
        Qt::QueuedConnection);
  }
  else if (chosen == resetPosAct && m_cb.onResetPos) m_cb.onResetPos(self.data());
  event->accept();
}

}  // namespace gridlock::ui
