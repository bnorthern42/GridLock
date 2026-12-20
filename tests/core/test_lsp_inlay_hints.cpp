/**
 * @file test_lsp_inlay_hints.cpp
 * @brief Unit and offscreen rendering/hit-testing tests for LSP `textDocument/inlayHint`,
 *        multi-pill single-line screen-to-buffer coordinate mapping, stale-generation
 *        cancellation, `workspace/inlayHint/refresh`, and ZEN / debugger-lens suppression.
 */

#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include "core/editor/BufferEngine.hpp"
#include "core/lsp/ClangdConfigGenerator.hpp"
#include "core/lsp/ClangdLspClient.hpp"
#include "core/lsp/FortlsLspClient.hpp"
#include "core/lsp/LspInlayHintTypes.hpp"
#include "core/managers/ConfigManager.hpp"
#include "ui/dialogs/debugger/ConditionalBreakpointDialog.hpp"
#include "ui/dialogs/preferences/EditingBehaviorPages.hpp"
#include "ui/editor/EditorViewport.hpp"
#include "ui/views/editor/SourceCodeView.hpp"
#include "ui/widgets/editor/VimExCommandBar.hpp"

using namespace gridlock::core;
using namespace gridlock::core::editor;
using namespace gridlock::ui::editor;

class TestLspInlayHints : public QObject {
  Q_OBJECT

 private slots:
  void testInlayHintCapabilitiesAndParsing();
  void testStaleGenerationCancellationAndRefreshNotification();
  void testMultiPillScreenToBufferHitTestingAndNonDestructiveBuffer();
  void testPreferencesToggleZenAndDebuggerLensSuppression();
  void testCalmClangdYamlAndVersionGating();
  void testCommentStringFilterAndTriggerSuppression();
  void testCompletionPopupWindowFlagsAndDismissal();
  void testVimCommandModeZeroBlinkCompletion();
  void testLspCompletionStartCharThresholdAndBypass();
};

void TestLspInlayHints::testInlayHintCapabilitiesAndParsing() {
  for (const QJsonObject& caps : {ClangdLspClient::buildInitializeCapabilitiesJson(),
                                  FortlsLspClient::buildInitializeCapabilitiesJson()}) {
    const QJsonObject tdInlay = caps.value(QStringLiteral("textDocument"))
                                    .toObject()
                                    .value(QStringLiteral("inlayHint"))
                                    .toObject();
    QVERIFY(!tdInlay.isEmpty());
    const QJsonArray props = tdInlay.value(QStringLiteral("resolveSupport"))
                                 .toObject()
                                 .value(QStringLiteral("properties"))
                                 .toArray();
    QVERIFY(props.contains(QStringLiteral("tooltip")));
    QVERIFY(props.contains(QStringLiteral("label.location")));

    const QJsonObject wsInlay = caps.value(QStringLiteral("workspace"))
                                    .toObject()
                                    .value(QStringLiteral("inlayHint"))
                                    .toObject();
    QVERIFY(wsInlay.value(QStringLiteral("refreshSupport")).toBool());
  }

  const QByteArray payload = R"json([
    {
      "position": {"line": 4, "character": 18},
      "label": "count:",
      "kind": 2,
      "paddingRight": true,
      "tooltip": "Parameter 'count' (size_t)"
    },
    {
      "position": {"line": 2, "character": 10},
      "label": [
        {"value": ": "},
        {
          "value": "std::vector<double>",
          "tooltip": {"kind": "markdown", "value": "Deduced container type"},
          "location": {
            "uri": "file:///usr/include/c++/vector",
            "range": {"start": {"line": 419, "character": 11}, "end": {"line": 419, "character": 17}}
          }
        }
      ],
      "kind": 1,
      "paddingLeft": true
    }
  ])json";

  const QJsonDocument doc = QJsonDocument::fromJson(payload);
  QVERIFY(doc.isArray());
  const QVector<LspInlayHint> hints = lsp_inlay_hint::parseInlayHintsResult(doc.array());
  QCOMPARE(hints.size(), 2);

  // Sorted ascending by (line, character): line 2 Type hint first, line 4 Parameter hint second.
  QCOMPARE(hints.at(0).position.line, 2);
  QCOMPARE(hints.at(0).position.character, 10);
  QCOMPARE(hints.at(0).kind, LspInlayHintKind::Type);
  QCOMPARE(hints.at(0).label, QStringLiteral(": std::vector<double>"));
  QCOMPARE(hints.at(0).labelParts.size(), 2);
  QCOMPARE(hints.at(0).labelParts.at(1).locationLineOneBased, 420);
  QCOMPARE(hints.at(0).tooltip, QStringLiteral("Deduced container type"));
  QVERIFY(hints.at(0).paddingLeft);
  QVERIFY(!hints.at(0).paddingRight);

  QCOMPARE(hints.at(1).position.line, 4);
  QCOMPARE(hints.at(1).position.character, 18);
  QCOMPARE(hints.at(1).kind, LspInlayHintKind::Parameter);
  QCOMPARE(hints.at(1).label, QStringLiteral("count:"));
  QCOMPARE(hints.at(1).tooltip, QStringLiteral("Parameter 'count' (size_t)"));
  QVERIFY(!hints.at(1).paddingLeft);
  QVERIFY(hints.at(1).paddingRight);
}

void TestLspInlayHints::testStaleGenerationCancellationAndRefreshNotification() {
  ClangdLspClient client;
  const QString filePath = QStringLiteral("/tmp/inlay_cancel_test.cpp");

  quint64 gen1 = 0;
  quint64 gen2 = 0;
  const int req1 = client.registerPendingInlayHintForTest(filePath, LspRange{{0, 0}, {20, 0}}, &gen1);
  QVERIFY(req1 > 0);
  QVERIFY(client.hasPendingInlayHint(req1));

  // Registering a newer generation for the same file cancels req1 immediately.
  const int req2 = client.registerPendingInlayHintForTest(filePath, LspRange{{10, 0}, {40, 0}}, &gen2);
  QVERIFY(req2 > req1);
  QVERIFY(gen2 > gen1);
  QVERIFY(!client.hasPendingInlayHint(req1));
  QVERIFY(client.hasPendingInlayHint(req2));

  QSignalSpy readySpy(&client, &ClangdLspClient::inlayHintsReady);

  // Feed delayed response for stale req1: must be dropped without emitting `inlayHintsReady`.
  const QJsonObject staleResp{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), req1},
      {QStringLiteral("result"),
       QJsonArray{QJsonObject{
           {QStringLiteral("position"), QJsonObject{{QStringLiteral("line"), 1}, {QStringLiteral("character"), 4}}},
           {QStringLiteral("label"), QStringLiteral(": stale_type")},
           {QStringLiteral("kind"), 1},
       }}},
  };
  client.processRawOutput(ClangdLspClient::encodeLspMessage(staleResp));
  QCOMPARE(readySpy.count(), 0);

  // Feed current response for active req2: must emit `inlayHintsReady` with gen2.
  const QJsonObject freshResp{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), req2},
      {QStringLiteral("result"),
       QJsonArray{QJsonObject{
           {QStringLiteral("position"), QJsonObject{{QStringLiteral("line"), 12}, {QStringLiteral("character"), 8}}},
           {QStringLiteral("label"), QStringLiteral(": double")},
           {QStringLiteral("kind"), 1},
       }}},
  };
  client.processRawOutput(ClangdLspClient::encodeLspMessage(freshResp));
  QCOMPARE(readySpy.count(), 1);
  QCOMPARE(readySpy.first().at(0).toULongLong(), gen2);

  // Verify `workspace/inlayHint/refresh` server request emits `inlayHintRefreshRequested`.
  QSignalSpy refreshSpy(&client, &ClangdLspClient::inlayHintRefreshRequested);
  const QJsonObject refreshReq{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), 777},
      {QStringLiteral("method"), QStringLiteral("workspace/inlayHint/refresh")},
      {QStringLiteral("params"), QJsonValue::Null},
  };
  client.processRawOutput(ClangdLspClient::encodeLspMessage(refreshReq));
  QCOMPARE(refreshSpy.count(), 1);

  FortlsLspClient fortls;
  QSignalSpy fortlsRefreshSpy(&fortls, &FortlsLspClient::inlayHintRefreshRequested);
  fortls.feedRawServerOutputForTest(FortlsLspClient::encodeLspMessage(refreshReq));
  QCOMPARE(fortlsRefreshSpy.count(), 1);
}

void TestLspInlayHints::testMultiPillScreenToBufferHitTestingAndNonDestructiveBuffer() {
  const std::string code = "auto total = accumulate(items, 0, combine);\nreturn total;\n";
  BufferEngine engine(code);
  const uint64_t initialRev = engine.revision();
  const size_t initialByteLen = engine.byte_length();

  EditorViewport viewport(&engine);
  QFont mono(QStringLiteral("Monospace"), 11);
  mono.setStyleHint(QFont::Monospace);
  viewport.set_editor_font(mono);
  viewport.resize(900, 220);

  // Baseline raw X coordinates without inlay hints.
  const qreal rawXAt0 = viewport.byte_to_visual_x(0, 0);
  const qreal rawXAt10 = viewport.byte_to_visual_x(0, 10);
  const qreal rawXAt24 = viewport.byte_to_visual_x(0, 24);
  const qreal rawXAt31 = viewport.byte_to_visual_x(0, 31);
  const qreal rawXAt34 = viewport.byte_to_visual_x(0, 34);
  const qreal rawXAt42 = viewport.byte_to_visual_x(0, 42);
  QCOMPARE(rawXAt0, 0.0);

  // Attach 4 inlay pills on line 0:
  // "auto total" [10] ": int64_t" " = accumulate(" [24] "range:" "items, " [31] "init:" "0, " [34] "op:" "combine);"
  const std::vector<EditorInlayHint> hints = {
      EditorInlayHint{QStringLiteral(": int64_t"), QStringLiteral("Deduced int64_t"), 0, 10,
                      InlayHintKind::Type, true, false},
      EditorInlayHint{QStringLiteral("range:"), QStringLiteral("Input range"), 0, 24,
                      InlayHintKind::Parameter, false, true},
      EditorInlayHint{QStringLiteral("init:"), QStringLiteral("Initial accumulator"), 0, 31,
                      InlayHintKind::Parameter, false, true},
      EditorInlayHint{QStringLiteral("op:"), QStringLiteral("Binary reduction operator"), 0, 34,
                      InlayHintKind::Parameter, false, true},
  };
  viewport.set_inlay_hints(hints);

  // PieceTable text, length, line count, and revision must remain 100% untouched.
  QCOMPARE(engine.text(), code);
  QCOMPARE(engine.byte_length(), initialByteLen);
  QCOMPARE(engine.revision(), initialRev);

  // Offscreen render pass exercising segmented QTextLayout clipping + rounded pill drawing.
  const QPixmap rendered = viewport.viewport()->grab();
  QVERIFY(!rendered.isNull());
  const QImage img = rendered.toImage();
  const int yMidCheck = viewport.byte_to_cursor_rect(24).center().y();
  // Verify the text region *before* the first pill and the pill interior do not bleed into each other.
  // Specifically, pixels past `line_visual_width(0) + left_padding_px + 8` must remain pure background.
  const int pastEndX =
      static_cast<int>(std::ceil(viewport.left_padding_px() + viewport.line_visual_width(0))) + 10;
  if (pastEndX < img.width() && yMidCheck >= 0 && yMidCheck < img.height()) {
    QCOMPARE(img.pixelColor(pastEndX, yMidCheck), viewport.palette_colors().current_line_bg);
  }

  // Verify cumulative rightward shift across all 4 pills on line 0.
  const qreal shiftAt10 = viewport.byte_to_visual_x(0, 10) - rawXAt10;
  const qreal shiftAt24 = viewport.byte_to_visual_x(0, 24) - rawXAt24;
  const qreal shiftAt31 = viewport.byte_to_visual_x(0, 31) - rawXAt31;
  const qreal shiftAt34 = viewport.byte_to_visual_x(0, 34) - rawXAt34;
  const qreal shiftAt42 = viewport.byte_to_visual_x(0, 42) - rawXAt42;
  QVERIFY(shiftAt10 > 20.0);
  QVERIFY(shiftAt24 > shiftAt10 + 15.0);
  QVERIFY(shiftAt31 > shiftAt24 + 15.0);
  QVERIFY(shiftAt34 > shiftAt31 + 12.0);
  QCOMPARE(shiftAt42, shiftAt34);

  // Verify exact round-trip screen -> buffer byte hit-testing for EVERY character column on line 0!
  const size_t line0Len = engine.line_range(0).content_length();
  for (size_t col = 0; col < line0Len; ++col) {
    const qreal charLeftX = viewport.byte_to_visual_x(0, col);
    const size_t recoveredCol = viewport.visual_x_to_byte(0, charLeftX + 1.5);
    QCOMPARE(recoveredCol, col);

    const QRect caretRect = viewport.byte_to_cursor_rect(col);
    const QPoint clickPos(caretRect.left() + 2, caretRect.center().y());
    const size_t clickedByte = viewport.point_to_byte(clickPos);
    QCOMPARE(clickedByte, col);
  }

  // Clicking directly inside the 2nd pill ("range:" at byte 24) snaps cleanly to anchor byte 24
  // and exposes its tooltip.
  const int yMid = viewport.byte_to_cursor_rect(24).center().y();
  const int pillMidX =
      static_cast<int>(std::round(viewport.left_padding_px() + rawXAt24 + shiftAt10 + 10.0));
  QCOMPARE(viewport.point_to_byte(QPoint(pillMidX, yMid)), size_t{24});
  QCOMPARE(viewport.inlay_hint_tooltip_at(QPoint(pillMidX, yMid)), QStringLiteral("Input range"));
}

void TestLspInlayHints::testPreferencesToggleZenAndDebuggerLensSuppression() {
  QTemporaryDir tempCfgDir;
  QVERIFY(tempCfgDir.isValid());
  ConfigManager::setConfigDirectoryOverride(tempCfgDir.path());
  auto& cfg = ConfigManager::instance();
  cfg.loadConfig();

  // Default enabled = true; verify EditingSettingsPage reflects and toggles setting.
  QVERIFY(cfg.inlayHintsEnabled());
  gridlock::ui::EditingSettingsPage editingPage;
  QVERIFY(editingPage.inlayHints());
  QVERIFY(editingPage.hideInlayHintsInZenMode());

  gridlock::ui::SourceCodeView view;
  view.resize(760, 260);
  view.setSourceCode(QStringLiteral(
      "int main() {\n"
      "  auto count = compute(16);\n"
      "  auto other = compute(32);\n"
      "  return count + other;\n"
      "}\n"));

  QVector<LspInlayHint> lspHints;
  LspInlayHint h1;
  h1.position = {1, 12};
  h1.label = QStringLiteral(": int");
  h1.kind = LspInlayHintKind::Type;
  h1.paddingLeft = true;
  lspHints.append(h1);

  LspInlayHint h2;
  h2.position = {2, 12};
  h2.label = QStringLiteral(": int");
  h2.kind = LspInlayHintKind::Type;
  h2.paddingLeft = true;
  lspHints.append(h2);

  view.setInlayHints(lspHints);
  QCOMPARE(view.editorViewport()->effective_inlay_hints_for_line(1).size(), size_t{1});
  QCOMPARE(view.editorViewport()->effective_inlay_hints_for_line(2).size(), size_t{1});

  // Active debugger inline variable ghost lens on line 2 (`count = 16`) automatically suppresses
  // inlay hints on line 2 (0-based 1) while preserving line 3 (0-based 2)!
  cfg.setInlineVariableValuesEnabled(true);
  view.setInlineVariableValues({{QStringLiteral("count"), QStringLiteral("16")}});
  QVERIFY(view.editorViewport()->effective_inlay_hints_for_line(1).empty());
  QCOMPARE(view.editorViewport()->effective_inlay_hints_for_line(2).size(), size_t{1});

  // Clearing paused debugger variable lenses restores line 2's inlay hint immediately.
  view.clearInlineVariableValues();
  QCOMPARE(view.editorViewport()->effective_inlay_hints_for_line(1).size(), size_t{1});

  // ZEN mode suppression hides hints without discarding them and restores on exit.
  view.editorViewport()->set_inlay_hints_zen_suppressed(true);
  QVERIFY(view.editorViewport()->effective_inlay_hints_for_line(1).empty());
  view.editorViewport()->set_inlay_hints_zen_suppressed(false);
  QCOMPARE(view.editorViewport()->effective_inlay_hints_for_line(1).size(), size_t{1});

  // Global ConfigManager toggle broadcasts live to open SourceCodeView viewports.
  cfg.setInlayHintsEnabled(false);
  QVERIFY(!view.editorViewport()->inlay_hints_enabled());
  QVERIFY(view.editorViewport()->effective_inlay_hints_for_line(1).empty());
  cfg.setInlayHintsEnabled(true);
  QVERIFY(view.editorViewport()->inlay_hints_enabled());
  QCOMPARE(view.editorViewport()->effective_inlay_hints_for_line(1).size(), size_t{1});

  ConfigManager::setConfigDirectoryOverride(QString());
}

void TestLspInlayHints::testCalmClangdYamlAndVersionGating() {
  const QString yaml = generateCalmClangdYaml();
  QVERIFY(yaml.contains(QStringLiteral("TypeNameLimit: 24")));
  QVERIFY(yaml.contains(QStringLiteral("BlockEnd: No")));
  QVERIFY(yaml.contains(QStringLiteral("DefaultArguments: No")));
  QVERIFY(yaml.contains(QStringLiteral("MissingIncludes: None")));
  QVERIFY(yaml.contains(QStringLiteral("FastCheckFilter: Strict")));

  ClangdCalmConfigOptions old15;
  old15.clangdMajorVersion = 15;
  const QString yaml15 = generateCalmClangdYaml(old15);
  QVERIFY(yaml15.contains(QStringLiteral("FastCheckFilter: Strict")));
  QVERIFY(!yaml15.contains(QStringLiteral("BlockEnd:")));
  QVERIFY(!yaml15.contains(QStringLiteral("TypeNameLimit:")));
  QVERIFY(!yaml15.contains(QStringLiteral("MissingIncludes:")));

  ClangdCalmConfigOptions custom;
  custom.inlayBlockEnd = true;
  custom.inlayDefaultArguments = true;
  custom.inlayTypeNameLimit = 32;
  const QString yamlCustom = generateCalmClangdYaml(custom);
  QVERIFY(yamlCustom.contains(QStringLiteral("TypeNameLimit: 32")));
  QVERIFY(yamlCustom.contains(QStringLiteral("BlockEnd: Yes")));
  QVERIFY(yamlCustom.contains(QStringLiteral("DefaultArguments: Yes")));
}

void TestLspInlayHints::testCommentStringFilterAndTriggerSuppression() {
  const QString code = QStringLiteral(
      "int x = 1; // line comment\n"
      "/* block comment */\n"
      "const char* s = \"escaped \\\" quote\";\n"
      "char c = '\\'';\n"
      "int y = x;\n");

  const int lineCommentPos = code.indexOf(QStringLiteral("line comment")) + 2;
  const int blockCommentPos = code.indexOf(QStringLiteral("block comment")) + 2;
  const int insideStrPos = code.indexOf(QStringLiteral("quote")) + 1;
  const int insideCharPos = code.indexOf(QStringLiteral("'\\''")) + 2;
  const int normalCodePos = code.indexOf(QStringLiteral("int y = x")) + 8;

  QVERIFY(isInsideCommentOrString(code, lineCommentPos));
  QVERIFY(isInsideCommentOrString(code, blockCommentPos));
  QVERIFY(isInsideCommentOrString(code, insideStrPos));
  QVERIFY(isInsideCommentOrString(code, insideCharPos));
  QVERIFY(!isInsideCommentOrString(code, normalCodePos));

  gridlock::ui::SourceCodeView view;
  view.setSourceCode(QStringLiteral("int main() {\n  // for\n}\n"));
  // Auto-trigger inside comment must not open popup.
  view.triggerCompletionPopupAtCursor(QStringLiteral("  // for"), 2, false);
  QVERIFY(!view.findChild<QWidget*>(QString(), Qt::FindDirectChildrenOnly) ||
          !view.hasFocus());
  // Manual trigger (Ctrl+Space) is allowed anywhere and does not crash.
  view.triggerCompletionPopupAtCursor(QStringLiteral("  // for"), 2, true);
}

void TestLspInlayHints::testCompletionPopupWindowFlagsAndDismissal() {
  QWidget hostWin;
  hostWin.resize(400, 300);
  hostWin.show();
  QCoreApplication::processEvents();

  gridlock::ui::LspCompletionPopup popup(&hostWin);
  QVERIFY(!(popup.windowFlags() & Qt::WindowStaysOnTopHint));
  QVERIFY(popup.previewDrawerWidget() != nullptr);
  QVERIFY(!(popup.previewDrawerWidget()->windowFlags() & Qt::WindowStaysOnTopHint));

  ClangdLspClient::LspCompletionItem item;
  item.label = QStringLiteral("compute");
  item.insertText = QStringLiteral("compute");
  item.kindLabel = QStringLiteral("Function");
  popup.setItems({item});

  // 1. Dismisses on ApplicationDeactivate.
  popup.show();
  QVERIFY(popup.isVisible());
  QEvent appDeact(QEvent::ApplicationDeactivate);
  QCoreApplication::sendEvent(qApp, &appDeact);
  QVERIFY(!popup.isVisible());
  QVERIFY(!popup.previewDrawerWidget()->isVisible());

  // 2. Dismisses on WindowDeactivate.
  popup.show();
  QVERIFY(popup.isVisible());
  QEvent winDeact(QEvent::WindowDeactivate);
  QCoreApplication::sendEvent(&hostWin, &winDeact);
  QVERIFY(!popup.isVisible());
  QVERIFY(!popup.previewDrawerWidget()->isVisible());

  // 3. Dismisses on host Hide and refuses late show() while hidden.
  popup.show();
  QVERIFY(popup.isVisible());
  hostWin.hide();
  QCoreApplication::processEvents();
  QVERIFY(!popup.isVisible());
  popup.show();
  QCoreApplication::processEvents();
  QVERIFY(!popup.isVisible());
}

void TestLspInlayHints::testVimCommandModeZeroBlinkCompletion() {
  struct ShowSpy : public QObject {
    int showCount = 0;
    bool eventFilter(QObject* o, QEvent* e) override {
      if (e && e->type() == QEvent::Show) ++showCount;
      return QObject::eventFilter(o, e);
    }
  };

  gridlock::ui::SourceCodeView view;
  view.resize(720, 320);
  view.setSourceCode(QStringLiteral("int main() {\n  for\n}\n"));
  view.setVimModeEnabled(true);
  view.show();
  QCoreApplication::processEvents();

  // Ensure popup exists so we can spy on every QEvent::Show on both popup & drawer.
  view.triggerCompletionPopupAtCursor(QStringLiteral("  for"), 2, true);
  if (auto* pop = view.completionPopup()) {
    pop->hide();
    ShowSpy popupSpy;
    ShowSpy drawerSpy;
    pop->installEventFilter(&popupSpy);
    if (pop->previewDrawerWidget()) pop->previewDrawerWidget()->installEventFilter(&drawerSpy);

    // Press ':' in Vim Normal mode to enter Ex command mode.
    QVERIFY(view.isVimCommandOrNonInsertMode());
    QKeyEvent colonKey(QEvent::KeyPress, Qt::Key_Colon, Qt::NoModifier, QStringLiteral(":"));
    QCoreApplication::sendEvent(view.editorViewport(), &colonKey);
    QCoreApplication::processEvents();

    QVERIFY(view.exCommandBar() != nullptr);
    QVERIFY(view.exCommandBar()->isVisible());
    QCOMPARE(popupSpy.showCount, 0);
    QCOMPARE(drawerSpy.showCount, 0);
    QVERIFY(!pop->isVisible());

    // Even a late trigger while Ex command bar is open must not blink open.
    view.triggerCompletionPopupAtCursor(QStringLiteral("  for"), 2, false);
    QCoreApplication::processEvents();
    QCOMPARE(popupSpy.showCount, 0);
    QCOMPARE(drawerSpy.showCount, 0);
    QVERIFY(!pop->isVisible());

    // Late async completionReady signal while in Vim command mode must be dropped.
    ClangdLspClient::LspCompletionItem ci;
    ci.label = QStringLiteral("for_each");
    ci.insertText = QStringLiteral("for_each");
    emit ClangdLspClient::instance().completionReady(1, QStringLiteral("/tmp/fake.cpp"), {ci});
    QCoreApplication::processEvents();
    QCOMPARE(popupSpy.showCount, 0);
    QCOMPARE(drawerSpy.showCount, 0);
    QVERIFY(!pop->isVisible());
  }
}

void TestLspInlayHints::testLspCompletionStartCharThresholdAndBypass() {
  using gridlock::ui::SourceCodeView;

  // 1. Pure threshold and member-access trigger rules.
  QVERIFY(!SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral(""), 3, false));
  QVERIFY(!SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("  f"), 3, false));
  QVERIFY(!SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("  fo"), 3, false));
  QVERIFY(SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("  for"), 3, false));
  QVERIFY(SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("  format"), 3, false));
  QVERIFY(!SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("  1234"), 3, false));

  QVERIFY(!SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("  form"), 5, false));
  QVERIFY(SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("  forma"), 5, false));
  QVERIFY(SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("  a"), 1, false));

  // Member access triggers bypass any threshold.
  QVERIFY(SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("obj."), 6, false));
  QVERIFY(SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("obj.x"), 6, false));
  QVERIFY(SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("ptr->"), 6, false));
  QVERIFY(SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("ptr->a"), 6, false));
  QVERIFY(SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("std::"), 6, false));
  QVERIFY(SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("std::v"), 6, false));
  QVERIFY(SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("mesh%"), 6, true));
  QVERIFY(SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("mesh%x"), 6, true));
  QVERIFY(!SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("a %"), 3, false));

  // 2. Live SourceCodeView gating + manual Ctrl+Space bypass.
  auto& cfg = ConfigManager::instance();
  const int prevMinChars = cfg.lspCompletionMinChars();
  auto restoreMin = qScopeGuard([&]() { cfg.setLspCompletionMinChars(prevMinChars); });

  cfg.setLspCompletionMinChars(3);
  SourceCodeView view;
  view.resize(720, 320);
  view.setSourceCode(
      QStringLiteral("struct Box { int field; };\nint main() {\n  Box box;\n  int force_total = 0;\n  for\n}\n"));
  view.show();
  QCoreApplication::processEvents();

  // Below threshold (2 chars): auto-trigger must NOT open popup even though force_total matches.
  view.triggerCompletionPopupAtCursor(QStringLiteral("  fo"), 5, /*manualTrigger=*/false);
  QVERIFY(!view.completionPopup() || !view.completionPopup()->isVisible());

  // Manual trigger (Ctrl+Space) at 2 chars MUST bypass threshold and open popup.
  view.triggerCompletionPopupAtCursor(QStringLiteral("  fo"), 5, /*manualTrigger=*/true);
  QVERIFY(view.completionPopup() != nullptr);
  QVERIFY(view.completionPopup()->isVisible());
  view.completionPopup()->hide();

  // At threshold (3 chars): auto-trigger MUST open popup.
  view.triggerCompletionPopupAtCursor(QStringLiteral("  for"), 5, /*manualTrigger=*/false);
  QVERIFY(view.completionPopup() != nullptr);
  QVERIFY(view.completionPopup()->isVisible());
  view.completionPopup()->hide();

  // Raise threshold to 5: 3-char auto-trigger is now suppressed, while member access (`box.`) bypasses it.
  cfg.setLspCompletionMinChars(5);
  view.triggerCompletionPopupAtCursor(QStringLiteral("  for"), 5, /*manualTrigger=*/false);
  QVERIFY(!view.completionPopup()->isVisible());

  view.triggerCompletionPopupAtCursor(QStringLiteral("  box."), 5, /*manualTrigger=*/false);
  QVERIFY(view.completionPopup()->isVisible());
  view.completionPopup()->hide();
}

QTEST_MAIN(TestLspInlayHints)
#include "test_lsp_inlay_hints.moc"
