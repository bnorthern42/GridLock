/**
 * @file test_ui_showcase.cpp
 * @brief Regression tests and 1200x820 screenshot capture for WorkstationProxyStyle and UiShowcaseDialog.
 */

#include "test_ui.hpp"

#include <cmath>

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileInfo>
#include <QGroupBox>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QSpinBox>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QToolButton>

#include "core/lsp/ClangdLspClient.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "core/utils/CliParser.hpp"
#include "ui/dialogs/debugger/ConditionalBreakpointDialog.hpp"
#include "ui/dialogs/project/ProjectWizard.hpp"
#include "ui/dialogs/project/UiShowcaseDialog.hpp"
#include "ui/dialogs/search/CommandPaletteDialog.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/style/WorkstationProxyStyle.hpp"

namespace {

int countPixelsNearColor(const QImage& img, const QRect& roi, const QColor& target, int tolerance) {
  int matches = 0;
  const QRect clipped = roi.intersected(img.rect());
  for (int y = clipped.top(); y <= clipped.bottom(); ++y) {
    for (int x = clipped.left(); x <= clipped.right(); ++x) {
      const QColor c = img.pixelColor(x, y);
      if (std::abs(c.red() - target.red()) <= tolerance &&
          std::abs(c.green() - target.green()) <= tolerance &&
          std::abs(c.blue() - target.blue()) <= tolerance) {
        ++matches;
      }
    }
  }
  return matches;
}

int countDistinctSampledColors(const QImage& img) {
  QSet<QRgb> unique;
  for (int y = 0; y < img.height(); y += 8) {
    for (int x = 0; x < img.width(); x += 8) {
      unique.insert(img.pixel(x, y));
    }
  }
  return static_cast<int>(unique.size());
}

}  // namespace

void TestMainWindowUI::testWorkstationProxyStyleAndUiShowcaseCapture() {
  auto& tm = gridlock::core::managers::ThemeManager::instance();
  const QString origTheme = tm.activeThemeId();

  // 1. Verify --ui-showcase CLI flag parsing.
  gridlock::core::utils::CliParser cli;
  QVERIFY(cli.parse({QStringLiteral("gridlock"), QStringLiteral("--ui-showcase")}));
  QVERIFY(cli.isUiShowcase());

  // 2. Verify hidden ui.control_showcase action and Command Palette discoverability.
  {
    auto& mw = gridlock::tests::acquireSharedMainWindow();
    auto* act = mw.findChild<QAction*>(QStringLiteral("ui.control_showcase"));
    QVERIFY(act != nullptr);
    QVERIFY(!act->isVisible());

    gridlock::ui::CommandPaletteDialog cp(&mw);
    cp.populateFromMainWindow(&mw);
    cp.openWithPrefix(QStringLiteral(">UI Control Showcase"));
    QVERIFY(cp.resultCount() > 0);
    cp.close();
  }
  // Release shared MainWindow before multi-theme showcase captures so QApplication::setStyleSheet() only polishes active dialogs.
  gridlock::tests::releaseSharedMainWindow();

  // 3. Render UiShowcaseDialog at 1200x820 in GridLock Slate (Dark) and Catppuccin Latte (Light).
  const QString repoRoot = QDir(QStringLiteral("docs/screenshots")).exists()
                               ? QDir::currentPath()
                               : QFileInfo(QStringLiteral("..")).absoluteFilePath();
  const QString envOutDir = qEnvironmentVariable("GRIDLOCK_SCREENSHOT_OUT_DIR");
  const QString screenshotsDir = !envOutDir.isEmpty() ? envOutDir : QDir(repoRoot).filePath(QStringLiteral("docs/screenshots"));
  QTemporaryDir tempShotsDir(QDir::tempPath() + QStringLiteral("/gridlock_showcase_shots-XXXXXX"));
  QVERIFY(tempShotsDir.isValid());

  tm.applyTheme(QStringLiteral("gridlock_slate"), false);
  QVERIFY(gridlock::ui::WorkstationProxyStyle::isInstalled());
  QCOMPARE(qApp->style()->pixelMetric(QStyle::PM_IndicatorWidth), 19);
  QCOMPARE(qApp->style()->pixelMetric(QStyle::PM_CheckBoxLabelSpacing), 8);
  QVERIFY(!qApp->styleSheet().contains(QStringLiteral("QCheckBox::indicator")));
  QVERIFY(!qApp->styleSheet().contains(QStringLiteral("QRadioButton::indicator")));

  gridlock::ui::UiShowcaseDialog dlg;
  dlg.resize(1200, 820);
  dlg.show();
  QApplication::processEvents();

  auto* cbUnchecked = dlg.findChild<QCheckBox*>(QStringLiteral("showcaseCheckUnchecked"));
  auto* cbChecked = dlg.findChild<QCheckBox*>(QStringLiteral("showcaseCheckChecked"));
  auto* rbUnselected = dlg.findChild<QRadioButton*>(QStringLiteral("showcaseRadioUnselected"));
  auto* rbSelected = dlg.findChild<QRadioButton*>(QStringLiteral("showcaseRadioSelected"));
  QVERIFY(cbUnchecked && cbChecked && rbUnselected && rbSelected);

  const QColor darkAccent(tm.activePalette().accentHex);
  const QImage darkCbOffImg = cbUnchecked->grab().toImage();
  const QImage darkCbOnImg = cbChecked->grab().toImage();
  QCOMPARE(countPixelsNearColor(darkCbOffImg, QRect(0, 0, 22, darkCbOffImg.height()), darkAccent, 24), 0);
  QVERIFY(countPixelsNearColor(darkCbOnImg, QRect(0, 0, 22, darkCbOnImg.height()), darkAccent, 32) > 40);

  const QImage darkImg = dlg.grab().toImage();
  QCOMPARE(darkImg.deviceIndependentSize().toSize(), QSize(1200, 820));
  QVERIFY(countDistinctSampledColors(darkImg) >= 24);
  QVERIFY(darkImg.pixelColor(20, 60).lightness() < 70);
  QVERIFY(gridlock::tests::saveScreenshotOrVerifyInTemp(
      darkImg, screenshotsDir, QStringLiteral("ui_controls_dark.png"), tempShotsDir.path(), 10000));

  // Switch live via showcaseThemeCombo to One Light / Catppuccin Latte (Light) and capture.
  const int latteIdx = dlg.themeCombo()->findData(QStringLiteral("one_light")) >= 0
                           ? dlg.themeCombo()->findData(QStringLiteral("one_light"))
                           : dlg.themeCombo()->findData(QStringLiteral("catppuccin_latte"));
  QVERIFY(latteIdx >= 0);
  dlg.themeCombo()->setCurrentIndex(latteIdx);
  QApplication::processEvents();

  const QColor lightAccent(tm.activePalette().accentHex);
  const QImage lightCbOffImg = cbUnchecked->grab().toImage();
  const QImage lightCbOnImg = cbChecked->grab().toImage();
  QCOMPARE(countPixelsNearColor(lightCbOffImg, QRect(0, 0, 22, lightCbOffImg.height()), lightAccent, 24), 0);
  QVERIFY(countPixelsNearColor(lightCbOnImg, QRect(0, 0, 22, lightCbOnImg.height()), lightAccent, 32) > 40);

  const QImage lightImg = dlg.grab().toImage();
  QCOMPARE(lightImg.deviceIndependentSize().toSize(), QSize(1200, 820));
  QVERIFY(countDistinctSampledColors(lightImg) >= 24);
  QVERIFY(lightImg.pixelColor(20, 60).lightness() > 200);
  QVERIFY(gridlock::tests::saveScreenshotOrVerifyInTemp(
      lightImg, screenshotsDir, QStringLiteral("ui_controls_light.png"), tempShotsDir.path(), 10000));

  // UX-115: UiShowcaseDialog uses QScrollArea, 680x480 clamped minimum, populated tabs, and reverts unapplied theme on close.
  QCOMPARE(dlg.minimumSize(), QSize(680, 480));
  QVERIFY(dlg.findChild<QScrollArea*>(QStringLiteral("showcaseScrollArea")) != nullptr);
  if (auto* tabs = dlg.findChild<QTabWidget*>(QStringLiteral("showcaseTabWidget"))) {
    for (int t = 0; t < tabs->count(); ++t) {
      QVERIFY2(tabs->widget(t) && !tabs->widget(t)->findChildren<QWidget*>().isEmpty(),
               qPrintable(QStringLiteral("Showcase tab %1 must not be blank").arg(t)));
    }
  }
  dlg.close();
  QApplication::processEvents();
  QCOMPARE(tm.activeThemeId(), QStringLiteral("gridlock_slate"));

  // 4. Verify New Project dialog (ProjectWizard) ergonomics and capture 1040x760 dark screenshot.
  tm.applyTheme(QStringLiteral("gridlock_slate"), false);
  QTemporaryDir demoBaseDir(QDir::tempPath() + QStringLiteral("/gridlock_demo_ws-XXXXXX"));
  QVERIFY(demoBaseDir.isValid());

  gridlock::ui::dialogs::ProjectWizard wiz;
  QCOMPARE(wiz.minimumSize(), QSize(680, 480));
  QCOMPARE(wiz.size(), QSize(1040, 760));
  if (auto* baseEdit = wiz.findChild<QLineEdit*>(QStringLiteral("wizardBaseLocationEdit"))) {
    baseEdit->setText(QStringLiteral("/tmp"));
  }
  if (auto* nameEdit = wiz.findChild<QLineEdit*>(QStringLiteral("wizardProjectNameEdit"))) {
    nameEdit->setText(QStringLiteral("heat_solver_2d"));
  }
  wiz.show();
  QApplication::processEvents();
  if (auto* nameEdit = wiz.findChild<QLineEdit*>(QStringLiteral("wizardProjectNameEdit"))) {
    nameEdit->deselect();
  }
  QCOMPARE(wiz.size(), QSize(1040, 760));

  for (QGroupBox* gb : wiz.findChildren<QGroupBox*>()) {
    QVERIFY2(!gb->title().contains(QLatin1Char('&')), qPrintable(gb->title()));
    QVERIFY2(!gb->title().contains(QLatin1Char('_')), qPrintable(gb->title()));
  }
  auto* advToggle = wiz.findChild<QToolButton*>(QStringLiteral("wizardAdvancedMpiToggleBtn"));
  QVERIFY(advToggle && !advToggle->text().contains(QLatin1Char('&')));

  auto* baseBrowse = wiz.findChild<QPushButton*>(QStringLiteral("wizardBaseBrowseBtn"));
  auto* wsBrowse = wiz.findChild<QPushButton*>(QStringLiteral("wizardWorkspaceBrowseBtn"));
  auto* targetBrowse = wiz.findChild<QPushButton*>(QStringLiteral("wizardTargetBrowseBtn"));
  QVERIFY(baseBrowse && wsBrowse && targetBrowse);
  QCOMPARE(baseBrowse->text(), QStringLiteral("Browse..."));
  QVERIFY(baseBrowse->width() >= 90);
  QCOMPARE(baseBrowse->cursor().shape(), Qt::PointingHandCursor);

  auto* ranksSpin = wiz.findChild<QSpinBox*>(QStringLiteral("wizardRanksSpin"));
  auto* preset4 = wiz.findChild<QPushButton*>(QStringLiteral("wizardRankPreset_4"));
  auto* preset16 = wiz.findChild<QPushButton*>(QStringLiteral("wizardRankPreset_16"));
  QVERIFY(ranksSpin && preset4 && preset16);
  QVERIFY(ranksSpin->width() >= 110 && ranksSpin->width() <= 122);
  preset16->click();
  QApplication::processEvents();
  QCOMPARE(wiz.ranks(), 16);
  QVERIFY(preset16->isChecked() && !preset4->isChecked());
  preset4->click();
  QApplication::processEvents();
  QCOMPARE(wiz.ranks(), 4);
  QVERIFY(preset4->isChecked() && !preset16->isChecked());

  const QImage wizImg = wiz.grab().toImage();
  QCOMPARE(wizImg.deviceIndependentSize().toSize(), QSize(1040, 760));
  QVERIFY(gridlock::tests::saveScreenshotOrVerifyInTemp(
      wizImg, tempShotsDir.path(), QStringLiteral("new_project_dialog.png"), tempShotsDir.path(), 10000));

  auto* wizScroll = wiz.findChild<QScrollArea*>(QStringLiteral("wizardMpiScrollArea"));
  auto* footerWrap = wiz.findChild<QWidget*>(QStringLiteral("wizardFooterWrap"));
  QVERIFY(wizScroll && wizScroll->verticalScrollBar() && footerWrap);
  QCOMPARE(wizScroll->verticalScrollBar()->maximum(), 0);
  QVERIFY(wiz.rect().contains(footerWrap->geometry()));

  // Verify built-in x86-64 / ARM64 assembly templates and dynamic global TOML template reload.
  {
    auto* previewEdit = wiz.findChild<QPlainTextEdit*>(QStringLiteral("wizardFilesPreviewEdit"));
    QVERIFY(previewEdit != nullptr);
    wiz.setSelectedTemplate(gridlock::core::ProjectTemplateId::AsmX86_64);
    QCOMPARE(wiz.selectedTemplate(), gridlock::core::ProjectTemplateId::AsmX86_64);
    QVERIFY(previewEdit->toPlainText().contains(QStringLiteral("src/main.s")));

    wiz.setSelectedTemplate(gridlock::core::ProjectTemplateId::AsmArm64);
    QCOMPARE(wiz.selectedTemplate(), gridlock::core::ProjectTemplateId::AsmArm64);
    QVERIFY(previewEdit->toPlainText().contains(QStringLiteral("src/main.s")));

    const QString tmplDir = gridlock::core::CustomProjectTemplateLoader::globalTemplatesDirectory();
    QVERIFY(QDir().mkpath(tmplDir));
    const QString customToml = QDir(tmplDir).filePath(QStringLiteral("zz_wizard_smoke.toml"));
    {
      QFile f(customToml);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write("id = \"wizard_smoke_toml\"\n"
              "name = \"Wizard Smoke TOML\"\n"
              "category = \"Custom\"\n"
              "entry_file = \"src/custom_entry.txt\"\n"
              "[[files]]\n"
              "path = \"src/custom_entry.txt\"\n"
              "content = \"Hello {{project_name}}\\n\"\n");
    }
    wiz.reloadCustomTemplates();
    wiz.setSelectedCustomTemplate(QStringLiteral("wizard_smoke_toml"));
    QCOMPARE(wiz.selectedTemplate(), gridlock::core::ProjectTemplateId::Custom);
    QCOMPARE(wiz.selectedCustomTemplateId(), QStringLiteral("wizard_smoke_toml"));
    QCOMPARE(wiz.scaffoldSpec().customTemplateId, QStringLiteral("wizard_smoke_toml"));
    QVERIFY(previewEdit->toPlainText().contains(QStringLiteral("src/custom_entry.txt")));
    QFile::remove(customToml);
  }

  wiz.close();

  // 5. Verify CommandPaletteDialog (Search Everywhere) top-bar alignment, unclipped scope tabs,
  //    and bottom margins across Dark (All) and Light (Symbols), capturing 1120x680 screenshots.
  {
    auto& cfg = gridlock::core::ConfigManager::instance();
    const QString origSearchSize = cfg.searchPopupSize();
    cfg.setSearchPopupSize(QStringLiteral("xlarge"));

    tm.applyTheme(QStringLiteral("gridlock_slate"), false);
    gridlock::ui::CommandPaletteDialog searchDlg;
    {
      auto& mw = gridlock::tests::acquireSharedMainWindow(1440, 900);
      mw.loadPreviewFixture();
      searchDlg.populateFromMainWindow(&mw);
    }
    gridlock::tests::releaseSharedMainWindow();
    searchDlg.openWithScope(gridlock::ui::CommandPaletteDialog::Scope::All);
    searchDlg.resize(1120, 680);
    QApplication::processEvents();
    for (int r = 0; r < searchDlg.resultCount(); ++r) {
      if (searchDlg.resultItemAt(r).filePath.endsWith(QStringLiteral(".cpp"))) {
        searchDlg.setSelectedIndex(r);
        break;
      }
    }
    QApplication::processEvents();

    auto verifySearchGeometry = [&](const char* label) {
      auto* countLbl = searchDlg.findChild<QLabel*>(QStringLiteral("CommandPaletteCountLabel"));
      auto* sizeBtn = searchDlg.sizePresetButton();
      auto* prevBtn = searchDlg.findChild<QToolButton*>(QStringLiteral("commandPalettePreviewToggleBtn"));
      auto* escBtn = searchDlg.closeButton();
      auto* modePill = searchDlg.findChild<QLabel*>(QStringLiteral("CommandPaletteModePill"));
      auto* inputBox = searchDlg.inputEdit();
      auto* resList = searchDlg.resultsList();
      auto* prevEdit = searchDlg.previewEdit();
      QVERIFY2(countLbl && sizeBtn && prevBtn && escBtn && modePill && inputBox && resList && prevEdit, label);

      QCOMPARE(sizeBtn->height(), prevBtn->height());
      QCOMPARE(prevBtn->height(), escBtn->height());
      QCOMPARE(countLbl->height(), prevBtn->height());
      QVERIFY2(std::abs(countLbl->geometry().center().y() - prevBtn->geometry().center().y()) <= 1, label);
      QVERIFY2(std::abs(sizeBtn->geometry().center().y() - prevBtn->geometry().center().y()) <= 1, label);
      QVERIFY2(std::abs(escBtn->geometry().center().y() - prevBtn->geometry().center().y()) <= 1, label);

      const int expectedTabMinH = std::max(28, searchDlg.fontMetrics().height() + 12);
      int firstTabH = -1;
      for (auto sc : {gridlock::ui::CommandPaletteDialog::Scope::All,
                      gridlock::ui::CommandPaletteDialog::Scope::Files,
                      gridlock::ui::CommandPaletteDialog::Scope::Symbols,
                      gridlock::ui::CommandPaletteDialog::Scope::Text,
                      gridlock::ui::CommandPaletteDialog::Scope::Actions,
                      gridlock::ui::CommandPaletteDialog::Scope::Ranks}) {
        QToolButton* tb = searchDlg.scopeTabButton(sc);
        QVERIFY2(tb != nullptr, label);
        QVERIFY2(tb->height() >= expectedTabMinH, label);
        if (firstTabH < 0) firstTabH = tb->height();
        QCOMPARE(tb->height(), firstTabH);
        QVERIFY2(std::abs(tb->geometry().center().y() - prevBtn->geometry().center().y()) <= 1, label);
      }

      QCOMPARE(modePill->height(), inputBox->height());
      QVERIFY2(std::abs(modePill->geometry().center().y() - inputBox->geometry().center().y()) <= 1, label);

      auto* caseBtn = searchDlg.findChild<QToolButton*>(QStringLiteral("searchCaseSensitiveBtn"));
      auto* wordBtn = searchDlg.findChild<QToolButton*>(QStringLiteral("searchWholeWordBtn"));
      auto* regexBtn = searchDlg.findChild<QToolButton*>(QStringLiteral("searchRegexBtn"));
      QVERIFY2(caseBtn && wordBtn && regexBtn, label);
      QCOMPARE(caseBtn->text(), QStringLiteral("Aa"));
      QCOMPARE(wordBtn->text(), QStringLiteral("W"));
      QCOMPARE(regexBtn->text(), QStringLiteral(".*"));
      QVERIFY2(caseBtn->isCheckable() && wordBtn->isCheckable() && regexBtn->isCheckable(), label);
      QCOMPARE(caseBtn->height(), inputBox->height());
      QCOMPARE(wordBtn->height(), inputBox->height());
      QCOMPARE(regexBtn->height(), inputBox->height());
      QVERIFY2(std::abs(caseBtn->geometry().center().y() - inputBox->geometry().center().y()) <= 1, label);
      QVERIFY2(std::abs(wordBtn->geometry().center().y() - inputBox->geometry().center().y()) <= 1, label);
      QVERIFY2(std::abs(regexBtn->geometry().center().y() - inputBox->geometry().center().y()) <= 1, label);
      QVERIFY2(inputBox->geometry().right() < caseBtn->geometry().left(), label);
      QVERIFY2(caseBtn->geometry().right() < wordBtn->geometry().left(), label);
      QVERIFY2(wordBtn->geometry().right() < regexBtn->geometry().left(), label);
      QVERIFY2(searchDlg.rect().contains(caseBtn->geometry()), label);
      QVERIFY2(searchDlg.rect().contains(wordBtn->geometry()), label);
      QVERIFY2(searchDlg.rect().contains(regexBtn->geometry()), label);

      const int resTopInDlg = resList->mapTo(&searchDlg, QPoint(0, 0)).y();
      const int prevTopInDlg = prevEdit->mapTo(&searchDlg, QPoint(0, 0)).y();
      const int resBottomInDlg = resList->mapTo(&searchDlg, QPoint(0, resList->height())).y();
      const int prevBottomInDlg = prevEdit->mapTo(&searchDlg, QPoint(0, prevEdit->height())).y();
      QVERIFY2(std::abs(resTopInDlg - prevTopInDlg) <= 1, label);
      QVERIFY2(std::abs(resBottomInDlg - prevBottomInDlg) <= 1, label);
      QVERIFY2(searchDlg.height() - resBottomInDlg >= 8, label);
      QVERIFY2(searchDlg.height() - prevBottomInDlg >= 8, label);
    };

    verifySearchGeometry("SearchEverywhere Dark (All)");
    QCOMPARE(searchDlg.sizePresetButton()->text(), QStringLiteral("XL"));
    const QImage searchDarkImg = searchDlg.grab().toImage();
    QCOMPARE(searchDarkImg.deviceIndependentSize().toSize(), QSize(1120, 680));
    QVERIFY(gridlock::tests::saveScreenshotOrVerifyInTemp(
        searchDarkImg, screenshotsDir, QStringLiteral("search_everywhere-dark.png"), tempShotsDir.path(), 10000));

    tm.applyTheme(QStringLiteral("one_light"), false);
    searchDlg.reloadStyle();
    searchDlg.setActiveScope(gridlock::ui::CommandPaletteDialog::Scope::Symbols);
    if (searchDlg.resultCount() > 1) searchDlg.setSelectedIndex(1);
    searchDlg.resize(1120, 680);
    QApplication::processEvents();

    verifySearchGeometry("SearchEverywhere Light (Symbols)");
    const QImage searchLightImg = searchDlg.grab().toImage();
    QCOMPARE(searchLightImg.deviceIndependentSize().toSize(), QSize(1120, 680));
    QVERIFY(gridlock::tests::saveScreenshotOrVerifyInTemp(
        searchLightImg, screenshotsDir, QStringLiteral("search_everywhere-light.png"), tempShotsDir.path(), 10000));

    // 5b. Verify Case Sensitive (Aa), Whole Word (W), Regex (.*), and invalid-regex safety.
    {
      tm.applyTheme(QStringLiteral("gridlock_slate"), false);
      searchDlg.reloadStyle();
      searchDlg.setActiveScope(gridlock::ui::CommandPaletteDialog::Scope::All);
      searchDlg.setCaseSensitive(false);
      searchDlg.setWholeWord(false);
      searchDlg.setRegexEnabled(false);

      const QVector<gridlock::ui::PaletteItem> filterItems = {
          {gridlock::ui::PaletteItem::Category::Symbol, QStringLiteral("MPI_Init"),
           QStringLiteral("src/mpi_entry.cpp:12"), QStringLiteral("Function"), {}, {}, 12, false, {}},
          {gridlock::ui::PaletteItem::Category::Symbol, QStringLiteral("mpi_init"),
           QStringLiteral("src/legacy_entry.cpp:18"), QStringLiteral("Function"), {}, {}, 18, false, {}},
          {gridlock::ui::PaletteItem::Category::Symbol, QStringLiteral("MPI_Send"),
           QStringLiteral("src/halo_exchange.cpp:42"), QStringLiteral("Function"), {}, {}, 42, false, {}},
          {gridlock::ui::PaletteItem::Category::Symbol, QStringLiteral("MPI_Recv"),
           QStringLiteral("src/halo_exchange.cpp:55"), QStringLiteral("Function"), {}, {}, 55, false, {}},
          {gridlock::ui::PaletteItem::Category::Symbol, QStringLiteral("mpi_send_helper"),
           QStringLiteral("src/halo_exchange.cpp:71"), QStringLiteral("Function"), {}, {}, 71, false, {}},
          {gridlock::ui::PaletteItem::Category::Symbol, QStringLiteral("rank"),
           QStringLiteral("src/topology.cpp:10"), QStringLiteral("Variable"), {}, {}, 10, false, {}},
          {gridlock::ui::PaletteItem::Category::Symbol, QStringLiteral("rankCount"),
           QStringLiteral("src/topology.cpp:11"), QStringLiteral("Variable"), {}, {}, 11, false, {}},
      };
      searchDlg.setItems(filterItems);

      // Case-sensitive toggle distinguishes MPI_Init vs. mpi_init.
      searchDlg.setFilterText(QStringLiteral("@MPI_Init"));
      QCOMPARE(searchDlg.resultCount(), 2);
      searchDlg.setCaseSensitive(true);
      QCOMPARE(searchDlg.resultCount(), 1);
      QCOMPARE(searchDlg.resultItemAt(0).title, QStringLiteral("MPI_Init"));
      searchDlg.setCaseSensitive(false);

      // Whole-word toggle matches rank without matching rankCount.
      searchDlg.setFilterText(QStringLiteral("@rank"));
      QCOMPARE(searchDlg.resultCount(), 2);
      searchDlg.setWholeWord(true);
      QCOMPARE(searchDlg.resultCount(), 1);
      QCOMPARE(searchDlg.resultItemAt(0).title, QStringLiteral("rank"));
      searchDlg.setWholeWord(false);

      // Regex toggle matches MPI_(Send|Recv) and safely handles malformed regex [unclosed.
      searchDlg.setRegexEnabled(true);
      searchDlg.setCaseSensitive(true);
      searchDlg.setFilterText(QStringLiteral("@MPI_(Send|Recv)"));
      QCOMPARE(searchDlg.resultCount(), 2);
      QVERIFY(searchDlg.regexErrorLabel() && !searchDlg.regexErrorLabel()->isVisible());

      searchDlg.setFilterText(QStringLiteral("@[unclosed"));
      QCOMPARE(searchDlg.resultCount(), 0);
      QVERIFY(searchDlg.regexErrorLabel() && searchDlg.regexErrorLabel()->isVisible());
      QVERIFY(!searchDlg.regexErrorLabel()->text().isEmpty());

      // Capture verification screenshot with Aa and .* active on a valid regex query.
      searchDlg.setFilterText(QStringLiteral("@MPI_(Init|Send|Recv)"));
      searchDlg.resize(1120, 680);
      QApplication::processEvents();
      QCOMPARE(searchDlg.resultCount(), 3);
      QVERIFY(searchDlg.regexErrorLabel() && !searchDlg.regexErrorLabel()->isVisible());
      verifySearchGeometry("SearchEverywhere Filters (Aa + .*)");
      const QImage filtersImg = searchDlg.grab().toImage();
      QCOMPARE(filtersImg.deviceIndependentSize().toSize(), QSize(1120, 680));
      QVERIFY(gridlock::tests::saveScreenshotOrVerifyInTemp(
          filtersImg, tempShotsDir.path(), QStringLiteral("search_everywhere_filters.png"), tempShotsDir.path(), 10000));
    }

    searchDlg.close();
    cfg.setSearchPopupSize(origSearchSize);
  }

  // 6. Verify LspCompletionPopup column sizing (zero single-letter label elision) and clangd MPI fallback flags.
  {
    const QStringList parsed = gridlock::core::ClangdLspClient::parseMpiCompileFlags(
        QStringLiteral("g++ -I/opt/ompi/include -pthread -DMPICH_SKIP_MPICXX -isystem /opt/mpi/sys -O2 -I /opt/ompi/include"));
    QCOMPARE(parsed, QStringList({QStringLiteral("-I/opt/ompi/include"),
                                  QStringLiteral("-DMPICH_SKIP_MPICXX"),
                                  QStringLiteral("-isystem/opt/mpi/sys")}));
    const QStringList fallbackFlags = gridlock::core::ClangdLspClient::detectFallbackCompileFlags();
    QVERIFY(fallbackFlags.contains(QStringLiteral("-std=c++23")));

    tm.applyTheme(QStringLiteral("gridlock_slate"), false);
    gridlock::ui::LspCompletionPopup popup;
    const QVector<gridlock::core::ClangdLspClient::LspCompletionItem> sampleItems = {
        {QStringLiteral("MPI_Comm_rank"), QStringLiteral("MPI_Comm_rank"), QStringLiteral("Function"),
         QStringLiteral("int (MPI_Comm comm, int *rank)"), {}, std::nullopt},
        {QStringLiteral("MPI_Allreduce"), QStringLiteral("MPI_Allreduce"), QStringLiteral("Function"),
         QStringLiteral("int (const void *sendbuf, void *recvbuf, int count, MPI_Datatype datatype, MPI_Op op, MPI_Comm comm)"),
         {}, std::nullopt},
        {QStringLiteral("std::vector"), QStringLiteral("std::vector"), QStringLiteral("Class"),
         QStringLiteral("template<class T, class Allocator = std::allocator<T>>"), {}, std::nullopt},
        {QStringLiteral("std::atomic"), QStringLiteral("std::atomic"), QStringLiteral("Class"),
         QStringLiteral("template<class T>"), {}, std::nullopt},
        {QStringLiteral("DeeplyNested"), QStringLiteral("DeeplyNested"), QStringLiteral("Struct"),
         QStringLiteral("struct DeeplyNested"), {}, std::nullopt},
        {QStringLiteral("double_buffer"), QStringLiteral("double_buffer"), QStringLiteral("Field"),
         QStringLiteral("double[5]"), {}, std::nullopt},
    };
    popup.setItems(sampleItems);
    popup.show();
    QApplication::processEvents();

    QFont boldF = popup.font();
    boldF.setBold(true);
    const QFontMetrics boldFm(boldF);
    int maxLabelW = 0;
    for (const auto& it : sampleItems) {
      maxLabelW = std::max(maxLabelW, boldFm.horizontalAdvance(it.label));
    }
    const int labelColW = popup.columnWidth(1);
    const int detailColW = popup.columnWidth(2);
    const int vpW = popup.viewport()->width();
    QVERIFY2(labelColW >= maxLabelW,
             qPrintable(QStringLiteral("Label column %1 < maxLabelW %2").arg(labelColW).arg(maxLabelW)));
    QVERIFY2(labelColW >= (vpW * 50) / 100,
             qPrintable(QStringLiteral("Label column %1 < 50%% of viewport %2").arg(labelColW).arg(vpW)));
    QVERIFY2(detailColW <= (vpW * 38) / 100,
             qPrintable(QStringLiteral("Detail column %1 > 38%% of viewport %2").arg(detailColW).arg(vpW)));

    const QImage popupImg = popup.grab().toImage();
    QVERIFY(popupImg.width() >= 360 && popupImg.height() >= 150);
    QVERIFY(gridlock::tests::saveScreenshotOrVerifyInTemp(
        popupImg, tempShotsDir.path(), QStringLiteral("lsp_autocomplete_popup.png"), tempShotsDir.path(), 5000));
    popup.close();
  }

  if (gridlock::tests::shouldUpdateTrackedScreenshots()) {
    auto& mw = gridlock::tests::acquireSharedMainWindow(1600, 960);
    QVERIFY(mw.captureDocumentationScreenshots(screenshotsDir));
    mw.hide();
  }

  tm.applyTheme(origTheme, false);
}
