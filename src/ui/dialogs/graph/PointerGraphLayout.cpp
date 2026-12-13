/**
 * @file PointerGraphLayout.cpp
 * @brief Implementation of Sugiyama-style layered DAG layout, incremental node placement,
 *        cycle/alias topology analysis, and C/C++ pointer/scalar formatters.
 */

#include "PointerGraphLayout.hpp"

#include "../../../core/managers/ThemeManager.hpp"

#include <QFontMetricsF>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QQueue>
#include <QRegularExpression>
#include <QScrollBar>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

namespace gridlock::ui {

namespace {
QString stripTrailingQualifiers(QString t) {
  t = t.trimmed();
  static const QRegularExpression rxQual(
      QStringLiteral("(?:\\b(?:const|volatile|restrict|__restrict__|__restrict)\\b|&)+\\s*$"));
  while (true) {
    const QString next = QString(t).remove(rxQual).trimmed();
    if (next == t) break;
    t = next;
  }
  return t;
}

bool canReachIndex(int nodeCount, const QVector<QVector<int>>& adj, int startIdx, int goalIdx) {
  if (startIdx < 0 || goalIdx < 0 || startIdx >= nodeCount || goalIdx >= nodeCount) return false;
  QVector<bool> visited(nodeCount, false);
  QQueue<int> queue;
  queue.enqueue(startIdx);
  visited[startIdx] = true;
  while (!queue.isEmpty()) {
    const int cur = queue.dequeue();
    if (cur == goalIdx) return true;
    for (int next : adj[cur]) {
      if (next >= 0 && next < nodeCount && !visited[next]) {
        visited[next] = true;
        queue.enqueue(next);
      }
    }
  }
  return false;
}
}  // namespace

bool isNullPointerValue(const QString& v) {
  const QString t = v.trimmed().section(QLatin1Char(' '), 0, 0).toLower();
  if (t == QLatin1String("nullptr") || t == QLatin1String("null")) return true;
  if (!t.startsWith(QLatin1String("0x"))) return false;
  bool ok = false;
  return t.mid(2).toULongLong(&ok, 16) == 0ULL && ok;
}

bool isPointerTypeString(const QString& rawType) {
  const QString t = stripTrailingQualifiers(rawType);
  return t.endsWith(QLatin1Char('*')) && !t.contains(QStringLiteral("(*)"));
}

bool isVoidPointerType(const QString& rawType) {
  if (!isPointerTypeString(rawType)) return false;
  QString base = stripTrailingQualifiers(rawType);
  base.chop(1);
  base = stripTrailingQualifiers(base);
  if (base.startsWith(QStringLiteral("const "))) base = base.mid(6).trimmed();
  return base == QLatin1String("void");
}

bool isExpandableOrPointerField(const PointerGraphDialog::StructFieldEntry& f) {
  const QString v = f.value.trimmed();
  if (isNullPointerValue(v)) return false;
  return v.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive) ||
         f.type.contains(QLatin1Char('*')) || v.startsWith(QLatin1Char('{'));
}

QString dereferencedTypeName(const QString& rawType) {
  QString t = rawType.trimmed();
  while (t.endsWith(QLatin1Char('*')) || t.endsWith(QLatin1Char(' '))) t.chop(1);
  return t.trimmed();
}

QString formatScalarWithOverride(const QString& rawValue,
                                 const QString& rawType,
                                 const QString& formatOverride) {
  const QString fmt = formatOverride.trimmed().toLower();
  if (fmt.isEmpty()) return rawValue;
  const QString trimmed = rawValue.trimmed();
  if (trimmed.isEmpty() || trimmed.startsWith(QLatin1Char('{')) || trimmed.startsWith(QLatin1Char('"'))) {
    return rawValue;
  }

  const QString tok = trimmed.section(QLatin1Char(' '), 0, 0);
  if (tok.contains(QLatin1Char('.')) && !tok.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)) {
    return rawValue;
  }

  bool ok = false;
  quint64 uval = 0ULL;
  bool isNeg = false;
  qint64 sval = 0LL;

  if (tok.compare(QLatin1String("nullptr"), Qt::CaseInsensitive) == 0 ||
      tok.compare(QLatin1String("null"), Qt::CaseInsensitive) == 0) {
    ok = true;
    uval = 0ULL;
  } else if (tok.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)) {
    uval = tok.mid(2).toULongLong(&ok, 16);
    sval = static_cast<qint64>(uval);
  } else if (tok.startsWith(QStringLiteral("0b"), Qt::CaseInsensitive)) {
    uval = tok.mid(2).toULongLong(&ok, 2);
    sval = static_cast<qint64>(uval);
  } else if (tok.startsWith(QLatin1Char('-'))) {
    sval = tok.toLongLong(&ok, 10);
    isNeg = ok;
    if (rawType.contains(QStringLiteral("8")) || rawType.contains(QStringLiteral("char"))) {
      uval = static_cast<uint8_t>(sval);
    } else if (rawType.contains(QStringLiteral("16")) || rawType.contains(QStringLiteral("short"))) {
      uval = static_cast<uint16_t>(sval);
    } else if (rawType.contains(QStringLiteral("64")) || rawType.contains(QStringLiteral("long"))) {
      uval = static_cast<uint64_t>(sval);
    } else {
      uval = static_cast<uint32_t>(sval);
    }
  } else {
    uval = tok.toULongLong(&ok, 10);
    sval = static_cast<qint64>(uval);
  }
  if (!ok) return rawValue;

  if (fmt == QLatin1String("x")) return QStringLiteral("0x%1").arg(uval, 0, 16);
  if (fmt == QLatin1String("b")) return QStringLiteral("0b%1").arg(uval, 0, 2);
  if (fmt == QLatin1String("d")) {
    const bool isUnsigned = rawType.contains(QStringLiteral("unsigned"), Qt::CaseInsensitive) ||
                            rawType.contains(QStringLiteral("size_t")) ||
                            rawType.contains(QStringLiteral("uint"), Qt::CaseInsensitive) ||
                            rawType.contains(QLatin1Char('*'));
    return (isUnsigned && !isNeg) ? QString::number(uval, 10) : QString::number(sval, 10);
  }
  return rawValue;
}

PointerLayoutResult computeLayeredDagLayout(const QVector<PointerLayoutNode>& nodes,
                                            const QVector<PointerLayoutEdge>& edges,
                                            bool respectPinned,
                                            const PointerLayoutConfig& config) {
  PointerLayoutResult result;
  const int n = nodes.size();
  if (n == 0) return result;
  result.layers.fill(-1, n);
  result.positions.resize(n);

  QVector<QVector<int>> outAdj(n);
  QVector<QVector<PointerLayoutEdge>> inEdges(n), outEdges(n);
  QVector<int> inDegree(n, 0);
  for (const auto& e : edges) {
    if (e.sourceIndex < 0 || e.sourceIndex >= n || e.targetIndex < 0 || e.targetIndex >= n || e.sourceIndex == e.targetIndex) continue;
    outAdj[e.sourceIndex].append(e.targetIndex);
    outEdges[e.sourceIndex].append(e);
    inEdges[e.targetIndex].append(e);
    ++inDegree[e.targetIndex];
  }

  auto runBfsFromSeeds = [&](const QVector<int>& seeds) {
    QQueue<int> q;
    for (int s : seeds) if (result.layers[s] == -1) { result.layers[s] = 0; q.enqueue(s); }
    while (!q.isEmpty()) {
      const int u = q.dequeue();
      for (int v : outAdj[u]) if (result.layers[v] == -1) { result.layers[v] = result.layers[u] + 1; q.enqueue(v); }
    }
  };

  QVector<int> rootSeeds, zeroInSeeds;
  for (int i = 0; i < n; ++i) if (nodes[i].isRoot) rootSeeds.append(i);
  runBfsFromSeeds(rootSeeds);
  for (int i = 0; i < n; ++i) if (result.layers[i] == -1 && inDegree[i] == 0) zeroInSeeds.append(i);
  runBfsFromSeeds(zeroInSeeds);
  for (int i = 0; i < n; ++i) if (result.layers[i] == -1) runBfsFromSeeds({i});

  int maxLayer = 0;
  for (int layer : result.layers) maxLayer = (std::max)(maxLayer, layer);

  QVector<QVector<int>> layerNodes(maxLayer + 1);
  QVector<int> orderInLayer(n, 0);
  for (int i = 0; i < n; ++i) {
    orderInLayer[i] = layerNodes[result.layers[i]].size();
    layerNodes[result.layers[i]].append(i);
  }
  auto refreshLayerOrder = [&](int l) {
    for (int idx = 0; idx < layerNodes[l].size(); ++idx) orderInLayer[layerNodes[l][idx]] = idx;
  };

  const auto quantizeBary = [](double v) -> int64_t {
    return static_cast<int64_t>(std::llround(v * 1000000.0));
  };
  for (int pass = 0; pass < 2; ++pass) {
    for (int l = 1; l <= maxLayer; ++l) {
      QVector<double> bary(n, 0.0);
      for (int v : layerNodes[l]) {
        double sum = 0.0; int count = 0;
        for (const auto& e : inEdges[v]) if (result.layers[e.sourceIndex] < l) {
          sum += static_cast<double>(orderInLayer[e.sourceIndex]) + (std::min)(0.45, (std::max)(0, e.sourceRow) * 0.05);
          ++count;
        }
        bary[v] = (count > 0) ? (sum / count) : static_cast<double>(orderInLayer[v]);
      }
      std::stable_sort(layerNodes[l].begin(), layerNodes[l].end(), [&](int a, int b) {
        const int64_t qa = quantizeBary(bary[a]);
        const int64_t qb = quantizeBary(bary[b]);
        return (qa != qb) ? (qa < qb) : (a < b);
      });
      refreshLayerOrder(l);
    }
    for (int l = maxLayer - 1; l >= 0; --l) {
      QVector<double> bary(n, 0.0);
      for (int u : layerNodes[l]) {
        double sum = 0.0; int count = 0;
        for (const auto& e : outEdges[u]) if (result.layers[e.targetIndex] > l) {
          sum += static_cast<double>(orderInLayer[e.targetIndex]) - (std::min)(0.45, (std::max)(0, e.sourceRow) * 0.05);
          ++count;
        }
        bary[u] = (count > 0) ? (sum / count) : static_cast<double>(orderInLayer[u]);
      }
      std::stable_sort(layerNodes[l].begin(), layerNodes[l].end(), [&](int a, int b) {
        const int64_t qa = quantizeBary(bary[a]);
        const int64_t qb = quantizeBary(bary[b]);
        return (qa != qb) ? (qa < qb) : (a < b);
      });
      refreshLayerOrder(l);
    }
  }

  QVector<qreal> layerX(maxLayer + 1, 0.0), layerHeights(maxLayer + 1, 0.0);
  qreal maxLayerHeight = 0.0;
  for (int l = 0; l <= maxLayer; ++l) {
    if (l > 0) {
      qreal prevMaxW = config.defaultCardWidth;
      for (int u : layerNodes[l - 1]) prevMaxW = (std::max)(prevMaxW, nodes[u].size.width());
      layerX[l] = layerX[l - 1] + prevMaxW + config.layerHorizontalGap;
    }
    qreal totalH = 0.0;
    for (int idx = 0; idx < layerNodes[l].size(); ++idx) {
      totalH += std::max<qreal>(60.0, nodes[layerNodes[l][idx]].size.height());
      if (idx + 1 < layerNodes[l].size()) totalH += config.verticalSiblingGap;
    }
    layerHeights[l] = totalH;
    maxLayerHeight = (std::max)(maxLayerHeight, totalH);
  }

  for (int l = 0; l <= maxLayer; ++l) {
    qreal y = std::max<qreal>(0.0, (maxLayerHeight - layerHeights[l]) * 0.5);
    for (int u : layerNodes[l]) {
      result.positions[u] = (respectPinned && nodes[u].isPinned) ? nodes[u].currentPos : QPointF(layerX[l], y);
      y += std::max<qreal>(60.0, nodes[u].size.height()) + config.verticalSiblingGap;
    }
  }
  return result;
}

QPointF computeIncrementalNodePosition(bool hasParent, const QPointF& parentPos, const QSizeF& parentSize,
                                       const QSizeF& newNodeSize, const QVector<QRectF>& occupiedRects,
                                       const PointerLayoutConfig& config) {
  const qreal cardW = (std::max)(config.defaultCardWidth, newNodeSize.width());
  const qreal cardH = std::max<qreal>(60.0, newNodeSize.height());
  const qreal candX = hasParent ? (parentPos.x() + (std::max)(config.defaultCardWidth, parentSize.width()) + config.layerHorizontalGap) : 0.0;
  qreal candY = hasParent ? parentPos.y() : 0.0;
  const qreal padX = 12.0, padY = config.verticalSiblingGap * 0.5;
  for (int guard = 0; guard < 256; ++guard) {
    const QRectF candidate(candX - padX, candY - padY, cardW + 2.0 * padX, cardH + 2.0 * padY);
    qreal pushBottom = -1.0; bool collided = false;
    for (const QRectF& occ : occupiedRects) if (candidate.intersects(occ)) { collided = true; pushBottom = (std::max)(pushBottom, occ.bottom()); }
    if (!collided) break;
    candY = pushBottom + config.verticalSiblingGap;
  }
  return QPointF(candX, candY);
}

AliasCycleAnalysis analyzeCyclesAndAliases(int nodeCount, const QVector<PointerLayoutEdge>& edges,
                                           const QVector<QPointF>& nodePositions) {
  AliasCycleAnalysis out;
  out.edgeIsCycleOrAlias.fill(false, edges.size());
  out.nodeInDegree.fill(0, nodeCount);
  if (nodeCount <= 0 || edges.isEmpty()) return out;

  QVector<QVector<int>> adj(nodeCount);
  for (const auto& e : edges) if (e.sourceIndex >= 0 && e.sourceIndex < nodeCount && e.targetIndex >= 0 && e.targetIndex < nodeCount) {
    adj[e.sourceIndex].append(e.targetIndex); ++out.nodeInDegree[e.targetIndex];
  }
  QSet<int> primaryTargetSeen;
  for (int i = 0; i < edges.size(); ++i) {
    const int src = edges[i].sourceIndex, dst = edges[i].targetIndex;
    if (src < 0 || src >= nodeCount || dst < 0 || dst >= nodeCount) continue;
    const bool isSelfLoop = (src == dst);
    const qreal srcX = (src < nodePositions.size()) ? nodePositions[src].x() : 0.0;
    const qreal dstX = (dst < nodePositions.size()) ? nodePositions[dst].x() : 0.0;
    const bool isBackEdge = !isSelfLoop && (dstX <= srcX) && canReachIndex(nodeCount, adj, dst, src);
    const bool isSecondaryAlias = primaryTargetSeen.contains(dst);
    if (!isSelfLoop && !isBackEdge) primaryTargetSeen.insert(dst);
    const bool flagged = isSelfLoop || isBackEdge || isSecondaryAlias;
    out.edgeIsCycleOrAlias[i] = flagged;
    if (flagged) out.anyCycleOrAlias = true;
  }
  return out;
}

QSet<int> findUnreachableNonRootNodes(int nodeCount, const QSet<int>& rootIndices,
                                      const QVector<PointerLayoutEdge>& edges) {
  QSet<int> unreachable;
  if (nodeCount <= 0) return unreachable;
  QVector<QVector<int>> adj(nodeCount);
  for (const auto& e : edges) if (e.sourceIndex >= 0 && e.sourceIndex < nodeCount && e.targetIndex >= 0 && e.targetIndex < nodeCount) {
    adj[e.sourceIndex].append(e.targetIndex);
  }
  QVector<bool> reachable(nodeCount, false);
  QQueue<int> q;
  for (int r : rootIndices) if (r >= 0 && r < nodeCount && !reachable[r]) { reachable[r] = true; q.enqueue(r); }
  while (!q.isEmpty()) {
    const int cur = q.dequeue();
    for (int nxt : adj[cur]) if (!reachable[nxt]) { reachable[nxt] = true; q.enqueue(nxt); }
  }
  for (int i = 0; i < nodeCount; ++i) if (!reachable[i] && !rootIndices.contains(i)) unreachable.insert(i);
  return unreachable;
}

namespace {
constexpr qreal kMinZoom = 0.25;
constexpr qreal kMaxZoom = 2.50;
constexpr qreal kMinimapW = 160.0;
constexpr qreal kMinimapH = 110.0;
constexpr qreal kMinimapMargin = 12.0;
}  // namespace

PointerGraphEdgeItem::PointerGraphEdgeItem(PointerGraphNodeItem* src, QString fieldName, PointerGraphNodeItem* dst)
    : m_source(src), m_fieldName(std::move(fieldName)), m_target(dst) {
  setZValue(-1.0);
  updateGeometry();
}

void PointerGraphEdgeItem::setTargetNode(PointerGraphNodeItem* dst) { m_target = dst; updateGeometry(); }
void PointerGraphEdgeItem::setCycleOrAlias(bool flag) { m_isCycleOrAlias = flag; update(); }

void PointerGraphEdgeItem::updateGeometry() {
  if (!m_source || !m_target) return;
  const QPointF p1 = m_source->fieldSourceAnchor(m_fieldName), p2 = m_target->targetAnchor();
  QPainterPath path(p1);
  if (p2.x() >= p1.x() + 20.0) {
    const qreal dx = (p2.x() - p1.x()) * 0.5;
    path.cubicTo(QPointF(p1.x() + dx, p1.y()), QPointF(p2.x() - dx, p2.y()), p2);
  } else {
    const qreal archY = (std::max)(m_source->sceneBoundingRect().bottom(), m_target->sceneBoundingRect().bottom()) + 75.0;
    path.cubicTo(QPointF(p1.x() + 65.0, archY), QPointF(p2.x() - 65.0, archY), p2);
  }
  m_midPoint = path.pointAtPercent(0.5);
  setPath(path);
  update();
}

void PointerGraphEdgeItem::paint(QPainter* painter, const QStyleOptionGraphicsItem*, QWidget*) {
  painter->setRenderHint(QPainter::Antialiasing, true);
  const auto pal = core::ThemeManager::activePalette();
  const QColor edgeColor(m_isCycleOrAlias ? pal.warningHex : pal.infoHex);
  painter->setPen(QPen(edgeColor, m_isCycleOrAlias ? 2.2 : 1.7, m_isCycleOrAlias ? Qt::DashLine : Qt::SolidLine));
  painter->setBrush(Qt::NoBrush);
  painter->drawPath(path());

  const QPointF p2 = m_target ? m_target->targetAnchor() : QPointF();
  QPolygonF arrow;
  arrow << p2 << QPointF(p2.x() - 8.0, p2.y() - 4.5) << QPointF(p2.x() - 8.0, p2.y() + 4.5);
  painter->setPen(Qt::NoPen);
  painter->setBrush(edgeColor);
  painter->drawPolygon(arrow);

  if (m_isCycleOrAlias) {
    QFont f = core::ThemeManager::uiFont();
    if (f.pointSizeF() > 0.0) f.setPointSizeF((std::max)(7.5, f.pointSizeF() - 1.5));
    f.setBold(true);
    painter->setFont(f);
    const QString label = QStringLiteral("CYCLE / SHARED ALIAS");
    const QFontMetricsF fm(f);
    const qreal pillW = fm.horizontalAdvance(label) + 14.0;
    const qreal pillH = (std::max)(18.0, fm.height() + 4.0);
    const QRectF pill(m_midPoint.x() - pillW * 0.5, m_midPoint.y() - pillH * 0.5, pillW, pillH);
    painter->setPen(QPen(QColor(pal.warningHex), 1.0));
    painter->setBrush(QColor(pal.warningBgHex));
    painter->drawRoundedRect(pill, 4.0, 4.0);
    painter->setPen(QColor(pal.warningHex));
    painter->drawText(pill, Qt::AlignCenter, label);
  }
}

PointerGraphView::PointerGraphView(QGraphicsScene* scene, QWidget* parent)
    : QGraphicsView(scene, parent) {
  setFocusPolicy(Qt::StrongFocus);
  setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
  setDragMode(QGraphicsView::ScrollHandDrag);
  setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
  setResizeAnchor(QGraphicsView::AnchorViewCenter);
  setViewportUpdateMode(QGraphicsView::FullViewportUpdate);
  setProperty("emptyStateText",
              tr("No pointer or struct nodes graphed yet.\nEnter a variable or pointer expression above and click Graph Expression.\nUse Tab to cycle nodes, Enter to dereference, Arrow keys to pan, and Ctrl+/-/0 to zoom."));
  if (scene) connect(scene, &QGraphicsScene::changed, viewport(), QOverload<>::of(&QWidget::update));
}

void PointerGraphView::setZoomFactor(double factor) {
  const double clamped = std::clamp(factor, static_cast<double>(kMinZoom), static_cast<double>(kMaxZoom));
  const double cur = zoomFactor();
  if (cur <= 0.0) return;
  const double ratio = clamped / cur;
  if (std::abs(ratio - 1.0) > 1e-4) { scale(ratio, ratio); viewport()->update(); }
}

bool PointerGraphView::cycleFocusedNode(bool forward) {
  if (!scene()) return false;
  QVector<PointerGraphNodeItem*> nodes;
  for (QGraphicsItem* gi : scene()->items()) {
    if (auto* n = dynamic_cast<PointerGraphNodeItem*>(gi)) nodes.append(n);
  }
  if (nodes.isEmpty()) return false;
  std::sort(nodes.begin(), nodes.end(), [](const PointerGraphNodeItem* a, const PointerGraphNodeItem* b) {
    const QPointF pa = a->scenePos(), pb = b->scenePos();
    if (std::abs(pa.x() - pb.x()) > 12.0) return pa.x() < pb.x();
    if (std::abs(pa.y() - pb.y()) > 12.0) return pa.y() < pb.y();
    return a->expression() < b->expression();
  });
  int curIdx = -1;
  QGraphicsItem* curFocus = scene()->focusItem();
  for (int i = 0; i < nodes.size(); ++i) {
    if (nodes[i] == curFocus) { curIdx = i; break; }
  }
  if (curIdx < 0) {
    for (int i = 0; i < nodes.size(); ++i) {
      if (nodes[i]->isSelected()) { curIdx = i; break; }
    }
  }
  const int n = static_cast<int>(nodes.size());
  const int nextIdx = (curIdx < 0) ? (forward ? 0 : n - 1)
                                   : (forward ? (curIdx + 1) % n : (curIdx - 1 + n) % n);
  scene()->clearSelection();
  PointerGraphNodeItem* target = nodes[nextIdx];
  target->setSelected(true);
  target->setFocus(Qt::TabFocusReason);
  ensureVisible(target, 28, 28);
  viewport()->update();
  return true;
}

bool PointerGraphView::focusNextPrevChild(bool next) {
  if (cycleFocusedNode(next)) return true;
  return QGraphicsView::focusNextPrevChild(next);
}

void PointerGraphView::keyPressEvent(QKeyEvent* event) {
  if (!event) return;
  const int key = event->key();
  const auto mods = event->modifiers();
  if (mods & Qt::ControlModifier) {
    if (key == Qt::Key_Plus || key == Qt::Key_Equal) { setZoomFactor(zoomFactor() * 1.15); event->accept(); return; }
    if (key == Qt::Key_Minus) { setZoomFactor(zoomFactor() / 1.15); event->accept(); return; }
    if (key == Qt::Key_0) { setZoomFactor(1.0); event->accept(); return; }
  }
  if (key == Qt::Key_Tab || key == Qt::Key_Backtab) {
    const bool forward = (key == Qt::Key_Tab) && !(mods & Qt::ShiftModifier);
    if (cycleFocusedNode(forward)) { event->accept(); return; }
  }
  const int panStep = (mods & Qt::ShiftModifier) ? 120 : 48;
  if (key == Qt::Key_Left && horizontalScrollBar()) {
    horizontalScrollBar()->setValue(horizontalScrollBar()->value() - panStep); event->accept(); return;
  }
  if (key == Qt::Key_Right && horizontalScrollBar()) {
    horizontalScrollBar()->setValue(horizontalScrollBar()->value() + panStep); event->accept(); return;
  }
  if (key == Qt::Key_Up && verticalScrollBar()) {
    verticalScrollBar()->setValue(verticalScrollBar()->value() - panStep); event->accept(); return;
  }
  if (key == Qt::Key_Down && verticalScrollBar()) {
    verticalScrollBar()->setValue(verticalScrollBar()->value() + panStep); event->accept(); return;
  }
  if (key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_Space ||
      key == Qt::Key_Delete || key == Qt::Key_Backspace) {
    if (scene()) {
      auto* node = dynamic_cast<PointerGraphNodeItem*>(scene()->focusItem());
      if (!node) {
        for (QGraphicsItem* gi : scene()->selectedItems()) {
          if ((node = dynamic_cast<PointerGraphNodeItem*>(gi))) break;
        }
      }
      if (node && node->triggerKeyboardAction(key)) { event->accept(); return; }
    }
  }
  QGraphicsView::keyPressEvent(event);
}

QRectF PointerGraphView::minimapViewportRect() const {
  if (!viewport() || viewport()->width() < 220 || viewport()->height() < 150) return QRectF();
  if (!scene() || scene()->items().isEmpty()) return QRectF();
  return QRectF(viewport()->width() - kMinimapW - kMinimapMargin,
                viewport()->height() - kMinimapH - kMinimapMargin, kMinimapW, kMinimapH);
}

QRectF PointerGraphView::computeWorldBounds() const {
  if (!scene()) return QRectF(0.0, 0.0, 1.0, 1.0);
  QRectF world = scene()->itemsBoundingRect();
  const QRectF cam = mapToScene(viewport()->rect()).boundingRect();
  return (world.isEmpty() ? cam : world.united(cam)).adjusted(-40.0, -40.0, 40.0, 40.0);
}

QPointF PointerGraphView::minimapPointToScene(const QPointF& viewPos) const {
  const QRectF mm = minimapViewportRect().adjusted(6.0, 6.0, -6.0, -6.0), world = computeWorldBounds();
  if (mm.isEmpty() || world.width() <= 0.0 || world.height() <= 0.0) return QPointF();
  const qreal s = (std::min)(mm.width() / world.width(), mm.height() / world.height());
  const qreal ox = mm.left() + (mm.width() - world.width() * s) * 0.5;
  const qreal oy = mm.top() + (mm.height() - world.height() * s) * 0.5;
  return QPointF(world.left() + (viewPos.x() - ox) / s, world.top() + (viewPos.y() - oy) / s);
}

void PointerGraphView::wheelEvent(QWheelEvent* event) {
  if (!event) return;
  const int dy = (event->angleDelta().y() != 0) ? event->angleDelta().y() : event->pixelDelta().y();
  if (dy != 0) setZoomFactor(zoomFactor() * ((dy > 0) ? 1.15 : (1.0 / 1.15)));
  event->accept();
}

void PointerGraphView::paintEvent(QPaintEvent* event) {
  QGraphicsView::paintEvent(event);
  if (!viewport()) return;
  const auto pal = core::ThemeManager::activePalette();

  if (!scene() || scene()->items().isEmpty()) {
    QPainter ep(viewport());
    ep.setPen(QColor(pal.mutedTextHex));
    ep.setFont(core::ThemeManager::uiFont());
    ep.drawText(viewport()->rect().adjusted(24, 24, -24, -24),
                Qt::AlignCenter | Qt::TextWordWrap,
                property("emptyStateText").toString());
    return;
  }

  const QRectF mm = minimapViewportRect();
  if (mm.isEmpty()) return;

  QPainter p(viewport());
  p.setRenderHint(QPainter::Antialiasing, true);
  QColor mmBg(pal.canvasHex);
  mmBg.setAlpha(225);
  p.setPen(QPen(QColor(pal.borderHex), 1.1));
  p.setBrush(mmBg);
  p.drawRoundedRect(mm, 6.0, 6.0);

  const QRectF inner = mm.adjusted(6.0, 6.0, -6.0, -6.0), world = computeWorldBounds();
  if (world.width() <= 0.0 || world.height() <= 0.0) return;
  const qreal s = (std::min)(inner.width() / world.width(), inner.height() / world.height());
  const qreal ox = inner.left() + (inner.width() - world.width() * s) * 0.5;
  const qreal oy = inner.top() + (inner.height() - world.height() * s) * 0.5;
  auto mapRect = [&](const QRectF& r) {
    return QRectF(ox + (r.left() - world.left()) * s, oy + (r.top() - world.top()) * s,
                  std::max<qreal>(3.0, r.width() * s), std::max<qreal>(2.5, r.height() * s));
  };

  p.save();
  p.setClipRect(inner);
  for (QGraphicsItem* item : scene()->items()) {
    if (auto* node = dynamic_cast<PointerGraphNodeItem*>(item)) {
      p.setPen(QPen(QColor(node->isRoot() ? pal.warningHex : pal.infoHex), 1.0));
      p.setBrush(QColor(pal.headerHex));
      p.drawRoundedRect(mapRect(node->sceneBoundingRect()), 1.5, 1.5);
    }
  }
  QColor camFill(pal.accentHex);
  camFill.setAlpha(42);
  p.setPen(QPen(QColor(pal.accentHex), 1.4));
  p.setBrush(camFill);
  p.drawRect(mapRect(mapToScene(viewport()->rect()).boundingRect()).intersected(inner));
  p.restore();
}

void PointerGraphView::mousePressEvent(QMouseEvent* event) {
  if (event && event->button() == Qt::LeftButton && minimapViewportRect().contains(event->position())) {
    m_panningMinimap = true;
    centerOn(minimapPointToScene(event->position()));
    viewport()->update();
    event->accept();
    return;
  }
  QGraphicsView::mousePressEvent(event);
}

void PointerGraphView::mouseDoubleClickEvent(QMouseEvent* event) {
  if (event && event->button() == Qt::LeftButton) {
    if (minimapViewportRect().contains(event->position())) { event->accept(); return; }
    const QPoint viewPos = event->position().toPoint();
    for (QGraphicsItem* gi : items(viewPos)) {
      if (auto* node = dynamic_cast<PointerGraphNodeItem*>(gi)) {
        if (node->handleDoubleClickAt(node->mapFromScene(mapToScene(viewPos)))) { event->accept(); return; }
        break;
      }
    }
  }
  QGraphicsView::mouseDoubleClickEvent(event);
}

void PointerGraphView::mouseMoveEvent(QMouseEvent* event) {
  if (event && m_panningMinimap) {
    centerOn(minimapPointToScene(event->position()));
    viewport()->update();
    event->accept();
    return;
  }
  QGraphicsView::mouseMoveEvent(event);
}

void PointerGraphView::mouseReleaseEvent(QMouseEvent* event) {
  if (event && m_panningMinimap && event->button() == Qt::LeftButton) {
    m_panningMinimap = false;
    event->accept();
    return;
  }
  QGraphicsView::mouseReleaseEvent(event);
}

}  // namespace gridlock::ui
