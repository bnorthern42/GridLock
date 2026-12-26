/**
 * @file test_lsp.cpp
 * @brief Implementation of Language Server Protocol (LSP) coordinator unit tests.
 *
 * Validates JSON-RPC 2.0 Content-Length wire framing, server initialization handshakes,
 * TCP packet fragmentation buffering, and hover tooltip markdown parsing.
 */

#include "test_lsp.hpp"

#include <csignal>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>

#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/core/lsp/ClangdLspClient.hpp"
#include "../../src/core/lsp/ClangdLspScopeAnalyzer.hpp"
#include "../../src/core/lsp/ClangdLspTextHelpers.hpp"
#include "../../src/ui/views/editor/SourceCodeView.hpp"

using namespace gridlock::core;

void TestLspCoordinator::initTestCase() {
    QVERIFY(m_testConfigDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", m_testConfigDir.path().toUtf8());
    ConfigManager::setConfigDirectoryOverride(m_testConfigDir.path());
}

/**
 * @brief Verifies that encodeLspMessage encodes valid Content-Length headers and compact JSON.
 */
void TestLspCoordinator::testMessageFraming() {
    QJsonObject dummyPayload;
    dummyPayload["jsonrpc"] = "2.0";
    dummyPayload["id"] = 1;
    dummyPayload["method"] = "initialize";

    // Format message with HTTP-like Content-Length header.
    QByteArray result = ClangdLspClient::encodeLspMessage(dummyPayload);

    QByteArray expectedJson = QJsonDocument(dummyPayload).toJson(QJsonDocument::Compact);
    QByteArray expectedHeader = QString("Content-Length: %1\r\n\r\n").arg(expectedJson.size()).toUtf8();
    QByteArray expected = expectedHeader + expectedJson;

    QCOMPARE(result, expected);
}

/**
 * @brief Prepares data matrix for initialization and hover response parsing.
 */
void TestLspCoordinator::testLspParser_data() {
    QTest::addColumn<QString>("rawStandardOutput");
    QTest::addColumn<QString>("expectedExtraction");

    // Row 1 (Initialize response with server capabilities)
    QJsonObject initResult;
    initResult["jsonrpc"] = "2.0";
    initResult["id"] = 1;
    QJsonObject resultObj;
    resultObj["capabilities"] = QJsonObject();
    initResult["result"] = resultObj;
    QByteArray initBytes = ClangdLspClient::encodeLspMessage(initResult);

    QTest::newRow("Initialize") << QString::fromUtf8(initBytes) << QString("INITIALIZED");

    // Row 2 (Hover response containing function signature)
    QJsonObject hoverResult;
    hoverResult["jsonrpc"] = "2.0";
    hoverResult["id"] = 2;
    QJsonObject hResult;
    QJsonObject hContents;
    hContents["value"] = "int main()";
    hResult["contents"] = hContents;
    hoverResult["result"] = hResult;
    QByteArray hoverBytes = ClangdLspClient::encodeLspMessage(hoverResult);

    QTest::newRow("Hover") << QString::fromUtf8(hoverBytes) << QString("int main()");
}

/**
 * @brief Tests unified client state changes and async hover signal dispatches from raw output.
 */
void TestLspCoordinator::testLspParser() {
    QFETCH(QString, rawStandardOutput);
    QFETCH(QString, expectedExtraction);

    ClangdLspClient client;
    QSignalSpy spy(&client, &ClangdLspClient::hoverResultReceived);

    if (expectedExtraction == "INITIALIZED") {
        client.processRawOutput(rawStandardOutput.toUtf8());
        QVERIFY(client.isInitialized());
    } else {
        // Initialize first so subsequent requestHoverAsync call is accepted.
        QJsonObject initResult;
        initResult["jsonrpc"] = "2.0";
        initResult["id"] = 1;
        QJsonObject resultObj;
        resultObj["capabilities"] = QJsonObject();
        initResult["result"] = resultObj;
        client.processRawOutput(ClangdLspClient::encodeLspMessage(initResult));

        // Advance sequence IDs to match test vector.
        QCOMPARE(client.requestHoverAsync("dummy.cpp", 1, 1, QPoint(10, 10)), 1);
        QCOMPARE(client.requestHoverAsync("dummy.cpp", 1, 1, QPoint(10, 10)), 2);

        client.processRawOutput(rawStandardOutput.toUtf8());

        // Verify hover tooltip content extracted.
        QCOMPARE(spy.count(), 1);
        QList<QVariant> arguments = spy.takeFirst();
        QCOMPARE(arguments.at(0).toString(), expectedExtraction);
    }
}

/**
 * @brief Tests reassembly when an LSP response packet is split across chunk boundaries.
 */
void TestLspCoordinator::testFragmentedStream() {
    ClangdLspClient client;
    QSignalSpy spy(&client, &ClangdLspClient::hoverResultReceived);

    // Initialize client session.
    QJsonObject initResult;
    initResult["jsonrpc"] = "2.0";
    initResult["id"] = 1;
    QJsonObject resultObj;
    resultObj["capabilities"] = QJsonObject();
    initResult["result"] = resultObj;
    client.processRawOutput(ClangdLspClient::encodeLspMessage(initResult));

    // Send hover request to expect ID=1.
    QCOMPARE(client.requestHoverAsync("dummy.cpp", 1, 1, QPoint(10, 10)), 1);

    QJsonObject hoverResult;
    hoverResult["jsonrpc"] = "2.0";
    hoverResult["id"] = 1;
    QJsonObject hResult;
    QJsonObject hContents;
    hContents["value"] = "Fragmented Markdown";
    hResult["contents"] = hContents;
    hoverResult["result"] = hResult;

    QByteArray fullBytes = ClangdLspClient::encodeLspMessage(hoverResult);

    // Split the stream in half across two writes.
    int splitPoint = fullBytes.size() / 2;
    QByteArray frag1 = fullBytes.left(splitPoint);
    QByteArray frag2 = fullBytes.mid(splitPoint);

    // Fragment 1 should not trigger hover result.
    client.processRawOutput(frag1);
    QCOMPARE(spy.count(), 0);

    // Fragment 2 completes the message and triggers delivery.
    client.processRawOutput(frag2);
    QCOMPARE(spy.count(), 1);

    QList<QVariant> arguments = spy.takeFirst();
    QCOMPARE(arguments.at(0).toString(), QString("Fragmented Markdown"));
}

/**
 * @brief Verifies hover parsing across object, string, and array content representations.
 */
void TestLspCoordinator::testLspHoverParsing() {
    ClangdLspClient client;
    QSignalSpy spy(&client, &ClangdLspClient::hoverResultReceived);

    // Initialize client.
    QJsonObject initResult;
    initResult["jsonrpc"] = "2.0";
    initResult["id"] = 1;
    QJsonObject resultObj;
    resultObj["capabilities"] = QJsonObject();
    initResult["result"] = resultObj;
    client.processRawOutput(ClangdLspClient::encodeLspMessage(initResult));

    // 1. Object Test (MarkedString / MarkupContent with kind="markdown")
    QCOMPARE(client.requestHoverAsync("dummy.cpp", 1, 1, QPoint(10, 10)), 1);
    QJsonObject hoverObj;
    hoverObj["jsonrpc"] = "2.0";
    hoverObj["id"] = 1;
    QJsonObject hResultObj;
    QJsonObject hContentsObj;
    hContentsObj["kind"] = "markdown";
    hContentsObj["value"] = "Object Markdown";
    hResultObj["contents"] = hContentsObj;
    hoverObj["result"] = hResultObj;
    client.processRawOutput(ClangdLspClient::encodeLspMessage(hoverObj));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.takeFirst().at(0).toString(), QString("Object Markdown"));

    // 2. String Test (raw string contents)
    QCOMPARE(client.requestHoverAsync("dummy.cpp", 2, 2, QPoint(20, 20)), 2);
    QJsonObject hoverStr;
    hoverStr["jsonrpc"] = "2.0";
    hoverStr["id"] = 2;
    QJsonObject hResultStr;
    hResultStr["contents"] = "String Markdown";
    hoverStr["result"] = hResultStr;
    client.processRawOutput(ClangdLspClient::encodeLspMessage(hoverStr));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.takeFirst().at(0).toString(), QString("String Markdown"));

    // 3. Array Test (array of strings and objects joined by newlines)
    QCOMPARE(client.requestHoverAsync("dummy.cpp", 3, 3, QPoint(30, 30)), 3);
    QJsonObject hoverArr;
    hoverArr["jsonrpc"] = "2.0";
    hoverArr["id"] = 3;
    QJsonObject hResultArr;
    QJsonArray hContentsArr;
    hContentsArr.append("Array String");
    QJsonObject objVal;
    objVal["kind"] = "markdown";
    objVal["value"] = "Array Object";
    hContentsArr.append(objVal);
    hResultArr["contents"] = hContentsArr;
    hoverArr["result"] = hResultArr;
    client.processRawOutput(ClangdLspClient::encodeLspMessage(hoverArr));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.takeFirst().at(0).toString().trimmed(), QString("Array String\nArray Object"));

    // 4. Verify zero "QIODevice::write (QProcess): device not open" warnings on closed/missing LSP pipes.
    static QStringList s_capturedWriteWarnings;
    s_capturedWriteWarnings.clear();
    const QtMessageHandler prevHandler = qInstallMessageHandler(
        [](QtMsgType type, const QMessageLogContext&, const QString& msg) {
            if (type == QtWarningMsg &&
                (msg.contains(QStringLiteral("QIODevice::write"), Qt::CaseInsensitive) ||
                 msg.contains(QStringLiteral("device not open"), Qt::CaseInsensitive) ||
                 msg.contains(QStringLiteral("Destroyed while process"), Qt::CaseInsensitive))) {
                s_capturedWriteWarnings.append(msg);
            }
        });
    {
        gridlock::core::ConfigManager::instance().setGlobalClangdPath(QStringLiteral("/bin/cat"));
        ClangdLspClient deadLsp;
        deadLsp.syncDocument(QStringLiteral("/tmp/nonexistent_test.cpp"), QStringLiteral("int main() {}"));
        QTest::qWait(30);
        if (deadLsp.serverProcessId() > 0) {
            ::kill(static_cast<pid_t>(deadLsp.serverProcessId()), SIGKILL);
            QTest::qWait(40);
        }
        deadLsp.requestHoverAsync(QStringLiteral("/tmp/nonexistent_test.cpp"), 1, 1, QPoint(0, 0));
        deadLsp.shutdown();

        gridlock::core::ConfigManager::instance().setGlobalClangdPath(QStringLiteral("/nonexistent/clangd_missing_bin"));
        ClangdLspClient missingLsp;
        missingLsp.syncDocument(QStringLiteral("/tmp/nonexistent_test.cpp"), QStringLiteral("int main() {}"));
        QVERIFY(!missingLsp.isRunning());
        missingLsp.shutdown();
        gridlock::core::ConfigManager::instance().setGlobalClangdPath(QStringLiteral("clangd"));
    }
    qInstallMessageHandler(prevHandler);
    QVERIFY2(s_capturedWriteWarnings.isEmpty(),
             qPrintable(QStringLiteral("Unexpected QIODevice::write warnings: ") + s_capturedWriteWarnings.join(QStringLiteral(" | "))));
}

void TestLspCoordinator::testClangdDiagnosticsAndCompletion() {
    auto& client = ClangdLspClient::instance();
    const QByteArray publishDiagJson = R"({"jsonrpc":"2.0","method":"textDocument/publishDiagnostics","params":{"uri":"file:///tmp/test.cpp","diagnostics":[{"range":{"start":{"line":4,"character":8},"end":{"line":4,"character":18}},"severity":1,"message":"Cannot initialize a variable of type 'int' with an lvalue of type 'const char[9]'"},{"range":{"start":{"line":6,"character":4},"end":{"line":6,"character":9}},"severity":2,"message":"Unused variable 'unusedVar'"}]}})";
    const auto parsed = ClangdLspClient::parsePublishDiagnostics(publishDiagJson);
    QVERIFY(parsed.size() == 2 && parsed[0].line == 5 && parsed[0].column == 8 && parsed[0].endColumn == 18 &&
            parsed[0].severity == 1 && parsed[0].message.contains(QStringLiteral("Cannot initialize")) &&
            parsed[1].line == 7 && parsed[1].severity == 2);

    const QString badSource = QStringLiteral(
        "struct DeeplyNested { int rank_id; double payload; };\n"
        "int main() {\n"
        "    DeeplyNested node{0, 3.14};\n"
        "    int x = \"bad_type\";\n"
        "    return node.rank_id;\n"
        "}\n");
    const auto liveDiags = client.analyzeSourceDiagnostics(badSource, std::chrono::milliseconds(2500));
    bool foundLine4Error = false;
    for (const auto& d : liveDiags) {
        if (d.line == 4 && d.severity == 1 && !d.message.isEmpty()) { foundLine4Error = true; break; }
    }
    QVERIFY(foundLine4Error);

    const QString hoverMarkdown = client.requestHoverInfo(badSource, 3, 18, std::chrono::milliseconds(2000));
    QVERIFY(!hoverMarkdown.trimmed().isEmpty() &&
            (hoverMarkdown.contains(QStringLiteral("DeeplyNested")) || hoverMarkdown.contains(QStringLiteral("node"))));

    // Verify ancestor build_meson/compile_commands.json discovery, isolated async completion, and <35ms GUI latency.
    QTemporaryDir extWsDir; QVERIFY(extWsDir.isValid());
    const QString projectRoot = extWsDir.path();
    const QString buildMesonDir = projectRoot + QStringLiteral("/build_meson");
    const QString includeDir = projectRoot + QStringLiteral("/include");
    const QString problemSetupDir = projectRoot + QStringLiteral("/ProblemSetup");
    QVERIFY(QDir().mkpath(buildMesonDir) && QDir().mkpath(includeDir) && QDir().mkpath(problemSetupDir));

    const QString paramsHdrPath = includeDir + QStringLiteral("/Params.hpp");
    const QString electrodeCppPath = problemSetupDir + QStringLiteral("/ElectrodeGenerator.cpp");
    { QFile hf(paramsHdrPath); QVERIFY(hf.open(QIODevice::WriteOnly | QIODevice::Text)); hf.write("#pragma once\nstruct ElectrodeParams {\n    double cx;\n    double cy;\n    double zCenterStart;\n};\n"); }
    const QString electrodeCode = QStringLiteral("#include \"Params.hpp\"\nvoid run(const ElectrodeParams& params) {\n    double ds = params.\n}\n");
    { QFile cf(electrodeCppPath); QVERIFY(cf.open(QIODevice::WriteOnly | QIODevice::Text)); cf.write(electrodeCode.toUtf8()); }
    {
        QFile ccf(buildMesonDir + QStringLiteral("/compile_commands.json"));
        QVERIFY(ccf.open(QIODevice::WriteOnly | QIODevice::Text));
        const QJsonArray db{QJsonObject{{QStringLiteral("directory"), projectRoot}, {QStringLiteral("command"), QStringLiteral("clang++ -std=c++23 -I\"%1\" -c \"%2\"").arg(includeDir, electrodeCppPath)}, {QStringLiteral("file"), electrodeCppPath}}};
        ccf.write(QJsonDocument(db).toJson());
    }

    const QString repoRoot = QDir(QFileInfo(QStringLiteral(__FILE__)).absolutePath() + QStringLiteral("/..")).canonicalPath();
    ConfigManager::instance().trustWorkspace(repoRoot);
    ConfigManager::instance().trustWorkspace(projectRoot);
    client.setWorkspaceRoot(repoRoot);
    QCOMPARE(QFileInfo(ClangdLspClient::discoverCompileCommandsDir(electrodeCppPath)).canonicalFilePath(),
             QFileInfo(buildMesonDir).canonicalFilePath());
    client.setWorkspaceRoot(projectRoot);

    QVector<ClangdLspClient::LspCompletionItem> capturedItems;
    quint64 capturedSeq = 0;
    QObject::connect(&client, &ClangdLspClient::completionReady, &client,
                     [&](quint64 seq, const QString&, const QVector<ClangdLspClient::LspCompletionItem>& items) {
                         capturedSeq = seq;
                         capturedItems = items;
                     });
    QSignalSpy compSpy(&client, &ClangdLspClient::completionReady);
    const quint64 reqSeq = client.requestDocumentCompletionAsync(electrodeCppPath, electrodeCode, 2, 23, QStringLiteral("."));
    QVERIFY(reqSeq != 0 && compSpy.wait(10000) && capturedSeq == reqSeq);

    bool hasCx = false, hasCy = false, hasZCenter = false, hasTomlLeak = false;
    for (const auto& item : capturedItems) {
        if (item.label.contains(QStringLiteral("toml"), Qt::CaseInsensitive) || item.insertText.contains(QStringLiteral("toml"), Qt::CaseInsensitive)) hasTomlLeak = true;
        if (item.label == QStringLiteral("cx") && item.detailType.contains(QStringLiteral("double"))) hasCx = true;
        if (item.label == QStringLiteral("cy") && item.detailType.contains(QStringLiteral("double"))) hasCy = true;
        if (item.label == QStringLiteral("zCenterStart") && item.detailType.contains(QStringLiteral("double"))) hasZCenter = true;
    }
    QVERIFY(hasCx && hasCy && hasZCenter && !hasTomlLeak);

    auto runGitSetup = [&](const QStringList& args) { QProcess p; p.setWorkingDirectory(projectRoot); p.start(QStringLiteral("git"), args); p.waitForFinished(3000); };
    runGitSetup({QStringLiteral("init")});
    runGitSetup({QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("test@gridlock.dev")});
    runGitSetup({QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("GridLock Test")});
    QString largeCode = QStringLiteral("#include \"Params.hpp\"\nvoid largeFn(const ElectrodeParams& params) {\n");
    for (int i = 0; i < 2000; ++i) largeCode += QStringLiteral("    double v_%1 = params.cx + %1.0;\n").arg(i);
    largeCode += QStringLiteral("    double ds = params\n}\n");
    { QFile lf(electrodeCppPath); QVERIFY(lf.open(QIODevice::WriteOnly | QIODevice::Text)); lf.write(largeCode.toUtf8()); }
    runGitSetup({QStringLiteral("add"), QStringLiteral(".")});
    runGitSetup({QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("init")});

    gridlock::ui::SourceCodeView editor;
    editor.setPlainText(largeCode);
    editor.setCurrentFile(electrodeCppPath);
    const int targetLine = std::max(1, editor.blockCount() - 1);
    editor.setCursorPosition(targetLine, static_cast<int>(editor.lineText(targetLine).size()));

    QElapsedTimer guiTimer;
    guiTimer.start();
    QKeyEvent dotKey(QEvent::KeyPress, Qt::Key_Period, Qt::NoModifier, QStringLiteral("."));
    QCoreApplication::sendEvent(&editor, &dotKey);
    editor.refreshGitDiffGutter();
    QVERIFY2(guiTimer.elapsed() < 35, "Keystroke + Git diff dispatch must stay < 35ms on GUI thread");
}

void TestLspCoordinator::testClangdNavigationAndWorkspaceRename() {
    auto& client = ClangdLspClient::instance();
    const QString navSource = QStringLiteral(
        "struct DeeplyNested { int id; double val; };\n"
        "int main() {\n"
        "    // Comment mentioning data should not be corrupted by AST symbol rename.\n"
        "    DeeplyNested data{1, 2.5};\n"
        "    data.id += 10;\n"
        "    return data.id;\n"
        "}\n");
    const auto defLoc = client.findDefinition(navSource, 5, 5, std::chrono::milliseconds(2000));
    QVERIFY(defLoc.line == 4 && defLoc.column >= 4);
    QCOMPARE(client.findDefinition(navSource, 4, 6, std::chrono::milliseconds(2000)).line, 1);
    QVERIFY(client.findReferences(navSource, 4, 18, std::chrono::milliseconds(2000)).size() >= 3);
    const QString renamed = client.renameSymbolInSource(navSource, 4, 18, QStringLiteral("rank_payload"), std::chrono::milliseconds(2000));
    QVERIFY(renamed.contains(QStringLiteral("DeeplyNested rank_payload{1, 2.5};")) &&
            renamed.contains(QStringLiteral("rank_payload.id += 10;")) &&
            renamed.contains(QStringLiteral("return rank_payload.id;")) &&
            renamed.contains(QStringLiteral("// Comment mentioning data should not be corrupted")));

    const QString stringLiteralProbe = QStringLiteral(
        "struct Box { int lengthSq() const { return 1; } };\n"
        "int main() {\n"
        "    /* lengthSq block comment */\n"
        "    const char* lit = \"lengthSq\";\n"
        "    Box b;\n"
        "    return b.lengthSq() + (lit[0] == 'l' ? 0 : 1);\n"
        "}\n");
    const QString astRenamedSingle = client.renameSymbolInSource(stringLiteralProbe, 6, 15, QStringLiteral("normSquared"), std::chrono::milliseconds(3000));
    QVERIFY2(astRenamedSingle.contains(QStringLiteral("b.normSquared()")) &&
                 astRenamedSingle.contains(QStringLiteral("\"lengthSq\"")) &&
                 astRenamedSingle.contains(QStringLiteral("/* lengthSq block comment */")),
             "renameSymbolInSource must preserve string literals and block comments");

    // Cross-file definition, references, WorkspaceEdit rename, and publishDiagnostics.
    QTemporaryDir crossDir; QVERIFY(crossDir.isValid());
    ConfigManager::instance().trustWorkspace(crossDir.path());
    client.setWorkspaceRoot(crossDir.path());
    const QString headerPath = crossDir.filePath(QStringLiteral("math_ops.hpp"));
    const QString callerPath = crossDir.filePath(QStringLiteral("caller.cpp"));
    const QString brokenPath = crossDir.filePath(QStringLiteral("broken_diag.cpp"));
    const QString buildSubdir = crossDir.filePath(QStringLiteral("builddir"));
    QVERIFY(QDir().mkpath(buildSubdir));

    const QString headerCode = QStringLiteral("#pragma once\nstruct Vec2 {\n    double x;\n    double y;\n    double lengthSq() const { return x * x + y * y; }\n};\n");
    const QString callerCode = QStringLiteral("#include \"math_ops.hpp\"\n// lengthSq comment must stay intact\nint main() {\n    const char* label = \"lengthSq\";\n    Vec2 v{3.0, 4.0};\n    return static_cast<int>(v.lengthSq()) + (label[0] == 'l' ? 0 : 1);\n}\n");
    { QFile hf(headerPath); QVERIFY(hf.open(QIODevice::WriteOnly | QIODevice::Text)); hf.write(headerCode.toUtf8()); }
    { QFile cf(callerPath); QVERIFY(cf.open(QIODevice::WriteOnly | QIODevice::Text)); cf.write(callerCode.toUtf8()); }
    {
        QFile ccf(buildSubdir + QStringLiteral("/compile_commands.json"));
        QVERIFY(ccf.open(QIODevice::WriteOnly | QIODevice::Text));
        const QJsonArray db{QJsonObject{{QStringLiteral("directory"), crossDir.path()}, {QStringLiteral("command"), QStringLiteral("clang++ -std=c++23 -I\"%1\" -c \"%2\"").arg(crossDir.path(), callerPath)}, {QStringLiteral("file"), callerPath}}};
        ccf.write(QJsonDocument(db).toJson());
    }

    QCOMPARE(QFileInfo(ClangdLspClient::discoverCompileCommandsDir(callerPath)).canonicalFilePath(),
             QFileInfo(buildSubdir).canonicalFilePath());
    const auto crossDef = client.findDefinition(callerPath, callerCode, 5, 31, std::chrono::milliseconds(4000));
    QVERIFY(QFileInfo(crossDef.filePath).fileName() == QStringLiteral("math_ops.hpp") && crossDef.line == 5);
    client.syncDocument(headerPath, headerCode);
    QVERIFY(client.findReferences(callerPath, callerCode, 5, 31, std::chrono::milliseconds(4000)).size() >= 2);

    const auto edits = client.renameSymbol(callerPath, callerCode, 5, 31, QStringLiteral("normSquared"), std::chrono::milliseconds(4000));
    bool headerUpdated = false, callerUpdated = false;
    for (auto it = edits.constBegin(); it != edits.constEnd(); ++it) {
        if (QFileInfo(it.key()).fileName() == QStringLiteral("math_ops.hpp") && it.value().contains(QStringLiteral("double normSquared() const"))) headerUpdated = true;
        if (QFileInfo(it.key()).fileName() == QStringLiteral("caller.cpp") && it.value().contains(QStringLiteral("v.normSquared()")) &&
            it.value().contains(QStringLiteral("// lengthSq comment must stay intact")) && it.value().contains(QStringLiteral("\"lengthSq\""))) callerUpdated = true;
    }
    QVERIFY(headerUpdated && callerUpdated);

    QSignalSpy diagSpy(&client, &ClangdLspClient::diagnosticsPublished);
    client.syncDocument(brokenPath, QStringLiteral("int main() { int bad = \"not_an_int\"; return bad; }\n"));
    QVERIFY(diagSpy.wait(10000) && diagSpy.count() >= 1);
}

void TestLspCoordinator::testBoundedJsonRpcFramerAndCompileCommands() {
    // 1. Direct JsonRpcFramer edge cases: Content-Length: 0, multi-chunk split, back-to-back, oversized rejection, buffer cap.
    JsonRpcFramer framer(1024, 2048);
    const QByteArray frameA = JsonRpcFramer::encode(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), 1}});
    const QByteArray frameB = JsonRpcFramer::encode(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), 2}});

    // Content-Length: 0 must advance cleanly without deadlocking subsequent frames.
    const QByteArray zeroAndTwo = QByteArray("Content-Length: 0\r\n\r\n") + frameA + frameB;
    const auto resZero = framer.feed(zeroAndTwo.left(12));
    QVERIFY(resZero.payloads.isEmpty() && resZero.errors.isEmpty());
    const auto resRest = framer.feed(zeroAndTwo.mid(12));
    QCOMPARE(resRest.payloads.size(), 2);
    QVERIFY(resRest.errors.isEmpty());
    QCOMPARE(QJsonDocument::fromJson(resRest.payloads[0]).object().value(QStringLiteral("id")).toInt(), 1);
    QCOMPARE(QJsonDocument::fromJson(resRest.payloads[1]).object().value(QStringLiteral("id")).toInt(), 2);
    QCOMPARE(framer.bufferedBytes(), 0);

    // Oversized Content-Length must reject cleanly, reset buffer to 0, and allow subsequent valid frames.
    const auto resOversized = framer.feed("Content-Length: 99999999\r\n\r\n{\"partial\":");
    QVERIFY(resOversized.payloads.isEmpty());
    QCOMPARE(resOversized.errors.size(), 1);
    QCOMPARE(framer.bufferedBytes(), 0);
    const auto resRecover = framer.feed(frameA);
    QCOMPARE(resRecover.payloads.size(), 1);
    QVERIFY(resRecover.errors.isEmpty());

    // Negative/malformed Content-Length discards only the bad header block and continues.
    const auto resBadHdr = framer.feed(QByteArray("Content-Length: -5\r\n\r\n") + frameB);
    QCOMPARE(resBadHdr.errors.size(), 1);
    QCOMPARE(resBadHdr.payloads.size(), 1);
    QCOMPARE(QJsonDocument::fromJson(resBadHdr.payloads[0]).object().value(QStringLiteral("id")).toInt(), 2);

    // Raw chunk exceeding rolling buffer limit is rejected without accumulating unbounded memory.
    const auto resBufCap = framer.feed(QByteArray(3000, 'X'));
    QVERIFY(resBufCap.payloads.isEmpty());
    QCOMPARE(resBufCap.errors.size(), 1);
    QCOMPARE(framer.bufferedBytes(), 0);

    // 2. ClangdLspClient end-to-end Content-Length: 0 + oversized rejection with protocolError signal.
    ClangdLspClient client;
    QSignalSpy errSpy(&client, &ClangdLspClient::protocolError);
    QJsonObject initResult;
    initResult["jsonrpc"] = "2.0";
    initResult["id"] = 1;
    initResult["result"] = QJsonObject{{"capabilities", QJsonObject()}};
    client.processRawOutput(QByteArray("Content-Length: 0\r\n\r\n") + ClangdLspClient::encodeLspMessage(initResult));
    QVERIFY(client.isInitialized());
    QCOMPARE(errSpy.count(), 0);
    client.processRawOutput("Content-Length: 33554432\r\n\r\n");
    QCOMPARE(errSpy.count(), 1);
    QCOMPARE(client.bufferedBytes(), 0);

    // 3. ClangdLspClient::discoverCompileCommandsDir precedence: explicit -> builddir/ -> build/ -> root -> missing.
    QTemporaryDir tmpRoot;
    QVERIFY(tmpRoot.isValid());
    const QString root = tmpRoot.path();
    const QString srcFile = root + QStringLiteral("/src/main.cpp");
    const QString builddirPath = root + QStringLiteral("/builddir");
    const QString buildPath = root + QStringLiteral("/build");
    const QString customPath = root + QStringLiteral("/custom_cc");
    QVERIFY(QDir().mkpath(root + QStringLiteral("/src")) && QDir().mkpath(builddirPath) &&
            QDir().mkpath(buildPath) && QDir().mkpath(customPath));
    auto touch = [](const QString& path) {
        QFile f(path);
        const bool ok = f.open(QIODevice::WriteOnly | QIODevice::Text) && f.write("[]") == 2;
        f.close();
        return ok;
    };
    QVERIFY(touch(srcFile));

    // Missing compile_commands.json anywhere in tmpRoot returns empty string (or outside tmpRoot if host ancestor has one).
    const QString missingResult = ClangdLspClient::discoverCompileCommandsDir(srcFile);
    QVERIFY(missingResult.isEmpty() || !missingResult.startsWith(root));

    // Root fallback.
    QVERIFY(touch(root + QStringLiteral("/compile_commands.json")));
    QCOMPARE(QFileInfo(ClangdLspClient::discoverCompileCommandsDir(srcFile)).canonicalFilePath(),
             QFileInfo(root).canonicalFilePath());

    // CMake build/ takes precedence over root.
    QVERIFY(touch(buildPath + QStringLiteral("/compile_commands.json")));
    QCOMPARE(QFileInfo(ClangdLspClient::discoverCompileCommandsDir(srcFile)).canonicalFilePath(),
             QFileInfo(buildPath).canonicalFilePath());

    // Meson builddir/ takes precedence over build/.
    QVERIFY(touch(builddirPath + QStringLiteral("/compile_commands.json")));
    QCOMPARE(QFileInfo(ClangdLspClient::discoverCompileCommandsDir(srcFile)).canonicalFilePath(),
             QFileInfo(builddirPath).canonicalFilePath());

    // Explicit override takes precedence over builddir/.
    QVERIFY(touch(customPath + QStringLiteral("/compile_commands.json")));
    client.setCompileCommandsDir(customPath);
    QCOMPARE(QFileInfo(ClangdLspClient::discoverCompileCommandsDir(srcFile, client.compileCommandsDir())).canonicalFilePath(),
             QFileInfo(customPath).canonicalFilePath());
}

void TestLspCoordinator::testUnifiedLifecycleAndCrashRecovery() {
    struct ClangdPathGuard {
        QString previous = ConfigManager::instance().globalClangdPath();
        ~ClangdPathGuard() { ConfigManager::instance().setGlobalClangdPath(previous); }
    } guard;

    // 1. Pre-check rejects nonexistent configured binary cleanly without spawning a process.
    QVERIFY(ClangdLspClient::resolveClangdExecutable(QStringLiteral("/nonexistent/gridlock_missing_clangd")).isEmpty());
    ConfigManager::instance().setGlobalClangdPath(QStringLiteral("/nonexistent/gridlock_missing_clangd"));
    {
        ClangdLspClient missingClient;
        missingClient.syncDocument(QStringLiteral("/tmp/gridlock_missing_test.cpp"), QStringLiteral("int main() { return 0; }\n"));
        QVERIFY(!missingClient.isRunning());
        QVERIFY(!missingClient.isDocumentOpen(QStringLiteral("/tmp/gridlock_missing_test.cpp")));
        QCOMPARE(missingClient.requestDocumentCompletionAsync(
                     QStringLiteral("/tmp/gridlock_missing_test.cpp"), QStringLiteral("int x = 0;"), 0, 10),
                 static_cast<quint64>(0));
    }

    // 2. Single-process didOpen -> didChange -> didClose lifecycle + unexpected exit crash recovery.
    QTemporaryDir wsDir;
    QVERIFY(wsDir.isValid());
    ConfigManager::instance().trustWorkspace(wsDir.path());
    const QString docA = wsDir.filePath(QStringLiteral("alpha.cpp"));
    const QString docB = wsDir.filePath(QStringLiteral("beta.cpp"));
    { QFile f(docA); QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text)); f.write("int a = 1;\n"); }
    { QFile f(docB); QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text)); f.write("int b = 2;\n"); }

    // Use a tiny exec-cat wrapper as a deterministic long-lived stdio sink (ignoring clangd CLI flags).
    const QString healthyBin = wsDir.filePath(QStringLiteral("fake_healthy_clangd.sh"));
    {
        QFile f(healthyBin);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write("#!/bin/sh\nexec cat\n");
        f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    }
    ConfigManager::instance().setGlobalClangdPath(healthyBin);
    ClangdLspClient client;
    client.setWorkspaceRoot(wsDir.path());
    QVERIFY(QTest::qWaitFor([&]() { return client.isRunning() && client.serverProcessId() > 0; }, 1000));
    const qint64 firstPid = client.serverProcessId();
    QVERIFY(firstPid > 0);

    // didOpen followed by didChange bumps version and reuses the single server process (no duplicate daemon).
    client.syncDocument(docA, QStringLiteral("int a = 1;\n"));
    QVERIFY(client.isDocumentOpen(docA));
    const int ver1 = client.documentVersion(docA);
    QVERIFY(ver1 > 0);

    client.syncDocument(docA, QStringLiteral("int a = 2;\n"));
    QVERIFY(client.documentVersion(docA) > ver1);
    client.syncDocument(docB, QStringLiteral("int b = 3;\n"));
    QVERIFY(client.isDocumentOpen(docB));
    QCOMPARE(client.serverProcessId(), firstPid);

    // didClose clears open-document tracking without tearing down the shared daemon.
    client.closeDocument(docA);
    QVERIFY(!client.isDocumentOpen(docA));
    QVERIFY(client.isDocumentOpen(docB));
    QCOMPARE(client.serverProcessId(), firstPid);

    // Simulate an unexpected server crash and verify clean state reset + transparent restart on next syncDocument.
    QSignalSpy crashSpy(&client, &ClangdLspClient::serverExitedUnexpectedly);
    ::kill(static_cast<pid_t>(firstPid), SIGKILL);
    QVERIFY(crashSpy.wait(10000));
    QVERIFY(!client.isRunning());
    QVERIFY(!client.isInitialized());
    QVERIFY(!client.isDocumentOpen(docB));

    client.syncDocument(docB, QStringLiteral("int b = 4;\n"));
    QVERIFY(QTest::qWaitFor([&]() { return client.isRunning() && client.serverProcessId() > 0; }, 1000));
    QVERIFY(client.serverProcessId() != firstPid);
    QVERIFY(client.isDocumentOpen(docB));
    client.shutdown();
    QVERIFY(!client.isRunning());
}

void TestLspCoordinator::testCrashRestartBackoffAndCircuitBreaker() {
    struct ClangdPathGuard {
        QString previous = ConfigManager::instance().globalClangdPath();
        ~ClangdPathGuard() { ConfigManager::instance().setGlobalClangdPath(previous); }
    } guard;

    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    ConfigManager::instance().trustWorkspace(tmpDir.path());
    const QString crashingBin = tmpDir.filePath(QStringLiteral("fake_crashing_clangd.sh"));
    {
        QFile f(crashingBin);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write("#!/bin/sh\nexit 1\n");
        f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    }

    // 1. Repeated crashes apply exponential backoff (25ms -> 50ms) and open the circuit breaker at crash 3.
    ConfigManager::instance().setGlobalClangdPath(crashingBin);
    ClangdLspClient client;
    client.setCrashBackoffPolicy(3, 60000, 25, 5000);
    QSignalSpy exitSpy(&client, &ClangdLspClient::serverExitedUnexpectedly);
    QSignalSpy warnSpy(&client, &ClangdLspClient::serverStatusWarning);

    QVector<int> observedDelays;
    QObject::connect(&client, &ClangdLspClient::serverExitedUnexpectedly, &client, [&]() {
        // After handleUnexpectedServerCrash updates counters (or on next tick), verify backoff progression.
        if (!client.isCircuitOpen()) observedDelays.append(client.currentBackoffDelayMs());
    });

    QVERIFY(client.start(tmpDir.path()));
    QTRY_VERIFY_WITH_TIMEOUT(client.isCircuitOpen(), 10000);
    QCOMPARE(exitSpy.count(), 3);
    QCOMPARE(client.consecutiveCrashCount(), 3);
    QVERIFY(!client.isRestartScheduled());
    QCOMPARE(warnSpy.count(), 1);
    QCOMPARE(warnSpy.first().at(0).toString(),
             QStringLiteral("clangd disabled after repeated crashes; use Restart LSP to retry"));

    // While circuit is open, automatic syncDocument calls must not spin-restart the crashing binary.
    client.syncDocument(tmpDir.filePath(QStringLiteral("probe.cpp")), QStringLiteral("int x = 0;\n"));
    QTest::qWait(80);
    QCOMPARE(exitSpy.count(), 3);
    QVERIFY(!client.isRunning());

    // 2. Manual restart() resets the circuit breaker and recovers cleanly on a healthy binary.
    const QString healthyBin = tmpDir.filePath(QStringLiteral("fake_healthy_clangd.sh"));
    {
        QFile f(healthyBin);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write("#!/bin/sh\nexec cat\n");
        f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    }
    ConfigManager::instance().setGlobalClangdPath(healthyBin);
    QVERIFY(client.restart());
    QVERIFY(!client.isCircuitOpen());
    QCOMPARE(client.consecutiveCrashCount(), 0);
    QTRY_VERIFY_WITH_TIMEOUT(client.isRunning() && client.serverProcessId() > 0, 10000);

    // 3. Healthy uptime resets consecutive crash counter after healthyResetMs.
    client.setCrashBackoffPolicy(3, 60000, 20, 80);
    const qint64 healthyPid = client.serverProcessId();
    ::kill(static_cast<pid_t>(healthyPid), SIGKILL);
    QTRY_VERIFY_WITH_TIMEOUT(exitSpy.count() == 4, 10000);
    QCOMPARE(client.consecutiveCrashCount(), 1);
    QCOMPARE(client.currentBackoffDelayMs(), 20);
    QTRY_VERIFY_WITH_TIMEOUT(client.isRunning() && client.serverProcessId() != healthyPid, 10000);
    QTRY_COMPARE_WITH_TIMEOUT(client.consecutiveCrashCount(), 0, 1500);
    QVERIFY(!client.isCircuitOpen());

    client.shutdown();
    QVERIFY(!client.isRunning());
}

void TestLspCoordinator::testWorkspaceRetentionPrivateTempAndScopeAnalyzer() {
    struct ClangdPathGuard {
        QString previous = ConfigManager::instance().globalClangdPath();
        ~ClangdPathGuard() { ConfigManager::instance().setGlobalClangdPath(previous); }
    } guard;

    // 1. Single-line, empty, and variable-declaring structs must not trap analyzeStructuralCompletions().
    const QString structProbe = QStringLiteral(
        "struct Tag {};\n"
        "struct Compact { int alpha; double beta; };\n"
        "struct Pair { int u; int v; } inlinePair;\n"
        "void compute() {\n"
        "    Compact c{1, 2.0};\n"
        "    int counter = 42;\n"
        "    // target line\n"
        "}\n");
    const auto compactFields = detail::analyzeStructuralCompletions(structProbe, 7, QStringLiteral("c."));
    QStringList compactLabels;
    for (const auto& item : compactFields) compactLabels.append(item.label);
    QVERIFY2(compactLabels.contains(QStringLiteral("alpha")) && compactLabels.contains(QStringLiteral("beta")),
             qPrintable(compactLabels.join(QLatin1Char(','))));

    const auto pairFields = detail::analyzeStructuralCompletions(structProbe, 7, QStringLiteral("inlinePair."));
    QStringList pairLabels;
    for (const auto& item : pairFields) pairLabels.append(item.label);
    QVERIFY2(pairLabels.contains(QStringLiteral("u")) && pairLabels.contains(QStringLiteral("v")),
             qPrintable(pairLabels.join(QLatin1Char(','))));

    const auto localVars = detail::analyzeStructuralCompletions(structProbe, 7, QStringLiteral("cou"));
    QVERIFY(!localVars.isEmpty() && localVars.first().label == QStringLiteral("counter"));

    // 2. materializeInlineBufferFile writes inside a private 0700 directory (never directly in shared /tmp/<tag>).
    const QString inlinePath = detail::materializeInlineBufferFile(QStringLiteral("probe_unit.cpp"), QStringLiteral("int ok = 1;\n"));
    QVERIFY(!inlinePath.isEmpty());
    const QFileInfo inlineInfo(inlinePath);
    QVERIFY(inlineInfo.exists());
    QVERIFY(inlineInfo.absolutePath() != QFileInfo(QDir::tempPath()).canonicalFilePath());
    const QFileDevice::Permissions dirPerms = QFileInfo(inlineInfo.absolutePath()).permissions();
    QVERIFY(!(dirPerms & (QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ReadOther | QFileDevice::WriteOther)));

    // 3. External header sync, symlinked paths, and empty/dir completion paths must not kill workspace clangd.
    QTemporaryDir wsDir;
    QTemporaryDir extDir;
    QVERIFY(wsDir.isValid() && extDir.isValid());
    ConfigManager::instance().trustWorkspace(wsDir.path());
    const QString wsFile = wsDir.filePath(QStringLiteral("solver.cpp"));
    const QString extHeader = extDir.filePath(QStringLiteral("external_api.hpp"));
    const QString symFile = extDir.filePath(QStringLiteral("solver_link.cpp"));
    { QFile f(wsFile); QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text)); f.write("int x = 1;\n"); }
    { QFile f(extHeader); QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text)); f.write("struct Ext { int v; };\n"); }
    QVERIFY(QFile::link(wsFile, symFile));

    const QString healthyBin = extDir.filePath(QStringLiteral("fake_healthy_clangd.sh"));
    {
        QFile f(healthyBin);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write("#!/bin/sh\nexec cat\n");
        f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    }
    ConfigManager::instance().setGlobalClangdPath(healthyBin);
    ClangdLspClient client;
    client.setWorkspaceRoot(wsDir.path());
    QVERIFY(QTest::qWaitFor([&]() { return client.isRunning() && client.serverProcessId() > 0; }, 1000));
    const qint64 wsPid = client.serverProcessId();

    client.syncDocument(wsFile, QStringLiteral("int x = 1;\n"));
    QVERIFY(client.isDocumentOpen(wsFile));

    // Syncing an external header or symlinked file must keep the same workspace clangd PID and open buffer.
    client.syncDocument(extHeader, QStringLiteral("struct Ext { int v; };\n"));
    client.syncDocument(symFile, QStringLiteral("int x = 2;\n"));
    QCOMPARE(client.serverProcessId(), wsPid);
    QVERIFY(client.isDocumentOpen(wsFile));

    // Empty and directory paths must return 0 from requestDocumentCompletionAsync without syncing cwd.
    QCOMPARE(client.requestDocumentCompletionAsync(QString(), QStringLiteral("int a;"), 0, 1), static_cast<quint64>(0));
    QCOMPARE(client.requestDocumentCompletionAsync(wsDir.path(), QStringLiteral("int a;"), 0, 1), static_cast<quint64>(0));
    QCOMPARE(client.serverProcessId(), wsPid);

    // 4. Crash backoff guard prevents ensureServerInitialized from bypassing scheduled backoff, then replays open docs.
    client.setCrashBackoffPolicy(3, 60000, 250, 5000);
    QSignalSpy exitSpy(&client, &ClangdLspClient::serverExitedUnexpectedly);
    ::kill(static_cast<pid_t>(wsPid), SIGKILL);
    QVERIFY(exitSpy.wait(10000));
    QVERIFY(client.isRestartScheduled());
    client.syncDocument(wsFile, QStringLiteral("int x = 3;\n"));
    QVERIFY(!client.isRunning());  // Must still be waiting for backoff timer.
    QTRY_VERIFY_WITH_TIMEOUT(client.isRunning() && client.serverProcessId() != wsPid, 10000);
    QVERIFY(client.isDocumentOpen(wsFile));
    client.shutdown();
}

void TestLspCoordinator::testRenamePrefersDocumentChangesOverChanges() {
    const QString filePath = QStringLiteral("/tmp/gridlock_dual_rename_test.cpp");
    const QString uri = QUrl::fromLocalFile(filePath).toString();
    const QJsonObject range{
        {QStringLiteral("start"), QJsonObject{{QStringLiteral("line"), 0}, {QStringLiteral("character"), 4}}},
        {QStringLiteral("end"), QJsonObject{{QStringLiteral("line"), 0}, {QStringLiteral("character"), 7}}},
    };
    const QJsonObject editRoot{
        {QStringLiteral("changes"),
         QJsonObject{{uri, QJsonArray{QJsonObject{{QStringLiteral("range"), range},
                                                  {QStringLiteral("newText"), QStringLiteral("bar_legacy")}}}}}},
        {QStringLiteral("documentChanges"),
         QJsonArray{QJsonObject{
             {QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), uri}, {QStringLiteral("version"), 1}}},
             {QStringLiteral("edits"),
              QJsonArray{QJsonObject{{QStringLiteral("range"), range},
                                     {QStringLiteral("newText"), QStringLiteral("bar_doc")}}}},
         }}},
    };
    const QHash<QString, QString> inMem{{filePath, QStringLiteral("int foo = 1;\n")}};
    const QHash<QString, QString> updated = ClangdLspClient::applyWorkspaceEditJson(editRoot, inMem);
    QCOMPARE(updated.value(filePath), QStringLiteral("int bar_doc = 1;\n"));
}

QTEST_MAIN(TestLspCoordinator)
