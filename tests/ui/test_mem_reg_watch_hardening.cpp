/**
 * @file test_mem_reg_watch_hardening.cpp
 * @brief Offscreen hardening tests for MemView & RegisterViewSimdTree (Row #42)
 *        and SymbolsDockWidget, VariablesDockWidget, & ExpressionEvaluatorWidget (Row #43).
 */

#include <QApplication>
#include <QComboBox>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QTreeView>
#include <QTreeWidget>
#include <QtTest/QtTest>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <limits>
#include <thread>
#include <vector>

#include "core/hpc/analysis/RegisterCatalog.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "core/models/VariableTreeModel.hpp"
#include "core/mpi/MpiLimits.hpp"
#include "ui/docks/SymbolsDockWidget.hpp"
#include "ui/docks/VariablesDockWidget.hpp"
#include "ui/views/memory/MemView.hpp"
#include "ui/views/memory/MemoryRankDiffCoordinator.hpp"
#include "ui/views/memory/RegisterView.hpp"
#include "ui/widgets/ExpressionEvaluatorWidget.hpp"

namespace {

QString hexFromFloatsLittleEndian(const std::vector<float>& vals) {
  QByteArray raw(static_cast<qsizetype>(vals.size() * sizeof(float)), '\0');
  for (size_t i = 0; i < vals.size(); ++i) {
    std::memcpy(raw.data() + static_cast<qsizetype>(i * sizeof(float)), &vals[i], sizeof(float));
  }
  QByteArray bigEndian(raw.size(), '\0');
  for (qsizetype i = 0; i < raw.size(); ++i) {
    bigEndian[i] = raw[raw.size() - 1 - i];
  }
  return QStringLiteral("0x") + QString::fromLatin1(bigEndian.toHex());
}

QTreeWidgetItem* findRegisterTreeItem(QTreeWidget* tree, const QString& regName) {
  if (!tree) return nullptr;
  for (int g = 0; g < tree->topLevelItemCount(); ++g) {
    QTreeWidgetItem* grp = tree->topLevelItem(g);
    for (int r = 0; r < grp->childCount(); ++r) {
      QTreeWidgetItem* item = grp->child(r);
      if (item && item->text(0).compare(regName, Qt::CaseInsensitive) == 0) return item;
    }
  }
  return nullptr;
}

}  // namespace

class TestMemRegWatchHardening : public QObject {
  Q_OBJECT

 private slots:
  void initTestCase() {
    QVERIFY(m_cfgDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", m_cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::s_configDirOverride().clear();
    gridlock::core::ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
  }

  void testMemViewPatchRevertAnd64BitWraparoundSafety() {
    using namespace gridlock::ui;

    MemView mem;
    mem.resize(640, 360);
    mem.show();
    QApplication::processEvents();

    // 1. Edit-byte patch and revertAllPatches round-trip on normal address range.
    const uint64_t baseAddr = 0x00404000ULL;
    const QByteArray baseline = QByteArray::fromHex("112233445566778899aabbccddeeff00");
    mem.setMemoryData(QStringLiteral("0x00404000"), baseline);
    QCOMPARE(mem.currentBaseAddress(), baseAddr);
    QCOMPARE(mem.patchedByteCount(), 0);
    QVERIFY(mem.renderedDumpHtml().contains(QStringLiteral("11")));
    QVERIFY(mem.renderedDumpHtml().contains(QStringLiteral("FF")));

    QSignalSpy patchSpy(&mem, &MemView::bytesPatched);
    QVERIFY(!mem.patchBytes(baseAddr, QByteArray{}));
    QCOMPARE(patchSpy.count(), 0);

    const QByteArray patch = QByteArray::fromHex("9090dead");
    QVERIFY(mem.patchBytes(baseAddr + 4ULL, patch));
    QCOMPARE(patchSpy.count(), 1);
    QCOMPARE(patchSpy.last().at(0).toULongLong(), baseAddr + 4ULL);
    QCOMPARE(patchSpy.last().at(1).toByteArray(), patch);
    QCOMPARE(mem.patchedByteCount(), 4);
    QVERIFY(mem.renderedDumpHtml().contains(QStringLiteral("DE")));
    QVERIFY(mem.renderedDumpHtml().contains(QStringLiteral("AD")));

    mem.revertAllPatches();
    QCOMPARE(mem.patchedByteCount(), 0);
    QVERIFY(mem.renderedDumpHtml().contains(QStringLiteral("55")));
    QVERIFY(mem.renderedDumpHtml().contains(QStringLiteral("66")));

    // 2. 64-bit address wraparound boundary safety near UINT64_MAX.
    const uint64_t nearMaxBase = (std::numeric_limits<uint64_t>::max)() - 15ULL;  // 0xfffffffffffffff0
    const QByteArray topBytes = QByteArray::fromHex("0102030405060708090a0b0c0d0e0f10");
    mem.setMemoryData(static_cast<qint64>(nearMaxBase), QString::fromLatin1(topBytes.toHex()));
    QCOMPARE(mem.currentBaseAddress(), nearMaxBase);
    const QString topHtml = mem.renderedDumpHtml();
    QVERIFY(topHtml.contains(QStringLiteral("0xfffffffffffffff0"), Qt::CaseInsensitive));
    QVERIFY(!topHtml.contains(QStringLiteral("0x0000000000000000")));

    // Patching [0xfffffffffffffff8 .. 0xffffffffffffffff] fits without wraparound and updates live HTML.
    patchSpy.clear();
    const QByteArray validTopPatch = QByteArray::fromHex("cafebabe12345678");
    QVERIFY(mem.patchBytes(nearMaxBase + 8ULL, validTopPatch));
    QCOMPARE(patchSpy.count(), 1);
    QCOMPARE(mem.patchedByteCount(), 8);
    QVERIFY(mem.renderedDumpHtml().contains(QStringLiteral("CA")));
    QVERIFY(mem.renderedDumpHtml().contains(QStringLiteral("78")));

    // Patching [0xfffffffffffffffc .. +8) would overflow uint64_t and MUST be rejected cleanly.
    QVERIFY(!mem.patchBytes(nearMaxBase + 12ULL, validTopPatch));
    QCOMPARE(patchSpy.count(), 1);
    QCOMPARE(mem.patchedByteCount(), 8);

    // Extra bytes beyond UINT64_MAX in setMemoryData must not wrap row addresses to 0x0.
    mem.revertAllPatches();
    const QByteArray oversizedTop(32, '\x5a');
    mem.setMemoryData(static_cast<qint64>(nearMaxBase), QString::fromLatin1(oversizedTop.toHex()));
    QVERIFY(!mem.renderedDumpHtml().contains(QStringLiteral("0x0000000000000000")));
  }

  void testRegisterViewSimdAvx512SveEditingAndInvalidHexRejection() {
    using namespace gridlock::ui;
    using namespace gridlock::core::hpc;

    // 1. AVX-512 zmm0 (64-byte, 16x f32) lane editing & invalid hex rejection.
    RegisterView rv;
    rv.resize(480, 620);

    std::vector<float> avxInit(16, 1.0f);
    avxInit[0] = 2.5f;
    avxInit[15] = 16.0f;
    const QString zmmHexInit = hexFromFloatsLittleEndian(avxInit);

    const QString x86Names = QStringLiteral("^done,register-names=[\"rax\",\"rip\",\"zmm0\",\"k1\"]");
    const QString x86Vals = QStringLiteral(
                                "^done,register-values=["
                                "{number=\"0\",value=\"0x0000000000000042\"},"
                                "{number=\"1\",value=\"0x0000000000401000\"},"
                                "{number=\"2\",value=\"%1\"},"
                                "{number=\"3\",value=\"0x00ff\"}]")
                                .arg(zmmHexInit);
    rv.updateFromMiPayloads(x86Names, x86Vals);
    QCOMPARE(rv.detectedArchitecture(), CpuArch::X86_64);

    QTreeWidgetItem* zmmItem = findRegisterTreeItem(rv.registerTree(), QStringLiteral("zmm0"));
    QVERIFY(zmmItem != nullptr);
    QCOMPARE(zmmItem->childCount(), 16);
    QVERIFY(zmmItem->child(0)->text(1).contains(QStringLiteral("2.5")));
    QVERIFY(zmmItem->child(15)->text(1).contains(QStringLiteral("16")));

    // Invalid hex/syntax edits MUST be rejected without emitting registerEditRequested or mutating state.
    QSignalSpy editSpy(&rv, &RegisterView::registerEditRequested);
    for (const QString& badHex : {QStringLiteral("0xZZZZ"), QStringLiteral("not_a_hex"),
                                  QStringLiteral("0x"), QStringLiteral("0x123;drop"),
                                  QStringLiteral("{bad_struct}"), QStringLiteral("   ")}) {
      QVERIFY2(!rv.setRegisterValue(QStringLiteral("zmm0"), badHex), qPrintable(badHex));
      QVERIFY2(!rv.setRegisterValue(QStringLiteral("rax"), badHex), qPrintable(badHex));
    }
    QCOMPARE(editSpy.count(), 0);

    // Inline flat-table edit with invalid hex must revert the cell cleanly.
    QTableWidget* flatTable = nullptr;
    for (QTableWidget* tbl : rv.findChildren<QTableWidget*>()) {
      if (tbl && tbl != rv.abiArgumentsTable()) {
        flatTable = tbl;
        break;
      }
    }
    QVERIFY(flatTable != nullptr);
    int raxRow = -1;
    for (int r = 0; r < flatTable->rowCount(); ++r) {
      if (flatTable->item(r, 0) && flatTable->item(r, 0)->text().compare(QStringLiteral("rax"), Qt::CaseInsensitive) == 0) {
        raxRow = r;
        break;
      }
    }
    QVERIFY(raxRow >= 0);
    flatTable->item(raxRow, 1)->setText(QStringLiteral("0xBADHEXZZ"));
    QCOMPARE(editSpy.count(), 0);
    QVERIFY(!flatTable->item(raxRow, 1)->text().contains(QStringLiteral("BADHEXZZ")));

    // Valid AVX-512 register edit emits registerEditRequested and updates decoded SIMD lanes in tree.
    std::vector<float> avxEdited = avxInit;
    avxEdited[0] = 42.25f;
    avxEdited[15] = -7.5f;
    const QString zmmHexEdited = hexFromFloatsLittleEndian(avxEdited);
    QVERIFY(rv.setRegisterValue(QStringLiteral("zmm0"), zmmHexEdited));
    QCOMPARE(editSpy.count(), 1);
    QCOMPARE(editSpy.last().at(1).toString(), QStringLiteral("zmm0"));
    QCOMPARE(editSpy.last().at(2).toString(), zmmHexEdited);

    zmmItem = findRegisterTreeItem(rv.registerTree(), QStringLiteral("zmm0"));
    QVERIFY(zmmItem != nullptr && zmmItem->childCount() == 16);
    QVERIFY2(zmmItem->child(0)->text(1).contains(QStringLiteral("42.25")),
             qPrintable(zmmItem->child(0)->text(1)));
    QVERIFY2(zmmItem->child(15)->text(1).contains(QStringLiteral("-7.5")),
             qPrintable(zmmItem->child(15)->text(1)));

    // 2. AArch64 SVE z0 (32-byte, 8x f32) lane decoding & editing in RegisterViewSimdTree.
    RegisterView sveView;
    std::vector<float> sveInit(8, 0.5f);
    sveInit[0] = 3.5f;
    sveInit[7] = 12.25f;
    const QString sveHexInit = hexFromFloatsLittleEndian(sveInit);
    const QString armNames = QStringLiteral("^done,register-names=[\"x0\",\"sp\",\"pc\",\"z0\",\"fpcr\"]");
    const QString armVals = QStringLiteral(
                                "^done,register-values=["
                                "{number=\"0\",value=\"0x0000000000000001\"},"
                                "{number=\"1\",value=\"0x0000fffff0001000\"},"
                                "{number=\"2\",value=\"0x0000000000402000\"},"
                                "{number=\"3\",value=\"%1\"},"
                                "{number=\"4\",value=\"0x00000000\"}]")
                                .arg(sveHexInit);
    sveView.updateFromMiPayloads(armNames, armVals);
    QCOMPARE(sveView.detectedArchitecture(), CpuArch::AArch64);

    QTreeWidgetItem* z0Item = findRegisterTreeItem(sveView.registerTree(), QStringLiteral("z0"));
    QVERIFY(z0Item != nullptr);
    QCOMPARE(z0Item->childCount(), 8);
    QVERIFY(z0Item->child(0)->text(1).contains(QStringLiteral("3.5")));
    QVERIFY(z0Item->child(7)->text(1).contains(QStringLiteral("12.25")));

    QSignalSpy sveEditSpy(&sveView, &RegisterView::registerEditRequested);
    QVERIFY(!sveView.setRegisterValue(QStringLiteral("z0"), QStringLiteral("0xGGGG")));
    QCOMPARE(sveEditSpy.count(), 0);

    std::vector<float> sveEdited = sveInit;
    sveEdited[7] = 99.5f;
    const QString sveHexEdited = hexFromFloatsLittleEndian(sveEdited);
    QVERIFY(sveView.setRegisterValue(QStringLiteral("z0"), sveHexEdited));
    QCOMPARE(sveEditSpy.count(), 1);
    z0Item = findRegisterTreeItem(sveView.registerTree(), QStringLiteral("z0"));
    QVERIFY(z0Item != nullptr && z0Item->childCount() == 8);
    QVERIFY2(z0Item->child(7)->text(1).contains(QStringLiteral("99.5")),
             qPrintable(z0Item->child(7)->text(1)));
  }

  void testLightModeWatchVariablesSymbolsAndDeepStructStress() {
    auto& tm = gridlock::core::ThemeManager::instance();
    const QString savedTheme = tm.activeThemeId();
    const auto restoreTheme = qScopeGuard([&]() { tm.applyTheme(savedTheme, false); });

    // 1. Light-mode header/toolbar layout & WCAG AA contrast regression on VariablesDockWidget & SymbolsDockWidget.
    tm.applyTheme(QStringLiteral("daylight_light"), false);
    const auto lightPal = tm.activePalette();
    QVERIFY(!lightPal.isDark);
    const double headerContrast =
        gridlock::core::ThemeManager::ThemePalette::wcagContrastRatio(QColor(lightPal.textHex),
                                                                      QColor(lightPal.headerHex));
    const double canvasContrast =
        gridlock::core::ThemeManager::ThemePalette::wcagContrastRatio(QColor(lightPal.textHex),
                                                                      QColor(lightPal.canvasHex));
    QVERIFY2(headerContrast >= 4.5, qPrintable(QStringLiteral("header contrast=%1").arg(headerContrast)));
    QVERIFY2(canvasContrast >= 4.5, qPrintable(QStringLiteral("canvas contrast=%1").arg(canvasContrast)));

    gridlock::VariablesDockWidget varsDock;
    varsDock.resize(420, 360);
    varsDock.show();
    varsDock.setFocusedRank(0, 4);
    varsDock.reloadStyle();
    QApplication::processEvents();

    auto* headerBar = varsDock.findChild<QWidget*>(QStringLiteral("variablesHeaderBar"));
    auto* rankSel = varsDock.findChild<QComboBox*>(QStringLiteral("variablesRankSelector"));
    auto* searchEdit = varsDock.findChild<QLineEdit*>(QStringLiteral("variableSearchEdit"));
    auto* varsTree = varsDock.findChild<QTreeView*>();
    QVERIFY(headerBar && rankSel && searchEdit && varsTree);
    QVERIFY(headerBar->height() >= headerBar->fontMetrics().height() && headerBar->width() >= varsDock.width() / 2);
    QVERIFY(headerBar->styleSheet().contains(lightPal.headerHex, Qt::CaseInsensitive));
    QVERIFY(headerBar->styleSheet().contains(lightPal.textHex, Qt::CaseInsensitive));
    QVERIFY(!headerBar->styleSheet().contains(QStringLiteral("#16181d"), Qt::CaseInsensitive));
    QVERIFY(!headerBar->styleSheet().contains(QStringLiteral("#21252b"), Qt::CaseInsensitive));
    QCOMPARE(rankSel->palette().color(QPalette::Base), QColor(lightPal.canvasHex));
    QCOMPARE(rankSel->palette().color(QPalette::Text), QColor(lightPal.textHex));

    // 2. Deep nested struct expansion stress (30 levels) in VariableTreeModel + VariablesDockWidget recursive filter.
    auto* model = varsDock.variableModel();
    QVERIFY(model != nullptr);
    constexpr int kDepth = 30;
    model->onLocalsUpdated(
        0, 0,
        QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("level_0")},
                               {QStringLiteral("type"), QStringLiteral("struct Node0")},
                               {QStringLiteral("value"), QStringLiteral("{...}")},
                               {QStringLiteral("variablesReference"), 100}}});

    for (int d = 0; d < kDepth - 1; ++d) {
      model->onLocalsUpdated(
          0, 100 + d,
          QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("level_%1").arg(d + 1)},
                                 {QStringLiteral("type"), QStringLiteral("struct Node%1").arg(d + 1)},
                                 {QStringLiteral("value"), QStringLiteral("{...}")},
                                 {QStringLiteral("variablesReference"), 100 + d + 1}}});
    }
    model->onLocalsUpdated(
        0, 100 + (kDepth - 1),
        QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("deep_leaf_value")},
                               {QStringLiteral("type"), QStringLiteral("double")},
                               {QStringLiteral("value"), QStringLiteral("3.14159")},
                               {QStringLiteral("variablesReference"), 0}}});

    QModelIndex cur = model->index(0, 0);
    QVERIFY(cur.isValid());
    for (int d = 0; d < kDepth; ++d) {
      QCOMPARE(model->rowCount(cur), 1);
      cur = model->index(0, 0, cur);
      QVERIFY(cur.isValid());
    }
    QCOMPARE(model->data(cur, Qt::DisplayRole).toString(), QStringLiteral("deep_leaf_value"));
    const QString fullExprPath = model->expressionPath(cur);
    QVERIFY(fullExprPath.startsWith(QStringLiteral("level_0.level_1.")));
    QVERIFY(fullExprPath.endsWith(QStringLiteral(".level_29.deep_leaf_value")));

    // Recursive proxy filter surfaces the 30-level deep leaf and clear() tears down without dangling pointers.
    searchEdit->setText(QStringLiteral("deep_leaf_value"));
    QApplication::processEvents();
    QVERIFY(varsTree->model() && varsTree->model()->rowCount() == 1);
    searchEdit->clear();
    varsDock.clear();
    QCOMPARE(model->rowCount(), 0);

    // 3. SymbolsDockWidget light-mode theme, fuzzy filtering, mode switching, empty-state, and activation signals.
    gridlock::ui::SymbolsDockWidget symDock;
    symDock.resize(320, 420);
    symDock.show();
    symDock.reloadStyle();
    QApplication::processEvents();

    QCOMPARE(symDock.symbolCount(), 0);
    QCOMPARE(symDock.stringCount(), 0);
    QVERIFY(symDock.isSymbolsMode() && !symDock.isStringsMode());
    QVERIFY(!symDock.activateSymbol(QStringLiteral("nonexistent")));
    QVERIFY(!symDock.activateString(QStringLiteral("nonexistent")));

    symDock.setSymbols({
        {QStringLiteral("heat_step_kernel"), 0x00401200ULL, 128},
        {QStringLiteral("MPI_Allreduce@plt"), 0x00401040ULL, 16},
    });
    symDock.setStrings({
        {0x00408010ULL, QStringLiteral(".rodata"), QStringLiteral("Convergence achieved")},
    });
    QCOMPARE(symDock.symbolCount(), 2);

    auto* symFilter = symDock.findChild<QLineEdit*>(QStringLiteral("symbolsFilterEdit"));
    QVERIFY(symFilter != nullptr);
    symFilter->setText(QStringLiteral("heat_step"));
    QCOMPARE(symDock.symbolsTable()->rowCount(), 1);
    symFilter->clear();

    QSignalSpy symSpy(&symDock, &gridlock::ui::SymbolsDockWidget::symbolEntryActivated);
    QVERIFY(symDock.activateSymbol(QStringLiteral("heat_step_kernel")));
    QCOMPARE(symSpy.count(), 1);
    QCOMPARE(symSpy.last().at(0).toULongLong(), 0x00401200ULL);
    QCOMPARE(symSpy.last().at(2).toBool(), false);

    symDock.setStringsMode(true);
    QVERIFY(symDock.isStringsMode());
    QVERIFY(symDock.activateString(QStringLiteral("Convergence")));
    QCOMPARE(symSpy.count(), 2);
    QCOMPARE(symSpy.last().at(0).toULongLong(), 0x00408010ULL);
    QCOMPARE(symSpy.last().at(2).toBool(), true);
  }

  void testExpressionEvaluatorHistoryErrorsAndNullCoordinatorSafety() {
    using namespace gridlock::ui;

    // Standalone ExpressionEvaluatorWidget with zero coordinator connected must handle all actions safely.
    ExpressionEvaluatorWidget evalWidget;
    evalWidget.resize(520, 280);
    evalWidget.show();
    QApplication::processEvents();

    auto* input = evalWidget.findChild<QLineEdit*>(QStringLiteral("evaluatorInputEdit"));
    auto* evalBtn = evalWidget.findChild<QPushButton*>(QStringLiteral("evaluatorSubmitBtn"));
    auto* watchBtn = evalWidget.findChild<QPushButton*>(QStringLiteral("evaluatorPromoteWatchBtn"));
    auto* clearBtn = evalWidget.findChild<QPushButton*>(QStringLiteral("evaluatorClearBtn"));
    auto* history = evalWidget.findChild<QPlainTextEdit*>(QStringLiteral("evaluatorHistoryArea"));
    QVERIFY(input && evalBtn && watchBtn && clearBtn && history);

    // Empty/whitespace expression keeps Evaluate & +Watch disabled and promoteCurrentToWatch returns false.
    QVERIFY(!evalBtn->isEnabled() && !watchBtn->isEnabled());
    evalWidget.setExpression(QStringLiteral("   "));
    QVERIFY(!evalBtn->isEnabled() && !evalWidget.promoteCurrentToWatch());

    // Submitting expressions records deduplicated command history and emits evaluateRequested cleanly.
    QSignalSpy evalSpy(&evalWidget, &ExpressionEvaluatorWidget::evaluateRequested);
    QSignalSpy watchSpy(&evalWidget, &ExpressionEvaluatorWidget::watchExpressionRequested);
    evalWidget.setExpression(QStringLiteral("mesh.cells[0]"));
    evalBtn->click();
    evalWidget.setExpression(QStringLiteral("mesh.cells[0]"));  // duplicate suppressed in history
    evalBtn->click();
    evalWidget.setExpression(QStringLiteral("unknown_sym + 1"));
    evalBtn->click();
    QCOMPARE(evalSpy.count(), 3);
    QVERIFY(evalWidget.promoteCurrentToWatch());
    QCOMPARE(watchSpy.count(), 1);
    QCOMPARE(watchSpy.last().at(0).toString(), QStringLiteral("unknown_sym + 1"));

    // Error display and multi-rank divergence rendering.
    evalWidget.appendResult(0, QStringLiteral("unknown_sym + 1"),
                            QStringLiteral("<error: No symbol \"unknown_sym\" in current context.>"));
    QVERIFY(history->toPlainText().contains(QStringLiteral("No symbol \"unknown_sym\"")));

    evalWidget.beginMultiRankEvaluation(QStringLiteral("rank_val"), {0, 1});
    evalWidget.appendResult(0, QStringLiteral("rank_val"), QStringLiteral("10"));
    evalWidget.appendResult(1, QStringLiteral("rank_val"), QStringLiteral("<error: Cannot access memory>"));
    QVERIFY(history->toPlainText().contains(QStringLiteral("[DIVERGENT]")));
    QVERIFY(history->toPlainText().contains(QStringLiteral("Cannot access memory")));

    // Up/Down history navigation recalls deduplicated history and restores draft text.
    evalWidget.setExpression(QStringLiteral("in_progress_draft"));
    QKeyEvent up1(QEvent::KeyPress, Qt::Key_Up, Qt::NoModifier);
    QVERIFY(static_cast<QObject*>(&evalWidget)->eventFilter(input, &up1));
    QCOMPARE(input->text(), QStringLiteral("unknown_sym + 1"));
    QKeyEvent up2(QEvent::KeyPress, Qt::Key_Up, Qt::NoModifier);
    QVERIFY(static_cast<QObject*>(&evalWidget)->eventFilter(input, &up2));
    QCOMPARE(input->text(), QStringLiteral("mesh.cells[0]"));
    QKeyEvent down1(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
    QVERIFY(static_cast<QObject*>(&evalWidget)->eventFilter(input, &down1));
    QCOMPARE(input->text(), QStringLiteral("unknown_sym + 1"));
    QKeyEvent down2(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
    QVERIFY(static_cast<QObject*>(&evalWidget)->eventFilter(input, &down2));
    QCOMPARE(input->text(), QStringLiteral("in_progress_draft"));

    // Clear button clears history area and cancels pending batches cleanly.
    evalWidget.beginMultiRankEvaluation(QStringLiteral("pending_expr"), {0, 1});
    clearBtn->click();
    QVERIFY(history->toPlainText().isEmpty());
  }

  void testMemViewThemeChangeRefreshesWithoutPaintPass() {
    auto& tm = gridlock::core::ThemeManager::instance();
    const QString origTheme = tm.activeThemeId();
    auto restoreTheme = qScopeGuard([&tm, origTheme]() {
      tm.applyTheme(origTheme.isEmpty() ? QStringLiteral("gridlock_slate") : origTheme, false);
    });

    tm.applyTheme(QStringLiteral("gridlock_slate"), false);
    gridlock::ui::MemView mem;
    // Keep mem hidden so no paintEvent runs; theme switches must still sync immediately.
    QCOMPARE(mem.activeCanvasBackgroundColor(),
             QColor(tm.paletteForTheme(QStringLiteral("gridlock_slate")).canvasHex));

    tm.applyTheme(QStringLiteral("nord_dark"), false);
    QCOMPARE(mem.activeCanvasBackgroundColor(),
             QColor(tm.paletteForTheme(QStringLiteral("nord_dark")).canvasHex));

    tm.applyTheme(QStringLiteral("github_light"), false);
    QCOMPARE(mem.activeCanvasBackgroundColor(),
             QColor(tm.paletteForTheme(QStringLiteral("github_light")).canvasHex));
  }

  void testRegisterViewLiveThemeRefreshAndContrast() {
    auto& tm = gridlock::core::ThemeManager::instance();
    const QString origTheme = tm.activeThemeId();
    auto restoreTheme = qScopeGuard([&tm, origTheme]() {
      tm.applyTheme(origTheme.isEmpty() ? QStringLiteral("gridlock_slate") : origTheme, false);
    });

    tm.applyTheme(QStringLiteral("gridlock_slate"), false);
    gridlock::ui::RegisterView regView;
    regView.updateRegisters({
        {QStringLiteral("rip"), QStringLiteral("0x00401120")},
        {QStringLiteral("rsp"), QStringLiteral("0x7fffffffe000")},
        {QStringLiteral("eflags"), QStringLiteral("0x246")},
        {QStringLiteral("rax"), QStringLiteral("0x1")},
    });
    auto* table = regView.findChild<QTableWidget*>(QStringLiteral("cutterRegisterTable"));
    QVERIFY(table != nullptr);

    for (const QString& themeId :
         {QStringLiteral("nord_dark"), QStringLiteral("solarized_light"), QStringLiteral("catppuccin_latte")}) {
      tm.applyTheme(themeId, false);
      const auto pal = tm.paletteForTheme(themeId);
      const QColor expectedCanvas(pal.canvasHex);
      QCOMPARE(table->palette().color(QPalette::Base), expectedCanvas);
      QCOMPARE(table->palette().color(QPalette::Text), QColor(pal.textHex));
      for (int r = 0; r < table->rowCount(); ++r) {
        QTableWidgetItem* nameItem = table->item(r, 0);
        QVERIFY(nameItem != nullptr);
        const QColor fg = nameItem->foreground().color();
        QVERIFY2(gridlock::core::ThemeManager::ThemePalette::wcagContrastRatio(fg, expectedCanvas) >= 4.5,
                 qPrintable(QStringLiteral("Low contrast in %1 for row %2: %3 on %4")
                                .arg(themeId)
                                .arg(nameItem->text(), fg.name(), expectedCanvas.name())));
      }
    }
  }

  void testMemoryRankDiffCoordinatorGenerationGuardAndExactBytes() {
    using namespace gridlock::ui;

    const QVector<int> parsed = MemoryRankDiffCoordinator::parseTargetSpec(QStringLiteral("1, 2, 2, 3-5, 0"), 0, 8);
    QCOMPARE(parsed, (QVector<int>{1, 2, 3, 4, 5}));
    const QVector<int> capped = MemoryRankDiffCoordinator::parseTargetSpec(QStringLiteral("all"), 0, 64);
    QCOMPARE(capped.size(), MemoryRankDiffCoordinator::kMaxDiffTabs);

    MemoryRankDiffCoordinator coord;
    coord.setPidResolver([](int rank) -> qint64 { return static_cast<qint64>(1000 + rank); });

    std::atomic<size_t> observedLen{0};
    std::atomic<int> callNum{0};
    coord.setNativeByteReader([&](pid_t pid, uintptr_t, size_t byteCount) {
      observedLen.store(byteCount);
      const int n = callNum.fetch_add(1);
      if (n < 2) {
        // Delay generation 1 so generation 2 supersedes it before completion.
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
      }
      NativeMemoryReader::NativeReadResult r;
      r.bytes.assign(byteCount, static_cast<uint8_t>((pid == 1000) ? 0x11 : 0x22));
      r.bytesRead = byteCount;
      return r;
    });

    QVector<MemoryDiffBatchResult> completed;
    QObject::connect(&coord, &MemoryRankDiffCoordinator::diffCompleted, &coord,
                     [&](const MemoryDiffBatchResult& batch) { completed.append(batch); });

    MemoryDiffRequest req1;
    req1.baselineRank = 0;
    req1.targetIds = {1};
    req1.addressExpression = QStringLiteral("0x00401000");
    req1.length = 5;  // Non-multiple of 8 to verify exact byte read (no 8-byte rounding).
    const uint64_t gen1 = coord.startComparison(req1);

    MemoryDiffRequest req2 = req1;
    const uint64_t gen2 = coord.startComparison(req2);
    QVERIFY(gen2 > gen1);

    QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 1, 2000);
    // Allow delayed gen1 worker thread to finish and verify it was dropped.
    QTest::qWait(100);
    QCOMPARE(completed.size(), 1);
    QCOMPARE(completed.first().generation, gen2);
    QCOMPARE(observedLen.load(), static_cast<size_t>(5));
    QCOMPARE(completed.first().baseline.bytes.size(), 5);
    QCOMPARE(completed.first().targets.size(), 1);
    QCOMPARE(completed.first().targets.first().bytes.size(), 5);
  }

  void testMemViewTabbedDiffBadgesTypedViewErrorsAndRankCap() {
    using namespace gridlock::ui;

    MemView view;
    view.resize(760, 420);
    view.show();
    QApplication::processEvents();

    auto* baseSpin = view.findChild<QSpinBox*>(QStringLiteral("memBaselineRankSpin"));
    auto* targetSpin = view.findChild<QSpinBox*>(QStringLiteral("memTargetRankSpin"));
    auto* typeCombo = view.findChild<QComboBox*>(QStringLiteral("memTypeCombo"));
    auto* diffModeBtn = view.findChild<QPushButton*>(QStringLiteral("memDiffModeBtn"));
    auto* diffTabs = view.findChild<QTabWidget*>(QStringLiteral("memDiffTabWidget"));
    QVERIFY(baseSpin && targetSpin && typeCombo && diffModeBtn && diffTabs);

    // Clicking RANK DIFF before any comparison runs displays a themed empty-state prompt.
    diffModeBtn->click();
    QApplication::processEvents();
    QVERIFY(diffTabs->count() == 1);
    auto* emptyLbl = diffTabs->findChild<QLabel*>(QStringLiteral("memDiffEmptyStateLabel"));
    QVERIFY(emptyLbl != nullptr);
    QVERIFY(emptyLbl->text().contains(QStringLiteral("Diff Ranks")));

    QCOMPARE(baseSpin->maximum(), gridlock::core::mpi::kMaxMpiRanks - 1);
    QCOMPARE(targetSpin->maximum(), gridlock::core::mpi::kMaxMpiRanks - 1);
    view.setFocusedRank(0, 8);
    QCOMPARE(baseSpin->maximum(), 7);
    QCOMPARE(targetSpin->maximum(), 7);

    auto makeFloatBytes = [](float a, float b) {
      QByteArray raw(8, '\0');
      std::memcpy(raw.data(), &a, sizeof(float));
      std::memcpy(raw.data() + sizeof(float), &b, sizeof(float));
      return raw;
    };

    MemoryDiffBatchResult batch;
    batch.generation = 1;
    batch.scope = MemoryCompareScope::Ranks;
    batch.expression = QStringLiteral("0x00402000");
    batch.requestedLength = 8;
    batch.baseline.rank = 0;
    batch.baseline.label = QStringLiteral("Rank 0");
    batch.baseline.resolvedAddress = 0x00402000ULL;
    batch.baseline.isBaseline = true;
    batch.baseline.bytes = makeFloatBytes(1.0f, 2.0f);

    MemoryDiffTargetEntry r1;
    r1.rank = 1;
    r1.label = QStringLiteral("Rank 1");
    r1.resolvedAddress = 0x00402000ULL;
    r1.bytes = makeFloatBytes(1.0f, 9.5f);

    MemoryDiffTargetEntry r2;
    r2.rank = 2;
    r2.label = QStringLiteral("Rank 2");
    r2.resolvedAddress = 0x00402000ULL;
    r2.bytes = makeFloatBytes(1.0f, 2.0f);

    MemoryDiffTargetEntry r3;
    r3.rank = 3;
    r3.label = QStringLiteral("Rank 3");
    r3.resolvedAddress = 0x00402000ULL;
    r3.error = QStringLiteral("EPERM");

    batch.targets = {r1, r2, r3};

    typeCombo->setCurrentText(QStringLiteral("Bytes"));
    view.displayTabbedMemoryDiff(batch);
    QApplication::processEvents();

    QVERIFY(view.isRankDiffMode());
    QTabWidget* tabs = view.diffTabWidget();
    QVERIFY(tabs != nullptr);
    QCOMPARE(tabs->count(), 4);
    QCOMPARE(tabs->tabText(0), QStringLiteral("Baseline: Rank 0"));
    QVERIFY(tabs->tabText(1).contains(QStringLiteral("Rank 1")) &&
            tabs->tabText(1).contains(QStringLiteral("diffs")));
    QCOMPARE(tabs->tabText(2), QStringLiteral("Rank 2 (identical)"));
    QCOMPARE(tabs->tabText(3), QStringLiteral("Rank 3 (EPERM)"));

    auto* errEdit = qobject_cast<QTextEdit*>(tabs->widget(3));
    QVERIFY(errEdit != nullptr);
    QVERIFY(errEdit->toPlainText().contains(QStringLiteral("EPERM")));

    // Switching Type combo to Float re-renders typed Baseline vs Target values and element diff count.
    typeCombo->setCurrentText(QStringLiteral("Float"));
    QApplication::processEvents();
    QCOMPARE(tabs->tabText(1), QStringLiteral("Rank 1 (1 diffs)"));
    auto* r1Edit = qobject_cast<QTextEdit*>(tabs->widget(1));
    QVERIFY(r1Edit != nullptr);
    QVERIFY(r1Edit->toPlainText().contains(QStringLiteral("9.5")));
    QVERIFY(r1Edit->toPlainText().contains(QStringLiteral("2")));
  }

 private:
  QTemporaryDir m_cfgDir;
};

QTEST_MAIN(TestMemRegWatchHardening)
#include "test_mem_reg_watch_hardening.moc"
