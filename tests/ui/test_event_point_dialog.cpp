/**
 * @file test_event_point_dialog.cpp
 * @brief Offscreen Qt6 UI tests for `EventPointEditorDialog` (dynamic type target fields,
 *        tracepoint non-stopping defaults, trigger scopes, 10 on-hit actions, live preview,
 *        clipboard snippet export, `BackendCapabilities` gating, and coordinator rank sync).
 */

#include "core/execution_control/BackendCapabilities.hpp"
#include "core/execution_control/EventPointRegistry.hpp"
#include "core/hpc/IBackendCoordinator.hpp"
#include "ui/dialogs/debugger/EventPointEditorDialog.hpp"
#include "ui/docks/ExecutionControlDock.hpp"
#include "ui/mainwindow/MainWindow.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QLineEdit>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QRadioButton>
#include <QScreen>
#include <QScrollArea>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QTemporaryDir>
#include <QtTest/QtTest>

namespace {

using namespace gridlock::core::execution;

class SpyCoordinator final : public IBackendCoordinator {
  Q_OBJECT

 public:
  explicit SpyCoordinator(QObject* parent = nullptr) : IBackendCoordinator(parent) {}

  void stepOver(int) override {}
  void stepInto(int) override {}
  void stepInstruction(int) override {}
  void continueExecution(int) override {}
  void pauseExecution(int) override {}
  void evaluateExpression(int, const QString&) override {}
  void terminateSession() override {}
  void readMemory(int, const QString&, int) override {}
  void launchParallelSession(const QString&, int) override {}
  void clearBreakpoints() override {}
  QString activeEngineName() const override { return QStringLiteral("gdb"); }
  qint64 pidForRank(int) const override { return 12345; }
  bool attachToProcess(qint64) override { return true; }
  QString currentBinaryPath() const override { return {}; }
  int processCount() const override { return 8; }

  void setBreakpoint(const QString& file, int line, const QString& condition, int rankFilter) override {
    bpCalls.append({file, line, condition, rankFilter});
  }
  void setSymbolicBreakpoint(const QString& symbol, const QString& condition, int rankFilter,
                             bool pending) override {
    symCalls.append({symbol, condition, rankFilter, pending});
  }
  void setDataWatchpoint(const QString& expression, WatchpointAccessMode mode, int rankFilter) override {
    wpCalls.append({expression, mode, rankFilter});
  }
  void insertCatchpoint(const CatchpointSpec& spec) override { catchCalls.append(spec); }

  struct BpCall {
    QString file;
    int line = 0;
    QString condition;
    int rankFilter = -1;
  };
  struct SymCall {
    QString symbol;
    QString condition;
    int rankFilter = -1;
    bool pending = true;
  };
  struct WpCall {
    QString expr;
    WatchpointAccessMode mode = WatchpointAccessMode::Write;
    int rankFilter = -1;
  };

  QVector<BpCall> bpCalls;
  QVector<SymCall> symCalls;
  QVector<WpCall> wpCalls;
  QVector<CatchpointSpec> catchCalls;
};

}  // namespace

class TestEventPointDialog : public QObject {
  Q_OBJECT

 private slots:
  void testTriggerScopeActionsLivePreviewAndBackendCapabilities() {
    EventPointRegistry reg;
    gridlock::ui::EventPointEditorDialog dlg(&reg);
    SessionRuntimeContext gdbAttached{DebuggerBackendKind::GdbMi3, true, false, true, 8};
    dlg.setRuntimeContext(gdbAttached);
    dlg.show();

    dlg.setEventType(EventPointType::SourceBreakpoint);
    dlg.setTargetInputText(QStringLiteral("main.cpp:18"));
    QCOMPARE(dlg.previewHeadlineText(), QStringLiteral("Source breakpoint · main.cpp:18"));
    QVERIFY(dlg.previewSublineText().contains(QStringLiteral("All ranks")));
    QVERIFY(dlg.previewSublineText().contains(QStringLiteral("1 configured action")));

    // Selected ranks + extra actions update live Configuration preview
    dlg.setSelectedRanksSpec(QStringLiteral("0-7"));
    QVERIFY(dlg.selectedRanksRadio() != nullptr && dlg.selectedRanksRadio()->isChecked());
    QVERIFY(dlg.selectedRanksEdit() != nullptr && dlg.selectedRanksEdit()->isEnabled());

    dlg.setActionChecked(EventActionKind::LogMessage, true);
    dlg.setActionChecked(EventActionKind::CreateCheckpoint, true);
    QVERIFY(dlg.previewSublineText().contains(QStringLiteral("0-7")));
    QVERIFY(dlg.previewSublineText().contains(QStringLiteral("3 configured actions")));

    // Copy example configuration snippet
    QVERIFY(dlg.copyExampleConfigButton() != nullptr);
    dlg.copyExampleConfigButton()->click();
    QVERIFY(!dlg.lastCopiedSnippet().isEmpty());
    QVERIFY(dlg.lastCopiedSnippet().contains(QStringLiteral("main.cpp")));

    // BackendCapabilities: LLDB / detached session disables `Create checkpoint` & `syscall` catchpoints
    SessionRuntimeContext lldbCtx{DebuggerBackendKind::LldbDap, true, false, false, 4};
    dlg.setRuntimeContext(lldbCtx);

    QCheckBox* ckptCheck = dlg.actionCheckBox(EventActionKind::CreateCheckpoint);
    QVERIFY(ckptCheck != nullptr);
    QVERIFY2(!ckptCheck->isEnabled(), "Create checkpoint must be disabled on LLDB");
    QVERIFY(!ckptCheck->isChecked());

    QCheckBox* luaCheck = dlg.actionCheckBox(EventActionKind::ExecuteLua);
    QVERIFY(luaCheck != nullptr && !luaCheck->isEnabled());

    dlg.setEventType(EventPointType::Catchpoint);
    auto* model = qobject_cast<QStandardItemModel*>(dlg.catchKindCombo()->model());
    QVERIFY(model != nullptr);
    const int syscallIdx = dlg.catchKindCombo()->findText(QStringLiteral("syscall"), Qt::MatchContains);
    QVERIFY(syscallIdx >= 0);
    QVERIFY2(!(model->item(syscallIdx)->flags() & Qt::ItemIsEnabled),
             "syscall catchpoint option must be disabled when BackendCapabilities::syscallCatchpoints is false");
  }

  void testConfirmInsertsSpecIntoRegistryAndSyncsAcrossActiveRanks() {
    EventPointRegistry reg;
    SpyCoordinator spy;

    // 1. Watchpoint scoped to ranks 0-3 -> inserts into registry & syncs across ranks 0..3
    {
      gridlock::ui::EventPointEditorDialog dlg(&reg, &spy);
      dlg.setEventType(EventPointType::Watchpoint);
      dlg.setTargetInputText(QStringLiteral("residual_norm"));
      dlg.watchAccessCombo()->setCurrentIndex(2);  // Read/Write
      dlg.setSelectedRanksSpec(QStringLiteral("0-3"));
      dlg.setActionChecked(EventActionKind::CaptureStack, true);
      dlg.accept();

      QCOMPARE(dlg.result(), int(QDialog::Accepted));
      const uint64_t id = dlg.createdEventPointId();
      QVERIFY(id > 0);
      const auto stored = reg.eventPoint(id);
      QVERIFY(stored.has_value());
      QCOMPARE(stored->type, EventPointType::Watchpoint);
      QCOMPARE(stored->watchExpression, QStringLiteral("residual_norm"));
      QCOMPARE(stored->watchAccess, IBackendCoordinator::WatchpointAccessMode::ReadWrite);
      QCOMPARE(stored->scope.kind, TriggerScopeKind::RankRange);
      QCOMPARE(stored->scope.rangeStart, 0);
      QCOMPARE(stored->scope.rangeEnd, 3);
      QCOMPARE(spy.wpCalls.size(), 4);
      QCOMPARE(spy.wpCalls[0].rankFilter, 0);
      QCOMPARE(spy.wpCalls[3].rankFilter, 3);
    }

    // 2. Source breakpoint on All ranks -> syncs with rankFilter == -1
    {
      gridlock::ui::EventPointEditorDialog dlg(&reg, &spy);
      dlg.setEventType(EventPointType::SourceBreakpoint);
      dlg.setTargetInputText(QStringLiteral("solver.cpp:248"));
      dlg.setConditionText(QStringLiteral("iter > 50"));
      dlg.setAllRanksScope();
      dlg.accept();

      QCOMPARE(dlg.result(), int(QDialog::Accepted));
      QCOMPARE(spy.bpCalls.size(), 1);
      QCOMPARE(spy.bpCalls.front().file, QStringLiteral("solver.cpp"));
      QCOMPARE(spy.bpCalls.front().line, 248);
      QCOMPARE(spy.bpCalls.front().condition, QStringLiteral("iter > 50"));
      QCOMPARE(spy.bpCalls.front().rankFilter, -1);
    }

    if (const QByteArray snapPath = qgetenv("GRIDLOCK_CAPTURE_EVENT_DIALOG_PNG"); !snapPath.isEmpty()) {
      QTemporaryDir cfgDir;
      qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
      gridlock::ui::MainWindow mw;
      mw.resize(1600, 960);
      mw.show();
      gridlock::ui::EventPointEditorDialog snapDlg(&reg, nullptr, &mw);
      snapDlg.setEventType(EventPointType::SourceBreakpoint);
      snapDlg.setTargetInputText(QStringLiteral("main.cpp:18"));
      snapDlg.resize(500, 650);
      snapDlg.show();
      QApplication::processEvents();
      QTest::qWait(25);
      QPixmap canvas = mw.grab();
      QPainter p(&canvas);
      p.fillRect(canvas.rect(), QColor(0, 0, 0, 110));
      const QPixmap dlgPx = snapDlg.grab();
      p.drawPixmap((canvas.width() - dlgPx.width()) / 2, (canvas.height() - dlgPx.height()) / 2, dlgPx);
      QVERIFY(canvas.save(QString::fromUtf8(snapPath), "PNG"));
    }
  }

  void testExpandRankTargetsEmptyForOutOfRangeAndMpiKindData() {
    SpyCoordinator spy;  // processCount() == 8 (ranks 0..7)
    QCOMPARE(gridlock::ui::EventPointEditorDialog::expandRankTargets(TriggerScope::allRanks(), &spy),
             QVector<int>{-1});
    QVERIFY(gridlock::ui::EventPointEditorDialog::expandRankTargets(TriggerScope::rankRange(10, 15), &spy).isEmpty());
    QVERIFY(gridlock::ui::EventPointEditorDialog::expandRankTargets(TriggerScope::rankList({9, 12}), &spy).isEmpty());
    QCOMPARE(gridlock::ui::EventPointEditorDialog::expandRankTargets(TriggerScope::rankList({2, 5, 99}), &spy),
             (QVector<int>{2, 5}));

    EventPointRegistry reg;
    gridlock::ui::EventPointEditorDialog dlg(&reg, &spy);
    dlg.setEventType(EventPointType::MpiEvent);
    auto* kindCombo = dlg.mpiKindCombo();
    QVERIFY(kindCombo != nullptr);
    const int finIdx = kindCombo->findData(static_cast<int>(MpiEventKind::FinalizeReached));
    QVERIFY(finIdx >= 0);
    kindCombo->setCurrentIndex(finIdx);
    QCOMPARE(dlg.buildSpec().mpiKind, MpiEventKind::FinalizeReached);
  }

  void testScrollAreaInlineValidationAndCopyFeedback() {
    EventPointRegistry reg;
    gridlock::ui::EventPointEditorDialog dlg(&reg);
    dlg.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dlg));
    QApplication::processEvents();

    // UX-088: Form body is wrapped in a resizable QScrollArea between pinned header and footer.
    QScrollArea* scroll = dlg.formScrollArea();
    QVERIFY(scroll != nullptr);
    QCOMPARE(scroll->objectName(), QStringLiteral("eventPointFormScrollArea"));
    QVERIFY(scroll->widgetResizable());
    QVERIFY(scroll->isAncestorOf(dlg.targetFieldsStack()));
    QVERIFY(scroll->isAncestorOf(dlg.actionPipelineEditor()));
    QVERIFY(!scroll->isAncestorOf(dlg.createButton()));
    QVERIFY(!scroll->isAncestorOf(dlg.validationLabel()));

    // Expanding several action subforms must never grow the dialog past avail.height() - 48.
    dlg.setActionChecked(EventActionKind::LogMessage, true);
    dlg.setActionChecked(EventActionKind::ExecuteLua, true);
    dlg.setActionChecked(EventActionKind::RunDebuggerCommands, true);
    dlg.setActionChecked(EventActionKind::CaptureMemory, true);
    QApplication::processEvents();
    if (QScreen* scr = dlg.screen() ? dlg.screen() : QGuiApplication::primaryScreen();
        scr && scr->availableGeometry().isValid()) {
      const int maxAllowed = (std::max)(360, scr->availableGeometry().height() - 48);
      QVERIFY2(dlg.height() <= maxAllowed,
               qPrintable(QStringLiteral("Expected dialog height <= %1, got %2")
                              .arg(maxAllowed).arg(dlg.height())));
    }

    // UX-089: Submitting with an empty target displays inline validation instead of failing silently.
    dlg.setEventType(EventPointType::SourceBreakpoint);
    dlg.setTargetInputText(QString());
    QVERIFY(dlg.validationLabel() != nullptr);
    QVERIFY(dlg.validationLabel()->isHidden());
    dlg.accept();
    QCOMPARE(dlg.createdEventPointId(), uint64_t{0});
    QVERIFY(!dlg.validationLabel()->isHidden());
    QVERIFY(!dlg.validationLabel()->text().trimmed().isEmpty());

    // Entering a valid target clears the validation banner.
    dlg.setTargetInputText(QStringLiteral("solver.cpp:42"));
    QVERIFY(dlg.validationLabel()->isHidden());

    // UX-089: Clicking "Copy example configuration" flashes "Copied!" feedback.
    QVERIFY(dlg.copyExampleConfigButton() != nullptr);
    dlg.copyExampleConfigButton()->click();
    QCOMPARE(dlg.copyExampleConfigButton()->text(), QStringLiteral("Copied!"));
    QVERIFY(!dlg.lastCopiedSnippet().isEmpty());
  }
};

int run_event_point_dialog(int argc, char** argv) {
  TestEventPointDialog tc;
  return QTest::qExec(&tc, argc, argv);
}
#include "test_event_point_dialog.moc"
