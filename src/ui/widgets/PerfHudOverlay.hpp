/// @file PerfHudOverlay.hpp
/// @brief Lightweight developer frame-time and render-stats overlay widget.

#pragma once

#include <array>
#include <chrono>
#include <cstddef>

#include <QFile>
#include <QString>
#include <QTextStream>
#include <QWidget>

class QPaintEvent;
class QTimer;

namespace gridlock::ui {

/// @brief Translucent, mouse-transparent developer HUD displaying rolling frame times and render stats.
///
/// Anchored to the top-right corner of its host widget (typically `MainWindow`).
/// Updates its displayed text on a throttled 4 Hz timer so the HUD itself does not
/// cause per-frame repaints. Automatically suppressed during screenshot and offscreen runs.
class PerfHudOverlay : public QWidget {
  Q_OBJECT

 public:
  /// @brief Fixed rolling ring-buffer capacity in frames.
  static constexpr std::size_t kRingCapacity = 120;
  /// @brief Idle gap threshold in milliseconds above which inter-frame gaps are excluded.
  static constexpr double kIdleGapThresholdMs = 1000.0;

  /// @brief Aggregated rolling frame-time statistics.
  struct FrameStats {
    double avgMs = 0.0;
    double p95Ms = 0.0;
    double maxMs = 0.0;
    double fps = 0.0;
    double lastPaintMs = 0.0;
    std::size_t sampleCount = 0;
  };

  /// @brief Constructs the overlay anchored to @p parent.
  explicit PerfHudOverlay(QWidget* parent = nullptr);
  ~PerfHudOverlay() override;

  /// @brief Evaluates whether the HUD overlay should be created and enabled.
  ///
  /// Returns false by default. When @p screenshotModeActive is true, `GRIDLOCK_SCREENSHOT_MODE=1`,
  /// or `QT_QPA_PLATFORM=offscreen` (via env or active QPA platform), suppresses the HUD even
  /// when @p cliPerfHudFlag or `GRIDLOCK_PERF_HUD=1` is set, unless @p capturePerfHudOverride
  /// or `GRIDLOCK_CAPTURE_PERF_HUD=1` explicitly overrides suppression for a HUD capture shot.
  [[nodiscard]] static bool shouldEnableOverlay(bool cliPerfHudFlag,
                                                bool screenshotModeActive = false,
                                                bool capturePerfHudOverride = false);

  /// @brief Sets the active rendering backend label (default `"QPainter"`, extensible for `"QRhi"`).
  void setBackendLabel(const QString& backend);

  /// @brief Returns the active rendering backend label.
  [[nodiscard]] QString backendLabel() const { return m_backendLabel; }

  /// @brief Opens or appends a CSV telemetry log (`timestamp_ms,frame_ms,paint_ms,backend`).
  bool setPerfLogPath(const QString& path);

  /// @brief Records a frame delta and paint duration sample into the rolling ring buffer.
  void recordFrameSample(double frameMs, double paintMs);

  /// @brief Computes rolling average, p95, max, and FPS statistics from the ring buffer.
  [[nodiscard]] FrameStats computeStats() const;

  /// @brief Repositions the overlay to the bottom-right corner above any status bar.
  void repositionInParent();

  /// @brief Triggers a throttled HUD display refresh without polluting frame metrics.
  void refreshDisplayText();

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;
  void paintEvent(QPaintEvent* event) override;

 private:
  void applyThemeTokens();

  std::array<double, kRingCapacity> m_frameMsRing{};
  std::size_t m_ringHead = 0;
  std::size_t m_ringCount = 0;
  double m_lastPaintMs = 0.0;

  bool m_hasLastFrameTime = false;
  std::chrono::steady_clock::time_point m_lastFrameTime{};
  bool m_inHostPaint = false;
  std::chrono::steady_clock::time_point m_hostPaintStart{};
  bool m_hudSelfRepaint = false;

  QString m_backendLabel = QStringLiteral("QPainter");
  QString m_cachedLine1;
  QString m_cachedLine2;

  QTimer* m_refreshTimer = nullptr;
  QFile m_logFile;
  QTextStream m_logStream;
  bool m_loggingEnabled = false;
};

}  // namespace gridlock::ui
