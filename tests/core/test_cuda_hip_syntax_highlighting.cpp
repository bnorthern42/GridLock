/**
 * @file test_cuda_hip_syntax_highlighting.cpp
 * @brief Headless Red-Green TDD suite verifying CUDA (`.cu`, `.cuh`) and HIP (`.hip`)
 *        lightweight syntax highlighting overlays on C/C++ rules, triple-chevron launch
 *        delimiters vs nested C++ templates/shifts, comment/string/identifier boundary guards,
 *        long-line safety, `//` comment toggle, and Prompt 710 clangd SDK gating isolation.
 */

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/lsp/ClangdLspClient.hpp"
#include "core/lsp/GpuSdkDetector.hpp"
#include "core/managers/ThemeManager.hpp"
#include "core/utils/SearchEverywhereEngine.hpp"
#include "core/utils/SourceFileDialogFilters.hpp"
#include "services/editor/TreeSitterLexer.hpp"
#include "services/editor/TreeSitterService.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

#include <string>
#include <string_view>
#include <vector>

using namespace gridlock::services::editor;
using gridlock::core::ClangdLspClient;
using gridlock::core::GpuSdkDetector;
using gridlock::core::GpuSdkProbeOptions;
using gridlock::core::utils::SearchEverywhereEngine;
using gridlock::core::utils::SourceFileDialogFilters;
using gridlock::ui::SourceCodeView;

namespace {

bool hasToken(std::string_view line,
              const std::vector<HighlightSpan>& spans,
              std::string_view expectedText,
              TokenKind expectedKind) {
  for (const HighlightSpan& sp : spans) {
    if (sp.kind != expectedKind) continue;
    if (sp.byte_start + sp.byte_len <= line.size() &&
        line.substr(sp.byte_start, sp.byte_len) == expectedText) {
      return true;
    }
  }
  return false;
}

bool writeTextFile(const QString& path, const QByteArray& content) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  return f.write(content) == content.size();
}

}  // namespace

class TestCudaHipSyntaxHighlighting final : public QObject {
  Q_OBJECT

 private slots:
  void testExtensionRoutingAndPlainCppIsolation() {
    QCOMPARE(TreeSitterService::detect_from_filename("vec_add.cu"), EditorLanguage::Cuda);
    QCOMPARE(TreeSitterService::detect_from_filename("vec_add.CU"), EditorLanguage::Cuda);
    QCOMPARE(TreeSitterService::detect_from_filename("kernels.cuh"), EditorLanguage::Cuda);
    QCOMPARE(TreeSitterService::detect_from_filename("vec_add.hip"), EditorLanguage::Hip);
    QCOMPARE(TreeSitterService::detect_from_filename("vec_add.HIP"), EditorLanguage::Hip);

    // Plain C++ must stay on EditorLanguage::Cpp and NOT activate GPU qualifiers or <<< / >>>.
    QCOMPARE(TreeSitterService::detect_from_filename("main.cpp"), EditorLanguage::Cpp);
    QCOMPARE(TreeSitterService::detect_from_filename("types.hpp"), EditorLanguage::Cpp);

    const std::string cppSnippet = "__global__ void f() { k<<<g, b>>>(); }\n";
    std::vector<std::vector<HighlightSpan>> cppLines;
    detail::lex_snippet_for_language(cppSnippet, EditorLanguage::Cpp, cppLines);
    QCOMPARE(cppLines.size(), size_t{2});
    QVERIFY(!hasToken("__global__ void f() { k<<<g, b>>>(); }", cppLines[0], "__global__",
                      TokenKind::Keyword));
    QVERIFY(!hasToken("__global__ void f() { k<<<g, b>>>(); }", cppLines[0], "<<<",
                      TokenKind::Preprocessor));
  }

  void testBaseCppPreservedAndCudaOverlayTokens() {
    const std::string cu =
        "#include <cuda_runtime.h>\n"
        "/* multi-line\n"
        "   block comment __global__ */\n"
        "template <typename T>\n"
        "__global__ __launch_bounds__(256) __forceinline__ __noinline__\n"
        "void saxpy(const __grid_constant__ int n, T* __restrict__ y) {\n"
        "  __shared__ float tile[32];\n"
        "  __device__ __host__ __constant__ __managed__ __inline_hint__ __tile__ __tile_global__\n"
        "  constexpr int idx = blockIdx.x * blockDim.x + threadIdx.x + gridDim.x + warpSize;\n"
        "  __syncthreads();\n"
        "  __threadfence_system();\n"
        "  if (idx < __CUDA_ARCH__) { for (int i = 0; i < n; ++i) return; }\n"
        "}\n"
        "void launch() { dim3 grid(4), block(256); saxpy<<<grid, block, 0, stream>>>(10, ptr); }\n";

    std::vector<std::vector<HighlightSpan>> lines;
    detail::lex_snippet_for_language(cu, EditorLanguage::Cuda, lines);
    QCOMPARE(lines.size(), size_t{15});

    // Base C++: preprocessor, multi-line comment, keywords, numbers.
    QVERIFY(hasToken("#include <cuda_runtime.h>", lines[0], "#include", TokenKind::Preprocessor));
    QVERIFY(hasToken("#include <cuda_runtime.h>", lines[0], "<cuda_runtime.h>", TokenKind::String));
    QVERIFY(hasToken("   block comment __global__ */", lines[2], "   block comment __global__ */",
                     TokenKind::Comment));
    QVERIFY(!hasToken("   block comment __global__ */", lines[2], "__global__", TokenKind::Keyword));
    QVERIFY(hasToken("template <typename T>", lines[3], "template", TokenKind::Keyword));

    // CUDA qualifiers.
    const std::string_view l4 = "__global__ __launch_bounds__(256) __forceinline__ __noinline__";
    QVERIFY(hasToken(l4, lines[4], "__global__", TokenKind::Keyword));
    QVERIFY(hasToken(l4, lines[4], "__launch_bounds__", TokenKind::Keyword));
    QVERIFY(hasToken(l4, lines[4], "__forceinline__", TokenKind::Keyword));
    QVERIFY(hasToken(l4, lines[4], "__noinline__", TokenKind::Keyword));

    const std::string_view l5 = "void saxpy(const __grid_constant__ int n, T* __restrict__ y) {";
    QVERIFY(hasToken(l5, lines[5], "__grid_constant__", TokenKind::Keyword));
    QVERIFY(hasToken(l5, lines[5], "__restrict__", TokenKind::Keyword));

    QVERIFY(hasToken("  __shared__ float tile[32];", lines[6], "__shared__", TokenKind::Keyword));

    const std::string_view l7 =
        "  __device__ __host__ __constant__ __managed__ __inline_hint__ __tile__ __tile_global__";
    QVERIFY(hasToken(l7, lines[7], "__device__", TokenKind::Keyword));
    QVERIFY(hasToken(l7, lines[7], "__host__", TokenKind::Keyword));
    QVERIFY(hasToken(l7, lines[7], "__constant__", TokenKind::Keyword));
    QVERIFY(hasToken(l7, lines[7], "__managed__", TokenKind::Keyword));
    QVERIFY(hasToken(l7, lines[7], "__inline_hint__", TokenKind::Keyword));
    QVERIFY(hasToken(l7, lines[7], "__tile__", TokenKind::Keyword));
    QVERIFY(hasToken(l7, lines[7], "__tile_global__", TokenKind::Keyword));

    // Built-in coordinate variables, sync calls, __CUDA_ARCH__, dim3, <<< / >>>.
    const std::string_view l8 =
        "  constexpr int idx = blockIdx.x * blockDim.x + threadIdx.x + gridDim.x + warpSize;";
    QVERIFY(hasToken(l8, lines[8], "constexpr", TokenKind::Keyword));
    QVERIFY(hasToken(l8, lines[8], "blockIdx", TokenKind::Register));
    QVERIFY(hasToken(l8, lines[8], "blockDim", TokenKind::Register));
    QVERIFY(hasToken(l8, lines[8], "threadIdx", TokenKind::Register));
    QVERIFY(hasToken(l8, lines[8], "gridDim", TokenKind::Register));
    QVERIFY(hasToken(l8, lines[8], "warpSize", TokenKind::Register));

    QVERIFY(hasToken("  __syncthreads();", lines[9], "__syncthreads", TokenKind::Function));
    QVERIFY(hasToken("  __threadfence_system();", lines[10], "__threadfence_system",
                     TokenKind::Function));
    const std::string_view l11 =
        "  if (idx < __CUDA_ARCH__) { for (int i = 0; i < n; ++i) return; }";
    QVERIFY(hasToken(l11, lines[11], "__CUDA_ARCH__", TokenKind::Preprocessor));
    QVERIFY(hasToken(l11, lines[11], "for", TokenKind::Keyword));
    QVERIFY(hasToken(l11, lines[11], "return", TokenKind::Keyword));

    const std::string_view l13 =
        "void launch() { dim3 grid(4), block(256); saxpy<<<grid, block, 0, stream>>>(10, ptr); }";
    QVERIFY(hasToken(l13, lines[13], "dim3", TokenKind::Type));
    QVERIFY(hasToken(l13, lines[13], "<<<", TokenKind::Preprocessor));
    QVERIFY(hasToken(l13, lines[13], ">>>", TokenKind::Preprocessor));
  }

  void testHipOverlayAndBoundaryFalsePositiveGuards() {
    const std::string hip =
        "__global__ void vec_add(float* a) {\n"
        "  // __global__ comment\n"
        "  const char* s = \"__shared__\";\n"
        "  int foo_threadIdx_bar = (x << 2) + (y >> 1);\n"
        "  std::vector<std::vector<std::pair<int, int>>> nested;\n"
        "  hipLaunchKernelGGL(HIP_KERNEL_NAME(vec_add), dim3(1), dim3(64), 0, 0, a);\n"
        "}\n";

    std::vector<std::vector<HighlightSpan>> lines;
    detail::lex_snippet_for_language(hip, EditorLanguage::Hip, lines);
    QCOMPARE(lines.size(), size_t{8});

    QVERIFY(hasToken("__global__ void vec_add(float* a) {", lines[0], "__global__",
                     TokenKind::Keyword));
    // Comment, string, and substring guards.
    QVERIFY(hasToken("  // __global__ comment", lines[1], "// __global__ comment",
                     TokenKind::Comment));
    QVERIFY(!hasToken("  // __global__ comment", lines[1], "__global__", TokenKind::Keyword));
    QVERIFY(hasToken("  const char* s = \"__shared__\";", lines[2], "\"__shared__\"",
                     TokenKind::String));
    QVERIFY(!hasToken("  const char* s = \"__shared__\";", lines[2], "__shared__",
                      TokenKind::Keyword));

    const std::string_view l3 = "  int foo_threadIdx_bar = (x << 2) + (y >> 1);";
    QVERIFY(!hasToken(l3, lines[3], "threadIdx", TokenKind::Register));
    QVERIFY(!hasToken(l3, lines[3], "<<", TokenKind::Preprocessor));
    QVERIFY(!hasToken(l3, lines[3], ">>", TokenKind::Preprocessor));

    // Nested C++ templates `>>>` without preceding `<<<` MUST NOT highlight as launch delimiter!
    const std::string_view l4 = "  std::vector<std::vector<std::pair<int, int>>> nested;";
    QVERIFY(!hasToken(l4, lines[4], ">>>", TokenKind::Preprocessor));

    // HIP launch macro & kernel name macro.
    const std::string_view l5 =
        "  hipLaunchKernelGGL(HIP_KERNEL_NAME(vec_add), dim3(1), dim3(64), 0, 0, a);";
    QVERIFY(hasToken(l5, lines[5], "hipLaunchKernelGGL", TokenKind::Function));
    QVERIFY(hasToken(l5, lines[5], "HIP_KERNEL_NAME", TokenKind::Preprocessor));
    QVERIFY(hasToken(l5, lines[5], "dim3", TokenKind::Type));
  }

  void testLongLineLinearSafety() {
    std::string huge = "kernel";
    for (int i = 0; i < 6500; ++i) huge.append("<<<");
    huge.append("g, b>>>();");
    QVERIFY(huge.size() >= 19500u);

    QElapsedTimer timer;
    timer.start();
    std::vector<std::vector<HighlightSpan>> lines;
    detail::lex_snippet_for_language(huge, EditorLanguage::Cuda, lines);
    QCOMPARE(lines.size(), size_t{1});
    QVERIFY(!lines[0].empty());
    QVERIFY2(timer.elapsed() < 2000,
             qPrintable(QStringLiteral("CUDA lexer took too long: %1 ms").arg(timer.elapsed())));
  }

  void testCommentToggleFiltersAndPrompt710GatingIntact() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    const QByteArray prevCfgDir = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    const bool hadPrevCfgDir = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    const auto restoreCfgDir = qScopeGuard([&]() {
      if (hadPrevCfgDir) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfgDir);
      else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    });

    // Inject empty GPU SDK probe to verify Prompt 710 gating stays intact while highlighting works.
    GpuSdkProbeOptions emptyOpts;
    emptyOpts.envLookup = [](const QString&) { return QString(); };
    emptyOpts.findExecutable = [](const QString&) { return QString(); };
    emptyOpts.cudaCandidateDirs = QStringList{};
    emptyOpts.hipCandidateDirs = QStringList{};
    GpuSdkDetector::setProbeOptionsForTesting(emptyOpts);
    const auto restoreProbe = qScopeGuard([]() {
      GpuSdkDetector::setProbeOptionsForTesting(std::nullopt);
      GpuSdkDetector::invalidateCache();
      GpuSdkDetector::resetSkipLogDedupeForTesting();
    });

    for (const QString& name :
         {QStringLiteral("vec_add.cu"), QStringLiteral("vec_add.cuh"), QStringLiteral("vec_add.hip")}) {
      const QString fullPath = wsDir.filePath(name);
      QVERIFY(writeTextFile(fullPath, "__global__ void k() {}\n"));

      // Prompt 710: clangd still gated off without SDK/config.
      QCOMPARE(ClangdLspClient::languageIdForFile(fullPath, wsDir.path()), QString());

      // SourceCodeView highlights and supports `//` line comment toggle cleanly.
      SourceCodeView view;
      view.setCurrentFile(fullPath);
      view.setPlainText(QStringLiteral("__global__ void k() {}\n"));
      view.goToLine(1);
      view.toggleLineComment();
      QCOMPARE(view.toPlainText(), QStringLiteral("// __global__ void k() {}\n"));
      view.toggleLineComment();
      QCOMPARE(view.toPlainText(), QStringLiteral("__global__ void k() {}\n"));
    }

    // Open-file filter & SearchEverywhereEngine both cover .cu, .cuh, .hip.
    const QString openFilter = SourceFileDialogFilters::buildOpenSourceFileFilter();
    QVERIFY(openFilter.contains(QStringLiteral("*.cu")));
    QVERIFY(openFilter.contains(QStringLiteral("*.cuh")));
    QVERIFY(openFilter.contains(QStringLiteral("*.hip")));
    const QStringList scanned = SearchEverywhereEngine::scanWorkspaceFiles(wsDir.path());
    QVERIFY(scanned.contains(QStringLiteral("vec_add.cu")));
    QVERIFY(scanned.contains(QStringLiteral("vec_add.cuh")));
    QVERIFY(scanned.contains(QStringLiteral("vec_add.hip")));
  }
};

QTEST_MAIN(TestCudaHipSyntaxHighlighting)
#include "test_cuda_hip_syntax_highlighting.moc"
