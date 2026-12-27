/**
 * @file test_build_system_registry.cpp
 * @brief Red-Green TDD unit tests for `IBuildSystemProvider`, `BuildSystemRegistry`,
 *        all 9 built-in providers (including real `BazelBuildProvider` and distinct `AutotoolsBuildProvider`),
 *        precedence/conflict resolution, unified directory lists, structured argv steps,
 *        async `MockProcessRunner` tool probes, and Open/Closed synthetic provider extensibility.
 */

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/lsp/ClangdLspClient.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/process/MockProcessRunner.hpp"
#include "core/project/BuildProfileManager.hpp"
#include "core/project/ToolchainProjectDetector.hpp"
#include "core/project/providers/BuildSystemRegistry.hpp"
#include "core/project/providers/IBuildSystemProvider.hpp"
#include "core/project/providers/NativeBuildProviders.hpp"
#include "core/project/providers/CargoBuildProvider.hpp"
#include "core/project/providers/OdinBuildProvider.hpp"
#include "core/project/providers/ZigBuildProvider.hpp"

using gridlock::core::BuildCommandSpec;
using gridlock::core::BuildContext;
using gridlock::core::BuildDetectionMatch;
using gridlock::core::BuildProfile;
using gridlock::core::BuildProfileManager;
using gridlock::core::BuildSystemRegistry;
using gridlock::core::BuildToolKind;
using gridlock::core::ConfigManager;
using gridlock::core::IBuildSystemProvider;
using gridlock::core::ProjectFileSnapshot;
using gridlock::core::ToolProbeResult;
using gridlock::core::process::MockProcessRunner;
using gridlock::core::process::ProcessRequest;
using gridlock::core::process::ProcessResult;

namespace {

void writeFile(const QString& path, const QByteArray& content) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  QVERIFY2(f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text), qPrintable(path));
  QCOMPARE(f.write(content), content.size());
}

struct IsolatedConfigGuard {
  QTemporaryDir cfgTmp;
  QByteArray prevEnv;
  bool hadEnv = false;

  IsolatedConfigGuard() {
    QStandardPaths::setTestModeEnabled(true);
    hadEnv = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    if (cfgTmp.isValid()) {
      qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
      ConfigManager::setConfigDirectoryOverride(cfgTmp.path());
      ConfigManager::instance().loadConfig();
    }
  }

  ~IsolatedConfigGuard() {
    ConfigManager::setConfigDirectoryOverride(QString());
    if (hadEnv) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
    else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    ConfigManager::instance().loadConfig();
  }
};

/// @brief Synthetic provider proving Open/Closed extensibility without editing core dispatchers.
class SyntheticJustProvider final : public IBuildSystemProvider {
 public:
  QString id() const override { return QStringLiteral("just"); }
  QString displayName() const override { return QStringLiteral("Just"); }
  BuildToolKind legacyToolKind() const override { return BuildToolKind::Custom; }
  int precedence() const override { return 55; }
  QStringList manifestMarkers() const override { return {QStringLiteral("Justfile"), QStringLiteral("justfile")}; }
  QStringList ignoredBuildDirs() const override { return {QStringLiteral(".just-cache")}; }
  QStringList outputBinaryDirs() const override { return {QStringLiteral("just-out")}; }

  BuildDetectionMatch detect(const QString& dir, const ProjectFileSnapshot& snapshot) const override {
    BuildDetectionMatch m;
    for (const QString& marker : manifestMarkers()) {
      if (snapshot.dirHasFile(dir, marker)) {
        m.matched = true;
        m.providerId = id();
        m.displayName = displayName();
        m.toolKind = legacyToolKind();
        m.projectRoot = snapshot.normalizePath(dir);
        m.manifestPath = QDir::cleanPath(m.projectRoot + QLatin1Char('/') + marker);
        m.precedence = precedence();
        return m;
      }
    }
    return m;
  }

  QVector<BuildCommandSpec> buildSteps(const BuildContext& ctx) const override {
    BuildCommandSpec s;
    s.buildSystem = BuildToolKind::Custom;
    s.providerId = id();
    s.program = QStringLiteral("just");
    s.arguments = {ctx.goalOrTarget.isEmpty() ? QStringLiteral("build") : ctx.goalOrTarget};
    s.workingDirectory = ctx.projectRoot;
    s.resolvedBuildDir = ctx.projectRoot;
    s.shellCommand = QStringLiteral("just %1").arg(s.arguments.first());
    return {s};
  }

  QVector<BuildCommandSpec> cleanSteps(const BuildContext& ctx) const override {
    BuildCommandSpec s;
    s.buildSystem = BuildToolKind::Custom;
    s.providerId = id();
    s.program = QStringLiteral("just");
    s.arguments = {QStringLiteral("clean")};
    s.workingDirectory = ctx.projectRoot;
    s.resolvedBuildDir = ctx.projectRoot;
    s.shellCommand = QStringLiteral("just clean");
    return {s};
  }
};

}  // namespace

class TestBuildSystemRegistry : public QObject {
  Q_OBJECT

 private slots:
  void testPrecedenceAndConflictMatrixVirtualAndDisk();
  void testUnifiedDirectoryLists();
  void testStructuredArgvStepsForAllProvidersAndTrustGates();
  void testAsyncToolProbesWithMockProcessRunner();
  void testOpenClosedSyntheticJustProvider();
  void testMigratedConsumersRootDetectionAndCompileCommands();
};

void TestBuildSystemRegistry::testPrecedenceAndConflictMatrixVirtualAndDisk() {
  const auto& reg = BuildSystemRegistry::instance();
  QVERIFY(reg.providers().size() >= 13);

  // 1. BUILD.bazel + Cargo.toml (rules_rust) -> detects Bazel, NEVER falls through to SingleFileMPI.
  {
    const auto snap = ProjectFileSnapshot::fromVirtualFiles(
        QStringLiteral("/ws"),
        QStringLiteral("src/main.rs"),
        {QStringLiteral("MODULE.bazel"), QStringLiteral("BUILD.bazel"),
         QStringLiteral("Cargo.toml"), QStringLiteral("src/main.rs")});
    const BuildDetectionMatch m = reg.detectBest(snap);
    QVERIFY(m.matched);
    QCOMPARE(m.providerId, QStringLiteral("bazel"));
    QCOMPARE(m.toolKind, BuildToolKind::Bazel);
    QCOMPARE(m.projectRoot, QStringLiteral("/ws"));
    QVERIFY(m.toolKind != BuildToolKind::SingleFileMPI);

    // Explicit Cargo override still works cleanly.
    const BuildDetectionMatch ov = reg.detectBest(snap, QStringLiteral("cargo"));
    QVERIFY(ov.matched);
    QCOMPARE(ov.providerId, QStringLiteral("cargo"));
    QCOMPARE(ov.toolKind, BuildToolKind::Cargo);
  }

  // 2. ols.json + same-dir CMakeLists.txt / meson.build / BUILD.bazel -> native wins (not ols.json).
  {
    const auto snapCmake = ProjectFileSnapshot::fromVirtualFiles(
        QStringLiteral("/ws"), QStringLiteral("main.odin"),
        {QStringLiteral("CMakeLists.txt"), QStringLiteral("ols.json"), QStringLiteral("main.odin")});
    QCOMPARE(reg.detectBest(snapCmake).providerId, QStringLiteral("cmake"));

    const auto snapMeson = ProjectFileSnapshot::fromVirtualFiles(
        QStringLiteral("/ws"), QStringLiteral("main.odin"),
        {QStringLiteral("meson.build"), QStringLiteral("ols.json"), QStringLiteral("main.odin")},
        {{QStringLiteral("meson.build"), QStringLiteral("project('demo', 'cpp')\n")}});
    QCOMPARE(reg.detectBest(snapMeson).providerId, QStringLiteral("meson"));

    const auto snapBazel = ProjectFileSnapshot::fromVirtualFiles(
        QStringLiteral("/ws"), QStringLiteral("main.odin"),
        {QStringLiteral("BUILD.bazel"), QStringLiteral("ols.json"), QStringLiteral("main.odin")});
    QCOMPARE(reg.detectBest(snapBazel).providerId, QStringLiteral("bazel"));
  }

  // 3. Nested Cargo subcrate sub/Cargo.toml inside root meson.build -> resolveNearestRoot returns sub (Cargo).
  {
    const auto snap = ProjectFileSnapshot::fromVirtualFiles(
        QStringLiteral("/repo"),
        QStringLiteral("sub/src/main.rs"),
        {QStringLiteral("meson.build"), QStringLiteral("sub/Cargo.toml"), QStringLiteral("sub/src/main.rs")},
        {{QStringLiteral("meson.build"), QStringLiteral("project('root_meson', 'cpp')\n")}});
    const BuildDetectionMatch m = reg.detectBest(snap);
    QVERIFY(m.matched);
    QCOMPARE(m.providerId, QStringLiteral("cargo"));
    QCOMPARE(m.toolKind, BuildToolKind::Cargo);
    QCOMPARE(m.projectRoot, QStringLiteral("/repo/sub"));
    QCOMPARE(reg.resolveNearestRoot(snap), QStringLiteral("/repo/sub"));
  }

  // 4. Nested Meson subdir (meson.build without project()) still resolves up to outer project() root.
  {
    const auto snap = ProjectFileSnapshot::fromVirtualFiles(
        QStringLiteral("/repo/sub"),
        QStringLiteral("/repo/sub/main.cpp"),
        {QStringLiteral("/repo/meson.build"), QStringLiteral("/repo/sub/meson.build"),
         QStringLiteral("/repo/sub/main.cpp")},
        {{QStringLiteral("/repo/meson.build"), QStringLiteral("project('root_meson', 'cpp')\n")},
         {QStringLiteral("/repo/sub/meson.build"), QStringLiteral("executable('app', 'main.cpp')\n")}});
    const BuildDetectionMatch m = reg.detectBest(snap);
    QVERIFY(m.matched);
    QCOMPARE(m.providerId, QStringLiteral("meson"));
    QCOMPARE(m.projectRoot, QStringLiteral("/repo"));
  }

  // 5. Autotools distinct from Make, and SingleFileMPI strictly refuses .rs/.zig/.odin.
  {
    const auto autoSnap = ProjectFileSnapshot::fromVirtualFiles(
        QStringLiteral("/auto"), QStringLiteral("/auto"),
        {QStringLiteral("configure.ac"), QStringLiteral("Makefile")});
    const BuildDetectionMatch autoMatch = reg.detectBest(autoSnap);
    QCOMPARE(autoMatch.providerId, QStringLiteral("autotools"));
    QCOMPARE(autoMatch.toolKind, BuildToolKind::Autotools);

    const auto makeSnap = ProjectFileSnapshot::fromVirtualFiles(
        QStringLiteral("/mk"), QStringLiteral("/mk"), {QStringLiteral("Makefile")});
    const BuildDetectionMatch makeMatch = reg.detectBest(makeSnap);
    QCOMPARE(makeMatch.providerId, QStringLiteral("make"));
    QCOMPARE(makeMatch.toolKind, BuildToolKind::Make);

    const auto singleProvider = reg.providerById(QStringLiteral("single_file_mpi"));
    QVERIFY(singleProvider != nullptr);
    for (const QString& badFile : {QStringLiteral("app.rs"), QStringLiteral("app.zig"), QStringLiteral("app.odin")}) {
      const auto s = ProjectFileSnapshot::fromVirtualFiles(QStringLiteral("/solo"), badFile, {badFile});
      QVERIFY2(!singleProvider->detect(QStringLiteral("/solo"), s).matched, qPrintable(badFile));
    }
    const auto cppSnap = ProjectFileSnapshot::fromVirtualFiles(
        QStringLiteral("/solo"), QStringLiteral("app.cpp"), {QStringLiteral("app.cpp")});
    QVERIFY(singleProvider->detect(QStringLiteral("/solo"), cppSnap).matched);
  }
}

void TestBuildSystemRegistry::testUnifiedDirectoryLists() {
  const auto& reg = BuildSystemRegistry::instance();

  const QStringList outDirs = reg.allOutputBinaryDirs();
  QVERIFY2(outDirs.contains(QStringLiteral("target/debug")), qPrintable(outDirs.join(QLatin1Char(','))));
  QVERIFY2(outDirs.contains(QStringLiteral("target/release")), qPrintable(outDirs.join(QLatin1Char(','))));
  QVERIFY2(outDirs.contains(QStringLiteral("zig-out/bin")), qPrintable(outDirs.join(QLatin1Char(','))));
  QVERIFY2(outDirs.contains(QStringLiteral("bazel-bin")), qPrintable(outDirs.join(QLatin1Char(','))));
  QVERIFY2(outDirs.contains(QStringLiteral("build-autotools")), qPrintable(outDirs.join(QLatin1Char(','))));

  const QStringList ccDirs = reg.allCompileCommandsDirs(QStringLiteral("custom_out_dir"));
  QVERIFY(!ccDirs.isEmpty());
  QCOMPARE(ccDirs.first(), QStringLiteral("custom_out_dir"));
  QVERIFY2(ccDirs.contains(QStringLiteral("build-autotools")), qPrintable(ccDirs.join(QLatin1Char(','))));
  QVERIFY2(ccDirs.contains(QStringLiteral("builddir")), qPrintable(ccDirs.join(QLatin1Char(','))));
  QVERIFY2(ccDirs.contains(QStringLiteral("build")), qPrintable(ccDirs.join(QLatin1Char(','))));
  QCOMPARE(ccDirs.last(), QStringLiteral("."));

  QVERIFY(reg.isIgnoredBuildDirName(QStringLiteral("builddir")));
  QVERIFY(reg.isIgnoredBuildDirName(QStringLiteral("target")));
  QVERIFY(reg.isIgnoredBuildDirName(QStringLiteral("zig-out")));
  QVERIFY(reg.isIgnoredBuildDirName(QStringLiteral("bazel-bin")));
  QVERIFY(reg.isIgnoredBuildDirName(QStringLiteral("bazel-myproj")));
  QVERIFY(reg.isIgnoredBuildDirName(QStringLiteral("build-autotools")));
  QVERIFY(!reg.isIgnoredBuildDirName(QStringLiteral("src")));
}

void TestBuildSystemRegistry::testStructuredArgvStepsForAllProvidersAndTrustGates() {
  IsolatedConfigGuard cfg;
  QVERIFY(cfg.cfgTmp.isValid());
  QTemporaryDir tmp;
  QVERIFY(tmp.isValid());
  const QString root = tmp.path();

  const auto& reg = BuildSystemRegistry::instance();

  auto assertNoShell = [](const QVector<BuildCommandSpec>& steps) {
    QVERIFY(!steps.isEmpty());
    for (const auto& s : steps) {
      QVERIFY2(s.program != QLatin1String("/bin/sh") && s.program != QLatin1String("sh"),
               qPrintable(QStringLiteral("Unexpected shell wrapper: %1 %2").arg(s.program, s.arguments.join(QLatin1Char(' ')))));
      QVERIFY2(!s.program.isEmpty() || !s.fileToRemove.isEmpty(), "Step must have program or fileToRemove");
    }
  };

  // Untrusted Bazel must be refused before emitting any steps.
  const QString bazelDir = root + QStringLiteral("/bazel_ws");
  writeFile(bazelDir + QStringLiteral("/MODULE.bazel"), "module(name = \"demo\")\n");
  writeFile(bazelDir + QStringLiteral("/BUILD.bazel"), "cc_binary(name = \"app\", srcs = [\"main.cc\"])\n");
  {
    QString err;
    BuildContext ctx;
    ctx.targetPath = bazelDir;
    ctx.workspaceRoot = bazelDir;
    ctx.projectRoot = bazelDir;
    ctx.errorOut = &err;
    const auto p = reg.providerById(QStringLiteral("bazel"));
    QVERIFY(p != nullptr);
    QVERIFY(p->buildSteps(ctx).isEmpty());
    QVERIFY(p->testSteps(ctx).isEmpty());
    QVERIFY(p->cleanSteps(ctx).isEmpty());
    QVERIFY(!err.isEmpty());
  }

  // Trust workspace root for structured step verification across all 9 providers.
  ConfigManager::instance().trustWorkspace(root);

  // 1. Bazel
  {
    BuildContext ctx;
    ctx.targetPath = bazelDir;
    ctx.workspaceRoot = bazelDir;
    ctx.projectRoot = bazelDir;
    ctx.profile = BuildProfile::Release;
    const auto p = reg.providerById(QStringLiteral("bazel"));
    const auto build = p->buildSteps(ctx);
    assertNoShell(build);
    QVERIFY(build.first().arguments.contains(QStringLiteral("build")));
    QVERIFY(build.first().arguments.contains(QStringLiteral("opt")));
    QVERIFY(build.first().arguments.contains(QStringLiteral("//...")));
    const auto test = p->testSteps(ctx);
    assertNoShell(test);
    QVERIFY(test.first().arguments.contains(QStringLiteral("test")));
    const auto clean = p->cleanSteps(ctx);
    assertNoShell(clean);
    QVERIFY(clean.first().arguments.contains(QStringLiteral("clean")));
  }

  // 2. CMake (verifying -DCMAKE_EXPORT_COMPILE_COMMANDS=ON)
  const QString cmakeDir = root + QStringLiteral("/cmake_ws");
  writeFile(cmakeDir + QStringLiteral("/CMakeLists.txt"), "cmake_minimum_required(VERSION 3.20)\nproject(demo)\n");
  {
    BuildContext ctx;
    ctx.targetPath = cmakeDir;
    ctx.workspaceRoot = cmakeDir;
    ctx.projectRoot = cmakeDir;
    ctx.configuredBuildDir = QStringLiteral("out_cmake");
    ctx.profile = BuildProfile::Debug;
    const auto p = reg.providerById(QStringLiteral("cmake"));
    const auto cfgSteps = p->configureSteps(ctx);
    assertNoShell(cfgSteps);
    QCOMPARE(cfgSteps.first().program, QStringLiteral("cmake"));
    QVERIFY2(cfgSteps.first().arguments.contains(QStringLiteral("-DCMAKE_EXPORT_COMPILE_COMMANDS=ON")),
             qPrintable(cfgSteps.first().arguments.join(QLatin1Char(' '))));
    const auto build = p->buildSteps(ctx);
    QCOMPARE(build.size(), 2);
    assertNoShell(build);
  }

  // 3. Meson
  const QString mesonDir = root + QStringLiteral("/meson_ws");
  writeFile(mesonDir + QStringLiteral("/meson.build"), "project('demo', 'cpp')\n");
  {
    BuildContext ctx;
    ctx.targetPath = mesonDir;
    ctx.workspaceRoot = mesonDir;
    ctx.projectRoot = mesonDir;
    const auto p = reg.providerById(QStringLiteral("meson"));
    const auto build = p->buildSteps(ctx);
    QCOMPARE(build.size(), 2);
    assertNoShell(build);
    QCOMPARE(build[0].program, QStringLiteral("meson"));
    QCOMPARE(build[1].program, QStringLiteral("ninja"));
  }

  // 4. Autotools & 5. Make
  const QString autoDir = root + QStringLiteral("/auto_ws");
  writeFile(autoDir + QStringLiteral("/configure.ac"), "AC_INIT([demo],[1.0])\nAC_OUTPUT\n");
  writeFile(autoDir + QStringLiteral("/configure"), "#!/bin/sh\nexit 0\n");
  writeFile(autoDir + QStringLiteral("/Makefile"), "all:\n\t@true\n");
  {
    BuildContext ctx;
    ctx.targetPath = autoDir;
    ctx.workspaceRoot = autoDir;
    ctx.projectRoot = autoDir;
    const auto ap = reg.providerById(QStringLiteral("autotools"));
    const auto ab = ap->buildSteps(ctx);
    assertNoShell(ab);
    QCOMPARE(ab.first().buildSystem, BuildToolKind::Autotools);
    QCOMPARE(ab.first().providerId, QStringLiteral("autotools"));

    const auto mp = reg.providerById(QStringLiteral("make"));
    const auto mb = mp->buildSteps(ctx);
    assertNoShell(mb);
    QCOMPARE(mb.first().buildSystem, BuildToolKind::Make);
    QCOMPARE(mb.first().providerId, QStringLiteral("make"));
  }

  // 6. Cargo, 7. Odin, 8. Zig
  const QString cargoDir = root + QStringLiteral("/cargo_ws");
  writeFile(cargoDir + QStringLiteral("/Cargo.toml"), "[package]\nname = \"app\"\nversion = \"0.1.0\"\n");
  writeFile(cargoDir + QStringLiteral("/src/main.rs"), "fn main() {}\n");
  {
    BuildContext ctx;
    ctx.targetPath = cargoDir + QStringLiteral("/src/main.rs");
    ctx.workspaceRoot = cargoDir;
    ctx.projectRoot = cargoDir;
    assertNoShell(reg.providerById(QStringLiteral("cargo"))->buildSteps(ctx));
  }

  const QString odinDir = root + QStringLiteral("/odin_ws");
  writeFile(odinDir + QStringLiteral("/ols.json"), "{}\n");
  writeFile(odinDir + QStringLiteral("/main.odin"), "package main\nmain :: proc() {}\n");
  {
    BuildContext ctx;
    ctx.targetPath = odinDir + QStringLiteral("/main.odin");
    ctx.workspaceRoot = odinDir;
    ctx.projectRoot = odinDir;
    assertNoShell(reg.providerById(QStringLiteral("odin"))->buildSteps(ctx));
  }

  const QString zigDir = root + QStringLiteral("/zig_ws");
  writeFile(zigDir + QStringLiteral("/build.zig"), "const std = @import(\"std\");\n");
  writeFile(zigDir + QStringLiteral("/build.zig.zon"),
            ".{ .name = .demo, .version = \"0.1.0\", .minimum_zig_version = \"0.14.0\" }\n");
  {
    BuildContext ctx;
    ctx.targetPath = zigDir;
    ctx.workspaceRoot = zigDir;
    ctx.projectRoot = zigDir;
    assertNoShell(reg.providerById(QStringLiteral("zig"))->buildSteps(ctx));
  }

  // 9. SingleFileMPI refuses .rs and accepts .cpp
  {
    QString err;
    BuildContext rsCtx;
    rsCtx.targetPath = cargoDir + QStringLiteral("/src/main.rs");
    rsCtx.workspaceRoot = cargoDir;
    rsCtx.projectRoot = cargoDir;
    rsCtx.errorOut = &err;
    QVERIFY(reg.providerById(QStringLiteral("single_file_mpi"))->buildSteps(rsCtx).isEmpty());
    QVERIFY(err.contains(QStringLiteral("refuses"), Qt::CaseInsensitive));

    const QString cppFile = root + QStringLiteral("/solo/main.cpp");
    writeFile(cppFile, "int main() { return 0; }\n");
    BuildContext cppCtx;
    cppCtx.targetPath = cppFile;
    cppCtx.workspaceRoot = root + QStringLiteral("/solo");
    cppCtx.projectRoot = root + QStringLiteral("/solo");
    assertNoShell(reg.providerById(QStringLiteral("single_file_mpi"))->buildSteps(cppCtx));
  }
}

void TestBuildSystemRegistry::testAsyncToolProbesWithMockProcessRunner() {
  QTemporaryDir tmp;
  QVERIFY(tmp.isValid());
  const QString root = tmp.path();
  writeFile(root + QStringLiteral("/build.zig.zon"),
            ".{ .name = .demo, .version = \"0.1.0\", .minimum_zig_version = \"0.15.0\" }\n");

  const auto& reg = BuildSystemRegistry::instance();
  MockProcessRunner mock;
  mock.setWorkspaceTrusted(root, true);

  // 1. Bazel absent -> clear actionable message, zero crash.
  {
    mock.setHandler([](const ProcessRequest&) {
      ProcessResult r;
      r.started = false;
      r.exitCode = -1;
      r.errorString = QStringLiteral("No such file or directory");
      return r;
    });
    BuildContext ctx;
    ctx.workspaceRoot = root;
    ctx.projectRoot = root;
    ToolProbeResult res;
    bool called = false;
    reg.providerById(QStringLiteral("bazel"))->probeToolsAsync(mock, ctx, [&](ToolProbeResult r) {
      res = std::move(r);
      called = true;
    });
    QVERIFY(called);
    QVERIFY(!res.available);
    QVERIFY(res.message.contains(QStringLiteral("Bazel"), Qt::CaseInsensitive));
  }

  // 2. Odin probe rejects non-compiler binary output.
  {
    mock.setHandler([](const ProcessRequest&) {
      ProcessResult r;
      r.started = true;
      r.exitStatus = QProcess::NormalExit;
      r.exitCode = 0;
      r.stdoutBytes = "ODIN Medical Imaging Simulator 2.0.5\n";
      return r;
    });
    BuildContext ctx;
    ctx.workspaceRoot = root;
    ctx.projectRoot = root;
    ToolProbeResult res;
    reg.providerById(QStringLiteral("odin"))->probeToolsAsync(mock, ctx, [&](ToolProbeResult r) { res = std::move(r); });
    QVERIFY(!res.available);
    QVERIFY(res.message.contains(QStringLiteral("Rejected"), Qt::CaseInsensitive));
  }

  // 3. Zig probe flags version drift against build.zig.zon minimum_zig_version.
  {
    mock.setHandler([](const ProcessRequest&) {
      ProcessResult r;
      r.started = true;
      r.exitStatus = QProcess::NormalExit;
      r.exitCode = 0;
      r.stdoutBytes = "0.14.0\n";
      return r;
    });
    BuildContext ctx;
    ctx.workspaceRoot = root;
    ctx.projectRoot = root;
    ToolProbeResult res;
    reg.providerById(QStringLiteral("zig"))->probeToolsAsync(mock, ctx, [&](ToolProbeResult r) { res = std::move(r); });
    QVERIFY(res.available);
    QVERIFY(res.versionWarning);
    QVERIFY(res.message.contains(QStringLiteral("0.15.0")));
  }
}

void TestBuildSystemRegistry::testOpenClosedSyntheticJustProvider() {
  auto& reg = BuildSystemRegistry::instance();
  QVERIFY(reg.providerById(QStringLiteral("just")) == nullptr);
  QVERIFY(reg.registerProvider(std::make_shared<SyntheticJustProvider>()));
  auto cleanup = qScopeGuard([&reg]() { (void)reg.unregisterProvider(QStringLiteral("just")); });

  QVERIFY(reg.providerById(QStringLiteral("just")) != nullptr);
  QVERIFY(reg.allIgnoredBuildDirs().contains(QStringLiteral(".just-cache")));
  QVERIFY(reg.allOutputBinaryDirs().contains(QStringLiteral("just-out")));
  QVERIFY(reg.isIgnoredBuildDirName(QStringLiteral(".just-cache")));

  const auto snap = ProjectFileSnapshot::fromVirtualFiles(
      QStringLiteral("/toy"), QStringLiteral("src/app.toy"),
      {QStringLiteral("Justfile"), QStringLiteral("src/app.toy")});
  const BuildDetectionMatch m = reg.detectBest(snap);
  QVERIFY(m.matched);
  QCOMPARE(m.providerId, QStringLiteral("just"));
  QCOMPARE(m.displayName, QStringLiteral("Just"));
  QCOMPARE(m.projectRoot, QStringLiteral("/toy"));

  BuildContext ctx;
  ctx.projectRoot = QStringLiteral("/toy");
  ctx.workspaceRoot = QStringLiteral("/toy");
  const auto steps = reg.providerById(m.providerId)->buildSteps(ctx);
  QCOMPARE(steps.size(), 1);
  QCOMPARE(steps.first().program, QStringLiteral("just"));
  QCOMPARE(steps.first().arguments, QStringList({QStringLiteral("build")}));

  QVERIFY(reg.unregisterProvider(QStringLiteral("just")));
  QVERIFY(reg.providerById(QStringLiteral("just")) == nullptr);
  QVERIFY(!reg.allIgnoredBuildDirs().contains(QStringLiteral(".just-cache")));
}

void TestBuildSystemRegistry::testMigratedConsumersRootDetectionAndCompileCommands() {
  IsolatedConfigGuard cfg;
  QVERIFY(cfg.cfgTmp.isValid());
  QTemporaryDir tmp;
  QVERIFY(tmp.isValid());
  const QString root = tmp.path();

  // 1. BuildProfileManager::detectBuildSystem on BUILD.bazel + Cargo.toml returns Bazel (never SingleFileMPI).
  const QString bazelRust = root + QStringLiteral("/bazel_rust");
  writeFile(bazelRust + QStringLiteral("/BUILD.bazel"), "# bazel\n");
  writeFile(bazelRust + QStringLiteral("/Cargo.toml"), "[package]\nname = \"r\"\nversion = \"0.1.0\"\n");
  writeFile(bazelRust + QStringLiteral("/src/main.rs"), "fn main() {}\n");
  QCOMPARE(BuildProfileManager::detectBuildSystem(bazelRust + QStringLiteral("/src/main.rs"), bazelRust),
           BuildToolKind::Bazel);

  // 2. BuildProfileManager::resolveProjectRoot on Cargo subcrate inside Meson repo returns subcrate root.
  const QString mesonWithCargo = root + QStringLiteral("/meson_with_cargo");
  writeFile(mesonWithCargo + QStringLiteral("/meson.build"), "project('outer', 'cpp')\n");
  writeFile(mesonWithCargo + QStringLiteral("/sub/Cargo.toml"), "[package]\nname = \"inner\"\nversion = \"0.1.0\"\n");
  writeFile(mesonWithCargo + QStringLiteral("/sub/src/main.rs"), "fn main() {}\n");
  const QString resolvedSub = BuildProfileManager::resolveProjectRoot(
      mesonWithCargo + QStringLiteral("/sub/src/main.rs"), mesonWithCargo);
  QCOMPARE(QFileInfo(resolvedSub).canonicalFilePath(),
           QFileInfo(mesonWithCargo + QStringLiteral("/sub")).canonicalFilePath());
  QCOMPARE(BuildProfileManager::detectBuildSystem(
               mesonWithCargo + QStringLiteral("/sub/src/main.rs"), mesonWithCargo),
           BuildToolKind::Cargo);

  // 3. ToolchainProjectDetector: ols.json MUST NOT override same-dir CMake/Meson/Bazel.
  const QString cmakeOdin = root + QStringLiteral("/cmake_odin");
  writeFile(cmakeOdin + QStringLiteral("/CMakeLists.txt"), "cmake_minimum_required(VERSION 3.20)\nproject(d)\n");
  writeFile(cmakeOdin + QStringLiteral("/ols.json"), "{}\n");
  writeFile(cmakeOdin + QStringLiteral("/main.odin"), "package main\nmain :: proc() {}\n");
  const auto polyOdin = gridlock::core::ToolchainProjectDetector::detectProject(
      cmakeOdin + QStringLiteral("/main.odin"), cmakeOdin);
  QCOMPARE(polyOdin.kind, gridlock::core::ToolchainBuildKind::None);
  QVERIFY(polyOdin.hasCompetingRootBuildSystem);
  QCOMPARE(polyOdin.competingBuildSystemName, QStringLiteral("CMake"));
  QCOMPARE(BuildProfileManager::detectBuildSystem(cmakeOdin + QStringLiteral("/main.odin"), cmakeOdin),
           BuildToolKind::CMake);

  // 4. ClangdLspClient::discoverCompileCommandsDir finds build-autotools/ and custom ps.buildDirectory.
  const QString autoWs = root + QStringLiteral("/auto_cc");
  writeFile(autoWs + QStringLiteral("/configure.ac"), "AC_INIT([demo],[1.0])\nAC_OUTPUT\n");
  writeFile(autoWs + QStringLiteral("/build-autotools/compile_commands.json"), "[]\n");
  const QString foundAutoCc = gridlock::core::ClangdLspClient::discoverCompileCommandsDir(autoWs);
  QCOMPARE(QFileInfo(foundAutoCc).canonicalFilePath(),
           QFileInfo(autoWs + QStringLiteral("/build-autotools")).canonicalFilePath());

  const QString customWs = root + QStringLiteral("/custom_cc");
  writeFile(customWs + QStringLiteral("/CMakeLists.txt"), "project(c)\n");
  writeFile(customWs + QStringLiteral("/out_custom_ninja/compile_commands.json"), "[]\n");
  ConfigManager::instance().setWorkspace(customWs);
  auto ps = ConfigManager::instance().loadProjectSettings();
  ps.buildDirectory = QStringLiteral("out_custom_ninja");
  ConfigManager::instance().saveProjectSettings(ps);
  const QString foundCustomCc = gridlock::core::ClangdLspClient::discoverCompileCommandsDir(customWs);
  QCOMPARE(QFileInfo(foundCustomCc).canonicalFilePath(),
           QFileInfo(customWs + QStringLiteral("/out_custom_ninja")).canonicalFilePath());
}

QTEST_GUILESS_MAIN(TestBuildSystemRegistry)
#include "test_build_system_registry.moc"
