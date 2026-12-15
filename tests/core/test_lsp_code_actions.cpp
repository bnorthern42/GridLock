/**
 * @file test_lsp_code_actions.cpp
 * @brief Unit and offscreen widget tests for LSP `textDocument/codeAction`, `codeAction/resolve`,
 *        transactional multi-file `WorkspaceEditApplier`, Piece Table undo grouping, `AnchorStore`
 *        breakpoint line preservation, gutter lightbulb non-collision, and `Alt+Enter` / Vim `ga`.
 */

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QToolButton>
#include <QtTest>

#include "core/editor/AnchorStore.hpp"
#include "core/editor/BufferEngine.hpp"
#include "core/lsp/ClangdLspClient.hpp"
#include "core/lsp/FortlsLspClient.hpp"
#include "core/lsp/WorkspaceEditApplier.hpp"
#include "ui/editor/EditorController.hpp"
#include "ui/editor/EditorGutter.hpp"
#include "ui/editor/EditorViewport.hpp"
#include "ui/views/editor/LspCodeActionPopup.hpp"
#include "ui/views/editor/LspDiagnosticHoverCard.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

using namespace gridlock::core;
using namespace gridlock::core::editor;

class TestLspCodeActions : public QObject {
  Q_OBJECT

 private slots:
  void testClientCapabilitiesAndRequestSerialization();
  void testParseCodeActionsLegacyCommandsAndResolve();
  void testMultiFileWorkspaceEditUndoGroupingAndAnchorPreservation();
  void testWorkspaceEditVersionMismatchAbortsTransactionally();
  void testGutterLightbulbPopupAndAltEnterVimGa();
  void testExecuteCommandAndServerWorkspaceApplyEditPipeline();
  void testDiagnosticHoverCardRefactorButtonEndToEnd();
  void testBidirectionalApplyTweakDocumentChangesAndSymlinkUri();
};

void TestLspCodeActions::testClientCapabilitiesAndRequestSerialization() {
  for (const QJsonObject& caps : {ClangdLspClient::buildInitializeCapabilitiesJson(),
                                  FortlsLspClient::buildInitializeCapabilitiesJson()}) {
    const QJsonObject td = caps.value(QStringLiteral("textDocument")).toObject();
    const QJsonObject ca = td.value(QStringLiteral("codeAction")).toObject();
    QVERIFY(!ca.isEmpty());
    QVERIFY(ca.value(QStringLiteral("isPreferredSupport")).toBool());
    QVERIFY(ca.value(QStringLiteral("dataSupport")).toBool());

    const QJsonArray resolveProps = ca.value(QStringLiteral("resolveSupport"))
                                        .toObject()
                                        .value(QStringLiteral("properties"))
                                        .toArray();
    QVERIFY(resolveProps.contains(QStringLiteral("edit")));
    QVERIFY(resolveProps.contains(QStringLiteral("command")));

    const QJsonArray kinds = ca.value(QStringLiteral("codeActionLiteralSupport"))
                                 .toObject()
                                 .value(QStringLiteral("codeActionKind"))
                                 .toObject()
                                 .value(QStringLiteral("valueSet"))
                                 .toArray();
    QVERIFY(kinds.contains(QStringLiteral("quickfix")));
    QVERIFY(kinds.contains(QStringLiteral("refactor")));
    QVERIFY(kinds.contains(QStringLiteral("source")));
    QVERIFY(kinds.contains(QStringLiteral("source.organizeImports")));

    const QJsonObject ws = caps.value(QStringLiteral("workspace")).toObject();
    QVERIFY(ws.value(QStringLiteral("applyEdit")).toBool());
    QVERIFY(ws.contains(QStringLiteral("executeCommand")));
    const QJsonObject wsEdit = ws.value(QStringLiteral("workspaceEdit")).toObject();
    QVERIFY(wsEdit.value(QStringLiteral("documentChanges")).toBool());
  }

  QVector<LspDiagnostic> diags = {
      LspDiagnostic{2, 4, 10, 1, QStringLiteral("no member named 'vector' in namespace 'std'")},
      LspDiagnostic{9, 0, 5, 2, QStringLiteral("unused variable 'tmp'")},
  };
  const LspRange cursorOnLine2{{1, 6}, {1, 6}};
  const QJsonObject req =
      lsp_code_action::buildCodeActionRequestJson(42, QStringLiteral("/tmp/demo.cpp"),
                                                  cursorOnLine2, diags);
  QCOMPARE(req.value(QStringLiteral("id")).toInt(), 42);
  QCOMPARE(req.value(QStringLiteral("method")).toString(),
           QStringLiteral("textDocument/codeAction"));
  const QJsonArray ctxDiags = req.value(QStringLiteral("params"))
                                  .toObject()
                                  .value(QStringLiteral("context"))
                                  .toObject()
                                  .value(QStringLiteral("diagnostics"))
                                  .toArray();
  QCOMPARE(ctxDiags.size(), 1);
  QCOMPARE(ctxDiags.first().toObject().value(QStringLiteral("message")).toString(),
           QStringLiteral("no member named 'vector' in namespace 'std'"));
}

void TestLspCodeActions::testParseCodeActionsLegacyCommandsAndResolve() {
  const QByteArray responsePayload = R"json([
    {
      "title": "Organize #include directives",
      "kind": "source.organizeImports",
      "data": {"actionId": "org-1"}
    },
    {
      "title": "Extract function 'computeStencil'",
      "kind": "refactor.extract",
      "edit": {
        "changes": {
          "file:///tmp/stencil.cpp": [
            {
              "range": {"start": {"line": 4, "character": 0}, "end": {"line": 4, "character": 0}},
              "newText": "void computeStencil();\n"
            }
          ]
        }
      }
    },
    {
      "title": "Legacy clangd tweak command",
      "command": "clangd.applyTweak",
      "arguments": [{"tweakId": "ExpandAutoType"}]
    },
    {
      "title": "Add #include <vector>",
      "kind": "quickfix",
      "isPreferred": true,
      "edit": {
        "documentChanges": [
          {
            "textDocument": {"uri": "file:///tmp/stencil.cpp", "version": 2},
            "edits": [
              {
                "range": {"start": {"line": 0, "character": 0}, "end": {"line": 0, "character": 0}},
                "newText": "#include <vector>\n"
              }
            ]
          }
        ]
      }
    },
    {
      "title": "Disabled unavailable refactor",
      "kind": "refactor.inline",
      "disabled": {"reason": "Cannot inline recursive call"}
    }
  ])json";

  const QJsonDocument doc = QJsonDocument::fromJson(responsePayload);
  QVERIFY(doc.isArray());

  const QVector<LspCodeActionItem> parsed = lsp_code_action::parseCodeActionsResult(doc.array());
  QCOMPARE(parsed.size(), 4);

  // Sorted order: Preferred QuickFix -> Legacy QuickFix -> Refactor -> SourceAction.
  QCOMPARE(parsed.at(0).title, QStringLiteral("Add #include <vector>"));
  QCOMPARE(parsed.at(0).category, LspCodeActionCategory::QuickFix);
  QVERIFY(parsed.at(0).isPreferred);
  QVERIFY(parsed.at(0).hasEdit);
  QVERIFY(!parsed.at(0).needsResolve);
  QCOMPARE(parsed.at(0).edit.documentEdits.first().expectedVersion.value_or(-1), 2);
  QVERIFY(parsed.at(0).previewTooltip().contains(QStringLiteral("#include <vector>")));

  QCOMPARE(parsed.at(1).title, QStringLiteral("Legacy clangd tweak command"));
  QVERIFY(parsed.at(1).isLegacyCommand);
  QCOMPARE(parsed.at(1).commandId, QStringLiteral("clangd.applyTweak"));
  QCOMPARE(parsed.at(1).category, LspCodeActionCategory::QuickFix);

  QCOMPARE(parsed.at(2).title, QStringLiteral("Extract function 'computeStencil'"));
  QCOMPARE(parsed.at(2).category, LspCodeActionCategory::Refactor);
  QVERIFY(parsed.at(2).hasEdit);

  QCOMPARE(parsed.at(3).title, QStringLiteral("Organize #include directives"));
  QCOMPARE(parsed.at(3).category, LspCodeActionCategory::SourceAction);
  QVERIFY(!parsed.at(3).hasEdit);
  QVERIFY(parsed.at(3).needsResolve);

  // Verify deferred `codeAction/resolve` merging populates `edit` and clears `needsResolve`.
  const QJsonObject resolveReq = lsp_code_action::buildCodeActionResolveRequestJson(99, parsed.at(3));
  QCOMPARE(resolveReq.value(QStringLiteral("method")).toString(),
           QStringLiteral("codeAction/resolve"));

  const QByteArray resolvedJson = R"json({
    "title": "Organize #include directives",
    "kind": "source.organizeImports",
    "edit": {
      "changes": {
        "file:///tmp/stencil.cpp": [
          {
            "range": {"start": {"line": 0, "character": 0}, "end": {"line": 2, "character": 0}},
            "newText": "#include <algorithm>\n#include <vector>\n"
          }
        ]
      }
    }
  })json";
  const LspCodeActionItem merged = lsp_code_action::mergeResolvedCodeAction(
      parsed.at(3), QJsonDocument::fromJson(resolvedJson).object());
  QVERIFY(merged.hasEdit);
  QVERIFY(!merged.needsResolve);
  QCOMPARE(merged.edit.totalEditCount(), 1);
}

void TestLspCodeActions::testMultiFileWorkspaceEditUndoGroupingAndAnchorPreservation() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());

  const QString cppPath = tempDir.filePath(QStringLiteral("solver.cpp"));
  const QString hppPath = tempDir.filePath(QStringLiteral("solver.hpp"));

  const QByteArray initialCpp =
      "#include \"solver.hpp\"\n"
      "\n"
      "int computeSum() {\n"
      "  auto sum = 42;\n"
      "  return sum;\n"
      "}\n";
  const QByteArray initialHpp =
      "#pragma once\n"
      "\n"
      "int computeSum();\n";

  {
    QFile fCpp(cppPath);
    QVERIFY(fCpp.open(QIODevice::WriteOnly));
    QCOMPARE(fCpp.write(initialCpp), initialCpp.size());
  }
  {
    QFile fHpp(hppPath);
    QVERIFY(fHpp.open(QIODevice::WriteOnly));
    QCOMPARE(fHpp.write(initialHpp), initialHpp.size());
  }

  BufferEngine openEngine(std::string_view(initialCpp.constData(),
                                           static_cast<size_t>(initialCpp.size())));
  // Place a breakpoint anchor on 0-based line 4 (`  return sum;`) and a bookmark on line 2 (`int computeSum() {`).
  const AnchorId bpAnchor = openEngine.create_anchor(
      openEngine.line_range(4).start_byte, Gravity::Right, AnchorCategory::Breakpoint);
  const AnchorId bmAnchor = openEngine.create_anchor(
      openEngine.line_range(2).start_byte, Gravity::Right, AnchorCategory::Extmark);
  QCOMPARE(openEngine.offset_to_point(*openEngine.anchor_offset(bpAnchor)).line, size_t{4});
  QCOMPARE(openEngine.offset_to_point(*openEngine.anchor_offset(bmAnchor)).line, size_t{2});

  const QString cppUri = lsp_code_action::toFileUri(cppPath);
  const QString hppUri = lsp_code_action::toFileUri(hppPath);
  const QString normCpp = lsp_code_action::normalizeUriOrPath(cppPath);

  const QJsonObject wsEditJson{
      {QStringLiteral("documentChanges"),
       QJsonArray{
           QJsonObject{
               {QStringLiteral("textDocument"),
                QJsonObject{{QStringLiteral("uri"), cppUri}, {QStringLiteral("version"), 3}}},
               {QStringLiteral("edits"),
                QJsonArray{
                    // Insert two #include lines after line 0.
                    QJsonObject{
                        {QStringLiteral("range"),
                         LspRange{{1, 0}, {1, 0}}.toJson()},
                        {QStringLiteral("newText"),
                         QStringLiteral("#include <numeric>\n#include <vector>\n")},
                    },
                    // Modernize `auto` -> `int` on line 3 (`  auto sum = 42;`).
                    QJsonObject{
                        {QStringLiteral("range"),
                         LspRange{{3, 2}, {3, 6}}.toJson()},
                        {QStringLiteral("newText"), QStringLiteral("int")},
                    },
                }},
           },
           QJsonObject{
               {QStringLiteral("textDocument"),
                QJsonObject{{QStringLiteral("uri"), hppUri},
                            {QStringLiteral("version"), QJsonValue::Null}}},
               {QStringLiteral("edits"),
                QJsonArray{
                    QJsonObject{
                        {QStringLiteral("range"),
                         LspRange{{3, 0}, {3, 0}}.toJson()},
                        {QStringLiteral("newText"), QStringLiteral("int computeProduct();\n")},
                    },
                }},
           },
       }},
  };

  const LspWorkspaceEdit wsEdit = LspWorkspaceEdit::fromJson(wsEditJson);
  QCOMPARE(wsEdit.documentEdits.size(), 2);
  QCOMPARE(wsEdit.totalEditCount(), 3);

  const size_t undoDepthBefore = openEngine.history().undo_depth();
  const auto res = WorkspaceEditApplier::apply(
      wsEdit, [&](const QString& path) -> WorkspaceEditApplier::OpenBufferTarget {
        if (path == normCpp) return {&openEngine, 3};
        return {nullptr, std::nullopt};
      });

  QVERIFY2(res.success, qPrintable(res.errorMessage));
  QCOMPARE(res.appliedEditCount, 3);
  QCOMPARE(res.modifiedFiles.size(), 2);
  QCOMPARE(res.modifiedDiskFiles.size(), 1);

  // Verify open buffer contents updated accurately.
  const QString expectedCpp = QStringLiteral(
      "#include \"solver.hpp\"\n"
      "#include <numeric>\n"
      "#include <vector>\n"
      "\n"
      "int computeSum() {\n"
      "  int sum = 42;\n"
      "  return sum;\n"
      "}\n");
  QCOMPARE(QString::fromStdString(openEngine.text()), expectedCpp);

  // Verify unopened header on disk was updated atomically.
  {
    QFile fHpp(hppPath);
    QVERIFY(fHpp.open(QIODevice::ReadOnly));
    QCOMPARE(QString::fromUtf8(fHpp.readAll()),
             QStringLiteral("#pragma once\n\nint computeSum();\nint computeProduct();\n"));
  }

  // Verify both edits in openEngine collapsed into ONE EditHistory undo group.
  QCOMPARE(openEngine.history().undo_depth(), undoDepthBefore + 1);

  // Verify AnchorStore breakpoint and bookmark shifted by +2 lines and remain on their exact statements.
  const size_t shiftedBpLine = openEngine.offset_to_point(*openEngine.anchor_offset(bpAnchor)).line;
  const size_t shiftedBmLine = openEngine.offset_to_point(*openEngine.anchor_offset(bmAnchor)).line;
  QCOMPARE(shiftedBpLine, size_t{6});
  QCOMPARE(shiftedBmLine, size_t{4});
  QCOMPARE(QString::fromStdString(openEngine.line_text(shiftedBpLine)),
           QStringLiteral("  return sum;"));
  QCOMPARE(QString::fromStdString(openEngine.line_text(shiftedBmLine)),
           QStringLiteral("int computeSum() {"));

  // Single undo() reverts both edits in solver.cpp and restores anchors to lines 4 and 2.
  QVERIFY(openEngine.undo());
  QCOMPARE(QString::fromStdString(openEngine.text()), QString::fromUtf8(initialCpp));
  QCOMPARE(openEngine.offset_to_point(*openEngine.anchor_offset(bpAnchor)).line, size_t{4});
  QCOMPARE(openEngine.offset_to_point(*openEngine.anchor_offset(bmAnchor)).line, size_t{2});

  // Redo re-applies both edits and shifts anchors back to lines 6 and 4.
  QVERIFY(openEngine.redo());
  QCOMPARE(QString::fromStdString(openEngine.text()), expectedCpp);
  QCOMPARE(openEngine.offset_to_point(*openEngine.anchor_offset(bpAnchor)).line, size_t{6});
}

void TestLspCodeActions::testWorkspaceEditVersionMismatchAbortsTransactionally() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());

  const QString cppPath = tempDir.filePath(QStringLiteral("main.cpp"));
  const QString hppPath = tempDir.filePath(QStringLiteral("main.hpp"));
  const QByteArray origCpp = "int main() { return 0; }\n";
  const QByteArray origHpp = "#pragma once\n";
  {
    QFile f1(cppPath);
    QVERIFY(f1.open(QIODevice::WriteOnly));
    f1.write(origCpp);
    QFile f2(hppPath);
    QVERIFY(f2.open(QIODevice::WriteOnly));
    f2.write(origHpp);
  }

  BufferEngine engine(std::string_view(origCpp.constData(), static_cast<size_t>(origCpp.size())));
  const QString normCpp = lsp_code_action::normalizeUriOrPath(cppPath);

  const QJsonObject staleEditJson{
      {QStringLiteral("documentChanges"),
       QJsonArray{
           QJsonObject{
               {QStringLiteral("textDocument"),
                QJsonObject{{QStringLiteral("uri"), lsp_code_action::toFileUri(hppPath)},
                            {QStringLiteral("version"), QJsonValue::Null}}},
               {QStringLiteral("edits"),
                QJsonArray{QJsonObject{
                    {QStringLiteral("range"), LspRange{{1, 0}, {1, 0}}.toJson()},
                    {QStringLiteral("newText"), QStringLiteral("void helper();\n")},
                }}},
           },
           QJsonObject{
               {QStringLiteral("textDocument"),
                QJsonObject{{QStringLiteral("uri"), lsp_code_action::toFileUri(cppPath)},
                            {QStringLiteral("version"), 2}}},
               {QStringLiteral("edits"),
                QJsonArray{QJsonObject{
                    {QStringLiteral("range"), LspRange{{0, 0}, {0, 0}}.toJson()},
                    {QStringLiteral("newText"), QStringLiteral("#include \"main.hpp\"\n")},
                }}},
           },
       }},
  };

  const auto res = WorkspaceEditApplier::apply(
      LspWorkspaceEdit::fromJson(staleEditJson),
      [&](const QString& path) -> WorkspaceEditApplier::OpenBufferTarget {
        if (path == normCpp) return {&engine, 5};  // Buffer is at v5, edit expects v2!
        return {nullptr, std::nullopt};
      });

  QVERIFY(!res.success);
  QVERIFY(res.errorMessage.contains(QStringLiteral("Version mismatch")));
  QCOMPARE(QString::fromStdString(engine.text()), QString::fromUtf8(origCpp));
  QVERIFY(!engine.can_undo());

  QFile f2(hppPath);
  QVERIFY(f2.open(QIODevice::ReadOnly));
  QCOMPARE(f2.readAll(), origHpp);
}

void TestLspCodeActions::testGutterLightbulbPopupAndAltEnterVimGa() {
  // 1. Standalone EditorGutter non-collision & lightbulb click signal test.
  BufferEngine engine("int a = 1;\nstd::vector<int> v;\nreturn a;\n");
  gridlock::ui::editor::EditorViewport viewport(&engine);
  viewport.resize(640, 240);
  gridlock::ui::editor::EditorGutter gutter(&viewport, &engine);
  gridlock::ui::editor::EditorController controller(&viewport);

  QVERIFY(gutter.toggle_breakpoint(1));
  gutter.set_code_action_lines({{1, true}});

  bool isPref = false;
  QVERIFY(gutter.has_code_action_bulb(1, &isPref));
  QVERIFY(isPref);

  const QPoint bpPt = gutter.breakpoint_click_point(1);
  const QPoint bulbPt = gutter.lightbulb_click_point(1);
  // Lightbulb sits strictly in its own horizontal lane to the right of the breakpoint lane.
  QVERIFY2(bulbPt.x() > bpPt.x() + 10,
           qPrintable(QStringLiteral("bpX=%1 bulbX=%2").arg(bpPt.x()).arg(bulbPt.x())));

  QSignalSpy bulbSpy(&gutter, &gridlock::ui::editor::EditorGutter::codeActionBulbClicked);
  QMouseEvent pressEv(QEvent::MouseButtonPress, QPointF(bulbPt), gutter.mapToGlobal(bulbPt),
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  QCoreApplication::sendEvent(&gutter, &pressEv);
  QCOMPARE(bulbSpy.count(), 1);
  QCOMPARE(bulbSpy.first().at(0).value<size_t>(), size_t{1});
  // Clicking the lightbulb must NOT toggle or clear the breakpoint on that line!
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

  bool viewPref = false;
  QVERIFY(view.hasCodeActionLightbulbAtLine(3, &viewPref));
  QVERIFY(viewPref);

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

void TestLspCodeActions::testExecuteCommandAndServerWorkspaceApplyEditPipeline() {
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

void TestLspCodeActions::testDiagnosticHoverCardRefactorButtonEndToEnd() {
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

  gridlock::ui::SourceCodeView view;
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

  // Verify `textDocument/codeAction` was dispatched with `context.only = ["refactor", ...]` and overlapping diagnostic.
  const QVector<QJsonObject> codeActionOutbound = clangd.takeCapturedOutboundMessagesForTest();
  QCOMPARE(codeActionOutbound.size(), 1);
  QCOMPARE(codeActionOutbound.first().value(QStringLiteral("method")).toString(),
           QStringLiteral("textDocument/codeAction"));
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

void TestLspCodeActions::testBidirectionalApplyTweakDocumentChangesAndSymlinkUri() {
  // Verify empty `documentChanges: []` falls through to `changes`.
  const QJsonObject fallbackEditJson{
      {QStringLiteral("documentChanges"), QJsonArray{}},
      {QStringLiteral("changes"),
       QJsonObject{{QStringLiteral("file:///tmp/fallback.cpp"),
                    QJsonArray{QJsonObject{
                        {QStringLiteral("range"),
                         QJsonObject{{QStringLiteral("start"), QJsonObject{{QStringLiteral("line"), 0},
                                                                           {QStringLiteral("character"), 0}}},
                                     {QStringLiteral("end"), QJsonObject{{QStringLiteral("line"), 0},
                                                                         {QStringLiteral("character"), 4}}}}},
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

  gridlock::ui::SourceCodeView view;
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
  const QJsonObject serverApplyEdit{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), 777},
      {QStringLiteral("method"), QStringLiteral("workspace/applyEdit")},
      {QStringLiteral("params"),
       QJsonObject{
           {QStringLiteral("label"), QStringLiteral("Expand auto type")},
           {QStringLiteral("edit"),
            QJsonObject{
                {QStringLiteral("documentChanges"),
                 QJsonArray{QJsonObject{
                     {QStringLiteral("textDocument"),
                      QJsonObject{{QStringLiteral("uri"), encodedUri},
                                  {QStringLiteral("version"), QJsonValue::Null}}},
                     {QStringLiteral("edits"),
                      QJsonArray{QJsonObject{
                          {QStringLiteral("range"),
                           QJsonObject{
                               {QStringLiteral("start"), QJsonObject{{QStringLiteral("line"), 1},
                                                                     {QStringLiteral("character"), 2}}},
                               {QStringLiteral("end"), QJsonObject{{QStringLiteral("line"), 1},
                                                                   {QStringLiteral("character"), 6}}},
                           }},
                          {QStringLiteral("newText"), QStringLiteral("int")},
                      }}},
                 }}},
            }},
       }},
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

QTEST_MAIN(TestLspCodeActions)
#include "test_lsp_code_actions.moc"
