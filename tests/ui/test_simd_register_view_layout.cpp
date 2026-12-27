/**
 * @file test_simd_register_view_layout.cpp
 * @brief Headless UI layout regression tests verifying RegisterView & SIMD inspection
 *        stay visible, non-collapsing, wrapped, and scrollable on smaller resolutions
 *        (1280x720, 1024x768) and narrow dock widths (420px, 320px), including 14 pt font
 *        scaling and dark/light ThemeManager palettes.
 */

#include "ScopedEnvGuard.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/memory/RegisterView.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDockWidget>
#include <QFont>
#include <QFontMetrics>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QScrollBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeWidget>
#include <QtTest/QtTest>

#include <cstring>
#include <vector>

namespace {

using gridlock::core::ThemeManager;
using gridlock::core::hpc::CpuArch;
using gridlock::ui::MainWindow;
using gridlock::ui::RegisterView;

QString hexFromFloatsLE(const std::vector<float>& vals) {
  QString out = QStringLiteral("0x");
  for (auto it = vals.rbegin(); it != vals.rend(); ++it) {
    uint32_t bits = 0;
    std::memcpy(&bits, &(*it), sizeof(bits));
    out += QStringLiteral("%1").arg(bits, 8, 16, QLatin1Char('0'));
  }
  return out;
}

QHash<QString, QString> makeWideX86SimdRegisters(float lane0Delta = 0.0f) {
  QHash<QString, QString> regs;
  regs.insert(QStringLiteral("rip"), QStringLiteral("0x0000000000401120 <compute_stencil+0>"));
  regs.insert(QStringLiteral("rsp"), QStringLiteral("0x00007fffffffe480"));
  regs.insert(QStringLiteral("rbp"), QStringLiteral("0x00007fffffffe4a0"));
  regs.insert(QStringLiteral("rax"), QStringLiteral("0x0000000000000042"));
  regs.insert(QStringLiteral("rbx"), QStringLiteral("0x0000000000000001"));
  regs.insert(QStringLiteral("rcx"), QStringLiteral("0x00007ffff7dc45a0"));
  regs.insert(QStringLiteral("rdx"), QStringLiteral("0x00007fffffffe598"));
  regs.insert(QStringLiteral("rsi"), QStringLiteral("0x00007fffffffe588"));
  regs.insert(QStringLiteral("rdi"), QStringLiteral("0x00007fffffffe600"));
  regs.insert(QStringLiteral("r8"), QStringLiteral("0x0000000000000010"));
  regs.insert(QStringLiteral("r9"), QStringLiteral("0x00007ffff7fe3b80"));
  regs.insert(QStringLiteral("eflags"), QStringLiteral("0x00000246 [ PF ZF IF ]"));
  regs.insert(QStringLiteral("mxcsr"), QStringLiteral("0x00009f80"));
  regs.insert(QStringLiteral("k1"), QStringLiteral("0x000000000000aaaa"));

  for (int i = 0; i < 16; ++i) {
    std::vector<float> xmm(4);
    for (int lane = 0; lane < 4; ++lane) {
      xmm[lane] = static_cast<float>(i + 1) + static_cast<float>(lane) * 0.25f +
                  ((i == 0 && lane == 0) ? lane0Delta : 0.0f);
    }
    regs.insert(QStringLiteral("xmm%1").arg(i), hexFromFloatsLE(xmm));
  }

  std::vector<float> ymm(8);
  for (int lane = 0; lane < 8; ++lane) ymm[lane] = static_cast<float>(lane + 1) * 1.5f;
  regs.insert(QStringLiteral("ymm0"), hexFromFloatsLE(ymm));

  std::vector<float> zmm(16);
  for (int lane = 0; lane < 16; ++lane) {
    zmm[lane] = static_cast<float>(lane + 1) * 3.125f + ((lane == 0) ? lane0Delta : 0.0f);
  }
  regs.insert(QStringLiteral("zmm0"), hexFromFloatsLE(zmm));
  return regs;
}

QHash<QString, QString> makeWideAArch64SimdRegisters() {
  QHash<QString, QString> regs;
  regs.insert(QStringLiteral("pc"), QStringLiteral("0x0000000000402000"));
  regs.insert(QStringLiteral("sp"), QStringLiteral("0x0000fffff0001000"));
  regs.insert(QStringLiteral("x0"), QStringLiteral("0x0000000000000001"));
  regs.insert(QStringLiteral("x1"), QStringLiteral("0x0000fffff0002000"));
  regs.insert(QStringLiteral("fpcr"), QStringLiteral("0x01000000"));
  for (int i = 0; i < 32; ++i) {
    std::vector<float> v(4, static_cast<float>(i) + 0.5f);
    regs.insert(QStringLiteral("v%1").arg(i), hexFromFloatsLE(v));
  }
  std::vector<float> z0(8, 2.25f);
  regs.insert(QStringLiteral("z0"), hexFromFloatsLE(z0));
  return regs;
}

QTreeWidgetItem* findTreeItemByCol0(QTreeWidget* tree, const QString& text) {
  if (!tree) return nullptr;
  for (int g = 0; g < tree->topLevelItemCount(); ++g) {
    QTreeWidgetItem* grp = tree->topLevelItem(g);
    if (!grp) continue;
    if (grp->text(0).compare(text, Qt::CaseInsensitive) == 0) return grp;
    for (int r = 0; r < grp->childCount(); ++r) {
      QTreeWidgetItem* reg = grp->child(r);
      if (reg && reg->text(0).compare(text, Qt::CaseInsensitive) == 0) return reg;
    }
  }
  return nullptr;
}

void verifyChildrenInsideParentHorizontalBounds(QWidget* container, const QString& label) {
  QVERIFY2(container != nullptr, qPrintable(label));
  const QRect bounds = container->rect();
  const auto children = container->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly);
  for (QWidget* child : children) {
    if (!child || !child->isVisibleTo(container)) continue;
    const QRect g = child->geometry();
    QVERIFY2(g.width() > 0 && g.height() > 0,
             qPrintable(QStringLiteral("%1 child %2 (%3) has empty geometry %4x%5")
                            .arg(label, child->objectName(), QString::fromLatin1(child->metaObject()->className()))
                            .arg(g.width())
                            .arg(g.height())));
    QVERIFY2(g.left() >= bounds.left() && g.right() <= bounds.right(),
             qPrintable(QStringLiteral("%1 child %2 (%3) clips horizontally: child=[%4..%5] container=[%6..%7]")
                            .arg(label, child->objectName(), QString::fromLatin1(child->metaObject()->className()))
                            .arg(g.left())
                            .arg(g.right())
                            .arg(bounds.left())
                            .arg(bounds.right())));
  }
}

void pumpLayout() {
  QApplication::processEvents();
  QApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
  QApplication::processEvents();
}

}  // namespace

class TestSimdRegisterViewLayout : public QObject {
  Q_OBJECT

 private slots:
  void testSmallResolutionMainWindowKeepsSimdViewVisibleAndUncrushed() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    MainWindow mw;
    mw.show();
    pumpLayout();

    mw.setWorkspacePerspective(MainWindow::WorkspacePerspective::Binary, true);
    auto* regsDock = mw.findChild<QDockWidget*>(QStringLiteral("RegisterViewDock"));
    QVERIFY(regsDock != nullptr);
    regsDock->setVisible(true);
    regsDock->raise();
    pumpLayout();

    RegisterView* regView = mw.registerView();
    QVERIFY(regView != nullptr);
    regView->updateRegisters(makeWideX86SimdRegisters());
    regView->setActiveOpmaskRegister(QStringLiteral("k1"));
    QTreeWidget* tree = regView->registerTree();
    QVERIFY(tree != nullptr);
    if (QTreeWidgetItem* zmm0 = findTreeItemByCol0(tree, QStringLiteral("zmm0"))) {
      zmm0->setExpanded(true);
    }

    for (const QSize sz : {QSize(1280, 720), QSize(1024, 768)}) {
      mw.resize(sz);
      pumpLayout();

      const QSize mwMinHint = mw.minimumSizeHint();
      const QSize rvMinHint = regView->minimumSizeHint();
      const QRect vp = tree->viewport()->rect();
      const int minReadableRowsH = tree->fontMetrics().height() * 3;
      qInfo().noquote() << QStringLiteral(
                               "[RES %1x%2] mw=%3x%4 mwMin=%5x%6 dock=%7x%8 rv=%9x%10 rvMin=%11x%12 "
                               "tree=%13x%14 vp=%15x%16 hScrollMax=%17 vScrollMax=%18")
                               .arg(sz.width())
                               .arg(sz.height())
                               .arg(mw.width())
                               .arg(mw.height())
                               .arg(mwMinHint.width())
                               .arg(mwMinHint.height())
                               .arg(regsDock->width())
                               .arg(regsDock->height())
                               .arg(regView->width())
                               .arg(regView->height())
                               .arg(rvMinHint.width())
                               .arg(rvMinHint.height())
                               .arg(tree->width())
                               .arg(tree->height())
                               .arg(vp.width())
                               .arg(vp.height())
                               .arg(tree->horizontalScrollBar()->maximum())
                               .arg(tree->verticalScrollBar()->maximum());

      QVERIFY2(mwMinHint.width() <= sz.width(),
               qPrintable(QStringLiteral("MainWindow minimumSizeHint().width()=%1 exceeds %2")
                              .arg(mwMinHint.width())
                              .arg(sz.width())));
      QVERIFY(regsDock->isVisible());
      QVERIFY(regView->isVisible());
      QVERIFY(tree->width() > 0 && tree->height() > 0);
      QVERIFY2(vp.height() >= minReadableRowsH,
               qPrintable(QStringLiteral("At %1x%2 tree viewport height %3 < 3 rows (%4)")
                              .arg(sz.width())
                              .arg(sz.height())
                              .arg(vp.height())
                              .arg(minReadableRowsH)));
      QVERIFY2(tree->horizontalScrollBar()->maximum() > 0,
               qPrintable(QStringLiteral("At %1x%2 wide SIMD horizontal scrollbar did not activate")
                              .arg(sz.width())
                              .arg(sz.height())));
    }
  }

  void testNarrowDockWidthsScrollingAndLaneReadability() {
    RegisterView x86View;
    x86View.updateRegisters(makeWideX86SimdRegisters());
    x86View.setActiveOpmaskRegister(QStringLiteral("k1"));
    QTreeWidget* tree = x86View.registerTree();
    auto* table = x86View.findChild<QTableWidget*>(QStringLiteral("cutterRegisterTable"));
    auto* tabs = x86View.findChild<QTabWidget*>(QStringLiteral("registerViewTabs"));
    QVERIFY(tree && table && tabs);

    if (QTreeWidgetItem* zmm0 = findTreeItemByCol0(tree, QStringLiteral("zmm0"))) {
      zmm0->setExpanded(true);
    }

    x86View.show();
    for (const int dockWidth : {420, 320}) {
      tabs->setCurrentWidget(tree);
      x86View.resize(dockWidth, 300);
      pumpLayout();

      const QSize minHint = x86View.minimumSizeHint();
      const QRect vp = tree->viewport()->rect();
      const int minRowsH = tree->fontMetrics().height() * 3;
      const int minCol0W = tree->fontMetrics().horizontalAdvance(QStringLiteral("[15] (f32)"));
      const int minCol1W = tree->fontMetrics().horizontalAdvance(QStringLiteral("0x0000000000000000"));
      qInfo().noquote() << QStringLiteral(
                               "[NARROW %1x300] rv=%2x%3 minHint=%4x%5 tree=%6x%7 vp=%8x%9 "
                               "col0=%10 col1=%11 hMax=%12 vMax=%13")
                               .arg(dockWidth)
                               .arg(x86View.width())
                               .arg(x86View.height())
                               .arg(minHint.width())
                               .arg(minHint.height())
                               .arg(tree->width())
                               .arg(tree->height())
                               .arg(vp.width())
                               .arg(vp.height())
                               .arg(tree->columnWidth(0))
                               .arg(tree->columnWidth(1))
                               .arg(tree->horizontalScrollBar()->maximum())
                               .arg(tree->verticalScrollBar()->maximum());

      QVERIFY2(minHint.width() <= dockWidth,
               qPrintable(QStringLiteral("RegisterView minimumSizeHint().width()=%1 exceeds narrow width %2")
                              .arg(minHint.width())
                              .arg(dockWidth)));
      QVERIFY2(vp.height() >= minRowsH,
               qPrintable(QStringLiteral("At %1px wide tree viewport height %2 < 3 rows (%3)")
                              .arg(dockWidth)
                              .arg(vp.height())
                              .arg(minRowsH)));
      QVERIFY2(tree->horizontalScrollBar()->maximum() > 0,
               qPrintable(QStringLiteral("At %1px wide tree horizontal scrollbar must activate for ZMM0").arg(dockWidth)));
      QVERIFY2(tree->verticalScrollBar()->maximum() > 0,
               qPrintable(QStringLiteral("At %1px wide tree vertical scrollbar must activate").arg(dockWidth)));
      QVERIFY2(tree->columnWidth(0) >= minCol0W,
               qPrintable(QStringLiteral("Column 0 width %1 crushed below lane label %2")
                              .arg(tree->columnWidth(0))
                              .arg(minCol0W)));
      QVERIFY2(tree->columnWidth(1) >= minCol1W,
               qPrintable(QStringLiteral("Column 1 width %1 crushed below readable value width %2")
                              .arg(tree->columnWidth(1))
                              .arg(minCol1W)));

      // Flat Table tab must also scroll horizontally for wide SIMD hex values.
      tabs->setCurrentWidget(table);
      pumpLayout();
      QVERIFY2(table->horizontalScrollBar()->maximum() > 0,
               qPrintable(QStringLiteral("At %1px wide flat table horizontal scrollbar must activate for ZMM0").arg(dockWidth)));
      QVERIFY(table->columnWidth(0) >= table->fontMetrics().horizontalAdvance(QStringLiteral("eflags")));
    }

    // Verify AArch64 NEON/SVE (v0-v31, z0) also stays visible and scrollable at 320px.
    RegisterView armView;
    armView.updateRegisters(makeWideAArch64SimdRegisters());
    QCOMPARE(armView.detectedArchitecture(), CpuArch::AArch64);
    QTreeWidget* armTree = armView.registerTree();
    QVERIFY(armTree != nullptr);
    if (QTreeWidgetItem* v0 = findTreeItemByCol0(armTree, QStringLiteral("v0"))) {
      v0->setExpanded(true);
    }
    armView.resize(320, 300);
    armView.show();
    pumpLayout();
    QVERIFY(armView.minimumSizeHint().width() <= 320);
    QVERIFY(armTree->viewport()->height() >= armTree->fontMetrics().height() * 3);
    QVERIFY(armTree->horizontalScrollBar()->maximum() > 0);
    QVERIFY(armTree->verticalScrollBar()->maximum() > 0);
  }

  void testToolbarControlsWrapWithoutClippingUnderNarrowWidthAnd14PtFont() {
    RegisterView rv;
    rv.updateRegisters(makeWideX86SimdRegisters());
    rv.setActiveOpmaskRegister(QStringLiteral("k1"));
    rv.show();

    auto* simdBar = rv.findChild<QWidget*>(QStringLiteral("registerSimdToolbar"));
    auto* fpBar = rv.findChild<QWidget*>(QStringLiteral("registerFpTrapBar"));
    auto* abiSection = rv.findChild<QWidget*>(QStringLiteral("abiArgsSection"));
    auto* laneCombo = rv.laneFormatCombo();
    auto* maskCombo = rv.opmaskCombo();
    QVERIFY(simdBar && fpBar && abiSection && laneCombo && maskCombo);
    QVERIFY(maskCombo->isVisible());

    // Default font at 420px and 320px.
    for (const int w : {420, 320}) {
      rv.resize(w, 320);
      pumpLayout();
      QVERIFY2(rv.minimumSizeHint().width() <= w,
               qPrintable(QStringLiteral("minimumSizeHint().width()=%1 exceeds %2")
                              .arg(rv.minimumSizeHint().width())
                              .arg(w)));
      QVERIFY2(rv.width() <= w,
               qPrintable(QStringLiteral("RegisterView inflated width to %1 > %2").arg(rv.width()).arg(w)));
      verifyChildrenInsideParentHorizontalBounds(simdBar, QStringLiteral("simdBar@%1px").arg(w));
      verifyChildrenInsideParentHorizontalBounds(fpBar, QStringLiteral("fpBar@%1px").arg(w));
      if (auto* abiHeaderBar = rv.findChild<QWidget*>(QStringLiteral("abiArgsHeaderBar"))) {
        verifyChildrenInsideParentHorizontalBounds(abiHeaderBar, QStringLiteral("abiHeaderBar@%1px").arg(w));
      } else {
        verifyChildrenInsideParentHorizontalBounds(abiSection, QStringLiteral("abiSection@%1px").arg(w));
      }
    }

    // Explicitly expanding ABI table at 320x300 must keep SIMD tree readable and uncrushed.
    if (auto* abiToggle = rv.findChild<QToolButton*>(QStringLiteral("abiArgsToggleBtn"))) {
      rv.resize(320, 300);
      pumpLayout();
      abiToggle->setChecked(true);
      pumpLayout();
      QVERIFY(rv.abiArgumentsTable()->isVisible());
      QVERIFY(rv.registerTree()->viewport()->height() >= rv.registerTree()->fontMetrics().height() * 3);
      abiToggle->setChecked(false);
      pumpLayout();
    }

    // Enlarged 14 pt font at 320px: controls must wrap inside bounds and combos must scale vertically.
    QFont bigFont = rv.font();
    bigFont.setPointSize(14);
    rv.setFont(bigFont);
    rv.resize(320, 360);
    pumpLayout();

    QVERIFY2(rv.width() <= 320,
             qPrintable(QStringLiteral("14pt RegisterView inflated width to %1 > 320").arg(rv.width())));
    verifyChildrenInsideParentHorizontalBounds(simdBar, QStringLiteral("simdBar@320px-14pt"));
    verifyChildrenInsideParentHorizontalBounds(fpBar, QStringLiteral("fpBar@320px-14pt"));
    if (auto* abiHeaderBar = rv.findChild<QWidget*>(QStringLiteral("abiArgsHeaderBar"))) {
      verifyChildrenInsideParentHorizontalBounds(abiHeaderBar, QStringLiteral("abiHeaderBar@320px-14pt"));
    }

    const int laneFmH = laneCombo->fontMetrics().height();
    const int maskFmH = maskCombo->fontMetrics().height();
    QCOMPARE(laneCombo->maximumHeight(), QWIDGETSIZE_MAX);
    QCOMPARE(maskCombo->maximumHeight(), QWIDGETSIZE_MAX);
    QVERIFY2(laneCombo->height() >= laneFmH + 2,
             qPrintable(QStringLiteral("laneCombo height %1 clips 14pt font height %2")
                            .arg(laneCombo->height())
                            .arg(laneFmH)));
    QVERIFY2(maskCombo->height() >= maskFmH + 2,
             qPrintable(QStringLiteral("maskCombo height %1 clips 14pt font height %2")
                            .arg(maskCombo->height())
                            .arg(maskFmH)));

    // Accessible names on interactive controls (WCAG 4.1.2).
    for (const char* objName : {
             "registerSearchEdit",
             "simdLaneFormatCombo",
             "avx512OpmaskCombo",
             "fpTrapInvalidCheck",
             "fpTrapDivZeroCheck",
             "fpTrapOverflowCheck",
             "fpTrapUnderflowCheck",
             "castRegisterTypeBtn",
             "registerTreeWidget",
             "cutterRegisterTable",
         }) {
      auto* w = rv.findChild<QWidget*>(QString::fromLatin1(objName));
      QVERIFY2(w != nullptr, objName);
      QVERIFY2(!w->accessibleName().trimmed().isEmpty(),
               qPrintable(QStringLiteral("Interactive control #%1 is missing accessibleName").arg(QString::fromLatin1(objName))));
    }
  }

  void testDarkAndLightThemePaletteTokensAndContrast() {
    auto& tm = ThemeManager::instance();
    const QString origTheme = tm.activeThemeId();
    const auto restoreTheme = qScopeGuard([&tm, origTheme]() {
      tm.applyTheme(origTheme.isEmpty() ? QStringLiteral("gridlock_slate") : origTheme, false);
    });

    RegisterView rv;
    rv.updateRegisters(makeWideX86SimdRegisters(0.0f));
    rv.updateRegisters(makeWideX86SimdRegisters(1.5f));
    rv.setActiveOpmaskRegister(QStringLiteral("k1"));

    QTreeWidget* tree = rv.registerTree();
    QVERIFY(tree != nullptr);

    for (const QString& themeId : {QStringLiteral("gridlock_slate"), QStringLiteral("daylight_light")}) {
      tm.applyTheme(themeId, false);
      pumpLayout();
      const auto pal = tm.paletteForTheme(themeId);
      const QColor canvasBg(pal.canvasHex);
      QCOMPARE(tree->palette().color(QPalette::Base), canvasBg);
      QCOMPARE(tree->palette().color(QPalette::Text), QColor(pal.textHex));
      QVERIFY2(ThemeManager::ThemePalette::wcagContrastRatio(tree->palette().color(QPalette::Text), canvasBg) >= 4.5,
               qPrintable(themeId));

      QTreeWidgetItem* zmm0 = findTreeItemByCol0(tree, QStringLiteral("zmm0"));
      QVERIFY(zmm0 != nullptr);
      const QColor zmmBg =
          zmm0->background(0).style() != Qt::NoBrush ? zmm0->background(0).color() : canvasBg;
      const QColor zmmFg = zmm0->foreground(0).color();
      QVERIFY2(ThemeManager::ThemePalette::wcagContrastRatio(zmmFg, zmmBg) >= 4.5,
               qPrintable(QStringLiteral("Low modified-SIMD contrast in %1: %2 on %3")
                              .arg(themeId, zmmFg.name(), zmmBg.name())));
    }
  }
};

QTEST_MAIN(TestSimdRegisterViewLayout)
#include "test_simd_register_view_layout.moc"
