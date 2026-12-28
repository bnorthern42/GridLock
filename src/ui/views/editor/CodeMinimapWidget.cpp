/**
 * @file CodeMinimapWidget.cpp
 * @brief Cached, theme-aware source code minimap preview strip with click/drag scroll navigation.
 */

#include "CodeMinimapWidget.hpp"

#include "../../../core/editor/BufferEngine.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../editor/EditorViewport.hpp"

#include <QCoreApplication>
#include <QEnterEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <string>

namespace gridlock::ui {

namespace {
constexpr qreal kLinePitchPx = 2.0;
constexpr int kLeftPadPx = 5;
constexpr int kRightMarkerStripPx = 6;
constexpr int kMaxVisualCols = 96;
constexpr int kMaxSampledRows = 512;
constexpr qreal kMinSliderHeightPx = 18.0;

QColor blendColors(const QColor& base, const QColor& overlay, qreal t) {
  const qreal clamped = std::clamp(t, 0.0, 1.0);
  const qreal inv = 1.0 - clamped;
  return QColor::fromRgbF(base.redF() * inv + overlay.redF() * clamped,
                          base.greenF() * inv + overlay.greenF() * clamped,
                          base.blueF() * inv + overlay.blueF() * clamped);
}

void drawLineSilhouette(QPainter& p,
                        const std::string& line,
                        int y,
                        int drawW,
                        qreal colScale,
                        int tabWidth,
                        const QColor& color) {
  const int maxRight = kLeftPadPx + drawW;
  auto flushRun = [&](int startCol, int endCol) {
    if (startCol < 0 || endCol <= startCol) return;
    const int x0 = kLeftPadPx + static_cast<int>(startCol * colScale);
    const int x1 = (std::min)(maxRight, (std::max)(x0 + 1, kLeftPadPx + static_cast<int>(endCol * colScale)));
    if (x1 > x0) {
      p.fillRect(QRect(x0, y, x1 - x0, 1), color);
    }
  };

  int visCol = 0;
  int runStart = -1;
  for (char ch : line) {
    if (visCol >= kMaxVisualCols) break;
    if (ch == ' ' || ch == '\r' || ch == '\n') {
      flushRun(runStart, visCol);
      runStart = -1;
      ++visCol;
    } else if (ch == '\t') {
      flushRun(runStart, visCol);
      runStart = -1;
      visCol += tabWidth - (visCol % tabWidth);
    } else {
      if (runStart < 0) runStart = visCol;
      ++visCol;
    }
  }
  flushRun(runStart, visCol);
}
}  // namespace

CodeMinimapWidget::CodeMinimapWidget(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("codeMinimapWidget"));
  setAccessibleName(tr("Code Minimap"));
  setToolTip(tr("Code Minimap (click or drag to scroll)"));
  setAttribute(Qt::WA_OpaquePaintEvent, true);
  setMouseTracking(true);
  setCursor(Qt::PointingHandCursor);
  setFocusPolicy(Qt::NoFocus);
  reloadStyle();
}

void CodeMinimapWidget::attach(core::editor::BufferEngine* engine, editor::EditorViewport* viewport) {
  m_engine = engine;
  m_viewport = viewport;
  if (m_viewport && m_viewport->verticalScrollBar()) {
    connect(m_viewport->verticalScrollBar(), &QScrollBar::valueChanged, this, [this]() {
      if (isVisible()) update();
    });
    connect(m_viewport->verticalScrollBar(), &QScrollBar::rangeChanged, this, [this]() {
      if (isVisible()) update();
    });
  }
  invalidateCodeCache();
}

void CodeMinimapWidget::setOverlayProviders(std::function<int()> cursorLineProvider,
                                            std::function<QVector<MinimapMarker>()> markersProvider) {
  m_cursorLineProvider = std::move(cursorLineProvider);
  m_markersProvider = std::move(markersProvider);
  if (isVisible()) update();
}

void CodeMinimapWidget::setTabWidth(int tabWidth) {
  const int clamped = std::clamp(tabWidth, 1, 16);
  if (m_tabWidth == clamped) return;
  m_tabWidth = clamped;
  invalidateCodeCache();
}

void CodeMinimapWidget::setScrollbarReplacementActive(bool active) {
  if (m_scrollbarReplacementActive == active) return;
  m_scrollbarReplacementActive = active;
  if (isVisible()) update();
}

qreal CodeMinimapWidget::minSliderHeightPx() const {
  return (std::max)(kMinSliderHeightPx, static_cast<qreal>(fontMetrics().height()) * 1.25);
}

void CodeMinimapWidget::invalidateCodeCache() {
  m_codeCacheDirty = true;
  if (isVisible()) update();
}

void CodeMinimapWidget::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QColor canvas(pal.canvasHex);
  const QColor surface(pal.surfaceHex);
  const QColor accent(pal.accentHex);
  const QColor text(pal.textHex);

  m_bgColor = blendColors(canvas, surface, pal.isDark ? 0.35 : 0.45);
  m_borderColor = QColor(pal.borderHex);
  m_codeColor = text;
  m_codeColor.setAlpha(pal.isDark ? 128 : 118);

  m_sliderColor = accent;
  m_sliderColor.setAlpha(pal.isDark ? 38 : 34);
  m_sliderHoverColor = accent;
  m_sliderHoverColor.setAlpha(pal.isDark ? 58 : 52);
  m_sliderBorderColor = accent;
  m_sliderBorderColor.setAlpha(pal.isDark ? 115 : 120);

  m_cursorLineColor = accent;
  m_cursorLineColor.setAlpha(pal.isDark ? 180 : 170);
  m_breakpointColor = QColor(pal.errorHex);
  m_errorColor = QColor(pal.errorHex);
  m_warningColor = QColor(pal.warningHex);
  m_searchMatchColor = QColor(pal.warningHex);
  m_searchMatchColor.setAlpha(215);

  invalidateCodeCache();
}

QSize CodeMinimapWidget::sizeHint() const {
  return QSize(kDefaultWidthPx, 240);
}

qreal CodeMinimapWidget::mappedHeightPx(size_t totalLines) const noexcept {
  const qreal h = static_cast<qreal>((std::max)(1, height()));
  if (totalLines == 0) return h;
  return (std::min)(h, static_cast<qreal>(totalLines) * kLinePitchPx);
}

qreal CodeMinimapWidget::lineToY(size_t zeroBasedLine, size_t totalLines) const noexcept {
  if (totalLines <= 1) return 0.0;
  const qreal mh = mappedHeightPx(totalLines);
  const qreal clampedLine = static_cast<qreal>((std::min)(zeroBasedLine, totalLines - 1));
  return (clampedLine / static_cast<qreal>(totalLines)) * mh;
}

QRectF CodeMinimapWidget::viewportIndicatorRect() const {
  if (!m_engine || !m_viewport || height() <= 0 || width() <= 0) return {};
  const size_t totalLines = (std::max)(size_t{1}, m_engine->line_count());
  const qreal mh = mappedHeightPx(totalLines);
  const QScrollBar* vsb = m_viewport->verticalScrollBar();

  qreal topFrac = 0.0;
  qreal spanFrac = 1.0;
  if (vsb && vsb->maximum() > vsb->minimum()) {
    const qreal page = static_cast<qreal>((std::max)(1, vsb->pageStep()));
    const qreal totalSpan = static_cast<qreal>(vsb->maximum() - vsb->minimum()) + page;
    topFrac = std::clamp(static_cast<qreal>(vsb->value() - vsb->minimum()) / totalSpan, 0.0, 1.0);
    spanFrac = std::clamp(page / totalSpan, 0.0, 1.0);
  } else {
    const size_t firstLine = m_viewport->first_visible_line();
    const size_t lastLine = m_viewport->last_visible_line();
    topFrac = std::clamp(static_cast<qreal>(firstLine) / static_cast<qreal>(totalLines), 0.0, 1.0);
    const size_t visCount = (lastLine >= firstLine) ? (lastLine - firstLine + 1) : 1;
    spanFrac = std::clamp(static_cast<qreal>(visCount) / static_cast<qreal>(totalLines), 0.0, 1.0);
  }

  const qreal rawH = spanFrac * mh;
  const qreal sliderH = (std::min)(mh, (std::max)(minSliderHeightPx(), rawH));
  const qreal maxTop = (std::max)(0.0, mh - sliderH);
  qreal sliderY = topFrac * mh;
  if (vsb && vsb->maximum() > vsb->minimum()) {
    const qreal scrollRatio = static_cast<qreal>(vsb->value() - vsb->minimum()) /
                              static_cast<qreal>(vsb->maximum() - vsb->minimum());
    sliderY = std::clamp(scrollRatio * maxTop, 0.0, maxTop);
  } else {
    sliderY = std::clamp(sliderY, 0.0, maxTop);
  }
  return QRectF(1.0, sliderY, static_cast<qreal>((std::max)(1, width() - 1)), sliderH);
}

void CodeMinimapWidget::ensureCodeCacheFresh() {
  if (!m_engine || width() <= 0 || height() <= 0) return;
  const uint64_t rev = m_engine->revision();
  const size_t lineCount = m_engine->line_count();
  const qreal dpr = (std::max)(1.0, devicePixelRatioF());
  if (!m_codeCacheDirty && !m_codeCache.isNull() && m_cachedRevision == rev &&
      m_cachedLineCount == lineCount && m_cachedSize == size() &&
      std::abs(m_cachedDpr - dpr) < 0.01) {
    return;
  }
  rebuildCodePixmap();
}

void CodeMinimapWidget::rebuildCodePixmap() {
  const int w = width();
  const int h = height();
  if (w <= 0 || h <= 0) return;

  const qreal dpr = (std::max)(1.0, devicePixelRatioF());
  const QSize physSize(static_cast<int>(std::ceil(w * dpr)),
                       static_cast<int>(std::ceil(h * dpr)));
  QPixmap pix(physSize);
  pix.setDevicePixelRatio(dpr);
  pix.fill(m_bgColor);

  QPainter p(&pix);
  p.setRenderHint(QPainter::Antialiasing, false);

  // Subtle 1px left divider separating editor text from minimap strip.
  p.setPen(m_borderColor);
  p.drawLine(0, 0, 0, h);

  if (m_engine) {
    const size_t totalLines = m_engine->line_count();
    const int drawW = (std::max)(4, w - kLeftPadPx - kRightMarkerStripPx);
    const qreal colScale = static_cast<qreal>(drawW) / static_cast<qreal>(kMaxVisualCols);

    if (totalLines > 0) {
      const qreal mh = mappedHeightPx(totalLines);
      const int maxRows = (std::min)(kMaxSampledRows,
                                     (std::max)(1, static_cast<int>(std::floor(mh / kLinePitchPx))));
      const size_t rowCount = (std::min)(totalLines, static_cast<size_t>(maxRows));
      const bool hasLayoutCache = (m_viewport != nullptr);

      for (size_t row = 0; row < rowCount; ++row) {
        const size_t lineIdx = (rowCount >= totalLines)
                                   ? row
                                   : static_cast<size_t>((row * totalLines) / rowCount);
        const std::string line = m_engine->line_text(lineIdx);
        if (line.empty()) continue;

        const int y = static_cast<int>(std::floor((static_cast<qreal>(row) * mh) /
                                                  static_cast<qreal>(rowCount)));
        if (y < 0 || y >= h) continue;

        // Always draw base muted silhouette first for unformatted characters.
        drawLineSilhouette(p, line, y, drawW, colScale, m_tabWidth, m_codeColor);

        // Overlay syntax-highlighted token segments when cached formats are available.
        if (hasLayoutCache) {
          const QList<QTextLayout::FormatRange> formats =
              m_viewport->layout_cache().effective_line_formats(lineIdx);
          const int maxRight = kLeftPadPx + drawW;
          const int lineChars = static_cast<int>(line.size());
          for (const auto& fr : formats) {
            if (fr.length <= 0 || fr.start >= kMaxVisualCols) continue;
            const QBrush fgBrush = fr.format.foreground();
            if (fgBrush.style() == Qt::NoBrush) continue;
            QColor tokCol = fgBrush.color();
            if (!tokCol.isValid()) continue;
            tokCol.setAlpha(175);
            const int startCol = std::clamp(fr.start, 0, (std::min)(lineChars, kMaxVisualCols));
            const int endCol = std::clamp(fr.start + fr.length, startCol + 1, kMaxVisualCols);
            const int x0 = kLeftPadPx + static_cast<int>(startCol * colScale);
            const int x1 = (std::min)(maxRight, (std::max)(x0 + 1, kLeftPadPx + static_cast<int>(endCol * colScale)));
            if (x1 > x0) {
              p.fillRect(QRect(x0, y, x1 - x0, 1), tokCol);
            }
          }
        }
      }
    }
  }

  m_codeCache = std::move(pix);
  m_codeCacheDirty = false;
  m_cachedRevision = m_engine ? m_engine->revision() : UINT64_MAX;
  m_cachedLineCount = m_engine ? m_engine->line_count() : 0;
  m_cachedSize = size();
  m_cachedDpr = dpr;
  ++m_cacheRebuildCount;
}

void CodeMinimapWidget::paintEvent(QPaintEvent* /*event*/) {
  QPainter p(this);
  if (!m_engine || width() <= 0 || height() <= 0) {
    p.fillRect(rect(), m_bgColor);
    return;
  }

  ensureCodeCacheFresh();
  if (!m_codeCache.isNull()) {
    p.drawPixmap(0, 0, m_codeCache);
  } else {
    p.fillRect(rect(), m_bgColor);
  }

  const size_t totalLines = (std::max)(size_t{1}, m_engine->line_count());

  // Lightweight viewport indicator slider overlay.
  const QRectF sliderRect = viewportIndicatorRect();
  if (sliderRect.isValid()) {
    p.fillRect(sliderRect, (m_hovered || m_dragging) ? m_sliderHoverColor : m_sliderColor);
    p.setPen(m_sliderBorderColor);
    p.drawLine(QPointF(sliderRect.left(), sliderRect.top()),
               QPointF(sliderRect.right(), sliderRect.top()));
    p.drawLine(QPointF(sliderRect.left(), sliderRect.bottom()),
               QPointF(sliderRect.right(), sliderRect.bottom()));
    if (m_scrollbarReplacementActive && width() >= 12) {
      QColor thumbCol = m_sliderBorderColor;
      thumbCol.setAlpha((m_hovered || m_dragging) ? 210 : 145);
      const qreal thumbH = (std::max)(4.0, sliderRect.height() - 2.0);
      p.fillRect(QRectF(static_cast<qreal>(width() - 4), sliderRect.top() + 1.0, 3.0, thumbH), thumbCol);
    }
  }

  // Current cursor line indicator.
  if (m_cursorLineProvider) {
    const int curLine = m_cursorLineProvider();
    if (curLine >= 1) {
      const qreal y = lineToY(static_cast<size_t>(curLine - 1), totalLines);
      p.fillRect(QRectF(1.0, y, static_cast<qreal>((std::max)(1, width() - 1)), 2.0),
                 m_cursorLineColor);
    }
  }

  // Breakpoint, diagnostic, and search-match ticks.
  if (m_markersProvider) {
    const QVector<MinimapMarker> markers = m_markersProvider();
    const qreal rightTickX = static_cast<qreal>((std::max)(2, width() - 5));
    for (const auto& m : markers) {
      if (m.lineOneBased < 1) continue;
      const qreal y = lineToY(static_cast<size_t>(m.lineOneBased - 1), totalLines);
      switch (m.kind) {
        case MinimapMarker::Kind::Breakpoint:
          p.fillRect(QRectF(2.0, y, 4.0, 3.0), m_breakpointColor);
          break;
        case MinimapMarker::Kind::Error:
          p.fillRect(QRectF(rightTickX, y, 4.0, 2.0), m_errorColor);
          break;
        case MinimapMarker::Kind::Warning:
          p.fillRect(QRectF(rightTickX, y, 4.0, 2.0), m_warningColor);
          break;
        case MinimapMarker::Kind::SearchMatch:
          p.fillRect(QRectF(rightTickX - 3.0, y, 6.0, 2.0), m_searchMatchColor);
          break;
      }
    }
  }
}

void CodeMinimapWidget::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  m_codeCacheDirty = true;
}

void CodeMinimapWidget::scrollViewportToMinimapY(qreal yPos, bool centerOnClick) {
  if (!m_engine || !m_viewport) return;
  QScrollBar* vsb = m_viewport->verticalScrollBar();
  if (!vsb) return;
  const int minVal = vsb->minimum();
  const int maxVal = vsb->maximum();
  if (maxVal <= minVal) return;

  const size_t totalLines = (std::max)(size_t{1}, m_engine->line_count());
  const qreal mh = mappedHeightPx(totalLines);
  if (mh <= 0.0) return;

  const QRectF sliderRect = viewportIndicatorRect();
  const qreal sliderH = sliderRect.height();
  const qreal maxTop = (std::max)(1.0, mh - sliderH);

  qreal desiredTop = 0.0;
  if (centerOnClick) {
    desiredTop = std::clamp(yPos - (sliderH * 0.5), 0.0, maxTop);
  } else {
    desiredTop = std::clamp(yPos - m_dragSliderOffsetY, 0.0, maxTop);
  }
  const qreal ratio = std::clamp(desiredTop / maxTop, 0.0, 1.0);
  const int targetVal = minVal + static_cast<int>(std::llround(ratio * static_cast<qreal>(maxVal - minVal)));
  vsb->setValue(std::clamp(targetVal, minVal, maxVal));
  update();
}

void CodeMinimapWidget::mousePressEvent(QMouseEvent* event) {
  if (!event || event->button() != Qt::LeftButton) {
    QWidget::mousePressEvent(event);
    return;
  }
  m_dragging = true;
  const qreal yPos = event->position().y();
  const QRectF sliderRect = viewportIndicatorRect();
  if (sliderRect.contains(QPointF(sliderRect.center().x(), yPos))) {
    m_draggingSlider = true;
    m_dragSliderOffsetY = yPos - sliderRect.top();
  } else {
    m_draggingSlider = false;
    scrollViewportToMinimapY(yPos, /*centerOnClick=*/true);
  }
  event->accept();
}

void CodeMinimapWidget::mouseMoveEvent(QMouseEvent* event) {
  if (m_dragging && event && (event->buttons() & Qt::LeftButton)) {
    scrollViewportToMinimapY(event->position().y(), !m_draggingSlider);
    event->accept();
    return;
  }
  QWidget::mouseMoveEvent(event);
}

void CodeMinimapWidget::mouseReleaseEvent(QMouseEvent* event) {
  if (m_dragging && event && event->button() == Qt::LeftButton) {
    m_dragging = false;
    m_draggingSlider = false;
    update();
    event->accept();
    return;
  }
  QWidget::mouseReleaseEvent(event);
}

void CodeMinimapWidget::enterEvent(QEnterEvent* event) {
  m_hovered = true;
  update();
  QWidget::enterEvent(event);
}

void CodeMinimapWidget::leaveEvent(QEvent* event) {
  m_hovered = false;
  update();
  QWidget::leaveEvent(event);
}

void CodeMinimapWidget::wheelEvent(QWheelEvent* event) {
  if (m_viewport && m_viewport->viewport() && event) {
    QCoreApplication::sendEvent(m_viewport->viewport(), event);
    return;
  }
  QWidget::wheelEvent(event);
}

}  // namespace gridlock::ui
