/**
 * @file test_ui_docks_dialogs.cpp
 * @brief Regression tests for Preferences/popover state, dock theme/diff preservation,
 *        ServerRackView PC/rank parsing, and console/MPI diagnostics synchronization.
 */

#include "test_ui.hpp"

#include <QKeyEvent>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QTimer>

#include "core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "core/managers/ShortcutManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/GdbConsoleWidget.hpp"
#include "ui/dialogs/preferences/KeybindingsSettingsPage.hpp"
#include "ui/views/RegisterView.hpp"
#include "ui/widgets/ExpressionEvaluatorWidget.hpp"

#define private public
#include "ui/views/ServerRackView.hpp"
#include "ui/widgets/HpcConsoleWidget.hpp"
#include "ui/widgets/MpiDiagnosticsWidget.hpp"
#include "ui/widgets/SpackManager.hpp"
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
}
