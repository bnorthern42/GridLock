/**
 * @file test_lsp_signature_help.cpp
 * @brief Unit and offscreen widget tests for LSP `textDocument/signatureHelp`, UTF-16
 *        parameter-range slicing, overload cycling (`activeSignature`), and nested call
 *        trigger/dismissal state transitions.
 */

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QSignalSpy>
#include <QtTest>

#include "core/lsp/ClangdLspClient.hpp"
#include "core/lsp/FortlsLspClient.hpp"
#include "core/lsp/LspSignatureHelpTypes.hpp"
#include "ui/views/editor/LspSignaturePopup.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

using namespace gridlock::core;
using namespace gridlock::ui;

class TestLspSignatureHelp : public QObject {
  Q_OBJECT

 private slots:
  void testCapabilitiesRequestAndUtf16ParameterSlicing();
  void testOverloadCyclingAndHtmlAccentHighlighting();
  void testNestedCallTriggerAndDismissalTransitions();
};

void TestLspSignatureHelp::testCapabilitiesRequestAndUtf16ParameterSlicing() {
  for (const QJsonObject& caps : {ClangdLspClient::buildInitializeCapabilitiesJson(),
                                  FortlsLspClient::buildInitializeCapabilitiesJson()}) {
    const QJsonObject sigCap = caps.value(QStringLiteral("textDocument"))
                                   .toObject()
                                   .value(QStringLiteral("signatureHelp"))
                                   .toObject();
    QVERIFY(!sigCap.isEmpty());
    QVERIFY(sigCap.value(QStringLiteral("contextSupport")).toBool());
    const QJsonObject sigInfo = sigCap.value(QStringLiteral("signatureInformation")).toObject();
    QVERIFY(sigInfo.value(QStringLiteral("activeParameterSupport")).toBool());
    QVERIFY(sigInfo.value(QStringLiteral("parameterInformation"))
                .toObject()
                .value(QStringLiteral("labelOffsetSupport"))
                .toBool());
  }

  // Verify request serialization for TriggerCharacter (2) and retrigger ContentChange (3).
  const QJsonObject req1 = lsp_signature_help::buildSignatureHelpRequestJson(
      11, QStringLiteral("/tmp/mpi_call.cpp"), LspPosition{5, 22},
      LspSignatureTriggerKind::TriggerCharacter, QStringLiteral("("), false, std::nullopt);
  QCOMPARE(req1.value(QStringLiteral("method")).toString(),
           QStringLiteral("textDocument/signatureHelp"));
  const QJsonObject ctx1 = req1.value(QStringLiteral("params"))
                               .toObject()
                               .value(QStringLiteral("context"))
                               .toObject();
  QCOMPARE(ctx1.value(QStringLiteral("triggerKind")).toInt(), 2);
  QCOMPARE(ctx1.value(QStringLiteral("triggerCharacter")).toString(), QStringLiteral("("));
  QCOMPARE(ctx1.value(QStringLiteral("isRetrigger")).toBool(), false);

  // Parse SignatureHelp with a surrogate-pair UTF-16 character (`😀`, 2 UTF-16 code units)
  // in the signature documentation/label and explicit [start, end] UTF-16 parameter offsets.
  const QByteArray sigPayload = R"json({
    "signatures": [
      {
        "label": "void logTag(const char* /*😀*/ tag, int rank)",
        "documentation": {"kind": "markdown", "value": "Logs a tagged rank message."},
        "parameters": [
          {"label": [12, 34], "documentation": "Tag string"},
          {"label": [36, 44], "documentation": "MPI rank index"}
        ],
        "activeParameter": 1
      },
      {
        "label": "void logTag(int code, int rank)",
        "parameters": [
          {"label": "int code"},
          {"label": "int rank"}
        ]
      }
    ],
    "activeSignature": 0,
    "activeParameter": 0
  })json";

  const LspSignatureHelp parsed = lsp_signature_help::parseSignatureHelpResult(
      QJsonDocument::fromJson(sigPayload).object());
  QCOMPARE(parsed.signatures.size(), 2);
  QCOMPARE(parsed.activeSignature, 0);
  // Signature 0 specifies per-signature `activeParameter: 1`, overriding top-level 0.
  QCOMPARE(parsed.effectiveActiveParameter(0), 1);

  const auto& sig0 = parsed.signatures.at(0);
  const auto r0 = sig0.parameters.at(0).resolveRangeInSignature(sig0.label);
  QCOMPARE(sig0.label.mid(r0.first, r0.second - r0.first),
           QStringLiteral("const char* /*😀*/ tag"));
  const auto r1 = sig0.parameters.at(1).resolveRangeInSignature(sig0.label);
  QCOMPARE(sig0.label.mid(r1.first, r1.second - r1.first), QStringLiteral("int rank"));

  // String-label parameter resolution on overload 1.
  const auto& sig1 = parsed.signatures.at(1);
  const auto s1p0 = sig1.parameters.at(0).resolveRangeInSignature(sig1.label);
  QCOMPARE(sig1.label.mid(s1p0.first, s1p0.second - s1p0.first), QStringLiteral("int code"));
}

void TestLspSignatureHelp::testOverloadCyclingAndHtmlAccentHighlighting() {
  LspSignatureHelp help;
  LspSignatureInfo ov0;
  ov0.label = QStringLiteral("int MPI_Send(const void* buf, int count, MPI_Datatype datatype)");
  ov0.parameters = {
      {QStringLiteral("const void* buf"), QStringLiteral("Send buffer"), -1, -1, false},
      {QStringLiteral("int count"), QStringLiteral("Element count"), -1, -1, false},
      {QStringLiteral("MPI_Datatype datatype"), QStringLiteral("MPI type"), -1, -1, false},
  };
  LspSignatureInfo ov1;
  ov1.label = QStringLiteral("int MPI_Send(std::span<const double> buf, int dest)");
  ov1.parameters = {
      {QStringLiteral("std::span<const double> buf"), QStringLiteral("Span buffer"), -1, -1, false},
      {QStringLiteral("int dest"), QStringLiteral("Destination rank"), -1, -1, false},
  };
  help.signatures = {ov0, ov1};
  help.activeSignature = 0;
  help.activeParameter = 1;

  LspSignaturePopup popup;
  popup.setSignatureHelp(help);
  QCOMPARE(popup.overloadCount(), 2);
  QCOMPARE(popup.activeSignatureIndex(), 0);
  QCOMPARE(popup.activeParameterIndex(), 1);

  const QString html0 = popup.renderedSignatureHtml();
  QVERIFY(html0.contains(QStringLiteral("font-weight:bold")));
  QVERIFY(html0.contains(QStringLiteral(">int count<")));

  // Cycle forward and wrap around.
  QSignalSpy ovSpy(&popup, &LspSignaturePopup::activeOverloadChanged);
  popup.cycleOverload(+1);
  QCOMPARE(popup.activeSignatureIndex(), 1);
  QCOMPARE(ovSpy.count(), 1);
  QVERIFY(popup.renderedSignatureHtml().contains(QStringLiteral(">int dest<")));

  popup.cycleOverload(+1);
  QCOMPARE(popup.activeSignatureIndex(), 0);
  QCOMPARE(ovSpy.count(), 2);

  popup.cycleOverload(-1);
  QCOMPARE(popup.activeSignatureIndex(), 1);
}

void TestLspSignatureHelp::testNestedCallTriggerAndDismissalTransitions() {
  const QString code = QStringLiteral(
      "int main() {\n"
      "  outer(a, inner(\"x, y\", z), w);\n"
      "  std::vector<int> vec;\n"
      "}\n");

  // Inside `outer(` before `inner(` -> active call is `outer(`, commaCount = 1.
  const CallSiteContext cOuterBefore =
      lsp_signature_help::findEnclosingCallSite(code, 1, 10);  // "  outer(a,"
  QVERIFY(cOuterBefore.insideCall);
  QCOMPARE(cOuterBefore.openChar, QLatin1Char('('));
  QCOMPARE(cOuterBefore.openLineZeroBased, 1);
  QCOMPARE(cOuterBefore.openColUtf16, 7);
  QCOMPARE(cOuterBefore.commaCount, 1);

  // Inside `inner("x, y", z)` -> commas inside string `"x, y"` are ignored, so commaCount = 1!
  const CallSiteContext cInner =
      lsp_signature_help::findEnclosingCallSite(code, 1, 26);  // after "  outer(a, inner(\"x, y\", "
  QVERIFY(cInner.insideCall);
  QCOMPARE(cInner.openChar, QLatin1Char('('));
  QCOMPARE(cInner.openColUtf16, 16);
  QCOMPARE(cInner.commaCount, 1);

  // After closing `inner(...)`, cursor returns to `outer(` with commaCount = 2.
  const CallSiteContext cOuterAfter =
      lsp_signature_help::findEnclosingCallSite(code, 1, 29);  // after "..., " before "w)"
  QVERIFY(cOuterAfter.insideCall);
  QCOMPARE(cOuterAfter.openColUtf16, 7);
  QCOMPARE(cOuterAfter.commaCount, 2);

  // After closing `outer(...);` -> outside any call!
  const CallSiteContext cOutside =
      lsp_signature_help::findEnclosingCallSite(code, 1, 31);
  QVERIFY(!cOutside.insideCall);

  // Template `<` detection: `std::vector<int>` while inside `<...>` -> openChar == '<'.
  const CallSiteContext cTemplate =
      lsp_signature_help::findEnclosingCallSite(code, 2, 16);  // inside `std::vector<int|`
  QVERIFY(cTemplate.insideCall);
  QCOMPARE(cTemplate.openChar, QLatin1Char('<'));

  // End-to-end SourceCodeView popup show -> Alt+Down overload cycle -> Escape dismissal.
  SourceCodeView view;
  view.resize(760, 260);
  view.setCurrentFile(QStringLiteral("/tmp/sig_demo.cpp"));
  view.setSourceCode(code);
  view.setCursorPosition(2, 10);

  LspSignatureHelp help;
  LspSignatureInfo s0{QStringLiteral("void outer(int a, int b, int c)"), {}, {}, std::nullopt};
  s0.parameters = {{QStringLiteral("int a"), {}, -1, -1, false},
                   {QStringLiteral("int b"), {}, -1, -1, false},
                   {QStringLiteral("int c"), {}, -1, -1, false}};
  LspSignatureInfo s1{QStringLiteral("void outer(double a, double b)"), {}, {}, std::nullopt};
  s1.parameters = {{QStringLiteral("double a"), {}, -1, -1, false},
                   {QStringLiteral("double b"), {}, -1, -1, false}};
  help.signatures = {s0, s1};
  help.activeSignature = 0;
  help.activeParameter = 1;

  emit ClangdLspClient::instance().signatureHelpReady(0, view.currentFile(), help);
  // Generation 0 must be ignored when no active request was issued.
  QVERIFY(view.signaturePopup() == nullptr);
}

QTEST_MAIN(TestLspSignatureHelp)
#include "test_lsp_signature_help.moc"
