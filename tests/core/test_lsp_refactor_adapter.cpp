/**
 * @file test_lsp_refactor_adapter.cpp
 * @brief Headless unit tests for LspRefactorAdapter: UTF-8/UTF-16 position mapping, multi-file
 *        WorkspaceEdit preservation, capability gating, cancellation, and stale-revision checks.
 */

#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QSignalSpy>
#include <QString>
#include <QtTest/QtTest>

#include <stop_token>

#include "core/lsp/ClangdLspClient.hpp"
#include "core/lsp/WorkspaceEditApplier.hpp"
#include "core/refactor/LspRefactorAdapter.hpp"
#include "core/refactor/RefactorValidator.hpp"

using namespace gridlock::core;
using namespace gridlock::core::refactor;

namespace {

LanguageContext makeLang(const QString& id) {
  LanguageContext lang;
  lang.languageId = id;
  return lang;
}

QByteArray frameLspJson(const QJsonObject& obj) {
  const QByteArray body = QJsonDocument(obj).toJson(QJsonDocument::Compact);
  return QByteArray("Content-Length: ") + QByteArray::number(body.size()) + "\r\n\r\n" + body;
}

}  // namespace

class TestLspRefactorAdapter final : public QObject {
  Q_OBJECT

 private slots:
  void testUtf16AndUtf8PositionConversionAroundUnicode() {
    // Line 0: "// α日🚀 foo\r\n"
    // UTF-8 byte lengths: "// " (3), "α" (2), "日" (3), "🚀" (4), " " (1), "foo" (3)
    //   'f' is at UTF-8 byte offset 3 + 2 + 3 + 4 + 1 = 13
    // UTF-16 code units:  "// " (3), "α" (1), "日" (1), "🚀" (2), " " (1), "foo" (3)
    //   'f' is at UTF-16 code-unit offset 3 + 1 + 1 + 2 + 1 = 8
    const QByteArray text = QByteArray("// \xCE\xB1\xE6\x97\xA5\xF0\x9F\x9A\x80 foo\r\nint bar = 1;\r\n");
    const QByteArrayView view(text.constData(), text.size());

    const auto expectedFooStart = static_cast<std::uint64_t>(text.indexOf("foo"));
    QCOMPARE(expectedFooStart, 13u);

    // UTF-16: (0, 8) -> (0, 11) must map to exact byte range [13, 16).
    const auto utf16Range = LspRefactorAdapter::lspRangeToByteRange(
        view, LspRange{LspPosition{0, 8}, LspPosition{0, 11}}, LspPositionEncoding::Utf16);
    QVERIFY(utf16Range.has_value());
    QCOMPARE(utf16Range->begin.value, 13u);
    QCOMPARE(utf16Range->end.value, 16u);
    QCOMPARE(text.mid(static_cast<qsizetype>(utf16Range->begin.value),
                      static_cast<qsizetype>(utf16Range->length())),
             QByteArrayLiteral("foo"));

    // UTF-8: (0, 13) -> (0, 16) must map to the exact same byte range [13, 16).
    const auto utf8Range = LspRefactorAdapter::lspRangeToByteRange(
        view, LspRange{LspPosition{0, 13}, LspPosition{0, 16}}, LspPositionEncoding::Utf8);
    QVERIFY(utf8Range.has_value());
    QCOMPARE(*utf8Range, *utf16Range);

    // Reverse conversion ByteOffset -> LspPosition matches both encodings.
    const auto roundTripUtf16 =
        LspRefactorAdapter::byteOffsetToLspPosition(view, ByteOffset{13}, LspPositionEncoding::Utf16);
    QVERIFY(roundTripUtf16.has_value());
    QCOMPARE(*roundTripUtf16, (LspPosition{0, 8}));

    const auto roundTripUtf8 =
        LspRefactorAdapter::byteOffsetToLspPosition(view, ByteOffset{13}, LspPositionEncoding::Utf8);
    QVERIFY(roundTripUtf8.has_value());
    QCOMPARE(*roundTripUtf8, (LspPosition{0, 13}));

    // Line 1 after CRLF: "bar" starts at column 4 in both encodings.
    const auto barOffset = static_cast<std::uint64_t>(text.indexOf("bar"));
    const auto barFromUtf16 =
        LspRefactorAdapter::lspPositionToByteOffset(view, LspPosition{1, 4}, LspPositionEncoding::Utf16);
    QVERIFY(barFromUtf16.has_value());
    QCOMPARE(barFromUtf16->value, barOffset);

    // Splitting the surrogate pair of '🚀' (UTF-16 col 6 is halfway through [5, 7)) fails cleanly.
    const auto splitSurrogate =
        LspRefactorAdapter::lspPositionToByteOffset(view, LspPosition{0, 6}, LspPositionEncoding::Utf16);
    QVERIFY(!splitSurrogate.has_value());
    QCOMPARE(splitSurrogate.error().code, RefactorErrorCode::InvalidEdits);

    // Landing inside the 2-byte UTF-8 encoding of 'α' (byte 4) fails cleanly in UTF-8 mode.
    const auto midUtf8 =
        LspRefactorAdapter::lspPositionToByteOffset(view, LspPosition{0, 4}, LspPositionEncoding::Utf8);
    QVERIFY(!midUtf8.has_value());
    QCOMPARE(midUtf8.error().code, RefactorErrorCode::InvalidEdits);
  }

  void testMultiFileWorkspaceEditPreservesAllDocuments() {
    const QString pathHeader = QStringLiteral("/tmp/ws/math.hpp");
    const QString pathImpl = QStringLiteral("/tmp/ws/math.cpp");
    const QString pathCaller = QStringLiteral("/tmp/ws/main.cpp");

    const DocumentSnapshot snapHeader = DocumentSnapshot::fromUtf8(
        DocumentId::fromPath(pathHeader), DocumentRevision::fromVersion(3),
        QByteArrayLiteral("int oldName(int x);\n"), makeLang(QStringLiteral("cpp")));
    const DocumentSnapshot snapImpl = DocumentSnapshot::fromUtf8(
        DocumentId::fromPath(pathImpl), DocumentRevision::fromVersion(5),
        QByteArray("// \xCE\xB1\nint oldName(int x) { return x + 1; }\n"),
        makeLang(QStringLiteral("cpp")));
    const DocumentSnapshot snapCaller = DocumentSnapshot::fromUtf8(
        DocumentId::fromPath(pathCaller), DocumentRevision::fromVersion(2),
        QByteArrayLiteral("int run() { return oldName(7); }\n"), makeLang(QStringLiteral("cpp")));

    const auto lookup = [&](const DocumentId& id) -> std::optional<DocumentSnapshot> {
      if (id.filePath == pathHeader) return snapHeader;
      if (id.filePath == pathImpl) return snapImpl;
      if (id.filePath == pathCaller) return snapCaller;
      return std::nullopt;
    };

    const QJsonObject editJson{
        {QStringLiteral("documentChanges"),
         QJsonArray{
             QJsonObject{
                 {QStringLiteral("textDocument"),
                  QJsonObject{{QStringLiteral("uri"), lsp_code_action::toFileUri(pathHeader)},
                              {QStringLiteral("version"), 3}}},
                 {QStringLiteral("edits"),
                  QJsonArray{QJsonObject{
                      {QStringLiteral("range"), LspRange{LspPosition{0, 4}, LspPosition{0, 11}}.toJson()},
                      {QStringLiteral("newText"), QStringLiteral("computeNorm")},
                  }}},
             },
             QJsonObject{
                 {QStringLiteral("textDocument"),
                  QJsonObject{{QStringLiteral("uri"), lsp_code_action::toFileUri(pathImpl)},
                              {QStringLiteral("version"), 5}}},
                 {QStringLiteral("edits"),
                  QJsonArray{QJsonObject{
                      {QStringLiteral("range"), LspRange{LspPosition{1, 4}, LspPosition{1, 11}}.toJson()},
                      {QStringLiteral("newText"), QStringLiteral("computeNorm")},
                  }}},
             },
             QJsonObject{
                 {QStringLiteral("textDocument"),
                  QJsonObject{{QStringLiteral("uri"), lsp_code_action::toFileUri(pathCaller)},
                              {QStringLiteral("version"), 2}}},
                 {QStringLiteral("edits"),
                  QJsonArray{QJsonObject{
                      {QStringLiteral("range"), LspRange{LspPosition{0, 19}, LspPosition{0, 26}}.toJson()},
                      {QStringLiteral("newText"), QStringLiteral("computeNorm")},
                  }}},
             },
         }},
    };

    const PlanResult plan = LspRefactorAdapter::translateWorkspaceEdit(
        editJson, LspPositionEncoding::Utf16, lookup, QStringLiteral("Rename Symbol"));
    QVERIFY2(plan.has_value(), plan.has_value() ? "" : qPrintable(plan.error().message));
    QCOMPARE(plan->documents.size(), static_cast<std::size_t>(3));

    const auto outHeader = RefactorValidator::applyDocumentEdit(plan->documents[0], snapHeader);
    const auto outImpl = RefactorValidator::applyDocumentEdit(plan->documents[1], snapImpl);
    const auto outCaller = RefactorValidator::applyDocumentEdit(plan->documents[2], snapCaller);
    QVERIFY(outHeader.has_value());
    QVERIFY(outImpl.has_value());
    QVERIFY(outCaller.has_value());
    QCOMPARE(*outHeader, QByteArrayLiteral("int computeNorm(int x);\n"));
    QCOMPARE(*outImpl, QByteArray("// \xCE\xB1\nint computeNorm(int x) { return x + 1; }\n"));
    QCOMPARE(*outCaller, QByteArrayLiteral("int run() { return computeNorm(7); }\n"));
  }

  void testCapabilityGatingAndClangdCapabilitySync() {
    const DocumentSnapshot snap = DocumentSnapshot::fromUtf8(
        DocumentId::fromPath(QStringLiteral("/tmp/stencil.f90")), DocumentRevision::fromVersion(1),
        QByteArrayLiteral("real :: x\n"), makeLang(QStringLiteral("fortran")));
    const RefactorContext ctx{
        .document = snap,
        .language = snap.language,
        .selection = ByteRange{ByteOffset{0}, ByteOffset{4}},
        .readOnly = false,
    };

    LspRefactorAdapter adapter;

    // Unattached backend reports MissingBackend.
    QCOMPARE(adapter.checkAvailability(LspRefactorOperation::Rename, ctx).state,
             AvailabilityState::MissingBackend);

    // fortls-like server: supports rename and codeAction, but NOT range formatting.
    const QJsonObject fortlsCaps{
        {QStringLiteral("renameProvider"), true},
        {QStringLiteral("codeActionProvider"), true},
        {QStringLiteral("documentRangeFormattingProvider"), false},
    };
    adapter.setBackendAttached(true);
    adapter.setServerCapabilities(LspServerCapabilities::fromInitializeCapabilities(fortlsCaps, true));

    QCOMPARE(adapter.checkAvailability(LspRefactorOperation::Rename, ctx).state,
             AvailabilityState::Available);
    QCOMPARE(adapter.checkAvailability(LspRefactorOperation::CodeAction, ctx).state,
             AvailabilityState::Available);

    const Availability fmtAvail =
        adapter.checkAvailability(LspRefactorOperation::RangeFormatting, ctx);
    QCOMPARE(fmtAvail.state, AvailabilityState::Unsupported);
    QVERIFY(fmtAvail.reason.contains(QStringLiteral("documentRangeFormattingProvider")));

    // Verify ClangdLspClient stores negotiated capabilities on initialize reply (offline).
    ClangdLspClient clangd;
    const QJsonObject initReply{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("id"), 1},
        {QStringLiteral("result"),
         QJsonObject{
             {QStringLiteral("capabilities"),
              QJsonObject{
                  {QStringLiteral("positionEncoding"), QStringLiteral("utf-8")},
                  {QStringLiteral("renameProvider"), QJsonObject{{QStringLiteral("prepareProvider"), true}}},
                  {QStringLiteral("documentRangeFormattingProvider"), true},
                  {QStringLiteral("codeActionProvider"),
                   QJsonObject{{QStringLiteral("resolveProvider"), true}}},
              }},
         }},
    };
    clangd.processRawOutput(frameLspJson(initReply));
    QVERIFY(clangd.isInitialized());

    const LspServerCapabilities parsed = LspServerCapabilities::fromClangdClient(&clangd);
    QVERIFY(parsed.initialized);
    QCOMPARE(parsed.positionEncoding, LspPositionEncoding::Utf8);
    QVERIFY(parsed.renameProvider);
    QVERIFY(parsed.prepareRenameProvider);
    QVERIFY(parsed.documentRangeFormattingProvider);
    QVERIFY(parsed.codeActionProvider);
    QVERIFY(parsed.codeActionResolveProvider);
  }

  void testDelayedStaleResponseRejectedAndCancellationWorks() {
    const QString pathMain = QStringLiteral("/tmp/stale/main.cpp");
    const QString pathHdr = QStringLiteral("/tmp/stale/hdr.hpp");

    const DocumentSnapshot snapMainV1 = DocumentSnapshot::fromUtf8(
        DocumentId::fromPath(pathMain), DocumentRevision::fromVersion(1),
        QByteArrayLiteral("int foo = 1;\n"), makeLang(QStringLiteral("cpp")));
    const DocumentSnapshot snapHdrV1 = DocumentSnapshot::fromUtf8(
        DocumentId::fromPath(pathHdr), DocumentRevision::fromVersion(1),
        QByteArrayLiteral("extern int foo;\n"), makeLang(QStringLiteral("cpp")));

    DocumentRevision liveMainRev = DocumentRevision::fromVersion(1);
    DocumentRevision liveHdrRev = DocumentRevision::fromVersion(1);

    LspRefactorAdapter adapter;
    adapter.setBackendAttached(true);
    adapter.setServerCapabilities(LspServerCapabilities::fromInitializeCapabilities(
        QJsonObject{
            {QStringLiteral("renameProvider"), true},
            {QStringLiteral("documentRangeFormattingProvider"), true},
        },
        true));

    QJsonObject lastDispatched;
    adapter.setTransport([&](std::uint64_t, const QJsonObject& req) { lastDispatched = req; });
    adapter.setSnapshotLookup([&](const DocumentId& id) -> std::optional<DocumentSnapshot> {
      if (id.filePath == pathMain) return snapMainV1;
      if (id.filePath == pathHdr) return snapHdrV1;
      return std::nullopt;
    });
    adapter.setLiveRevisionLookup([&](const DocumentId& id) -> std::optional<DocumentRevision> {
      if (id.filePath == pathMain) return liveMainRev;
      if (id.filePath == pathHdr) return liveHdrRev;
      return std::nullopt;
    });

    const RefactorContext ctx{
        .document = snapMainV1,
        .language = snapMainV1.language,
        .selection = ByteRange{ByteOffset{4}, ByteOffset{7}},
        .readOnly = false,
    };

    // 1. Primary document changes from v1 -> v2 before delayed LSP reply arrives -> StaleSnapshot.
    std::optional<PlanResult> staleResult;
    QSignalSpy spy(&adapter, &LspRefactorAdapter::planCompleted);
    const auto reqId = adapter.requestRenameAsync(
        ctx, RenameArgs{QStringLiteral("bar")},
        [&](std::uint64_t, PlanResult res) { staleResult = std::move(res); });
    QVERIFY(reqId.has_value());
    QCOMPARE(lastDispatched.value(QStringLiteral("method")).toString(),
             QStringLiteral("textDocument/rename"));
    QCOMPARE(adapter.pendingRequestCount(), 1);

    // Mutate live document revision before response arrives.
    liveMainRev = DocumentRevision::fromVersion(2);

    const QJsonObject renameReply{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("id"), static_cast<qint64>(*reqId)},
        {QStringLiteral("result"),
         QJsonObject{
             {QStringLiteral("changes"),
              QJsonObject{
                  {lsp_code_action::toFileUri(pathMain),
                   QJsonArray{QJsonObject{
                       {QStringLiteral("range"),
                        LspRange{LspPosition{0, 4}, LspPosition{0, 7}}.toJson()},
                       {QStringLiteral("newText"), QStringLiteral("bar")},
                   }}},
              }},
         }},
    };
    adapter.handleAsyncResponse(*reqId, renameReply);

    QVERIFY(staleResult.has_value());
    QVERIFY(!staleResult->has_value());
    QCOMPARE(staleResult->error().code, RefactorErrorCode::StaleSnapshot);
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(1).toBool(), false);
    QCOMPARE(adapter.pendingRequestCount(), 0);

    // 2. Cooperative cancellation via std::stop_source before response arrives -> Cancelled.
    liveMainRev = DocumentRevision::fromVersion(1);
    std::stop_source stopSrc;
    std::optional<PlanResult> cancelResult;
    const auto reqId2 = adapter.requestRangeFormattingAsync(
        ctx, 2, true,
        [&](std::uint64_t, PlanResult res) { cancelResult = std::move(res); },
        stopSrc.get_token());
    QVERIFY(reqId2.has_value());
    stopSrc.request_stop();

    const QJsonObject fmtReply{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("id"), static_cast<qint64>(*reqId2)},
        {QStringLiteral("result"),
         QJsonArray{QJsonObject{
             {QStringLiteral("range"), LspRange{LspPosition{0, 0}, LspPosition{0, 12}}.toJson()},
             {QStringLiteral("newText"), QStringLiteral("int foo = 1;")},
         }}},
    };
    adapter.handleAsyncResponse(*reqId2, fmtReply);
    QVERIFY(cancelResult.has_value());
    QVERIFY(!cancelResult->has_value());
    QCOMPARE(cancelResult->error().code, RefactorErrorCode::Cancelled);

    // 3. Secondary file in multi-file WorkspaceEdit mutates while in flight -> StaleSnapshot.
    std::optional<PlanResult> secondaryStaleResult;
    const auto reqId3 = adapter.requestRenameAsync(
        ctx, RenameArgs{QStringLiteral("baz")},
        [&](std::uint64_t, PlanResult res) { secondaryStaleResult = std::move(res); });
    QVERIFY(reqId3.has_value());
    liveHdrRev = DocumentRevision::fromVersion(9);

    const QJsonObject multiReply{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("id"), static_cast<qint64>(*reqId3)},
        {QStringLiteral("result"),
         QJsonObject{
             {QStringLiteral("changes"),
              QJsonObject{
                  {lsp_code_action::toFileUri(pathMain),
                   QJsonArray{QJsonObject{
                       {QStringLiteral("range"),
                        LspRange{LspPosition{0, 4}, LspPosition{0, 7}}.toJson()},
                       {QStringLiteral("newText"), QStringLiteral("baz")},
                   }}},
                  {lsp_code_action::toFileUri(pathHdr),
                   QJsonArray{QJsonObject{
                       {QStringLiteral("range"),
                        LspRange{LspPosition{0, 11}, LspPosition{0, 14}}.toJson()},
                       {QStringLiteral("newText"), QStringLiteral("baz")},
                   }}},
              }},
         }},
    };
    adapter.handleAsyncResponse(*reqId3, multiReply);
    QVERIFY(secondaryStaleResult.has_value());
    QVERIFY(!secondaryStaleResult->has_value());
    QCOMPARE(secondaryStaleResult->error().code, RefactorErrorCode::StaleSnapshot);
  }
};

QTEST_MAIN(TestLspRefactorAdapter)
#include "test_lsp_refactor_adapter.moc"
