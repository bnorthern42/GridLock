/// @file test_perf_hud.cpp
/// @brief Unit tests for PerfHudOverlay gating, auto-suppression, CLI flags, and rolling metrics.

#include <QFile>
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
    QVERIFY(defaultParser.perfLogPath().isEmpty());

    gridlock::core::utils::CliParser enabledParser;
    QVERIFY(enabledParser.parse({
        QStringLiteral("gridlock"),
        QStringLiteral("--perf-hud"),
        QStringLiteral("--perf-log"),
        QStringLiteral("/tmp/gridlock_perf.csv"),
    }));
    QVERIFY(enabledParser.isPerfHudEnabled());
    QCOMPARE(enabledParser.perfLogPath(), QStringLiteral("/tmp/gridlock_perf.csv"));
  }

  void testDisabledByDefaultAndSuppressedOnScreenshotOrOffscreen() {
    const QByteArray prevPerfHud = qgetenv("GRIDLOCK_PERF_HUD");
    const QByteArray prevScreenshot = qgetenv("GRIDLOCK_SCREENSHOT_MODE");

    qunsetenv("GRIDLOCK_PERF_HUD");
    qunsetenv("GRIDLOCK_SCREENSHOT_MODE");
    // Disabled by default.
    QVERIFY(!gridlock::ui::PerfHudOverlay::shouldEnableOverlay(false, false));

    // Even when GRIDLOCK_PERF_HUD=1 and CLI flag is true, offscreen platform or
    // screenshot mode forces the HUD disabled.
    qputenv("GRIDLOCK_PERF_HUD", "1");
    QVERIFY(!gridlock::ui::PerfHudOverlay::shouldEnableOverlay(true, true));

    qputenv("GRIDLOCK_SCREENSHOT_MODE", "1");
    QVERIFY(!gridlock::ui::PerfHudOverlay::shouldEnableOverlay(true, false));

    // Under QT_QPA_PLATFORM=offscreen (this test runner), HUD is also suppressed.
    qunsetenv("GRIDLOCK_SCREENSHOT_MODE");
    QVERIFY(!gridlock::ui::PerfHudOverlay::shouldEnableOverlay(true, false));

    if (prevPerfHud.isEmpty()) qunsetenv("GRIDLOCK_PERF_HUD");
    else qputenv("GRIDLOCK_PERF_HUD", prevPerfHud);
    if (prevScreenshot.isEmpty()) qunsetenv("GRIDLOCK_SCREENSHOT_MODE");
    else qputenv("GRIDLOCK_SCREENSHOT_MODE", prevScreenshot);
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
};

QTEST_MAIN(TestPerfHud)
#include "test_perf_hud.moc"
