/**
 * @file CaliperTimelineWidget.hpp
 * @brief Interactive pure-QPainter Swimlane Timeline widget for timestamped Caliper trace profiles.
 */

#pragma once

#include "CaliperProfileModel.hpp"

#include <QImage>
#include <QMap>
#include <QPointF>
#include <QRectF>
#include <QSet>
#include <QSize>
#include <QString>
#include <QVector>
#include <QWidget>

class QLabel;
class QPushButton;
class QStackedWidget;

namespace gridlock::ui {

/// @brief Pure-QPainter swimlane timeline with collapsible lanes, cursor-anchored zoom, pan, and dt range measurement.
class CaliperTimelineWidget : public QWidget {
  Q_OBJECT

 public:
  explicit CaliperTimelineWidget(QWidget* parent = nullptr);
  ~CaliperTimelineWidget() override = default;

  /// @brief Loads @p run into the timeline (shows aggregate hint banner if `!run.hasTimestamps`).
  void setRun(const CaliperRun& run);
  /// @brief Sets optional case-insensitive highlight filter for spans.
  void setSearchFilter(const QString& query);
  /// @brief Resets horizontal zoom and pan to fit the full trace duration.
  void resetZoom();

  /// @brief Returns true when timestamped trace lanes are visible.
  [[nodiscard]] bool hasTimelineData() const noexcept { return m_run.hasTimestamps && !m_lanes.isEmpty(); }
  /// @brief Returns the number of lanes constructed from the trace.
  [[nodiscard]] int laneCount() const noexcept { return static_cast<int>(m_lanes.size()); }

  /// @brief Renders the current timeline offscreen into a crisp `QImage`.
  [[nodiscard]] QImage renderToImage(const QSize& logicalSize, qreal dpr = 2.0) const;
  /// @brief Exports the current timeline to vector SVG when `Qt6::Svg` is available.
  bool renderToSvg(const QString& filePath, const QSize& logicalSize,
                   QString* errorOut = nullptr) const;

 signals:
  void spanHovered(const CaliperSpan& span, bool valid);
  void spanSelected(const CaliperSpan& span);
  void switchToFlamegraphRequested();

 protected:
  void paintEvent(QPaintEvent* event) override;
  void wheelEvent(QWheelEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void leaveEvent(QEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;

 private:
  struct LaneGroup {
    QString name;
    QVector<int> spanIndices;
    int maxDepth = 0;
  };

  void rebuildLanes();
  void updateEmptyBannerGeometry();
  [[nodiscard]] qreal timeUsToX(double us, const QRectF& trackRect) const;
  [[nodiscard]] double xToTimeUs(qreal x, const QRectF& trackRect) const;
  [[nodiscard]] int hitTestSpan(const QPointF& pos, const QRectF& bounds) const;
  [[nodiscard]] int hitTestLaneHeader(const QPointF& pos, const QRectF& bounds) const;
  void paintTo(QPainter& painter, const QRectF& bounds, bool drawHover) const;

  CaliperRun m_run;
  QVector<LaneGroup> m_lanes;
  QSet<QString> m_collapsedLanes;
  QString m_searchQuery;

  double m_totalUs = 1000.0;
  double m_viewStartUs = 0.0;
  double m_viewEndUs = 1000.0;

  bool m_panning = false;
  QPointF m_panStartPos;
  double m_panStartViewStartUs = 0.0;
  double m_panStartViewEndUs = 1000.0;

  bool m_measuringRange = false;
  double m_measureStartUs = 0.0;
  double m_measureEndUs = 0.0;
  bool m_hasMeasureRange = false;

  QPointF m_hoverPos{-1.0, -1.0};
  bool m_hasHover = false;
  int m_hoveredSpanIndex = -1;
  int m_selectedSpanIndex = -1;

  QWidget* m_emptyOverlay = nullptr;
  QLabel* m_emptyLabel = nullptr;
  QPushButton* m_switchFlameBtn = nullptr;
};

}  // namespace gridlock::ui
