/// @file PerfHudOverlay.cpp
/// @brief Implementation of the developer frame-time and render-stats HUD overlay.

#include "PerfHudOverlay.hpp"

#include <algorithm>
#include <vector>

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QMainWindow>
#include <QMetaObject>
#include <QPainter>
#include <QPaintEvent>
#include <QStatusBar>
#include <QTimer>

#include "../../core/managers/ThemeManager.hpp"

namespace gridlock::ui {

namespace {
constexpr int kRefreshIntervalMs = 250;  // 4 Hz throttled UI update
constexpr int kOverlayMarginPx = 12;
constexpr int kPaddingHPx = 10;
constexpr int kPaddingVPx = 6;
constexpr int kCornerRadiusPx = 6;

bool isTruthyEnvVar(const char* name) {
  const QByteArray val = qgetenv(name).trimmed().toLower();
  return val == "1" || val == "true" || val == "yes" || val == "on";
}
}  // namespace

PerfHudOverlay::PerfHudOverlay(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("GridlockPerfHudOverlay"));
  setAttribute(Qt::WA_TransparentForMouseEvents, true);
  setAttribute(Qt::WA_OpaquePaintEvent, true);
  setFocusPolicy(Qt::NoFocus);

  applyThemeTokens();
  connect(&gridlock::core::managers::ThemeManager::instance(),
          &gridlock::core::managers::ThemeManager::themeChanged,
          this, [this]() {
            applyThemeTokens();
            update();
          });

  if (parent) {
    parent->installEventFilter(this);
  }

  m_refreshTimer = new QTimer(this);
  m_refreshTimer->setInterval(kRefreshIntervalMs);
  connect(m_refreshTimer, &QTimer::timeout, this, &PerfHudOverlay::refreshDisplayText);
  m_refreshTimer->start();

  refreshDisplayText();
  repositionInParent();
}

PerfHudOverlay::~PerfHudOverlay() {
  if (m_loggingEnabled && m_logFile.isOpen()) {
    m_logStream.flush();
    m_logFile.close();
  }
}

bool PerfHudOverlay::shouldEnableOverlay(bool cliPerfHudFlag,
                                         bool screenshotModeActive,
                                         bool capturePerfHudOverride) {
  const bool requested = cliPerfHudFlag || isTruthyEnvVar("GRIDLOCK_PERF_HUD");
  if (!requested) {
    return false;
  }

  const bool captureOverride =
      capturePerfHudOverride || isTruthyEnvVar("GRIDLOCK_CAPTURE_PERF_HUD");

  // Auto-suppress rule: hide HUD during screenshot runs or offscreen captures unless
  // explicitly overridden with --capture-perf-hud or GRIDLOCK_CAPTURE_PERF_HUD=1.
  const bool isSuppressedEnv =
      screenshotModeActive ||
      isTruthyEnvVar("GRIDLOCK_SCREENSHOT_MODE") ||
      (qgetenv("QT_QPA_PLATFORM").trimmed().compare("offscreen", Qt::CaseInsensitive) == 0) ||
      (QCoreApplication::instance() != nullptr &&
       QGuiApplication::platformName().compare(QStringLiteral("offscreen"), Qt::CaseInsensitive) == 0);

  if (isSuppressedEnv) {
    return captureOverride;
  }
  return true;
}

void PerfHudOverlay::setBackendLabel(const QString& backend) {
  if (backend.trimmed().isEmpty()) {
    return;
  }
  m_backendLabel = backend.trimmed();
  refreshDisplayText();
}

bool PerfHudOverlay::setPerfLogPath(const QString& path) {
  if (m_loggingEnabled && m_logFile.isOpen()) {
    m_logStream.flush();
    m_logFile.close();
    m_loggingEnabled = false;
  }
  const QString cleaned = path.trimmed();
  if (cleaned.isEmpty()) {
    return false;
  }
  const QFileInfo fi(cleaned);
  if (!fi.absolutePath().isEmpty()) {
    QDir().mkpath(fi.absolutePath());
  }
  const bool needHeader = !fi.exists() || fi.size() == 0;
  m_logFile.setFileName(cleaned);
  if (!m_logFile.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
    return false;
  }
  m_logStream.setDevice(&m_logFile);
  if (needHeader) {
    m_logStream << "timestamp_ms,frame_ms,paint_ms,backend\n";
    m_logStream.flush();
  }
  m_loggingEnabled = true;
  return true;
}

void PerfHudOverlay::recordFrameSample(double frameMs, double paintMs) {
  const double clampedFrame = std::max(0.0, frameMs);
  const double clampedPaint = std::max(0.0, paintMs);
  m_frameMsRing[m_ringHead] = clampedFrame;
  m_ringHead = (m_ringHead + 1) % kRingCapacity;
  if (m_ringCount < kRingCapacity) {
    ++m_ringCount;
  }
  m_lastPaintMs = clampedPaint;

  if (m_loggingEnabled && m_logFile.isOpen()) {
    const qint64 tsMs = QDateTime::currentMSecsSinceEpoch();
    m_logStream << tsMs << ','
                << QString::number(clampedFrame, 'f', 3) << ','
                << QString::number(clampedPaint, 'f', 3) << ','
                << m_backendLabel << '\n';
  }
}

PerfHudOverlay::FrameStats PerfHudOverlay::computeStats() const {
  FrameStats stats;
  stats.sampleCount = m_ringCount;
  stats.lastPaintMs = m_lastPaintMs;
  if (m_ringCount == 0) {
    return stats;
  }

  std::vector<double> samples;
  samples.reserve(m_ringCount);
  double sum = 0.0;
  double maxVal = 0.0;
  for (std::size_t i = 0; i < m_ringCount; ++i) {
    const double v = m_frameMsRing[i];
    samples.push_back(v);
    sum += v;
    if (v > maxVal) {
      maxVal = v;
    }
  }
  std::sort(samples.begin(), samples.end());
  const std::size_t p95Idx =
      std::min(samples.size() - 1,
               static_cast<std::size_t>(static_cast<double>(samples.size() - 1) * 0.95));

  stats.avgMs = sum / static_cast<double>(m_ringCount);
  stats.p95Ms = samples[p95Idx];
  stats.maxMs = maxVal;
  stats.fps = (stats.avgMs > 0.001) ? (1000.0 / stats.avgMs) : 0.0;
  return stats;
}

void PerfHudOverlay::repositionInParent() {
  QWidget* host = parentWidget();
  if (!host) {
    return;
  }
  int bottomInset = 0;
  if (auto* mw = qobject_cast<QMainWindow*>(host)) {
    if (QStatusBar* sb = mw->statusBar(); sb && sb->isVisible()) {
      bottomInset = sb->height();
    }
  }
  const int x = std::max(kOverlayMarginPx, host->width() - width() - kOverlayMarginPx);
  const int y = std::max(kOverlayMarginPx, host->height() - bottomInset - height() - kOverlayMarginPx);
  move(x, y);
  raise();
}

bool PerfHudOverlay::eventFilter(QObject* watched, QEvent* event) {
  if (watched == parentWidget() && event) {
    switch (event->type()) {
      case QEvent::Resize:
      case QEvent::Show:
        repositionInParent();
        break;
      case QEvent::Paint: {
        // Ignore repaints caused by the HUD's own refresh timer or strictly within the HUD rect.
        if (m_hudSelfRepaint) {
          break;
        }
        if (auto* pe = static_cast<QPaintEvent*>(event)) {
          if (geometry().adjusted(-2, -2, 2, 2).contains(pe->rect())) {
            break;
          }
        }
        const auto now = std::chrono::steady_clock::now();
        double frameMs = 0.0;
        if (m_hasLastFrameTime) {
          frameMs = std::chrono::duration<double, std::milli>(now - m_lastFrameTime).count();
        }
        m_lastFrameTime = now;
        m_hasLastFrameTime = true;
        if (!m_inHostPaint) {
          m_hostPaintStart = now;
          m_inHostPaint = true;
          QMetaObject::invokeMethod(
              this,
              [this]() {
                if (m_inHostPaint) {
                  const auto end = std::chrono::steady_clock::now();
                  m_lastPaintMs =
                      std::chrono::duration<double, std::milli>(end - m_hostPaintStart).count();
                  m_inHostPaint = false;
                }
              },
              Qt::QueuedConnection);
        }
        // Exclude long idle gaps (> 1000ms) so idle windows do not skew frame-time stats.
        if (frameMs > 0.0 && frameMs <= kIdleGapThresholdMs) {
          recordFrameSample(frameMs, m_lastPaintMs);
        }
        break;
      }
      default:
        break;
    }
  }
  return QWidget::eventFilter(watched, event);
}

void PerfHudOverlay::applyThemeTokens() {
  QFont mono = gridlock::core::managers::ThemeManager::codeFont();
  mono.setStyleHint(QFont::Monospace);
  mono.setFixedPitch(true);
  mono.setPointSizeF(std::max(8.5, mono.pointSizeF() - 1.5));
  setFont(mono);
}

void PerfHudOverlay::refreshDisplayText() {
  const FrameStats s = computeStats();
  bool isIdle = (s.sampleCount == 0);
  if (!isIdle && m_hasLastFrameTime) {
    const double sinceLastMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - m_lastFrameTime)
            .count();
    if (sinceLastMs > kIdleGapThresholdMs) {
      isIdle = true;
    }
  }

  if (isIdle) {
    m_cachedLine1 = (s.sampleCount > 0)
                        ? QStringLiteral("IDLE | avg %1ms p95 %2ms max %3ms")
                              .arg(s.avgMs, 0, 'f', 2)
                              .arg(s.p95Ms, 0, 'f', 2)
                              .arg(s.maxMs, 0, 'f', 2)
                        : QStringLiteral("IDLE | avg 0.00ms p95 0.00ms max 0.00ms");
  } else {
    m_cachedLine1 = QStringLiteral("FPS %1 | avg %2ms p95 %3ms max %4ms")
                        .arg(s.fps, 0, 'f', 1)
                        .arg(s.avgMs, 0, 'f', 2)
                        .arg(s.p95Ms, 0, 'f', 2)
                        .arg(s.maxMs, 0, 'f', 2);
  }
  m_cachedLine2 = QStringLiteral("Paint %1ms | Backend: %2")
                      .arg(s.lastPaintMs, 0, 'f', 2)
                      .arg(m_backendLabel);

  const QFontMetrics fm(font());
  const int textW = std::max(fm.horizontalAdvance(m_cachedLine1),
                             fm.horizontalAdvance(m_cachedLine2));
  const int textH = fm.height() * 2 + 2;
  const QSize targetSize(textW + kPaddingHPx * 2, textH + kPaddingVPx * 2);
  if (size() != targetSize) {
    resize(targetSize);
    repositionInParent();
  }
  if (m_loggingEnabled && m_logFile.isOpen()) {
    m_logStream.flush();
  }
  m_hudSelfRepaint = true;
  update();
}

void PerfHudOverlay::paintEvent(QPaintEvent* /*event*/) {
  m_hudSelfRepaint = false;
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);

  const auto pal = gridlock::core::managers::ThemeManager::activePalette();
  const QColor baseBg(pal.canvasHex);
  const QColor surface(pal.surfaceHex);
  // Composite ~92% surface over canvas so WA_OpaquePaintEvent never repaints parent.
  const QColor bg(
      static_cast<int>(surface.red() * 0.92 + baseBg.red() * 0.08),
      static_cast<int>(surface.green() * 0.92 + baseBg.green() * 0.08),
      static_cast<int>(surface.blue() * 0.92 + baseBg.blue() * 0.08));
  const QColor border(pal.borderHex);
  const QColor fg(pal.textHex);
  const QColor muted(pal.mutedTextHex);

  p.fillRect(rect(), baseBg);
  const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
  p.setPen(QPen(border, 1.0));
  p.setBrush(bg);
  p.drawRoundedRect(r, kCornerRadiusPx, kCornerRadiusPx);

  p.setFont(font());
  const QFontMetrics fm(font());
  const int y1 = kPaddingVPx + fm.ascent();
  const int y2 = y1 + fm.height() + 2;

  p.setPen(fg);
  p.drawText(kPaddingHPx, y1, m_cachedLine1);
  p.setPen(muted);
  p.drawText(kPaddingHPx, y2, m_cachedLine2);
}

}  // namespace gridlock::ui
