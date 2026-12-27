/**
 * @file test_clangd_gpu_sdk_gating.cpp
 * @brief Headless Red-Green TDD suite verifying CUDA (.cu/.cuh) and ROCm/HIP (.hip) clangd
 *        gating: host SDK detection, CUDA vs HIP isolation, partial CUDA libdevice policy,
 *        compile_commands.json & trust-gated .clangd overrides, cache invalidation,
 *        workspace-open GPU-only gating, and deduped skip logging.
 */

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/lsp/ClangdLspClient.hpp"
#include "core/lsp/GpuSdkDetector.hpp"

#include <atomic>

using gridlock::core::ClangdLspClient;
using gridlock::core::CudaSdkProbeResult;
using gridlock::core::GpuLanguageKind;
using gridlock::core::GpuSdkDetector;
using gridlock::core::GpuSdkProbeOptions;
using gridlock::core::HipSdkProbeResult;

namespace {

bool writeFile(const QString& path, const QByteArray& content = "// stub\n") {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  return f.write(content) == content.size();
}

GpuSdkProbeOptions makeEmptyProbeOptions(bool workspaceTrusted = true) {
  GpuSdkProbeOptions opts;
  opts.envLookup = [](const QString&) { return QString(); };
  opts.findExecutable = [](const QString&) { return QString(); };
  opts.cudaCandidateDirs = QStringList{};
  opts.hipCandidateDirs = QStringList{};
  opts.isWorkspaceTrusted = [workspaceTrusted](const QString&) { return workspaceTrusted; };
  return opts;
}

}  // namespace

class TestClangdGpuSdkGating final : public QObject {
  Q_OBJECT

 private slots:
  void cleanup() {
    GpuSdkDetector::setProbeOptionsForTesting(std::nullopt);
    GpuSdkDetector::invalidateCache();
    GpuSdkDetector::resetSkipLogDedupeForTesting();
  }

  void testNoSdkAndNoConfigSkipsGpuAndPreservesCpp() {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    QVERIFY(writeFile(ws.filePath(QStringLiteral("vec_add.cu"))));
    QVERIFY(writeFile(ws.filePath(QStringLiteral("vec_add.cuh"))));
    QVERIFY(writeFile(ws.filePath(QStringLiteral("vec_add.hip"))));

    GpuSdkDetector::setProbeOptionsForTesting(makeEmptyProbeOptions());
    GpuSdkDetector::invalidateCache();

    // 1. All GPU extensions return empty languageId when no SDK and no project config exist.
    QString cudaHint;
    QString hipHint;
    QCOMPARE(ClangdLspClient::languageIdForFile(ws.filePath(QStringLiteral("vec_add.cu")),
                                                ws.path(), QString(), &cudaHint),
             QString());
    QVERIFY(cudaHint.contains(QStringLiteral("CUDA"), Qt::CaseInsensitive));
    QCOMPARE(ClangdLspClient::languageIdForFile(ws.filePath(QStringLiteral("vec_add.cuh")),
                                                ws.path()),
             QString());
    QCOMPARE(ClangdLspClient::languageIdForFile(ws.filePath(QStringLiteral("vec_add.hip")),
                                                ws.path(), QString(), &hipHint),
             QString());
    QVERIFY(hipHint.contains(QStringLiteral("HIP"), Qt::CaseInsensitive));

    // 2. GPU-only workspace must NOT auto-launch clangd on workspace open.
    QVERIFY(!ClangdLspClient::workspaceHasClangdEvidence(ws.path()));

    // 3. Regular C/C++ files stay completely unaffected.
    QCOMPARE(ClangdLspClient::languageIdForFile(ws.filePath(QStringLiteral("main.cpp")), ws.path()),
             QStringLiteral("cpp"));
    QCOMPARE(ClangdLspClient::languageIdForFile(ws.filePath(QStringLiteral("helper.c")), ws.path()),
             QStringLiteral("c"));
    QCOMPARE(ClangdLspClient::languageIdForFile(ws.filePath(QStringLiteral("types.hpp")), ws.path()),
             QStringLiteral("cpp"));
  }

  void testCudaAndHipSdkIsolationAndLibdevicePolicy() {
    QTemporaryDir sdkRoot;
    QTemporaryDir ws;
    QVERIFY(sdkRoot.isValid() && ws.isValid());

    const QString cuFile = ws.filePath(QStringLiteral("vec_add.cu"));
    const QString cuhFile = ws.filePath(QStringLiteral("vec_add.cuh"));
    const QString hipFile = ws.filePath(QStringLiteral("vec_add.hip"));
    QVERIFY(writeFile(cuFile));
    QVERIFY(writeFile(cuhFile));
    QVERIFY(writeFile(hipFile));

    // 1. Partial CUDA dir (headers only, NO libdevice) -> reported honestly and NOT enabled.
    const QString cudaDir = sdkRoot.filePath(QStringLiteral("cuda"));
    QVERIFY(writeFile(cudaDir + QStringLiteral("/include/cuda_runtime.h")));
    {
      GpuSdkProbeOptions opts = makeEmptyProbeOptions();
      opts.cudaCandidateDirs = QStringList{cudaDir};
      GpuSdkDetector::setProbeOptionsForTesting(opts);
      GpuSdkDetector::invalidateCache();

      const CudaSdkProbeResult probe = GpuSdkDetector::probeCudaSdk();
      QVERIFY(probe.hasHeaders);
      QVERIFY(!probe.hasLibdevice);
      QVERIFY(!probe.isUsableForClangd());
      QCOMPARE(ClangdLspClient::languageIdForFile(cuFile, ws.path()), QString());
    }

    // 2. Full CUDA dir (headers + libdevice.10.bc) -> enables .cu and .cuh, NEVER .hip!
    QVERIFY(writeFile(cudaDir + QStringLiteral("/nvvm/libdevice/libdevice.10.bc"), "BC"));
    {
      GpuSdkProbeOptions opts = makeEmptyProbeOptions();
      opts.cudaCandidateDirs = QStringList{cudaDir};
      GpuSdkDetector::setProbeOptionsForTesting(opts);
      GpuSdkDetector::invalidateCache();

      const CudaSdkProbeResult probe = GpuSdkDetector::probeCudaSdk();
      QVERIFY(probe.hasHeaders);
      QVERIFY(probe.hasLibdevice);
      QVERIFY(probe.isUsableForClangd());

      QCOMPARE(ClangdLspClient::languageIdForFile(cuFile, ws.path()), QStringLiteral("cuda"));
      QCOMPARE(ClangdLspClient::languageIdForFile(cuhFile, ws.path()), QStringLiteral("cuda"));
      QCOMPARE(ClangdLspClient::languageIdForFile(hipFile, ws.path()), QString());
      QVERIFY(ClangdLspClient::workspaceHasClangdEvidence(ws.path()));
    }

    // 3. Full ROCm/HIP dir (include/hip/hip_runtime.h) -> enables .hip ("hip"), NEVER .cu/.cuh!
    const QString rocmDir = sdkRoot.filePath(QStringLiteral("rocm"));
    QVERIFY(writeFile(rocmDir + QStringLiteral("/include/hip/hip_runtime.h")));
    {
      GpuSdkProbeOptions opts = makeEmptyProbeOptions();
      opts.hipCandidateDirs = QStringList{rocmDir};
      GpuSdkDetector::setProbeOptionsForTesting(opts);
      GpuSdkDetector::invalidateCache();

      const HipSdkProbeResult probe = GpuSdkDetector::probeHipSdk();
      QVERIFY(probe.hasHeaders);
      QVERIFY(probe.isUsableForClangd());

      QCOMPARE(ClangdLspClient::languageIdForFile(hipFile, ws.path()), QStringLiteral("hip"));
      QCOMPARE(ClangdLspClient::languageIdForFile(cuFile, ws.path()), QString());
      QCOMPARE(ClangdLspClient::languageIdForFile(cuhFile, ws.path()), QString());
    }
  }

  void testCompileCommandsAndTrustedClangdOverridesAndCacheInvalidation() {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    const QString cuFile = ws.filePath(QStringLiteral("vec_add.cu"));
    const QString hipFile = ws.filePath(QStringLiteral("vec_add.hip"));
    const QString cppFile = ws.filePath(QStringLiteral("main.cpp"));
    QVERIFY(writeFile(cuFile));
    QVERIFY(writeFile(hipFile));
    QVERIFY(writeFile(cppFile));

    GpuSdkDetector::setProbeOptionsForTesting(makeEmptyProbeOptions(/*workspaceTrusted=*/true));
    GpuSdkDetector::invalidateCache();

    // 1. Unrelated compile_commands.json (only main.cpp) must NOT falsely enable .cu or .hip.
    const QString ccPath = ws.filePath(QStringLiteral("compile_commands.json"));
    const QByteArray cppOnlyCc =
        QStringLiteral(R"([{"directory":"%1","command":"g++ -c main.cpp","file":"main.cpp"}])")
            .arg(ws.path())
            .toUtf8();
    QVERIFY(writeFile(ccPath, cppOnlyCc));
    QCOMPARE(ClangdLspClient::languageIdForFile(cuFile, ws.path()), QString());
    QCOMPARE(ClangdLspClient::languageIdForFile(hipFile, ws.path()), QString());

    // 2. Updating compile_commands.json with explicit CUDA flags invalidates negative cache and enables .cu only.
    const QByteArray cudaCc =
        QStringLiteral(
            R"([{"directory":"%1","command":"clang++ --cuda-path=/opt/custom-cuda -c vec_add.cu","file":"vec_add.cu"}])")
            .arg(ws.path())
            .toUtf8();
    QVERIFY(writeFile(ccPath, cudaCc));
    QCOMPARE(ClangdLspClient::languageIdForFile(cuFile, ws.path()), QStringLiteral("cuda"));
    QCOMPARE(ClangdLspClient::languageIdForFile(hipFile, ws.path()), QString());

    // 3. Updating compile_commands.json with explicit HIP flags enables .hip only.
    const QByteArray hipCc =
        QStringLiteral(
            R"([{"directory":"%1","command":"hipcc --rocm-path=/opt/custom-rocm -c vec_add.hip","file":"vec_add.hip"}])")
            .arg(ws.path())
            .toUtf8();
    QVERIFY(writeFile(ccPath, hipCc));
    QCOMPARE(ClangdLspClient::languageIdForFile(hipFile, ws.path()), QStringLiteral("hip"));
    QCOMPARE(ClangdLspClient::languageIdForFile(cuFile, ws.path()), QString());

    // 4. Trusted .clangd enables .cu; untrusted .clangd must NOT bypass the gate!
    QVERIFY(QFile::remove(ccPath));
    const QString dotClangd = ws.filePath(QStringLiteral(".clangd"));
    QVERIFY(writeFile(dotClangd, "CompileFlags:\n  Add: [--cuda-path=/opt/custom-cuda]\n"));

    GpuSdkDetector::setProbeOptionsForTesting(makeEmptyProbeOptions(/*workspaceTrusted=*/false));
    GpuSdkDetector::invalidateCache();
    QCOMPARE(ClangdLspClient::languageIdForFile(cuFile, ws.path()), QString());

    GpuSdkDetector::setProbeOptionsForTesting(makeEmptyProbeOptions(/*workspaceTrusted=*/true));
    GpuSdkDetector::invalidateCache();
    QCOMPARE(ClangdLspClient::languageIdForFile(cuFile, ws.path()), QStringLiteral("cuda"));
    QCOMPARE(ClangdLspClient::languageIdForFile(hipFile, ws.path()), QString());
  }

  void testSkipLogDeduplication() {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    QVERIFY(writeFile(ws.filePath(QStringLiteral("a.cu"))));
    QVERIFY(writeFile(ws.filePath(QStringLiteral("b.cu"))));
    QVERIFY(writeFile(ws.filePath(QStringLiteral("c.cu"))));

    GpuSdkDetector::setProbeOptionsForTesting(makeEmptyProbeOptions());
    GpuSdkDetector::invalidateCache();
    GpuSdkDetector::resetSkipLogDedupeForTesting();

    static std::atomic<int> s_skipLogCount{0};
    s_skipLogCount.store(0);
    const QtMessageHandler prev = qInstallMessageHandler(
        [](QtMsgType, const QMessageLogContext&, const QString& msg) {
          if (msg.contains(QStringLiteral("CUDA SDK not detected"), Qt::CaseInsensitive)) {
            s_skipLogCount.fetch_add(1);
          }
        });
    const auto restoreHandler = qScopeGuard([prev]() { qInstallMessageHandler(prev); });

    for (const QString& f : {QStringLiteral("a.cu"), QStringLiteral("b.cu"), QStringLiteral("c.cu")}) {
      QCOMPARE(ClangdLspClient::languageIdForFile(ws.filePath(f), ws.path()), QString());
    }
    QCOMPARE(s_skipLogCount.load(), 1);
  }
};

QTEST_GUILESS_MAIN(TestClangdGpuSdkGating)
#include "test_clangd_gpu_sdk_gating.moc"
