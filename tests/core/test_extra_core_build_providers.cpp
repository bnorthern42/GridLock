/**
 * @file test_extra_core_build_providers.cpp
 * @brief Red-Green TDD unit tests for GridLock's Top 5 build providers:
 *        Xmake, FPM, Ninja, Spack, and opt-in trust-gated GenericScriptBuildProvider.
 */

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/lsp/ClangdLspClient.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/process/MockProcessRunner.hpp"
#include "core/project/BuildProfileManager.hpp"
#include "core/project/providers/BuildSystemRegistry.hpp"
#include "core/project/providers/EcosystemBuildProviders.hpp"
#include "core/project/providers/GenericScriptBuildProvider.hpp"
#include "core/project/providers/IBuildSystemProvider.hpp"

using gridlock::core::BuildCommandSpec;
using gridlock::core::BuildContext;
using gridlock::core::BuildDetectionMatch;
using gridlock::core::BuildProfile;
using gridlock::core::BuildProfileManager;
using gridlock::core::BuildSystemRegistry;
using gridlock::core::BuildToolKind;
using gridlock::core::ConfigManager;
using gridlock::core::GenericBuildConfig;
using gridlock::core::GenericScriptBuildProvider;
using gridlock::core::NinjaBuildProvider;
using gridlock::core::ProjectFileSnapshot;
using gridlock::core::ToolProbeResult;
using gridlock::core::XmakeBuildProvider;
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

void assertShellFree(const QVector<BuildCommandSpec>& steps) {
  QVERIFY(!steps.isEmpty());
  for (const auto& s : steps) {
    QVERIFY2(!s.program.isEmpty(), "Expected non-empty program");
    QVERIFY2(s.program != QLatin1String("/bin/sh") && s.program != QLatin1String("sh") &&
                 s.program != QLatin1String("/bin/bash") && s.program != QLatin1String("bash"),
             qPrintable(QStringLiteral("Unexpected shell wrapper: %1 %2")
                            .arg(s.program, s.arguments.join(QLatin1Char(' ')))));
  }
}

}  // namespace

class TestExtraCoreBuildProviders : public QObject {
  Q_OBJECT

 private slots:
  void testDetectionTrustAndShellFreeForAllFiveProviders();
  void testFalsePositiveResistanceForBuildSh();
  void testPrecedenceAndCoexistenceRules();
  void testCommandSpecificsAndCompileCommandsDiscovery();
  void testGenericScriptValidationTrustAndTomlRoundTrip();
  void testIgnoredBuildDirsAndMissingToolProbes();
};

void TestExtraCoreBuildProviders::testDetectionTrustAndShellFreeForAllFiveProviders() {
  IsolatedConfigGuard cfg;
  QVERIFY(cfg.cfgTmp.isValid());
  QTemporaryDir tmp;
  QVERIFY(tmp.isValid());
  const QString root = tmp.path();

  const auto& reg = BuildSystemRegistry::instance();
  const QStringList ids = {QStringLiteral("xmake"), QStringLiteral("fpm"), QStringLiteral("ninja"),
                           QStringLiteral("spack"), QStringLiteral("generic_script")};
  for (const QString& id : ids) {
    const auto p = reg.providerById(id);
    QVERIFY2(p != nullptr, qPrintable(QStringLiteral("Missing provider: %1").arg(id)));
    QVERIFY2(p->requiresWorkspaceTrust(), qPrintable(QStringLiteral("Provider must require trust: %1").arg(id)));
  }

  // Create one workspace per provider.
  const QString xmakeDir = root + QStringLiteral("/ws_xmake");
  writeFile(xmakeDir + QStringLiteral("/xmake.lua"), "target(\"demo\")\n");
  const QString fpmDir = root + QStringLiteral("/ws_fpm");
  writeFile(fpmDir + QStringLiteral("/fpm.toml"), "name = \"demo\"\n");
  const QString ninjaDir = root + QStringLiteral("/ws_ninja");
  writeFile(ninjaDir + QStringLiteral("/build.ninja"), "rule cc\n  command = cc $in -o $out\n");
  const QString spackDir = root + QStringLiteral("/ws_spack");
  writeFile(spackDir + QStringLiteral("/spack.yaml"), "spack:\n  specs: []\n");
  const QString genericDir = root + QStringLiteral("/ws_generic");
  writeFile(genericDir + QStringLiteral("/.gridlock/workspace.toml"),
            "[build.generic]\n"
            "program = \"python3\"\n"
            "build_args = [\"scripts/build.py\", \"--debug\"]\n"
            "clean_args = [\"scripts/build.py\", \"--clean\"]\n");

  QCOMPARE(reg.detectBest(xmakeDir, xmakeDir).providerId, QStringLiteral("xmake"));
  QCOMPARE(reg.detectBest(fpmDir, fpmDir).providerId, QStringLiteral("fpm"));
  QCOMPARE(reg.detectBest(ninjaDir, ninjaDir).providerId, QStringLiteral("ninja"));
  QCOMPARE(reg.detectBest(spackDir, spackDir).providerId, QStringLiteral("spack"));
  QCOMPARE(reg.detectBest(genericDir, genericDir).providerId, QStringLiteral("generic_script"));

  // Untrusted workspace must refuse every provider cleanly.
  const QVector<QPair<QString, QString>> dirs = {
      {QStringLiteral("xmake"), xmakeDir},
      {QStringLiteral("fpm"), fpmDir},
      {QStringLiteral("ninja"), ninjaDir},
      {QStringLiteral("spack"), spackDir},
      {QStringLiteral("generic_script"), genericDir},
  };
  for (const auto& [id, dir] : dirs) {
    QString err;
    BuildContext ctx;
    ctx.targetPath = dir;
    ctx.workspaceRoot = dir;
    ctx.projectRoot = dir;
    ctx.errorOut = &err;
    const auto p = reg.providerById(id);
    QVERIFY2(p->buildSteps(ctx).isEmpty(), qPrintable(QStringLiteral("Untrusted build allowed for %1").arg(id)));
    QVERIFY2(p->cleanSteps(ctx).isEmpty(), qPrintable(QStringLiteral("Untrusted clean allowed for %1").arg(id)));
    QVERIFY2(!err.isEmpty(), qPrintable(QStringLiteral("Missing untrusted error for %1").arg(id)));
  }

  // Trusted workspace emits structured shell-free specs for all 5 providers.
  ConfigManager::instance().trustWorkspace(root);
  for (const auto& [id, dir] : dirs) {
    QString err;
    BuildContext ctx;
    ctx.targetPath = dir;
    ctx.workspaceRoot = dir;
    ctx.projectRoot = dir;
    ctx.errorOut = &err;
    const auto p = reg.providerById(id);
    const auto bSteps = p->buildSteps(ctx);
    assertShellFree(bSteps);
    QCOMPARE(bSteps.first().providerId, id);
    const auto cSteps = p->cleanSteps(ctx);
    assertShellFree(cSteps);
    QCOMPARE(cSteps.first().providerId, id);
  }
}

void TestExtraCoreBuildProviders::testFalsePositiveResistanceForBuildSh() {
  const auto& reg = BuildSystemRegistry::instance();
  const auto snap = ProjectFileSnapshot::fromVirtualFiles(
      QStringLiteral("/ws_shell"), QStringLiteral("build.sh"),
      {QStringLiteral("build.sh"), QStringLiteral("README.md")});
  const BuildDetectionMatch m = reg.detectBest(snap);
  QVERIFY(!m.matched || m.providerId != QLatin1String("generic_script"));
  const auto all = reg.detectAll(snap);
  for (const auto& entry : all) {
    QVERIFY(entry.providerId != QLatin1String("generic_script"));
  }
}

void TestExtraCoreBuildProviders::testPrecedenceAndCoexistenceRules() {
  const auto& reg = BuildSystemRegistry::instance();

  // Generator vs Ninja: meson/cmake/xmake beat same-dir build.ninja; standalone build.ninja -> ninja.
  {
    const auto snap = ProjectFileSnapshot::fromVirtualFiles(
        QStringLiteral("/ws"), QStringLiteral("main.cpp"),
        {QStringLiteral("meson.build"), QStringLiteral("build.ninja"), QStringLiteral("main.cpp")},
        {{QStringLiteral("meson.build"), QStringLiteral("project('demo', 'cpp')\n")}});
    QCOMPARE(reg.detectBest(snap).providerId, QStringLiteral("meson"));
  }
  {
    const auto snap = ProjectFileSnapshot::fromVirtualFiles(
        QStringLiteral("/ws"), QStringLiteral("main.cpp"),
        {QStringLiteral("CMakeLists.txt"), QStringLiteral("build.ninja"), QStringLiteral("main.cpp")});
    QCOMPARE(reg.detectBest(snap).providerId, QStringLiteral("cmake"));
  }
  {
    const auto snap = ProjectFileSnapshot::fromVirtualFiles(
        QStringLiteral("/ws"), QStringLiteral("main.cpp"),
        {QStringLiteral("xmake.lua"), QStringLiteral("build.ninja"), QStringLiteral("main.cpp")});
    QCOMPARE(reg.detectBest(snap).providerId, QStringLiteral("xmake"));
  }
  {
    const auto snap = ProjectFileSnapshot::fromVirtualFiles(
        QStringLiteral("/ws"), QStringLiteral("main.cpp"),
        {QStringLiteral("build.ninja"), QStringLiteral("main.cpp")});
    QCOMPARE(reg.detectBest(snap).providerId, QStringLiteral("ninja"));
  }

  // Spack coexistence overlay: CMakeLists.txt + spack.yaml -> detectBest() = cmake, detectAll() includes spack,
  // explicit "spack" override selects spack.
  {
    const auto snap = ProjectFileSnapshot::fromVirtualFiles(
        QStringLiteral("/ws_hpc"), QStringLiteral("src/solver.cpp"),
        {QStringLiteral("CMakeLists.txt"), QStringLiteral("spack.yaml"), QStringLiteral("src/solver.cpp")});
    const BuildDetectionMatch best = reg.detectBest(snap);
    QVERIFY(best.matched);
    QCOMPARE(best.providerId, QStringLiteral("cmake"));

    const QVector<BuildDetectionMatch> all = reg.detectAll(snap);
    QStringList matchedIds;
    for (const auto& entry : all) matchedIds.append(entry.providerId);
    QVERIFY2(matchedIds.contains(QStringLiteral("cmake")), qPrintable(matchedIds.join(QLatin1Char(','))));
    QVERIFY2(matchedIds.contains(QStringLiteral("spack")), qPrintable(matchedIds.join(QLatin1Char(','))));
    QVERIFY(matchedIds.indexOf(QStringLiteral("cmake")) < matchedIds.indexOf(QStringLiteral("spack")));

    const BuildDetectionMatch spackOv = reg.detectBest(snap, QStringLiteral("spack"));
    QVERIFY(spackOv.matched);
    QCOMPARE(spackOv.providerId, QStringLiteral("spack"));
  }

  // Regression guard: BUILD.bazel + Cargo.toml and ols.json + native rules still hold.
  {
    const auto bazelRust = ProjectFileSnapshot::fromVirtualFiles(
        QStringLiteral("/ws_br"), QStringLiteral("src/main.rs"),
        {QStringLiteral("BUILD.bazel"), QStringLiteral("Cargo.toml"), QStringLiteral("src/main.rs")});
    QCOMPARE(reg.detectBest(bazelRust).providerId, QStringLiteral("bazel"));

    const auto olsCmake = ProjectFileSnapshot::fromVirtualFiles(
        QStringLiteral("/ws_oc"), QStringLiteral("main.odin"),
        {QStringLiteral("CMakeLists.txt"), QStringLiteral("ols.json"), QStringLiteral("main.odin")});
    QCOMPARE(reg.detectBest(olsCmake).providerId, QStringLiteral("cmake"));
  }
}

void TestExtraCoreBuildProviders::testCommandSpecificsAndCompileCommandsDiscovery() {
  IsolatedConfigGuard cfg;
  QVERIFY(cfg.cfgTmp.isValid());
  QTemporaryDir tmp;
  QVERIFY(tmp.isValid());
  const QString root = tmp.path();
  ConfigManager::instance().trustWorkspace(root);

  const auto& reg = BuildSystemRegistry::instance();

  // 1. FPM: fpm build --profile release, fpm test, fpm clean --skip.
  {
    const QString dir = root + QStringLiteral("/fpm_app");
    writeFile(dir + QStringLiteral("/fpm.toml"), "name = \"solver\"\n");
    BuildContext ctx;
    ctx.workspaceRoot = dir;
    ctx.projectRoot = dir;
    ctx.profile = BuildProfile::Release;
    const auto p = reg.providerById(QStringLiteral("fpm"));
    const auto b = p->buildSteps(ctx);
    assertShellFree(b);
    QCOMPARE(b.first().program, QStringLiteral("fpm"));
    QCOMPARE(b.first().arguments, QStringList({QStringLiteral("build"), QStringLiteral("--profile"),
                                               QStringLiteral("release")}));
    const auto t = p->testSteps(ctx);
    assertShellFree(t);
    QCOMPARE(t.first().arguments.first(), QStringLiteral("test"));
    const auto c = p->cleanSteps(ctx);
    assertShellFree(c);
    QCOMPARE(c.first().arguments, QStringList({QStringLiteral("clean"), QStringLiteral("--skip")}));
  }

  // 2. Ninja: ninja [-C <dir>], ninja -t clean, ninja -t compdb.
  {
    const QString dir = root + QStringLiteral("/ninja_app");
    writeFile(dir + QStringLiteral("/build.ninja"), "default all\n");
    BuildContext ctx;
    ctx.workspaceRoot = dir;
    ctx.projectRoot = dir;
    const auto p = reg.providerById(QStringLiteral("ninja"));
    const auto c = p->cleanSteps(ctx);
    assertShellFree(c);
    QCOMPARE(c.first().program, QStringLiteral("ninja"));
    QCOMPARE(c.first().arguments, QStringList({QStringLiteral("-t"), QStringLiteral("clean")}));

    ctx.configuredBuildDir = QStringLiteral("out");
    const auto outBuild = p->buildSteps(ctx);
    assertShellFree(outBuild);
    QCOMPARE(outBuild.first().arguments.first(), QStringLiteral("-C"));
    QCOMPARE(outBuild.first().arguments.at(1), QDir::cleanPath(dir + QStringLiteral("/out")));

    const BuildCommandSpec compdb = NinjaBuildProvider::compdbStep(ctx);
    QCOMPARE(compdb.program, QStringLiteral("ninja"));
    QVERIFY(compdb.arguments.contains(QStringLiteral("-t")));
    QVERIFY(compdb.arguments.contains(QStringLiteral("compdb")));
  }

  // 3. Xmake: xmake f -m debug|release, xmake project -k compile_commands, .vscode & . compile_commands discovery.
  {
    const QString dir = root + QStringLiteral("/xmake_app");
    writeFile(dir + QStringLiteral("/xmake.lua"), "target(\"demo\")\n");
    writeFile(dir + QStringLiteral("/.vscode/compile_commands.json"), "[]\n");
    BuildContext ctx;
    ctx.workspaceRoot = dir;
    ctx.projectRoot = dir;
    ctx.profile = BuildProfile::Debug;
    const auto p = reg.providerById(QStringLiteral("xmake"));
    const auto cfgSteps = p->configureSteps(ctx);
    assertShellFree(cfgSteps);
    QVERIFY(cfgSteps.size() >= 2);
    QCOMPARE(cfgSteps.at(0).program, QStringLiteral("xmake"));
    QCOMPARE(cfgSteps.at(0).arguments,
             QStringList({QStringLiteral("f"), QStringLiteral("-m"), QStringLiteral("debug")}));
    QCOMPARE(cfgSteps.at(1).program, QStringLiteral("xmake"));
    QVERIFY(cfgSteps.at(1).arguments.contains(QStringLiteral("project")));
    QVERIFY(cfgSteps.at(1).arguments.contains(QStringLiteral("compile_commands")));

    const QStringList ccDirs = reg.allCompileCommandsDirs();
    QVERIFY(ccDirs.contains(QStringLiteral(".vscode")));
    QCOMPARE(ccDirs.last(), QStringLiteral("."));
    const QString discovered = gridlock::core::ClangdLspClient::discoverCompileCommandsDir(dir);
    QCOMPARE(QFileInfo(discovered).canonicalFilePath(),
             QFileInfo(dir + QStringLiteral("/.vscode")).canonicalFilePath());
  }

  // 4. Spack: spack -e <envDir> concretize / install / test run.
  {
    const QString dir = root + QStringLiteral("/spack_env");
    writeFile(dir + QStringLiteral("/spack.yaml"), "spack:\n  specs: []\n");
    BuildContext ctx;
    ctx.workspaceRoot = dir;
    ctx.projectRoot = dir;
    const auto p = reg.providerById(QStringLiteral("spack"));
    const auto cfgSteps = p->configureSteps(ctx);
    assertShellFree(cfgSteps);
    QCOMPARE(cfgSteps.first().arguments, QStringList({QStringLiteral("-e"), dir, QStringLiteral("concretize")}));
    const auto bSteps = p->buildSteps(ctx);
    assertShellFree(bSteps);
    QCOMPARE(bSteps.first().arguments, QStringList({QStringLiteral("-e"), dir, QStringLiteral("install")}));
    const auto tSteps = p->testSteps(ctx);
    assertShellFree(tSteps);
    QCOMPARE(tSteps.first().arguments,
             QStringList({QStringLiteral("-e"), dir, QStringLiteral("test"), QStringLiteral("run")}));
  }
}

void TestExtraCoreBuildProviders::testGenericScriptValidationTrustAndTomlRoundTrip() {
  IsolatedConfigGuard cfg;
  QVERIFY(cfg.cfgTmp.isValid());
  QTemporaryDir tmp;
  QVERIFY(tmp.isValid());
  const QString root = tmp.path();
  const QString ws = root + QStringLiteral("/generic_ws");
  QDir().mkpath(ws + QStringLiteral("/sub"));

  const auto& reg = BuildSystemRegistry::instance();
  const auto p = reg.providerById(QStringLiteral("generic_script"));
  QVERIFY(p != nullptr);

  // 1. Save & reload [build.generic] + preserve across ConfigManager::saveProjectSettings().
  GenericBuildConfig initial;
  initial.present = true;
  initial.program = QStringLiteral("cmake");
  initial.configureArgs = {QStringLiteral("-S"), QStringLiteral("."), QStringLiteral("-B"), QStringLiteral("out")};
  initial.buildArgs = {QStringLiteral("--build"), QStringLiteral("out"), QStringLiteral("-j4")};
  initial.testArgs = {QStringLiteral("--test"), QStringLiteral("out")};
  initial.cleanArgs = {QStringLiteral("--build"), QStringLiteral("out"), QStringLiteral("--target"),
                       QStringLiteral("clean")};
  initial.outputDirs = {QStringLiteral("out/bin")};
  initial.workingDir = QStringLiteral("sub");
  QString saveErr;
  QVERIFY2(GenericScriptBuildProvider::saveConfig(ws, initial, &saveErr), qPrintable(saveErr));

  ConfigManager::instance().setWorkspace(ws);
  auto ps = ConfigManager::instance().loadProjectSettings();
  ps.watchExpressions.push_back("iter_count");
  ConfigManager::instance().saveProjectSettings(ps);

  QString loadErr;
  const GenericBuildConfig reloaded = GenericScriptBuildProvider::loadConfig(ws, &loadErr);
  QVERIFY2(reloaded.present, qPrintable(loadErr));
  QCOMPARE(reloaded.program, initial.program);
  QCOMPARE(reloaded.configureArgs, initial.configureArgs);
  QCOMPARE(reloaded.buildArgs, initial.buildArgs);
  QCOMPARE(reloaded.testArgs, initial.testArgs);
  QCOMPARE(reloaded.cleanArgs, initial.cleanArgs);
  QCOMPARE(reloaded.outputDirs, initial.outputDirs);
  QCOMPARE(reloaded.workingDir, initial.workingDir);

  // 2. Untrusted workspace must be refused immediately.
  {
    QString err;
    BuildContext ctx;
    ctx.workspaceRoot = ws;
    ctx.projectRoot = ws;
    ctx.errorOut = &err;
    QVERIFY(p->buildSteps(ctx).isEmpty());
    QVERIFY(!err.isEmpty());
  }

  // 3. Trusted valid config emits exact argv BuildCommandSpec.
  ConfigManager::instance().trustWorkspace(root);
  {
    QString err;
    BuildContext ctx;
    ctx.workspaceRoot = ws;
    ctx.projectRoot = ws;
    ctx.errorOut = &err;
    const auto steps = p->buildSteps(ctx);
    assertShellFree(steps);
    QCOMPARE(steps.first().program, QStringLiteral("cmake"));
    QCOMPARE(steps.first().arguments, initial.buildArgs);
    QCOMPARE(QFileInfo(steps.first().workingDirectory).canonicalFilePath(),
             QFileInfo(ws + QStringLiteral("/sub")).canonicalFilePath());

    const auto cfgSteps = p->configureSteps(ctx);
    assertShellFree(cfgSteps);
    QCOMPARE(cfgSteps.first().arguments, initial.configureArgs);

    const auto testSteps = p->testSteps(ctx);
    assertShellFree(testSteps);
    QCOMPARE(testSteps.first().arguments, initial.testArgs);

    const auto cleanSteps = p->cleanSteps(ctx);
    assertShellFree(cleanSteps);
    QCOMPARE(cleanSteps.first().arguments, initial.cleanArgs);
  }

  // 4. Reject empty program, newline/NUL bytes, and escaping working_dir/output_dirs (including symlink escape).
  {
    QString err;
    GenericBuildConfig badEmpty = initial;
    badEmpty.program = QStringLiteral("   ");
    QVERIFY(!GenericScriptBuildProvider::validateConfig(badEmpty, ws, nullptr, nullptr, &err));
    QVERIFY(!err.isEmpty());
  }
  {
    QString err;
    GenericBuildConfig badNewline = initial;
    badNewline.buildArgs = {QStringLiteral("--flag"), QStringLiteral("val\nrm -rf /")};
    QVERIFY(!GenericScriptBuildProvider::validateConfig(badNewline, ws, nullptr, nullptr, &err));
    QVERIFY(!err.isEmpty());
  }
  {
    QString err;
    GenericBuildConfig badNul = initial;
    badNul.program = QStringLiteral("tool") + QChar(0) + QStringLiteral("evil");
    QVERIFY(!GenericScriptBuildProvider::validateConfig(badNul, ws, nullptr, nullptr, &err));
    QVERIFY(!err.isEmpty());
  }
  {
    QString err;
    GenericBuildConfig badEscape = initial;
    badEscape.workingDir = QStringLiteral("../outside");
    QVERIFY(!GenericScriptBuildProvider::validateConfig(badEscape, ws, nullptr, nullptr, &err));
    QVERIFY(!err.isEmpty());
  }
  {
    QString err;
    GenericBuildConfig badOutEscape = initial;
    badOutEscape.outputDirs = {QStringLiteral("../../etc")};
    QVERIFY(!GenericScriptBuildProvider::validateConfig(badOutEscape, ws, nullptr, nullptr, &err));
    QVERIFY(!err.isEmpty());
  }
  {
    const QString outsideDir = root + QStringLiteral("/outside_real");
    QDir().mkpath(outsideDir);
    const QString linkPath = ws + QStringLiteral("/escape_link");
    QFile::remove(linkPath);
    if (QFile::link(outsideDir, linkPath)) {
      QString err;
      GenericBuildConfig badSymlink = initial;
      badSymlink.workingDir = QStringLiteral("escape_link");
      QVERIFY(!GenericScriptBuildProvider::validateConfig(badSymlink, ws, nullptr, nullptr, &err));
      QVERIFY(!err.isEmpty());
    }
  }
}

void TestExtraCoreBuildProviders::testIgnoredBuildDirsAndMissingToolProbes() {
  QTemporaryDir tmp;
  QVERIFY(tmp.isValid());
  const QString root = tmp.path();
  writeFile(root + QStringLiteral("/.gridlock/workspace.toml"),
            "[build.generic]\nprogram = \"my_custom_tool\"\nbuild_args = [\"all\"]\n");

  const auto& reg = BuildSystemRegistry::instance();
  const QStringList ignored = reg.allIgnoredBuildDirs();
  QVERIFY2(ignored.contains(QStringLiteral(".xmake")), qPrintable(ignored.join(QLatin1Char(','))));
  QVERIFY2(ignored.contains(QStringLiteral(".spack-env")), qPrintable(ignored.join(QLatin1Char(','))));
  QVERIFY2(!ignored.contains(QStringLiteral(".")), "allIgnoredBuildDirs() must never contain '.'");
  QVERIFY(!reg.isIgnoredBuildDirName(QStringLiteral(".")));

  MockProcessRunner mock;
  mock.setWorkspaceTrusted(root, true);
  mock.setHandler([](const ProcessRequest&) {
    ProcessResult r;
    r.started = false;
    r.exitCode = -1;
    r.errorString = QStringLiteral("FailedToStart: No such file or directory");
    return r;
  });

  BuildContext ctx;
  ctx.workspaceRoot = root;
  ctx.projectRoot = root;
  for (const QString& id : {QStringLiteral("xmake"), QStringLiteral("fpm"), QStringLiteral("ninja"),
                            QStringLiteral("spack"), QStringLiteral("generic_script")}) {
    const auto p = reg.providerById(id);
    QVERIFY(p != nullptr);
    ToolProbeResult res;
    bool called = false;
    p->probeToolsAsync(mock, ctx, [&](ToolProbeResult r) {
      res = std::move(r);
      called = true;
    });
    QVERIFY2(called, qPrintable(id));
    QVERIFY2(!res.available, qPrintable(id));
    QVERIFY2(!res.ok, qPrintable(id));
    QVERIFY2(!res.message.trimmed().isEmpty(), qPrintable(QStringLiteral("Empty missing-tool message for %1").arg(id)));
  }
}

QTEST_GUILESS_MAIN(TestExtraCoreBuildProviders)
#include "test_extra_core_build_providers.moc"
