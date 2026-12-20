/**
 * @file ArrayPlotCanvas.cpp
 * @brief Implementation of ArrayPlotCanvas, slice expression parsing, and rank subset parsing.
 */

#include "ArrayPlotCanvas.hpp"
#include "ArrayPlotDialog.hpp"

#include <algorithm>
#include <cmath>

#include <QFontMetrics>
#include <QPainter>
#include <QPainterPath>

#include "../../../core/managers/ThemeManager.hpp"
#include <utility>

namespace gridlock::ui {

namespace {

/** @brief Linearly interpolates between two RGB colors for @p t in [0.0, 1.0]. */
QColor lerpColor(const QColor& a, const QColor& b, double t) {
    const double u = std::clamp(t, 0.0, 1.0);
    return QColor(static_cast<int>(std::round(a.red() + (b.red() - a.red()) * u)),
                  static_cast<int>(std::round(a.green() + (b.green() - a.green()) * u)),
                  static_cast<int>(std::round(a.blue() + (b.blue() - a.blue()) * u)));
}

/** @brief Samples a 5-stop color ramp for @p t in [0.0, 1.0]. */
QColor sampleRamp(double t, const QColor stops[5]) {
    const double u = std::clamp(t, 0.0, 1.0) * 4.0;
    const int idx = std::clamp(static_cast<int>(std::floor(u)), 0, 3);
    return lerpColor(stops[idx], stops[idx + 1], u - idx);
}

/** @brief Formats a Y-axis tick label in either linear or base-10 log space. */
QString formatAxisValue(double displayVal, bool logScale) {
    if (logScale) {
        return QString::number(std::pow(10.0, displayVal), 'e', 1);
    }
    return QString::number(displayVal, 'g', 5);
}

}  // namespace

ArrayPlotCanvas::ArrayPlotCanvas(ArrayPlotDialog* owner)
    : QWidget(owner), m_owner(owner) {
    setObjectName(QStringLiteral("arrayPlotCanvas"));
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setMinimumSize(460, 260);
}

QColor ArrayPlotCanvas::sampleColormap(double t, int colormapId) {
    static const QColor kViridis[5] = {
        QColor(68, 1, 84), QColor(59, 82, 139), QColor(33, 145, 140),
        QColor(94, 201, 98), QColor(253, 231, 37)};
    static const QColor kPlasma[5] = {
        QColor(13, 8, 135), QColor(126, 3, 168), QColor(204, 71, 120),
        QColor(248, 149, 64), QColor(240, 249, 33)};
    static const QColor kCoolWarm[5] = {
        QColor(59, 76, 192), QColor(141, 176, 254), QColor(221, 221, 221),
        QColor(244, 154, 123), QColor(180, 4, 38)};
    static const QColor kGray[5] = {
        QColor(18, 22, 28), QColor(78, 84, 94), QColor(138, 144, 154),
        QColor(196, 202, 210), QColor(248, 250, 252)};

    switch (colormapId) {
        case 1: return sampleRamp(t, kPlasma);
        case 2: return sampleRamp(t, kCoolWarm);
        case 3: return sampleRamp(t, kGray);
        default: return sampleRamp(t, kViridis);
    }
}

QColor ArrayPlotCanvas::rankOverlayColor(int rankId, bool isFocused) {
    const auto pal = gridlock::core::ThemeManager::activePalette();
    if (isFocused) {
        return QColor(pal.accentHex);
    }
    const bool isDark = pal.isDark;
    static const QColor kDarkPalette[6] = {
        QColor(QStringLiteral("#34d399")), QColor(QStringLiteral("#a78bfa")),
        QColor(QStringLiteral("#fbbf24")), QColor(QStringLiteral("#f472b6")),
        QColor(QStringLiteral("#60a5fa")), QColor(QStringLiteral("#fb923c"))};
    static const QColor kLightPalette[6] = {
        QColor(QStringLiteral("#047857")), QColor(QStringLiteral("#6d28d9")),
        QColor(QStringLiteral("#b45309")), QColor(QStringLiteral("#be185d")),
        QColor(QStringLiteral("#1d4ed8")), QColor(QStringLiteral("#c2410c"))};
    const int idx = (std::max)(0, rankId) % 6;
    return isDark ? kDarkPalette[idx] : kLightPalette[idx];
}

void ArrayPlotCanvas::setLogScale(bool enabled) {
    if (m_logScale == enabled) return;
    m_logScale = enabled; m_hasZoomValY = false;
    update();
}

void ArrayPlotCanvas::resetZoom() {
    const bool wasZoomed = m_zoomed;
    m_zoomed = false; m_isDraggingZoom = false; m_hasZoomValY = false;
    m_zoomXMin = m_zoomXMax = m_zoomYMin = m_zoomYMax = 0;
    m_keyboardCursorIdx = -1;
    if (wasZoomed) emit zoomChanged(false);
    update();
}

void ArrayPlotCanvas::setZoomIndexWindow(int xMin, int xMax) {
    if (!m_owner) return;
    const bool is2D = (m_owner->plotMode() == ArrayPlotDialog::PlotMode::Heatmap2D || m_owner->rows() > 1);
    const int maxIdx = is2D ? (std::max)(0, m_owner->cols() - 1) : (std::max)(0, static_cast<int>(m_owner->currentSamples().size()) - 1);
    if (xMin > xMax) std::swap(xMin, xMax);
    m_zoomXMin = std::clamp(xMin, 0, maxIdx);
    m_zoomXMax = std::clamp(xMax, m_zoomXMin, maxIdx);
    m_zoomYMin = 0; m_zoomYMax = (std::max)(0, m_owner->rows() - 1);
    m_zoomed = true;
    emit zoomChanged(true);
    update();
}

std::pair<int, int> ArrayPlotCanvas::visibleXRange() const {
    if (!m_owner) return {0, 0};
    const bool is2D = (m_owner->plotMode() == ArrayPlotDialog::PlotMode::Heatmap2D || m_owner->rows() > 1);
    const int maxIdx = is2D ? (std::max)(0, m_owner->cols() - 1) : (std::max)(0, static_cast<int>(m_owner->currentSamples().size()) - 1);
    if (!m_zoomed) return {0, maxIdx};
    const int lo = std::clamp(m_zoomXMin, 0, maxIdx);
    return {lo, std::clamp(m_zoomXMax, lo, maxIdx)};
}

std::pair<int, int> ArrayPlotCanvas::visibleYRange() const {
    if (!m_owner) return {0, 0};
    const int maxRow = (std::max)(0, m_owner->rows() - 1);
    if (!m_zoomed) return {0, maxRow};
    const int lo = std::clamp(m_zoomYMin, 0, maxRow);
    return {lo, std::clamp(m_zoomYMax, lo, maxRow)};
}

QRect ArrayPlotCanvas::plotAreaRect() const {
    const QFontMetrics fm(gridlock::core::ThemeManager::uiFont());
    const int sciW = fm.horizontalAdvance(QStringLiteral("-1.23e+100"));
    const int leftPad = (std::min)((std::max)(68, sciW + 14), (std::max)(40, width() / 3));
    const int rightPad = (std::min)((std::max)(76, 36 + sciW + 10), (std::max)(48, width() / 3));
    const int topPad = (std::min)((std::max)(18, fm.height() + 4), (std::max)(12, height() / 5));
    const int bottomPad = (std::min)((std::max)(34, fm.height() + 18), (std::max)(24, height() / 4));
    return rect().adjusted(leftPad, topPad, -rightPad, -bottomPad);
}

std::pair<double, double> ArrayPlotCanvas::compute1DYBounds(int xMin, int xMax, bool* hasNonPositive) const {
    if (hasNonPositive) *hasNonPositive = false;
    if (!m_owner) return {0.0, 1.0};
    double lo = 0.0, hi = 0.0;
    bool haveAny = false;
    auto considerSeries = [&](const QVector<double>& vec) {
        const int end = (std::min)(xMax, static_cast<int>(vec.size()) - 1);
        for (int i = (std::max)(0, xMin); i <= end; ++i) {
            const double v = vec.at(i);
            if (!std::isfinite(v)) continue;
            if (m_logScale && v <= 0.0) { if (hasNonPositive) *hasNonPositive = true; continue; }
            const double val = m_logScale ? std::log10(v) : v;
            if (!haveAny) { lo = hi = val; haveAny = true; }
            else { lo = (std::min)(lo, val); hi = (std::max)(hi, val); }
        }
    };
    considerSeries(m_owner->currentSamples());
    if (m_owner->plotMode() != ArrayPlotDialog::PlotMode::ScalarHistory) considerSeries(m_owner->previousSamples());
    for (auto it = m_owner->rankOverlays().cbegin(); it != m_owner->rankOverlays().cend(); ++it) considerSeries(it.value());
    if (!haveAny) { lo = m_logScale ? -1.0 : 0.0; hi = m_logScale ? 0.0 : 1.0; }
    else if (std::abs(hi - lo) < 1e-12) {
        const double pad = m_logScale ? 0.5 : (std::abs(lo) > 1e-9 ? std::abs(lo) * 0.1 : 1.0);
        lo -= pad; hi += pad;
    }
    if (m_zoomed && m_hasZoomValY && m_zoomValMax > m_zoomValMin + 1e-12) return {m_zoomValMin, m_zoomValMax};
    return {lo, hi};
}

void ArrayPlotCanvas::paintEvent(QPaintEvent* /*event*/) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setFont(gridlock::core::ThemeManager::uiFont());

    const auto pal = gridlock::core::ThemeManager::activePalette();
    const bool isDark = pal.isDark;

    const QColor canvasBg(pal.canvasHex);
    const QColor surfaceBg(pal.surfaceHex);
    const QColor gridCol(pal.borderHex);
    const QColor axisCol(pal.mutedTextHex);
    const QColor textCol(pal.textHex);
    const QColor accentCol(pal.accentHex);
    const QColor lineCol = rankOverlayColor(m_owner ? m_owner->focusedRank() : 0, true);
    const QColor prevCol(pal.mutedTextHex);
    const QColor mutCol(pal.warningHex);
    const QColor anomCol(pal.errorHex);

    auto drawFocusBorder = [&]() {
        if (!hasFocus()) return;
        p.save();
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(accentCol, 2.0));
        p.drawRect(rect().adjusted(1, 1, -2, -2));
        p.restore();
    };

    p.fillRect(rect(), canvasBg);
    if (!m_owner) {
        drawFocusBorder();
        return;
    }

    const QRect plotRect = plotAreaRect();
    if (plotRect.width() < 40 || plotRect.height() < 40) {
        drawFocusBorder();
        return;
    }

    p.setPen(QPen(axisCol, 1.0));
    p.drawRect(plotRect);

    if (m_owner->currentSamples().isEmpty() && m_owner->rankOverlays().isEmpty()) {
        p.setPen(axisCol);
        const QString hint = (m_owner->plotMode() == ArrayPlotDialog::PlotMode::ScalarHistory)
                                 ? QStringLiteral("No scalar history recorded yet. Step or click Plot / Refresh.")
                                 : QStringLiteral("No array samples loaded. Enter an expression and click Plot / Refresh.");
        p.drawText(plotRect.adjusted(12, 12, -12, -12), Qt::AlignCenter | Qt::TextWordWrap, hint);
        drawFocusBorder();
        return;
    }

    const bool is2D = (m_owner->plotMode() == ArrayPlotDialog::PlotMode::Heatmap2D || m_owner->rows() > 1);
    if (is2D) {
        paintHeatmap2D(p, plotRect, canvasBg, surfaceBg, axisCol, textCol, anomCol);
    } else {
        paintPlot1D(p, plotRect, isDark, gridCol, axisCol, textCol, lineCol, prevCol, mutCol, anomCol);
    }

    if (m_isDraggingZoom) {
        const QRect sel = QRect(m_dragStartPos, m_dragCurrentPos).normalized().intersected(plotRect);
        if (sel.width() > 1 && sel.height() > 1) {
            QColor fill = accentCol;
            fill.setAlpha(45);
            p.setPen(QPen(accentCol, 1.5, Qt::SolidLine));
            p.setBrush(fill);
            p.drawRect(sel);
        }
    }
    drawFocusBorder();
}

void ArrayPlotCanvas::paintHeatmap2D(QPainter& p, const QRect& plotRect, const QColor& canvasBg,
                                     const QColor& surfaceBg, const QColor& axisCol,
                                     const QColor& textCol, const QColor& anomCol) const {
    const QVector<double>& samples = m_owner->currentSamples();
    const int ny = (std::max)(1, m_owner->rows());
    const int nx = (std::max)(1, m_owner->cols());
    const auto [colMin, colMax] = visibleXRange();
    const auto [rowMin, rowMax] = visibleYRange();
    const int visCols = (std::max)(1, colMax - colMin + 1);
    const int visRows = (std::max)(1, rowMax - rowMin + 1);

    double dispMin = m_owner->minValue();
    double dispMax = m_owner->maxValue();
    if (m_logScale) {
        bool havePos = false;
        for (double v : samples) {
            if (!std::isfinite(v) || v <= 0.0) continue;
            const double lv = std::log10(v);
            if (!havePos) { dispMin = dispMax = lv; havePos = true; }
            else { dispMin = (std::min)(dispMin, lv); dispMax = (std::max)(dispMax, lv); }
        }
        if (!havePos) { dispMin = -1.0; dispMax = 0.0; }
    }
    const double span = (std::abs(dispMax - dispMin) > 1e-15) ? (dispMax - dispMin) : 1.0;

    const int cmId = static_cast<int>(m_owner->colormap());
    const double cellW = static_cast<double>(plotRect.width()) / visCols;
    const double cellH = static_cast<double>(plotRect.height()) / visRows;

    for (int r = rowMin; r <= rowMax; ++r) {
        for (int c = colMin; c <= colMax; ++c) {
            const qsizetype idx = static_cast<qsizetype>(TensorSliceTableModel::computeLinearIndex(c, r, m_owner->zSlice(), nx, ny, m_owner->memoryOrder()));
            const QRectF cellRect(plotRect.left() + (c - colMin) * cellW,
                                  plotRect.top() + (r - rowMin) * cellH,
                                  std::ceil(cellW), std::ceil(cellH));
            if (idx < 0 || idx >= samples.size()) {
                p.fillRect(cellRect, canvasBg);
                continue;
            }
            const double val = samples.at(idx);
            if (std::isnan(val) || std::isinf(val)) {
                p.fillRect(cellRect, anomCol);
                const auto pal = gridlock::core::ThemeManager::activePalette();
                p.setPen(QPen(QColor(pal.contrastTextFor(anomCol.name())), 1.4));
                p.drawLine(cellRect.topLeft(), cellRect.bottomRight());
                p.drawLine(cellRect.topRight(), cellRect.bottomLeft());
            } else if (m_logScale && val <= 0.0) {
                p.fillRect(cellRect, surfaceBg);
                p.setPen(QPen(axisCol, 0.8, Qt::DotLine));
                p.drawLine(cellRect.bottomLeft(), cellRect.topRight());
            } else {
                const double mapped = m_logScale ? std::log10(val) : val;
                const double norm = (mapped - dispMin) / span;
                p.fillRect(cellRect, sampleColormap(norm, cmId));
            }
        }
    }

    // Draw right-side vertical colorbar legend and zoomed axis coordinates.
    const QFontMetrics fm = p.fontMetrics();
    const int labelH = fm.height() + 4;
    const QRect barRect(plotRect.right() + 14, plotRect.top(), 14, plotRect.height());
    for (int y = 0; y < barRect.height(); ++y) {
        const double t = 1.0 - static_cast<double>(y) / (std::max)(1, barRect.height() - 1);
        p.setPen(sampleColormap(t, cmId));
        p.drawLine(barRect.left(), barRect.top() + y, barRect.right(), barRect.top() + y);
    }
    p.setPen(axisCol);
    p.drawRect(barRect);
    p.setPen(textCol);
    const int barLabelW = (std::max)(48, width() - (barRect.right() + 6));
    p.drawText(QRect(barRect.right() + 4, barRect.top() - 2, barLabelW, labelH),
               Qt::AlignLeft | Qt::AlignTop, formatAxisValue(dispMax, m_logScale));
    p.drawText(QRect(barRect.right() + 4, barRect.bottom() - labelH + 2, barLabelW, labelH),
               Qt::AlignLeft | Qt::AlignBottom, formatAxisValue(dispMin, m_logScale));
    if (m_logScale) {
        p.drawText(QRect(barRect.right() + 4, barRect.center().y() - labelH / 2, barLabelW, labelH),
                   Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("log10"));
    }
    const int leftLabelW = (std::max)(40, plotRect.left() - 8);
    const int xLabelW = (std::max)(80, plotRect.width() / 2);
    p.drawText(QRect(plotRect.left(), plotRect.bottom() + 4, xLabelW, labelH), Qt::AlignLeft,
               QStringLiteral("c=%1").arg(colMin));
    p.drawText(QRect(plotRect.right() - xLabelW, plotRect.bottom() + 4, xLabelW, labelH), Qt::AlignRight,
               QStringLiteral("c=%1").arg(colMax));
    p.drawText(QRect(4, plotRect.top() - 2, leftLabelW, labelH), Qt::AlignRight, QStringLiteral("r=%1").arg(rowMin));
    p.drawText(QRect(4, plotRect.bottom() - labelH + 2, leftLabelW, labelH), Qt::AlignRight, QStringLiteral("r=%1").arg(rowMax));
    Q_UNUSED(ny);
}

void ArrayPlotCanvas::paintPlot1D(QPainter& p, const QRect& plotRect, bool isDark,
                                  const QColor& gridCol, const QColor& axisCol,
                                  const QColor& textCol, const QColor& lineCol,
                                  const QColor& prevCol, const QColor& mutCol,
                                  const QColor& anomCol) const {
    const QVector<double>& samples = m_owner->currentSamples();
    const QVector<double>& prevSamples = m_owner->previousSamples();
    const bool isHistory = (m_owner->plotMode() == ArrayPlotDialog::PlotMode::ScalarHistory);
    const bool isStem = (m_owner->plotMode() == ArrayPlotDialog::PlotMode::Stem1D);
    const auto [xMin, xMax] = visibleXRange();
    const int visCount = (std::max)(1, xMax - xMin + 1);

    bool hasNonPositive = false;
    const auto [yMin, yMax] = compute1DYBounds(xMin, xMax, &hasNonPositive);
    const double ySpan = (std::abs(yMax - yMin) > 1e-15) ? (yMax - yMin) : 1.0;

    for (int g = 1; g < 4; ++g) {
        const int gy = plotRect.top() + (plotRect.height() * g) / 4;
        const int gx = plotRect.left() + (plotRect.width() * g) / 4;
        p.setPen(QPen(gridCol, 1.0, Qt::DotLine));
        p.drawLine(plotRect.left(), gy, plotRect.right(), gy);
        p.drawLine(gx, plotRect.top(), gx, plotRect.bottom());
    }

    const QFontMetrics fm = p.fontMetrics();
    const int labelH = fm.height() + 4;
    const int leftLabelW = (std::max)(40, plotRect.left() - 6);
    p.setPen(textCol);
    p.drawText(QRect(2, plotRect.top() - labelH / 2, leftLabelW, labelH), Qt::AlignRight | Qt::AlignVCenter,
               formatAxisValue(yMax, m_logScale));
    p.drawText(QRect(2, plotRect.center().y() - labelH / 2, leftLabelW, labelH), Qt::AlignRight | Qt::AlignVCenter,
               formatAxisValue((yMin + yMax) * 0.5, m_logScale));
    p.drawText(QRect(2, plotRect.bottom() - labelH / 2, leftLabelW, labelH), Qt::AlignRight | Qt::AlignVCenter,
               formatAxisValue(yMin, m_logScale));

    const int off = isHistory ? 0 : m_owner->sliceOffset();
    const int str = isHistory ? 1 : m_owner->sliceStride();
    const QString leftLbl = isHistory ? QStringLiteral("Stop %1").arg(xMin)
                                      : QStringLiteral("[%1]").arg(off + xMin * str);
    const QString rightLbl = isHistory ? QStringLiteral("Stop %1").arg(xMax)
                                       : QStringLiteral("[%1]").arg(off + xMax * str);
    const int xLabelW = (std::max)(90, (std::min)(plotRect.width() / 2, (std::max)(fm.horizontalAdvance(leftLbl), fm.horizontalAdvance(rightLbl)) + 10));
    p.drawText(QRect(plotRect.left(), plotRect.bottom() + 4, xLabelW, labelH), Qt::AlignLeft, leftLbl);
    p.drawText(QRect(plotRect.right() - xLabelW, plotRect.bottom() + 4, xLabelW, labelH), Qt::AlignRight, rightLbl);
    if (m_logScale) {
        const int logW = (std::max)(64, fm.horizontalAdvance(QStringLiteral("Log10 Y")) + 12);
        p.drawText(QRect(plotRect.center().x() - logW / 2, plotRect.bottom() + 4, logW, labelH),
                   Qt::AlignCenter, QStringLiteral("Log10 Y"));
    }

    auto mapPoint = [&](int idx, double rawVal, bool* valid) -> QPointF {
        const double xRatio = (visCount > 1) ? (static_cast<double>(idx - xMin) / (visCount - 1)) : 0.5;
        const double xPx = plotRect.left() + xRatio * plotRect.width();
        if (!std::isfinite(rawVal) || (m_logScale && rawVal <= 0.0)) {
            if (valid) *valid = false;
            return QPointF(xPx, plotRect.bottom() - 3.0);
        }
        if (valid) *valid = true;
        const double dispVal = m_logScale ? std::log10(rawVal) : rawVal;
        const double yRatio = std::clamp((dispVal - yMin) / ySpan, 0.0, 1.0);
        return QPointF(xPx, plotRect.bottom() - yRatio * plotRect.height());
    };

    if (m_logScale && hasNonPositive) {
        const double baseY = plotRect.bottom() - 4.0;
        p.setPen(QPen(mutCol, 1.0, Qt::DashLine));
        p.drawLine(QPointF(plotRect.left(), baseY), QPointF(plotRect.right(), baseY));
    }

    p.save();
    p.setClipRect(plotRect.adjusted(0, -1, 0, 1));

    // Ghost curve of previous stop's sample values (1D array modes only).
    if (!isHistory && !prevSamples.isEmpty()) {
        QPainterPath ghostPath;
        bool started = false;
        const int end = (std::min)(xMax, static_cast<int>(prevSamples.size()) - 1);
        for (int i = xMin; i <= end; ++i) {
            bool ok = false;
            const QPointF pt = mapPoint(i, prevSamples.at(i), &ok);
            if (!ok) { started = false; continue; }
            if (!started) { ghostPath.moveTo(pt); started = true; }
            else ghostPath.lineTo(pt);
        }
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(prevCol, 1.3, Qt::DashLine));
        p.drawPath(ghostPath);
    }

    // Multi-rank overlay comparison curves.
    for (auto it = m_owner->rankOverlays().cbegin(); it != m_owner->rankOverlays().cend(); ++it) {
        if (it.key() == m_owner->focusedRank() && !samples.isEmpty()) continue;
        const QVector<double>& rv = it.value();
        QPainterPath rankPath;
        bool started = false;
        const int end = (std::min)(xMax, static_cast<int>(rv.size()) - 1);
        for (int i = xMin; i <= end; ++i) {
            bool ok = false;
            const QPointF pt = mapPoint(i, rv.at(i), &ok);
            if (!ok) { started = false; continue; }
            if (!started) { rankPath.moveTo(pt); started = true; }
            else rankPath.lineTo(pt);
        }
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(rankOverlayColor(it.key(), false), 1.6));
        p.drawPath(rankPath);
    }

    // Primary active series (Line1D, Stem1D, or ScalarHistory).
    const double zeroY = m_logScale
                             ? static_cast<double>(plotRect.bottom())
                             : (plotRect.bottom() -
                                std::clamp((std::clamp(0.0, yMin, yMax) - yMin) / ySpan, 0.0, 1.0) *
                                    plotRect.height());
    QPainterPath activePath;
    bool activeStarted = false;
    const int end = (std::min)(xMax, static_cast<int>(samples.size()) - 1);

    for (int i = xMin; i <= end; ++i) {
        const double v = samples.at(i);
        if (std::isnan(v) || std::isinf(v)) {
            activeStarted = false;
            bool dummy = false;
            const double x = mapPoint(i, 1.0, &dummy).x();
            p.setPen(QPen(anomCol, 1.5, Qt::DashLine));
            p.drawLine(QPointF(x, plotRect.top()), QPointF(x, plotRect.bottom()));
            p.setBrush(anomCol);
            const auto pal = gridlock::core::ThemeManager::activePalette();
            p.setPen(QColor(pal.contrastTextFor(anomCol.name())));
            p.drawEllipse(QPointF(x, plotRect.top() + 8.0), 4.5, 4.5);
            continue;
        }
        bool ok = false;
        const QPointF pt = mapPoint(i, v, &ok);
        if (!ok) {
            // Finite v <= 0 in Log10 mode: break polyline and draw non-positive marker on baseline.
            activeStarted = false;
            p.setPen(QPen(mutCol, 1.2));
            p.setBrush(Qt::NoBrush);
            p.drawRect(QRectF(pt.x() - 3.0, plotRect.bottom() - 7.0, 6.0, 6.0));
            continue;
        }
        if (isStem) {
            p.setPen(QPen(lineCol, 1.8));
            p.drawLine(QPointF(pt.x(), zeroY), pt);
        } else {
            if (!activeStarted) { activePath.moveTo(pt); activeStarted = true; }
            else activePath.lineTo(pt);
        }
    }
    if (!isStem) {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(lineCol, 2.0));
        p.drawPath(activePath);
    }

    // Sample dots and previous-stop mutation highlights.
    for (int i = xMin; i <= end; ++i) {
        const double v = samples.at(i);
        bool ok = false;
        const QPointF pt = mapPoint(i, v, &ok);
        if (!ok) continue;
        const bool changed = (!isHistory && i < prevSamples.size()) &&
                             (std::isnan(prevSamples.at(i)) || std::abs(v - prevSamples.at(i)) > 1e-12);
        if (changed || visCount <= 64 || isStem || isHistory) {
            p.setPen(Qt::NoPen);
            p.setBrush(changed ? mutCol : lineCol);
            const double r = (changed || isHistory) ? 3.8 : 2.5;
            p.drawEllipse(pt, r, r);
        }
    }
    p.restore();

    paintRankLegend(p, plotRect, isDark, axisCol, textCol);

    if (m_keyboardCursorIdx >= xMin && m_keyboardCursorIdx <= end) {
        bool kbOk = false;
        const QPointF kbPt = mapPoint(m_keyboardCursorIdx, samples.at(m_keyboardCursorIdx), &kbOk);
        p.setPen(QPen(lineCol, 1.2, Qt::DashLine));
        p.drawLine(QPointF(kbPt.x(), plotRect.top()), QPointF(kbPt.x(), plotRect.bottom()));
        if (kbOk) {
            p.setPen(QPen(lineCol, 2.0));
            p.setBrush(QColor(gridlock::core::ThemeManager::activePalette().canvasHex));
            p.drawEllipse(kbPt, 5.0, 5.0);
        }
    }

    if (plotRect.contains(m_hoverPos)) {
        p.setPen(QPen(axisCol, 1.0, Qt::DashLine));
        p.drawLine(m_hoverPos.x(), plotRect.top(), m_hoverPos.x(), plotRect.bottom());
        p.drawLine(plotRect.left(), m_hoverPos.y(), plotRect.right(), m_hoverPos.y());
    }
}

QStringList ArrayPlotCanvas::activeLegendLabels() const {
    QStringList labels;
    if (!m_owner || m_owner->rankOverlays().isEmpty()) return labels;
    QVector<int> ranks = {m_owner->focusedRank()};
    for (auto it = m_owner->rankOverlays().cbegin(); it != m_owner->rankOverlays().cend(); ++it) {
        if (!ranks.contains(it.key())) ranks.append(it.key());
    }
    std::sort(ranks.begin(), ranks.end());
    const int shown = (std::min)(static_cast<int>(ranks.size()), kMaxLegendRanks);
    QVector<int> displayRanks = ranks.mid(0, shown);
    if (!displayRanks.contains(m_owner->focusedRank()) && !displayRanks.isEmpty()) {
        displayRanks.last() = m_owner->focusedRank();
    }
    for (int r : displayRanks) {
        labels.append(r == m_owner->focusedRank() ? QStringLiteral("Rank %1 *").arg(r) : QStringLiteral("Rank %1").arg(r));
    }
    if (ranks.size() > kMaxLegendRanks) {
        labels.append(QStringLiteral("+%1 more").arg(ranks.size() - kMaxLegendRanks));
    }
    return labels;
}

void ArrayPlotCanvas::paintRankLegend(QPainter& p, const QRect& plotRect, bool isDark,
                                      const QColor& axisCol, const QColor& textCol) const {
    const QStringList labels = activeLegendLabels();
    if (labels.isEmpty()) return;
    QVector<int> ranks = {m_owner->focusedRank()};
    for (auto it = m_owner->rankOverlays().cbegin(); it != m_owner->rankOverlays().cend(); ++it) {
        if (!ranks.contains(it.key())) ranks.append(it.key());
    }
    std::sort(ranks.begin(), ranks.end());
    QVector<int> displayRanks = ranks.mid(0, (std::min)(static_cast<int>(ranks.size()), kMaxLegendRanks));
    if (!displayRanks.contains(m_owner->focusedRank()) && !displayRanks.isEmpty()) {
        displayRanks.last() = m_owner->focusedRank();
    }

    const QFontMetrics fm = p.fontMetrics();
    int maxLabelW = 0;
    for (const QString& lbl : labels) {
        maxLabelW = (std::max)(maxLabelW, fm.horizontalAdvance(lbl));
    }
    const int rowH = (std::max)(16, fm.height() + 4);
    const int boxW = (std::min)((std::max)(96, maxLabelW + 40), (std::max)(60, plotRect.width() - 16));
    const int boxH = 8 + static_cast<int>(labels.size()) * rowH;
    const QRect legendRect(plotRect.right() - boxW - 8, plotRect.top() + 8, boxW, boxH);
    p.save();
    QColor legendBg(gridlock::core::ThemeManager::activePalette().surfaceHex);
    legendBg.setAlpha(isDark ? 225 : 235);
    p.setBrush(legendBg);
    p.setPen(QPen(axisCol, 1.0));
    p.drawRoundedRect(legendRect, 4.0, 4.0);

    for (int i = 0; i < labels.size(); ++i) {
        const int y = legendRect.top() + 4 + i * rowH;
        if (i < displayRanks.size()) {
            const int r = displayRanks.at(i);
            p.setPen(QPen(rankOverlayColor(r, r == m_owner->focusedRank()), 2.5));
            p.drawLine(legendRect.left() + 8, y + rowH / 2, legendRect.left() + 22, y + rowH / 2);
            p.setPen(textCol);
            p.drawText(QRect(legendRect.left() + 28, y, boxW - 34, rowH), Qt::AlignVCenter | Qt::AlignLeft, labels.at(i));
        } else {
            p.setPen(textCol);
            p.drawText(QRect(legendRect.left() + 8, y, boxW - 14, rowH), Qt::AlignVCenter | Qt::AlignLeft, labels.at(i));
        }
    }
    p.restore();
}

}  // namespace gridlock::ui
