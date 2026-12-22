/**
 * @file test_event_point_actions_ui.cpp
 * @brief Offscreen Qt6 tests for:
 *        1. Compact `EventPointEditorDialog` target `QStackedWidget` height on `SourceBreakpoint`.
 *        2. `ExecuteLua` `ScriptFile` (`.lua` via `luaL_dofile`) and `InlineSnippet` execution +
 *           JSON/TOML serialization round-trip.
 *        3. Shared `ActionPipelineEditorWidget` parameter subforms and registry persistence inside
 *           `ExecutionControlDock`'s `Actions` tab.
 */

#include "core/execution_control/ActionPipeline.hpp"
#include "core/execution_control/EventPointRegistry.hpp"
#include "ui/dialogs/debugger/EventPointEditorDialog.hpp"
#include "ui/docks/ExecutionControlDock.hpp"
#include "ui/widgets/debugger/ActionPipelineEditorWidget.hpp"

#include <QApplication>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest/QtTest>

namespace {

using namespace gridlock::core::execution;
using gridlock::ui::ActionPipelineEditorWidget;
using gridlock::ui::EventPointEditorDialog;
using gridlock::ui::ExecutionControlDock;

class EventPointActionsUiTests : public QObject {
  Q_OBJECT

 private slots:
  void testCompactTargetStackGeometry() {
    EventPointRegistry reg;
    EventPointEditorDialog dlg(&reg);
    dlg.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dlg));
    QCoreApplication::processEvents();

    QCOMPARE(dlg.eventType(), EventPointType::SourceBreakpoint);
    QVERIFY(dlg.targetFieldsStack() != nullptr);
    const int sourceHeight = dlg.targetFieldsStack()->height();
    QVERIFY2(sourceHeight > 0 && sourceHeight < 95,
             qPrintable(QStringLiteral("Expected compact SourceBreakpoint stack height < 95 px, got %1 px")
                            .arg(sourceHeight)));

    // Switching to Tracepoint (two inputs) and back to SourceBreakpoint must collapse height again.
    dlg.setEventType(EventPointType::Tracepoint);
    QCoreApplication::processEvents();
    const int traceHeight = dlg.targetFieldsStack()->height();
    QVERIFY(traceHeight >= sourceHeight);

    dlg.setEventType(EventPointType::SourceBreakpoint);
    QCoreApplication::processEvents();
    const int collapsedHeight = dlg.targetFieldsStack()->height();
    QVERIFY2(collapsedHeight > 0 && collapsedHeight < 95,
             qPrintable(QStringLiteral("Expected re-collapsed SourceBreakpoint stack height < 95 px, got %1 px")
                            .arg(collapsedHeight)));
  }

  void testLuaScriptFileAndInlineExecution() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString luaPath = tmpDir.filePath(QStringLiteral("on_hit.lua"));
    const QString markerPath = tmpDir.filePath(QStringLiteral("lua_ran.txt"));

    {
      QFile f(luaPath);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
      const QString script = QStringLiteral(
                                 "local f = assert(io.open(%1, 'w'))\n"
                                 "f:write(tostring(rank) .. ':' .. tostring(hit_number))\n"
                                 "f:close()\n")
                                 .arg(QStringLiteral("\"%1\"").arg(markerPath));
      QVERIFY(f.write(script.toUtf8()) > 0);
    }

    // Verify JSON & TOML round-trip of ScriptFile and InlineSnippet fields.
    EventPointRegistry reg;
    EventPointSpec spec;
    spec.type = EventPointType::SourceBreakpoint;
    spec.file = QStringLiteral("solver.cpp");
    spec.line = 42;
    spec.actions.append(EventAction::executeLuaFile(luaPath));
    spec.actions.append(EventAction::executeLua(QStringLiteral("local x = rank + 1")));
    const uint64_t epId = reg.addEventPoint(spec);
    QVERIFY(epId != 0);

    const QByteArray jsonBytes = reg.exportToJson(QStringLiteral("lua_test"));
    EventPointRegistry jsonRestored;
    QVERIFY(jsonRestored.importFromJson(jsonBytes, true));
    const auto jEp = jsonRestored.eventPoint(epId);
    QVERIFY(jEp.has_value());
    QCOMPARE(jEp->actions.size(), 2);
    QCOMPARE(jEp->actions[0].luaMode, LuaExecutionMode::ScriptFile);
    QCOMPARE(jEp->actions[0].luaScriptPath, luaPath);
    QCOMPARE(jEp->actions[1].luaMode, LuaExecutionMode::InlineSnippet);
    QCOMPARE(jEp->actions[1].payload, QStringLiteral("local x = rank + 1"));

    const QString tomlText = reg.exportToToml(QStringLiteral("lua_test"));
    EventPointRegistry tomlRestored;
    QVERIFY(tomlRestored.importFromToml(tomlText, true));
    const auto tEp = tomlRestored.eventPoint(epId);
    QVERIFY(tEp.has_value());
    QCOMPARE(tEp->actions.size(), 2);
    QCOMPARE(tEp->actions[0].luaMode, LuaExecutionMode::ScriptFile);
    QCOMPARE(tEp->actions[0].luaScriptPath, luaPath);
    QCOMPARE(tEp->actions[1].luaMode, LuaExecutionMode::InlineSnippet);

    // Execute both ScriptFile (luaL_dofile) and InlineSnippet (luaL_dostring) via ActionPipeline.
    ActionPipeline pipeline(&reg);
    TriggerContext ctx;
    ctx.rank = 3;
    ctx.threadId = 1;
    SessionRuntimeContext rt;
    rt.backend = DebuggerBackendKind::GdbMi3;
    rt.hasLuaHost = true;

    const ActionPipelineResult res = pipeline.processHit(epId, ctx, rt);
    QVERIFY(res.fired);
#if defined(GRIDLOCK_HAS_LUA) && GRIDLOCK_HAS_LUA
    QVERIFY(res.executedActions.contains(EventActionKind::ExecuteLua));
    QVERIFY2(res.historyRecord.warnings.isEmpty(),
             qPrintable(res.historyRecord.warnings.join(QStringLiteral("; "))));
    QFile marker(markerPath);
    QVERIFY(marker.open(QIODevice::ReadOnly | QIODevice::Text));
    QCOMPARE(QString::fromUtf8(marker.readAll()).trimmed(), QStringLiteral("3:1"));
#else
    QVERIFY(!res.historyRecord.warnings.isEmpty());
#endif
  }

  void testExecutionControlDockActionsTabParity() {
    EventPointRegistry reg;
    EventPointSpec ep1;
    ep1.type = EventPointType::SourceBreakpoint;
    ep1.file = QStringLiteral("main.cpp");
    ep1.line = 18;
    ep1.actions.append(EventAction::suspend());
    const uint64_t id1 = reg.addEventPoint(ep1);

    EventPointSpec ep2;
    ep2.type = EventPointType::SourceBreakpoint;
    ep2.file = QStringLiteral("solver.cpp");
    ep2.line = 99;
    ep2.actions.append(EventAction::suspend());
    const uint64_t id2 = reg.addEventPoint(ep2);

    ExecutionControlDock dock(&reg);
    dock.resize(960, 720);
    dock.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dock));
    QVERIFY(dock.focusEventPoint(id1));
    QVERIFY(dock.detailTabs() != nullptr);
    dock.detailTabs()->setCurrentIndex(3);  // Actions tab
    QCoreApplication::processEvents();

    ActionPipelineEditorWidget* editor = dock.actionPipelineEditor();
    QVERIFY(editor != nullptr);

    // 1. Execute Lua script: defaults to ScriptFile with path input + Browse... button.
    editor->setActionChecked(EventActionKind::ExecuteLua, true);
    QCoreApplication::processEvents();
    QVERIFY(editor->paramRow(EventActionKind::ExecuteLua)->isVisible());
    QCOMPARE(editor->luaMode(), LuaExecutionMode::ScriptFile);
    QVERIFY(editor->luaScriptPathEdit()->isVisible());
    QVERIFY(editor->luaBrowseButton()->isVisible());
    QVERIFY(!editor->luaInlineEdit()->isVisible());

    editor->luaScriptPathEdit()->setText(QStringLiteral("/tmp/rank_hook.lua"));
    emit editor->luaScriptPathEdit()->editingFinished();
    QVERIFY(editor->luaArgsEdit() != nullptr);
    QVERIFY(editor->luaAddVariableButton() != nullptr);
    editor->luaArgsEdit()->setText(QStringLiteral("residual=err, idx=i"));
    emit editor->luaArgsEdit()->editingFinished();
    QCoreApplication::processEvents();

    // 2. Run debugger commands.
    editor->setActionChecked(EventActionKind::RunDebuggerCommands, true);
    QCoreApplication::processEvents();
    QVERIFY(editor->paramRow(EventActionKind::RunDebuggerCommands)->isVisible());
    editor->debuggerCommandsEdit()->setText(QStringLiteral("bt 4; info locals"));
    emit editor->debuggerCommandsEdit()->editingFinished();

    // 3. Capture memory (address + bytes).
    editor->setActionChecked(EventActionKind::CaptureMemory, true);
    QCoreApplication::processEvents();
    QVERIFY(editor->paramRow(EventActionKind::CaptureMemory)->isVisible());
    editor->memoryExprEdit()->setText(QStringLiteral("0x7fff1000"));
    emit editor->memoryExprEdit()->editingFinished();
    editor->memoryBytesSpin()->setValue(512);

    // 4. Enable / Disable event point.
    editor->setActionChecked(EventActionKind::EnableEventPoint, true);
    editor->setActionChecked(EventActionKind::DisableEventPoint, true);
    QCoreApplication::processEvents();
    QVERIFY(editor->paramRow(EventActionKind::EnableEventPoint)->isVisible());
    QVERIFY(editor->paramRow(EventActionKind::DisableEventPoint)->isVisible());
    QVERIFY(editor->enableTargetCombo()->count() >= 2);
    editor->enableTargetCombo()->setCurrentIndex(1);
    editor->disableTargetCombo()->setCurrentIndex(1);
    QCoreApplication::processEvents();

    // Verify all parameters persisted directly into EventPointRegistry for id1.
    const auto persisted = reg.eventPoint(id1);
    QVERIFY(persisted.has_value());
    bool sawLua = false, sawCmds = false, sawMem = false, sawEnable = false, sawDisable = false;
    for (const auto& a : persisted->actions) {
      if (a.kind == EventActionKind::ExecuteLua) {
        sawLua = true;
        QCOMPARE(a.luaMode, LuaExecutionMode::ScriptFile);
        QCOMPARE(a.luaScriptPath, QStringLiteral("/tmp/rank_hook.lua"));
        QCOMPARE(a.luaArgs.size(), 2);
        QCOMPARE(a.luaArgs[0].name, QStringLiteral("residual"));
        QCOMPARE(a.luaArgs[0].expression, QStringLiteral("err"));
        QCOMPARE(a.luaArgs[1].name, QStringLiteral("idx"));
        QCOMPARE(a.luaArgs[1].expression, QStringLiteral("i"));
      } else if (a.kind == EventActionKind::RunDebuggerCommands) {
        sawCmds = true;
        QCOMPARE(a.commands, QStringList({QStringLiteral("bt 4"), QStringLiteral("info locals")}));
      } else if (a.kind == EventActionKind::CaptureMemory) {
        sawMem = true;
        QCOMPARE(a.payload, QStringLiteral("0x7fff1000"));
        QCOMPARE(a.captureByteCount, uint64_t{512});
      } else if (a.kind == EventActionKind::EnableEventPoint) {
        sawEnable = true;
        QCOMPARE(a.targetEventPointId, id2);
      } else if (a.kind == EventActionKind::DisableEventPoint) {
        sawDisable = true;
        QCOMPARE(a.targetEventPointId, id2);
      }
    }
    QVERIFY(sawLua);
    QVERIFY(sawCmds);
    QVERIFY(sawMem);
    QVERIFY(sawEnable);
    QVERIFY(sawDisable);
  }
};

}  // namespace

int run_event_point_actions_ui(int argc, char** argv) {
  EventPointActionsUiTests tc;
  return QTest::qExec(&tc, argc, argv);
}
#include "test_event_point_actions_ui.moc"
