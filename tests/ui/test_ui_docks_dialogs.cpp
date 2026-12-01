/**
 * @file test_ui_docks_dialogs.cpp
 * @brief Regression tests for Preferences/popover state, dock theme/diff preservation,
 *        ServerRackView PC/rank parsing, and console/MPI diagnostics synchronization.
 */

#include "test_ui.hpp"

#include <cmath>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>

#include "core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "core/hpc/dwarf/DwarfStructLayoutAnalyzer.hpp"
#include "core/managers/ShortcutManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/widgets/console/GdbConsoleWidget.hpp"
#include "ui/dialogs/memory/StructLayoutDialog.hpp"
#include "ui/dialogs/plotter/ArrayPlotDialog.hpp"
#include "ui/dialogs/preferences/KeybindingsSettingsPage.hpp"
#include "ui/dialogs/preferences/PreferencesDialog.hpp"
#include "ui/dialogs/project/ProjectWizard.hpp"
#include "ui/dialogs/search/CommandPaletteDialog.hpp"
#include "ui/docks/CallStackDockWidget.hpp"
#include "ui/docks/VariablesDockWidget.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/mainwindow/MainWindowInternal.hpp"
#include "ui/views/memory/MemView.hpp"
#include "ui/views/memory/RegisterView.hpp"
#include "ui/views/editor/SourceCodeView.hpp"
#include "ui/widgets/ExpressionEvaluatorWidget.hpp"
#include "ui/widgets/OpenMpInspectorWidget.hpp"
#include "ui/widgets/explorer/ProjectExplorerWidget.hpp"
#include "ui/EditorTabManager.hpp"

#define private public
#include "ui/views/mpi/ServerRackView.hpp"
#include "ui/widgets/console/HpcConsoleWidget.hpp"
#include "ui/widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "ui/widgets/explorer/SpackManager.hpp"
#undef private

void TestMainWindowUI::testDocksDialogsStateAndConsoleSync() {
    // 1. KeySequenceRecorderWidget must be exempt from ShortcutManager global interception (D-034).
    {
        gridlock::ui::KeySequenceRecorderWidget rec;
        QKeyEvent ke(QEvent::KeyPress, Qt::Key_P, Qt::ControlModifier);
        QVERIFY(!gridlock::core::ShortcutManager::instance().handleKeyPress(&rec, &ke));
    }

    // 2. MpiDiagnosticsWidget: exclusive mode buttons (D-186), live row filter (D-223), clear() deadlock key reset (D-279).
    {
        gridlock::ui::MpiDiagnosticsWidget mpi;
        auto* analyzerBtn = mpi.findChild<QPushButton*>(QStringLiteral("mpiModeAnalyzerBtn"));
        auto* netBtn = mpi.findChild<QPushButton*>(QStringLiteral("mpiModeNetworkLogBtn"));
        auto* filterEdit = mpi.findChild<QLineEdit*>(QStringLiteral("mpiDiagnosticsFilterEdit"));
        auto* tbl = mpi.findChild<QTableWidget*>(QStringLiteral("mpiRankWaitTable"));
        QVERIFY(analyzerBtn && netBtn && filterEdit && tbl);

        QVERIFY(analyzerBtn->isChecked() && !netBtn->isChecked());
        netBtn->click();
        QVERIFY(!analyzerBtn->isChecked() && netBtn->isChecked());

        mpi.beginLiveSession(2);
        filterEdit->setText(QStringLiteral("MPI_Barrier"));
        QApplication::processEvents();
        QVERIFY(tbl->isRowHidden(0) && tbl->isRowHidden(1));
        mpi.updateLiveRankRow(1, 1001, QStringLiteral("PAUSED"), QStringLiteral("MPI_Barrier"),
                              QStringLiteral("ALL"), QStringLiteral("main.cpp:42"), 2);
        QVERIFY(!tbl->isRowHidden(1));
        QVERIFY(tbl->isRowHidden(0));

        gridlock::core::DeadlockInfo dInfo;
        dInfo.rankId = 0;
        dInfo.blockedFunction = QStringLiteral("MPI_Recv");
        dInfo.file = QStringLiteral("main.cpp");
        dInfo.line = 42;
        dInfo.reason = QStringLiteral("Wait cycle");
        mpi.onDeadlockDetected(dInfo);
        QVERIFY(!mpi.m_loggedDeadlockKey.isEmpty());
        mpi.clear();
        QVERIFY(mpi.m_loggedDeadlockKey.isEmpty());
    }

    // 3. RegisterView theme switch must preserve m_modifiedRegisters and row order (D-061).
    {
        gridlock::ui::RegisterView rv;
        rv.updateRegisters({{QStringLiteral("rax"), QStringLiteral("0x1")},
                            {QStringLiteral("rbx"), QStringLiteral("0x2")}});
        rv.updateRegisters({{QStringLiteral("rax"), QStringLiteral("0x9")},
                            {QStringLiteral("rbx"), QStringLiteral("0x2")}});
        QVERIFY(rv.isRegisterModified(QStringLiteral("rax")));
        QVERIFY(!rv.isRegisterModified(QStringLiteral("rbx")));

        auto& tm = gridlock::core::ThemeManager::instance();
        const bool wasDark = tm.isDarkMode();
        emit tm.themeModeChanged(!wasDark);
        QApplication::processEvents();
        QVERIFY(rv.isRegisterModified(QStringLiteral("rax")));
        QVERIFY(!rv.isRegisterModified(QStringLiteral("rbx")));
        emit tm.themeModeChanged(wasDark);
    }

    // 4. ServerRackView requires 0x prefix for PC extraction (D-139) and preserves out-of-order rankId=0 (D-184).
    {
        gridlock::RankState nonHex;
        nonHex.rankId = 0;
        nonHex.currentState = QStringLiteral("stopped");
        nonHex.currentFunction = QStringLiteral("dead");
        QCOMPARE(gridlock::ui::ServerRackView::extractPcFromState(0, nonHex), 0ULL);

        gridlock::RankState r1, r0;
        r1.rankId = 1; r1.currentState = QStringLiteral("stopped");
        r0.rankId = 0; r0.currentState = QStringLiteral("stopped");
        gridlock::ui::ServerRackView rack;
        rack.updateRanks({r1, r0});
        QCOMPARE(rack.item(1)->data(Qt::UserRole).toInt(), 0);
    }

    // 5. SpackManager preserves telemetry logs across package filtering (D-224),
    //    and HpcConsoleWidget skips indented spack -d description lines (D-140).
    {
        gridlock::ui::SpackManager spack(nullptr);
        spack.appendMessage(QStringLiteral("Job 42 submitted"));
        gridlock::core::HpcResult res;
        res.success = true;
        res.output = QStringLiteral("openmpi@5.0.0\nhypre@2.30.0\n");
        spack.onPackagesReady(res);
        auto* filter = spack.findChild<QLineEdit*>(QStringLiteral("spackFilterEdit"));
        auto* console = spack.findChild<QPlainTextEdit*>(QStringLiteral("spackConsoleEdit"));
        QVERIFY(filter && console);
        filter->setText(QStringLiteral("hypre"));
        QApplication::processEvents();
        QVERIFY(console->toPlainText().contains(QStringLiteral("hypre@2.30.0")));
        QVERIFY(console->toPlainText().contains(QStringLiteral("Job 42 submitted")));

        const QString spackOut = QStringLiteral("openmpi@5.0.0\n    An open source MPI implementation.\n");
        gridlock::ui::HpcConsoleWidget hpc(nullptr);
        const auto recs = hpc.parsePackageManagerOutput(QStringLiteral("spack"), spackOut);
        QCOMPARE(recs.size(), 1);
        QCOMPARE(recs.first().name, QStringLiteral("openmpi"));
    }

    // 6. GdbConsoleWidget preserves suffix text and ignores stale async completion replies (D-066),
    //    and ExpressionEvaluatorWidget Clear stops m_batchFlushTimer (D-344).
    {
        gridlock::ui::GdbConsoleWidget gdb;
        auto* cmdEdit = gdb.findChild<QLineEdit*>(QStringLiteral("gdbConsoleCommandEdit"));
        QVERIFY(cmdEdit);
        cmdEdit->setText(QStringLiteral("pri x"));
        cmdEdit->setCursorPosition(3);
        gdb.onConsoleCompletionsReady(QStringLiteral("pri"), {QStringLiteral("print")});
        QCOMPARE(cmdEdit->text(), QStringLiteral("print x"));

        cmdEdit->setText(QStringLiteral("edited_later"));
        cmdEdit->setCursorPosition(12);
        gdb.onConsoleCompletionsReady(QStringLiteral("pri"), {QStringLiteral("print")});
        QCOMPARE(cmdEdit->text(), QStringLiteral("edited_later"));

        gridlock::ui::ExpressionEvaluatorWidget eval;
        eval.beginMultiRankEvaluation(QStringLiteral("rank"), {0, 1});
        auto* timer = eval.findChild<QTimer*>();
        auto* clearBtn = eval.findChild<QPushButton*>(QStringLiteral("evaluatorClearBtn"));
        QVERIFY(timer && clearBtn && timer->isActive());
        clearBtn->click();
        QVERIFY(!timer->isActive());
    }

    // 7. WCAG 2.2 AA contrast & layout geometry assertions for the 4 Critical qt-ui-design fixes.
    {
        auto relLum = [](const QColor& c) -> double {
            auto lin = [](double v) { return (v <= 0.03928) ? (v / 12.92) : std::pow((v + 0.055) / 1.055, 2.4); };
            return 0.2126 * lin(c.redF()) + 0.7152 * lin(c.greenF()) + 0.0722 * lin(c.blueF());
        };
        auto contrastRatio = [&](const QColor& a, const QColor& b) -> double {
            const double la = relLum(a), lb = relLum(b);
            return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
        };

        auto& tm = gridlock::core::ThemeManager::instance();
        const QString savedTheme = tm.activeThemeId();

        // 7a. Inline ghost color contrast >= 4.5:1 in daylight_light and catppuccin_latte.
        for (const QString& lightId : {QStringLiteral("daylight_light"), QStringLiteral("catppuccin_latte")}) {
            tm.applyTheme(lightId, false);
            const auto pal = tm.paletteForTheme(lightId);
            const QColor ghostFg = gridlock::ui::SourceCodeView::inlineGhostTextColor();
            const double cr = contrastRatio(ghostFg, QColor(pal.canvasHex));
            QVERIFY2(cr >= 4.5, qPrintable(QStringLiteral("%1 ghost contrast=%2").arg(lightId).arg(cr, 0, 'f', 2)));
        }

        // 7b. MpiDiagnosticsWidget rows 0..3 >= 4.5:1 contrast in daylight_light & unclipped headers.
        tm.applyTheme(QStringLiteral("daylight_light"), false);
        {
            gridlock::ui::MpiDiagnosticsWidget mpi;
            mpi.resize(1200, 320);
            mpi.show();
            mpi.populateDefaultRankTelemetry();
            mpi.reloadStyle();
            QApplication::processEvents();
            auto* tbl = mpi.findChild<QTableWidget*>(QStringLiteral("mpiRankWaitTable"));
            QVERIFY(tbl && tbl->rowCount() >= 4);
            const QColor baseBg = tbl->palette().color(QPalette::Base);
            const QColor altBg = tbl->palette().color(QPalette::AlternateBase);
            for (int r = 0; r < 4; ++r) {
                const QColor rowBg = (r % 2 == 0) ? baseBg : altBg;
                const QColor fg = tbl->item(r, 0)->foreground().color();
                QVERIFY2(contrastRatio(fg, rowBg) >= 4.5,
                         qPrintable(QStringLiteral("row %1 contrast=%2").arg(r).arg(contrastRatio(fg, rowBg), 0, 'f', 2)));
            }
            const QFontMetrics hfm(tbl->horizontalHeader()->font());
            QVERIFY(tbl->columnWidth(3) >= hfm.horizontalAdvance(QStringLiteral("PEER / TARGET")));
            QVERIFY(tbl->columnWidth(4) >= hfm.horizontalAdvance(QStringLiteral("COMMUNICATOR")));
            // Verify rendered viewport actually paints visible text pixels in all 4 rows in light mode.
            const QImage vpImg = tbl->viewport()->grab().toImage();
            for (int r = 0; r < 4; ++r) {
                const QRect cellRect = tbl->visualRect(tbl->model()->index(r, 0)).intersected(vpImg.rect());
                QVERIFY2(!cellRect.isEmpty(), qPrintable(QStringLiteral("row %1 empty cellRect").arg(r)));
                int darkPixels = 0;
                for (int y = cellRect.top() + 2; y <= cellRect.bottom() - 2; ++y) {
                    for (int x = cellRect.left() + 2; x <= std::min(cellRect.right() - 2, cellRect.left() + 80); ++x) {
                        if (qGray(vpImg.pixel(x, y)) < 140) ++darkPixels;
                    }
                }
                QVERIFY2(darkPixels >= 20,
                         qPrintable(QStringLiteral("row %1 rendered darkPixels=%2 rect=%3,%4 %5x%6")
                                        .arg(r).arg(darkPixels).arg(cellRect.x()).arg(cellRect.y())
                                        .arg(cellRect.width()).arg(cellRect.height())));
            }
        }

        // 7c. ArrayPlotDialog at 1040x600 has zero horizontal Row 3 button/checkbox clipping.
        {
            gridlock::ui::ArrayPlotDialog dlg(nullptr);
            dlg.resize(1040, 600);
            dlg.show();
            QApplication::processEvents();
            for (const QString& obj : {QStringLiteral("arrayPlotChartViewBtn"), QStringLiteral("arrayPlotTableViewBtn"),
                                       QStringLiteral("arrayPlotResetZoomBtn"), QStringLiteral("arrayPlotActionsExportBtn")}) {
                auto* b = dlg.findChild<QPushButton*>(obj);
                QVERIFY2(b && b->isVisible(), qPrintable(obj));
                QVERIFY2(b->width() >= b->fontMetrics().horizontalAdvance(b->text()),
                         qPrintable(QStringLiteral("%1 w=%2 textW=%3").arg(obj).arg(b->width()).arg(b->fontMetrics().horizontalAdvance(b->text()))));
                QVERIFY(dlg.rect().contains(b->geometry()));
            }
            for (const QString& obj : {QStringLiteral("arrayPlotOverlayAllRanksCheck"), QStringLiteral("arrayPlotAutoRefreshCheck")}) {
                auto* c = dlg.findChild<QCheckBox*>(obj);
                QVERIFY2(c && c->isVisible(), qPrintable(obj));
                QVERIFY(c->width() >= c->fontMetrics().horizontalAdvance(c->text()));
                QVERIFY(dlg.rect().contains(c->geometry()));
            }
        }

        // 7d. VariablesDockWidget Scope combo has non-empty currentText() and >= 4.5:1 contrast in dark & light themes.
        {
            gridlock::VariablesDockWidget vars;
            auto* combo = vars.findChild<QComboBox*>(QStringLiteral("variablesRankSelector"));
            QVERIFY(combo && !combo->currentText().trimmed().isEmpty());
            for (const QString& tid : {QStringLiteral("gridlock_slate"), QStringLiteral("daylight_light")}) {
                tm.applyTheme(tid, false);
                vars.reloadStyle();
                const double cr = contrastRatio(combo->palette().color(QPalette::ButtonText),
                                                combo->palette().color(QPalette::Button));
                QVERIFY2(cr >= 4.5, qPrintable(QStringLiteral("Scope combo %1 contrast=%2").arg(tid).arg(cr, 0, 'f', 2)));
            }
        }

        // 8. Verify the 7 new curated themes (One Dark, Miasma, Bluloco Dark/Light, Adwaita Dark/Light, Tango Dark).
        {
            const auto metaList = tm.availableThemeMetadata();
            QHash<QString, gridlock::core::ThemeManager::ThemeMetadata> byId;
            for (const auto& m : metaList) byId.insert(m.id, m);
            struct ExpectedTheme { const char* id; bool isDark; };
            const ExpectedTheme expected[] = {
                {"one_dark", true}, {"miasma", true}, {"bluloco_dark", true}, {"bluloco_light", false},
                {"adwaita_dark", true}, {"adwaita_light", false}, {"tango_dark", true}
            };
            for (const auto& e : expected) {
                const QString tid = QString::fromLatin1(e.id);
                QVERIFY2(byId.contains(tid), qPrintable(QStringLiteral("Missing theme metadata: %1").arg(tid)));
                QCOMPARE(byId.value(tid).isDark, e.isDark);
                QCOMPARE(gridlock::core::ThemeManager::isLightTheme(tid), !e.isDark);
                tm.applyTheme(tid, false);
                QCOMPARE(tm.activeThemeId(), tid);
                QCOMPARE(tm.isDarkMode(), e.isDark);
                const auto pal = tm.paletteForTheme(tid);
                QCOMPARE(pal.isDark, e.isDark);
                QVERIFY2(contrastRatio(QColor(pal.textHex), QColor(pal.canvasHex)) >= 4.5,
                         qPrintable(QStringLiteral("%1 primary text contrast too low").arg(tid)));
            }
            for (const QString& lightId : {QStringLiteral("bluloco_light"), QStringLiteral("adwaita_light")}) {
                tm.applyTheme(lightId, false);
                const auto pal = tm.paletteForTheme(lightId);
                QVERIFY2(contrastRatio(gridlock::ui::SourceCodeView::inlineGhostTextColor(), QColor(pal.canvasHex)) >= 4.5,
                         qPrintable(QStringLiteral("%1 inline ghost contrast < 4.5").arg(lightId)));
                gridlock::ui::MpiDiagnosticsWidget mpi;
                mpi.resize(1200, 320);
                mpi.show();
                mpi.populateDefaultRankTelemetry();
                mpi.reloadStyle();
                QApplication::processEvents();
                auto* tbl = mpi.findChild<QTableWidget*>(QStringLiteral("mpiRankWaitTable"));
                QVERIFY(tbl && tbl->rowCount() >= 4);
                const QColor baseBg = tbl->palette().color(QPalette::Base);
                const QColor altBg = tbl->palette().color(QPalette::AlternateBase);
                for (int r = 0; r < 4; ++r) {
                    const QColor rowBg = (r % 2 == 0) ? baseBg : altBg;
                    QVERIFY2(contrastRatio(tbl->item(r, 0)->foreground().color(), rowBg) >= 4.5,
                             qPrintable(QStringLiteral("%1 MPI row %2 contrast < 4.5").arg(lightId).arg(r)));
                }
            }
        }

        tm.applyTheme(savedTheme, false);
    }
}

void TestMainWindowUI::testStructLayoutInspectorAndMemViewOverlay() {
    using namespace gridlock::core::hpc;

    std::vector<StructFieldLayout> fields;
    StructFieldLayout f0; f0.name = QStringLiteral("tag"); f0.typeName = QStringLiteral("uint8_t");
    f0.byteOffset = 0; f0.byteSize = 1; f0.alignment = 1;
    StructFieldLayout f1; f1.name = QStringLiteral("energy"); f1.typeName = QStringLiteral("double");
    f1.byteOffset = 8; f1.byteSize = 8; f1.alignment = 8;
    StructFieldLayout f2; f2.name = QStringLiteral("payload"); f2.typeName = QStringLiteral("char[46]");
    f2.byteOffset = 16; f2.byteSize = 46; f2.alignment = 1;
    StructFieldLayout f3; f3.name = QStringLiteral("velocity"); f3.typeName = QStringLiteral("double");
    f3.byteOffset = 62; f3.byteSize = 8; f3.alignment = 2;  // Straddles 64-byte line 0/1
    fields = {f0, f1, f2, f3};

    const auto report = DwarfStructLayoutAnalyzer::analyzeFromFields(QStringLiteral("Particle"), fields, 72);
    QVERIFY(report.isValid());

    // 1. StructLayoutDialog renders cache-line dividers, padding holes, and greedy packed preview.
    gridlock::ui::StructLayoutDialog dlg;
    dlg.displayReport(report);
    auto* tbl = dlg.findChild<QTableWidget*>(QStringLiteral("structLayoutTable"));
    auto* preview = dlg.findChild<QPlainTextEdit*>(QStringLiteral("structLayoutPackedPreview"));
    QVERIFY(tbl && tbl->rowCount() >= 6);
    QVERIFY(preview != nullptr);

    bool sawLine0 = false;
    bool sawLine1 = false;
    bool sawStraddle = false;
    bool sawHole = false;
    for (int r = 0; r < tbl->rowCount(); ++r) {
        const QString col2 = tbl->item(r, 2) ? tbl->item(r, 2)->text() : QString();
        const QString col3 = tbl->item(r, 3) ? tbl->item(r, 3)->text() : QString();
        if (col2.contains(QStringLiteral("Cache Line 0 [0..63]"))) sawLine0 = true;
        if (col2.contains(QStringLiteral("Cache Line 1 [64..127]"))) sawLine1 = true;
        if (col2.contains(QStringLiteral("L0 -> L1"))) sawStraddle = true;
        if (col3.contains(QStringLiteral("/* XXX 7-byte hole */"))) sawHole = true;
    }
    QVERIFY2(sawLine0 && sawLine1, "Expected 64-byte cache-line boundary divider rows");
    QVERIFY2(sawStraddle, "Expected L0 -> L1 cache-line straddle indicator");
    QVERIFY2(sawHole, "Expected 7-byte compiler alignment padding hole row");
    QVERIFY2(preview->toPlainText().contains(QStringLiteral("struct Particle_packed")), qPrintable(preview->toPlainText()));

    // 2. MemView typed (StructType*)0x... overlay decodes live fields and padding holes into hex dump HTML.
    gridlock::ui::MemView memView;
    std::vector<StructFieldLayout> smallFields = {f0, f1};
    const auto smallReport = DwarfStructLayoutAnalyzer::analyzeFromFields(QStringLiteral("Particle"), smallFields, 16);
    memView.setStructLayoutResolver([smallReport](const QString& typeName) {
        return typeName == QStringLiteral("Particle") ? smallReport : StructLayoutReport{};
    });

    QByteArray memBytes(16, '\0');
    memBytes[0] = static_cast<char>(42);
    const double energyVal = 3.5;
    std::memcpy(memBytes.data() + 8, &energyVal, sizeof(double));
    memView.setMemoryData(QStringLiteral("0x00404000"), memBytes);

    QVERIFY(memView.applyTypedCastExpression(QStringLiteral("(Particle*)0x00404000")));
    QVERIFY(memView.hasTypedStructOverlay());
    const QString html = memView.renderedDumpHtml();
    QVERIFY2(html.contains(QStringLiteral("TYPED OVERLAY:")), qPrintable(html));
    QVERIFY2(html.contains(QStringLiteral("tag")), qPrintable(html));
    QVERIFY2(html.contains(QStringLiteral(">42<")), qPrintable(html));
    QVERIFY2(html.contains(QStringLiteral("energy")), qPrintable(html));
    QVERIFY2(html.contains(QStringLiteral(">3.5<")), qPrintable(html));
    QVERIFY2(html.contains(QStringLiteral("/* XXX 7-byte hole */")), qPrintable(html));

    memView.clearTypedStructOverlay();
    QVERIFY(!memView.hasTypedStructOverlay());
}

void TestMainWindowUI::testMergedParallelStackAndRankSubGroups() {
    auto mkFrame = [](int lvl, const QString& fn, const QString& file, int line, uint64_t addr) {
        StackFrameEntry f;
        f.level = lvl; f.function = fn; f.file = file; f.line = line; f.address = addr;
        return f;
    };

    gridlock::ui::CallStackDockWidget dock;
    const QVector<StackFrameEntry> barrierStack = {
        mkFrame(0, QStringLiteral("MPI_Barrier"), QStringLiteral("/tmp/sim.cpp"), 120, 0x401200ULL),
        mkFrame(1, QStringLiteral("main"), QStringLiteral("/tmp/sim.cpp"), 42, 0x401000ULL)
    };
    const QVector<StackFrameEntry> stragglerStack = {
        mkFrame(0, QStringLiteral("compute_flux"), QStringLiteral("/tmp/sim.cpp"), 88, 0x401100ULL),
        mkFrame(1, QStringLiteral("main"), QStringLiteral("/tmp/sim.cpp"), 42, 0x401000ULL)
    };
    dock.updateParallelRankStack(0, barrierStack);
    dock.updateParallelRankStack(1, barrierStack);
    dock.updateParallelRankStack(2, barrierStack);
    dock.updateParallelRankStack(3, stragglerStack);
    dock.setMergedMode(true);
    QVERIFY(dock.isMergedMode());

    QTreeWidget* tree = dock.mergedTreeWidget();
    QVERIFY(tree != nullptr);
    QCOMPARE(tree->topLevelItemCount(), 1);
    QTreeWidgetItem* mainItem = tree->topLevelItem(0);
    QCOMPARE(mainItem->text(0), QStringLiteral("main"));
    QVERIFY2(mainItem->text(1).contains(QStringLiteral("[4/4 ranks]")), qPrintable(mainItem->text(1)));
    QCOMPARE(mainItem->childCount(), 2);
    QCOMPARE(mainItem->child(0)->text(0), QStringLiteral("MPI_Barrier"));
    QVERIFY2(mainItem->child(0)->text(1).contains(QStringLiteral("[3/4 ranks]")), qPrintable(mainItem->child(0)->text(1)));
    QVERIFY2(mainItem->child(0)->toolTip(1).contains(QStringLiteral("Ranks: 0-2")), qPrintable(mainItem->child(0)->toolTip(1)));
    QCOMPARE(mainItem->child(1)->text(0), QStringLiteral("compute_flux"));
    QVERIFY2(mainItem->child(1)->text(1).contains(QStringLiteral("[1/4 ranks]")), qPrintable(mainItem->child(1)->text(1)));

    // Clicking a merged node emits mergedFrameActivated with representative rank & address.
    QSignalSpy navSpy(&dock, &gridlock::ui::CallStackDockWidget::mergedFrameActivated);
    emit tree->itemClicked(mainItem->child(1), 0);
    QCOMPARE(navSpy.count(), 1);
    const auto navArgs = navSpy.takeFirst();
    QCOMPARE(navArgs.at(0).toInt(), 3);
    QCOMPARE(navArgs.at(3).toInt(), 88);
    QCOMPARE(navArgs.at(4).toULongLong(), 0x401100ULL);

    // Mid-session rank exit removes straggler cleanly without crashing.
    dock.removeParallelRank(3);
    QCOMPARE(tree->topLevelItemCount(), 1);
    QVERIFY2(tree->topLevelItem(0)->text(1).contains(QStringLiteral("[3/3 ranks]")), qPrintable(tree->topLevelItem(0)->text(1)));

    // ServerRackView dynamic rank sub-group filtering.
    gridlock::ui::ServerRackView rack;
    rack.resetRanks(4);
    QCOMPARE(rack.visibleRankCount(), 4);
    rack.setRankSubsetFilter(QSet<int>{0, 2});
    QVERIFY(rack.hasRankSubsetFilter());
    QCOMPARE(rack.visibleRankCount(), 2);
    rack.clearRankSubsetFilter();
    QVERIFY(!rack.hasRankSubsetFilter());
    QCOMPARE(rack.visibleRankCount(), 4);
}

void TestMainWindowUI::testOpenMpInspectorAndCallStackCollapsing() {
    using namespace gridlock::core::hpc;

    // 1. OpenMpInspectorWidget renders Parallel Region -> Team -> Thread hierarchy, barriers, and task backtraces.
    const QByteArray mockOmpdJson = R"({
      "api_version": 201811,
      "status": "libompd active",
      "regions": [{
        "id": 1, "name": "stencil_omp._omp_fn.0", "location": "stencil_omp.f90:42",
        "teams": [{
          "team_id": 7, "parallel_level": 1,
          "threads": [
            {"debugger_tid": 1, "os_tid": 3001, "omp_thread_num": 0, "is_master": true, "barrier": "explicit barrier", "function": "stencil_omp._omp_fn.0", "file": "/src/stencil_omp.f90", "line": 58, "address": "0x401200"},
            {"debugger_tid": 2, "os_tid": 3002, "omp_thread_num": 1, "is_master": false, "barrier": "", "function": "stencil_omp._omp_fn.0", "file": "/src/stencil_omp.f90", "line": 51, "address": "0x401180"}
          ]
        }]
      }],
      "tasks": [{
        "task_id": 11, "parent_task_id": 3, "omp_thread_num": 1, "state": "suspended", "label": "omp task update_tile",
        "creation_backtrace": [
          {"function": "enqueue_tiles", "file": "/src/tiles.cpp", "line": 77, "address": "0x402400"}
        ]
      }]
    })";
    const auto snap = OmpdInspector::parseStructuredOmpdJson(mockOmpdJson, true);

    gridlock::ui::OpenMpInspectorWidget ompUi;
    ompUi.displaySnapshot(snap);
    QTreeWidget* regTree = ompUi.regionTreeWidget();
    QTreeWidget* taskTree = ompUi.taskTreeWidget();
    QVERIFY(regTree && taskTree);
    QCOMPARE(regTree->topLevelItemCount(), 1);
    QTreeWidgetItem* regItem = regTree->topLevelItem(0);
    QCOMPARE(regItem->childCount(), 1);
    QTreeWidgetItem* teamItem = regItem->child(0);
    QCOMPARE(teamItem->childCount(), 2);
    QVERIFY2(teamItem->child(0)->text(2).contains(QStringLiteral("BARRIER")), qPrintable(teamItem->child(0)->text(2)));

    QCOMPARE(taskTree->topLevelItemCount(), 1);
    QTreeWidgetItem* taskItem = taskTree->topLevelItem(0);
    QCOMPARE(taskItem->childCount(), 1);

    // Verify signals: Focus Team Thread, Task Creation Frame jump, and Sync Team Threads.
    QSignalSpy focusSpy(&ompUi, &gridlock::ui::OpenMpInspectorWidget::focusThreadRequested);
    QSignalSpy taskSpy(&ompUi, &gridlock::ui::OpenMpInspectorWidget::taskCreationFrameActivated);
    QSignalSpy syncSpy(&ompUi, &gridlock::ui::OpenMpInspectorWidget::syncTeamThreadsRequested);

    regTree->setCurrentItem(teamItem->child(1));
    auto* focusBtn = ompUi.findChild<QPushButton*>(QStringLiteral("openMpFocusThreadBtn"));
    auto* syncBtn = ompUi.findChild<QPushButton*>(QStringLiteral("openMpSyncTeamBtn"));
    QVERIFY(focusBtn && syncBtn);
    focusBtn->click();
    QCOMPARE(focusSpy.count(), 1);
    QCOMPARE(focusSpy.takeFirst().at(0).toInt(), 2);

    syncBtn->click();
    QCOMPARE(syncSpy.count(), 1);
    QCOMPARE(syncSpy.takeFirst().at(0).toULongLong(), 7ULL);

    emit taskTree->itemClicked(taskItem->child(0), 0);
    QCOMPARE(taskSpy.count(), 1);
    QCOMPARE(taskSpy.takeFirst().at(1).toInt(), 77);

    // 2. CallStackDockWidget Collapse OpenMP Runtime Frames toggle collapses & restores cleanly.
    auto mkFrame = [](int lvl, const QString& fn, const QString& file, int line, uint64_t addr) {
        StackFrameEntry f;
        f.level = lvl; f.function = fn; f.file = file; f.line = line; f.address = addr;
        return f;
    };
    gridlock::ui::CallStackDockWidget csDock;
    const QVector<StackFrameEntry> ompFrames = {
        mkFrame(0, QStringLiteral("stencil_omp._omp_fn.0"), QStringLiteral("/src/stencil_omp.f90"), 51, 0x401200ULL),
        mkFrame(1, QStringLiteral("GOMP_parallel"), QStringLiteral("parallel.c"), 170, 0x7f0100ULL),
        mkFrame(2, QStringLiteral("__kmp_fork_call"), QStringLiteral("kmp_runtime.cpp"), 210, 0x7f0200ULL),
        mkFrame(3, QStringLiteral("main"), QStringLiteral("/src/stencil_omp.f90"), 20, 0x401000ULL)
    };
    csDock.setStackFrames(ompFrames, 0);
    auto* tbl = csDock.findChild<QTableWidget*>(QStringLiteral("callStackTable"));
    QVERIFY(tbl != nullptr);
    QCOMPARE(tbl->rowCount(), 4);

    csDock.setCollapseOpenMpRuntimeFrames(true);
    QVERIFY(csDock.collapseOpenMpRuntimeFrames());
    QCOMPARE(tbl->rowCount(), 3);
    QVERIFY2(tbl->item(1, 1)->text().contains(QStringLiteral("2 OpenMP runtime frames collapsed")),
             qPrintable(tbl->item(1, 1)->text()));

    csDock.setCollapseOpenMpRuntimeFrames(false);
    QCOMPARE(tbl->rowCount(), 4);
    QCOMPARE(tbl->item(1, 1)->text(), QStringLiteral("GOMP_parallel"));

    // 3. CommandPaletteDialog scope-tab height derives from fontMetrics().height() + 10 to prevent descender clipping.
    gridlock::ui::CommandPaletteDialog paletteDlg;
    paletteDlg.show();
    QApplication::processEvents();
    auto* symTab = paletteDlg.scopeTabButton(gridlock::ui::CommandPaletteDialog::Scope::Symbols);
    QVERIFY(symTab != nullptr);
    const int minExpectedH = std::max(28, std::max(paletteDlg.fontMetrics().height(), symTab->fontMetrics().height()) + 10);
    QVERIFY2(symTab->height() >= minExpectedH,
             qPrintable(QStringLiteral("Symbols tab height %1 < expected %2").arg(symTab->height()).arg(minExpectedH)));
    QFont largeFont = paletteDlg.font();
    largeFont.setPointSize(16);
    paletteDlg.setFont(largeFont);
    QApplication::processEvents();
    QVERIFY2(symTab->minimumHeight() >= paletteDlg.fontMetrics().height() + 10,
             qPrintable(QStringLiteral("Scaled Symbols tab minHeight %1 < expected %2")
                            .arg(symTab->minimumHeight())
                            .arg(paletteDlg.fontMetrics().height() + 10)));
    for (auto sc : {gridlock::ui::CommandPaletteDialog::Scope::All,
                    gridlock::ui::CommandPaletteDialog::Scope::Files,
                    gridlock::ui::CommandPaletteDialog::Scope::Symbols,
                    gridlock::ui::CommandPaletteDialog::Scope::Text,
                    gridlock::ui::CommandPaletteDialog::Scope::Actions,
                    gridlock::ui::CommandPaletteDialog::Scope::Ranks}) {
        QToolButton* tb = paletteDlg.scopeTabButton(sc);
        QVERIFY(tb && tb->focusPolicy() != Qt::NoFocus);
    }
    auto* previewToggle = paletteDlg.findChild<QToolButton*>(QStringLiteral("commandPalettePreviewToggleBtn"));
    QVERIFY(paletteDlg.sizePresetButton() && paletteDlg.sizePresetButton()->focusPolicy() != Qt::NoFocus);
    QVERIFY(paletteDlg.closeButton() && paletteDlg.closeButton()->focusPolicy() != Qt::NoFocus);
    QVERIFY(previewToggle && previewToggle->focusPolicy() != Qt::NoFocus);
    QVERIFY(paletteDlg.styleSheet().contains(QStringLiteral(":focus")));
    paletteDlg.close();

    gridlock::ui::KeySequenceRecorderWidget recorder;
    auto* recClear = recorder.findChild<QToolButton*>();
    QVERIFY(recClear && recClear->focusPolicy() != Qt::NoFocus);
    QVERIFY(qApp && qApp->styleSheet().contains(QStringLiteral("QPushButton:focus")));

    // 4. PreferencesDialog footer has a theme-aware 1px top border and clean vertical scroll viewport margins.
    gridlock::ui::PreferencesDialog prefsDlg;
    prefsDlg.show();
    QApplication::processEvents();
    auto* footerBox = prefsDlg.findChild<QDialogButtonBox*>(QStringLiteral("preferencesFooter"));
    QVERIFY(footerBox != nullptr);
    const auto activePal = gridlock::core::ThemeManager::activePalette();
    QVERIFY2(footerBox->styleSheet().contains(QStringLiteral("border-top: 1px solid")) &&
                 footerBox->styleSheet().contains(activePal.borderHex, Qt::CaseInsensitive),
             qPrintable(footerBox->styleSheet()));
    auto* scrollArea = prefsDlg.findChild<QScrollArea*>(QStringLiteral("preferencesPageScrollArea"));
    QVERIFY(scrollArea != nullptr);
    QVERIFY2(prefsDlg.styleSheet().contains(QStringLiteral("QScrollArea#preferencesPageScrollArea { padding: 4px 0px 8px 0px; }")),
             qPrintable(prefsDlg.styleSheet()));

    // 5. Appearance -> Reduced Motion checkbox persists to ConfigManager::reducedMotion().
    auto* reducedCheck = prefsDlg.findChild<QCheckBox*>(QStringLiteral("reducedMotionCheck"));
    QVERIFY(reducedCheck != nullptr);
    auto& cfg = gridlock::core::ConfigManager::instance();
    const bool origReduced = cfg.reducedMotion();
    reducedCheck->setChecked(true);
    prefsDlg.apply();
    QVERIFY(cfg.reducedMotion());
    reducedCheck->setChecked(false);
    prefsDlg.apply();
    QVERIFY(!cfg.reducedMotion());
    cfg.setReducedMotion(origReduced);
    prefsDlg.close();

    // 6. PROJECT / SYMBOLS dock header does not truncate under light themes at default dock width.
    {
        auto& tm = gridlock::core::ThemeManager::instance();
        const QString origTheme = tm.activeThemeId();
        tm.setTheme(QStringLiteral("Catppuccin Latte"));
        gridlock::ui::MainWindow win;
        win.resize(1600, 960);
        win.show();
        QApplication::processEvents();
        auto* explorerDock = win.findChild<QDockWidget*>(QStringLiteral("ProjectExplorerDock"));
        QVERIFY(explorerDock != nullptr);
        auto* header = explorerDock->titleBarWidget();
        QVERIFY(header != nullptr && header->objectName() == QStringLiteral("customDockHeader"));
        auto* titleLabel = header->findChild<QLabel*>();
        QVERIFY(titleLabel != nullptr);
        QFont titleFont = titleLabel->font();
        titleFont.setPointSizeF(9.0);
        titleFont.setWeight(QFont::Bold);
        const int neededTextW = QFontMetrics(titleFont).horizontalAdvance(titleLabel->text());
        QVERIFY2(titleLabel->width() >= neededTextW,
                 qPrintable(QStringLiteral("Explorer dock title width %1 < text advance %2 for '%3'")
                                .arg(titleLabel->width())
                                .arg(neededTextW)
                                .arg(titleLabel->text())));
        QVERIFY2(explorerDock->minimumWidth() >= neededTextW + 50,
                 qPrintable(QStringLiteral("Explorer dock minimumWidth %1 too narrow for '%2'")
                                .arg(explorerDock->minimumWidth())
                                .arg(titleLabel->text())));
        win.close();
        tm.setTheme(origTheme);
    }

    // 7. discoverWorkspaceTargets recognizes Fortran .f90 and .F90 entry sources alongside C/C++ main().
    {
        QTemporaryDir fortWs;
        QVERIFY(fortWs.isValid());
        QVERIFY(QDir().mkpath(fortWs.filePath(QStringLiteral("src"))));
        const QString f90Lower = fortWs.filePath(QStringLiteral("src/stencil.f90"));
        const QString f90Upper = fortWs.filePath(QStringLiteral("src/helmholtz.F90"));
        for (const auto& [p, prog] : {std::pair{f90Lower, "stencil_prog"}, std::pair{f90Upper, "helmholtz_prog"}}) {
            QFile f(p);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
            f.write(QStringLiteral("program %1\n  implicit none\nend program %1\n").arg(QLatin1String(prog)).toUtf8());
        }
        QStringList elfs, srcs;
        gridlock::ui::discoverWorkspaceTargets(fortWs.path(), &elfs, &srcs);
        QCOMPARE(srcs.size(), 2);
    }

    // 8. Split-pane ProjectWizard template switching, live path synthesis, validation, Ctrl+Shift+N, and MainWindow onboarding.
    {
        QTemporaryDir baseProjectsDir;
        QVERIFY(baseProjectsDir.isValid());

        gridlock::ui::dialogs::ProjectWizard wiz;
        auto* baseEdit = wiz.findChild<QLineEdit*>(QStringLiteral("wizardBaseLocationEdit"));
        auto* nameEdit = wiz.findChild<QLineEdit*>(QStringLiteral("wizardProjectNameEdit"));
        auto* wsEdit = wiz.findChild<QLineEdit*>(QStringLiteral("wizardWorkspaceDirEdit"));
        auto* createBtn = wiz.findChild<QPushButton*>(QStringLiteral("wizardCreateProjectBtn"));
        auto* previewEdit = wiz.findChild<QPlainTextEdit*>(QStringLiteral("wizardFilesPreviewEdit"));
        QVERIFY(baseEdit && nameEdit && wsEdit && createBtn && previewEdit);

        baseEdit->setText(baseProjectsDir.path());
        nameEdit->setText(QStringLiteral("Wave Solver 3D"));
        QCOMPARE(wsEdit->text(), baseProjectsDir.filePath(QStringLiteral("wave_solver_3d")));
        QVERIFY(createBtn->isEnabled());
        QVERIFY(previewEdit->toPlainText().contains(QStringLiteral("CMakeLists.txt")));

        wiz.setSelectedTemplate(gridlock::core::ProjectTemplateId::MpiFortran);
        wiz.setSelectedBuildSystem(gridlock::core::BuildSystemKind::Meson);
        QVERIFY(previewEdit->toPlainText().contains(QStringLiteral("src/main.f90")));
        QVERIFY(previewEdit->toPlainText().contains(QStringLiteral("meson.build")));

        // ExistingBinarySlurm disables Create Project until a real binary path is provided.
        wiz.setSelectedTemplate(gridlock::core::ProjectTemplateId::ExistingBinarySlurm);
        QVERIFY(!createBtn->isEnabled());

        // Switch back to MpiCpp + CMake, scaffold via modal openNewProjectWizard, and verify onboarding.
        gridlock::ui::MainWindow mw;
        mw.resize(1440, 900);
        mw.show();
        QApplication::processEvents();

        auto* newProjAct = mw.findChild<QAction*>(QStringLiteral("file.new_project"));
        QVERIFY(newProjAct != nullptr);
        QCOMPARE(newProjAct->shortcut(), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N));
        QCOMPARE(gridlock::core::ShortcutManager::instance().shortcutForAction(QStringLiteral("file.new_project")),
                 QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N));

        gridlock::ui::CommandPaletteDialog cp(&mw);
        cp.populateFromMainWindow(&mw);
        cp.openWithPrefix(QStringLiteral(">New Project"));
        QVERIFY(cp.resultCount() > 0);
        QCOMPARE(cp.resultItemAt(0).badge, QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N).toString(QKeySequence::NativeText));
        cp.close();

        QTimer::singleShot(0, [&baseProjectsDir]() {
            for (QWidget* top : QApplication::topLevelWidgets()) {
                if (auto* dlg = qobject_cast<gridlock::ui::dialogs::ProjectWizard*>(top)) {
                    dlg->findChild<QLineEdit*>(QStringLiteral("wizardBaseLocationEdit"))->setText(baseProjectsDir.path());
                    dlg->findChild<QLineEdit*>(QStringLiteral("wizardProjectNameEdit"))->setText(QStringLiteral("onboard_mpi"));
                    dlg->findChild<QSpinBox*>(QStringLiteral("wizardRanksSpin"))->setValue(6);
                    dlg->accept();
                }
            }
        });
        newProjAct->trigger();
        QApplication::processEvents();

        const QString expectedRoot = QFileInfo(baseProjectsDir.filePath(QStringLiteral("onboard_mpi"))).canonicalFilePath();
        QCOMPARE(mw.activeWorkspaceDirectory(), expectedRoot);
        QVERIFY(!mw.isDebugSessionActive());
        QVERIFY(mw.projectExplorerWidget() && mw.projectExplorerWidget()->rootPath() == expectedRoot);
        QVERIFY(mw.sourceCodeView() && mw.sourceCodeView()->currentFile().endsWith(QStringLiteral("/src/main.cpp")));
        QVERIFY(!mw.sourceCodeView()->breakpoints().isEmpty());
        mw.close();
    }
}

int main(int argc, char* argv[]) {
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir uiTestConfigDir;
    if (uiTestConfigDir.isValid()) {
        if (qEnvironmentVariableIsEmpty("GRIDLOCK_TEST_CONFIG_DIR")) {
            qputenv("GRIDLOCK_TEST_CONFIG_DIR", uiTestConfigDir.path().toUtf8());
        }
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, uiTestConfigDir.path());
        QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, uiTestConfigDir.path());
    }
    QApplication app(argc, argv);
    app.setAttribute(Qt::AA_Use96Dpi, true);
    TestMainWindowUI tc;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&tc, argc, argv);
}
