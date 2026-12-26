/**
 * @file test_polyglot_lsp_client.cpp
 * @brief Red-Green TDD unit tests for PolyglotLspClient (rust-analyzer, zls, ols),
 *        trust-gated spawning, UTF-16 <-> UTF-8 conversions, mock JSON-RPC refactoring
 *        (codeAction/resolve, prepareRename/rename, references, formatting, applyEdit),
 *        transactional WorkspaceEdit resource operations & workspace path confinement,
 *        and RefactorPreviewDialog rendering of resource operations.
 */

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPushButton>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include "core/editor/BufferEngine.hpp"
#include "core/lsp/ClangdLspClient.hpp"
#include "core/lsp/PolyglotLspClient.hpp"
#include "core/lsp/PolyglotLspTypes.hpp"
#include "core/lsp/WorkspaceEditApplier.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "core/project/PolyglotBuildDetector.hpp"
#include "core/refactor/LspRefactorAdapter.hpp"
#include "core/utils/JsonRpcFramer.hpp"
#include "ui/dialogs/RefactorPreviewDialog.hpp"

using namespace gridlock::core;
using namespace gridlock::core::editor;
using namespace gridlock::core::refactor;
using namespace gridlock::ui;

namespace {

bool writeTextFile(const QString& path, const QByteArray& bytes) {
  QFileInfo fi(path);
  QDir().mkpath(fi.absolutePath());
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  return f.write(bytes) == bytes.size();
}

QByteArray readTextFile(const QString& path) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return {};
  return f.readAll();
}

}  // namespace

class TestPolyglotLspClient : public QObject {
  Q_OBJECT

 private slots:
  void initTestCase() {
    QVERIFY(m_cfgDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", m_cfgDir.path().toUtf8());
    const QString cfgFile = m_cfgDir.filePath(QStringLiteral("config.toml"));
    QVERIFY(writeTextFile(cfgFile, "schema_version = 1\n"));
    QVERIFY(ConfigManager::instance().reloadGlobalConfigStaged(cfgFile).ok);
  }

  void cleanup() {
    PolyglotLspClient::instance().clearTestTransports();
    PolyglotLspClient::instance().shutdownAll();
  }

  void testRoutingRootDiscoveryAndTrustGate();
  void testUtf16Utf8MultibyteRoundTrip();
  void testMockTransportCodeActionResolveRenameReferencesAndApplyEdit();
  void testWorkspaceEditResourceOpsConfinementOverlapsAndStaleVersion();
  void testRefactorPreviewDialogRendersResourceOperations();

 private:
  QTemporaryDir m_cfgDir;
};

void TestPolyglotLspClient::testRoutingRootDiscoveryAndTrustGate() {
  // 1. File extension routing & strict non-cross-routing with clangd.
  QCOMPARE(polyglot_lsp::serverKindForFile(QStringLiteral("/tmp/app/src/main.rs")),
           PolyglotLspKind::RustAnalyzer);
  QCOMPARE(polyglot_lsp::serverKindForFile(QStringLiteral("/tmp/app/src/main.zig")),
           PolyglotLspKind::Zls);
  QCOMPARE(polyglot_lsp::serverKindForFile(QStringLiteral("/tmp/app/build.zig.zon")),
           PolyglotLspKind::Zls);
  QCOMPARE(polyglot_lsp::serverKindForFile(QStringLiteral("/tmp/app/src/main.odin")),
           PolyglotLspKind::Ols);
  QCOMPARE(polyglot_lsp::serverKindForFile(QStringLiteral("/tmp/app/src/main.cpp")),
           PolyglotLspKind::None);
  QCOMPARE(polyglot_lsp::serverKindForFile(QStringLiteral("/tmp/app/src/main.c")),
           PolyglotLspKind::None);
  QCOMPARE(polyglot_lsp::serverKindForFile(QStringLiteral("/tmp/app/src/main.f90")),
           PolyglotLspKind::None);
  QCOMPARE(polyglot_lsp::serverKindForFile(QStringLiteral("/tmp/app/README.md")),
           PolyglotLspKind::None);

  QCOMPARE(polyglot_lsp::languageIdForFile(QStringLiteral("lib.rs")), QStringLiteral("rust"));
  QCOMPARE(polyglot_lsp::languageIdForFile(QStringLiteral("main.zig")), QStringLiteral("zig"));
  QCOMPARE(polyglot_lsp::languageIdForFile(QStringLiteral("build.zig.zon")), QStringLiteral("zig"));
  QCOMPARE(polyglot_lsp::languageIdForFile(QStringLiteral("solver.odin")), QStringLiteral("odin"));

  QVERIFY(!ClangdLspClient::isSupportedFile(QStringLiteral("main.rs")));
  QVERIFY(!ClangdLspClient::isSupportedFile(QStringLiteral("main.zig")));
  QVERIFY(!ClangdLspClient::isSupportedFile(QStringLiteral("build.zig.zon")));
  QVERIFY(!ClangdLspClient::isSupportedFile(QStringLiteral("main.odin")));
  QVERIFY(ClangdLspClient::isSupportedFile(QStringLiteral("main.cpp")));

  // 2. Root marker discovery for Cargo.toml, build.zig, and ols.json.
  QTemporaryDir ws;
  QVERIFY(ws.isValid());
  const QString rustRoot = ws.filePath(QStringLiteral("rust_proj"));
  const QString rustFile = rustRoot + QStringLiteral("/src/nested/main.rs");
  QVERIFY(writeTextFile(rustRoot + QStringLiteral("/Cargo.toml"), "[package]\nname = \"demo\"\nedition = \"2021\"\n"));
  QVERIFY(writeTextFile(rustFile, "fn main() {}\n"));

  const QString zigRoot = ws.filePath(QStringLiteral("zig_proj"));
  const QString zigFile = zigRoot + QStringLiteral("/src/main.zig");
  QVERIFY(writeTextFile(zigRoot + QStringLiteral("/build.zig"), "const std = @import(\"std\");\n"));
  QVERIFY(writeTextFile(zigFile, "pub fn main() void {}\n"));

  const QString odinRoot = ws.filePath(QStringLiteral("odin_proj"));
  const QString odinFile = odinRoot + QStringLiteral("/src/main.odin");
  QVERIFY(writeTextFile(odinRoot + QStringLiteral("/ols.json"), "{\"collections\":[]}\n"));
  QVERIFY(writeTextFile(odinFile, "package main\nmain :: proc() {}\n"));

  QCOMPARE(QFileInfo(polyglot_lsp::discoverWorkspaceRoot(PolyglotLspKind::RustAnalyzer, rustFile)).canonicalFilePath(),
           QFileInfo(rustRoot).canonicalFilePath());
  QCOMPARE(QFileInfo(polyglot_lsp::discoverWorkspaceRoot(PolyglotLspKind::Zls, zigFile)).canonicalFilePath(),
           QFileInfo(zigRoot).canonicalFilePath());
  QCOMPARE(QFileInfo(polyglot_lsp::discoverWorkspaceRoot(PolyglotLspKind::Ols, odinFile)).canonicalFilePath(),
           QFileInfo(odinRoot).canonicalFilePath());

  // 3. Untrusted workspace blocks spawning all three servers by default.
  ConfigManager::instance().setRustAnalyzerSafeMode(false);
  QString reason;
  QVERIFY(!polyglot_lsp::canSpawnForWorkspace(PolyglotLspKind::RustAnalyzer, rustRoot, &reason));
  QVERIFY(reason.contains(QStringLiteral("untrusted"), Qt::CaseInsensitive));
  QVERIFY(!polyglot_lsp::canSpawnForWorkspace(PolyglotLspKind::Zls, zigRoot, &reason));
  QVERIFY(reason.contains(QStringLiteral("untrusted"), Qt::CaseInsensitive));
  QVERIFY(!polyglot_lsp::canSpawnForWorkspace(PolyglotLspKind::Ols, odinRoot, &reason));
  QVERIFY(reason.contains(QStringLiteral("untrusted"), Qt::CaseInsensitive));

  // Explicit rust-analyzer safe mode disables cargo build scripts & proc macros and permits safe start.
  ConfigManager::instance().setRustAnalyzerSafeMode(true);
  QVERIFY(polyglot_lsp::canSpawnForWorkspace(PolyglotLspKind::RustAnalyzer, rustRoot, &reason));
  const QJsonObject safeInitOpts =
      polyglot_lsp::buildInitializationOptions(PolyglotLspKind::RustAnalyzer, rustRoot, true);
  QCOMPARE(safeInitOpts.value(QStringLiteral("cargo")).toObject()
               .value(QStringLiteral("buildScripts")).toObject()
               .value(QStringLiteral("enable")).toBool(true),
           false);
  QCOMPARE(safeInitOpts.value(QStringLiteral("procMacro")).toObject()
               .value(QStringLiteral("enable")).toBool(true),
           false);
  QCOMPARE(safeInitOpts.value(QStringLiteral("checkOnSave")).toBool(true), false);
  ConfigManager::instance().setRustAnalyzerSafeMode(false);

  // 4. Trusting workspaces unlocks spawning and ZLS honors workspace zig_path.
  ConfigManager::instance().trustWorkspace(rustRoot);
  ConfigManager::instance().trustWorkspace(zigRoot);
  ConfigManager::instance().trustWorkspace(odinRoot);
  QVERIFY(polyglot_lsp::canSpawnForWorkspace(PolyglotLspKind::RustAnalyzer, rustRoot));
  QVERIFY(polyglot_lsp::canSpawnForWorkspace(PolyglotLspKind::Zls, zigRoot));
  QVERIFY(polyglot_lsp::canSpawnForWorkspace(PolyglotLspKind::Ols, odinRoot));

  PolyglotWorkspaceSettings zigCfg;
  zigCfg.zigPath = QStringLiteral("/opt/custom/zig");
  QVERIFY(PolyglotBuildDetector::saveWorkspaceSettings(zigRoot, zigCfg));
  const QJsonObject zlsInitOpts =
      polyglot_lsp::buildInitializationOptions(PolyglotLspKind::Zls, zigRoot, false);
  QCOMPARE(zlsInitOpts.value(QStringLiteral("zig_exe_path")).toString(),
           QStringLiteral("/opt/custom/zig"));

  // 5. Configurable [lsp] paths persist cleanly in config.toml.
  ConfigManager::instance().setGlobalRustAnalyzerPath(QStringLiteral("/custom/rust-analyzer"));
  ConfigManager::instance().setGlobalZlsPath(QStringLiteral("/custom/zls"));
  ConfigManager::instance().setGlobalOlsPath(QStringLiteral("/custom/ols"));
  QCOMPARE(ConfigManager::instance().globalRustAnalyzerPath(), QStringLiteral("/custom/rust-analyzer"));
  QCOMPARE(ConfigManager::instance().globalZlsPath(), QStringLiteral("/custom/zls"));
  QCOMPARE(ConfigManager::instance().globalOlsPath(), QStringLiteral("/custom/ols"));
  // Absent custom executable fails gracefully without crashing.
  QVERIFY(!PolyglotLspClient::instance().ensureServerInitialized(PolyglotLspKind::RustAnalyzer, rustRoot));
  ConfigManager::instance().setGlobalRustAnalyzerPath(QStringLiteral("rust-analyzer"));
  ConfigManager::instance().setGlobalZlsPath(QStringLiteral("zls"));
  ConfigManager::instance().setGlobalOlsPath(QStringLiteral("ols"));
}

void TestPolyglotLspClient::testUtf16Utf8MultibyteRoundTrip() {
  // Line 0: "let café = \"🚀日本語\";\r\n"
  // Breakdown of Line 0 bytes vs UTF-16 code units:
  //   "let "   -> 4 bytes,  4 UTF-16 units
  //   "caf"    -> 3 bytes,  3 UTF-16 units (total 7 bytes, 7 UTF-16)
  //   "é"      -> 2 bytes,  1 UTF-16 unit  (total 9 bytes, 8 UTF-16)
  //   " = \""  -> 4 bytes,  4 UTF-16 units (total 13 bytes, 12 UTF-16)
  //   "🚀"     -> 4 bytes,  2 UTF-16 units (total 17 bytes, 14 UTF-16)
  //   "日"     -> 3 bytes,  1 UTF-16 unit  (total 20 bytes, 15 UTF-16)
  //   "本"     -> 3 bytes,  1 UTF-16 unit  (total 23 bytes, 16 UTF-16)
  //   "語"     -> 3 bytes,  1 UTF-16 unit  (total 26 bytes, 17 UTF-16)
  //   "\";"    -> 2 bytes,  2 UTF-16 units (total 28 bytes, 19 UTF-16)
  const std::string text = "let caf\xC3\xA9 = \"\xF0\x9F\x9A\x80\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E\";\r\nfn next() {}\r\n";
  BufferEngine engine(text);

  struct CheckPoint {
    int line;
    int utf16Col;
    size_t expectedByte;
  };
  const QVector<CheckPoint> points = {
      {0, 0, 0},
      {0, 7, 7},    // right before 'é'
      {0, 8, 9},    // right after 'é' (2 UTF-8 bytes, 1 UTF-16 unit)
      {0, 12, 13},  // right before '🚀'
      {0, 14, 17},  // right after '🚀' (4 UTF-8 bytes, 2 UTF-16 units)
      {0, 15, 20},  // right after '日' (3 UTF-8 bytes, 1 UTF-16 unit)
      {0, 17, 26},  // right after '日本語'
      {0, 19, 28},  // end of line 0 content (before \r\n)
      {1, 0, 30},   // start of line 1
      {1, 3, 33},   // "next" on line 1
  };

  for (const auto& pt : points) {
    const size_t gotByte = WorkspaceEditApplier::lspPositionToByteOffset(
        engine, LspPosition{pt.line, pt.utf16Col});
    QCOMPARE(gotByte, pt.expectedByte);

    const LspPosition roundTrip = WorkspaceEditApplier::byteOffsetToLspPosition(engine, gotByte);
    QCOMPARE(roundTrip.line, pt.line);
    QCOMPARE(roundTrip.character, pt.utf16Col);
  }
}

void TestPolyglotLspClient::testMockTransportCodeActionResolveRenameReferencesAndApplyEdit() {
  QTemporaryDir ws;
  QVERIFY(ws.isValid());
  const QString wsRoot = ws.path();
  ConfigManager::instance().trustWorkspace(wsRoot);

  const QString mainRs = ws.filePath(QStringLiteral("src/main.rs"));
  const QString helperRs = ws.filePath(QStringLiteral("src/helper.rs"));
  QVERIFY(writeTextFile(ws.filePath(QStringLiteral("Cargo.toml")),
                        "[package]\nname = \"demo\"\nedition = \"2021\"\n"));
  const QByteArray mainSrc = "fn compute_val(x: i32) -> i32 {\n    let y = x + 1;\n    y\n}\n";
  const QByteArray helperSrc = "pub fn call() -> i32 {\n    crate::compute_val(41)\n}\n";
  QVERIFY(writeTextFile(mainRs, mainSrc));
  QVERIFY(writeTextFile(helperRs, helperSrc));

  BufferEngine mainBuf(std::string_view(mainSrc.constData(), static_cast<size_t>(mainSrc.size())));
  WorkspaceEditApplier::registerOpenBuffer(mainRs, &mainBuf);
  const auto unregisterGuard = qScopeGuard([&]() { WorkspaceEditApplier::unregisterOpenBuffer(&mainBuf); });

  auto& client = PolyglotLspClient::instance();
  QVector<QJsonObject> outbound;
  JsonRpcFramer captureFramer;
  bool rejectNextPrepareRename = true;

  client.setTestTransport(
      PolyglotLspKind::RustAnalyzer, wsRoot,
      [&](const QByteArray& framed) {
        const auto fed = captureFramer.feed(framed);
        for (const QByteArray& body : fed.payloads) {
          const QJsonObject msg = QJsonDocument::fromJson(body).object();
          outbound.append(msg);
          const QString method = msg.value(QStringLiteral("method")).toString();
          const QJsonValue idVal = msg.value(QStringLiteral("id"));

          auto reply = [&](const QJsonValue& resultVal) {
            const QJsonObject resp{
                {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                {QStringLiteral("id"), idVal},
                {QStringLiteral("result"), resultVal},
            };
            client.feedRawServerOutputForTest(PolyglotLspKind::RustAnalyzer,
                                              JsonRpcFramer::encode(resp));
          };

          if (method == QLatin1String("initialize")) {
            reply(QJsonObject{
                {QStringLiteral("capabilities"),
                 QJsonObject{
                     {QStringLiteral("codeActionProvider"),
                      QJsonObject{{QStringLiteral("resolveProvider"), true}}},
                     {QStringLiteral("renameProvider"),
                      QJsonObject{{QStringLiteral("prepareProvider"), true}}},
                     {QStringLiteral("referencesProvider"), true},
                     {QStringLiteral("documentFormattingProvider"), true},
                     {QStringLiteral("documentRangeFormattingProvider"), true},
                     {QStringLiteral("executeCommandProvider"),
                      QJsonObject{{QStringLiteral("commands"),
                                   QJsonArray{QStringLiteral("rust-analyzer.applySourceChange")}}}},
                 }},
            });
          } else if (method == QLatin1String("textDocument/codeAction")) {
            // Return a lazy action with edit == null that requires codeAction/resolve.
            reply(QJsonArray{
                QJsonObject{
                    {QStringLiteral("title"), QStringLiteral("Extract function")},
                    {QStringLiteral("kind"), QStringLiteral("refactor.extract")},
                    {QStringLiteral("isPreferred"), true},
                    {QStringLiteral("data"), QJsonObject{{QStringLiteral("assistId"), QStringLiteral("extract_function")}}},
                },
            });
          } else if (method == QLatin1String("codeAction/resolve")) {
            QJsonObject resolved = msg.value(QStringLiteral("params")).toObject();
            resolved.insert(
                QStringLiteral("edit"),
                QJsonObject{
                    {QStringLiteral("documentChanges"),
                     QJsonArray{
                         QJsonObject{
                             {QStringLiteral("textDocument"),
                              QJsonObject{{QStringLiteral("uri"), lsp_code_action::toFileUri(mainRs)},
                                          {QStringLiteral("version"), client.documentVersion(mainRs)}}},
                             {QStringLiteral("edits"),
                              QJsonArray{QJsonObject{
                                  {QStringLiteral("range"), LspRange{{1, 12}, {1, 17}}.toJson()},
                                  {QStringLiteral("newText"), QStringLiteral("add_one(x)")},
                              }}},
                         },
                     }},
                });
            reply(resolved);
          } else if (method == QLatin1String("textDocument/prepareRename")) {
            if (rejectNextPrepareRename) {
              reply(QJsonValue::Null);
            } else {
              reply(QJsonObject{
                  {QStringLiteral("range"), LspRange{{0, 3}, {0, 14}}.toJson()},
                  {QStringLiteral("placeholder"), QStringLiteral("compute_val")},
              });
            }
          } else if (method == QLatin1String("textDocument/rename")) {
            const QString newName = msg.value(QStringLiteral("params")).toObject().value(QStringLiteral("newName")).toString();
            reply(QJsonObject{
                {QStringLiteral("changes"),
                 QJsonObject{
                     {lsp_code_action::toFileUri(mainRs),
                      QJsonArray{QJsonObject{
                          {QStringLiteral("range"), LspRange{{0, 3}, {0, 14}}.toJson()},
                          {QStringLiteral("newText"), newName},
                      }}},
                     {lsp_code_action::toFileUri(helperRs),
                      QJsonArray{QJsonObject{
                          {QStringLiteral("range"), LspRange{{1, 11}, {1, 22}}.toJson()},
                          {QStringLiteral("newText"), newName},
                      }}},
                 }},
            });
          } else if (method == QLatin1String("textDocument/references")) {
            reply(QJsonArray{
                QJsonObject{
                    {QStringLiteral("uri"), lsp_code_action::toFileUri(mainRs)},
                    {QStringLiteral("range"), LspRange{{0, 3}, {0, 14}}.toJson()},
                },
                QJsonObject{
                    {QStringLiteral("uri"), lsp_code_action::toFileUri(helperRs)},
                    {QStringLiteral("range"), LspRange{{1, 11}, {1, 22}}.toJson()},
                },
            });
          } else if (method == QLatin1String("textDocument/formatting")) {
            reply(QJsonArray{
                QJsonObject{
                    {QStringLiteral("range"), LspRange{{0, 0}, {0, 2}}.toJson()},
                    {QStringLiteral("newText"), QStringLiteral("pub fn")},
                },
            });
          } else if (method == QLatin1String("workspace/executeCommand")) {
            // Simulate server-initiated workspace/applyEdit before acknowledging executeCommand.
            const QJsonObject applyEditReq{
                {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                {QStringLiteral("id"), 9001},
                {QStringLiteral("method"), QStringLiteral("workspace/applyEdit")},
                {QStringLiteral("params"),
                 QJsonObject{
                     {QStringLiteral("label"), QStringLiteral("Server applyEdit")},
                     {QStringLiteral("edit"),
                      QJsonObject{
                          {QStringLiteral("changes"),
                           QJsonObject{
                               {lsp_code_action::toFileUri(mainRs),
                                QJsonArray{QJsonObject{
                                    {QStringLiteral("range"), LspRange{{0, 0}, {0, 0}}.toJson()},
                                    {QStringLiteral("newText"), QStringLiteral("// applied\n")},
                                }}},
                           }},
                      }},
                 }},
            };
            client.feedRawServerOutputForTest(PolyglotLspKind::RustAnalyzer,
                                              JsonRpcFramer::encode(applyEditReq));
            reply(QJsonValue::Null);
          }
        }
      });

  // 1. Sync opens document with exact languageId "rust" and initializes server.
  QVERIFY(client.ensureServerInitialized(PolyglotLspKind::RustAnalyzer, wsRoot));
  QVERIFY(client.isInitialized(PolyglotLspKind::RustAnalyzer));
  client.syncDocument(mainRs, QString::fromUtf8(mainSrc));
  QCOMPARE(client.documentVersion(mainRs), 1);

  bool sawDidOpenRust = false;
  for (const auto& msg : outbound) {
    if (msg.value(QStringLiteral("method")).toString() == QLatin1String("textDocument/didOpen")) {
      const QJsonObject td = msg.value(QStringLiteral("params")).toObject().value(QStringLiteral("textDocument")).toObject();
      QCOMPARE(td.value(QStringLiteral("languageId")).toString(), QStringLiteral("rust"));
      sawDidOpenRust = true;
    }
  }
  QVERIFY(sawDidOpenRust);

  // 2. Lazy codeAction -> codeAction/resolve -> atomic apply + 1-step undo.
  QSignalSpy caSpy(&client, &PolyglotLspClient::codeActionsReady);
  const quint64 seq = client.requestCodeActionsAsync(
      mainRs, QString::fromUtf8(mainSrc), LspRange{{1, 12}, {1, 17}}, {}, QPoint(),
      {QStringLiteral("refactor.extract")});
  QVERIFY(seq > 0);
  QCOMPARE(caSpy.count(), 1);
  const auto actions = caSpy.at(0).at(2).value<QVector<LspCodeActionItem>>();
  QCOMPARE(actions.size(), 1);
  QVERIFY(actions.first().needsResolve);
  QVERIFY(!actions.first().hasEdit);

  QSignalSpy resolveSpy(&client, &PolyglotLspClient::codeActionResolved);
  const int resolveId = client.resolveCodeActionAsync(mainRs, actions.first());
  QVERIFY(resolveId > 0);
  QCOMPARE(resolveSpy.count(), 1);
  const auto resolvedItem = resolveSpy.at(0).at(1).value<LspCodeActionItem>();
  QVERIFY(resolvedItem.hasEdit);
  QVERIFY(!resolvedItem.needsResolve);

  const auto caApply = WorkspaceEditApplier::applyWithRegisteredBuffers(
      resolvedItem.edit, {}, WorkspaceEditApplier::ApplyOptions{wsRoot, false});
  QVERIFY2(caApply.success, qPrintable(caApply.errorMessage));
  QVERIFY(QString::fromStdString(mainBuf.text()).contains(QStringLiteral("add_one(x)")));
  QVERIFY(mainBuf.undo());
  QCOMPARE(QString::fromStdString(mainBuf.text()), QString::fromUtf8(mainSrc));

  // 3. prepareRename rejection blocks rename cleanly; accepted rename applies across 2 files atomically.
  const auto rejectedPrep = client.prepareRenameSync(mainRs, QString::fromUtf8(mainSrc), 0, 0, 1000);
  QVERIFY(!rejectedPrep.canRename);

  rejectNextPrepareRename = false;
  const auto acceptedPrep = client.prepareRenameSync(mainRs, QString::fromUtf8(mainSrc), 0, 5, 1000);
  QVERIFY(acceptedPrep.canRename);
  QCOMPARE(acceptedPrep.placeholder, QStringLiteral("compute_val"));

  QString renameErr;
  const LspWorkspaceEdit renameEdit = client.renameSymbolSync(
      mainRs, QString::fromUtf8(mainSrc), 0, 5, QStringLiteral("solve_val"), 1000, &renameErr);
  QVERIFY2(renameErr.isEmpty(), qPrintable(renameErr));
  QCOMPARE(renameEdit.documentEdits.size(), 2);

  const auto renameApply = WorkspaceEditApplier::applyWithRegisteredBuffers(
      renameEdit, {}, WorkspaceEditApplier::ApplyOptions{wsRoot, false});
  QVERIFY2(renameApply.success, qPrintable(renameApply.errorMessage));
  QVERIFY(QString::fromStdString(mainBuf.text()).contains(QStringLiteral("fn solve_val(")));
  QVERIFY(QString::fromUtf8(readTextFile(helperRs)).contains(QStringLiteral("crate::solve_val(41)")));
  QVERIFY(mainBuf.undo());
  QCOMPARE(QString::fromStdString(mainBuf.text()), QString::fromUtf8(mainSrc));

  // 4. textDocument/references returns multi-file locations.
  const QVector<LspLocation> refs =
      client.findReferencesSync(mainRs, QString::fromUtf8(mainSrc), 0, 5, true, 1000);
  QCOMPARE(refs.size(), 2);
  QCOMPARE(refs.at(0).line, 1);
  QCOMPARE(refs.at(1).line, 2);

  // 5. textDocument/formatting returns TextEdit list.
  const QVector<LspTextEdit> fmtEdits =
      client.formatDocumentSync(mainRs, QString::fromUtf8(mainSrc), 4, true, 1000);
  QCOMPARE(fmtEdits.size(), 1);
  QCOMPARE(fmtEdits.first().newText, QStringLiteral("pub fn"));

  // 6. workspace/executeCommand triggers server-initiated workspace/applyEdit and replies applied=true.
  QSignalSpy applySpy(&client, &PolyglotLspClient::workspaceEditApplied);
  const int cmdId = client.executeCommandAsync(
      mainRs, QStringLiteral("rust-analyzer.applySourceChange"), {});
  QVERIFY(cmdId > 0);
  QCOMPARE(applySpy.count(), 1);
  QVERIFY(applySpy.at(0).at(3).toBool());
  QVERIFY(QString::fromStdString(mainBuf.text()).startsWith(QStringLiteral("// applied\n")));

  bool sawApplyEditAck = false;
  for (const auto& msg : outbound) {
    if (msg.value(QStringLiteral("id")).toInt() == 9001 &&
        msg.value(QStringLiteral("result")).toObject().value(QStringLiteral("applied")).toBool()) {
      sawApplyEditAck = true;
    }
  }
  QVERIFY(sawApplyEditAck);

  // 7. LspRefactorAdapter syncs capabilities from PolyglotLspClient.
  LspRefactorAdapter adapter;
  adapter.syncFromPolyglotClient(&client, mainRs);
  QVERIFY(adapter.capabilities().initialized);
  QVERIFY(adapter.capabilities().renameProvider);
  QVERIFY(adapter.capabilities().prepareRenameProvider);
  QVERIFY(adapter.capabilities().codeActionProvider);
  QVERIFY(adapter.capabilities().codeActionResolveProvider);
  QVERIFY(adapter.capabilities().documentRangeFormattingProvider);

  // 8. Document close sends didClose and clears version.
  client.closeDocument(mainRs);
  QCOMPARE(client.documentVersion(mainRs), 0);
}

void TestPolyglotLspClient::testWorkspaceEditResourceOpsConfinementOverlapsAndStaleVersion() {
  QTemporaryDir ws;
  QTemporaryDir outside;
  QVERIFY(ws.isValid() && outside.isValid());
  const QString wsRoot = ws.path();

  const QString mainRs = ws.filePath(QStringLiteral("src/main.rs"));
  const QString createdRs = ws.filePath(QStringLiteral("src/new_mod.rs"));
  const QString renamedRs = ws.filePath(QStringLiteral("src/renamed_mod.rs"));
  const QString obsoleteRs = ws.filePath(QStringLiteral("src/obsolete.rs"));
  QVERIFY(writeTextFile(mainRs, "fn main() {}\r\n"));
  QVERIFY(writeTextFile(obsoleteRs, "// old\n"));

  // 1. Ordered documentChanges: CreateFile -> TextDocumentEdit -> RenameFile -> TextDocumentEdit -> DeleteFile.
  const QJsonObject fullOpJson{
      {QStringLiteral("documentChanges"),
       QJsonArray{
           QJsonObject{
               {QStringLiteral("kind"), QStringLiteral("create")},
               {QStringLiteral("uri"), lsp_code_action::toFileUri(createdRs)},
           },
           QJsonObject{
               {QStringLiteral("textDocument"),
                QJsonObject{{QStringLiteral("uri"), lsp_code_action::toFileUri(createdRs)},
                            {QStringLiteral("version"), QJsonValue::Null}}},
               {QStringLiteral("edits"),
                QJsonArray{QJsonObject{
                    {QStringLiteral("range"), LspRange{{0, 0}, {0, 0}}.toJson()},
                    {QStringLiteral("newText"), QStringLiteral("pub fn hello() -> i32 { 7 }\n")},
                }}},
           },
           QJsonObject{
               {QStringLiteral("kind"), QStringLiteral("rename")},
               {QStringLiteral("oldUri"), lsp_code_action::toFileUri(createdRs)},
               {QStringLiteral("newUri"), lsp_code_action::toFileUri(renamedRs)},
           },
           QJsonObject{
               {QStringLiteral("textDocument"),
                QJsonObject{{QStringLiteral("uri"), lsp_code_action::toFileUri(mainRs)},
                            {QStringLiteral("version"), QJsonValue::Null}}},
               {QStringLiteral("edits"),
                QJsonArray{QJsonObject{
                    {QStringLiteral("range"), LspRange{{0, 0}, {0, 0}}.toJson()},
                    {QStringLiteral("newText"), QStringLiteral("mod renamed_mod;\r\n")},
                }}},
           },
           QJsonObject{
               {QStringLiteral("kind"), QStringLiteral("delete")},
               {QStringLiteral("uri"), lsp_code_action::toFileUri(obsoleteRs)},
           },
       }},
  };

  const LspWorkspaceEdit fullOpEdit = LspWorkspaceEdit::fromJson(fullOpJson);
  QVERIFY(fullOpEdit.hasResourceOperations());
  QCOMPARE(fullOpEdit.resourceOperations.size(), 3);
  QCOMPARE(fullOpEdit.documentEdits.size(), 2);

  const auto opRes = WorkspaceEditApplier::apply(
      fullOpEdit, {}, WorkspaceEditApplier::ApplyOptions{wsRoot, false});
  QVERIFY2(opRes.success, qPrintable(opRes.errorMessage));
  QVERIFY(!QFileInfo::exists(createdRs));
  QVERIFY(QFileInfo::exists(renamedRs));
  QCOMPARE(QString::fromUtf8(readTextFile(renamedRs)),
           QStringLiteral("pub fn hello() -> i32 { 7 }\n"));
  QCOMPARE(readTextFile(mainRs), QByteArray("mod renamed_mod;\r\nfn main() {}\r\n"));
  QVERIFY(!QFileInfo::exists(obsoleteRs));

  // 2. Path escape rejections: ../ traversal, absolute outside path, and symlink escape!
  const QString outsideTarget = outside.filePath(QStringLiteral("escape.rs"));
  const QString traversalUri =
      QStringLiteral("file://") + wsRoot + QStringLiteral("/../escape_traversal.rs");
  const QJsonObject traversalJson{
      {QStringLiteral("documentChanges"),
       QJsonArray{
           QJsonObject{
               {QStringLiteral("kind"), QStringLiteral("create")},
               {QStringLiteral("uri"), traversalUri},
           },
       }},
  };
  const auto travRes = WorkspaceEditApplier::apply(
      LspWorkspaceEdit::fromJson(traversalJson), {}, WorkspaceEditApplier::ApplyOptions{wsRoot, false});
  QVERIFY(!travRes.success);
  QVERIFY(travRes.errorMessage.contains(QStringLiteral("outside"), Qt::CaseInsensitive) ||
          travRes.errorMessage.contains(QStringLiteral("workspace"), Qt::CaseInsensitive));

  const QJsonObject outsideJson{
      {QStringLiteral("documentChanges"),
       QJsonArray{
           QJsonObject{
               {QStringLiteral("kind"), QStringLiteral("create")},
               {QStringLiteral("uri"), lsp_code_action::toFileUri(outsideTarget)},
           },
       }},
  };
  const auto outRes = WorkspaceEditApplier::apply(
      LspWorkspaceEdit::fromJson(outsideJson), {}, WorkspaceEditApplier::ApplyOptions{wsRoot, false});
  QVERIFY(!outRes.success);
  QVERIFY(!QFileInfo::exists(outsideTarget));

  // Symlink inside workspace pointing outside workspace must be rejected!
  const QString symlinkDir = ws.filePath(QStringLiteral("src/link_out"));
  QVERIFY(QFile::link(outside.path(), symlinkDir));
  const QString escapedViaSymlink = symlinkDir + QStringLiteral("/pwned.rs");
  const QJsonObject symlinkJson{
      {QStringLiteral("documentChanges"),
       QJsonArray{
           QJsonObject{
               {QStringLiteral("kind"), QStringLiteral("create")},
               {QStringLiteral("uri"), QUrl::fromLocalFile(escapedViaSymlink).toString()},
           },
       }},
  };
  const auto symRes = WorkspaceEditApplier::apply(
      LspWorkspaceEdit::fromJson(symlinkJson), {}, WorkspaceEditApplier::ApplyOptions{wsRoot, false});
  QVERIFY(!symRes.success);
  QVERIFY(!QFileInfo::exists(outside.filePath(QStringLiteral("pwned.rs"))));

  // 3. Overlapping TextEdits rejected cleanly with zero mutation.
  const QByteArray beforeMain = readTextFile(mainRs);
  const QJsonObject overlapJson{
      {QStringLiteral("changes"),
       QJsonObject{
           {lsp_code_action::toFileUri(mainRs),
            QJsonArray{
                QJsonObject{
                    {QStringLiteral("range"), LspRange{{0, 0}, {0, 8}}.toJson()},
                    {QStringLiteral("newText"), QStringLiteral("AAA")},
                },
                QJsonObject{
                    {QStringLiteral("range"), LspRange{{0, 4}, {0, 10}}.toJson()},
                    {QStringLiteral("newText"), QStringLiteral("BBB")},
                },
            }},
       }},
  };
  const auto ovRes = WorkspaceEditApplier::apply(
      LspWorkspaceEdit::fromJson(overlapJson), {}, WorkspaceEditApplier::ApplyOptions{wsRoot, false});
  QVERIFY(!ovRes.success);
  QVERIFY(ovRes.errorMessage.contains(QStringLiteral("overlapping"), Qt::CaseInsensitive));
  QCOMPARE(readTextFile(mainRs), beforeMain);

  // 4. Stale textDocument.version rejected with zero buffer corruption.
  BufferEngine openEng(std::string_view(beforeMain.constData(), static_cast<size_t>(beforeMain.size())));
  const QString normMain = lsp_code_action::normalizeUriOrPath(mainRs);
  const QJsonObject staleJson{
      {QStringLiteral("documentChanges"),
       QJsonArray{
           QJsonObject{
               {QStringLiteral("textDocument"),
                QJsonObject{{QStringLiteral("uri"), lsp_code_action::toFileUri(mainRs)},
                            {QStringLiteral("version"), 1}}},
               {QStringLiteral("edits"),
                QJsonArray{QJsonObject{
                    {QStringLiteral("range"), LspRange{{0, 0}, {0, 3}}.toJson()},
                    {QStringLiteral("newText"), QStringLiteral("pub")},
                }}},
           },
       }},
  };
  const auto staleRes = WorkspaceEditApplier::apply(
      LspWorkspaceEdit::fromJson(staleJson),
      [&](const QString& p) -> WorkspaceEditApplier::OpenBufferTarget {
        if (p == normMain) return {&openEng, 4};
        return {nullptr, std::nullopt};
      },
      WorkspaceEditApplier::ApplyOptions{wsRoot, false});
  QVERIFY(!staleRes.success);
  QVERIFY(staleRes.errorMessage.contains(QStringLiteral("Version mismatch")));
  QCOMPARE(QByteArray::fromStdString(openEng.text()), beforeMain);
}

void TestPolyglotLspClient::testRefactorPreviewDialogRendersResourceOperations() {
  QTemporaryDir ws;
  QVERIFY(ws.isValid());
  const QString created = ws.filePath(QStringLiteral("src/new_helper.rs"));
  const QString renamed = ws.filePath(QStringLiteral("src/moved_helper.rs"));

  RefactorPlan plan;
  plan.title = QStringLiteral("Extract Module");
  plan.description = QStringLiteral("Create and rename module file.");
  plan.requiresPreview = true;
  plan.fileOperations.push_back(FileOperation{FileOperationKind::Create, created, QString(), QByteArray(), false});
  plan.fileOperations.push_back(FileOperation{FileOperationKind::Rename, created, renamed, QByteArray(), false});

  // Verify dark and light themes render file operation rows cleanly.
  gridlock::core::managers::ThemeManager::instance().setTheme(QStringLiteral("tokyo_night"));
  RefactorPreviewDialog darkDlg(plan, {});
  QCOMPARE(darkDlg.affectedFileCount(), 2);
  QVERIFY(darkDlg.diffPreviewText().contains(QStringLiteral("Create"), Qt::CaseInsensitive));
  QVERIFY(darkDlg.applyButton() != nullptr);
  QVERIFY(!darkDlg.applyButton()->accessibleName().isEmpty());

  gridlock::core::managers::ThemeManager::instance().setTheme(QStringLiteral("github_light"));
  RefactorPreviewDialog lightDlg(plan, {});
  QCOMPARE(lightDlg.affectedFileCount(), 2);
}

QTEST_MAIN(TestPolyglotLspClient)
#include "test_polyglot_lsp_client.moc"
