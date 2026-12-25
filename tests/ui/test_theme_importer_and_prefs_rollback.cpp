/**
 * @file test_theme_importer_and_prefs_rollback.cpp
 * @brief Hardening tests for ThemeImporter adversarial inputs, active-imported-theme deletion
 *        fallback, and PreferencesDialog Cancel vs Apply rollback on DebuggerSettingsPage and
 *        ToolbarSettingsPage.
 */

#include "core/editor/SnippetRegistry.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeImporter.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/dialogs/preferences/AppearanceSettingsPage.hpp"
#include "ui/dialogs/preferences/DebuggerSettingsPage.hpp"
#include "ui/dialogs/preferences/DocksPanelsSettingsPage.hpp"
#include "ui/dialogs/preferences/EditingBehaviorPages.hpp"
#include "ui/dialogs/preferences/HpcSettingsPages.hpp"
#include "ui/dialogs/preferences/PreferencesDialog.hpp"
#include "ui/dialogs/preferences/SnippetSettingsPage.hpp"
#include "ui/dialogs/preferences/ToolbarSettingsPage.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QScopeGuard>
#include <QSpinBox>
#include <QStandardPaths>
#include <QStyle>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QtTest/QtTest>

namespace {

using gridlock::core::ConfigManager;
using gridlock::core::DebuggerSettings;
using gridlock::core::managers::ThemeImporter;
using gridlock::core::managers::ThemeManager;
using gridlock::ui::AppearanceSettingsPage;
using gridlock::ui::DebuggerSettingsPage;
using gridlock::ui::PreferencesDialog;
using gridlock::ui::ToolbarSettingsPage;

struct ScopedIsolatedConfig {
  QTemporaryDir cfgDir;
  QTemporaryDir wsDir;
  QByteArray prevEnv;
  QString prevWs;

  ScopedIsolatedConfig()
      : prevEnv(qgetenv("GRIDLOCK_TEST_CONFIG_DIR")),
        prevWs(ConfigManager::instance().workspacePath()) {
    QStandardPaths::setTestModeEnabled(true);
    if (cfgDir.isValid()) {
      qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    }
    if (wsDir.isValid()) {
      ConfigManager::instance().setWorkspace(wsDir.path());
    }
    ThemeImporter::invalidateCache();
    ThemeManager::instance().clearInMemoryStyleCache();
  }

  ~ScopedIsolatedConfig() {
    ConfigManager::instance().setWorkspace(prevWs);
    if (prevEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
    ThemeImporter::invalidateCache();
    ThemeManager::instance().clearInMemoryStyleCache();
    ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
  }
};

class TestThemeImporterAndPrefsRollback : public QObject {
  Q_OBJECT

 private slots:
  void testThemeImporterAdversarialInputs() {
    ScopedIsolatedConfig env;
    QVERIFY(env.cfgDir.isValid() && env.wsDir.isValid());

    auto writeBytes = [](const QString& path, const QByteArray& bytes) {
      QFile f(path);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      QCOMPARE(f.write(bytes), bytes.size());
    };

    // 1. Unbalanced Emacs parentheses and unclosed strings must fail quickly without hanging.
    QString unbalancedEmacs = QStringLiteral("(deftheme broken-parens \"x\")\n(custom-theme-set-faces 'broken-parens\n");
    for (int i = 0; i < 400; ++i) {
      unbalancedEmacs.append(QStringLiteral(" `(face-%1 ((t (:foreground \"#112233\"\n").arg(i));
    }
    QElapsedTimer timer;
    timer.start();
    const auto unbalRes = ThemeImporter::parseEmacsTheme(unbalancedEmacs, QStringLiteral("broken"));
    QVERIFY(!unbalRes.ok);
    QVERIFY(!unbalRes.error.isEmpty());
    QVERIFY2(timer.elapsed() < 2000, "Unbalanced Emacs input must not trigger quadratic stall");

    // Unclosed string inside Emacs face spec must also fail cleanly.
    const auto unclosedStrRes = ThemeImporter::parseEmacsTheme(
        QStringLiteral("(custom-theme-set-faces 's `(default ((t (:foreground \"#ffffff :background \"#000000))))"),
        QStringLiteral("unclosed"));
    QVERIFY(!unclosedStrRes.ok);

    // 2. Deeply nested Emacs (let ...) forms (200 levels) must parse safely without stack overflow.
    QString deepLet = QStringLiteral("(deftheme deep-let)\n");
    for (int i = 0; i < 200; ++i) {
      deepLet.append(QStringLiteral("(let ((v%1 \"#102030\"))\n").arg(i));
    }
    deepLet.append(QStringLiteral(
        "(custom-theme-set-faces 'deep-let\n"
        " `(default ((t (:background v0 :foreground \"#e6edf3\")))))\n"));
    deepLet.append(QString(200, QLatin1Char(')')));
    const auto deepRes = ThemeImporter::parseEmacsTheme(deepLet, QStringLiteral("deep"));
    QVERIFY2(deepRes.ok, qPrintable(deepRes.error));
    QCOMPARE(deepRes.theme.swatches.value(0), QStringLiteral("#102030"));

    // 3. Invalid hex codes across Base16 YAML, Vim, and Emacs must be rejected cleanly.
    const auto badBase16 = ThemeImporter::parseBase16Yaml(
        QStringLiteral("scheme: \"Bad Hex\"\nbase00: \"#zzzzzz\"\nbase05: \"rgb(1,2,3)\"\nbase0D: \"#12\"\n"),
        QStringLiteral("bad_b16"));
    QVERIFY(!badBase16.ok);
    QVERIFY(!badBase16.warnings.isEmpty());

    const auto badVim = ThemeImporter::parseVimColorScheme(
        QStringLiteral("hi Normal guibg=#gggggg guifg=notacolor\nhi Keyword guifg=NONE guibg=bg\n"),
        QStringLiteral("bad_vim"));
    QVERIFY(!badVim.ok);

    const auto badEmacs = ThemeImporter::parseEmacsTheme(
        QStringLiteral("(custom-theme-set-faces 'bad `(default ((t (:foreground \"#12345g\" :background nil)))))"),
        QStringLiteral("bad_el"));
    QVERIFY(!badEmacs.ok);

    // 4. Binary junk (ELF magic + NUL bytes + high bytes) across all supported extensions.
    QByteArray binaryJunk("\x7F""ELF\x02\x01\x01\x00\x00\x00\x00\x00\xFF\xFE\xFD\x80\x00", 17);
    binaryJunk.append(QByteArray(512, '\x00'));
    for (const QString& ext : {QStringLiteral("vim"), QStringLiteral("el"),
                               QStringLiteral("yaml"), QStringLiteral("bin")}) {
      const QString junkPath = env.wsDir.filePath(QStringLiteral("junk.") + ext);
      writeBytes(junkPath, binaryJunk);
      const auto junkRes = ThemeImporter::importFromFile(junkPath);
      QVERIFY2(!junkRes.ok, qPrintable(QStringLiteral("Binary junk .%1 should fail").arg(ext)));
      QVERIFY(!junkRes.error.isEmpty());
    }

    // 5. Huge file (> 5 MiB, exceeding the 4 MiB read cap in importFromFile) must stay bounded and fail cleanly.
    const QString hugePath = env.wsDir.filePath(QStringLiteral("huge_scheme.vim"));
    QByteArray hugePayload;
    hugePayload.reserve(5 * 1024 * 1024 + 256);
    const QByteArray commentLine("\" padding line with no highlight rules whatsoever 0123456789abcdef\n");
    while (hugePayload.size() < 5 * 1024 * 1024) {
      hugePayload.append(commentLine);
    }
    // Valid highlight placed past the 4 MiB cap must NOT be read.
    hugePayload.append("hi Normal guibg=#111318 guifg=#e0e6f0\n");
    writeBytes(hugePath, hugePayload);

    timer.restart();
    const auto hugeRes = ThemeImporter::importFromFile(hugePath);
    QVERIFY(!hugeRes.ok);
    QVERIFY2(timer.elapsed() < 3000, "Huge file import must remain bounded by 4 MiB safety cap");

    // Confirm zero invalid themes were persisted to disk.
    ThemeImporter::invalidateCache();
    QVERIFY(ThemeImporter::loadGlobalThemes().isEmpty());
  }

  void testDeleteActiveImportedThemeFallsBackToBuiltin() {
    ScopedIsolatedConfig env;
    QVERIFY(env.cfgDir.isValid() && env.wsDir.isValid());

    const QString yamlPath = env.wsDir.filePath(QStringLiteral("nebula_custom.yaml"));
    {
      QFile f(yamlPath);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write(
          "scheme: \"Nebula Custom\"\n"
          "base00: \"#12161f\"\n"
          "base01: \"#1b2230\"\n"
          "base02: \"#2b3549\"\n"
          "base05: \"#dbe4f3\"\n"
          "base0D: \"#63a4ff\"\n");
    }

    // Path 1: Activate imported theme, add custom swatch override, then delete via AppearanceSettingsPage.
    const auto imp1 = ThemeImporter::importFromFile(yamlPath);
    QVERIFY2(imp1.ok, qPrintable(imp1.error));
    QCOMPARE(imp1.theme.id, QStringLiteral("imported_nebula_custom"));

    auto& tm = ThemeManager::instance();
    tm.applyTheme(imp1.theme.id, true);
    QCOMPARE(tm.activeThemeId(), imp1.theme.id);
    QCOMPARE(ThemeManager::activePalette().canvasHex, QStringLiteral("#12161f"));

    ConfigManager::instance().setCustomThemeSwatchOverrides(
        imp1.theme.id, {QStringLiteral("#10141c"), QString(), QString(), QString(), QString()});

    AppearanceSettingsPage page;
    QCOMPARE(page.selectedTheme(), imp1.theme.id);
    QVERIFY(page.removeThemeButton() && page.removeThemeButton()->isEnabled());
    QVERIFY(page.removeSelectedImportedTheme());

    QCOMPARE(tm.activeThemeId(), QStringLiteral("gridlock_slate"));
    QCOMPARE(page.selectedTheme(), QStringLiteral("gridlock_slate"));
    QVERIFY(!page.removeThemeButton()->isEnabled());
    QVERIFY(!QFileInfo::exists(imp1.savedPath));
    QVERIFY(!ConfigManager::instance().hasCustomThemeSwatchOverrides(imp1.theme.id));
    QVERIFY(!tm.availableThemeIds().contains(imp1.theme.id));

    // Path 2: Re-import, activate, then remove the file externally while active; ThemeManager must degrade cleanly.
    const auto imp2 = ThemeImporter::importFromFile(yamlPath);
    QVERIFY2(imp2.ok, qPrintable(imp2.error));
    tm.applyTheme(imp2.theme.id, true);
    QCOMPARE(tm.activeThemeId(), imp2.theme.id);
    QVERIFY(ThemeImporter::removeGlobalTheme(imp2.theme.id));

    QCOMPARE(ThemeManager::themeDisplayName(imp2.theme.id), QStringLiteral("GridLock Slate"));
    const auto fallbackPal = ThemeManager::paletteForTheme(imp2.theme.id);
    QCOMPARE(fallbackPal.canvasHex, ThemeManager::paletteForTheme(QStringLiteral("gridlock_slate")).canvasHex);
    tm.applyTheme(imp2.theme.id, false);
    QCOMPARE(ThemeManager::activePalette().canvasHex,
             ThemeManager::paletteForTheme(QStringLiteral("gridlock_slate")).canvasHex);
  }

  void testDebuggerSettingsPageCancelVsApplyRollback() {
    ScopedIsolatedConfig env;
    QVERIFY(env.cfgDir.isValid() && env.wsDir.isValid());

    auto& cfg = ConfigManager::instance();
    cfg.setDebuggerEngine(QStringLiteral("gdb"));
    cfg.setDefaultDisassemblyMode(QStringLiteral("cfg"));
    cfg.setShowDecompilerWithSource(true);
    cfg.setGlobalClangdPath(QStringLiteral("/usr/bin/clangd"));
    cfg.setGlobalDapAdapterPath(QStringLiteral("/usr/bin/lldb-dap"));

    DebuggerSettings baseDs;
    baseDs.gdbPath = QStringLiteral("/usr/bin/gdb");
    baseDs.mpiExecutable = QStringLiteral("mpirun");
    baseDs.mpiLauncherFamily = QStringLiteral("openmpi");
    baseDs.mpiArgs = QStringLiteral("--oversubscribe");
    baseDs.defaultRanks = 4;
    baseDs.trapFpe = false;
    baseDs.loadUserGdbInit = false;
    baseDs.mcpSseEnabled = false;
    baseDs.mcpSsePort = 7331;
    baseDs.mcpAllowWriteTools = false;
    baseDs.sourceSubstitutions = {{QStringLiteral("/build/orig"), QStringLiteral("/src/orig")}};
    cfg.saveDebuggerSettings(baseDs);

    auto mutateDebuggerPage = [](DebuggerSettingsPage* page) {
      QVERIFY(page != nullptr);
      auto* engineCombo = page->findChild<QComboBox*>(QStringLiteral("debuggerEngineCombo"));
      auto* disasmCombo = page->findChild<QComboBox*>(QStringLiteral("defaultDisassemblyModeCombo"));
      auto* clangdEdit = page->findChild<QLineEdit*>(QStringLiteral("debuggerClangdPathEdit"));
      auto* mpiFamCombo = page->findChild<QComboBox*>(QStringLiteral("mpiLauncherFamilyCombo"));
      auto* rankSpin = page->findChild<QSpinBox*>(QStringLiteral("defaultRanksSpin"));
      auto* gdbInitChk = page->findChild<QCheckBox*>(QStringLiteral("loadUserGdbInitCheck"));
      auto* decompChk = page->findChild<QCheckBox*>(QStringLiteral("showDecompilerWithSourceCheck"));
      auto* mcpChk = page->findChild<QCheckBox*>(QStringLiteral("mcpSseEnabledCheck"));
      auto* mcpPort = page->findChild<QSpinBox*>(QStringLiteral("mcpSsePortSpin"));
      auto* mcpWriteChk = page->findChild<QCheckBox*>(QStringLiteral("mcpAllowWriteCheck"));
      auto* mapTable = page->findChild<QTableWidget*>(QStringLiteral("sourcePathMapTable"));
      QVERIFY(engineCombo && disasmCombo && clangdEdit && mpiFamCombo && rankSpin &&
              gdbInitChk && decompChk && mcpChk && mcpPort && mcpWriteChk && mapTable);

      engineCombo->setCurrentIndex(engineCombo->findData(QStringLiteral("rocgdb")));
      disasmCombo->setCurrentIndex(disasmCombo->findData(QStringLiteral("linear")));
      clangdEdit->setText(QStringLiteral("/opt/llvm/bin/clangd"));
      mpiFamCombo->setCurrentIndex(mpiFamCombo->findData(QStringLiteral("mpich")));
      rankSpin->setValue(16);
      gdbInitChk->setChecked(true);
      decompChk->setChecked(false);
      mcpChk->setChecked(true);
      mcpPort->setValue(8442);
      mcpWriteChk->setChecked(true);

      for (QLineEdit* ed : page->findChildren<QLineEdit*>()) {
        if (ed->placeholderText() == QStringLiteral("mpiexec")) {
          ed->setText(QStringLiteral("/opt/mpich/bin/mpiexec"));
        } else if (ed->placeholderText().contains(QStringLiteral("--oversubscribe"))) {
          ed->setText(QStringLiteral("--bind-to core"));
        } else if (ed->placeholderText() == QStringLiteral("rocgdb") ||
                   ed->placeholderText() == QStringLiteral("gdb")) {
          ed->setText(QStringLiteral("/opt/rocm/bin/rocgdb"));
        }
      }
      for (QCheckBox* chk : page->findChildren<QCheckBox*>()) {
        if (chk->text().contains(QStringLiteral("Trap FPE"))) {
          chk->setChecked(true);
        }
      }

      const int newRow = mapTable->rowCount();
      mapTable->insertRow(newRow);
      mapTable->setItem(newRow, 0, new QTableWidgetItem(QStringLiteral("/spack/stage")));
      mapTable->setItem(newRow, 1, new QTableWidgetItem(QStringLiteral("/home/dev/src")));
    };

    // 1. Cancel (reject) must leave ConfigManager completely unchanged.
    {
      PreferencesDialog dlg(nullptr, /*lazyPages=*/false, /*initialPage=*/4);
      auto* page = dlg.findChild<DebuggerSettingsPage*>();
      mutateDebuggerPage(page);
      QCOMPARE(page->defaultRanks(), 16);
      QCOMPARE(page->sourceSubstitutions().size(), size_t{2});

      dlg.reject();
      QApplication::processEvents();
    }

    const DebuggerSettings afterCancel = cfg.debuggerSettings();
    QCOMPARE(cfg.debuggerEngine(), QStringLiteral("gdb"));
    QCOMPARE(cfg.defaultDisassemblyMode(), QStringLiteral("cfg"));
    QCOMPARE(cfg.showDecompilerWithSource(), true);
    QCOMPARE(cfg.globalClangdPath(), QStringLiteral("/usr/bin/clangd"));
    QCOMPARE(afterCancel.gdbPath, QStringLiteral("/usr/bin/gdb"));
    QCOMPARE(afterCancel.mpiExecutable, QStringLiteral("mpirun"));
    QCOMPARE(afterCancel.mpiLauncherFamily, QStringLiteral("openmpi"));
    QCOMPARE(afterCancel.mpiArgs, QStringLiteral("--oversubscribe"));
    QCOMPARE(afterCancel.defaultRanks, 4);
    QCOMPARE(afterCancel.trapFpe, false);
    QCOMPARE(afterCancel.loadUserGdbInit, false);
    QCOMPARE(afterCancel.mcpSseEnabled, false);
    QCOMPARE(afterCancel.mcpSsePort, 7331);
    QCOMPARE(afterCancel.mcpAllowWriteTools, false);
    QCOMPARE(afterCancel.sourceSubstitutions.size(), size_t{1});

    // 2. Re-open, verify baseline reloaded, mutate again, then Apply -> all changes persist.
    {
      PreferencesDialog dlg(nullptr, /*lazyPages=*/false, /*initialPage=*/4);
      auto* page = dlg.findChild<DebuggerSettingsPage*>();
      QVERIFY(page != nullptr);
      QCOMPARE(page->defaultRanks(), 4);
      QCOMPARE(page->gdbPath(), QStringLiteral("/usr/bin/gdb"));
      mutateDebuggerPage(page);

      dlg.apply();
      QApplication::processEvents();
    }

    const DebuggerSettings afterApply = cfg.debuggerSettings();
    QCOMPARE(cfg.debuggerEngine(), QStringLiteral("rocgdb"));
    QCOMPARE(cfg.defaultDisassemblyMode(), QStringLiteral("linear"));
    QCOMPARE(cfg.showDecompilerWithSource(), false);
    QCOMPARE(cfg.globalClangdPath(), QStringLiteral("/opt/llvm/bin/clangd"));
    QCOMPARE(afterApply.gdbPath, QStringLiteral("/opt/rocm/bin/rocgdb"));
    QCOMPARE(afterApply.mpiExecutable, QStringLiteral("/opt/mpich/bin/mpiexec"));
    QCOMPARE(afterApply.mpiLauncherFamily, QStringLiteral("mpich"));
    QCOMPARE(afterApply.mpiArgs, QStringLiteral("--bind-to core"));
    QCOMPARE(afterApply.defaultRanks, 16);
    QCOMPARE(afterApply.trapFpe, true);
    QCOMPARE(afterApply.loadUserGdbInit, true);
    QCOMPARE(afterApply.mcpSseEnabled, true);
    QCOMPARE(afterApply.mcpSsePort, 8442);
    QCOMPARE(afterApply.mcpAllowWriteTools, true);
    QCOMPARE(afterApply.sourceSubstitutions.size(), size_t{2});
    QCOMPARE(afterApply.sourceSubstitutions[1].first, QStringLiteral("/spack/stage"));
    QCOMPARE(afterApply.sourceSubstitutions[1].second, QStringLiteral("/home/dev/src"));
  }

  void testToolbarSettingsPageCancelVsApplyRollback() {
    ScopedIsolatedConfig env;
    QVERIFY(env.cfgDir.isValid() && env.wsDir.isValid());

    auto& cfg = ConfigManager::instance();
    const QStringList baselineLayout = {
        QStringLiteral("target_selector"),
        QStringLiteral("build"),
        QStringLiteral("run"),
        QStringLiteral("continue"),
    };
    cfg.setToolbarLayout(baselineLayout);
    cfg.setShowExecutionButtonLabels(false);
    cfg.setExecutionButtonSize(QStringLiteral("standard"));

    // 1. Cancel must revert live-previewed Execution & Stepping controls and leave toolbarLayout untouched.
    {
      PreferencesDialog dlg(nullptr, /*lazyPages=*/false, /*initialPage=*/9);
      auto* page = dlg.findChild<ToolbarSettingsPage*>();
      QVERIFY(page != nullptr);
      auto* labelsChk = page->findChild<QCheckBox*>(QStringLiteral("execToolbarShowLabelsCheck"));
      auto* sizeCombo = page->findChild<QComboBox*>(QStringLiteral("execToolbarButtonSizeCombo"));
      auto* addSepBtn = page->findChild<QPushButton*>(QStringLiteral("toolbarAddSeparatorBtn"));
      auto* removeBtn = page->findChild<QPushButton*>(QStringLiteral("toolbarRemoveItemBtn"));
      QVERIFY(labelsChk && sizeCombo && addSepBtn && removeBtn);

      // Mutate live-preview controls and verify preview took effect immediately in ConfigManager.
      labelsChk->setChecked(true);
      sizeCombo->setCurrentIndex(sizeCombo->findData(QStringLiteral("large")));
      QCOMPARE(cfg.showExecutionButtonLabels(), true);
      QCOMPARE(cfg.executionButtonSize(), QStringLiteral("large"));

      // Mutate staged layout list (remove an item and insert a separator).
      page->layoutListWidget()->setCurrentRow(1);
      removeBtn->click();
      addSepBtn->click();
      QVERIFY(page->pendingToolbarLayout() != baselineLayout);

      // Cancel dialog -> live preview must roll back and layout must stay at baseline.
      dlg.reject();
      QApplication::processEvents();
    }

    QCOMPARE(cfg.showExecutionButtonLabels(), false);
    QCOMPARE(cfg.executionButtonSize(), QStringLiteral("standard"));
    QCOMPARE(cfg.toolbarLayout(), baselineLayout);

    // 2. Apply must commit both staged toolbar layout and Execution & Stepping settings.
    QStringList appliedLayout;
    {
      PreferencesDialog dlg(nullptr, /*lazyPages=*/false, /*initialPage=*/9);
      auto* page = dlg.findChild<ToolbarSettingsPage*>();
      QVERIFY(page != nullptr);
      auto* labelsChk = page->findChild<QCheckBox*>(QStringLiteral("execToolbarShowLabelsCheck"));
      auto* sizeCombo = page->findChild<QComboBox*>(QStringLiteral("execToolbarButtonSizeCombo"));
      auto* addSpacerBtn = page->findChild<QPushButton*>(QStringLiteral("toolbarAddSpacerBtn"));
      QVERIFY(labelsChk && sizeCombo && addSpacerBtn);

      labelsChk->setChecked(true);
      sizeCombo->setCurrentIndex(sizeCombo->findData(QStringLiteral("compact")));
      page->layoutListWidget()->setCurrentRow(0);
      addSpacerBtn->click();
      appliedLayout = page->pendingToolbarLayout();
      QVERIFY(appliedLayout.contains(QStringLiteral("spacer")));

      dlg.apply();
      QApplication::processEvents();
      // Subsequent reject after Apply must NOT roll back already-applied values.
      dlg.reject();
      QApplication::processEvents();
    }

    QCOMPARE(cfg.showExecutionButtonLabels(), true);
    QCOMPARE(cfg.executionButtonSize(), QStringLiteral("compact"));
    QCOMPARE(cfg.toolbarLayout(), appliedLayout);
  }

  void testEditingEdgeShadowLspMinCharsRollbackAndCompactSidebar() {
    ScopedIsolatedConfig env;
    QVERIFY(env.cfgDir.isValid() && env.wsDir.isValid());

    auto& cfg = ConfigManager::instance();
    cfg.setShowEdgeColumn(true);
    cfg.setEdgeColumn(80);
    cfg.setShowEdgeColumn(true);
    cfg.setEdgeColumnLineColor(QString());
    cfg.setLspCompletionMinChars(3);

    // 1. Cancel rollback + control enablement + compact sidebar width check.
    {
      PreferencesDialog dlg(nullptr, /*lazyPages=*/false, /*initialPage=*/1);
      dlg.show();
      QApplication::processEvents();

      auto* catTree = dlg.categoryTree();
      QVERIFY(catTree != nullptr);
      QVERIFY(catTree->minimumWidth() < catTree->maximumWidth());
      QFont boldSide = catTree->font();
      boldSide.setWeight(QFont::DemiBold);
      const QFontMetrics boldFm(boldSide);
      const int hpcTextW = boldFm.horizontalAdvance(QStringLiteral("HPC Integration"));
      const int neededContentW = catTree->indentation() + catTree->iconSize().width() + hpcTextW + 16;
      QVERIFY2(catTree->viewport()->width() >= neededContentW,
               qPrintable(QStringLiteral("Sidebar viewport (%1px) clipped 'HPC Integration' (needs >= %2px)")
                              .arg(catTree->viewport()->width()).arg(neededContentW)));
      const int scrollAndFramePad =
          catTree->style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, catTree) + catTree->frameWidth() * 2 + 16;
      QVERIFY2(catTree->width() <= neededContentW + scrollAndFramePad,
               qPrintable(QStringLiteral("Sidebar (%1px) still has excessive right dead space (needed ~%2px, pad=%3px)")
                              .arg(catTree->width()).arg(neededContentW).arg(scrollAndFramePad)));

      auto* page = dlg.editingPage();
      QVERIFY(page != nullptr);
      QVERIFY(page->findChild<QCheckBox*>(QStringLiteral("showEdgeColumnShadowCheck")) == nullptr);
      auto* wordWrapChk = page->findChild<QCheckBox*>(QStringLiteral("wordWrapCheck"));
      QVERIFY(wordWrapChk != nullptr);
      QVERIFY(wordWrapChk->isEnabled());
      QVERIFY(wordWrapChk->toolTip().contains(QStringLiteral("Wrap long lines"), Qt::CaseInsensitive));
      auto* edgeChk = page->findChild<QCheckBox*>(QStringLiteral("showEdgeColumnCheck"));
      auto* colorBtn = page->findChild<QToolButton*>(QStringLiteral("edgeColumnLineColorBtn"));
      auto* resetBtn = page->findChild<QPushButton*>(QStringLiteral("edgeColumnLineResetBtn"));
      auto* minCharsSpin = page->findChild<QSpinBox*>(QStringLiteral("lspCompletionMinCharsSpin"));
      QVERIFY(edgeChk && colorBtn && resetBtn && minCharsSpin);

      QCOMPARE(edgeChk->isChecked(), true);
      QCOMPARE(colorBtn->isEnabled(), true);
      QCOMPARE(resetBtn->isEnabled(), false);
      QCOMPARE(minCharsSpin->value(), 3);

      edgeChk->setChecked(false);
      QCOMPARE(colorBtn->isEnabled(), false);
      edgeChk->setChecked(true);
      QCOMPARE(colorBtn->isEnabled(), true);
      page->setEdgeColumnLineColor(QStringLiteral("#30445566"));
      QCOMPARE(resetBtn->isEnabled(), true);
      minCharsSpin->setValue(6);

      dlg.reject();
      QApplication::processEvents();
    }

    QCOMPARE(cfg.showEdgeColumn(), true);
    QCOMPARE(cfg.edgeColumnLineColor(), QString());
    QCOMPARE(cfg.lspCompletionMinChars(), 3);

    // 2. Apply commits edge column toggle, custom line color, and LSP min chars.
    {
      PreferencesDialog dlg(nullptr, /*lazyPages=*/false, /*initialPage=*/1);
      auto* page = dlg.editingPage();
      QVERIFY(page != nullptr);
      auto* edgeChk = page->findChild<QCheckBox*>(QStringLiteral("showEdgeColumnCheck"));
      auto* minCharsSpin = page->findChild<QSpinBox*>(QStringLiteral("lspCompletionMinCharsSpin"));
      QVERIFY(edgeChk && minCharsSpin);
      edgeChk->setChecked(false);
      page->setEdgeColumnLineColor(QStringLiteral("#30445566"));
      minCharsSpin->setValue(5);

      dlg.apply();
      QApplication::processEvents();
    }

    QCOMPARE(cfg.showEdgeColumn(), false);
    QCOMPARE(cfg.edgeColumnLineColor(), QStringLiteral("#30445566"));
    QCOMPARE(cfg.lspCompletionMinChars(), 5);
  }

  void testAcceptAndApplyValidatesHpcPortBeforeCommit() {
    ScopedIsolatedConfig env;
    QVERIFY(env.cfgDir.isValid() && env.wsDir.isValid());

    auto& cfg = ConfigManager::instance();
    cfg.setLspCompletionMinChars(3);
    auto ps = cfg.projectSettings();
    ps.mpiRanks = 600;
    cfg.saveProjectSettings(ps);

    PreferencesDialog dlg(nullptr, /*lazyPages=*/false, /*initialPage=*/1);
    auto* editPage = dlg.editingPage();
    auto* hpcPage = dlg.findChild<gridlock::ui::HpcSettingsPage*>();
    QVERIFY(editPage != nullptr && hpcPage != nullptr);

    auto* minCharsSpin = editPage->findChild<QSpinBox*>(QStringLiteral("lspCompletionMinCharsSpin"));
    auto* basePortSpin = hpcPage->findChild<QSpinBox*>(QStringLiteral("baseGdbserverPortSpin"));
    QVERIFY(minCharsSpin != nullptr && basePortSpin != nullptr);

    // Mutate editing page AND set an out-of-range HPC base port (basePort + ranks > 65535).
    minCharsSpin->setValue(7);
    basePortSpin->setValue(65000);

    QSignalSpy prefsSpy(&dlg, &PreferencesDialog::preferencesChanged);
    dlg.acceptAndApply();
    QApplication::processEvents();

    // Validation failure must keep dialog unaccepted and leave other pages uncommitted.
    QCOMPARE(dlg.result(), static_cast<int>(QDialog::Rejected));
    QCOMPARE(prefsSpy.count(), 0);
    QCOMPARE(cfg.lspCompletionMinChars(), 3);
    QVERIFY(!hpcPage->portValidationText().isEmpty());
  }

  void testDocksPanelsAndSnippetPagesCancelRollback() {
    ScopedIsolatedConfig env;
    QVERIFY(env.cfgDir.isValid() && env.wsDir.isValid());

    auto& cfg = ConfigManager::instance();
    const auto initialProfiles = cfg.layoutProfiles();
    QVERIFY(!initialProfiles.isEmpty());
    const QString customId = cfg.addLayoutProfile(
        QStringLiteral("RollbackProfile"), QString(), {QStringLiteral("Variables")});
    QVERIFY(!customId.isEmpty());
    cfg.setActiveLayoutProfile(customId);

    // Seed one global snippet so SnippetSettingsPage table has an enabled checkbox row.
    gridlock::core::editor::SnippetRegistry::instance().reloadAndWatch(env.wsDir.path());
    const auto beforeSnippets = gridlock::core::editor::SnippetRegistry::allResolvedSnippets();
    QVERIFY(!beforeSnippets.isEmpty());
    const bool origFirstEnabled = beforeSnippets.first().enabled;

    {
      PreferencesDialog dlg(nullptr, /*lazyPages=*/false, /*initialPage=*/0);
      auto* docksPage = dlg.findChild<gridlock::ui::DocksPanelsSettingsPage*>();
      auto* snippetPage = dlg.findChild<gridlock::ui::SnippetSettingsPage*>();
      QVERIFY(docksPage != nullptr && snippetPage != nullptr);

      // Stage a deletion of the custom profile on DocksPanelsSettingsPage, then Cancel.
      if (auto* delBtn = docksPage->findChild<QPushButton*>(QStringLiteral("deleteLayoutProfileBtn"))) {
        if (delBtn->isEnabled()) delBtn->click();
      }
      // Stage toggling the first snippet enabled checkbox, then Cancel.
      auto* snipTable = snippetPage->findChild<QTableWidget*>(QStringLiteral("installedSnippetsTable"));
      QVERIFY(snipTable != nullptr && snipTable->rowCount() > 0);
      QTableWidgetItem* chkItem = snipTable->item(0, 0);
      QVERIFY(chkItem != nullptr);
      chkItem->setCheckState(origFirstEnabled ? Qt::Unchecked : Qt::Checked);

      dlg.reject();
      QApplication::processEvents();
    }

    // Both ConfigManager layout profiles and SnippetRegistry must be untouched after Cancel.
    bool stillHasCustom = false;
    for (const auto& p : cfg.layoutProfiles()) {
      if (p.id == customId) stillHasCustom = true;
    }
    QVERIFY(stillHasCustom);

    gridlock::core::editor::SnippetRegistry::instance().reloadAndWatch(env.wsDir.path());
    const auto afterSnippets = gridlock::core::editor::SnippetRegistry::allResolvedSnippets();
    QVERIFY(!afterSnippets.isEmpty());
    QCOMPARE(afterSnippets.first().enabled, origFirstEnabled);
  }

  void testTreeSitterPreferencesStagingRollbackAndApply() {
    ScopedIsolatedConfig env;
    QVERIFY(env.cfgDir.isValid() && env.wsDir.isValid());
    auto& cfg = ConfigManager::instance();
    cfg.loadConfig();

    const auto initialTs = cfg.treeSitterConfig();
    QVERIFY(initialTs.enabled);
    QVERIFY(initialTs.preferLspSemantic);
    QCOMPARE(initialTs.onMissingGrammar, QStringLiteral("fallback"));

    // 1. Stage changes in EditingSettingsPage and click Cancel -> ConfigManager must remain untouched.
    {
      PreferencesDialog dlg(nullptr, /*lazyPages=*/false, /*initialPage=*/1);
      auto* edPage = dlg.editingPage();
      QVERIFY(edPage != nullptr);
      auto* tsEn = edPage->findChild<QCheckBox*>(QStringLiteral("tsEnabledCheck"));
      auto* tsPrefer = edPage->findChild<QCheckBox*>(QStringLiteral("tsPreferLspSemanticCheck"));
      auto* tsMissing = edPage->findChild<QComboBox*>(QStringLiteral("tsOnMissingGrammarCombo"));
      auto* tsTable = edPage->findChild<QTableWidget*>(QStringLiteral("tsLanguagesTable"));
      QVERIFY(tsEn && tsPrefer && tsMissing && tsTable);
      QVERIFY(!tsEn->accessibleName().isEmpty());
      QVERIFY(!tsTable->accessibleName().isEmpty());
      QVERIFY(tsTable->rowCount() >= 9);

      tsEn->setChecked(false);
      tsPrefer->setChecked(false);
      tsMissing->setCurrentIndex(tsMissing->findData(QStringLiteral("plain")));
      dlg.reject();
      QApplication::processEvents();
    }
    const auto afterCancel = cfg.treeSitterConfig();
    QVERIFY(afterCancel.enabled);
    QVERIFY(afterCancel.preferLspSemantic);
    QCOMPARE(afterCancel.onMissingGrammar, QStringLiteral("fallback"));

    // 2. Stage changes including per-language odin highlight=false, click OK -> persisted to config.toml.
    {
      PreferencesDialog dlg(nullptr, /*lazyPages=*/false, /*initialPage=*/1);
      auto* edPage = dlg.editingPage();
      QVERIFY(edPage != nullptr);
      auto* tsPrefer = edPage->findChild<QCheckBox*>(QStringLiteral("tsPreferLspSemanticCheck"));
      auto* tsMissing = edPage->findChild<QComboBox*>(QStringLiteral("tsOnMissingGrammarCombo"));
      auto* tsTable = edPage->findChild<QTableWidget*>(QStringLiteral("tsLanguagesTable"));
      QVERIFY(tsPrefer && tsMissing && tsTable);

      tsPrefer->setChecked(false);
      tsMissing->setCurrentIndex(tsMissing->findData(QStringLiteral("plain")));
      bool toggledOdin = false;
      for (int r = 0; r < tsTable->rowCount(); ++r) {
        if (tsTable->item(r, 0) && tsTable->item(r, 0)->text() == QLatin1String("odin")) {
          tsTable->item(r, 2)->setCheckState(Qt::Unchecked);
          toggledOdin = true;
          break;
        }
      }
      QVERIFY(toggledOdin);
      dlg.acceptAndApply();
      QApplication::processEvents();
    }

    cfg.loadConfig();
    const auto afterApply = cfg.treeSitterConfig();
    QVERIFY(!afterApply.preferLspSemantic);
    QCOMPARE(afterApply.onMissingGrammar, QStringLiteral("plain"));
    QVERIFY(afterApply.languageOverrides.contains(QStringLiteral("odin")));
    QVERIFY(!afterApply.effectiveHighlightEnabled(QStringLiteral("odin")));
    QVERIFY(afterApply.effectiveParsingEnabled(QStringLiteral("odin")));
  }
};

}  // namespace

QTEST_MAIN(TestThemeImporterAndPrefsRollback)
#include "test_theme_importer_and_prefs_rollback.moc"
