#include <QApplication>
#include <QColor>
#include <QPalette>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QtTest/QtTest>

#include "ScopedEnvGuard.hpp"
#include "core/hpc/dwarf/DwarfStructLayoutAnalyzer.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/views/memory/MemView.hpp"
#include "ui/views/memory/MemoryProfilerWidget.hpp"

namespace {

double contrastRatio(const QColor& fg, const QColor& bg) {
  return gridlock::core::ThemeManager::ThemePalette::wcagContrastRatio(fg, bg);
}

QColor extractSpanColorBeforeToken(const QString& html, const QString& token) {
  const QRegularExpression rx(
      QStringLiteral(R"(color\s*:\s*(#[0-9a-fA-F]{6})[^"]*">\s*%1\s*</span>)")
          .arg(QRegularExpression::escape(token)),
      QRegularExpression::CaseInsensitiveOption);
  const QRegularExpressionMatch m = rx.match(html);
  return m.hasMatch() ? QColor(m.captured(1)) : QColor();
}

}  // namespace

class TestMemViewThemeColors : public QObject {
  Q_OBJECT

private slots:
  void testRenderedHtmlContrastAndLiveThemeSwitch() {
    QTemporaryDir isolatedHome;
    QVERIFY(isolatedHome.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR", isolatedHome.path().toUtf8());
    const gridlock::ui_test::ScopedEnvGuard xdgCfgGuard("XDG_CONFIG_HOME", isolatedHome.filePath("cfg").toUtf8());
    const gridlock::ui_test::ScopedEnvGuard xdgStateGuard("XDG_STATE_HOME", isolatedHome.filePath("state").toUtf8());
    const gridlock::ui_test::ScopedEnvGuard xdgCacheGuard("XDG_CACHE_HOME", isolatedHome.filePath("cache").toUtf8());

    auto& tm = gridlock::core::ThemeManager::instance();
    const QString origTheme = tm.activeThemeId();
    auto restore = qScopeGuard([&tm, origTheme]() {
      tm.applyTheme(origTheme.isEmpty() ? QStringLiteral("gridlock_slate") : origTheme, false);
    });

    tm.applyTheme(QStringLiteral("gridlock_slate"), false);
    gridlock::ui::MemView mem;
    mem.resize(960, 480);
    mem.show();

    // Seed baseline, then mutate byte 0x05 so both zero bytes, printable ASCII, and mutated bytes exist.
    QByteArray baseBytes(32, '\0');
    baseBytes[0] = 'H';
    baseBytes[1] = 'i';
    baseBytes[2] = '!';
    baseBytes[5] = static_cast<char>(0x11);
    baseBytes[8] = static_cast<char>(0xAB);
    mem.setMemoryData(0x401000, QString::fromLatin1(baseBytes.toHex()));

    QByteArray nextBytes = baseBytes;
    nextBytes[5] = static_cast<char>(0x7E);  // mutated byte
    mem.setMemoryData(0x401000, QString::fromLatin1(nextBytes.toHex()));
    QVERIFY(mem.patchBytes(0x401008, QByteArray::fromHex("CD")));  // patched byte

    // Apply a typed struct overlay so overlay banner, field name, type, value, and padding render.
    gridlock::core::hpc::StructLayoutReport rep;
    rep.structName = QStringLiteral("Packet");
    rep.totalSize = 16;
    rep.naturalAlignment = 8;
    rep.totalPaddingBytes = 4;
    rep.wastedPercent = 25.0;
    gridlock::core::hpc::StructFieldLayout f1;
    f1.name = QStringLiteral("magic");
    f1.typeName = QStringLiteral("uint32_t");
    f1.byteOffset = 0;
    f1.byteSize = 4;
    gridlock::core::hpc::StructFieldLayout pad;
    pad.name = QStringLiteral("<4B padding>");
    pad.byteOffset = 4;
    pad.byteSize = 4;
    pad.isPaddingHole = true;
    rep.entries = {f1, pad};
    mem.setTypedStructOverlay(rep, 0x401000);
    QCoreApplication::processEvents();

    const QColor darkCanvas = mem.activeCanvasBackgroundColor();
    const QString darkHtml = mem.renderedDumpHtml();
    const QColor darkZero = extractSpanColorBeforeToken(darkHtml, QStringLiteral("00"));
    const QColor darkAddr = extractSpanColorBeforeToken(darkHtml, QStringLiteral("0x0000000000401000"));
    const QColor darkHex = extractSpanColorBeforeToken(darkHtml, QStringLiteral("48"));
    const QColor darkAscii = extractSpanColorBeforeToken(darkHtml, QStringLiteral("Hi!"));
    const QColor darkPatched = extractSpanColorBeforeToken(darkHtml, QStringLiteral("CD"));
    const QColor darkMutated = extractSpanColorBeforeToken(darkHtml, QStringLiteral("7E"));
    const QColor darkField = extractSpanColorBeforeToken(darkHtml, QStringLiteral("magic"));
    QVERIFY2(darkZero.isValid(), "Expected rendered zero-byte span in dark HTML");
    QVERIFY2(darkAddr.isValid(), "Expected rendered address span in dark HTML");
    QVERIFY2(darkHex.isValid(), "Expected rendered hex-byte span in dark HTML");
    QVERIFY2(darkAscii.isValid(), "Expected rendered ASCII span in dark HTML");
    QVERIFY2(darkPatched.isValid(), "Expected rendered patched-byte span in dark HTML");
    QVERIFY2(darkMutated.isValid(), "Expected rendered mutated-byte span in dark HTML");
    QVERIFY2(darkField.isValid(), "Expected rendered struct overlay field span in dark HTML");

    QVERIFY2(contrastRatio(darkZero, darkCanvas) >= 3.0,
             qPrintable(QStringLiteral("Dark zero-byte contrast too low: %1 on %2 (%3:1)")
                            .arg(darkZero.name(), darkCanvas.name())
                            .arg(contrastRatio(darkZero, darkCanvas), 0, 'f', 2)));
    QVERIFY2(contrastRatio(darkAddr, darkCanvas) >= 4.5, "Dark address contrast < 4.5:1");
    QVERIFY2(contrastRatio(darkHex, darkCanvas) >= 4.5, "Dark hex byte contrast < 4.5:1");
    QVERIFY2(contrastRatio(darkAscii, darkCanvas) >= 4.5, "Dark ASCII contrast < 4.5:1");
    QVERIFY2(contrastRatio(darkPatched, darkCanvas) >= 4.5, "Dark patched byte contrast < 4.5:1");
    QVERIFY2(contrastRatio(darkMutated, darkCanvas) >= 4.5, "Dark mutated byte contrast < 4.5:1");

    // Live theme switch to light theme must update every color AND preserve mutated-byte highlight!
    tm.applyTheme(QStringLiteral("github_light"), false);
    QCoreApplication::processEvents();

    const QColor lightCanvas = mem.activeCanvasBackgroundColor();
    const QString lightHtml = mem.renderedDumpHtml();
    QVERIFY(lightCanvas != darkCanvas);

    const QColor lightZero = extractSpanColorBeforeToken(lightHtml, QStringLiteral("00"));
    const QColor lightAddr = extractSpanColorBeforeToken(lightHtml, QStringLiteral("0x0000000000401000"));
    const QColor lightHex = extractSpanColorBeforeToken(lightHtml, QStringLiteral("48"));
    const QColor lightAscii = extractSpanColorBeforeToken(lightHtml, QStringLiteral("Hi!"));
    const QColor lightPatched = extractSpanColorBeforeToken(lightHtml, QStringLiteral("CD"));
    const QColor lightMutated = extractSpanColorBeforeToken(lightHtml, QStringLiteral("7E"));
    const QColor lightField = extractSpanColorBeforeToken(lightHtml, QStringLiteral("magic"));

    QVERIFY(lightZero.isValid() && lightZero != darkZero);
    QVERIFY(lightAddr.isValid() && lightAddr != darkAddr);
    QVERIFY(lightHex.isValid() && lightHex != darkHex);
    QVERIFY(lightAscii.isValid() && lightAscii != darkAscii);
    QVERIFY(lightPatched.isValid() && lightPatched != darkPatched);
    QVERIFY(lightMutated.isValid() && lightMutated != darkMutated);
    QVERIFY(lightField.isValid() && lightField != darkField);
    // Mutated byte must remain distinct from regular hex byte after live theme switch!
    QVERIFY2(lightMutated != lightHex,
             "Mutated byte highlight was lost after live theme switch");

    QVERIFY2(contrastRatio(lightZero, lightCanvas) >= 3.0,
             qPrintable(QStringLiteral("Light zero-byte contrast too low: %1 on %2 (%3:1)")
                            .arg(lightZero.name(), lightCanvas.name())
                            .arg(contrastRatio(lightZero, lightCanvas), 0, 'f', 2)));
    QVERIFY2(contrastRatio(lightAddr, lightCanvas) >= 4.5, "Light address contrast < 4.5:1");
    QVERIFY2(contrastRatio(lightHex, lightCanvas) >= 4.5, "Light hex byte contrast < 4.5:1");
    QVERIFY2(contrastRatio(lightAscii, lightCanvas) >= 4.5, "Light ASCII contrast < 4.5:1");
    QVERIFY2(contrastRatio(lightPatched, lightCanvas) >= 4.5, "Light patched byte contrast < 4.5:1");
    QVERIFY2(contrastRatio(lightMutated, lightCanvas) >= 4.5, "Light mutated byte contrast < 4.5:1");

    // Placeholder text palette must track ThemeManager muted text cleanly.
    auto* dumpEdit = mem.findChild<QTextEdit*>(QStringLiteral("cutterHexDumpEdit"));
    QVERIFY(dumpEdit != nullptr);
    const QColor lightPlaceholder = dumpEdit->palette().color(QPalette::PlaceholderText);
    QVERIFY2(contrastRatio(lightPlaceholder, lightCanvas) >= 4.5,
             qPrintable(QStringLiteral("Light placeholder contrast too low: %1 on %2")
                            .arg(lightPlaceholder.name(), lightCanvas.name())));

    // Verify all cached MemView semantic roles satisfy contrast thresholds across dark & light themes.
    const QStringList allThemes = {
        QStringLiteral("gridlock_slate"), QStringLiteral("nord_dark"),
        QStringLiteral("solarized_dark"), QStringLiteral("github_light"),
        QStringLiteral("paper_nord"),     QStringLiteral("solarized_light"),
        QStringLiteral("catppuccin_latte"),
    };
    for (const QString& themeId : allThemes) {
      tm.applyTheme(themeId, false);
      QCoreApplication::processEvents();
      const auto& tc = mem.resolvedThemeColors();
      QVERIFY2(contrastRatio(tc.headerFg, tc.canvasBg) >= 4.5, qPrintable(themeId));
      QVERIFY2(contrastRatio(tc.addressFg, tc.canvasBg) >= 4.5, qPrintable(themeId));
      QVERIFY2(contrastRatio(tc.hexByteFg, tc.canvasBg) >= 4.5, qPrintable(themeId));
      QVERIFY2(contrastRatio(tc.zeroByteFg, tc.canvasBg) >= 3.2, qPrintable(themeId));
      QVERIFY2(contrastRatio(tc.asciiFg, tc.canvasBg) >= 4.5, qPrintable(themeId));
      QVERIFY2(contrastRatio(tc.changedDiffFg, tc.canvasBg) >= 4.5, qPrintable(themeId));
      QVERIFY2(contrastRatio(tc.patchedFg, tc.canvasBg) >= 4.5, qPrintable(themeId));
      QVERIFY2(contrastRatio(tc.diffBadgeFg, tc.diffBadgeBg) >= 4.5, qPrintable(themeId));
      QVERIFY2(contrastRatio(tc.overlayBannerFg, tc.canvasBg) >= 4.5, qPrintable(themeId));
      QVERIFY2(contrastRatio(tc.overlayFieldFg, tc.canvasBg) >= 4.5, qPrintable(themeId));
      QVERIFY2(contrastRatio(tc.overlayTypeFg, tc.canvasBg) >= 4.5, qPrintable(themeId));
      QVERIFY2(contrastRatio(tc.overlayValueFg, tc.canvasBg) >= 4.5, qPrintable(themeId));
      QVERIFY2(contrastRatio(tc.overlayPaddingFg, tc.canvasBg) >= 4.5, qPrintable(themeId));
      QVERIFY2(contrastRatio(tc.placeholderFg, tc.canvasBg) >= 4.5, qPrintable(themeId));
      QVERIFY2(contrastRatio(tc.sourceLiveFg, tc.headerBg) >= 4.5, qPrintable(themeId));
      QVERIFY2(contrastRatio(tc.sourceStaticFg, tc.headerBg) >= 4.5, qPrintable(themeId));
      QVERIFY2(contrastRatio(tc.sourceIdleFg, tc.headerBg) >= 4.5, qPrintable(themeId));
    }

    // Verify cross-rank diff tabs also update colors live on theme switch.
    gridlock::ui::MemoryDiffBatchResult batch;
    batch.scope = gridlock::ui::MemoryCompareScope::Ranks;
    batch.baseline.rank = 0;
    batch.baseline.label = QStringLiteral("Rank 0");
    batch.baseline.resolvedAddress = 0x401000;
    batch.baseline.isBaseline = true;
    batch.baseline.bytes = baseBytes;
    gridlock::ui::MemoryDiffTargetEntry tgt;
    tgt.rank = 1;
    tgt.label = QStringLiteral("Rank 1");
    tgt.resolvedAddress = 0x401000;
    tgt.bytes = nextBytes;
    batch.targets = {tgt};

    tm.applyTheme(QStringLiteral("gridlock_slate"), false);
    mem.displayTabbedMemoryDiff(batch);
    QCoreApplication::processEvents();
    auto* diffTabs = mem.diffTabWidget();
    QVERIFY(diffTabs != nullptr && diffTabs->count() >= 2);
    auto* darkDiffEdit = qobject_cast<QTextEdit*>(diffTabs->widget(1));
    QVERIFY(darkDiffEdit != nullptr);
    const QColor darkDiffCanvas = darkDiffEdit->palette().color(QPalette::Base);

    tm.applyTheme(QStringLiteral("github_light"), false);
    QCoreApplication::processEvents();
    auto* lightDiffEdit = qobject_cast<QTextEdit*>(diffTabs->widget(1));
    QVERIFY(lightDiffEdit != nullptr);
    QVERIFY(lightDiffEdit->palette().color(QPalette::Base) != darkDiffCanvas);

    // Verify standalone MemoryProfilerWidget updates live on ThemeManager switch.
    gridlock::ui::MemoryProfilerWidget profiler;
    tm.applyTheme(QStringLiteral("gridlock_slate"), false);
    QCoreApplication::processEvents();
    const QString darkProfQss = profiler.findChild<QTableWidget*>(QStringLiteral("memoryBreakdownTable"))->styleSheet();
    tm.applyTheme(QStringLiteral("github_light"), false);
    QCoreApplication::processEvents();
    const QString lightProfQss = profiler.findChild<QTableWidget*>(QStringLiteral("memoryBreakdownTable"))->styleSheet();
    QVERIFY(darkProfQss != lightProfQss);
  }
};

QTEST_MAIN(TestMemViewThemeColors)
#include "test_memview_theme_colors.moc"
