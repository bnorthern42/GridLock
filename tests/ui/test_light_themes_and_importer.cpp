/**
 * @file test_light_themes_and_importer.cpp
 * @brief Headless QtTests verifying light-theme WCAG contrast across all built-in light palettes,
 *        FindInFilesDockWidget & DisassemblyView light-mode retheming, and Base16/Vim/Emacs ThemeImporter flows.
 */

#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeImporter.hpp"
#include "core/managers/ThemeManager.hpp"
#include "core/managers/ThemePalettes.hpp"
#include "ui/dialogs/preferences/AppearanceSettingsPage.hpp"
#include "ui/docks/FindInFilesDockWidget.hpp"
#include "ui/views/disassembly/DisassemblyView.hpp"

#include <QApplication>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSet>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextLayout>
#include <QToolButton>
#include <QTreeWidget>
#include <QtTest/QtTest>

namespace {

using gridlock::core::ConfigManager;
using gridlock::core::managers::ThemeImporter;
using gridlock::core::managers::ThemeManager;
using gridlock::ui::AppearanceSettingsPage;

class LightThemesAndImporterTests : public QObject {
  Q_OBJECT

 private slots:
  void testAllLightThemesHaveDistinctPalettesAndContrast();
  void testAllBuiltinThemesComboSelectedAndHoverContrast();
  void testFindInFilesDockWidgetRethemesCleanlyInLightModes();
  void testDisassemblyHighlighterUsesActiveThemePaletteAndContrast();
  void testGlobalColorSchemeImporterBase16VimEmacs();
};

void LightThemesAndImporterTests::testAllLightThemesHaveDistinctPalettesAndContrast() {
  QStandardPaths::setTestModeEnabled(true);
  QTemporaryDir cfgTmp;
  QVERIFY(cfgTmp.isValid());
  const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  const QString prevWs = ConfigManager::instance().workspacePath();
  auto guard = qScopeGuard([prevEnv, prevWs]() {
    ConfigManager::instance().setWorkspace(prevWs);
    if (prevEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
    ThemeManager::instance().clearInMemoryStyleCache();
  });
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
  ConfigManager::instance().setWorkspace(cfgTmp.path());

  auto& tm = ThemeManager::instance();
  tm.clearInMemoryStyleCache();

  QStringList lightIds = {
      QStringLiteral("daylight_light"),     QStringLiteral("solarized_light"),
      QStringLiteral("catppuccin_latte"),   QStringLiteral("one_light"),
      QStringLiteral("bluloco_light"),      QStringLiteral("adwaita_light"),
      QStringLiteral("github_light"),       QStringLiteral("paper_nord"),
      QStringLiteral("high_contrast_light"),
  };
  for (const QString& id : tm.availableThemeIds()) {
    if (ThemeManager::isLightTheme(id) && !lightIds.contains(id)) {
      lightIds.append(id);
    }
  }

  QSet<QString> seenSignatures;
  QSet<QString> seenAccents;
  for (const QString& id : lightIds) {
    QVERIFY2(ThemeManager::isLightTheme(id), qPrintable(id + QStringLiteral(" must be light")));
    const auto pal = ThemeManager::paletteForTheme(id);
    QVERIFY2(!pal.isDark, qPrintable(id + QStringLiteral(" palette must not be dark")));
    QVERIFY2(ThemeManager::ThemePalette::wcagRelativeLuminance(QColor(pal.canvasHex)) > 0.70,
             qPrintable(id + QStringLiteral(" canvasHex must be light: ") + pal.canvasHex));
    QVERIFY2(ThemeManager::ThemePalette::wcagContrastRatio(QColor(pal.textHex), QColor(pal.canvasHex)) >= 4.5,
             qPrintable(id + QStringLiteral(" textHex contrast on canvasHex too low")));
    QVERIFY2(ThemeManager::ThemePalette::wcagContrastRatio(QColor(pal.textHex), QColor(pal.headerHex)) >= 4.5,
             qPrintable(id + QStringLiteral(" textHex contrast on headerHex too low")));
    QVERIFY2(ThemeManager::ThemePalette::wcagContrastRatio(QColor(pal.mutedTextHex), QColor(pal.canvasHex)) >= 4.5,
             qPrintable(id + QStringLiteral(" mutedTextHex contrast on canvasHex too low")));

    const QString sig = pal.canvasHex.toLower() + QLatin1Char('|') + pal.headerHex.toLower() +
                        QLatin1Char('|') + pal.accentHex.toLower();
    QVERIFY2(!seenSignatures.contains(sig),
             qPrintable(QStringLiteral("Duplicate light theme palette signature %1 on %2").arg(sig, id)));
    seenSignatures.insert(sig);
    seenAccents.insert(pal.accentHex.toLower());

    tm.applyTheme(id, false);
    const QString qss = tm.currentStyleSheet();
    QVERIFY2(qss.contains(pal.canvasHex, Qt::CaseInsensitive), qPrintable(id + QStringLiteral(" QSS missing canvasHex")));
    QVERIFY2(qss.contains(pal.headerHex, Qt::CaseInsensitive), qPrintable(id + QStringLiteral(" QSS missing headerHex")));
    QVERIFY2(qss.contains(pal.surfaceHex, Qt::CaseInsensitive), qPrintable(id + QStringLiteral(" QSS missing surfaceHex")));
    QVERIFY2(qss.contains(pal.accentHex, Qt::CaseInsensitive), qPrintable(id + QStringLiteral(" QSS missing accentHex")));
  }
  QVERIFY2(seenAccents.size() >= 7, "Light themes must have distinct accent colors");
}

void LightThemesAndImporterTests::testAllBuiltinThemesComboSelectedAndHoverContrast() {
  using TP = ThemeManager::ThemePalette;

  QStandardPaths::setTestModeEnabled(true);
  QTemporaryDir cfgTmp;
  QVERIFY(cfgTmp.isValid());
  const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  const QString prevWs = ConfigManager::instance().workspacePath();
  auto guard = qScopeGuard([prevEnv, prevWs]() {
    ConfigManager::instance().setWorkspace(prevWs);
    if (prevEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
    ThemeManager::instance().clearInMemoryStyleCache();
  });
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
  ConfigManager::instance().setWorkspace(cfgTmp.path());

  auto& tm = ThemeManager::instance();
  tm.clearInMemoryStyleCache();

  QStringList allBuiltinIds = tm.availableThemeIds();
  for (const char* hiddenId : {
           "gridlock_obsidian", "gridlock_cobalt", "monokai_pro",
           "solarized_dark", "terminal_amber", "github_light", "paper_nord"}) {
    const QString id = QString::fromLatin1(hiddenId);
    if (!allBuiltinIds.contains(id)) allBuiltinIds.append(id);
  }
  QVERIFY2(allBuiltinIds.size() >= 28,
           qPrintable(QStringLiteral("Expected >= 28 built-in themes, got %1").arg(allBuiltinIds.size())));

  // Confirm the historical solarized_dark regression pair (#96a4a4 on #0f4d67) fails WCAG AA.
  const double oldSolarizedRatio = TP::wcagContrastRatio(QColor(QStringLiteral("#96a4a4")),
                                                         QColor(QStringLiteral("#0f4d67")));
  QVERIFY2(oldSolarizedRatio < 4.5,
           qPrintable(QStringLiteral("Expected old solarized_dark pair to fail < 4.5, got %1")
                          .arg(oldSolarizedRatio, 0, 'f', 2)));

  auto extractRuleBlock = [](const QString& qss, const QString& selectorPrefix) -> QString {
    const qsizetype start = qss.indexOf(selectorPrefix);
    if (start < 0) return {};
    const qsizetype openBrace = qss.indexOf(QLatin1Char('{'), start);
    if (openBrace < 0) return {};
    const qsizetype closeBrace = qss.indexOf(QLatin1Char('}'), openBrace);
    if (closeBrace < 0) return {};
    return qss.mid(openBrace + 1, closeBrace - openBrace - 1);
  };
  auto extractPropHex = [](const QString& block, const QString& propName) -> QString {
    const QRegularExpression re(
        QStringLiteral("(?:^|[;\\s])%1\\s*:\\s*(#[0-9a-fA-F]{6})\\b").arg(QRegularExpression::escape(propName)));
    const QRegularExpressionMatch m = re.match(block);
    return m.hasMatch() ? m.captured(1).toLower() : QString();
  };

  static const QRegularExpression kUnexpandedArgRe(QStringLiteral("%(?:[1-9]|1[0-9]|20)\\b"));

  QString solarizedComboBg;
  QString solarizedComboFg;
  double solarizedComboRatio = 0.0;

  for (const QString& id : allBuiltinIds) {
    const TP pal = ThemeManager::paletteForTheme(id);
    const QString qss = gridlock::core::managers::detail::buildDynamicWorkstationQss(
        QString(), pal.isDark, 10, QString(), QString(), id);
    QVERIFY2(!qss.isEmpty(), qPrintable(id + QStringLiteral(" generated empty QSS")));

    const QRegularExpressionMatch unexpanded = kUnexpandedArgRe.match(qss);
    QVERIFY2(!unexpanded.hasMatch(),
             qPrintable(QStringLiteral("%1 QSS contains unexpanded placeholder %2")
                            .arg(id, unexpanded.captured(0))));

    // 1. QComboBox::item:selected and QComboBox QAbstractItemView::item:selected
    const QString selPrefix = QStringLiteral(
        "QComboBox::item:selected, QComboBox::item:selected:focus, "
        "QComboBox QAbstractItemView::item:selected");
    const QString selBlock = extractRuleBlock(qss, selPrefix);
    QVERIFY2(!selBlock.isEmpty(), qPrintable(id + QStringLiteral(" missing QComboBox::item:selected rule")));
    const QString selBg = extractPropHex(selBlock, QStringLiteral("background-color"));
    const QString selBg2 = extractPropHex(selBlock, QStringLiteral("selection-background-color"));
    const QString selFg = extractPropHex(selBlock, QStringLiteral("color"));
    const QString selFg2 = extractPropHex(selBlock, QStringLiteral("selection-color"));
    QVERIFY2(!selBg.isEmpty() && !selFg.isEmpty(),
             qPrintable(id + QStringLiteral(" failed to parse combo selected colors from: ") + selBlock));
    QCOMPARE(selBg, selBg2);
    QCOMPARE(selFg, selFg2);
    const double selRatio = TP::wcagContrastRatio(QColor(selFg), QColor(selBg));
    QVERIFY2(selRatio >= 4.5,
             qPrintable(QStringLiteral("%1 QComboBox::item:selected %2 on %3 contrast %4 < 4.5")
                            .arg(id, selFg, selBg)
                            .arg(selRatio, 0, 'f', 2)));
    if (!pal.isDark) {
      QVERIFY2(TP::wcagRelativeLuminance(QColor(selFg)) < 0.25,
               qPrintable(QStringLiteral("%1 light theme used light combo selected fg %2 on %3")
                              .arg(id, selFg, selBg)));
    }
    if (id == QStringLiteral("solarized_dark")) {
      solarizedComboBg = selBg;
      solarizedComboFg = selFg;
      solarizedComboRatio = selRatio;
    }

    // 2. QComboBox QAbstractItemView selection-background-color / selection-color
    const QString popupBlock = extractRuleBlock(qss, QStringLiteral("QComboBox QAbstractItemView {"));
    QVERIFY2(!popupBlock.isEmpty(), qPrintable(id + QStringLiteral(" missing QComboBox QAbstractItemView rule")));
    const QString popupSelBg = extractPropHex(popupBlock, QStringLiteral("selection-background-color"));
    const QString popupSelFg = extractPropHex(popupBlock, QStringLiteral("selection-color"));
    QVERIFY2(!popupSelBg.isEmpty() && !popupSelFg.isEmpty(),
             qPrintable(id + QStringLiteral(" failed to parse QComboBox QAbstractItemView selection colors")));
    const double popupSelRatio = TP::wcagContrastRatio(QColor(popupSelFg), QColor(popupSelBg));
    QVERIFY2(popupSelRatio >= 4.5,
             qPrintable(QStringLiteral("%1 QComboBox QAbstractItemView selection %2 on %3 contrast %4 < 4.5")
                            .arg(id, popupSelFg, popupSelBg)
                            .arg(popupSelRatio, 0, 'f', 2)));

    // 3. QComboBox::item:hover / QComboBox QAbstractItemView::item:hover
    const QString hoverBlock = extractRuleBlock(
        qss, QStringLiteral("QComboBox::item:hover, QComboBox QAbstractItemView::item:hover {"));
    QVERIFY2(!hoverBlock.isEmpty(), qPrintable(id + QStringLiteral(" missing QComboBox::item:hover rule")));
    const QString hoverBg = extractPropHex(hoverBlock, QStringLiteral("background-color"));
    const QString hoverFg = extractPropHex(hoverBlock, QStringLiteral("color"));
    const double hoverRatio = TP::wcagContrastRatio(QColor(hoverFg), QColor(hoverBg));
    QVERIFY2(hoverRatio >= 4.5,
             qPrintable(QStringLiteral("%1 QComboBox::item:hover %2 on %3 contrast %4 < 4.5")
                            .arg(id, hoverFg, hoverBg)
                            .arg(hoverRatio, 0, 'f', 2)));

    // 4. QMenuBar::item:selected, QMenuBar::item:pressed
    const QString mbBlock = extractRuleBlock(
        qss, QStringLiteral("QMenuBar::item:selected, QMenuBar::item:pressed {"));
    QVERIFY2(!mbBlock.isEmpty(), qPrintable(id + QStringLiteral(" missing QMenuBar::item:selected rule")));
    const QString mbBg = extractPropHex(mbBlock, QStringLiteral("background-color"));
    const QString mbFg = extractPropHex(mbBlock, QStringLiteral("color"));
    const double mbRatio = TP::wcagContrastRatio(QColor(mbFg), QColor(mbBg));
    QVERIFY2(mbRatio >= 4.5,
             qPrintable(QStringLiteral("%1 QMenuBar::item:selected %2 on %3 contrast %4 < 4.5")
                            .arg(id, mbFg, mbBg)
                            .arg(mbRatio, 0, 'f', 2)));

    // 5. Core palette pairs for QPalette roles (Highlight/HighlightedText, Text/Base, Text/Button)
    QVERIFY2(TP::wcagContrastRatio(QColor(pal.accentTextHex), QColor(pal.accentHex)) >= 4.5,
             qPrintable(id + QStringLiteral(" QPalette HighlightedText/Highlight < 4.5")));
    QVERIFY2(TP::wcagContrastRatio(QColor(pal.textHex), QColor(pal.canvasHex)) >= 4.5,
             qPrintable(id + QStringLiteral(" QPalette Text/Base < 4.5")));
    QVERIFY2(TP::wcagContrastRatio(QColor(pal.textHex), QColor(pal.headerHex)) >= 4.5,
             qPrintable(id + QStringLiteral(" QPalette ButtonText/Button < 4.5")));
  }

  // Verify solarized_dark preserved its core palette aesthetics while fixing combo selected contrast.
  const TP solPal = ThemeManager::paletteForTheme(QStringLiteral("solarized_dark"));
  QCOMPARE(solPal.canvasHex.toLower(), QStringLiteral("#002b36"));
  QCOMPARE(solPal.headerHex.toLower(), QStringLiteral("#073642"));
  QCOMPARE(solPal.textHex.toLower(), QStringLiteral("#96a4a4"));
  QCOMPARE(solarizedComboBg, QStringLiteral("#0f4d67"));
  QVERIFY2(solarizedComboRatio >= 4.5,
           qPrintable(QStringLiteral("solarized_dark new combo selected %1 on %2 ratio %3 < 4.5")
                          .arg(solarizedComboFg, solarizedComboBg)
                          .arg(solarizedComboRatio, 0, 'f', 2)));
  qInfo().noquote() << QStringLiteral(
      "solarized_dark combo item:selected contrast: old #96a4a4 on #0f4d67 (%1:1) -> new %2 on %3 (%4:1)")
      .arg(oldSolarizedRatio, 0, 'f', 2)
      .arg(solarizedComboFg, solarizedComboBg)
      .arg(solarizedComboRatio, 0, 'f', 2);
}

void LightThemesAndImporterTests::testFindInFilesDockWidgetRethemesCleanlyInLightModes() {
  QStandardPaths::setTestModeEnabled(true);
  QTemporaryDir cfgTmp;
  QVERIFY(cfgTmp.isValid());
  const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  const QString prevWs = ConfigManager::instance().workspacePath();
  auto guard = qScopeGuard([prevEnv, prevWs]() {
    ConfigManager::instance().setWorkspace(prevWs);
    if (prevEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
    ThemeManager::instance().clearInMemoryStyleCache();
  });
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
  ConfigManager::instance().setWorkspace(cfgTmp.path());

  auto& tm = ThemeManager::instance();
  tm.clearInMemoryStyleCache();
  tm.applyTheme(QStringLiteral("gridlock_slate"), false);

  // Construct while dark theme is active and widget is hidden (background tab scenario).
  gridlock::ui::FindInFilesDockWidget dock;
  QVERIFY2(dock.metaObject()->indexOfMethod("reloadStyle()") >= 0,
           "FindInFilesDockWidget::reloadStyle() must be Q_INVOKABLE");

  auto verifyLightDock = [&](const QString& themeId) {
    const auto pal = ThemeManager::paletteForTheme(themeId);
    const QString qss = dock.styleSheet();
    QVERIFY2(!qss.isEmpty(), qPrintable(themeId + QStringLiteral(" FindInFiles QSS is empty")));
    for (const QString& darkHex : {QStringLiteral("#16181d"), QStringLiteral("#21252b"),
                                   QStringLiteral("#1e1e1e"), QStringLiteral("#252526"),
                                   QStringLiteral("#141619")}) {
      QVERIFY2(!qss.contains(QStringLiteral("background-color: ") + darkHex, Qt::CaseInsensitive) &&
                   !qss.contains(QStringLiteral("background: ") + darkHex, Qt::CaseInsensitive),
               qPrintable(QStringLiteral("FindInFiles QSS retained dark bg %1 under %2").arg(darkHex, themeId)));
    }
    QVERIFY2(qss.contains(pal.canvasHex, Qt::CaseInsensitive), "Missing light canvasHex");
    QVERIFY2(qss.contains(pal.inputHex, Qt::CaseInsensitive), "Missing light inputHex");
    QVERIFY2(qss.contains(pal.surfaceHex, Qt::CaseInsensitive), "Missing light surfaceHex");
    QVERIFY2(qss.contains(pal.headerHex, Qt::CaseInsensitive), "Missing light headerHex");
    QVERIFY2(qss.contains(pal.textHex, Qt::CaseInsensitive), "Missing light textHex");
    QVERIFY2(qss.contains(pal.accentHex, Qt::CaseInsensitive), "Missing light accentHex");

    auto* queryEdit = dock.findChild<QLineEdit*>(QStringLiteral("findInFilesQueryEdit"));
    auto* statusLabel = dock.findChild<QLabel*>(QStringLiteral("findInFilesStatusLabel"));
    auto* resultsTree = dock.findChild<QTreeWidget*>(QStringLiteral("findInFilesResultsTree"));
    auto* findBtn = dock.findChild<QPushButton*>(QStringLiteral("findInFilesSearchBtn"));
    auto* caseBtn = dock.findChild<QToolButton*>(QStringLiteral("findInFilesCaseBtn"));
    QVERIFY(queryEdit && statusLabel && resultsTree && findBtn && caseBtn);

    const QColor editBg = queryEdit->palette().color(QPalette::Base);
    const QColor editFg = queryEdit->palette().color(QPalette::Text);
    QVERIFY2(ThemeManager::ThemePalette::wcagRelativeLuminance(editBg) > 0.70,
             qPrintable(themeId + QStringLiteral(" queryEdit Base is still dark: ") + editBg.name()));
    QVERIFY2(ThemeManager::ThemePalette::wcagContrastRatio(editFg, editBg) >= 4.5,
             qPrintable(themeId + QStringLiteral(" queryEdit text contrast too low")));

    const QColor treeBg = resultsTree->viewport()->palette().color(QPalette::Base);
    const QColor treeFg = resultsTree->viewport()->palette().color(QPalette::Text);
    QVERIFY2(ThemeManager::ThemePalette::wcagRelativeLuminance(treeBg) > 0.70,
             qPrintable(themeId + QStringLiteral(" resultsTree Base is still dark: ") + treeBg.name()));
    QVERIFY2(ThemeManager::ThemePalette::wcagContrastRatio(treeFg, treeBg) >= 4.5,
             qPrintable(themeId + QStringLiteral(" resultsTree text contrast too low")));
  };

  // Switch to Solarized Light while hidden, then show: lazy sync must retheme cleanly.
  tm.applyTheme(QStringLiteral("solarized_light"), false);
  QApplication::processEvents();
  dock.show();
  QApplication::processEvents();
  verifyLightDock(QStringLiteral("solarized_light"));

  // Switch live while visible to Catppuccin Latte: must retheme immediately.
  tm.applyTheme(QStringLiteral("catppuccin_latte"), false);
  QApplication::processEvents();
  verifyLightDock(QStringLiteral("catppuccin_latte"));
}

void LightThemesAndImporterTests::testDisassemblyHighlighterUsesActiveThemePaletteAndContrast() {
  QStandardPaths::setTestModeEnabled(true);
  QTemporaryDir cfgTmp;
  QVERIFY(cfgTmp.isValid());
  const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  const QString prevWs = ConfigManager::instance().workspacePath();
  auto guard = qScopeGuard([prevEnv, prevWs]() {
    ConfigManager::instance().setWorkspace(prevWs);
    if (prevEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
    ThemeManager::instance().clearInMemoryStyleCache();
  });
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
  ConfigManager::instance().setWorkspace(cfgTmp.path());

  auto& tm = ThemeManager::instance();
  tm.clearInMemoryStyleCache();
  tm.applyTheme(QStringLiteral("gridlock_slate"), false);

  gridlock::ui::DisassemblyView view;
  view.setDisassembly(QStringLiteral(
      "0x00401120 <main+0>:  endbr64                 ; MPI_Init prologue\n"
      "0x00401124 <main+4>:  push  rbp\n"
      "0x00401125 <main+5>:  mov   rbp, rsp\n"
      "0x00401128 <main+8>:  call  0x00401040\n"
      "0x0040112d <main+13>: je    0x00401178\n"
      "0x00401132 <main+18>: ret\n"));
  view.show();
  QApplication::processEvents();

  auto tokenColor = [&](const QString& needle) -> QColor {
    const QTextDocument* doc = view.document();
    if (!doc) return {};
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
      const int idx = b.text().indexOf(needle);
      if (idx < 0 || !b.layout()) continue;
      for (const QTextLayout::FormatRange& r : b.layout()->formats()) {
        if (idx >= r.start && idx < r.start + r.length && r.format.foreground().style() != Qt::NoBrush) {
          return r.format.foreground().color();
        }
      }
    }
    return {};
  };

  const QColor darkOpcode = tokenColor(QStringLiteral("endbr64"));
  const QColor darkReg = tokenColor(QStringLiteral("rbp"));
  QVERIFY2(darkOpcode.isValid(), "Dark disassembly opcode token must be highlighted");
  QVERIFY2(darkReg.isValid(), "Dark disassembly register token must be highlighted");

  const QStringList lightThemes = {
      QStringLiteral("daylight_light"), QStringLiteral("solarized_light"),
      QStringLiteral("catppuccin_latte"), QStringLiteral("one_light"),
      QStringLiteral("bluloco_light"), QStringLiteral("adwaita_light"),
      QStringLiteral("github_light"), QStringLiteral("paper_nord"),
      QStringLiteral("high_contrast_light"),
  };

  QSet<QString> distinctLightOpcodes;
  for (const QString& themeId : lightThemes) {
    tm.applyTheme(themeId, false);
    QApplication::processEvents();

    const auto pal = ThemeManager::activePalette();
    const QColor canvas(pal.canvasHex);
    QVERIFY2(!pal.isDark, qPrintable(themeId + QStringLiteral(" must be light")));

    const QStringList tokens = {QStringLiteral("endbr64"), QStringLiteral("mov"),
                                QStringLiteral("rbp"),     QStringLiteral("call"),
                                QStringLiteral("je"),      QStringLiteral("ret"),
                                QStringLiteral("0x00401120")};
    for (const QString& tok : tokens) {
      const QColor fg = tokenColor(tok);
      QVERIFY2(fg.isValid(), qPrintable(themeId + QStringLiteral(" missing format for ") + tok));
      QVERIFY2(fg.name().compare(QStringLiteral("#00ff7f"), Qt::CaseInsensitive) != 0,
               qPrintable(themeId + QStringLiteral(" leaked neon #00ff7f on ") + tok));
      QVERIFY2(fg.name().compare(QStringLiteral("#ff7f50"), Qt::CaseInsensitive) != 0,
               qPrintable(themeId + QStringLiteral(" leaked peach #ff7f50 on ") + tok));
      const double ratio = ThemeManager::ThemePalette::wcagContrastRatio(fg, canvas);
      QVERIFY2(ratio >= 4.5,
               qPrintable(QStringLiteral("%1 token '%2' color %3 on %4 contrast %.2f < 4.5")
                              .arg(themeId, tok, fg.name(), canvas.name())
                              .arg(ratio)));
    }
    distinctLightOpcodes.insert(tokenColor(QStringLiteral("endbr64")).name().toLower());
  }

  QVERIFY2(distinctLightOpcodes.size() >= 4,
           "Light themes must apply distinct per-theme opcode colors on live theme switch");
  QVERIFY2(tokenColor(QStringLiteral("endbr64")) != darkOpcode,
           "Light mode opcode color must differ from dark mode");
}

void LightThemesAndImporterTests::testGlobalColorSchemeImporterBase16VimEmacs() {
  QStandardPaths::setTestModeEnabled(true);
  QTemporaryDir cfgTmp;
  QTemporaryDir projA;
  QTemporaryDir projB;
  QVERIFY(cfgTmp.isValid() && projA.isValid() && projB.isValid());

  const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  const QString prevWs = ConfigManager::instance().workspacePath();
  auto guard = qScopeGuard([prevEnv, prevWs]() {
    ConfigManager::instance().setWorkspace(prevWs);
    if (prevEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
    ThemeImporter::invalidateCache();
    ThemeManager::instance().clearInMemoryStyleCache();
    ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
  });
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
  ConfigManager::instance().setWorkspace(projA.path());
  ThemeImporter::invalidateCache();

  auto writeTempFile = [](const QString& path, const QString& content) {
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    f.write(content.toUtf8());
  };

  // 1. Base16 YAML (dark + light)
  const QString b16DarkPath = projA.path() + QStringLiteral("/oceanic_dark.yaml");
  writeTempFile(b16DarkPath, QStringLiteral(
      "scheme: \"Oceanic Dark\"\n"
      "author: \"GridLock Test\"\n"
      "base00: \"1b2b34\"\n"
      "base01: \"343d46\"\n"
      "base02: \"4f5b66\"\n"
      "base03: \"65737e\"\n"
      "base05: \"d8dee9\"\n"
      "base08: \"ec5f67\"\n"
      "base09: \"f99157\"\n"
      "base0A: \"fac863\"\n"
      "base0B: \"99c794\"\n"
      "base0C: \"5fb3b3\"\n"
      "base0D: \"6699cc\"\n"
      "base0E: \"c594c5\"\n"));

  const auto b16Dark = ThemeImporter::importFromFile(b16DarkPath);
  QVERIFY2(b16Dark.ok, qPrintable(b16Dark.error));
  QCOMPARE(b16Dark.theme.id, QStringLiteral("imported_oceanic_dark"));
  QVERIFY(b16Dark.theme.isDark);
  QVERIFY(b16Dark.savedPath.startsWith(cfgTmp.path() + QStringLiteral("/themes/")));
  QVERIFY(!QFileInfo::exists(projA.path() + QStringLiteral("/themes")));
  QVERIFY(!ThemeManager::isLightTheme(b16Dark.theme.id));
  QCOMPARE(ThemeManager::themeDisplayName(b16Dark.theme.id), QStringLiteral("Oceanic Dark"));

  const QString b16LightPath = projA.path() + QStringLiteral("/paper_mint.yml");
  writeTempFile(b16LightPath, QStringLiteral(
      "scheme: \"Paper Mint\"\n"
      "base00: \"#f7f9f8\"\n"
      "base01: \"#e9efec\"\n"
      "base02: \"#cfd9d4\"\n"
      "base05: \"#24302b\"\n"
      "base0D: \"#0f766e\"\n"));

  const auto b16Light = ThemeImporter::importFromFile(b16LightPath);
  QVERIFY2(b16Light.ok, qPrintable(b16Light.error));
  QVERIFY(!b16Light.theme.isDark);
  QVERIFY(ThemeManager::isLightTheme(b16Light.theme.id));

  // 2. Vim colorscheme (.vim) with low-contrast Normal text & unmapped group reporting
  const QString vimPath = projA.path() + QStringLiteral("/nordic_test.vim");
  writeTempFile(vimPath, QStringLiteral(
      "\" Test Vim colorscheme\n"
      "let g:colors_name = 'Nordic Test'\n"
      "hi Normal guibg=#1e222a guifg=#303642\n"
      "hi StatusLine guibg=#282e38 guifg=#88c0d0\n"
      "hi Comment guifg=#616e88 guibg=NONE\n"
      "hi Keyword guifg=#81a1c1\n"
      "hi Function guifg=#88c0d0\n"
      "hi String guifg=#a3be8c\n"
      "hi Visual guibg=#3b4252\n"
      "hi ErrorMsg guifg=#bf616a\n"
      "hi CustomUnmappedGroup guifg=#ebcb8b\n"));

  const auto vimRes = ThemeImporter::importFromFile(vimPath);
  QVERIFY2(vimRes.ok, qPrintable(vimRes.error));
  QCOMPARE(vimRes.theme.id, QStringLiteral("imported_nordic_test"));
  QVERIFY(vimRes.theme.isDark);
  QVERIFY(vimRes.unmappedGroups.contains(QStringLiteral("CustomUnmappedGroup")));
  const auto vimPal = ThemeManager::paletteForTheme(vimRes.theme.id);
  QVERIFY2(ThemeManager::ThemePalette::wcagContrastRatio(QColor(vimPal.textHex),
                                                         QColor(vimPal.canvasHex)) >= 4.5,
           "Imported Vim text color must be contrast-normalized to >= 4.5");

  // 3. Emacs *-theme.el with (let ...) variable substitution
  const QString elPath = projA.path() + QStringLiteral("/midnight-spark-theme.el");
  writeTempFile(elPath, QStringLiteral(
      "(deftheme midnight-spark \"Test Emacs theme\")\n"
      "(let ((bg \"#151722\")\n"
      "      (fg \"#e4e8f5\")\n"
      "      (bar \"#1f2335\")\n"
      "      (acc \"#7aa2f7\")\n"
      "      (kw \"#bb9af7\")\n"
      "      (str \"#9ece6a\")\n"
      "      (sel \"#33467c\"))\n"
      "  (custom-theme-set-faces\n"
      "   'midnight-spark\n"
      "   `(default ((t (:foreground ,fg :background ,bg))))\n"
      "   `(mode-line ((t (:background ,bar :foreground ,acc))))\n"
      "   `(region ((t (:background ,sel))))\n"
      "   `(font-lock-keyword-face ((t (:foreground ,kw))))\n"
      "   `(font-lock-string-face ((t (:foreground ,str))))\n"
      "   `(font-lock-function-name-face ((t (:foreground ,acc))))\n"
      "   `(org-level-1 ((t (:foreground ,acc))))))\n"));

  const auto elRes = ThemeImporter::importFromFile(elPath);
  QVERIFY2(elRes.ok, qPrintable(elRes.error));
  QCOMPARE(elRes.theme.id, QStringLiteral("imported_midnight_spark"));
  QCOMPARE(elRes.theme.swatches.value(0), QStringLiteral("#151722"));
  QCOMPARE(elRes.theme.swatches.value(3), QStringLiteral("#7aa2f7"));
  QCOMPARE(elRes.theme.syntax.keyword, QStringLiteral("#bb9af7"));
  QCOMPARE(elRes.theme.syntax.stringLit, QStringLiteral("#9ece6a"));
  QVERIFY(elRes.unmappedGroups.contains(QStringLiteral("org-level-1")));

  // 4. Global persistence across cache reset and different project workspace
  ThemeImporter::invalidateCache();
  ConfigManager::instance().setWorkspace(projB.path());
  const QStringList globalIds = ThemeManager::instance().availableThemeIds();
  QVERIFY(globalIds.contains(b16Dark.theme.id));
  QVERIFY(globalIds.contains(b16Light.theme.id));
  QVERIFY(globalIds.contains(vimRes.theme.id));
  QVERIFY(globalIds.contains(elRes.theme.id));

  // Apply imported theme live without restart
  ThemeManager::instance().applyTheme(elRes.theme.id, false);
  QCOMPARE(ThemeManager::instance().activeThemeId(), elRes.theme.id);
  QCOMPARE(ThemeManager::activePalette().canvasHex, QStringLiteral("#151722"));

  // 5. Preferences -> Appearance UI import & remove flow
  AppearanceSettingsPage page;
  QVERIFY(page.importThemeButton() != nullptr);
  QVERIFY(page.removeThemeButton() != nullptr);
  QVERIFY(page.removeThemeButton()->isEnabled());  // currently active theme is imported
  QVERIFY(page.removeSelectedImportedTheme());
  QVERIFY(!ThemeManager::instance().availableThemeIds().contains(elRes.theme.id));
  QCOMPARE(page.selectedTheme(), QStringLiteral("gridlock_slate"));
  QVERIFY(!page.removeThemeButton()->isEnabled());  // built-in theme cannot be removed

  // 6. Malformed input handling
  const QString badPath = projA.path() + QStringLiteral("/broken.yaml");
  writeTempFile(badPath, QStringLiteral("not_a_base16_file: true\nfoo: bar\n"));
  QVERIFY(!page.importThemeFile(badPath, /*showMessageOnError=*/false));
  QVERIFY(!ThemeImporter::parseVimColorScheme(QStringLiteral("\" comment only\n"), QStringLiteral("x")).ok);
  QVERIFY(!ThemeImporter::parseEmacsTheme(QStringLiteral("(message \"no faces\")"), QStringLiteral("x")).ok);
}

}  // namespace

QTEST_MAIN(LightThemesAndImporterTests)
#include "test_light_themes_and_importer.moc"
