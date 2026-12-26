/**
 * @file test_lsp_client_registry.cpp
 * @brief Unit tests for `ILspClient`, `LspClientRegistry` file routing, dynamic
 *        `PolyglotLspClient` `QHash<QString, ServerSession>` multi-server storage,
 *        and unified async hover/references signal delivery across all 3 concrete clients.
 */

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include "core/lsp/ClangdLspClient.hpp"
#include "core/lsp/FortlsLspClient.hpp"
#include "core/lsp/ILspClient.hpp"
#include "core/lsp/LspClientRegistry.hpp"
#include "core/lsp/PolyglotLspClient.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/refactor/LspRefactorAdapter.hpp"
#include "core/utils/JsonRpcFramer.hpp"

using namespace gridlock::core;
using namespace gridlock::core::refactor;

namespace {

class SyntheticMockLspClient final : public ILspClient {
  Q_OBJECT

 public:
  explicit SyntheticMockLspClient(QString id, QStringList exts, QString langId,
                                  QObject* parent = nullptr)
      : ILspClient(parent),
        m_id(std::move(id)),
        m_exts(std::move(exts)),
        m_langId(std::move(langId)) {}

  QString serverId() const override { return m_id; }
  bool supportsFile(const QString& filePath) const override {
    return m_exts.contains(QFileInfo(filePath.trimmed()).suffix().toLower());
  }
  QString fileLanguageId(const QString& filePath) const override {
    return supportsFile(filePath) ? m_langId : QString();
  }
  bool isRunning() const override { return m_running; }
  QJsonObject serverCapabilitiesForFile(const QString& filePath) const override {
    return supportsFile(filePath) ? m_caps : QJsonObject{};
  }
  void setWorkspaceRoot(const QString& rootDir) override { m_root = rootDir; }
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
  void shutdownClient() override { m_running = false; }

  int requestHoverAsync(const QString& filePath, const QString&, int line, int col,
                        const QPoint& globalPos) override {
    const int id = ++m_nextId;
    m_lastHoverLine = line;
    m_lastHoverCol = col;
    m_lastHoverFile = filePath;
    m_lastHoverPos = globalPos;
    return id;
  }
  int requestReferencesAsync(const QString& filePath, const QString&, int line, int col,
                             bool) override {
    const int id = ++m_nextId;
    m_lastRefsLine = line;
    m_lastRefsCol = col;
    m_lastRefsFile = filePath;
    return id;
  }
  quint64 requestCodeActionsAsync(const QString&, const QString&, const LspRange&,
                                  const QVector<LspDiagnostic>&, const QPoint&,
                                  const QStringList&) override {
    return ++m_nextSeq;
  }
  int resolveCodeActionForFileAsync(const QString&, const LspCodeActionItem&) override {
    return ++m_nextId;
  }
  int executeCommandForFileAsync(const QString&, const QString&, const QJsonArray&) override {
    return ++m_nextId;
  }

  void emitHover(int reqId, const QString& filePath, const QString& markdown, const QPoint& pos) {
    emit lspHoverReady(reqId, filePath, markdown, pos);
  }
  void emitRefs(int reqId, const QString& filePath, const QVector<LspLocation>& locs,
                const QString& err = {}) {
    emit lspReferencesReady(reqId, filePath, locs, err);
  }

  bool m_running = true;
  QJsonObject m_caps;
  QString m_root;
  QHash<QString, int> m_docVersions;
  QVector<int> m_cancelledIds;
  int m_nextId = 0;
  quint64 m_nextSeq = 0;
  int m_lastHoverLine = -1;
  int m_lastHoverCol = -1;
  QString m_lastHoverFile;
  QPoint m_lastHoverPos;
  int m_lastRefsLine = -1;
  int m_lastRefsCol = -1;
  QString m_lastRefsFile;

 private:
  QString m_id;
  QStringList m_exts;
  QString m_langId;
};

}  // namespace

class TestLspClientRegistry final : public QObject {
  Q_OBJECT

 private slots:
  void initTestCase() {
    QVERIFY(m_cfgDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", m_cfgDir.path().toUtf8());
    QFile f(m_cfgDir.filePath(QStringLiteral("config.toml")));
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(f.write("schema_version = 1\n"), qint64(19));
    f.close();
    QVERIFY(ConfigManager::instance()
                .reloadGlobalConfigStaged(m_cfgDir.filePath(QStringLiteral("config.toml")))
                .ok);
  }

  void testBuiltinFileRoutingNeverCrossRoutesToClangd() {
    LspClientRegistry& reg = LspClientRegistry::instance();

    ILspClient* cppCli = reg.clientForFile(QStringLiteral("/tmp/proj/solver.cpp"));
    QVERIFY(cppCli != nullptr);
    QCOMPARE(cppCli->serverId(), QStringLiteral("clangd"));
    QCOMPARE(cppCli->serverIdForFile(QStringLiteral("/tmp/proj/solver.cpp")),
             QStringLiteral("clangd"));
    QCOMPARE(cppCli->fileLanguageId(QStringLiteral("/tmp/proj/solver.cpp")), QStringLiteral("cpp"));
    QCOMPARE(cppCli->fileLanguageId(QStringLiteral("/tmp/proj/kernel.c")), QStringLiteral("c"));

    ILspClient* fortCli = reg.clientForFile(QStringLiteral("/tmp/proj/mesh.f90"));
    QVERIFY(fortCli != nullptr);
    QCOMPARE(fortCli->serverId(), QStringLiteral("fortls"));
    QCOMPARE(fortCli->fileLanguageId(QStringLiteral("/tmp/proj/mesh.f90")),
             QStringLiteral("fortran"));

    ILspClient* rsCli = reg.clientForFile(QStringLiteral("/tmp/proj/main.rs"));
    QVERIFY(rsCli != nullptr);
    QCOMPARE(rsCli->serverId(), QStringLiteral("polyglot"));
    QCOMPARE(rsCli->serverIdForFile(QStringLiteral("/tmp/proj/main.rs")),
             QStringLiteral("rust-analyzer"));
    QCOMPARE(rsCli->fileLanguageId(QStringLiteral("/tmp/proj/main.rs")), QStringLiteral("rust"));

    ILspClient* zigCli = reg.clientForFile(QStringLiteral("/tmp/proj/main.zig"));
    QVERIFY(zigCli != nullptr);
    QCOMPARE(zigCli->serverIdForFile(QStringLiteral("/tmp/proj/main.zig")), QStringLiteral("zls"));
    QCOMPARE(zigCli->fileLanguageId(QStringLiteral("/tmp/proj/main.zig")), QStringLiteral("zig"));

    ILspClient* odinCli = reg.clientForFile(QStringLiteral("/tmp/proj/main.odin"));
    QVERIFY(odinCli != nullptr);
    QCOMPARE(odinCli->serverIdForFile(QStringLiteral("/tmp/proj/main.odin")), QStringLiteral("ols"));
    QCOMPARE(odinCli->fileLanguageId(QStringLiteral("/tmp/proj/main.odin")),
             QStringLiteral("odin"));

    // Unsupported formats must return nullptr and NEVER route to clangd.
    for (const QString& unsupported : {
             QStringLiteral("/tmp/proj/boot.nasm"),
             QStringLiteral("/tmp/proj/start.s"),
             QStringLiteral("/tmp/proj/notes.org"),
             QStringLiteral("/tmp/proj/README.md"),
             QStringLiteral("/tmp/proj/config.toml"),
             QStringLiteral("/tmp/proj/script.py"),
             QStringLiteral("/tmp/proj/init.lua"),
         }) {
      QVERIFY2(reg.clientForFile(unsupported) == nullptr,
               qPrintable(QStringLiteral("Expected nullptr for %1").arg(unsupported)));
    }
  }

  void testDynamicQHashHoldsFourPlusSyntheticServerSessions() {
    PolyglotLspClient client;
    QCOMPARE(client.registeredServerIds().size(), 3);
    QVERIFY(client.hasServerSession(QStringLiteral("rust-analyzer")));
    QVERIFY(client.hasServerSession(QStringLiteral("zls")));
    QVERIFY(client.hasServerSession(QStringLiteral("ols")));

    // Register 4 additional synthetic servers cleanly with zero array resizing.
    for (int i = 1; i <= 4; ++i) {
      PolyglotServerProfile prof;
      prof.kind = PolyglotLspKind::None;
      prof.serverName = QStringLiteral("synth-lsp-%1").arg(i);
      prof.languageId = QStringLiteral("synth%1").arg(i);
      prof.extensions = {QStringLiteral("sl%1").arg(i)};
      prof.requiresTrust = true;
      client.registerServerProfile(prof.serverName, prof);
    }

    QCOMPARE(client.registeredServerIds().size(), 7);
    for (int i = 1; i <= 4; ++i) {
      const QString id = QStringLiteral("synth-lsp-%1").arg(i);
      const QString file = QStringLiteral("/tmp/demo/file.sl%1").arg(i);
      QVERIFY(client.hasServerSession(id));
      QVERIFY(client.supportsFile(file));
      QCOMPARE(client.serverIdForFile(file), id);
      QCOMPARE(client.fileLanguageId(file), QStringLiteral("synth%1").arg(i));
    }
    QVERIFY(!client.supportsFile(QStringLiteral("/tmp/demo/file.nasm")));
  }

  void testRegistrySignalForwardingAndScopedOverride() {
    LspClientRegistry reg;
    SyntheticMockLspClient baseCli(QStringLiteral("base-cpp"), {QStringLiteral("cpp")},
                                   QStringLiteral("cpp"));
    baseCli.m_caps = QJsonObject{{QStringLiteral("renameProvider"), true}};
    reg.registerClient(&baseCli);

    QCOMPARE(reg.clientForFile(QStringLiteral("/ws/a.cpp")), &baseCli);
    LspRefactorAdapter adapter;
    adapter.syncFromClient(reg.clientForFile(QStringLiteral("/ws/a.cpp")),
                           QStringLiteral("/ws/a.cpp"));
    QVERIFY(adapter.isBackendAttached());
    QVERIFY(adapter.serverCapabilities().renameProvider);

    QSignalSpy hoverSpy(&reg, &LspClientRegistry::hoverReady);
    QSignalSpy refsSpy(&reg, &LspClientRegistry::referencesReady);
    {
      SyntheticMockLspClient overrideCli(QStringLiteral("override-cpp"), {QStringLiteral("cpp")},
                                         QStringLiteral("cpp"));
      reg.registerClient(&overrideCli, /*prepend=*/true);
      QCOMPARE(reg.clientForFile(QStringLiteral("/ws/a.cpp")), &overrideCli);

      const int hId = overrideCli.requestHoverAsync(QStringLiteral("/ws/a.cpp"),
                                                    QStringLiteral("int x;"), 0, 4, QPoint(5, 6));
      overrideCli.emitHover(hId, QStringLiteral("/ws/a.cpp"), QStringLiteral("int x"), QPoint(5, 6));
      QCOMPARE(hoverSpy.count(), 1);
      QCOMPARE(hoverSpy.takeFirst().at(2).toString(), QStringLiteral("int x"));

      const int rId = overrideCli.requestReferencesAsync(QStringLiteral("/ws/a.cpp"),
                                                         QStringLiteral("int x;"), 0, 4, true);
      overrideCli.emitRefs(rId, QStringLiteral("/ws/a.cpp"),
                           {LspLocation{QStringLiteral("/ws/a.cpp"), 1, 4, 5}});
      QCOMPARE(refsSpy.count(), 1);
      const auto locs = refsSpy.takeFirst().at(2).value<QVector<LspLocation>>();
      QCOMPARE(locs.size(), 1);
      QCOMPARE(locs.first().line, 1);
    }
    // Destruction of overrideCli must automatically restore baseCli routing cleanly.
    QCOMPARE(reg.clientForFile(QStringLiteral("/ws/a.cpp")), &baseCli);
  }

  void testConcreteClientsEmitUnifiedHoverAndReferencesSignals() {
    // 1. ClangdLspClient async references + hover via ILspClient interface.
    {
      ClangdLspClient clangd;
      clangd.setOutboundCaptureEnabledForTest(true);
      clangd.processRawOutput(ClangdLspClient::encodeLspMessage(QJsonObject{
          {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
          {QStringLiteral("id"), 1},
          {QStringLiteral("result"),
           QJsonObject{{QStringLiteral("capabilities"),
                        QJsonObject{{QStringLiteral("hoverProvider"), true},
                                    {QStringLiteral("referencesProvider"), true}}}}},
      }));
      ILspClient* iface = &clangd;
      QSignalSpy hoverSpy(iface, &ILspClient::lspHoverReady);
      QSignalSpy refsSpy(iface, &ILspClient::lspReferencesReady);

      const int hId = iface->requestHoverAsync(QStringLiteral("/tmp/demo.cpp"), QString(), 2, 4,
                                               QPoint(12, 24));
      QVERIFY(hId > 0);
      clangd.processRawOutput(ClangdLspClient::encodeLspMessage(QJsonObject{
          {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
          {QStringLiteral("id"), hId},
          {QStringLiteral("result"),
           QJsonObject{{QStringLiteral("contents"),
                        QJsonObject{{QStringLiteral("kind"), QStringLiteral("markdown")},
                                    {QStringLiteral("value"), QStringLiteral("int compute_hover_sum(int a, int b)")}}}}},
      }));
      QCOMPARE(hoverSpy.count(), 1);
      QCOMPARE(hoverSpy.first().at(0).toInt(), hId);
      QVERIFY(hoverSpy.first().at(2).toString().contains(QStringLiteral("compute_hover_sum")));

      const int rId =
          iface->requestReferencesAsync(QStringLiteral("/tmp/demo.cpp"), QString(), 2, 4, true);
      QVERIFY(rId > 0);
      clangd.processRawOutput(ClangdLspClient::encodeLspMessage(QJsonObject{
          {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
          {QStringLiteral("id"), rId},
          {QStringLiteral("result"),
           QJsonArray{QJsonObject{
               {QStringLiteral("uri"), QStringLiteral("file:///tmp/demo.cpp")},
               {QStringLiteral("range"),
                QJsonObject{{QStringLiteral("start"),
                             QJsonObject{{QStringLiteral("line"), 6},
                                         {QStringLiteral("character"), 4}}},
                            {QStringLiteral("end"),
                             QJsonObject{{QStringLiteral("line"), 6},
                                         {QStringLiteral("character"), 21}}}}},
           }}},
      }));
      QCOMPARE(refsSpy.count(), 1);
      const auto locs = refsSpy.first().at(2).value<QVector<LspLocation>>();
      QCOMPARE(locs.size(), 1);
      QCOMPARE(locs.first().line, 7);
      QCOMPARE(locs.first().column, 4);
    }

    // 2. FortlsLspClient async references + hover via ILspClient interface.
    {
      FortlsLspClient fortls;
      fortls.setOutboundCaptureEnabledForTest(true);
      ILspClient* iface = &fortls;
      QSignalSpy refsSpy(iface, &ILspClient::lspReferencesReady);
      const int rId =
          iface->requestReferencesAsync(QStringLiteral("/tmp/mesh.f90"), QString(), 1, 2, true);
      QVERIFY(rId > 0);
      fortls.feedRawServerOutputForTest(FortlsLspClient::encodeLspMessage(QJsonObject{
          {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
          {QStringLiteral("id"), rId},
          {QStringLiteral("result"),
           QJsonArray{QJsonObject{
               {QStringLiteral("uri"), QStringLiteral("file:///tmp/mesh.f90")},
               {QStringLiteral("range"),
                QJsonObject{{QStringLiteral("start"),
                             QJsonObject{{QStringLiteral("line"), 4},
                                         {QStringLiteral("character"), 2}}},
                            {QStringLiteral("end"),
                             QJsonObject{{QStringLiteral("line"), 4},
                                         {QStringLiteral("character"), 10}}}}},
           }}},
      }));
      QCOMPARE(refsSpy.count(), 1);
      const auto locs = refsSpy.first().at(2).value<QVector<LspLocation>>();
      QCOMPARE(locs.size(), 1);
      QCOMPARE(locs.first().line, 5);
    }

    // 3. PolyglotLspClient async hover via mock transport & ILspClient interface.
    {
      QTemporaryDir ws;
      QVERIFY(ws.isValid());
      ConfigManager::instance().trustWorkspace(ws.path());
      const QString rsFile = ws.filePath(QStringLiteral("main.rs"));
      QFile f(rsFile);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      QCOMPARE(f.write("fn helper() -> i32 { 42 }\n"), qint64(26));
      f.close();

      PolyglotLspClient poly;
      poly.setTestTransport(PolyglotLspKind::RustAnalyzer, ws.path(),
                            [&](const QByteArray& framed) {
                              JsonRpcFramer framer;
                              for (const QByteArray& body : framer.feed(framed).payloads) {
                                const QJsonObject obj = QJsonDocument::fromJson(body).object();
                                const QString method = obj.value(QStringLiteral("method")).toString();
                                const int id = obj.value(QStringLiteral("id")).toInt(-1);
                                if (method == QLatin1String("initialize")) {
                                  poly.feedRawServerOutputForTest(
                                      PolyglotLspKind::RustAnalyzer,
                                      JsonRpcFramer::encode(QJsonObject{
                                          {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                                          {QStringLiteral("id"), id},
                                          {QStringLiteral("result"),
                                           QJsonObject{{QStringLiteral("capabilities"),
                                                        QJsonObject{{QStringLiteral("hoverProvider"), true}}}}},
                                      }));
                                } else if (method == QLatin1String("textDocument/hover")) {
                                  poly.feedRawServerOutputForTest(
                                      PolyglotLspKind::RustAnalyzer,
                                      JsonRpcFramer::encode(QJsonObject{
                                          {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                                          {QStringLiteral("id"), id},
                                          {QStringLiteral("result"),
                                           QJsonObject{{QStringLiteral("contents"),
                                                        QJsonObject{{QStringLiteral("kind"), QStringLiteral("markdown")},
                                                                    {QStringLiteral("value"), QStringLiteral("```rust\nfn helper() -> i32\n```")}}}}},
                                      }));
                                }
                              }
                            });
      ILspClient* iface = &poly;
      QSignalSpy hoverSpy(iface, &ILspClient::lspHoverReady);
      const int hId = iface->requestHoverAsync(rsFile, QStringLiteral("fn helper() -> i32 { 42 }\n"),
                                               0, 4, QPoint(3, 4));
      QVERIFY(hId > 0);
      QCOMPARE(hoverSpy.count(), 1);
      QVERIFY(hoverSpy.first().at(2).toString().contains(QStringLiteral("fn helper() -> i32")));
      poly.clearTestTransports();
    }
  }

 private:
  QTemporaryDir m_cfgDir;
};

QTEST_MAIN(TestLspClientRegistry)
#include "test_lsp_client_registry.moc"
