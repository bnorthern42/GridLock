/**
 * @file PointerGraphNodeItem.hpp
 * @brief Interactive QGraphicsObject struct/class card item for the 2D Pointer Graph Visualizer.
 */

#pragma once

#include "PointerGraphDialog.hpp"

#include <QGraphicsObject>
#include <QHash>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QVector>
#include <functional>

class QEvent;
class QGraphicsSceneContextMenuEvent;
class QGraphicsSceneHelpEvent;
class QGraphicsSceneHoverEvent;
class QGraphicsSceneMouseEvent;
class QKeyEvent;

namespace gridlock::ui {

class PointerGraphNodeItem;

/**
 * @struct PointerNodeCallbacks
 * @brief Callbacks connecting interactive card gestures back to PointerGraphDialog.
 */
struct PointerNodeCallbacks {
  std::function<void(PointerGraphNodeItem*)> onMoved;
  std::function<void(const QString&)> onExpandNode;
  std::function<void(const QString&, const QString&)> onExpandField;
  std::function<void(const QString&)> onUnpinRoot;
  std::function<void(PointerGraphNodeItem*)> onResetPos;
  std::function<void(PointerGraphNodeItem*, const QString&)> onHideField;
  std::function<void(PointerGraphNodeItem*)> onRestoreHidden;
  std::function<void(PointerGraphNodeItem*)> onToggleOrientation;
  std::function<void(PointerGraphNodeItem*)> onToggleExpandedWidth;
  std::function<void(PointerGraphNodeItem*, const QString&)> onSetFormat;
};

/**
 * @class PointerGraphNodeItem
 * @brief Draggable 2D struct/class card supporting vertical/horizontal layouts,
 *        per-row hover tooltips, Shift+Click width expansion, per-field suppression,
 *        and `/x`, `/d`, `/b` format overrides.
 *
 * @par Rendering & Cache Behavior
 * Uses item-local coordinates rooted at `(0, 0)` for hit-testing field rows and anchor ports,
 * and relies on `QGraphicsItem::DeviceCoordinateCache` invalidated on `ThemeManager::themeModeChanged`
 * or DPR changes so crisp vector text and focus borders re-rasterize cleanly.
 */
class PointerGraphNodeItem : public QGraphicsObject {
  Q_OBJECT
 public:
  enum class PlaceholderState {
    Unexpanded,  ///< `(double-click or expand fields...)`
    Loading,     ///< `(loading fields...)`
    NullPointer, ///< `(null pointer)`
    NoFields     ///< `(no fields / opaque type)`
  };

  PointerGraphNodeItem(QString expr,
                       QString type,
                       QString addr,
                       PointerNodeCallbacks callbacks);

  void updateData(const QString& expr,
                  const QString& type,
                  const QString& addr,
                  const QVector<PointerGraphDialog::StructFieldEntry>& fields);
  void setIsRoot(bool isRoot);
  void setMutatedFields(const QHash<QString, QString>& transitions);
  void setDisplayOptions(const PointerGraphDialog::NodeDisplayOptions& opts);
  void setPlaceholderState(PlaceholderState state);
  void invalidateThemeCache();
  bool triggerKeyboardAction(int key);

  const QString& expression() const { return m_expression; }
  const QString& typeName() const { return m_typeName; }
  const QString& address() const { return m_address; }
  bool isRoot() const { return m_isRoot; }
  PlaceholderState placeholderState() const { return m_placeholderState; }
  QString placeholderStatusText() const;
  const PointerGraphDialog::NodeDisplayOptions& displayOptions() const { return m_displayOptions; }
  const QVector<PointerGraphDialog::StructFieldEntry>& fields() const { return m_fields; }

  QVector<int> visibleFieldIndices() const;
  int hiddenFieldCount() const;
  QString hiddenBadgeText() const;
  QString formattedFieldValue(int fieldIndex) const;
  QString headerText() const;
  QString fieldRowText(int fieldIndex) const;
  QString tooltipForPosition(const QPointF& itemPos) const;
  bool handleDoubleClickAt(const QPointF& itemPos);

  int indexOfField(const QString& fieldName) const;
  QPointF fieldSourceAnchor(const QString& fieldName) const;
  QPointF targetAnchor() const;
  QRectF boundingRect() const override;
  void paint(QPainter* painter, const QStyleOptionGraphicsItem*, QWidget*) override;

 protected:
  bool sceneEvent(QEvent* event) override;
  QVariant itemChange(GraphicsItemChange change, const QVariant& value) override;
  void hoverMoveEvent(QGraphicsSceneHoverEvent* event) override;
  void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override;
  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void contextMenuEvent(QGraphicsSceneContextMenuEvent* event) override;

 private:
  qreal computeEffectiveWidth() const;
  int hitTestVisibleSlot(const QPointF& itemPos, bool* hitDerefBadgeOut = nullptr) const;
  bool hitTestHiddenPill(const QPointF& itemPos) const;

  QString m_expression;
  QString m_typeName;
  QString m_address;
  bool m_isRoot = false;
  PlaceholderState m_placeholderState = PlaceholderState::Unexpanded;
  PointerGraphDialog::NodeDisplayOptions m_displayOptions;
  QVector<PointerGraphDialog::StructFieldEntry> m_fields;
  QHash<QString, QString> m_mutatedTransitions;
  QString m_lastHoverTooltip;
  PointerNodeCallbacks m_cb;
};

}  // namespace gridlock::ui
