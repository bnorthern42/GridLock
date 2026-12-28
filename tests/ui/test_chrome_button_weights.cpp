#include <QApplication>
#include <QFont>
#include <QImage>
#include <QPushButton>
#include <QRegularExpression>
#include <QStyle>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QToolBar>
#include <QToolButton>
#include <QtTest/QtTest>

#include "ScopedEnvGuard.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/docks/BuildDiagnosticsDockWidget.hpp"
#include "ui/mainwindow/MainWindow.hpp"

namespace {

int effectiveWeight(QWidget* w) {
  if (!w) return -1;
  w->ensurePolished();
  if (QStyle* st = w->style()) {
    st->unpolish(w);
    st->polish(w);
  }
  return static_cast<int>(w->font().weight());
}

bool hasBoldWeightInQss(const QString& qss) {
  static const QRegularExpression kBoldRx(
      QStringLiteral(R"(font-weight\s*:\s*(bold|700|800|900)\b)"),
      QRegularExpression::CaseInsensitiveOption);
  return kBoldRx.match(qss).hasMatch();
}

int countDifferingPixels(const QImage& a, const QImage& b) {
  if (a.isNull() || b.isNull()) return 0;
  const QImage ia = a.convertToFormat(QImage::Format_ARGB32);
  const QImage ib = b.convertToFormat(QImage::Format_ARGB32);
  const int w = qMin(ia.width(), ib.width());
  const int h = qMin(ia.height(), ib.height());
  int diff = 0;
  for (int y = 0; y < h; ++y) {
    const auto* la = reinterpret_cast<const QRgb*>(ia.constScanLine(y));
    const auto* lb = reinterpret_cast<const QRgb*>(ib.constScanLine(y));
    for (int x = 0; x < w; ++x) {
      if (la[x] != lb[x]) ++diff;
    }
  }
  return diff;
}

}  // namespace

class TestChromeButtonWeights : public QObject {
  Q_OBJECT

private slots:
  void testPerspectiveTabsAndBottomPanelButtonWeights() {
    QTemporaryDir isolatedHome;
    QVERIFY(isolatedHome.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR", isolatedHome.path().toUtf8());
    const gridlock::ui_test::ScopedEnvGuard xdgCfgGuard("XDG_CONFIG_HOME", isolatedHome.filePath("cfg").toUtf8());
    const gridlock::ui_test::ScopedEnvGuard xdgStateGuard("XDG_STATE_HOME", isolatedHome.filePath("state").toUtf8());
    const gridlock::ui_test::ScopedEnvGuard xdgCacheGuard("XDG_CACHE_HOME", isolatedHome.filePath("cache").toUtf8());

    auto& tm = gridlock::core::ThemeManager::instance();
    gridlock::ui::MainWindow mw;
    mw.resize(1280, 720);
    mw.show();
    QCoreApplication::processEvents();

    auto* mainToolBar = mw.findChild<QToolBar*>(QStringLiteral("MainToolbar"));
    auto* srcBtn = mw.findChild<QPushButton*>(QStringLiteral("perspectiveSourceBtn"));
    auto* dbgBtn = mw.findChild<QPushButton*>(QStringLiteral("perspectiveDebugBtn"));
    auto* binBtn = mw.findChild<QPushButton*>(QStringLiteral("perspectiveBinaryBtn"));
    auto* bottomTabs = mw.findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"));
    QVERIFY(mainToolBar != nullptr);
    QVERIFY(srcBtn != nullptr);
    QVERIFY(dbgBtn != nullptr);
    QVERIFY(binBtn != nullptr);
    QVERIFY(bottomTabs != nullptr);

    int buildTabIdx = -1;
    for (int i = 0; i < bottomTabs->count(); ++i) {
      if (bottomTabs->tabText(i).contains(QStringLiteral("Build"), Qt::CaseInsensitive)) {
        buildTabIdx = i;
        break;
      }
    }
    QVERIFY2(buildTabIdx >= 0, "Expected Build tab inside BottomConsoleTabs");
    bottomTabs->setCurrentIndex(buildTabIdx);
    QCoreApplication::processEvents();

    auto* buildDock = mw.findChild<gridlock::ui::BuildDiagnosticsDockWidget*>(QStringLiteral("BuildDiagnosticsDock"));
    QVERIFY(buildDock != nullptr);
    auto* rawLogBtn = buildDock->findChild<QPushButton*>(QStringLiteral("buildToggleRawLogBtn"));
    auto* filterAllBtn = buildDock->findChild<QPushButton*>(QStringLiteral("buildFilterAllBtn"));
    auto* filterErrBtn = buildDock->findChild<QPushButton*>(QStringLiteral("buildFilterErrorsBtn"));
    auto* filterWarnBtn = buildDock->findChild<QPushButton*>(QStringLiteral("buildFilterWarningsBtn"));
    QVERIFY(rawLogBtn != nullptr);
    QVERIFY(filterAllBtn != nullptr);
    QVERIFY(filterErrBtn != nullptr);
    QVERIFY(filterWarnBtn != nullptr);

    const QStringList themes = {QStringLiteral("gridlock_slate"), QStringLiteral("github_light")};
    for (const QString& themeId : themes) {
      tm.applyTheme(themeId, false);
      mw.resize(1280, 720);
      mw.setWorkspacePerspective(QStringLiteral("Debug"));
      bottomTabs->setCurrentIndex(buildTabIdx);
      QCoreApplication::processEvents();

      // 1. Perspective buttons (Source / Debug / Binary)
      const QString tbQss = mainToolBar->styleSheet();
      QVERIFY2(!hasBoldWeightInQss(tbQss),
               qPrintable(QStringLiteral("[%1] MainToolbar QSS contains bold/700+ weight").arg(themeId)));
      QVERIFY2(tbQss.contains(QStringLiteral("QPushButton#perspectiveBinaryBtn:checked {")) &&
                   tbQss.contains(QStringLiteral("font-weight: 600;")),
               qPrintable(QStringLiteral("[%1] Active perspective button must use semibold (600) cue").arg(themeId)));

      QVERIFY(dbgBtn->isChecked());
      QVERIFY(!srcBtn->isChecked());
      QVERIFY(!binBtn->isChecked());

      for (QPushButton* pb : {srcBtn, dbgBtn, binBtn}) {
        const int w = effectiveWeight(pb);
        QVERIFY2(w <= QFont::Normal && w < QFont::Bold,
                 qPrintable(QStringLiteral("[%1] %2 base weight=%3, expected <= 400 (< 700)")
                                .arg(themeId, pb->objectName())
                                .arg(w)));
        QVERIFY2(pb->sizeHint().width() <= pb->width(),
                 qPrintable(QStringLiteral("[%1] %2 clipped at 1280x720: sizeHint=%3 > width=%4")
                                .arg(themeId, pb->objectName())
                                .arg(pb->sizeHint().width())
                                .arg(pb->width())));
      }

      // Active vs inactive perspective must visually differentiate (accent pill + semibold) with zero width jitter.
      const QImage srcInactiveImg = srcBtn->grab().toImage();
      const int srcWidthBefore = srcBtn->width();
      mw.setWorkspacePerspective(QStringLiteral("Source"));
      QCoreApplication::processEvents();
      QVERIFY(srcBtn->isChecked());
      const QImage srcActiveImg = srcBtn->grab().toImage();
      QVERIFY2(countDifferingPixels(srcInactiveImg, srcActiveImg) > 50,
               qPrintable(QStringLiteral("[%1] Active SOURCE button must visually differ from inactive").arg(themeId)));
      QCOMPARE(srcBtn->width(), srcWidthBefore);
      QVERIFY2(effectiveWeight(srcBtn) < QFont::Bold, qPrintable(themeId));

      mw.setWorkspacePerspective(QStringLiteral("Binary"));
      QCoreApplication::processEvents();
      QVERIFY(binBtn->isChecked());
      QVERIFY2(effectiveWeight(binBtn) < QFont::Bold, qPrintable(themeId));

      // 2. Bottom panel container (#BottomConsoleTabs) must not force bold/600 onto idle buttons or tabs.
      const QString bottomQss = bottomTabs->styleSheet();
      QVERIFY2(!hasBoldWeightInQss(bottomQss),
               qPrintable(QStringLiteral("[%1] BottomConsoleTabs QSS contains bold/700+ weight").arg(themeId)));
      QVERIFY2(bottomQss.contains(QStringLiteral("QTabBar::tab {")) &&
                   bottomQss.contains(QStringLiteral("QTabBar::tab:selected {")) &&
                   bottomQss.contains(QStringLiteral("font-weight: 400;")) &&
                   bottomQss.contains(QStringLiteral("font-weight: 600;")),
               qPrintable(QStringLiteral("[%1] BottomConsoleTabs must use 400 inactive / 600 selected").arg(themeId)));
      const int stackedBtnIdx = bottomQss.indexOf(QStringLiteral("QStackedWidget QPushButton {"));
      QVERIFY(stackedBtnIdx >= 0);
      QVERIFY2(!bottomQss.mid(stackedBtnIdx, 220).contains(QStringLiteral("font-weight: 600")),
               qPrintable(QStringLiteral("[%1] BottomConsoleTabs cascades 600 onto idle QPushButtons").arg(themeId)));

      // 3. Build dock buttons: Raw Log, All, Errors, Warnings, and non-checkable actions.
      const QString buildQss = buildDock->styleSheet();
      QVERIFY2(!hasBoldWeightInQss(buildQss),
               qPrintable(QStringLiteral("[%1] BuildDiagnosticsDock QSS contains bold/700+ weight").arg(themeId)));
      QVERIFY2(buildQss.contains(QStringLiteral("QPushButton#buildToggleRawLogBtn:checked")) &&
                   buildQss.contains(QStringLiteral("font-weight: 600;")),
               qPrintable(QStringLiteral("[%1] Checked Raw Log must use semibold (600)").arg(themeId)));

      rawLogBtn->setChecked(false);
      QCoreApplication::processEvents();
      const QImage rawOffImg = rawLogBtn->grab().toImage();
      const int rawWidthOff = rawLogBtn->width();
      QVERIFY2(effectiveWeight(rawLogBtn) <= QFont::Normal, qPrintable(themeId));

      rawLogBtn->setChecked(true);
      QCoreApplication::processEvents();
      const QImage rawOnImg = rawLogBtn->grab().toImage();
      QVERIFY2(countDifferingPixels(rawOffImg, rawOnImg) > 50,
               qPrintable(QStringLiteral("[%1] Checked Raw Log must visually differ from unchecked").arg(themeId)));
      QCOMPARE(rawLogBtn->width(), rawWidthOff);
      QVERIFY2(effectiveWeight(rawLogBtn) < QFont::Bold, qPrintable(themeId));

      filterErrBtn->setChecked(true);
      QCoreApplication::processEvents();
      QVERIFY2(effectiveWeight(filterErrBtn) < QFont::Bold, qPrintable(themeId));
      filterWarnBtn->setChecked(true);
      QCoreApplication::processEvents();
      QVERIFY2(effectiveWeight(filterWarnBtn) < QFont::Bold, qPrintable(themeId));
      filterAllBtn->setChecked(true);
      QCoreApplication::processEvents();
      QVERIFY2(effectiveWeight(filterAllBtn) < QFont::Bold, qPrintable(themeId));

      for (QPushButton* btn : buildDock->findChildren<QPushButton*>()) {
        if (!btn || !btn->isVisible()) continue;
        const int w = effectiveWeight(btn);
        QVERIFY2(w <= QFont::Normal && w < QFont::Bold,
                 qPrintable(QStringLiteral("[%1] Build dock button '%2' (%3) weight=%4, expected <= 400")
                                .arg(themeId, btn->text(), btn->objectName())
                                .arg(w)));
        QVERIFY2(btn->sizeHint().width() <= btn->width(),
                 qPrintable(QStringLiteral("[%1] Build button '%2' clipped: sizeHint=%3 > width=%4")
                                .arg(themeId, btn->text())
                                .arg(btn->sizeHint().width())
                                .arg(btn->width())));
      }

      // 4. Sibling bottom-panel tabs (Find in Files, Code Diagnostics, GDB Console, Terminal).
      for (int i = 0; i < bottomTabs->count(); ++i) {
        const QString title = bottomTabs->tabText(i);
        if (title.contains(QStringLiteral("Find in Files"), Qt::CaseInsensitive) ||
            title.contains(QStringLiteral("Code Diagnostics"), Qt::CaseInsensitive) ||
            title.contains(QStringLiteral("GDB Console"), Qt::CaseInsensitive) ||
            title.contains(QStringLiteral("Terminal"), Qt::CaseInsensitive)) {
          bottomTabs->setCurrentIndex(i);
          QCoreApplication::processEvents();
          QWidget* page = bottomTabs->currentWidget();
          QVERIFY(page != nullptr);
          QVERIFY2(!hasBoldWeightInQss(page->styleSheet()),
                   qPrintable(QStringLiteral("[%1] Bottom tab '%2' QSS contains bold/700+ weight")
                                  .arg(themeId, title)));
          for (QPushButton* btn : page->findChildren<QPushButton*>()) {
            if (!btn || !btn->isVisible()) continue;
            const int w = effectiveWeight(btn);
            QVERIFY2(w < QFont::Bold,
                     qPrintable(QStringLiteral("[%1] Bottom tab '%2' button '%3' (%4) bold weight=%5")
                                    .arg(themeId, title, btn->text(), btn->objectName())
                                    .arg(w)));
          }
          for (QToolButton* tb : page->findChildren<QToolButton*>()) {
            if (!tb || !tb->isVisible() || tb->text().trimmed().isEmpty()) continue;
            const int w = effectiveWeight(tb);
            QVERIFY2(w < QFont::Bold,
                     qPrintable(QStringLiteral("[%1] Bottom tab '%2' toolbutton '%3' (%4) bold weight=%5")
                                    .arg(themeId, title, tb->text(), tb->objectName())
                                    .arg(w)));
          }
        }
      }
    }
  }
};

QTEST_MAIN(TestChromeButtonWeights)
#include "test_chrome_button_weights.moc"
