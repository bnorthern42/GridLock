/// @file test_perf_hud.cpp
/// @brief Unit tests for PerfHudOverlay gating, auto-suppression, CLI flags, and rolling metrics.

#include <QFile>
#include <QMainWindow>
#include <QPaintEvent>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QtTest>

#include "../../src/core/utils/CliParser.hpp"
#include "../../src/ui/widgets/PerfHudOverlay.hpp"

class TestPerfHud : public QObject {
  Q_OBJECT

 private slots:
  void testCliFlagsDefaultOffAndParsed() {
    gridlock::core::utils::CliParser defaultParser;
    QVERIFY(defaultParser.parse({QStringLiteral("gridlock")}));
    QVERIFY(!defaultParser.isPerfHudEnabled());
    QVERIFY(!defaultParser.isCapturePerfHudEnabled());
    QVERIFY(defaultParser.perfLogPath().isEmpty());

    gridlock::core::utils::CliParser enabledParser;
    QVERIFY(enabledParser.parse({
        QStringLiteral("gridlock"),
        QStringLiteral("--perf-hud"),
        QStringLiteral("--capture-perf-hud"),
        QStringLiteral("--perf-log"),
        QStringLiteral("/tmp/gridlock_perf.csv"),
    }));
    QVERIFY(enabledParser.isPerfHudEnabled());
    QVERIFY(enabledParser.isCapturePerfHudEnabled());
    QCOMPARE(enabledParser.perfLogPath(), QStringLiteral("/tmp/gridlock_perf.csv"));
  }

  void testDisabledByDefaultAndSuppressedOnScreenshotOrOffscreen() {
    const QByteArray prevPerfHud = qgetenv("GRIDLOCK_PERF_HUD");
    const QByteArray prevScreenshot = qgetenv("GRIDLOCK_SCREENSHOT_MODE");
    const QByteArray prevCaptureOverride = qgetenv("GRIDLOCK_CAPTURE_PERF_HUD");

    qunsetenv("GRIDLOCK_PERF_HUD");
    qunsetenv("GRIDLOCK_SCREENSHOT_MODE");
    qunsetenv("GRIDLOCK_CAPTURE_PERF_HUD");
    // Disabled by default.
    QVERIFY(!gridlock::ui::PerfHudOverlay::shouldEnableOverlay(false, false, false));
    // Capture override alone does not enable HUD without --perf-hud or GRIDLOCK_PERF_HUD=1.
    QVERIFY(!gridlock::ui::PerfHudOverlay::shouldEnableOverlay(false, true, true));

    // Even when GRIDLOCK_PERF_HUD=1 and CLI flag is true, offscreen platform or
    // screenshot mode forces the HUD disabled when override is not set.
    qputenv("GRIDLOCK_PERF_HUD", "1");
    QVERIFY(!gridlock::ui::PerfHudOverlay::shouldEnableOverlay(true, true, false));

    qputenv("GRIDLOCK_SCREENSHOT_MODE", "1");
    QVERIFY(!gridlock::ui::PerfHudOverlay::shouldEnableOverlay(true, false, false));

    // Explicit CLI override (--capture-perf-hud) allows HUD during screenshot/offscreen run.
    QVERIFY(gridlock::ui::PerfHudOverlay::shouldEnableOverlay(true, true, true));

    // Explicit env override (GRIDLOCK_CAPTURE_PERF_HUD=1) also allows HUD during screenshot run.
    qputenv("GRIDLOCK_CAPTURE_PERF_HUD", "1");
    QVERIFY(gridlock::ui::PerfHudOverlay::shouldEnableOverlay(true, true, false));

    // Verify widget can be created and shown safely under QT_QPA_PLATFORM=offscreen.
    QWidget host;
    host.resize(800, 600);
    host.show();
    gridlock::ui::PerfHudOverlay hud(&host);
    hud.show();
    QVERIFY(hud.isVisible());

    if (prevPerfHud.isEmpty()) qunsetenv("GRIDLOCK_PERF_HUD");
    else qputenv("GRIDLOCK_PERF_HUD", prevPerfHud);
    if (prevScreenshot.isEmpty()) qunsetenv("GRIDLOCK_SCREENSHOT_MODE");
    else qputenv("GRIDLOCK_SCREENSHOT_MODE", prevScreenshot);
    if (prevCaptureOverride.isEmpty()) qunsetenv("GRIDLOCK_CAPTURE_PERF_HUD");
    else qputenv("GRIDLOCK_CAPTURE_PERF_HUD", prevCaptureOverride);
  }

  void testRollingStatsAndCsvLog() {
    QWidget host;
    host.resize(800, 600);
    gridlock::ui::PerfHudOverlay hud(&host);
    QVERIFY(hud.testAttribute(Qt::WA_TransparentForMouseEvents));
    QCOMPARE(hud.backendLabel(), QStringLiteral("QPainter"));

    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString csvPath = tmpDir.filePath(QStringLiteral("perf.csv"));
    QVERIFY(hud.setPerfLogPath(csvPath));

    hud.recordFrameSample(16.0, 2.5);
    hud.recordFrameSample(20.0, 3.0);
    hud.recordFrameSample(24.0, 4.0);

    const auto stats = hud.computeStats();
    QCOMPARE(stats.sampleCount, static_cast<std::size_t>(3));
    QVERIFY(qAbs(stats.avgMs - 20.0) < 0.01);
    QVERIFY(qAbs(stats.maxMs - 24.0) < 0.01);
    QVERIFY(qAbs(stats.lastPaintMs - 4.0) < 0.01);
    QVERIFY(stats.fps > 49.0 && stats.fps < 51.0);

    // Close and verify CSV header + rows.
    QVERIFY(!hud.setPerfLogPath(QString()));
    QFile f(csvPath);
    QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString content = QString::fromUtf8(f.readAll());
    QVERIFY(content.startsWith(QStringLiteral("timestamp_ms,frame_ms,paint_ms,backend\n")));
    QVERIFY(content.contains(QStringLiteral(",16.000,2.500,QPainter\n")));
    QVERIFY(content.contains(QStringLiteral(",24.000,4.000,QPainter\n")));
  }

  void testRefreshTicksDoNotPolluteRingBufferAndPlacementBelowTop() {
    QMainWindow host;
    host.resize(1200, 800);
    host.statusBar()->show();
    host.show();
    QCoreApplication::processEvents();

    gridlock::ui::PerfHudOverlay hud(&host);
    hud.show();
    QCoreApplication::processEvents();

    // Verify bottom-right placement (well below top toolbar, above status bar).
    QVERIFY(hud.y() > host.height() / 2);
    QVERIFY(hud.y() + hud.height() <= host.height() - host.statusBar()->height());

    const std::size_t beforeCount = hud.computeStats().sampleCount;
    // Simulate multiple HUD refresh ticks and parent paint events scoped to HUD rect.
    for (int i = 0; i < 4; ++i) {
      hud.refreshDisplayText();
      QPaintEvent hudOnlyPaint(hud.geometry());
      QCoreApplication::sendEvent(&host, &hudOnlyPaint);
      QCoreApplication::processEvents();
    }
    QCOMPARE(hud.computeStats().sampleCount, beforeCount);
  }
};

QTEST_MAIN(TestPerfHud)
#include "test_perf_hud.moc"
