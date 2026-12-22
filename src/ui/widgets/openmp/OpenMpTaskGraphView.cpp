/**
 * @file OpenMpTaskGraphView.cpp
 * @brief Lightweight theme-aware QPainter DAG canvas for OpenMP tasks and depend(in|out|inout) blockers.
 */

#include "OpenMpTaskWidget.hpp"

#include "../../../core/managers/ThemeManager.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include <QColor>
#include <QFont>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPen>

namespace gridlock::ui {

OpenMpTaskGraphView::OpenMpTaskGraphView(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("openMpTaskGraphView"));
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    setMouseTracking(false);
}

QSize OpenMpTaskGraphView::sizeHint() const {
    QFont smallF = gridlock::core::ThemeManager::codeFont();
    smallF.setPointSizeF((std::max)(7.5, smallF.pointSizeF() - 1.0));
    const QFontMetrics fm(smallF);
    const int minH = (std::max)(156, fm.height() * 8 + 40);
    return QSize(420, minH);
}

QSize OpenMpTaskGraphView::minimumSizeHint() const {
    QFont smallF = gridlock::core::ThemeManager::codeFont();
    smallF.setPointSizeF((std::max)(7.5, smallF.pointSizeF() - 1.0));
    const QFontMetrics fm(smallF);
    const int minH = (std::max)(116, fm.height() * 5 + 32);
    return QSize(180, minH);
}

double OpenMpTaskGraphView::minRenderedNodeHeight() const {
    if (m_nodeRects.isEmpty()) return 0.0;
    double minH = m_nodeRects.first().rect.height();
    for (const auto& nl : std::as_const(m_nodeRects)) {
        minH = (std::min)(minH, nl.rect.height());
    }
    return minH;
}

void OpenMpTaskGraphView::setTaskGraph(const QVector<gridlock::core::hpc::OmpTaskInfo>& tasks,
                                       const OmpTaskGraphSummary& summary) {
    m_tasks = tasks;
    m_summary = summary;
    m_taskIndexById.clear();
    m_taskIndexById.reserve(m_tasks.size());
    for (qsizetype i = 0; i < m_tasks.size(); ++i) {
        m_taskIndexById.insert(m_tasks.at(i).taskId, i);
    }
    recomputeLayout();
    if (m_selectedTaskId != 0ULL && !m_rectByTaskId.contains(m_selectedTaskId)) {
        m_selectedTaskId = 0;
    }
    update();
}

void OpenMpTaskGraphView::setSelectedTaskId(uint64_t taskId) {
    if (m_selectedTaskId == taskId) return;
    m_selectedTaskId = taskId;
    update();
}

void OpenMpTaskGraphView::refreshLayout() {
    recomputeLayout();
    update();
}

void OpenMpTaskGraphView::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    recomputeLayout();
}

void OpenMpTaskGraphView::recomputeLayout() {
    m_nodeRects.clear();
    m_rectByTaskId.clear();
    if (m_tasks.isEmpty()) return;

    // Assign topological layers from parent-child and dependency edges (bounded for safety).
    QHash<uint64_t, int> layerById;
    for (const auto& tk : std::as_const(m_tasks)) layerById.insert(tk.taskId, 0);

    const int maxPasses = (std::min)(static_cast<int>(m_tasks.size()), 12);
    for (int pass = 0; pass < maxPasses; ++pass) {
        bool changed = false;
        auto relax = [&](const QVector<OmpTaskGraphEdge>& edges) {
            for (const auto& e : edges) {
                if (!layerById.contains(e.fromTaskId) || !layerById.contains(e.toTaskId)) continue;
                if (e.fromTaskId == e.toTaskId) continue;
                const int nextLayer = (std::min)(layerById.value(e.fromTaskId) + 1, 8);
                if (nextLayer > layerById.value(e.toTaskId)) {
                    layerById[e.toTaskId] = nextLayer;
                    changed = true;
                }
            }
        };
        relax(m_summary.parentEdges);
        relax(m_summary.dependencyEdges);
        if (!changed) break;
    }

    QHash<int, QVector<uint64_t>> columns;
    int maxLayer = 0;
    for (const auto& tk : std::as_const(m_tasks)) {
        const int l = layerById.value(tk.taskId, 0);
        maxLayer = (std::max)(maxLayer, l);
        columns[l].append(tk.taskId);
    }

    QFont smallF = gridlock::core::ThemeManager::codeFont();
    smallF.setPointSizeF((std::max)(7.5, smallF.pointSizeF() - 1.0));
    const QFontMetrics fm(smallF);
    const double minNodeH = static_cast<double>((std::max)(36, fm.height() * 2 + 14));
    const double maxNodeH = static_cast<double>((std::max)(52, fm.height() * 2 + 24));

    const int viewW = (width() > 0) ? width() : sizeHint().width();
    const int viewH = (height() > 0) ? height() : sizeHint().height();
    const double padX = 12.0;
    const double padY = 8.0;
    const int colCount = maxLayer + 1;
    const double availW = (std::max)(40.0, static_cast<double>(viewW) - 2.0 * padX);
    const double colStep = availW / static_cast<double>(colCount);
    const double maxColNodeW = (std::max)(48.0, colStep - 16.0);
    const double nodeW = (std::min)(maxColNodeW, 184.0);

    for (int c = 0; c <= maxLayer; ++c) {
        const QVector<uint64_t> ids = columns.value(c);
        const int rows = (std::max)(1, static_cast<int>(ids.size()));
        const double availH = (std::max)(minNodeH * rows + 6.0 * (rows - 1),
                                         static_cast<double>(viewH) - 2.0 * padY);
        const double rowStep = availH / static_cast<double>(rows);
        const double nodeH = (std::max)(minNodeH, (std::min)(rowStep - 8.0, maxNodeH));
        const double x = padX + c * colStep + (std::max)(0.0, (colStep - nodeW) * 0.5);

        for (int r = 0; r < ids.size(); ++r) {
            const double y = padY + r * rowStep + (std::max)(0.0, (rowStep - nodeH) * 0.5);
            const QRectF rect(x, y, nodeW, nodeH);
            m_nodeRects.append(NodeLayout{ids.at(r), rect, c});
            m_rectByTaskId.insert(ids.at(r), rect);
        }
    }
}

void OpenMpTaskGraphView::paintEvent(QPaintEvent* /*event*/) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const auto pal = gridlock::core::ThemeManager::activePalette();
    p.fillRect(rect(), QColor(pal.canvasHex));

    const QFont codeF = gridlock::core::ThemeManager::codeFont();
    QFont smallF = codeF;
    smallF.setPointSizeF((std::max)(7.5, codeF.pointSizeF() - 1.0));
    p.setFont(smallF);

    if (m_tasks.isEmpty()) {
        p.setPen(QColor(pal.mutedTextHex));
        p.drawText(rect(), Qt::AlignCenter, tr("No active, suspended, or queued OpenMP tasks"));
        return;
    }

    auto drawEdge = [&](const OmpTaskGraphEdge& e, const QColor& color, Qt::PenStyle style, const QString& tag) {
        if (!m_rectByTaskId.contains(e.fromTaskId) || !m_rectByTaskId.contains(e.toTaskId)) return;
        const QRectF rFrom = m_rectByTaskId.value(e.fromTaskId);
        const QRectF rTo = m_rectByTaskId.value(e.toTaskId);
        const QPointF p1(rFrom.right(), rFrom.center().y());
        const QPointF p2(rTo.left(), rTo.center().y());

        QPen pen(color, e.isUnmetBlocker ? 1.8 : 1.2, style);
        p.setPen(pen);
        QPainterPath path;
        path.moveTo(p1);
        const double midX = (p1.x() + p2.x()) * 0.5;
        path.cubicTo(QPointF(midX, p1.y()), QPointF(midX, p2.y()), p2);
        p.drawPath(path);

        // Compact arrowhead at target node edge.
        const double angle = std::atan2(p2.y() - p1.y(), (std::max)(1.0, p2.x() - p1.x()));
        constexpr double kArrow = 6.0;
        const QPointF a1 = p2 - QPointF(std::cos(angle - 0.45) * kArrow, std::sin(angle - 0.45) * kArrow);
        const QPointF a2 = p2 - QPointF(std::cos(angle + 0.45) * kArrow, std::sin(angle + 0.45) * kArrow);
        p.drawLine(p2, a1);
        p.drawLine(p2, a2);

        if (!tag.isEmpty()) {
            const QPointF labelPt((p1.x() + p2.x()) * 0.5 - 16.0, (p1.y() + p2.y()) * 0.5 - 3.0);
            p.setPen(color);
            p.drawText(labelPt, tag);
        }
    };

    const QColor parentEdgeColor(pal.mutedTextHex);
    const QColor depOkColor(pal.accentHex);
    const QColor depBlockedColor(pal.errorHex);
    for (const auto& pe : std::as_const(m_summary.parentEdges)) {
        drawEdge(pe, parentEdgeColor, Qt::DashLine, QString());
    }
    for (const auto& de : std::as_const(m_summary.dependencyEdges)) {
        const QString tag = OpenMpTaskWidget::dependKindLabel(de.dependKind);
        drawEdge(de, de.isUnmetBlocker ? depBlockedColor : depOkColor, Qt::SolidLine, tag);
    }

    const QColor activeBorder(pal.successHex);
    const QColor suspBorder(pal.warningHex);
    const QColor queuedBorder(pal.infoHex);
    const QColor blockedBorder(pal.errorHex);
    const QColor nodeFill(pal.headerHex);
    const QColor textCol(pal.textHex);
    const QColor accentCol(pal.accentHex);
    const QFontMetrics fm(smallF);

    for (const auto& nl : std::as_const(m_nodeRects)) {
        const auto idxIt = m_taskIndexById.constFind(nl.taskId);
        if (idxIt == m_taskIndexById.constEnd() || idxIt.value() < 0 || idxIt.value() >= m_tasks.size()) continue;
        const gridlock::core::hpc::OmpTaskInfo* tk = &m_tasks.at(idxIt.value());
        const bool isBlocked = m_summary.unmetBlockersByTaskId.contains(tk->taskId);
        const auto cat = OpenMpTaskWidget::classifyTaskState(tk->state);

        QColor border = activeBorder;
        if (isBlocked) border = blockedBorder;
        else if (cat == OmpTaskStateCategory::Suspended) border = suspBorder;
        else if (cat == OmpTaskStateCategory::Queued) border = queuedBorder;

        const bool selected = (m_selectedTaskId == tk->taskId);
        p.setBrush(nodeFill);
        p.setPen(QPen(selected ? accentCol : border, selected ? 2.2 : 1.4));
        p.drawRoundedRect(nl.rect, 4.0, 4.0);

        const QString flags = OpenMpTaskWidget::formatTaskFlags(*tk);
        const QString title = QStringLiteral("#%1 %2").arg(tk->taskId).arg(tk->label);
        const QString sub = QStringLiteral("%1 %2").arg(tk->state).arg(flags).trimmed();
        const int innerW = (std::max)(24, static_cast<int>(nl.rect.width()) - 12);
        const double lineH = static_cast<double>(fm.height() + 2);
        const double topY = nl.rect.top() + (std::max)(3.0, (nl.rect.height() - lineH * 2.0) * 0.5);
        const QRectF topLine(nl.rect.left() + 6.0, topY, innerW, lineH);
        const QRectF botLine(nl.rect.left() + 6.0, topY + lineH, innerW, lineH);

        p.setPen(textCol);
        p.drawText(topLine, Qt::AlignLeft | Qt::AlignVCenter, fm.elidedText(title, Qt::ElideRight, innerW));
        p.setPen(border);
        p.drawText(botLine, Qt::AlignLeft | Qt::AlignVCenter, fm.elidedText(sub, Qt::ElideRight, innerW));
    }
    if (hasFocus()) {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(accentCol, 2.0));
        p.drawRect(rect().adjusted(1, 1, -1, -1));
    }
}

void OpenMpTaskGraphView::keyPressEvent(QKeyEvent* event) {
    if (!event || m_nodeRects.isEmpty()) {
        QWidget::keyPressEvent(event);
        return;
    }
    int curIdx = -1;
    for (int i = 0; i < m_nodeRects.size(); ++i) {
        if (m_nodeRects.at(i).taskId == m_selectedTaskId) {
            curIdx = i;
            break;
        }
    }
    switch (event->key()) {
        case Qt::Key_Right:
        case Qt::Key_Down: {
            const int nextIdx = (curIdx < 0) ? 0 : (curIdx + 1) % m_nodeRects.size();
            setSelectedTaskId(m_nodeRects.at(nextIdx).taskId);
            event->accept();
            return;
        }
        case Qt::Key_Left:
        case Qt::Key_Up: {
            const int prevIdx = (curIdx <= 0) ? (m_nodeRects.size() - 1) : (curIdx - 1);
            setSelectedTaskId(m_nodeRects.at(prevIdx).taskId);
            event->accept();
            return;
        }
        case Qt::Key_Return:
        case Qt::Key_Enter:
        case Qt::Key_Space:
            if (m_selectedTaskId != 0) {
                emit taskNodeClicked(static_cast<quint64>(m_selectedTaskId));
                event->accept();
                return;
            }
            break;
        case Qt::Key_Escape:
            setSelectedTaskId(0);
            event->accept();
            return;
        default:
            break;
    }
    QWidget::keyPressEvent(event);
}

void OpenMpTaskGraphView::mousePressEvent(QMouseEvent* event) {
    if (event && event->button() == Qt::LeftButton) {
        const QPointF pt = event->position();
        for (const auto& nl : std::as_const(m_nodeRects)) {
            if (nl.rect.contains(pt)) {
                setSelectedTaskId(nl.taskId);
                emit taskNodeClicked(static_cast<quint64>(nl.taskId));
                event->accept();
                return;
            }
        }
    }
    QWidget::mousePressEvent(event);
}

}  // namespace gridlock::ui
