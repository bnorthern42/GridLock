/**
 * @file CodeMinimapWidget.hpp
 * @brief Theme-aware, cached source code minimap preview strip for `SourceCodeView`.
 */

#pragma once

#include <QColor>
#include <QPixmap>
#include <QPointF>
#include <QPointer>
#include <QRectF>
#include <QVector>
#include <QWidget>

#include <cstddef>
#include <cstdint>
#include <functional>

namespace gridlock::core::editor {
class BufferEngine;
}  // namespace gridlock::core::editor

namespace gridlock::ui::editor {
class EditorViewport;
}  // namespace gridlock::ui::editor

namespace gridlock::ui {

/**
 * @struct MinimapMarker
 * @brief Lightweight marker line rendered along the minimap overview strip.
 */
struct MinimapMarker {
  enum class Kind : uint8_t {
    Breakpoint = 0,
    Error = 1,
    Warning = 2,
    SearchMatch = 3,
  };
  int lineOneBased = 1;
  Kind kind = Kind::SearchMatch;
};

/**
 * @class CodeMinimapWidget
 * @brief Lightweight right-edge source overview strip with cached pixmap rendering and click/drag scroll.
 */
class CodeMinimapWidget : public QWidget {
  Q_OBJECT

 public:
  static constexpr int kDefaultWidthPx = 88;
  static constexpr int kMinEditorWidthForMinimapPx = 260;

  explicit CodeMinimapWidget(QWidget* parent = nullptr);

  /** @brief Attaches the minimap to the editor's `BufferEngine` and `EditorViewport`. */
  void attach(core::editor::BufferEngine* engine, editor::EditorViewport* viewport);

  /** @brief Registers callbacks supplying current cursor line (1-based) and overview markers. */
  void setOverlayProviders(std::function<int()> cursorLineProvider,
                           std::function<QVector<MinimapMarker>()> markersProvider);

  /** @brief Updates tab width used to approximate horizontal indentation in the overview strip. */
  void setTabWidth(int tabWidth);

  /** @brief Enables or disables the scrollbar-replacement thumb cue along the right edge. */
  void setScrollbarReplacementActive(bool active);

  /** @brief Returns true when the minimap is actively replacing the native vertical scrollbar. */
  [[nodiscard]] bool isScrollbarReplacementActive() const noexcept { return m_scrollbarReplacementActive; }

  /** @brief Returns the minimum grabbable slider height in pixels (>= 18px, font-scaled). */
  [[nodiscard]] qreal minSliderHeightPx() const;

  /** @brief Marks the cached rendered code strip dirty without repainting immediately when hidden. */
  void invalidateCodeCache();

  /** @brief Refreshes theme-derived colors from `ThemeManager::activePalette()` and invalidates the cache. */
  void reloadStyle();

  /** @brief Returns the active minimap background color (exposed for theme verification tests). */
  [[nodiscard]] QColor backgroundColor() const noexcept { return m_bgColor; }

  /** @brief Returns the active minimap default code bar color (exposed for theme verification tests). */
  [[nodiscard]] QColor codeColor() const noexcept { return m_codeColor; }

  /** @brief Returns the active viewport slider fill color (exposed for theme verification tests). */
  [[nodiscard]] QColor sliderColor() const noexcept { return m_sliderColor; }

  /** @brief Returns how many times the code pixmap cache has been rebuilt (for perf/cache tests). */
  [[nodiscard]] uint64_t cacheRebuildCount() const noexcept { return m_cacheRebuildCount; }

  /** @brief Returns the current visible viewport indicator rectangle in widget coordinates. */
  [[nodiscard]] QRectF viewportIndicatorRect() const;

  [[nodiscard]] QSize sizeHint() const override;

 protected:
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void enterEvent(QEnterEvent* event) override;
  void leaveEvent(QEvent* event) override;
  void wheelEvent(QWheelEvent* event) override;

 private:
  void ensureCodeCacheFresh();
  void rebuildCodePixmap();
  [[nodiscard]] qreal mappedHeightPx(size_t totalLines) const noexcept;
  [[nodiscard]] qreal lineToY(size_t zeroBasedLine, size_t totalLines) const noexcept;
  void scrollViewportToMinimapY(qreal yPos, bool centerOnClick);

  core::editor::BufferEngine* m_engine = nullptr;
  QPointer<editor::EditorViewport> m_viewport;
  std::function<int()> m_cursorLineProvider;
  std::function<QVector<MinimapMarker>()> m_markersProvider;

  int m_tabWidth = 4;
  bool m_dragging = false;
  bool m_draggingSlider = false;
  bool m_hovered = false;
  bool m_scrollbarReplacementActive = false;
  qreal m_dragSliderOffsetY = 0.0;

  QPixmap m_codeCache;
  bool m_codeCacheDirty = true;
  uint64_t m_cachedRevision = UINT64_MAX;
  size_t m_cachedLineCount = 0;
  QSize m_cachedSize;
  qreal m_cachedDpr = 1.0;
  uint64_t m_cacheRebuildCount = 0;

  QColor m_bgColor;
  QColor m_borderColor;
  QColor m_codeColor;
  QColor m_sliderColor;
  QColor m_sliderHoverColor;
  QColor m_sliderBorderColor;
  QColor m_cursorLineColor;
  QColor m_breakpointColor;
  QColor m_errorColor;
  QColor m_warningColor;
  QColor m_searchMatchColor;
};

}  // namespace gridlock::ui
