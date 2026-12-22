/**
 * @file test_lsp_code_actions_ui.cpp
 * @brief Offscreen editor UI tests for gutter lightbulb non-collision, `Alt+Enter` / Vim `ga`,
 *        `LspCodeActionPopup`, `LspDiagnosticHoverCard` Refactor button, and bidirectional
 *        `workspace/executeCommand` + `workspace/applyEdit` pipelines.
 */

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QtTest>

#include "core/editor/BufferEngine.hpp"
#include "core/lsp/ClangdLspClient.hpp"
#include "core/plugins/PluginHostBridge.hpp"
#include "ui/editor/EditorController.hpp"
#include "ui/editor/EditorGutter.hpp"
#include "ui/editor/EditorViewport.hpp"
#include "ui/views/editor/LspCodeActionPopup.hpp"
#include "ui/views/editor/LspDiagnosticHoverCard.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

using namespace gridlock::core;
using namespace gridlock::core::editor;

class TestLspCodeActionsUi : public QObject {
  Q_OBJECT

 private slots:
  void testGutterLightbulbPopupAndAltEnterVimGa();
  void testExecuteCommandAndServerWorkspaceApplyEditPipeline();
  void testDiagnosticHoverCardRefactorButtonEndToEnd();
  void testBidirectionalApplyTweakDocumentChangesAndSymlinkUri();
};

void TestLspCodeActionsUi::testGutterLightbulbPopupAndAltEnterVimGa() {
  // 1. Standalone EditorGutter stays dedicated to breakpoints (no lightbulb hijacking) and Alt+Enter/ga trigger code actions.
  BufferEngine engine("int a = 1;\nstd::vector<int> v;\nreturn a;\n");
  gridlock::ui::editor::EditorViewport viewport(&engine);
  viewport.resize(640, 240);
  gridlock::ui::editor::EditorGutter gutter(&viewport, &engine);
  gridlock::ui::editor::EditorController controller(&viewport);

  gutter.set_code_action_lines({{1, true}});
  QVERIFY(!gutter.has_code_action_bulb(1));

  const QPoint bpPt = gutter.breakpoint_click_point(1);
  QSignalSpy bulbSpy(&gutter, &gridlock::ui::editor::EditorGutter::codeActionBulbClicked);
  QMouseEvent pressEv(QEvent::MouseButtonPress, QPointF(bpPt), gutter.mapToGlobal(bpPt),
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  QCoreApplication::sendEvent(&gutter, &pressEv);
  QCOMPARE(bulbSpy.count(), 0);
  QVERIFY(gutter.has_breakpoint(1));

  // Verify Alt+Enter and Vim Normal-mode `ga` emit `codeActionRequested`.
  QSignalSpy actionReqSpy(&controller,
                          &gridlock::ui::editor::EditorController::codeActionRequested);
  QKeyEvent altEnterEv(QEvent::KeyPress, Qt::Key_Return, Qt::AltModifier, QString());
  QVERIFY(controller.dispatch_key_press(&altEnterEv));
  QCOMPARE(actionReqSpy.count(), 1);

  controller.set_vim_mode_enabled(true);
  QKeyEvent gKey(QEvent::KeyPress, Qt::Key_G, Qt::NoModifier, QStringLiteral("g"));
  QKeyEvent aKey(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier, QStringLiteral("a"));
  QVERIFY(controller.dispatch_key_press(&gKey));
  QVERIFY(controller.dispatch_key_press(&aKey));
  QCOMPARE(actionReqSpy.count(), 2);

  // 2. End-to-end SourceCodeView + LspCodeActionPopup keyboard Enter application & breakpoint preservation.
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString demoPath = tempDir.filePath(QStringLiteral("quickfix_demo.cpp"));
  const QString demoSrc = QStringLiteral(
      "#include <cstdio>\n"
      "int main() {\n"
      "  std::vector<int> data;\n"
      "  return 0;\n"
      "}\n");
  {
    QFile f(demoPath);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(demoSrc.toUtf8());
  }

  gridlock::ui::SourceCodeView view;
  view.resize(720, 320);
  view.setCurrentFile(demoPath);
  view.setSourceCode(demoSrc);
  view.setBreakpoints({4});  // Breakpoint on `  return 0;` (1-based line 4)
  view.setDiagnostics({LspDiagnostic{
      3, 2, 13, 1, QStringLiteral("no template named 'vector' in namespace 'std'")}});

  QVERIFY(!view.hasCodeActionLightbulbAtLine(3));

  // Test LspCodeActionPopup grouping, navigation skipping section headers, and Enter trigger.
  const auto localActions = lsp_code_action::synthesizeLocalQuickFixes(
      demoPath, demoSrc, LspRange{{2, 2}, {2, 2}}, view.diagnostics());
  QVERIFY(!localActions.isEmpty());

  gridlock::ui::LspCodeActionPopup popup;
  QVector<LspCodeActionItem> mixed = localActions;
  LspCodeActionItem refItem;
  refItem.title = QStringLiteral("Extract variable");
  refItem.kind = QStringLiteral("refactor.extract");
  refItem.category = LspCodeActionCategory::Refactor;
  mixed.append(refItem);

  popup.setActions(mixed);
  // 2 category headers ("QUICK FIX", "REFACTOR") + 2 selectable items = 4 rows.
  QCOMPARE(popup.totalRowCount(), 4);
  QCOMPARE(popup.selectedActionIndex(), 0);
  popup.selectNext();
  QCOMPARE(popup.selectedActionIndex(), 1);
  popup.selectPrevious();
  QCOMPARE(popup.selectedActionIndex(), 0);

  QSignalSpy triggerSpy(&popup, &gridlock::ui::LspCodeActionPopup::actionTriggered);
  QKeyEvent enterKey(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
  QCoreApplication::sendEvent(&popup, &enterKey);
  QCOMPARE(triggerSpy.count(), 1);

  // Apply the quick fix to `SourceCodeView` and verify `#include <vector>` inserted & breakpoint shifted 4 -> 5!
  QVERIFY(view.applyCodeAction(localActions.first()));
  QVERIFY(view.toPlainText().contains(QStringLiteral("#include <vector>\n")));
  QVERIFY(view.breakpoints().contains(5));
  QVERIFY(!view.breakpoints().contains(4));

  // Single undo on SourceCodeView reverts `#include <vector>` and shifts breakpoint 5 -> 4.
  view.undo();
  QCOMPARE(view.toPlainText(), demoSrc);
  QVERIFY(view.breakpoints().contains(4));
}

void TestLspCodeActionsUi::testExecuteCommandAndServerWorkspaceApplyEditPipeline() {
  auto& clangd = ClangdLspClient::instance();
  struct CaptureGuard {
    ClangdLspClient& client;
    ~CaptureGuard() { client.setOutboundCaptureEnabledForTest(false); }
  } guard{clangd};
  clangd.setOutboundCaptureEnabledForTest(true);
  (void)clangd.takeCapturedOutboundMessagesForTest();

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString cppPath = tempDir.filePath(QStringLiteral("refactor_tweak.cpp"));
  const QString initialSrc = QStringLiteral(
      "double computeEnergy(double m, double c) {\n"
      "  auto total = m * c * c;\n"
      "  return total;\n"
      "}\n");
  {
    QFile f(cppPath);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(initialSrc.toUtf8());
  }

  gridlock::ui::SourceCodeView view;
  view.resize(720, 300);
  view.setCurrentFile(cppPath);
  view.setSourceCode(initialSrc);
  view.setBreakpoints({3});  // Breakpoint on `  return total;` (1-based line 3)

  // 1. Parse a clangd Refactor CodeAction carrying `command: { command: "clangd.applyTweak", arguments: [...] }` and no inline `edit`.
  const QByteArray tweakActionJson = R"json([
    {
      "title": "Expand auto type",
      "kind": "refactor.rewrite",
      "command": {
        "title": "Expand auto type",
        "command": "clangd.applyTweak",
        "arguments": [
          {
            "file": "file:///tmp/refactor_tweak.cpp",
            "selection": {"start": {"line": 1, "character": 2}, "end": {"line": 1, "character": 6}},
            "tweakID": "ExpandAutoType"
          }
        ]
      }
    }
  ])json";
  const auto parsed = lsp_code_action::parseCodeActionsResult(
      QJsonDocument::fromJson(tweakActionJson).array());
  QCOMPARE(parsed.size(), 1);
  QCOMPARE(parsed.first().category, LspCodeActionCategory::Refactor);
  QVERIFY(!parsed.first().hasEdit);
  QVERIFY(!parsed.first().needsResolve);
  QCOMPARE(parsed.first().commandId, QStringLiteral("clangd.applyTweak"));
  QCOMPARE(parsed.first().commandArguments.size(), 1);

  // Applying the Refactor CodeAction must dispatch JSON-RPC `workspace/executeCommand` to clangd.
  (void)clangd.takeCapturedOutboundMessagesForTest();
  QVERIFY(view.applyCodeAction(parsed.first()));
  const QVector<QJsonObject> outboundExec = clangd.takeCapturedOutboundMessagesForTest();
  QJsonObject execMsg;
  for (const QJsonObject& m : outboundExec) {
    if (m.value(QStringLiteral("method")).toString() == QStringLiteral("workspace/executeCommand")) {
      execMsg = m;
      break;
    }
  }
  QVERIFY(!execMsg.isEmpty());
  const QJsonObject execParams = execMsg.value(QStringLiteral("params")).toObject();
  QCOMPARE(execParams.value(QStringLiteral("command")).toString(),
           QStringLiteral("clangd.applyTweak"));
  QCOMPARE(execParams.value(QStringLiteral("arguments")).toArray().size(), 1);
  const int execReqId = execMsg.value(QStringLiteral("id")).toInt(-1);
  QVERIFY(execReqId > 0);

  // 2. Simulate clangd sending server-to-client `workspace/applyEdit` request (`id: 77`) followed by `executeCommand` response.
  const QString fileUri = lsp_code_action::toFileUri(cppPath);
  const QJsonObject serverApplyEditReq{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), 77},
      {QStringLiteral("method"), QStringLiteral("workspace/applyEdit")},
      {QStringLiteral("params"),
       QJsonObject{
           {QStringLiteral("label"), QStringLiteral("Expand auto type")},
           {QStringLiteral("edit"),
            QJsonObject{
                {QStringLiteral("changes"),
                 QJsonObject{
                     {fileUri,
                      QJsonArray{
                          QJsonObject{
                              {QStringLiteral("range"), LspRange{{0, 0}, {0, 0}}.toJson()},
                              {QStringLiteral("newText"),
                               QStringLiteral("// Refactored by clangd\n")},
                          },
                          QJsonObject{
                              {QStringLiteral("range"), LspRange{{1, 2}, {1, 6}}.toJson()},
                              {QStringLiteral("newText"), QStringLiteral("double")},
                          },
                      }},
                 }},
            }},
       }},
  };

  QSignalSpy editAppliedSpy(&clangd, &ClangdLspClient::workspaceEditApplied);
  QSignalSpy cmdExecSpy(&clangd, &ClangdLspClient::commandExecuted);

  clangd.processRawOutput(ClangdLspClient::encodeLspMessage(serverApplyEditReq));
  clangd.processRawOutput(ClangdLspClient::encodeLspMessage(QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), execReqId},
      {QStringLiteral("result"), QJsonValue::Null},
  }));

  QCOMPARE(editAppliedSpy.count(), 1);
  QCOMPARE(cmdExecSpy.count(), 1);
  QVERIFY(cmdExecSpy.first().at(2).toBool());

  // Verify JSON-RPC `{ "id": 77, "result": { "applied": true } }` reply was sent back to clangd!
  const QVector<QJsonObject> applyReplies = clangd.takeCapturedOutboundMessagesForTest();
  QJsonObject applyReplyMsg;
  for (const QJsonObject& m : applyReplies) {
    if (m.value(QStringLiteral("id")).toInt(-1) == 77 && !m.contains(QStringLiteral("method"))) {
      applyReplyMsg = m;
      break;
    }
  }
  QVERIFY(!applyReplyMsg.isEmpty());
  QVERIFY(applyReplyMsg
              .value(QStringLiteral("result"))
              .toObject()
              .value(QStringLiteral("applied"))
              .toBool());

  // Verify live SourceCodeView buffer updated in ONE undo transaction and AnchorStore shifted breakpoint 3 -> 4!
  const QString expectedRefactored = QStringLiteral(
      "// Refactored by clangd\n"
      "double computeEnergy(double m, double c) {\n"
      "  double total = m * c * c;\n"
      "  return total;\n"
      "}\n");
  QCOMPARE(view.toPlainText(), expectedRefactored);
  QVERIFY(view.breakpoints().contains(4));
  QVERIFY(!view.breakpoints().contains(3));

  view.undo();
  QCOMPARE(view.toPlainText(), initialSrc);
  QVERIFY(view.breakpoints().contains(3));
}

void TestLspCodeActionsUi::testDiagnosticHoverCardRefactorButtonEndToEnd() {
  auto& clangd = ClangdLspClient::instance();
  struct CaptureGuard {
    ClangdLspClient& client;
    ~CaptureGuard() { client.setOutboundCaptureEnabledForTest(false); }
  } guard{clangd};
  clangd.setOutboundCaptureEnabledForTest(true);
  (void)clangd.takeCapturedOutboundMessagesForTest();

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString cppPath = tempDir.filePath(QStringLiteral("hover_refactor.cpp"));
  const QString src = QStringLiteral(
      "int compute(int x) {\n"
      "  auto y = x * 2;\n"
      "  return y;\n"
      "}\n");
  {
    QFile f(cppPath);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(src.toUtf8());
  }

  plugins::PluginHostBridge bridge;
  gridlock::ui::SourceCodeView view;
  view.setPluginHostBridge(&bridge);
  view.resize(760, 320);
  view.setCurrentFile(cppPath);
  view.setSourceCode(src);
  view.setDiagnostics({LspDiagnostic{
      2, 2, 6, 2, QStringLiteral("use explicit type instead of 'auto' [hicpp-vararg]")}});

  // Show diagnostic hover card on line 2 (`  auto y = x * 2;`).
  view.showDiagnosticHoverCardAtLine(2, QPoint(200, 200));
  gridlock::ui::LspDiagnosticHoverCard* card = view.diagnosticHoverCard();
  QVERIFY(card != nullptr);
  QVERIFY(card->isVisible());
  QVERIFY(card->refactorButton() != nullptr);

  QSignalSpy cardRefactorSpy(card, &gridlock::ui::LspDiagnosticHoverCard::refactorRequested);
  (void)clangd.takeCapturedOutboundMessagesForTest();

  // Click the diagnostic hover card's Refactor button!
  QTest::mouseClick(card->refactorButton(), Qt::LeftButton);
  QCOMPARE(cardRefactorSpy.count(), 1);
  QCOMPARE(cardRefactorSpy.first().at(1).toInt(), 2);
  QCoreApplication::processEvents();
  QVERIFY(!card->isVisible());

  // Verify `textDocument/codeAction` was dispatched (after any pending document sync flush) with
  // `context.only = ["refactor", ...]` and the overlapping diagnostic.
  const QVector<QJsonObject> allOutbound = clangd.takeCapturedOutboundMessagesForTest();
  QVector<QJsonObject> codeActionOutbound;
  for (const QJsonObject& msg : allOutbound) {
    if (msg.value(QStringLiteral("method")).toString() == QStringLiteral("textDocument/codeAction")) {
      codeActionOutbound.push_back(msg);
    }
  }
  QCOMPARE(codeActionOutbound.size(), 1);
  const int caReqId = codeActionOutbound.first().value(QStringLiteral("id")).toInt(-1);
  QVERIFY(caReqId > 0);
  const QJsonObject caContext = codeActionOutbound.first()
                                    .value(QStringLiteral("params"))
                                    .toObject()
                                    .value(QStringLiteral("context"))
                                    .toObject();
  const QJsonArray onlyArr = caContext.value(QStringLiteral("only")).toArray();
  QVERIFY(onlyArr.contains(QStringLiteral("refactor")));
  QCOMPARE(caContext.value(QStringLiteral("diagnostics")).toArray().size(), 1);

  // Feed clangd response containing two Refactor actions; popup must open filtered to Refactor.
  const QJsonObject caResp{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), caReqId},
      {QStringLiteral("result"),
       QJsonArray{
           QJsonObject{
               {QStringLiteral("title"), QStringLiteral("Expand auto type")},
               {QStringLiteral("kind"), QStringLiteral("refactor.rewrite")},
               {QStringLiteral("command"),
                QJsonObject{
                    {QStringLiteral("title"), QStringLiteral("Expand auto type")},
                    {QStringLiteral("command"), QStringLiteral("clangd.applyTweak")},
                    {QStringLiteral("arguments"),
                     QJsonArray{QJsonObject{{QStringLiteral("tweakID"),
                                             QStringLiteral("ExpandAutoType")}}}},
                }},
           },
           QJsonObject{
               {QStringLiteral("title"), QStringLiteral("Extract subexpression 'x * 2'")},
               {QStringLiteral("kind"), QStringLiteral("refactor.extract")},
               {QStringLiteral("command"),
                QJsonObject{
                    {QStringLiteral("title"), QStringLiteral("Extract variable")},
                    {QStringLiteral("command"), QStringLiteral("clangd.applyTweak")},
                    {QStringLiteral("arguments"),
                     QJsonArray{QJsonObject{{QStringLiteral("tweakID"),
                                             QStringLiteral("ExtractVariable")}}}},
                }},
           },
       }},
  };
  clangd.processRawOutput(ClangdLspClient::encodeLspMessage(caResp));
  QVERIFY(view.codeActionPopup() != nullptr);
  QCOMPARE(view.codeActionPopup()->actions().size(), 2);
  QVERIFY(view.codeActionPopup()->categoryFilter() == LspCodeActionCategory::Refactor);

  // Trigger the selected Refactor action from the popup -> must send `workspace/executeCommand`.
  QVERIFY(view.codeActionPopup()->triggerCurrent());
  const QVector<QJsonObject> execOutbound = clangd.takeCapturedOutboundMessagesForTest();
  QCOMPARE(execOutbound.size(), 1);
  QCOMPARE(execOutbound.first().value(QStringLiteral("method")).toString(),
           QStringLiteral("workspace/executeCommand"));

  // Finally verify clear status-bar message emission when clangd returns zero refactorings.
  QSignalSpy statusSpy(&view, &gridlock::ui::SourceCodeView::timepointStatusMessage);
  QVERIFY(view.triggerRefactorAtCursor());
  const QVector<QJsonObject> emptyReq = clangd.takeCapturedOutboundMessagesForTest();
  QCOMPARE(emptyReq.size(), 1);
  const int emptyReqId = emptyReq.first().value(QStringLiteral("id")).toInt(-1);
  clangd.processRawOutput(ClangdLspClient::encodeLspMessage(QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), emptyReqId},
      {QStringLiteral("result"), QJsonArray{}},
  }));
  QCOMPARE(statusSpy.count(), 1);
  QVERIFY(statusSpy.first().at(0).toString().contains(QStringLiteral("No refactorings available")));
}

void TestLspCodeActionsUi::testBidirectionalApplyTweakDocumentChangesAndSymlinkUri() {
  // Verify empty `documentChanges: []` falls through to `changes`.
  const QJsonObject fallbackEditJson{
      {QStringLiteral("documentChanges"), QJsonArray{}},
      {QStringLiteral("changes"),
       QJsonObject{{QStringLiteral("file:///tmp/fallback.cpp"),
                    QJsonArray{QJsonObject{
                        {QStringLiteral("range"),
                         QJsonObject{{QStringLiteral("start"), QJsonObject{{QStringLiteral("line"), 0}, {QStringLiteral("character"), 0}}},
                                     {QStringLiteral("end"), QJsonObject{{QStringLiteral("line"), 0}, {QStringLiteral("character"), 4}}}}},
                        {QStringLiteral("newText"), QStringLiteral("int")},
                    }}}}},
  };
  const LspWorkspaceEdit fallbackParsed = LspWorkspaceEdit::fromJson(fallbackEditJson);
  QCOMPARE(fallbackParsed.totalEditCount(), 1);

  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  QVERIFY(QDir(dir.path()).mkpath(QStringLiteral("dir with spaces")));
  const QString realPath = dir.path() + QStringLiteral("/dir with spaces/tweak.cpp");
  const QString linkPath = dir.path() + QStringLiteral("/link_tweak.cpp");
  const QString initialSrc = QStringLiteral("int f(int x) {\n  auto y = x * 2;\n  return y;\n}\n");
  {
    QFile f(realPath);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write(initialSrc.toUtf8());
  }
  QVERIFY(QFile::link(realPath, linkPath));

  auto& clangd = ClangdLspClient::instance();
  clangd.setOutboundCaptureEnabledForTest(true);
  struct CaptureGuard {
    ClangdLspClient* c;
    ~CaptureGuard() { c->setOutboundCaptureEnabledForTest(false); }
  } guard{&clangd};

  plugins::PluginHostBridge bridge;
  gridlock::ui::SourceCodeView view;
  view.setPluginHostBridge(&bridge);
  view.resize(760, 320);
  view.setCurrentFile(linkPath);
  view.setSourceCode(initialSrc);

  QSignalSpy cmdSpy(&clangd, &ClangdLspClient::commandExecuted);
  QSignalSpy statusSpy(&view, &gridlock::ui::SourceCodeView::timepointStatusMessage);
  (void)clangd.takeCapturedOutboundMessagesForTest();

  // 1. Client dispatches `workspace/executeCommand` (`clangd.applyTweak`) strictly non-blocking.
  QElapsedTimer timer;
  timer.start();
  LspCodeActionItem tweakAction;
  tweakAction.title = QStringLiteral("Expand auto type");
  tweakAction.kind = QStringLiteral("refactor.rewrite");
  tweakAction.commandId = QStringLiteral("clangd.applyTweak");
  tweakAction.commandArguments = QJsonArray{QJsonObject{
      {QStringLiteral("tweakID"), QStringLiteral("ExpandAutoType")},
      {QStringLiteral("file"), QUrl::fromLocalFile(realPath).toString()},
  }};
  QVERIFY(view.applyCodeAction(tweakAction));
  QVERIFY2(timer.elapsed() < 250, "executeCommand must not block the GUI thread");

  const QVector<QJsonObject> execOut = clangd.takeCapturedOutboundMessagesForTest();
  QCOMPARE(execOut.size(), 1);
  QCOMPARE(execOut.first().value(QStringLiteral("method")).toString(),
           QStringLiteral("workspace/executeCommand"));
  const int execReqId = execOut.first().value(QStringLiteral("id")).toInt(-1);
  QVERIFY(execReqId > 0);
  QCOMPARE(cmdSpy.count(), 0);  // Still in flight while server sends `workspace/applyEdit`.

  // 2. Server sends `workspace/applyEdit` with `documentChanges` (`TextDocumentEdit`, `version: null`)
  //    using a percent-encoded `file://` URI BEFORE replying to `workspace/executeCommand`.
  const QString encodedUri = QUrl::fromLocalFile(realPath).toString(QUrl::FullyEncoded);
  QVERIFY(encodedUri.contains(QStringLiteral("%20")));
  const QJsonObject editPayload{
      {QStringLiteral("documentChanges"),
       QJsonArray{QJsonObject{
           {QStringLiteral("textDocument"),
            QJsonObject{{QStringLiteral("uri"), encodedUri}, {QStringLiteral("version"), QJsonValue::Null}}},
           {QStringLiteral("edits"),
            QJsonArray{QJsonObject{
                {QStringLiteral("range"),
                 QJsonObject{{QStringLiteral("start"), QJsonObject{{QStringLiteral("line"), 1}, {QStringLiteral("character"), 2}}},
                             {QStringLiteral("end"), QJsonObject{{QStringLiteral("line"), 1}, {QStringLiteral("character"), 6}}}}},
                {QStringLiteral("newText"), QStringLiteral("int")},
            }}},
       }}},
  };
  const QJsonObject serverApplyEdit{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), 777},
      {QStringLiteral("method"), QStringLiteral("workspace/applyEdit")},
      {QStringLiteral("params"), QJsonObject{{QStringLiteral("label"), QStringLiteral("Expand auto type")},
                                             {QStringLiteral("edit"), editPayload}}},
  };
  QTimer::singleShot(0, [&clangd, serverApplyEdit]() {
    clangd.processRawOutput(ClangdLspClient::encodeLspMessage(serverApplyEdit));
  });
  QTRY_VERIFY(view.toPlainText().contains(QStringLiteral("int y = x * 2;")));

  // Verify client immediately replied `{"applied": true}` to unblock clangd.
  const QVector<QJsonObject> ackOut = clangd.takeCapturedOutboundMessagesForTest();
  bool foundAppliedAck = false;
  for (const QJsonObject& msg : ackOut) {
    if (msg.value(QStringLiteral("id")).toInt(-1) == 777 &&
        msg.value(QStringLiteral("result")).toObject().value(QStringLiteral("applied")).toBool()) {
      foundAppliedAck = true;
      break;
    }
  }
  QVERIFY2(foundAppliedAck, "Expected immediate workspace/applyEdit {applied:true} reply");

  // 3. Server completes `workspace/executeCommand` -> emits `commandExecuted(..., true, "")`.
  clangd.processRawOutput(ClangdLspClient::encodeLspMessage(QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), execReqId},
      {QStringLiteral("result"), QJsonValue::Null},
  }));
  QCOMPARE(cmdSpy.count(), 1);
  QCOMPARE(cmdSpy.first().at(0).toInt(), execReqId);
  QCOMPARE(cmdSpy.first().at(1).toString(), QStringLiteral("clangd.applyTweak"));
  QCOMPARE(cmdSpy.first().at(2).toBool(), true);

  // Verify error response on `workspace/executeCommand` surfaces status-bar feedback.
  QVERIFY(view.applyCodeAction(tweakAction));
  const QVector<QJsonObject> errExecOut = clangd.takeCapturedOutboundMessagesForTest();
  const int errReqId = errExecOut.last().value(QStringLiteral("id")).toInt(-1);
  clangd.processRawOutput(ClangdLspClient::encodeLspMessage(QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), errReqId},
      {QStringLiteral("error"),
       QJsonObject{{QStringLiteral("code"), -32603},
                   {QStringLiteral("message"), QStringLiteral("tweak unavailable")}}},
  }));
  QCOMPARE(statusSpy.count(), 1);
  QVERIFY(statusSpy.first().at(0).toString().contains(QStringLiteral("tweak unavailable")));
}

QTEST_MAIN(TestLspCodeActionsUi)
#include "test_lsp_code_actions_ui.moc"
