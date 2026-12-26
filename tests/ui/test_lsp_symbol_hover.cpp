/**
 * @file test_lsp_symbol_hover.cpp
 * @brief Red-Green TDD tests for LSP symbol hover tooltips via `ILspClient` & `LspSymbolHoverCard`.
 */

#include <QApplication>
#include <QFile>
#include <QKeyEvent>
#include <QLabel>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include "core/lsp/ClangdLspTextHelpers.hpp"
#include "core/lsp/ILspClient.hpp"
#include "core/lsp/LspClientRegistry.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/views/editor/LspDiagnosticHoverCard.hpp"
#include "ui/views/editor/LspSymbolHoverCard.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

using namespace gridlock::core;
using namespace gridlock::ui;

namespace {

class MockHoverLspClient final : public ILspClient {
  Q_OBJECT

 public:
  explicit MockHoverLspClient(QObject* parent = nullptr) : ILspClient(parent) {}

  QString serverId() const override { return QStringLiteral("mock-hover-lsp"); }
  bool supportsFile(const QString& filePath) const override {
    const QString ext = QFileInfo(filePath.trimmed()).suffix().toLower();
    return ext == QLatin1String("cpp") || ext == QLatin1String("rs");
  }
  QString fileLanguageId(const QString& filePath) const override {
    return filePath.endsWith(QStringLiteral(".rs")) ? QStringLiteral("rust")
                                                    : QStringLiteral("cpp");
  }
  bool isRunning() const override { return true; }
  QJsonObject serverCapabilitiesForFile(const QString&) const override {
    return QJsonObject{{QStringLiteral("hoverProvider"), true}};
  }
  void setWorkspaceRoot(const QString&) override {}
  void syncDocument(const QString& filePath, const QString&) override {
    m_docVersions[filePath] = m_docVersions.value(filePath, 0) + 1;
  }
  void closeDocument(const QString& filePath) override { m_docVersions.remove(filePath); }
  int documentVersion(const QString& filePath) const override {
    return m_docVersions.value(filePath, 0);
  }
  void cancelRequestForFile(const QString&, int requestId) override {
    m_cancelledIds.append(requestId);
  }
  void shutdownClient() override {}

  int requestHoverAsync(const QString& filePath,
                        const QString&,
                        int zeroBasedLine,
                        int utf16Col,
                        const QPoint& globalPos) override {
    const int id = ++m_nextReqId;
    ++m_hoverCallCount;
    m_lastFile = filePath;
    m_lastLine0 = zeroBasedLine;
    m_lastCol16 = utf16Col;
    m_lastGlobalPos = globalPos;
    return id;
  }
  int requestReferencesAsync(const QString&, const QString&, int, int, bool) override { return 0; }
  quint64 requestCodeActionsAsync(const QString&, const QString&, const LspRange&,
                                  const QVector<LspDiagnostic>&, const QPoint&,
                                  const QStringList&) override {
    return 0;
  }
  int resolveCodeActionForFileAsync(const QString&, const LspCodeActionItem&) override { return 0; }
  int executeCommandForFileAsync(const QString&, const QString&, const QJsonArray&) override {
    return 0;
  }

  void deliverHover(int reqId, const QString& filePath, const QString& markdown,
                    const QPoint& globalPos) {
    emit lspHoverReady(reqId, filePath, markdown, globalPos);
  }

  void resetCalls() {
    m_hoverCallCount = 0;
    m_lastFile.clear();
    m_lastLine0 = -1;
    m_lastCol16 = -1;
    m_cancelledIds.clear();
  }

  int m_nextReqId = 0;
  int m_hoverCallCount = 0;
  QString m_lastFile;
  int m_lastLine0 = -1;
  int m_lastCol16 = -1;
  QPoint m_lastGlobalPos;
  QVector<int> m_cancelledIds;
  QHash<QString, int> m_docVersions;
};

QPoint viewPosForLineAndCol(SourceCodeView& view, int lineOneBased, int colUtf16) {
  const auto& eng = view.bufferEngine();
  const size_t ln0 = static_cast<size_t>((std::max)(0, lineOneBased - 1));
  const QString lineStr = view.lineText(lineOneBased);
  const int clamped = std::clamp(colUtf16, 0, static_cast<int>(lineStr.size()));
  const size_t byteOff =
      eng.line_range(ln0).start_byte + static_cast<size_t>(lineStr.left(clamped).toUtf8().size());
  const QRect vpRect = view.editorViewport()->byte_to_cursor_rect(byteOff);
  return view.viewport()->mapTo(&view, vpRect.center());
}

}  // namespace

class TestLspSymbolHover final : public QObject {
  Q_OBJECT

 private slots:
  void initTestCase() {
    QVERIFY(m_cfgDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", m_cfgDir.path().toUtf8());
    QFile cfg(m_cfgDir.filePath(QStringLiteral("config.toml")));
    QVERIFY(cfg.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(cfg.write("schema_version = 1\n"), qint64(19));
    cfg.close();
    QVERIFY(ConfigManager::instance()
                .reloadGlobalConfigStaged(m_cfgDir.filePath(QStringLiteral("config.toml")))
                .ok);
  }

  void testDiagnosticPriorityThenCleanSymbolHoverAndHtmlEscaping() {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    const QString cppPath = ws.filePath(QStringLiteral("hover_demo.cpp"));
    const QString src = QStringLiteral(
        "// line 1\n"
        "// line 2\n"
        "// line 3\n"
        "// line 4\n"
        "int compute_hover_sum(int a, int b) { return a + b; }\n"
        "int broken = \"bad\";\n"
        "int res = compute_hover_sum(1, 2);\n");
    QFile f(cppPath);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(f.write(src.toUtf8()), qint64(src.toUtf8().size()));
    f.close();

    LspClientRegistry reg;
    MockHoverLspClient mock;
    reg.registerClient(&mock);

    SourceCodeView view;
    view.setLspRegistry(&reg);
    view.setDebugHoverActive(false);
    view.resize(900, 500);
    view.show();
    view.setCurrentFile(cppPath);
    view.setPlainText(src);
    QApplication::processEvents();

    // Seed diagnostic on line 6 (`broken`).
    view.setDiagnostics({LspDiagnostic{6, 4, 10, 1, QStringLiteral("cannot convert string to int")}});

    // 1. Hovering diagnostic line 6 renders LspDiagnosticHoverCard and does NOT fire symbol hover.
    const QPoint diagPos = viewPosForLineAndCol(view, 6, 6);
    QVERIFY(view.triggerHoverAtViewPos(diagPos, view.mapToGlobal(diagPos)));
    QVERIFY(view.diagnosticHoverCard() != nullptr);
    QVERIFY(view.diagnosticHoverCard()->isVisible());
    QCOMPARE(mock.m_hoverCallCount, 0);

    // 2. Dismiss diagnostic card and hover clean symbol `compute_hover_sum` on line 7.
    view.dismissDiagnosticHoverCard();
    QVERIFY(!view.diagnosticHoverCard()->isVisible());

    const int colCompute = static_cast<int>(view.lineText(7).indexOf(QStringLiteral("compute_hover_sum"))) + 3;
    const QPoint symPos = viewPosForLineAndCol(view, 7, colCompute);
    QVERIFY(view.triggerHoverAtViewPos(symPos, view.mapToGlobal(symPos)));
    QCOMPARE(mock.m_hoverCallCount, 1);
    QCOMPARE(mock.m_lastLine0, 6);  // 0-based line 6 == 1-based line 7
    QCOMPARE(mock.m_lastCol16, colCompute);

    // Deliver MarkupContent (markdown) with embedded malicious HTML that must be safely escaped.
    const QString payload = QStringLiteral(
        "```cpp\nint compute_hover_sum(int a, int b)\n```\n"
        "Sums inputs <script>alert(1)</script> & <img src=x onerror=alert(2)> with `fast` path.");
    mock.deliverHover(mock.m_nextReqId, cppPath, payload, mock.m_lastGlobalPos);
    QApplication::processEvents();

    LspSymbolHoverCard* card = view.symbolHoverCard();
    QVERIFY(card != nullptr);
    QVERIFY(card->isVisible());
    QCOMPARE(card->objectName(), QStringLiteral("lspSymbolHoverCard"));
    QCOMPARE(card->accessibleName(), QStringLiteral("Symbol Hover Information"));
    QCOMPARE(card->windowType(), Qt::ToolTip);
    QVERIFY2(card->windowType() != Qt::Popup,
             "Symbol hover card must not use Qt::Popup (AT-SPI2 hides Qt::Popup children)");
    QVERIFY(card->renderedPlainText().contains(QStringLiteral("compute_hover_sum")));
    QVERIFY(card->contentLabel() != nullptr);
    QVERIFY(card->contentLabel()->accessibleName().contains(QStringLiteral("compute_hover_sum")));
    QVERIFY2(card->renderedRichHtml().contains(QStringLiteral("&lt;script&gt;alert(1)&lt;/script&gt;")),
             "Raw <script> tags must be HTML-escaped");
    QVERIFY2(!card->renderedRichHtml().contains(QStringLiteral("<script>")),
             "Unescaped <script> tag must never appear in rich HTML");
    QVERIFY2(!card->renderedRichHtml().contains(QStringLiteral("<img ")),
             "Unescaped <img> tag must never appear in rich HTML");

    // 3. Verify MarkedString & array payloads extract cleanly too.
    const QJsonObject markedArr{
        {QStringLiteral("contents"),
         QJsonArray{QStringLiteral("Plain MarkedString"),
                    QJsonObject{{QStringLiteral("language"), QStringLiteral("cpp")},
                                {QStringLiteral("value"), QStringLiteral("int x;")}}}},
    };
    const QString extracted = detail::extractHoverMarkdown(markedArr);
    QVERIFY(extracted.contains(QStringLiteral("Plain MarkedString")));
    QVERIFY(extracted.contains(QStringLiteral("int x;")));
    card->showHoverMarkdown(extracted, mock.m_lastGlobalPos);
    QVERIFY(card->isVisible());
    QVERIFY(card->renderedPlainText().contains(QStringLiteral("Plain MarkedString")));
    QVERIFY(card->renderedPlainText().contains(QStringLiteral("int x;")));

    // 4. Verify theme-awareness across dark/light/solarized_dark (zero crash, style reloads).
    ThemeManager::instance().applyTheme(QStringLiteral("solarized_dark"));
    card->reloadStyle();
    QVERIFY(card->isVisible());
  }

  void testStaleRequestIdBufferEditAndEmptyHoverSuppression() {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    const QString cppPath = ws.filePath(QStringLiteral("stale_demo.cpp"));
    QFile f(cppPath);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(f.write("int alpha = 1;\nint beta = alpha;\n"), qint64(33));
    f.close();

    LspClientRegistry reg;
    MockHoverLspClient mock;
    reg.registerClient(&mock);

    SourceCodeView view;
    view.setLspRegistry(&reg);
    view.setDebugHoverActive(false);
    view.resize(800, 400);
    view.show();
    view.setCurrentFile(cppPath);
    view.setPlainText(QStringLiteral("int alpha = 1;\nint beta = alpha;\n"));
    QApplication::processEvents();

    // Trigger hover #1 on `alpha`, then supersede with hover #2 on `beta`.
    const QPoint posA = viewPosForLineAndCol(view, 1, 5);
    QVERIFY(view.triggerHoverAtViewPos(posA, view.mapToGlobal(posA)));
    const int req1 = mock.m_nextReqId;

    const QPoint posB = viewPosForLineAndCol(view, 2, 5);
    QVERIFY(view.triggerHoverAtViewPos(posB, view.mapToGlobal(posB)));
    const int req2 = mock.m_nextReqId;
    QVERIFY(req2 > req1);
    QVERIFY(mock.m_cancelledIds.contains(req1));

    // Stale reply for req1 must be ignored completely.
    mock.deliverHover(req1, cppPath, QStringLiteral("stale int alpha"), mock.m_lastGlobalPos);
    QVERIFY(view.symbolHoverCard() == nullptr || !view.symbolHoverCard()->isVisible());

    // Valid reply for req2 displays card.
    mock.deliverHover(req2, cppPath, QStringLiteral("int beta"), mock.m_lastGlobalPos);
    QVERIFY(view.symbolHoverCard() != nullptr && view.symbolHoverCard()->isVisible());
    QCOMPARE(view.symbolHoverCard()->renderedPlainText(), QStringLiteral("int beta"));

    // Empty/null hover response hides card rather than flashing an empty box.
    const QPoint posA2 = viewPosForLineAndCol(view, 1, 5);
    QVERIFY(view.triggerHoverAtViewPos(posA2, view.mapToGlobal(posA2)));
    const int req3 = mock.m_nextReqId;
    mock.deliverHover(req3, cppPath, QStringLiteral("   \n  "), mock.m_lastGlobalPos);
    QVERIFY(!view.symbolHoverCard()->isVisible());

    // Buffer edit invalidates in-flight hover request so late reply is dropped.
    QVERIFY(view.triggerHoverAtViewPos(posB, view.mapToGlobal(posB)));
    const int req4 = mock.m_nextReqId;
    view.bufferEngine().replace_range(0, 0, "// edited\n");
    QApplication::processEvents();
    mock.deliverHover(req4, cppPath, QStringLiteral("late after edit"), mock.m_lastGlobalPos);
    QVERIFY(!view.symbolHoverCard()->isVisible());
  }

  void testDebuggingHoverTakesPriorityOverLspHoverAndDismissalWorks() {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    const QString cppPath = ws.filePath(QStringLiteral("debug_prio.cpp"));
    QFile f(cppPath);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(f.write("int counter = 7;\n"), qint64(17));
    f.close();

    LspClientRegistry reg;
    MockHoverLspClient mock;
    reg.registerClient(&mock);

    SourceCodeView view;
    view.setLspRegistry(&reg);
    view.setDebugHoverActive(true);
    view.resize(800, 400);
    view.show();
    view.setCurrentFile(cppPath);
    view.setPlainText(QStringLiteral("int counter = 7;\n"));
    QApplication::processEvents();

    QSignalSpy dbgHoverSpy(&view, &SourceCodeView::hoverVariableRequested);
    const QPoint pos = viewPosForLineAndCol(view, 1, 6);
    QVERIFY(view.triggerHoverAtViewPos(pos, view.mapToGlobal(pos)));

    // Priority 2: debugger hoverVariableRequested fires, LSP hover does NOT fire eagerly.
    QCOMPARE(dbgHoverSpy.count(), 1);
    QCOMPARE(dbgHoverSpy.first().at(0).toString(), QStringLiteral("counter"));
    QCOMPARE(mock.m_hoverCallCount, 0);

    // Explicit debugger-unavailable fallback may invoke LSP hover cleanly.
    QVERIFY(view.requestLspSymbolHoverAtLastPos(view.mapToGlobal(pos)));
    QCOMPARE(mock.m_hoverCallCount, 1);
    mock.deliverHover(mock.m_nextReqId, cppPath, QStringLiteral("int counter"), mock.m_lastGlobalPos);
    QVERIFY(view.symbolHoverCard() != nullptr && view.symbolHoverCard()->isVisible());

    // Keypress dismisses card cleanly.
    QKeyEvent keyEv(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QCoreApplication::sendEvent(&view, &keyEv);
    QVERIFY(!view.symbolHoverCard()->isVisible());

    // Re-show and verify hiding widget (tab switch) dismisses card cleanly.
    QVERIFY(view.requestLspSymbolHoverAtLastPos(view.mapToGlobal(pos)));
    mock.deliverHover(mock.m_nextReqId, cppPath, QStringLiteral("int counter"), mock.m_lastGlobalPos);
    QVERIFY(view.symbolHoverCard()->isVisible());
    view.hide();
    QApplication::processEvents();
    QVERIFY(!view.symbolHoverCard()->isVisible());
  }

 private:
  QTemporaryDir m_cfgDir;
};

QTEST_MAIN(TestLspSymbolHover)
#include "test_lsp_symbol_hover.moc"
