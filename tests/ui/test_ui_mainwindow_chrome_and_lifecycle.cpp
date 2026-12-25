/**
 * @file test_ui_mainwindow_chrome_and_lifecycle.cpp
 * @brief Headless Qt regression tests for `MainWindow` teardown safety, optional-feature
 *        menu/Command Palette gating, WCAG theme contrast and live chrome refresh,
 *        font-scaled status/toolbar/dock metrics, `ProjectExplorerWidget` inline creation,
 *        and exit-confirmation persistence.
 */

#include <QCheckBox>
#include <QCloseEvent>
#include <QColor>
#include <QComboBox>
#include <QDockWidget>
#include <QFileInfo>
#include <QFrame>
#include <QGuiApplication>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPalette>
#include <QPointer>
#include <QPushButton>
#include <QScopeGuard>
#include <QScreen>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QStatusBar>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QToolBar>
#include <QToolButton>
#include <QTreeView>
#include <QTreeWidget>
#include <QtTest/QtTest>

#include <algorithm>
#include <memory>

#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/DocsetManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/dialogs/plotter/TimingPlotCanvasWidget.hpp"
#include "ui/dialogs/preferences/PreferencesDialog.hpp"
#include "ui/dialogs/preferences/TerminalDocsetsPages.hpp"
#include "ui/dialogs/search/CommandPaletteDialog.hpp"
#include "ui/docks/BreakpointsDockWidget.hpp"
#include "ui/docks/VariablesDockWidget.hpp"
#include "ui/editor/EditorViewport.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/editor/SourceCodeView.hpp"
#include "ui/widgets/caliper/CaliperProfilerView.hpp"
#include "ui/widgets/explorer/ProjectExplorerWidget.hpp"
#include "ui/widgets/explorer/ProjectLanguageDetector.hpp"

class TestUiMainWindowChromeAndLifecycle : public QObject {
  Q_OBJECT

 private slots:
  void testCommandPaletteDialogSurvivesMainWindowDestruction() {
    QPointer<gridlock::ui::CommandPaletteDialog> dlgGuard;
    auto dlg = std::make_unique<gridlock::ui::CommandPaletteDialog>();
    dlgGuard = dlg.get();
    QPointer<gridlock::ui::MainWindow> mwGuard;
    {
      auto mw = std::make_unique<gridlock::ui::MainWindow>();
      mwGuard = mw.get();
      dlg->populateFromMainWindow(mw.get());
      mw->close();
    }
    QVERIFY(mwGuard.isNull());
    QVERIFY(!dlgGuard.isNull());
    // Triggering theme items after MainWindow destruction must be safe (guarded by QPointer<MainWindow>).
    dlg->setFilterText(QStringLiteral("Theme:"));
    QCoreApplication::processEvents();
    const int themeMatches = dlg->resultCount();
    QVERIFY(themeMatches >= 0);
    if (themeMatches > 0) {
      dlg->setSelectedIndex(0);
      dlg->triggerSelected();
      QCoreApplication::processEvents();
    }
    QVERIFY(!dlgGuard.isNull());
    QCOMPARE(dlg->resultCount(), themeMatches);
    dlg->setFilterText(QStringLiteral(""));
    QCoreApplication::processEvents();
    QVERIFY(dlg->findChild<QLineEdit*>() != nullptr);
    QVERIFY(dlg->findChild<QListWidget*>() != nullptr);
    dlg.reset();
    QVERIFY(dlgGuard.isNull());
  }

  void testDisabledFeatureGatingInMenuAndCommandPalette() {
    auto mw = std::make_unique<gridlock::ui::MainWindow>();
    auto* reloadAct = mw->findChild<QAction*>(QStringLiteral("actionReloadInitLua"));
    auto* openAct = mw->findChild<QAction*>(QStringLiteral("actionOpenOrCreateInitLua"));
    QVERIFY(reloadAct != nullptr);
    QVERIFY(openAct != nullptr);

    gridlock::ui::CommandPaletteDialog palette;
    palette.populateFromMainWindow(mw.get());
    palette.openWithScope(gridlock::ui::CommandPaletteDialog::Scope::Actions,
                          QStringLiteral("init.lua"));
    QCoreApplication::processEvents();

#if !(defined(GRIDLOCK_HAS_LUA) && GRIDLOCK_HAS_LUA)
    QVERIFY(!reloadAct->isEnabled());
    QVERIFY(!reloadAct->isVisible());
    QVERIFY(!openAct->isEnabled());
    QVERIFY(!openAct->isVisible());
    QVERIFY(!reloadAct->toolTip().trimmed().isEmpty());
    QVERIFY(!openAct->toolTip().trimmed().isEmpty());
    QCOMPARE(palette.resultCount(), 0);
#else
    QVERIFY(reloadAct->isEnabled());
    QVERIFY(reloadAct->isVisible());
    QVERIFY(openAct->isEnabled());
    QVERIFY(openAct->isVisible());
    QVERIFY(palette.resultCount() >= 2);
#endif
    mw->close();

    gridlock::ui::DocsetSettingsPage docsetPage;
    auto* docDirEdit = docsetPage.findChild<QLineEdit*>(QStringLiteral("docsetDirectoryEdit"));
    auto* docBrowse = docsetPage.findChild<QPushButton*>(QStringLiteral("docsetBrowseBtn"));
    QVERIFY(docDirEdit != nullptr && docBrowse != nullptr);
    const bool sqlAvail = gridlock::core::DocsetManager::isSqlIndexingAvailable();
    QCOMPARE(docDirEdit->isEnabled(), sqlAvail);
    QCOMPARE(docBrowse->isEnabled(), sqlAvail);
    docsetPage.applySettings();

    gridlock::ui::CaliperProfilerView calView;
    auto* svgBtn = calView.findChild<QPushButton*>(QStringLiteral("caliperProfExportSvgBtn"));
    QVERIFY(svgBtn != nullptr);
    const bool svgAvail = gridlock::ui::TimingPlotCanvasWidget::isSvgExportAvailable();
    QCOMPARE(svgBtn->isEnabled(), svgAvail);
    QCOMPARE(!svgBtn->isHidden(), svgAvail);
    QVERIFY(!svgBtn->toolTip().trimmed().isEmpty());
  }

  void testProjectExplorerWidgetReloadStyleAndCleanTeardown() {
    QTemporaryDir wsDir;
    QVERIFY(wsDir.isValid());
    QPointer<gridlock::ui::ProjectExplorerWidget> explorerGuard;
    {
      gridlock::ui::ProjectExplorerWidget explorer;
      explorerGuard = &explorer;
      explorer.setRootPath(wsDir.path());
      const QString expectedRoot = QFileInfo(wsDir.path()).canonicalFilePath();
      QCOMPARE(QFileInfo(explorer.rootPath()).canonicalFilePath(), expectedRoot);
      explorer.reloadStyle();
      const QString firstStyle = explorer.styleSheet();
      explorer.reloadStyle();
      QCoreApplication::processEvents();
      QCOMPARE(explorer.styleSheet(), firstStyle);
      QCOMPARE(QFileInfo(explorer.rootPath()).canonicalFilePath(), expectedRoot);
      QVERIFY(!explorerGuard.isNull());
    }
    QCoreApplication::processEvents();
    QVERIFY(explorerGuard.isNull());
  }

  void testWcagContrastHighContrastCatalogAndLiveChromeRefresh() {
    using TM = gridlock::core::managers::ThemeManager;
    using TP = TM::ThemePalette;
    auto& tm = TM::instance();
    const QString prevTheme = tm.activeThemeId().isEmpty() ? QStringLiteral("gridlock_slate") : tm.activeThemeId();
    struct ThemeRestoreGuard {
      QString saved;
      ~ThemeRestoreGuard() {
        TM::instance().applyTheme(saved, false);
      }
    } restoreGuard{prevTheme};

    const QStringList catalogIds = tm.availableThemeIds();
    QVERIFY(catalogIds.contains(QStringLiteral("high_contrast_dark")));
    QVERIFY(catalogIds.contains(QStringLiteral("high_contrast_light")));

    const TP slatePal = TM::paletteForTheme(QStringLiteral("gridlock_slate"));
    for (const char* accent : {"#fabd2f", "#ffb000", "#00d2b4", "#ffd866", "#528bff", "#5e81ac", "#0969da", "#005fb8"}) {
      const QString bgHex = QString::fromLatin1(accent);
      const QString fgHex = slatePal.contrastTextFor(bgHex);
      QVERIFY2(TP::wcagContrastRatio(QColor(bgHex), QColor(fgHex)) >= 4.5,
               qPrintable(QStringLiteral("Accent %1 -> %2 failed WCAG 4.5:1").arg(bgHex, fgHex)));
    }

    QStringList allAuditIds = catalogIds;
    for (const char* extra : {"gridlock_obsidian", "gridlock_cobalt", "monokai_pro", "solarized_dark", "terminal_amber", "github_light", "paper_nord"}) {
      const QString id = QString::fromLatin1(extra);
      if (!allAuditIds.contains(id)) allAuditIds.append(id);
    }
    for (const QString& tid : allAuditIds) {
      const TP p = TM::paletteForTheme(tid);
      QVERIFY2(TP::wcagContrastRatio(QColor(p.textHex), QColor(p.canvasHex)) >= 4.5, qPrintable(tid + QStringLiteral(" text/canvas")));
      QVERIFY2(TP::wcagContrastRatio(QColor(p.textHex), QColor(p.headerHex)) >= 4.5, qPrintable(tid + QStringLiteral(" text/header")));
      QVERIFY2(TP::wcagContrastRatio(QColor(p.mutedTextHex), QColor(p.canvasHex)) >= 4.5, qPrintable(tid + QStringLiteral(" muted/canvas")));
      QVERIFY2(TP::wcagContrastRatio(QColor(p.mutedTextHex), QColor(p.headerHex)) >= 4.5, qPrintable(tid + QStringLiteral(" muted/header")));
      QVERIFY2(TP::wcagContrastRatio(QColor(p.selectionTextHex), QColor(p.selectionBgHex)) >= 4.5, qPrintable(tid + QStringLiteral(" selection")));
      QVERIFY2(TP::wcagContrastRatio(QColor(p.accentTextHex), QColor(p.accentHex)) >= 4.5, qPrintable(tid + QStringLiteral(" accent")));
    }

    tm.applyTheme(QStringLiteral("gruvbox_dark"), false);
    const TP gruvboxPal = TM::paletteForTheme(QStringLiteral("gruvbox_dark"));
    QCOMPARE(qApp->palette().color(QPalette::HighlightedText), QColor(gruvboxPal.accentTextHex));
    QVERIFY(TP::wcagContrastRatio(QColor(gruvboxPal.accentHex), qApp->palette().color(QPalette::HighlightedText)) >= 4.5);

    tm.applyTheme(QStringLiteral("gridlock_slate"), false);
    gridlock::ui::MainWindow mw;
    mw.resize(1280, 800);
    auto* debugRailBtn = mw.findChild<QToolButton*>(QStringLiteral("bottomRailBtn_Debug"));
    auto* launchPanel = mw.findChild<QWidget*>(QStringLiteral("toolbarLaunchOptionsPanel"));
    auto* restartBanner = mw.findChild<QFrame*>(QStringLiteral("mainWindowPluginRestartBanner"));
    auto* asmBadge = mw.findChild<QLabel*>(QStringLiteral("toolbarAsmStepBadge"));
    auto* hoverTip = mw.findChild<QLabel*>(QStringLiteral("plainJaneTooltip"));
    QVERIFY(debugRailBtn && launchPanel && restartBanner && asmBadge && hoverTip);

    const QImage darkRailImg = debugRailBtn->icon().pixmap(QSize(16, 16), 2.0).toImage();
    QCOMPARE(darkRailImg.size(), QSize(32, 32));

    tm.applyTheme(QStringLiteral("daylight_light"), false);
    QApplication::processEvents();
    const TP lightPal = TM::paletteForTheme(QStringLiteral("daylight_light"));
    const QImage lightRailImg = debugRailBtn->icon().pixmap(QSize(16, 16), 2.0).toImage();
    QCOMPARE(lightRailImg.size(), QSize(32, 32));
    QVERIFY(lightRailImg != darkRailImg);
    QVERIFY(launchPanel->styleSheet().contains(lightPal.headerHex, Qt::CaseInsensitive));
    QVERIFY(restartBanner->styleSheet().contains(lightPal.warningBgHex, Qt::CaseInsensitive));
    QVERIFY(asmBadge->styleSheet().contains(lightPal.surfaceHex, Qt::CaseInsensitive));

    gridlock::GdbRankCoordinator coord;
    mw.setCoordinator(&coord);
    emit coord.hoverEvaluationComplete(QStringLiteral("vec"), QString(220, QLatin1Char('x')), QPoint(120, 120));
    QVERIFY(hoverTip->wordWrap());
    QCOMPARE(hoverTip->maximumWidth(), 480);
    QVERIFY(hoverTip->width() <= 480);
    QVERIFY(hoverTip->styleSheet().contains(lightPal.surfaceHex, Qt::CaseInsensitive));
    hoverTip->hide();
    mw.setCoordinator(nullptr);
  }

  void testStatusBarMessageVisibilityAndFontScaledToolbarDockMetrics() {
    QSettings initSettings(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    const int savedUiPt = initSettings.value(QStringLiteral("appearance/ui_font_size"), 10).toInt();
    const int savedCodePt = initSettings.value(QStringLiteral("appearance/code_font_size"), 10).toInt();

    gridlock::ui::MainWindow mw;
    struct FontRestoreGuard {
      gridlock::ui::MainWindow* win;
      int uiPt;
      int codePt;
      ~FontRestoreGuard() {
        if (win) win->applyTypographySettings(QString(), uiPt, QString(), codePt);
      }
    } fontGuard{&mw, savedUiPt, savedCodePt};

    mw.applyTypographySettings(QString(), 10, QString(), 10);
    mw.resize(1280, 800);
    mw.show();
    QApplication::processEvents();

    QStatusBar* bar = mw.statusBar();
    auto* telemetry = mw.findChild<QLabel*>(QStringLiteral("cutterStatusTelemetry"));
    QVERIFY(bar && telemetry);
    QCOMPARE(telemetry->sizePolicy().horizontalPolicy(), QSizePolicy::Ignored);
    QCOMPARE(telemetry->minimumWidth(), 0);
    QVERIFY(telemetry->isVisible());
    QVERIFY(!telemetry->text().isEmpty());
    QCOMPARE(telemetry->toolTip(), telemetry->text());

    bar->showMessage(QStringLiteral("Workspace snapshot saved"), 5000);
    QApplication::processEvents();
    QCOMPARE(bar->currentMessage(), QStringLiteral("Workspace snapshot saved"));
    QVERIFY(!telemetry->isVisible());

    bar->clearMessage();
    QApplication::processEvents();
    QVERIFY(bar->currentMessage().isEmpty());
    QVERIFY(telemetry->isVisible());

    const QString fullBeforeNarrow = telemetry->text();
    const QFontMetrics telemetryFm(telemetry->font());
    const int fullTextW = telemetryFm.horizontalAdvance(fullBeforeNarrow);
    const int minVisibleW = (std::max)(24, telemetryFm.horizontalAdvance(QStringLiteral("ARCH...")));
    QVERIFY(fullTextW > minVisibleW);
    const int targetContentW = (std::clamp)(fullTextW / 3, minVisibleW, fullTextW - 1);
    const int overheadW = (std::max)(0, telemetry->width() - telemetry->contentsRect().width());
    const int narrowW = targetContentW + overheadW;
    telemetry->setMaximumWidth(narrowW);
    telemetry->resize(narrowW, telemetry->height());
    QApplication::processEvents();
    QCOMPARE(telemetry->text(), fullBeforeNarrow);
    QCOMPARE(telemetry->toolTip(), fullBeforeNarrow);
    const QString elidedProp = telemetry->property("gl_elided_text").toString();
    QVERIFY(!elidedProp.isEmpty() && elidedProp.size() < fullBeforeNarrow.size());
    telemetry->setMaximumWidth(QWIDGETSIZE_MAX);

    auto* mainTb = mw.findChild<QToolBar*>(QStringLiteral("MainToolbar"));
    auto* targetSel = mw.findChild<QComboBox*>(QStringLiteral("toolbarTargetSelector"));
    auto* launchCfgSel = mw.findChild<QComboBox*>(QStringLiteral("toolbarLaunchConfigSelector"));
    auto* rankSpin = mw.findChild<QSpinBox*>(QStringLiteral("toolbarRankSpin"));
    auto* scopeCombo = mw.findChild<QComboBox*>(QStringLiteral("toolbarExecutionScopeCombo"));
    auto* seekBar = mw.findChild<QLineEdit*>(QStringLiteral("cutterSeekBar"));
    QVERIFY(mainTb && targetSel && launchCfgSel && rankSpin && scopeCombo && seekBar);
    QCOMPARE(mainTb->maximumHeight(), QWIDGETSIZE_MAX);
    const QFontMetrics seekFm(seekBar->font());
    QVERIFY(seekBar->minimumWidth() >= seekFm.horizontalAdvance(QStringLiteral("0x401120")) &&
            seekBar->maximumWidth() >= seekFm.horizontalAdvance(QStringLiteral("0x00007fff80401120")));
    const QFontMetrics lcFm(launchCfgSel->font());
    QVERIFY(launchCfgSel->width() >=
            lcFm.horizontalAdvance(launchCfgSel->currentText()) +
                launchCfgSel->style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, launchCfgSel));

    QDockWidget* sampleDock = nullptr;
    QToolButton* sampleFloatBtn = nullptr;
    for (auto* d : mw.findChildren<QDockWidget*>()) {
      if (d && d->titleBarWidget() && d->titleBarWidget()->objectName() == QLatin1String("customDockHeader")) {
        auto* lbl = d->titleBarWidget()->findChild<QLabel*>();
        auto* fb = d->titleBarWidget()->findChild<QToolButton*>(QStringLiteral("dockFloatBtn"));
        if (lbl && fb && lbl->text().size() >= 12) {
          sampleDock = d;
          sampleFloatBtn = fb;
          break;
        }
      }
    }
    QVERIFY(sampleDock && sampleFloatBtn);

    const int baseTbMinH = mainTb->minimumHeight();
    const int baseCtrlH = targetSel->height();
    const int baseTargetW = targetSel->width();
    const int baseLaunchW = launchCfgSel->width();
    const int baseRankW = rankSpin->width();
    const int baseScopeW = scopeCombo->width();
    const int baseSeekMinW = seekBar->minimumWidth();
    const int baseSeekMaxW = seekBar->maximumWidth();
    const int baseDockMinW = sampleDock->minimumWidth();
    sampleFloatBtn->ensurePolished();
    const int baseFloatBtnMinW = sampleFloatBtn->minimumWidth();

    mw.applyTypographySettings(QString(), 16, QString(), 10);
    QApplication::processEvents();
    sampleFloatBtn->ensurePolished();
    QCOMPARE(mainTb->maximumHeight(), QWIDGETSIZE_MAX);
    QVERIFY(mainTb->minimumHeight() > baseTbMinH);
    QVERIFY(targetSel->height() > baseCtrlH);
    QVERIFY(targetSel->width() > baseTargetW);
    QVERIFY(launchCfgSel->width() > baseLaunchW);
    QVERIFY(rankSpin->width() > baseRankW);
    QVERIFY(scopeCombo->width() > baseScopeW);
    QVERIFY(seekBar->minimumWidth() > baseSeekMinW);
    QVERIFY(seekBar->maximumWidth() > baseSeekMaxW);
    QVERIFY(sampleDock->minimumWidth() > baseDockMinW);
    QVERIFY(sampleFloatBtn->minimumWidth() > baseFloatBtnMinW);

    mw.applyTypographySettings(QString(), 10, QString(), 10);
    QApplication::processEvents();
    sampleFloatBtn->ensurePolished();
    QCOMPARE(mainTb->minimumHeight(), baseTbMinH);
    QCOMPARE(targetSel->height(), baseCtrlH);
    QCOMPARE(targetSel->width(), baseTargetW);
    QCOMPARE(launchCfgSel->width(), baseLaunchW);
    QCOMPARE(rankSpin->width(), baseRankW);
    QCOMPARE(scopeCombo->width(), baseScopeW);
    QCOMPARE(seekBar->minimumWidth(), baseSeekMinW);
    QCOMPARE(seekBar->maximumWidth(), baseSeekMaxW);
    QCOMPARE(sampleDock->minimumWidth(), baseDockMinW);
    QCOMPARE(sampleFloatBtn->minimumWidth(), baseFloatBtnMinW);

    QComboBox wideCombo(&mw);
    wideCombo.resize(140, 26);
    wideCombo.addItem(QString(420, QLatin1Char('M')));
    wideCombo.show();
    QEvent polishEv(QEvent::Polish);
    QCoreApplication::sendEvent(&wideCombo, &polishEv);
    QVERIFY(wideCombo.view() != nullptr);
    QCOMPARE(wideCombo.view()->textElideMode(), Qt::ElideMiddle);
    if (QScreen* scr = wideCombo.screen() ? wideCombo.screen() : QGuiApplication::primaryScreen()) {
      const int maxAllowed = (std::max)(wideCombo.width(), (scr->availableGeometry().width() * 60) / 100);
      QVERIFY2(wideCombo.view()->minimumWidth() <= maxAllowed,
               qPrintable(QStringLiteral("Combo popup minW=%1 exceeded 60%% screen cap=%2")
                              .arg(wideCombo.view()->minimumWidth())
                              .arg(maxAllowed)));
    }
    wideCombo.hide();
    mw.hide();
  }

  void testProjectExplorerInlineNewFileAndFolder() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    gridlock::ui::ProjectExplorerWidget explorer;
    explorer.setRootPath(tmp.path());
    explorer.resize(320, 420);
    explorer.show();
    QCoreApplication::processEvents();

    QMenu menu;
    explorer.populateTreeContextMenu(&menu, QModelIndex());
    auto* newFolderAct = menu.findChild<QAction*>(QStringLiteral("explorerNewFolderAction"));
    auto* newSourceAct = menu.findChild<QAction*>(QStringLiteral("explorerNewSourceFileAction"));
    QVERIFY(newFolderAct != nullptr);
    QVERIFY(newSourceAct != nullptr);

    newFolderAct->trigger();
    QCoreApplication::processEvents();
    QVERIFY(explorer.isInlineCreateActive());
    QVERIFY(QApplication::activeModalWidget() == nullptr);
    QLineEdit* edit = explorer.inlineCreateLineEdit();
    QVERIFY(edit != nullptr);
    edit->setText(QStringLiteral("inline_dir"));
    QTest::keyClick(edit, Qt::Key_Return);
    QCoreApplication::processEvents();
    QVERIFY(!explorer.isInlineCreateActive());
    QVERIFY(QFileInfo(tmp.filePath(QStringLiteral("inline_dir"))).isDir());

    newSourceAct->trigger();
    QCoreApplication::processEvents();
    QVERIFY(explorer.isInlineCreateActive());
    edit = explorer.inlineCreateLineEdit();
    QVERIFY(edit != nullptr);
    edit->setText(QStringLiteral("inline_src.cpp"));
    QTest::keyClick(edit, Qt::Key_Return);
    QCoreApplication::processEvents();
    QVERIFY(!explorer.isInlineCreateActive());
    QVERIFY(QFileInfo(tmp.filePath(QStringLiteral("inline_src.cpp"))).isFile());

    newSourceAct->trigger();
    QCoreApplication::processEvents();
    QVERIFY(explorer.isInlineCreateActive());
    edit = explorer.inlineCreateLineEdit();
    QVERIFY(edit != nullptr);
    edit->setText(QStringLiteral("cancelled_file.cpp"));
    QTest::keyClick(edit, Qt::Key_Escape);
    QCoreApplication::processEvents();
    QVERIFY(!explorer.isInlineCreateActive());
    QVERIFY(!QFileInfo::exists(tmp.filePath(QStringLiteral("cancelled_file.cpp"))));
  }

  void testExitConfirmationDontShowAgainPersistence() {
    QTemporaryDir tmpCfg;
    QVERIFY(tmpCfg.isValid());
    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", tmpCfg.path().toUtf8());

    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.setConfirmQuitEnabled(true);
    QVERIFY(cfg.confirmQuitEnabled());

    {
      gridlock::ui::MainWindow mw;
      mw.setProperty("gl_force_exit_confirm", true);
      mw.show();
      QCoreApplication::processEvents();

      // 1. Check "Do not show again" and click No: must cancel close and NOT suppress future prompts.
      bool sawDialog1 = false;
      QTimer::singleShot(30, &mw, [&]() {
        for (QWidget* w : QApplication::topLevelWidgets()) {
          auto* box = qobject_cast<QMessageBox*>(w);
          if (!box || box->objectName() != QStringLiteral("exitConfirmDialog")) continue;
          sawDialog1 = true;
          if (QCheckBox* chk = box->checkBox()) chk->setChecked(true);
          if (QAbstractButton* noBtn = box->button(QMessageBox::No)) noBtn->click();
          break;
        }
      });
      QCloseEvent ev1;
      QCoreApplication::sendEvent(&mw, &ev1);
      QVERIFY(sawDialog1);
      QVERIFY(!ev1.isAccepted());
      QVERIFY2(cfg.confirmQuitEnabled(), "Clicking No must not persist exit prompt suppression");

      // 2. Check "Do not show again" and click Yes: must persist suppression before close completes.
      bool sawDialog2 = false;
      QTimer::singleShot(30, &mw, [&]() {
        for (QWidget* w : QApplication::topLevelWidgets()) {
          auto* box = qobject_cast<QMessageBox*>(w);
          if (!box || box->objectName() != QStringLiteral("exitConfirmDialog")) continue;
          sawDialog2 = true;
          if (QCheckBox* chk = box->checkBox()) chk->setChecked(true);
          if (QAbstractButton* yesBtn = box->button(QMessageBox::Yes)) yesBtn->click();
          break;
        }
      });
      QCloseEvent ev2;
      QCoreApplication::sendEvent(&mw, &ev2);
      QVERIFY(sawDialog2);
      QVERIFY(ev2.isAccepted());
      QVERIFY2(!cfg.confirmQuitEnabled(), "Clicking Yes with Do not show again checked must persist suppression");
    }

    // 3. Subsequent close skips the dialog cleanly because confirmQuitEnabled() is now false.
    {
      gridlock::ui::MainWindow mw2;
      mw2.setProperty("gl_force_exit_confirm", true);
      mw2.show();
      QCoreApplication::processEvents();
      QCloseEvent ev3;
      QCoreApplication::sendEvent(&mw2, &ev3);
      QVERIFY(ev3.isAccepted());
    }

    cfg.setConfirmQuitEnabled(true);
    if (prevCfg.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
  }

  void testInteractiveChromeAndDockAccessibleNames() {
    gridlock::ui::MainWindow mw;
    mw.show();
    QCoreApplication::processEvents();

    auto assertNamed = [](QWidget* w, const char* label) {
      QVERIFY2(w != nullptr, label);
      QVERIFY2(!w->accessibleName().trimmed().isEmpty(), label);
    };

    // 1. Main Toolbar interactive widgets
    auto* mainToolbar = mw.findChild<QToolBar*>(QStringLiteral("MainToolbar"));
    QVERIFY(mainToolbar != nullptr);
    assertNamed(mainToolbar->findChild<QToolButton*>(QStringLiteral("qt_toolbar_ext_button")),
                "MainToolbar qt_toolbar_ext_button");
    assertNamed(mw.findChild<QSpinBox*>(QStringLiteral("toolbarRankSpin")), "toolbarRankSpin");
    assertNamed(mw.findChild<QPushButton*>(QStringLiteral("toolbarRecordHistoryBtn")), "toolbarRecordHistoryBtn");
    assertNamed(mw.findChild<QPushButton*>(QStringLiteral("navBackButton")), "navBackButton");
    assertNamed(mw.findChild<QPushButton*>(QStringLiteral("navForwardButton")), "navForwardButton");
    assertNamed(mw.findChild<QPushButton*>(QStringLiteral("toolbarSearchEverywhereBtn")), "toolbarSearchEverywhereBtn");
    assertNamed(mw.findChild<QLineEdit*>(QStringLiteral("cutterSeekBar")), "cutterSeekBar");

    // 2. Address Space Navigation Toolbar extension button
    auto* navToolbar = mw.findChild<QToolBar*>(QStringLiteral("AddressNavToolbar"));
    QVERIFY(navToolbar != nullptr);
    assertNamed(navToolbar->findChild<QToolButton*>(QStringLiteral("qt_toolbar_ext_button")),
                "AddressNavToolbar qt_toolbar_ext_button");

    // 3. Top-level window chrome controls
    assertNamed(mw.findChild<QToolButton*>(QStringLiteral("windowMinimizeBtn")), "windowMinimizeBtn");
    assertNamed(mw.findChild<QToolButton*>(QStringLiteral("windowMaximizeBtn")), "windowMaximizeBtn");
    assertNamed(mw.findChild<QToolButton*>(QStringLiteral("windowCloseBtn")), "windowCloseBtn");

    // 4. Project / Files dock filter and binary tables
    assertNamed(mw.findChild<QLineEdit*>(QStringLiteral("explorerFilterEdit")), "explorerFilterEdit");
    assertNamed(mw.findChild<QTableWidget*>(QStringLiteral("symbolsTable")), "symbolsTable");
    assertNamed(mw.findChild<QTableWidget*>(QStringLiteral("stringsTable")), "stringsTable");

    // 5. Watch dock input and differential table
    assertNamed(mw.findChild<QLineEdit*>(QStringLiteral("watchExpressionInput")), "watchExpressionInput");
    assertNamed(mw.findChild<QTableWidget*>(QStringLiteral("DifferentialGrid")), "DifferentialGrid");

    // 6. Variables dock search input and tree view
    auto* varsDock = mw.variablesDockWidget();
    QVERIFY(varsDock != nullptr);
    assertNamed(varsDock->findChild<QLineEdit*>(QStringLiteral("variableSearchEdit")), "variableSearchEdit");
    assertNamed(varsDock->findChild<QTreeView*>(), "VariablesDockWidget QTreeView");

    // 7. Breakpoints dock symbol input and list tree
    auto* bpsDock = mw.breakpointsDockWidget();
    QVERIFY(bpsDock != nullptr);
    assertNamed(bpsDock->findChild<QLineEdit*>(QStringLiteral("functionBreakpointInput")), "functionBreakpointInput");
    assertNamed(bpsDock->findChild<QTreeWidget*>(QStringLiteral("breakpointsListWidget")), "breakpointsListWidget");
  }

  void testOpenConfigMenuCommandPalettePreferencesAndAutoreload() {
    QTemporaryDir cliCfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cliCfgDir.isValid() && wsDir.isValid());

    const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    auto restore = qScopeGuard([&]() {
      gridlock::core::ConfigManager::setConfigDirectoryOverride(QString());
      if (prevEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
      gridlock::core::ConfigManager::instance().loadConfig();
    });

    gridlock::core::ConfigManager::setConfigDirectoryOverride(cliCfgDir.path());
    gridlock::ui::MainWindow mw;
    mw.resize(1280, 800);
    mw.show();
    QApplication::processEvents();
    QVERIFY(mw.switchWorkspaceDirectory(wsDir.path()));

    // 1. File menu actions exist with accessible names.
    auto* openGlobalAct = mw.findChild<QAction*>(QStringLiteral("actionOpenGlobalConfig"));
    auto* openWsAct = mw.findChild<QAction*>(QStringLiteral("actionOpenWorkspaceConfig"));
    QVERIFY2(openGlobalAct != nullptr, "File -> Open Global Config action missing");
    QVERIFY2(openWsAct != nullptr, "File -> Open Workspace Config action missing");
    QVERIFY(!openGlobalAct->property("accessibleName").toString().isEmpty() ||
            !openGlobalAct->text().isEmpty());

    // 2. Command Palette indexes both actions.
    gridlock::ui::CommandPaletteDialog palette(&mw);
    palette.populateFromMainWindow(&mw);
    palette.setFilterText(QStringLiteral("> Open Global Config"));
    QVERIFY2(palette.resultCount() > 0 &&
                 palette.resultItemAt(0).title.contains(QStringLiteral("Open Global Config")),
             "CommandPalette must index Open Global Config (config.toml)");
    palette.setFilterText(QStringLiteral("> Open Workspace Config"));
    QVERIFY2(palette.resultCount() > 0 &&
                 palette.resultItemAt(0).title.contains(QStringLiteral("Open Workspace Config")),
             "CommandPalette must index Open Workspace Config");

    // 3. Triggering Open Global Config creates template under --config-dir and opens it in editor.
    const QString expectedGlobal = QDir(cliCfgDir.path()).filePath(QStringLiteral("config.toml"));
    openGlobalAct->trigger();
    QApplication::processEvents();
    QVERIFY(QFileInfo::exists(expectedGlobal));
    QVERIFY(mw.sourceCodeView() != nullptr);
    QCOMPARE(QFileInfo(mw.sourceCodeView()->currentFile()).canonicalFilePath(),
             QFileInfo(expectedGlobal).canonicalFilePath());

    // 4. Triggering Open Workspace Config creates workspace config and opens it in editor.
    const QString expectedWs = QDir(wsDir.path()).filePath(QStringLiteral(".gridlock/workspace.toml"));
    openWsAct->trigger();
    QApplication::processEvents();
    QVERIFY(QFileInfo::exists(expectedWs));
    QCOMPARE(QFileInfo(mw.sourceCodeView()->currentFile()).canonicalFilePath(),
             QFileInfo(expectedWs).canonicalFilePath());

    // 5. PreferencesDialog exposes Open Config File... button with accessibleName and signal.
    gridlock::ui::PreferencesDialog prefs(&mw, true, 0);
    auto* openCfgBtn = prefs.findChild<QPushButton*>(QStringLiteral("prefsOpenConfigBtn"));
    QVERIFY2(openCfgBtn != nullptr, "PreferencesDialog must expose prefsOpenConfigBtn");
    QVERIFY(!openCfgBtn->accessibleName().isEmpty());
    QSignalSpy openCfgSpy(&prefs, &gridlock::ui::PreferencesDialog::openConfigFileRequested);
    openCfgBtn->click();
    QCOMPARE(openCfgSpy.count(), 1);
  }

  void testEditorJumpHistoryNavigationAndCtrlORouting() {
    QTemporaryDir wsDir;
    QVERIFY(wsDir.isValid());
    const QString alphaPath = wsDir.filePath(QStringLiteral("jump_alpha.c"));
    const QString betaPath = wsDir.filePath(QStringLiteral("jump_beta.c"));
    {
      QFile fa(alphaPath);
      QVERIFY(fa.open(QIODevice::WriteOnly | QIODevice::Text));
      fa.write("int alpha_1(void) { return 1; }\nint alpha_2(void) { return 2; }\nint alpha_3(void) { return 3; }\n");
      QFile fb(betaPath);
      QVERIFY(fb.open(QIODevice::WriteOnly | QIODevice::Text));
      fb.write("int beta_1(void) { return 10; }\nint beta_2(void) { return 20; }\nint beta_3(void) { return 30; }\n");
    }

    gridlock::ui::MainWindow mw;
    mw.resize(1280, 800);
    mw.show();
    mw.activateWindow();
    QApplication::processEvents();
    QVERIFY(mw.switchWorkspaceDirectory(wsDir.path()));

    auto* tabMgr = mw.editorTabManager();
    auto* backBtn = mw.findChild<QPushButton*>(QStringLiteral("navBackButton"));
    auto* fwdBtn = mw.findChild<QPushButton*>(QStringLiteral("navForwardButton"));
    auto* openAct = mw.findChild<QAction*>(QStringLiteral("actionOpenSourceFile"));
    QVERIFY(tabMgr != nullptr && backBtn != nullptr && fwdBtn != nullptr && openAct != nullptr);
    QCOMPARE(openAct->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_O));

    // Replace actionOpenSourceFile slot with a counter so Ctrl+O never blocks on a native QFileDialog.
    int openFileShortcutTriggered = 0;
    QObject::disconnect(openAct, &QAction::triggered, nullptr, nullptr);
    QObject::connect(openAct, &QAction::triggered, &mw, [&]() { ++openFileShortcutTriggered; });

    // 1. Open jump_alpha.c (line 2) -> open jump_beta.c (line 3) in SourceOnly mode.
    auto* viewA = tabMgr->openFile(alphaPath);
    QVERIFY(viewA != nullptr);
    viewA->goToLine(2);
    auto* viewB = tabMgr->openFile(betaPath);
    QVERIFY(viewB != nullptr);
    viewB->goToLine(3);
    QApplication::processEvents();

    const QString canonA = QFileInfo(alphaPath).canonicalFilePath();
    const QString canonB = QFileInfo(betaPath).canonicalFilePath();
    QCOMPARE(QFileInfo(mw.sourceCodeView()->currentFile()).canonicalFilePath(), canonB);

    // 2. Toolbar Navigate Back (<) and Navigate Forward (>) delegate to EditorTabManager jump history.
    QVERIFY2(backBtn->isEnabled(), "Navigate Back button must enable after jumping between source files");
    QVERIFY(!fwdBtn->isEnabled());

    backBtn->click();
    QApplication::processEvents();
    QCOMPARE(QFileInfo(mw.sourceCodeView()->currentFile()).canonicalFilePath(), canonA);
    QCOMPARE(mw.sourceCodeView()->currentLineNumber(), 2);
    QVERIFY2(fwdBtn->isEnabled(), "Navigate Forward button must enable after stepping back");

    fwdBtn->click();
    QApplication::processEvents();
    QCOMPARE(QFileInfo(mw.sourceCodeView()->currentFile()).canonicalFilePath(), canonB);
    QCOMPARE(mw.sourceCodeView()->currentLineNumber(), 3);

    // 3. Ctrl+O / Ctrl+I in focused editor (default mode with jump history) step back/forward without triggering Open File.
    QWidget* focusTarget = mw.sourceCodeView()->editorViewport();
    QVERIFY(focusTarget != nullptr);
    focusTarget->setFocus(Qt::ActiveWindowFocusReason);
    QApplication::processEvents();

    QTest::keyClick(focusTarget, Qt::Key_O, Qt::ControlModifier);
    QApplication::processEvents();
    QCOMPARE(openFileShortcutTriggered, 0);
    QCOMPARE(QFileInfo(mw.sourceCodeView()->currentFile()).canonicalFilePath(), canonA);

    focusTarget = mw.sourceCodeView()->editorViewport();
    focusTarget->setFocus(Qt::ActiveWindowFocusReason);
    QTest::keyClick(focusTarget, Qt::Key_I, Qt::ControlModifier);
    QApplication::processEvents();
    QCOMPARE(QFileInfo(mw.sourceCodeView()->currentFile()).canonicalFilePath(), canonB);

    // 4. In Vim mode, Ctrl+O always routes to jump history (never File -> Open Source File...) even when history is empty.
    mw.sourceCodeView()->setVimModeEnabled(true);
    focusTarget = mw.sourceCodeView()->editorViewport();
    focusTarget->setFocus(Qt::ActiveWindowFocusReason);
    QTest::keyClick(focusTarget, Qt::Key_O, Qt::ControlModifier);
    QApplication::processEvents();
    QCOMPARE(QFileInfo(mw.sourceCodeView()->currentFile()).canonicalFilePath(), canonA);
    // Step back again at the beginning of history: must NOT trigger Open Source File in Vim mode.
    mw.sourceCodeView()->setVimModeEnabled(true);
    focusTarget = mw.sourceCodeView()->editorViewport();
    focusTarget->setFocus(Qt::ActiveWindowFocusReason);
    QTest::keyClick(focusTarget, Qt::Key_O, Qt::ControlModifier);
    QApplication::processEvents();
    QCOMPARE(openFileShortcutTriggered, 0);

    // 5. In default mode with no back history left, Ctrl+O preserves File -> Open Source File...
    mw.sourceCodeView()->setVimModeEnabled(false);
    focusTarget = mw.sourceCodeView()->editorViewport();
    focusTarget->setFocus(Qt::ActiveWindowFocusReason);
    QTest::keyClick(focusTarget, Qt::Key_O, Qt::ControlModifier);
    QApplication::processEvents();
    QCOMPARE(openFileShortcutTriggered, 1);
  }

  void testProjectExplorerLanguageAwareContextMenuAndCreation() {
    using gridlock::ui::ExplorerProjectLanguage;
    using gridlock::ui::detectDirectoryLanguage;
    using gridlock::ui::resolveNewFileName;
    using gridlock::ui::starterTemplateForFile;

    auto writeEmpty = [](const QString& path) {
      QFileInfo fi(path);
      QDir().mkpath(fi.absolutePath());
      QFile f(path);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write("\n");
    };

    // 1. Folder-first detection across all 6 languages + polyglot root + unknown/empty.
    QTemporaryDir polyTmp;
    QVERIFY(polyTmp.isValid());
    const QString root = polyTmp.path();
    writeEmpty(root + QStringLiteral("/CMakeLists.txt"));
    writeEmpty(root + QStringLiteral("/odin_manifest/ols.json"));
    QDir().mkpath(root + QStringLiteral("/odin_manifest/src"));
    writeEmpty(root + QStringLiteral("/odin_src/main.odin"));
    writeEmpty(root + QStringLiteral("/zig_manifest/build.zig"));
    writeEmpty(root + QStringLiteral("/zig_zon/build.zig.zon"));
    writeEmpty(root + QStringLiteral("/zig_src/main.zig"));
    writeEmpty(root + QStringLiteral("/rust_manifest/Cargo.toml"));
    writeEmpty(root + QStringLiteral("/rust_src/lib.rs"));
    writeEmpty(root + QStringLiteral("/fortran_manifest/fpm.toml"));
    writeEmpty(root + QStringLiteral("/fortran_src/solver.f90"));
    writeEmpty(root + QStringLiteral("/fortran_upper/KERNEL.F90"));
    writeEmpty(root + QStringLiteral("/c_only/mod.c"));
    writeEmpty(root + QStringLiteral("/c_only/mod.h"));
    writeEmpty(root + QStringLiteral("/cpp_only/app.cpp"));
    writeEmpty(root + QStringLiteral("/cpp_only/app.hpp"));
    writeEmpty(root + QStringLiteral("/cpp_with_h/engine.cpp"));
    writeEmpty(root + QStringLiteral("/cpp_with_h/engine.h"));
    QDir().mkpath(root + QStringLiteral("/empty_dir"));
    writeEmpty(root + QStringLiteral("/docs_only/README.md"));
    writeEmpty(root + QStringLiteral("/mixed_tie/a.odin"));
    writeEmpty(root + QStringLiteral("/mixed_tie/b.rs"));

    QCOMPARE(detectDirectoryLanguage(root + QStringLiteral("/odin_manifest"), root), ExplorerProjectLanguage::Odin);
    QCOMPARE(detectDirectoryLanguage(root + QStringLiteral("/odin_manifest/src"), root), ExplorerProjectLanguage::Odin);
    QCOMPARE(detectDirectoryLanguage(root + QStringLiteral("/odin_src"), root), ExplorerProjectLanguage::Odin);
    QCOMPARE(detectDirectoryLanguage(root + QStringLiteral("/zig_manifest"), root), ExplorerProjectLanguage::Zig);
    QCOMPARE(detectDirectoryLanguage(root + QStringLiteral("/zig_zon"), root), ExplorerProjectLanguage::Zig);
    QCOMPARE(detectDirectoryLanguage(root + QStringLiteral("/zig_src"), root), ExplorerProjectLanguage::Zig);
    QCOMPARE(detectDirectoryLanguage(root + QStringLiteral("/rust_manifest"), root), ExplorerProjectLanguage::Rust);
    QCOMPARE(detectDirectoryLanguage(root + QStringLiteral("/rust_src"), root), ExplorerProjectLanguage::Rust);
    QCOMPARE(detectDirectoryLanguage(root + QStringLiteral("/fortran_manifest"), root), ExplorerProjectLanguage::Fortran);
    QCOMPARE(detectDirectoryLanguage(root + QStringLiteral("/fortran_src"), root), ExplorerProjectLanguage::Fortran);
    QCOMPARE(detectDirectoryLanguage(root + QStringLiteral("/fortran_upper"), root), ExplorerProjectLanguage::Fortran);
    QCOMPARE(detectDirectoryLanguage(root + QStringLiteral("/c_only"), root), ExplorerProjectLanguage::C);
    QCOMPARE(detectDirectoryLanguage(root + QStringLiteral("/cpp_only"), root), ExplorerProjectLanguage::Cpp);
    QCOMPARE(detectDirectoryLanguage(root + QStringLiteral("/cpp_with_h"), root), ExplorerProjectLanguage::Cpp);
    QCOMPARE(detectDirectoryLanguage(root + QStringLiteral("/empty_dir"), root), ExplorerProjectLanguage::Unknown);
    QCOMPARE(detectDirectoryLanguage(root + QStringLiteral("/docs_only"), root), ExplorerProjectLanguage::Unknown);
    QCOMPARE(detectDirectoryLanguage(root + QStringLiteral("/mixed_tie"), root), ExplorerProjectLanguage::Unknown);
    QCOMPARE(detectDirectoryLanguage(root, root), ExplorerProjectLanguage::Unknown);

    // 2. Extension-resolution rules (bare names, explicit extensions, dotfiles, generic mode).
    QCOMPARE(resolveNewFileName(QStringLiteral("foo"), QStringLiteral(".odin")), QStringLiteral("foo.odin"));
    QCOMPARE(resolveNewFileName(QStringLiteral("foo"), QStringLiteral(".zig")), QStringLiteral("foo.zig"));
    QCOMPARE(resolveNewFileName(QStringLiteral("foo"), QStringLiteral(".rs")), QStringLiteral("foo.rs"));
    QCOMPARE(resolveNewFileName(QStringLiteral("foo"), QStringLiteral(".f90")), QStringLiteral("foo.f90"));
    QCOMPARE(resolveNewFileName(QStringLiteral("foo"), QStringLiteral(".c")), QStringLiteral("foo.c"));
    QCOMPARE(resolveNewFileName(QStringLiteral("foo"), QStringLiteral(".cpp")), QStringLiteral("foo.cpp"));
    QCOMPARE(resolveNewFileName(QStringLiteral("foo"), QString()), QStringLiteral("foo"));
    QCOMPARE(resolveNewFileName(QStringLiteral("ffi.c"), QStringLiteral(".odin")), QStringLiteral("ffi.c"));
    QCOMPARE(resolveNewFileName(QStringLiteral("build.zig.zon"), QStringLiteral(".zig")), QStringLiteral("build.zig.zon"));
    QCOMPARE(resolveNewFileName(QStringLiteral("kernel.f95"), QStringLiteral(".f90")), QStringLiteral("kernel.f95"));
    QCOMPARE(resolveNewFileName(QStringLiteral(".editorconfig"), QStringLiteral(".odin")), QStringLiteral(".editorconfig"));
    QCOMPARE(resolveNewFileName(QStringLiteral(".gitignore"), QStringLiteral(".cpp")), QStringLiteral(".gitignore"));

    // 3. Context-menu action labels per language subtree + escape-hatch submenu.
    gridlock::ui::ProjectExplorerWidget explorer;
    explorer.setRootPath(root);
    explorer.resize(320, 420);
    explorer.show();
    QCoreApplication::processEvents();

    auto checkMenuForSubdir = [&](const QString& relDir, const QString& expectedPrimary,
                                  const QString& expectedHeader) {
      const QString absDir = root + QLatin1Char('/') + relDir;
      const QModelIndex idx = explorer.modelIndexForFilePath(absDir);
      QVERIFY2(idx.isValid(), qPrintable(QStringLiteral("Missing model index for %1").arg(absDir)));
      QMenu menu;
      explorer.populateTreeContextMenu(&menu, idx);
      auto* primaryAct = menu.findChild<QAction*>(QStringLiteral("explorerNewSourceFileAction"));
      auto* headerAct = menu.findChild<QAction*>(QStringLiteral("explorerNewHeaderFileAction"));
      auto* langSubMenu = menu.findChild<QMenu*>(QStringLiteral("explorerNewByLanguageMenu"));
      auto* folderAct = menu.findChild<QAction*>(QStringLiteral("explorerNewFolderAction"));
      QVERIFY(primaryAct != nullptr && langSubMenu != nullptr && folderAct != nullptr);
      QCOMPARE(primaryAct->text(), expectedPrimary);
      if (expectedHeader.isEmpty()) {
        QVERIFY2(headerAct == nullptr, qPrintable(QStringLiteral("Unexpected C/C++ header slot in %1").arg(relDir)));
        QVERIFY(!primaryAct->text().contains(QStringLiteral(".cpp"), Qt::CaseInsensitive));
      } else {
        QVERIFY(headerAct != nullptr);
        QCOMPARE(headerAct->text(), expectedHeader);
      }
    };

    checkMenuForSubdir(QStringLiteral("odin_manifest"), QStringLiteral("New Odin File (.odin)"), QString());
    checkMenuForSubdir(QStringLiteral("zig_manifest"), QStringLiteral("New Zig File (.zig)"), QString());
    checkMenuForSubdir(QStringLiteral("rust_manifest"), QStringLiteral("New Rust File (.rs)"), QString());
    checkMenuForSubdir(QStringLiteral("fortran_manifest"), QStringLiteral("New Fortran File (.f90)"), QString());
    checkMenuForSubdir(QStringLiteral("c_only"), QStringLiteral("New C File (.c)"), QStringLiteral("New Header File (.h)"));
    checkMenuForSubdir(QStringLiteral("cpp_only"), QStringLiteral("New Source File (.cpp)"), QStringLiteral("New Header File (.hpp)"));
    checkMenuForSubdir(QStringLiteral("empty_dir"), QStringLiteral("New File..."), QString());

    // 4. Live inline creation in Odin folder: bare name appends .odin, explicit ffi.c stays ffi.c, dotfile stays intact.
    const QString odinDir = root + QStringLiteral("/odin_manifest");
    const QModelIndex odinIdx = explorer.modelIndexForFilePath(odinDir);
    QMenu odinMenu;
    explorer.populateTreeContextMenu(&odinMenu, odinIdx);
    auto* newOdinAct = odinMenu.findChild<QAction*>(QStringLiteral("explorerNewSourceFileAction"));
    QVERIFY(newOdinAct != nullptr);

    auto runInline = [&](const QString& inputText) {
      newOdinAct->trigger();
      QCoreApplication::processEvents();
      QLineEdit* edit = explorer.inlineCreateLineEdit();
      QVERIFY(edit != nullptr);
      edit->setText(inputText);
      QTest::keyClick(edit, Qt::Key_Return);
      QCoreApplication::processEvents();
      QVERIFY(!explorer.isInlineCreateActive());
    };

    runInline(QStringLiteral("math_util"));
    const QString createdOdin = odinDir + QStringLiteral("/math_util.odin");
    QVERIFY(QFileInfo::exists(createdOdin));
    QFile odinF(createdOdin);
    QVERIFY(odinF.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString odinContent = QString::fromUtf8(odinF.readAll());
    QVERIFY(odinContent.startsWith(QStringLiteral("package odin_manifest")));
    QVERIFY(!odinContent.contains(QStringLiteral("#include")));

    runInline(QStringLiteral("ffi.c"));
    QVERIFY(QFileInfo::exists(odinDir + QStringLiteral("/ffi.c")));
    QVERIFY(!QFileInfo::exists(odinDir + QStringLiteral("/ffi.c.odin")));

    runInline(QStringLiteral(".editorconfig"));
    QVERIFY(QFileInfo::exists(odinDir + QStringLiteral("/.editorconfig")));
    QVERIFY(!QFileInfo::exists(odinDir + QStringLiteral("/.editorconfig.odin")));

    // 5. Starter templates never emit C++ #include into Zig/Rust/Fortran/text files.
    QVERIFY(!starterTemplateForFile(QFileInfo(QStringLiteral("/tmp/a.zig"))).contains("#include"));
    QVERIFY(!starterTemplateForFile(QFileInfo(QStringLiteral("/tmp/a.rs"))).contains("#include"));
    QVERIFY(starterTemplateForFile(QFileInfo(QStringLiteral("/tmp/a.f90"))).startsWith("! a.f90"));
    QVERIFY(starterTemplateForFile(QFileInfo(QStringLiteral("/tmp/notes.txt"))).isEmpty());
  }
};

QTEST_MAIN(TestUiMainWindowChromeAndLifecycle)
#include "test_ui_mainwindow_chrome_and_lifecycle.moc"
