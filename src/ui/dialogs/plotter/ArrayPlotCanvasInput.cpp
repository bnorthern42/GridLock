/**
 * @file ArrayPlotCanvasInput.cpp
 * @brief Mouse zoom/hover and keyboard sample-cursor/zoom interaction for ArrayPlotCanvas.
 */

#include "ArrayPlotCanvas.hpp"
#include "ArrayPlotDialog.hpp"

#include <algorithm>
#include <cmath>

namespace gridlock::ui {

void ArrayPlotCanvas::mousePressEvent(QMouseEvent* event) {
    if (!event || !m_owner) return;
    const QRect plotRect = plotAreaRect();
    if (event->button() == Qt::LeftButton && plotRect.contains(event->pos()) &&
        (!m_owner->currentSamples().isEmpty() || !m_owner->rankOverlays().isEmpty())) {
        m_isDraggingZoom = true;
        m_dragStartPos = event->pos();
        m_dragCurrentPos = event->pos();
        update();
    }
    QWidget::mousePressEvent(event);
}

void ArrayPlotCanvas::mouseMoveEvent(QMouseEvent* event) {
    if (!event || !m_owner) return;
    m_hoverPos = event->pos();
    const QRect plotRect = plotAreaRect();

    if (m_isDraggingZoom) {
        m_dragCurrentPos = QPoint(std::clamp(event->pos().x(), plotRect.left(), plotRect.right()),
                                  std::clamp(event->pos().y(), plotRect.top(), plotRect.bottom()));
    }

    const QVector<double>& samples = m_owner->currentSamples();
    if (!plotRect.contains(m_hoverPos) || samples.isEmpty()) {
        update();
        return;
    }

    const bool is2D = (m_owner->plotMode() == ArrayPlotDialog::PlotMode::Heatmap2D || m_owner->rows() > 1);
    if (is2D) {
        const auto [colMin, colMax] = visibleXRange();
        const auto [rowMin, rowMax] = visibleYRange();
        const int visCols = (std::max)(1, colMax - colMin + 1);
        const int visRows = (std::max)(1, rowMax - rowMin + 1);
        const int c = std::clamp(colMin + ((m_hoverPos.x() - plotRect.left()) * visCols) / plotRect.width(),
                                 colMin, colMax);
        const int r = std::clamp(rowMin + ((m_hoverPos.y() - plotRect.top()) * visRows) / plotRect.height(),
                                 rowMin, rowMax);
        const qsizetype idx = static_cast<qsizetype>(TensorSliceTableModel::computeLinearIndex(
            c, r, m_owner->zSlice(), (std::max)(1, m_owner->cols()), (std::max)(1, m_owner->rows()), m_owner->memoryOrder()));
        if (idx >= 0 && idx < samples.size()) {
            const int base = (m_owner->tensorTableModel() != nullptr) ? m_owner->tensorTableModel()->indexBase() : 0;
            m_owner->setHoverSummaryText(
                QStringLiteral("Hover: [%1, %2] (idx %3) = %4")
                    .arg(r + base).arg(c + base).arg(idx).arg(QString::number(samples.at(idx), 'g', 8)));
        }
    } else {
        const auto [xMin, xMax] = visibleXRange();
        const int visSpan = (std::max)(0, xMax - xMin);
        const double ratio = static_cast<double>(m_hoverPos.x() - plotRect.left()) / (std::max)(1, plotRect.width());
        const int idx = std::clamp(xMin + static_cast<int>(std::round(ratio * visSpan)), xMin, xMax);
        if (idx < samples.size()) {
            const double val = samples.at(idx);
            const bool isHistory = (m_owner->plotMode() == ArrayPlotDialog::PlotMode::ScalarHistory);
            if (isHistory) {
                QString deltaText;
                if (idx > 0) {
                    const double delta = val - samples.at(idx - 1);
                    deltaText = QStringLiteral("  (delta = %1)").arg(QString::number(delta, 'g', 6));
                }
                m_owner->setHoverSummaryText(
                    QStringLiteral("Hover: Stop %1 = %2%3").arg(idx).arg(QString::number(val, 'g', 8), deltaText));
            } else {
                QString deltaText;
                if (idx < m_owner->previousSamples().size()) {
                    const double delta = val - m_owner->previousSamples().at(idx);
                    deltaText = QStringLiteral("  (prev = %1, delta = %2)")
                                    .arg(QString::number(m_owner->previousSamples().at(idx), 'g', 6),
                                         QString::number(delta, 'g', 6));
                }
                const int elemIdx = m_owner->sliceOffset() + idx * m_owner->sliceStride();
                m_owner->setHoverSummaryText(
                    QStringLiteral("Hover: [%1] = %2%3")
                        .arg(elemIdx).arg(QString::number(val, 'g', 8), deltaText));
            }
        }
    }
    update();
}

void ArrayPlotCanvas::mouseReleaseEvent(QMouseEvent* event) {
    if (!event || !m_owner || !m_isDraggingZoom || event->button() != Qt::LeftButton) {
        QWidget::mouseReleaseEvent(event);
        return;
    }
    m_isDraggingZoom = false;
    const QRect plotRect = plotAreaRect();
    const QRect sel = QRect(m_dragStartPos, event->pos()).normalized().intersected(plotRect);

    if (sel.width() >= 6 && sel.height() >= 6) {
        const auto [curXMin, curXMax] = visibleXRange();
        const double rx0 = static_cast<double>(sel.left() - plotRect.left()) / (std::max)(1, plotRect.width());
        const double rx1 = static_cast<double>(sel.right() - plotRect.left()) / (std::max)(1, plotRect.width());
        const bool is2D = (m_owner->plotMode() == ArrayPlotDialog::PlotMode::Heatmap2D || m_owner->rows() > 1);

        if (is2D) {
            const auto [curYMin, curYMax] = visibleYRange();
            const int visCols = (std::max)(1, curXMax - curXMin + 1);
            const int visRows = (std::max)(1, curYMax - curYMin + 1);
            const double ry0 = static_cast<double>(sel.top() - plotRect.top()) / (std::max)(1, plotRect.height());
            const double ry1 = static_cast<double>(sel.bottom() - plotRect.top()) / (std::max)(1, plotRect.height());
            m_zoomXMin = std::clamp(curXMin + static_cast<int>(std::floor(rx0 * visCols)), curXMin, curXMax);
            m_zoomXMax = std::clamp(curXMin + static_cast<int>(std::ceil(rx1 * visCols)) - 1, m_zoomXMin, curXMax);
            m_zoomYMin = std::clamp(curYMin + static_cast<int>(std::floor(ry0 * visRows)), curYMin, curYMax);
            m_zoomYMax = std::clamp(curYMin + static_cast<int>(std::ceil(ry1 * visRows)) - 1, m_zoomYMin, curYMax);
            m_hasZoomValY = false;
        } else {
            const auto [curValMin, curValMax] = compute1DYBounds(curXMin, curXMax);
            const int xSpan = (std::max)(0, curXMax - curXMin);
            int newXMin = std::clamp(curXMin + static_cast<int>(std::floor(rx0 * xSpan)), curXMin, curXMax);
            int newXMax = std::clamp(curXMin + static_cast<int>(std::ceil(rx1 * xSpan)), newXMin, curXMax);
            if (newXMax == newXMin && curXMax > curXMin) {
                if (newXMax < curXMax) ++newXMax;
                else --newXMin;
            }
            const double ryBottom = 1.0 - static_cast<double>(sel.bottom() - plotRect.top()) / (std::max)(1, plotRect.height());
            const double ryTop = 1.0 - static_cast<double>(sel.top() - plotRect.top()) / (std::max)(1, plotRect.height());
            const double valSpan = curValMax - curValMin;
            m_zoomXMin = newXMin;
            m_zoomXMax = newXMax;
            m_zoomValMin = curValMin + std::clamp(ryBottom, 0.0, 1.0) * valSpan;
            m_zoomValMax = curValMin + std::clamp(ryTop, 0.0, 1.0) * valSpan;
            m_hasZoomValY = (m_zoomValMax > m_zoomValMin + 1e-12);
        }
        m_zoomed = true;
        emit zoomChanged(true);
    }
    update();
}

void ArrayPlotCanvas::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event && event->button() == Qt::LeftButton) {
        resetZoom();
    }
    QWidget::mouseDoubleClickEvent(event);
}

void ArrayPlotCanvas::inspectSampleAtIndex(int idx) {
    if (!m_owner) return;
    const QVector<double>& samples = m_owner->currentSamples();
    if (idx < 0 || idx >= samples.size()) return;
    const double val = samples.at(idx);
    const bool is2D = (m_owner->plotMode() == ArrayPlotDialog::PlotMode::Heatmap2D || m_owner->rows() > 1);
    if (is2D) {
        const int nx = (std::max)(1, m_owner->cols());
        const int r = idx / nx;
        const int c = idx % nx;
        const int base = (m_owner->tensorTableModel() != nullptr) ? m_owner->tensorTableModel()->indexBase() : 0;
        m_owner->setHoverSummaryText(
            QStringLiteral("Cursor: [%1, %2] (idx %3) = %4")
                .arg(r + base).arg(c + base).arg(idx).arg(QString::number(val, 'g', 8)));
        return;
    }
    const bool isHistory = (m_owner->plotMode() == ArrayPlotDialog::PlotMode::ScalarHistory);
    if (isHistory) {
        QString deltaText;
        if (idx > 0) {
            const double delta = val - samples.at(idx - 1);
            deltaText = QStringLiteral("  (delta = %1)").arg(QString::number(delta, 'g', 6));
        }
        m_owner->setHoverSummaryText(
            QStringLiteral("Cursor: Stop %1 = %2%3").arg(idx).arg(QString::number(val, 'g', 8), deltaText));
        return;
    }
    QString deltaText;
    if (idx < m_owner->previousSamples().size()) {
        const double delta = val - m_owner->previousSamples().at(idx);
        deltaText = QStringLiteral("  (prev = %1, delta = %2)")
                        .arg(QString::number(m_owner->previousSamples().at(idx), 'g', 6),
                             QString::number(delta, 'g', 6));
    }
    const int elemIdx = m_owner->sliceOffset() + idx * m_owner->sliceStride();
    m_owner->setHoverSummaryText(
        QStringLiteral("Cursor: [%1] = %2%3")
            .arg(elemIdx).arg(QString::number(val, 'g', 8), deltaText));
}

void ArrayPlotCanvas::adjustKeyboardZoom(double factor) {
    if (!m_owner) return;
    const bool is2D = (m_owner->plotMode() == ArrayPlotDialog::PlotMode::Heatmap2D || m_owner->rows() > 1);
    const int totalMax = is2D ? (std::max)(0, m_owner->cols() - 1)
                              : (std::max)(0, static_cast<int>(m_owner->currentSamples().size()) - 1);
    if (totalMax <= 0) return;

    const auto [curMin, curMax] = visibleXRange();
    const int curSpan = (std::max)(1, curMax - curMin);
    const int center = (m_keyboardCursorIdx >= curMin && m_keyboardCursorIdx <= curMax)
                           ? m_keyboardCursorIdx
                           : (curMin + curMax) / 2;
    const int nextSpan = (std::max)(1, static_cast<int>(std::round(curSpan * factor)));
    if (factor > 1.0 && nextSpan >= totalMax) {
        resetZoom();
        return;
    }
    const int half = nextSpan / 2;
    int newMin = std::clamp(center - half, 0, totalMax);
    int newMax = std::clamp(newMin + nextSpan, newMin, totalMax);
    if (newMax - newMin < nextSpan) {
        newMin = (std::max)(0, newMax - nextSpan);
    }
    if (newMin == 0 && newMax == totalMax && factor > 1.0) {
        resetZoom();
        return;
    }
    setZoomIndexWindow(newMin, newMax);
}

void ArrayPlotCanvas::keyPressEvent(QKeyEvent* event) {
    if (!event || !m_owner) {
        QWidget::keyPressEvent(event);
        return;
    }
    const QVector<double>& samples = m_owner->currentSamples();
    const bool is2D = (m_owner->plotMode() == ArrayPlotDialog::PlotMode::Heatmap2D || m_owner->rows() > 1);
    const int step = (event->modifiers() & Qt::ShiftModifier) ? 10 : 1;

    switch (event->key()) {
        case Qt::Key_Left:
        case Qt::Key_Right: {
            if (samples.isEmpty()) {
                QWidget::keyPressEvent(event);
                return;
            }
            const auto [xMin, xMax] = visibleXRange();
            const int lo = is2D ? 0 : xMin;
            const int hi = is2D ? (static_cast<int>(samples.size()) - 1)
                                : (std::min)(xMax, static_cast<int>(samples.size()) - 1);
            if (hi < lo) break;
            if (m_keyboardCursorIdx < lo || m_keyboardCursorIdx > hi) {
                m_keyboardCursorIdx = (event->key() == Qt::Key_Right) ? lo : hi;
            } else {
                const int dir = (event->key() == Qt::Key_Right) ? step : -step;
                m_keyboardCursorIdx = std::clamp(m_keyboardCursorIdx + dir, lo, hi);
            }
            inspectSampleAtIndex(m_keyboardCursorIdx);
            update();
            event->accept();
            return;
        }
        case Qt::Key_Plus:
        case Qt::Key_Equal:
            adjustKeyboardZoom(0.5);
            event->accept();
            return;
        case Qt::Key_Minus:
            adjustKeyboardZoom(2.0);
            event->accept();
            return;
        case Qt::Key_0:
            resetZoom();
            m_owner->setHoverSummaryText(QStringLiteral("View reset."));
            event->accept();
            return;
        case Qt::Key_Escape:
            if (m_zoomed || m_keyboardCursorIdx >= 0) {
                resetZoom();
                m_owner->setHoverSummaryText(QStringLiteral("View reset."));
                event->accept();
                return;
            }
            break;
        default:
            break;
    }
    QWidget::keyPressEvent(event);
}

void ArrayPlotCanvas::focusInEvent(QFocusEvent* event) {
    QWidget::focusInEvent(event);
    update();
}

void ArrayPlotCanvas::focusOutEvent(QFocusEvent* event) {
    QWidget::focusOutEvent(event);
    update();
}

void ArrayPlotCanvas::leaveEvent(QEvent* /*event*/) {
    m_hoverPos = QPoint(-1, -1);
    update();
}

}  // namespace gridlock::ui
