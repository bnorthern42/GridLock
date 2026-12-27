/**
 * @file test_toolchain_builds.cpp
 * @brief Unit and conditional live smoke tests for Cargo/Rust, Odin, and Zig build system
 *        detection, static manifest parsing, JSON/output parsing, CompilerDiagnosticParser
 *        streaming, workspace trust gating, `.gridlock/settings.toml` persistence, and
 *        real toolchain compilation smoke tests when installed.
 */

#include "core/managers/ConfigManager.hpp"
#include "core/project/BuildProfileManager.hpp"
#include "core/project/ToolchainProjectDetector.hpp"
#include "core/project/ToolchainBuildRunner.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>

namespace {

using namespace gridlock::core;

void writeTextFile(const QString& path, const QByteArray& content) {
  QFileInfo fi(path);
  QDir().mkpath(fi.absolutePath());
  QFile f(path);
  QVERIFY2(f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text),
           qPrintable(QStringLiteral("Failed to write %1").arg(path)));
  QCOMPARE(f.write(content), content.size());
}

class TestToolchainBuilds : public QObject {
  Q_OBJECT

 private slots:
  void testDetectionPrecedenceAndPolyglotSubdirs();
  void testStaticManifestParsersZeroSubprocess();
  void testOutputJsonAndStreamingDiagnosticParsers();
  void testTrustGateSettingsPersistenceAndShadowDetection();
  void testLiveCargoAndRustcSmoke();
  void testLiveOdinSmoke();
  void testLiveZigSmoke();
};

void TestToolchainBuilds::testDetectionPrecedenceAndPolyglotSubdirs() {
  QTemporaryDir tmp;
  QVERIFY(tmp.isValid());
  const QString root = tmp.path();

  // 1. Cargo crate vs workspace + rust-toolchain.toml
  const QString rustCrate = root + QStringLiteral("/crate_app");
  writeTextFile(rustCrate + QStringLiteral("/Cargo.toml"),
                "[package]\nname = \"solver\"\nversion = \"0.2.0\"\n"
                "[[bin]]\nname = \"solver_cli\"\npath = \"src/main.rs\"\n");
  writeTextFile(rustCrate + QStringLiteral("/src/main.rs"), "fn main() {}\n");
  writeTextFile(rustCrate + QStringLiteral("/rust-toolchain.toml"),
                "[toolchain]\nchannel = \"nightly-2026-10-01\"\ntargets = [\"x86_64-unknown-linux-gnu\"]\n");
  const auto crateDet = ToolchainProjectDetector::detectProject(rustCrate + QStringLiteral("/src/main.rs"), rustCrate);
  QCOMPARE(crateDet.kind, ToolchainBuildKind::Cargo);
  QCOMPARE(crateDet.cargo.packageName, QStringLiteral("solver"));
  QCOMPARE(crateDet.cargo.rustToolchainChannel, QStringLiteral("nightly-2026-10-01"));
  QCOMPARE(BuildProfileManager::detectBuildSystem(rustCrate + QStringLiteral("/src/main.rs"), rustCrate),
           BuildToolKind::Cargo);

  // 2. Bazel rules_rust repo MUST NOT be hijacked by Cargo unless overridden explicitly.
  const QString bazelRust = root + QStringLiteral("/bazel_rules_rust");
  writeTextFile(bazelRust + QStringLiteral("/BUILD.bazel"), "# bazel root\n");
  writeTextFile(bazelRust + QStringLiteral("/Cargo.toml"), "[package]\nname = \"nested\"\nversion = \"0.1.0\"\n");
  const auto bazelDet = ToolchainProjectDetector::detectProject(bazelRust, bazelRust);
  QCOMPARE(bazelDet.kind, ToolchainBuildKind::None);
  QVERIFY(bazelDet.hasCompetingRootBuildSystem);
  QCOMPARE(bazelDet.competingBuildSystemName, QStringLiteral("Bazel"));
  QVERIFY(BuildProfileManager::detectBuildSystem(bazelRust, bazelRust) != BuildToolKind::Cargo);
  // Explicit override selects Cargo cleanly.
  const auto bazelOverrideDet =
      ToolchainProjectDetector::detectProject(bazelRust, bazelRust, QStringLiteral("cargo"));
  QCOMPARE(bazelOverrideDet.kind, ToolchainBuildKind::Cargo);

  // 3. Polyglot monorepo with rust/, odin/, zig/ subdirs.
  const QString mono = root + QStringLiteral("/monorepo");
  writeTextFile(mono + QStringLiteral("/rust/Cargo.toml"), "[workspace]\nmembers = [\"crates/a\"]\n");
  writeTextFile(mono + QStringLiteral("/odin/ols.json"), "{\"collections\":[{\"name\":\"shared\",\"path\":\"shared\"}]}\n");
  writeTextFile(mono + QStringLiteral("/odin/main.odin"), "package main\nmain :: proc() {}\n");
  writeTextFile(mono + QStringLiteral("/zig/build.zig"), "const std = @import(\"std\");\n");
  writeTextFile(mono + QStringLiteral("/zig/build.zig.zon"), ".{ .name = .demo, .minimum_zig_version = \"0.14.0\" }\n");

  const auto monoRust = ToolchainProjectDetector::detectProject(mono + QStringLiteral("/rust"), mono);
  QCOMPARE(monoRust.kind, ToolchainBuildKind::Cargo);
  QVERIFY(monoRust.cargo.isWorkspace);
  QCOMPARE(monoRust.subprojectDirs.size(), 3);

  const auto monoOdin = ToolchainProjectDetector::detectProject(mono + QStringLiteral("/odin/main.odin"), mono);
  QCOMPARE(monoOdin.kind, ToolchainBuildKind::Odin);
  QCOMPARE(monoOdin.odin.collections.size(), 1);
  QCOMPARE(BuildProfileManager::detectBuildSystem(mono + QStringLiteral("/odin/main.odin"), mono),
           BuildToolKind::Odin);

  const auto monoZig = ToolchainProjectDetector::detectProject(mono + QStringLiteral("/zig"), mono);
  QCOMPARE(monoZig.kind, ToolchainBuildKind::ZigBuild);
  QCOMPARE(monoZig.zig.name, QStringLiteral("demo"));
  QCOMPARE(BuildProfileManager::detectBuildSystem(mono + QStringLiteral("/zig"), mono), BuildToolKind::Zig);

  // 4. Standalone single-file fallbacks (.rs, .zig, .odin).
  const QString scratch = root + QStringLiteral("/scratch");
  writeTextFile(scratch + QStringLiteral("/hello.rs"), "fn main() {}\n");
  writeTextFile(scratch + QStringLiteral("/hello.zig"), "pub fn main() void {}\n");
  QCOMPARE(ToolchainProjectDetector::detectProject(scratch + QStringLiteral("/hello.rs"), scratch).kind,
           ToolchainBuildKind::RustStandalone);
  QCOMPARE(ToolchainProjectDetector::detectProject(scratch + QStringLiteral("/hello.zig"), scratch).kind,
           ToolchainBuildKind::ZigStandalone);
}

void TestToolchainBuilds::testStaticManifestParsersZeroSubprocess() {
  QTemporaryDir tmp;
  QVERIFY(tmp.isValid());
  const QString root = tmp.path();

  // 1. Cargo.toml ([package], [[bin]], [workspace].members, [features]) + rust-toolchain.toml
  const QString cargoPath = root + QStringLiteral("/Cargo.toml");
  writeTextFile(cargoPath,
                "[package]\n"
                "name = \"hpc_fluid\"\n"
                "version = \"1.4.2\"\n"
                "[workspace]\n"
                "members = [\"core\", \"mpi_driver\"]\n"
                "[[bin]]\n"
                "name = \"fluid_sim\"\n"
                "path = \"src/bin/sim.rs\"\n"
                "[features]\n"
                "default = [\"mpi\"]\n"
                "mpi = []\n"
                "cuda = []\n");
  writeTextFile(root + QStringLiteral("/rust-toolchain.toml"),
                "[toolchain]\n"
                "channel = \"1.84.0\"\n"
                "components = [\"rustfmt\", \"clippy\"]\n"
                "targets = [\"aarch64-unknown-linux-gnu\"]\n");
  const auto cargoInfo = ToolchainProjectDetector::parseCargoToml(cargoPath);
  QVERIFY(cargoInfo.parseOk);
  QVERIFY(cargoInfo.isWorkspace);
  QCOMPARE(cargoInfo.packageName, QStringLiteral("hpc_fluid"));
  QCOMPARE(cargoInfo.packageVersion, QStringLiteral("1.4.2"));
  QCOMPARE(cargoInfo.workspaceMembers, QStringList({QStringLiteral("core"), QStringLiteral("mpi_driver")}));
  QCOMPARE(cargoInfo.targets.size(), 1);
  QCOMPARE(cargoInfo.targets.first().name, QStringLiteral("fluid_sim"));
  QVERIFY(cargoInfo.features.contains(QStringLiteral("mpi")));
  QVERIFY(cargoInfo.features.contains(QStringLiteral("cuda")));
  QCOMPARE(cargoInfo.rustToolchainChannel, QStringLiteral("1.84.0"));
  QCOMPARE(cargoInfo.rustToolchainComponents, QStringList({QStringLiteral("rustfmt"), QStringLiteral("clippy")}));

  // 2. ols.json (`collections`, `checker_paths`, `profiles`)
  const QString olsPath = root + QStringLiteral("/ols.json");
  writeTextFile(olsPath,
                "{\n"
                "  \"collections\": [\n"
                "    {\"name\": \"math\", \"path\": \"libs/math\"},\n"
                "    {\"name\": \"mpi\", \"path\": \"libs/mpi\"}\n"
                "  ],\n"
                "  \"checker_paths\": [\"src\", \"tests\"],\n"
                "  \"default_profile\": \"linux_debug\",\n"
                "  \"profiles\": [{\"name\": \"linux_debug\"}]\n"
                "}\n");
  const auto olsInfo = ToolchainProjectDetector::parseOlsJson(olsPath);
  QVERIFY(olsInfo.parseOk);
  QCOMPARE(olsInfo.collections.size(), 2);
  QCOMPARE(olsInfo.collections[0].name, QStringLiteral("math"));
  QCOMPARE(olsInfo.collections[0].path, QStringLiteral("libs/math"));
  QCOMPARE(olsInfo.checkerPaths, QStringList({QStringLiteral("src"), QStringLiteral("tests")}));
  QCOMPARE(olsInfo.defaultProfile, QStringLiteral("linux_debug"));

  // 3. build.zig.zon valid (enum literal + quoted dep + comments) + malformed ZON safety.
  const QString validZon = QStringLiteral(
      "// Inert ZON manifest\n"
      ".{\n"
      "    .name = .gridlock_zig_demo,\n"
      "    .version = \"0.3.1\",\n"
      "    .minimum_zig_version = \"0.14.0\",\n"
      "    .dependencies = .{\n"
      "        .clap = .{ .url = \"https://example.invalid/clap.tar.gz\", .hash = \"1234\" },\n"
      "        .@\"mpi-bindings\" = .{ .path = \"../mpi\" },\n"
      "    },\n"
      "    .paths = .{ \"build.zig\", \"src\" },\n"
      "}\n");
  const auto zonOk = ToolchainProjectDetector::parseZigZonText(validZon, QStringLiteral("build.zig.zon"));
  QVERIFY2(zonOk.parseOk, qPrintable(zonOk.parseError));
  QCOMPARE(zonOk.name, QStringLiteral("gridlock_zig_demo"));
  QCOMPARE(zonOk.version, QStringLiteral("0.3.1"));
  QCOMPARE(zonOk.minimumZigVersion, QStringLiteral("0.14.0"));
  QCOMPARE(zonOk.dependencies, QStringList({QStringLiteral("clap"), QStringLiteral("mpi-bindings")}));

  // Malformed ZON fails cleanly without crash.
  const auto zonBad1 = ToolchainProjectDetector::parseZigZonText(QStringLiteral(".{ .name = \"unterminated"));
  QVERIFY(!zonBad1.parseOk);
  QVERIFY(!zonBad1.parseError.isEmpty());
  const auto zonBad2 = ToolchainProjectDetector::parseZigZonText(QStringLiteral("not even zon {{{"));
  QVERIFY(!zonBad2.parseOk);

  // Semver comparison helper for minimum_zig_version checks.
  QVERIFY(ToolchainProjectDetector::compareSemver(QStringLiteral("0.16.0"), QStringLiteral("0.14.0")) > 0);
  QVERIFY(ToolchainProjectDetector::compareSemver(QStringLiteral("0.13.0"), QStringLiteral("0.14.0")) < 0);
  QVERIFY(ToolchainProjectDetector::compareSemver(QStringLiteral("0.14.0-dev.12+abc"), QStringLiteral("0.14.0")) < 0);
  QCOMPARE(ToolchainProjectDetector::compareSemver(QStringLiteral("0.14.0"), QStringLiteral("0.14.0")), 0);
}

void TestToolchainBuilds::testOutputJsonAndStreamingDiagnosticParsers() {
  // 1. rustup toolchain list parser (default, active/override, nightly, custom linked).
  const QString rustupOut = QStringLiteral(
      "stable-x86_64-unknown-linux-gnu (default)\n"
      "nightly-2026-10-01-x86_64-unknown-linux-gnu (active, override)\n"
      "1.82.0-x86_64-unknown-linux-gnu\n"
      "stage1-local (linked)\n");
  const auto toolchains = ToolchainProjectDetector::parseRustupToolchainList(rustupOut);
  QCOMPARE(toolchains.size(), 4);
  QCOMPARE(toolchains[0].name, QStringLiteral("stable-x86_64-unknown-linux-gnu"));
  QVERIFY(toolchains[0].isDefault);
  QCOMPARE(toolchains[1].name, QStringLiteral("nightly-2026-10-01-x86_64-unknown-linux-gnu"));
  QVERIFY(toolchains[1].isActive);
  QVERIFY(!toolchains[1].isDefault);
  QVERIFY(toolchains[3].isLinked);

  // 2. cargo metadata --format-version 1 --no-deps parser.
  const QString metaJson = QStringLiteral(
      "{\"workspace_root\":\"/ws/rust\",\"target_directory\":\"/ws/rust/target\","
      "\"packages\":[{\"name\":\"solver\",\"targets\":["
      "{\"name\":\"solver\",\"kind\":[\"bin\"],\"src_path\":\"/ws/rust/src/main.rs\"},"
      "{\"name\":\"solver_lib\",\"kind\":[\"lib\"],\"src_path\":\"/ws/rust/src/lib.rs\"}"
      "]}]}");
  const auto meta = ToolchainProjectDetector::parseCargoMetadataJson(metaJson);
  QVERIFY(meta.ok);
  QCOMPARE(meta.workspaceRoot, QStringLiteral("/ws/rust"));
  QCOMPARE(meta.packages, QStringList({QStringLiteral("solver")}));
  QCOMPARE(meta.targets.size(), 2);
  QCOMPARE(meta.targets[0].kind, QStringLiteral("bin"));

  // 3. cargo build --message-format=json (compiler-artifact + compiler-message) via both direct & streaming parser.
  const QString cargoStream = QStringLiteral(
      "{\"reason\":\"compiler-message\",\"message\":{\"level\":\"error\",\"message\":\"cannot find value `x`\","
      "\"spans\":[{\"file_name\":\"src/main.rs\",\"line_start\":14,\"column_start\":9,\"is_primary\":true,\"label\":\"not found\"}]}}\n"
      "{\"reason\":\"compiler-artifact\",\"package_id\":\"solver 0.1.0\",\"target\":{\"name\":\"solver\",\"kind\":[\"bin\"]},"
      "\"profile\":{\"test\":false},\"executable\":\"/ws/rust/target/debug/solver\",\"fresh\":false}\n");
  const auto cargoParsed = ToolchainProjectDetector::parseCargoBuildJsonOutput(cargoStream, QStringLiteral("/ws/rust"));
  QCOMPARE(cargoParsed.diagnostics.size(), 1);
  QCOMPARE(cargoParsed.diagnostics[0].filePath, QStringLiteral("/ws/rust/src/main.rs"));
  QCOMPARE(cargoParsed.diagnostics[0].line, 14);
  QCOMPARE(cargoParsed.diagnostics[0].column, 9);
  QCOMPARE(cargoParsed.diagnostics[0].severity, DiagnosticSeverity::Error);
  QCOMPARE(cargoParsed.lastExecutablePath, QStringLiteral("/ws/rust/target/debug/solver"));

  CompilerDiagnosticParser streamParser(QStringLiteral("/ws/rust"));
  streamParser.feedChunk(cargoStream);
  streamParser.flush();
  QCOMPARE(streamParser.diagnostics().size(), 1);
  QCOMPARE(streamParser.builtExecutables(), QStringList({QStringLiteral("/ws/rust/target/debug/solver")}));

  // 4. Odin `-json-errors` pretty-printed multi-line JSON + plain text fallback via streaming parser.
  const QString odinJson = QStringLiteral(
      "{\n"
      "  \"error_count\": 1,\n"
      "  \"errors\": [\n"
      "    {\n"
      "      \"type\": \"error\",\n"
      "      \"pos\": {\"file\": \"src/main.odin\", \"line\": 7, \"column\": 12},\n"
      "      \"msgs\": [\"Cannot convert string to int\"]\n"
      "    }\n"
      "  ]\n"
      "}\n");
  const auto odinParsed = ToolchainProjectDetector::parseOdinDiagnostics(odinJson, QStringLiteral("/ws/odin"));
  QCOMPARE(odinParsed.size(), 1);
  QCOMPARE(odinParsed[0].filePath, QStringLiteral("/ws/odin/src/main.odin"));
  QCOMPARE(odinParsed[0].line, 7);
  QCOMPARE(odinParsed[0].column, 12);

  CompilerDiagnosticParser odinStream(QStringLiteral("/ws/odin"));
  odinStream.feedChunk(odinJson);
  odinStream.flush();
  QCOMPARE(odinStream.diagnostics().size(), 1);
  QCOMPARE(odinStream.diagnostics()[0].line, 7);

  const QString odinPlain = QStringLiteral("src/app.odin(19:4) Syntax Error: Expected semicolon\n");
  const auto odinFallback = CompilerDiagnosticParser::parseOutput(odinPlain, QStringLiteral("/ws/odin"));
  QCOMPARE(odinFallback.size(), 1);
  QCOMPARE(odinFallback[0].line, 19);
  QCOMPARE(odinFallback[0].column, 4);

  // 5. zig build --list-steps parser.
  const QString zigStepsText = QStringLiteral(
      "  install (default)            Copy build artifacts to prefix path\n"
      "  uninstall                    Remove build artifacts from prefix path\n"
      "  test                         Run unit tests\n"
      "  run                          Run the MPI solver\n");
  const auto zigSteps = ToolchainProjectDetector::parseZigListSteps(zigStepsText);
  QCOMPARE(zigSteps.size(), 4);
  QCOMPARE(zigSteps[0].name, QStringLiteral("install"));
  QVERIFY(zigSteps[0].isDefault);
  QCOMPARE(zigSteps[2].name, QStringLiteral("test"));
  QVERIFY(zigSteps[2].description.contains(QStringLiteral("unit tests")));
}

void TestToolchainBuilds::testTrustGateSettingsPersistenceAndShadowDetection() {
  QStandardPaths::setTestModeEnabled(true);
  QTemporaryDir cfgTmp;
  QTemporaryDir wsTmp;
  QVERIFY(cfgTmp.isValid() && wsTmp.isValid());
  const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  auto restoreGuard = qScopeGuard([&]() {
    ConfigManager::setConfigDirectoryOverride(QString());
    if (prevEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
    ConfigManager::instance().loadConfig();
  });
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
  ConfigManager::setConfigDirectoryOverride(cfgTmp.path());
  ConfigManager::instance().loadConfig();

  const QString wsRoot = wsTmp.path();
  writeTextFile(wsRoot + QStringLiteral("/Cargo.toml"), "[package]\nname = \"demo\"\nversion = \"0.1.0\"\n");
  writeTextFile(wsRoot + QStringLiteral("/ols.json"), "{\"collections\":[{\"name\":\"shared\",\"path\":\"shared\"}]}\n");
  writeTextFile(wsRoot + QStringLiteral("/build.zig"), "const std = @import(\"std\");\n");
  writeTextFile(wsRoot + QStringLiteral("/build.zig.zon"), ".{ .name = .demo, .minimum_zig_version = \"0.14.0\" }\n");

  // 1. Untrusted workspace MUST allow static parsing while refusing all subprocesses (cargo, rustup, odin, zig).
  QVERIFY(!ConfigManager::instance().isWorkspaceTrusted(wsRoot));
  QVERIFY(ToolchainProjectDetector::parseCargoToml(wsRoot + QStringLiteral("/Cargo.toml")).parseOk);
  QVERIFY(ToolchainProjectDetector::parseOlsJson(wsRoot + QStringLiteral("/ols.json")).parseOk);
  QVERIFY(ToolchainProjectDetector::parseZigZon(wsRoot + QStringLiteral("/build.zig.zon")).parseOk);

  QVERIFY(!ToolchainBuildRunner::queryRustupToolchains(wsRoot).ok);
  QVERIFY(!ToolchainBuildRunner::queryCargoMetadata(wsRoot, wsRoot).ok);
  QVERIFY(!ToolchainBuildRunner::queryZigBuildSteps(wsRoot, wsRoot).ok);

  const auto cargoDet = ToolchainProjectDetector::detectProject(wsRoot, wsRoot, QStringLiteral("cargo"));
  const auto odinDet = ToolchainProjectDetector::detectProject(wsRoot, wsRoot, QStringLiteral("odin"));
  const auto zigDet = ToolchainProjectDetector::detectProject(wsRoot, wsRoot, QStringLiteral("zig"));
  ToolchainWorkspaceSettings s;
  QString err;
  QVERIFY(ToolchainBuildRunner::buildCargoCommand(wsRoot, cargoDet, s, ToolchainBuildAction::Build, &err).program.isEmpty());
  QVERIFY(err.contains(QStringLiteral("untrusted"), Qt::CaseInsensitive));
  QVERIFY(ToolchainBuildRunner::buildOdinCommand(wsRoot, odinDet, s, ToolchainBuildAction::Build, nullptr, &err).program.isEmpty());
  QVERIFY(ToolchainBuildRunner::buildZigCommand(wsRoot, zigDet, s, ToolchainBuildAction::Build, nullptr, &err).program.isEmpty());

  // 2. Settings round-trip in .gridlock/settings.toml preserves other tables and omits trusted_workspaces.
  writeTextFile(wsRoot + QStringLiteral("/.gridlock/settings.toml"), "[project]\nprojectName = \"poly\"\n");
  s.rustToolchain = QStringLiteral("nightly");
  s.cargoBin = QStringLiteral("demo");
  s.cargoFeatures = QStringLiteral("mpi,simd");
  s.odinDebugPreset = true;
  s.odinOptMode = QStringLiteral("none");
  s.odinVet = true;
  s.zigPath = QStringLiteral("/opt/zig/zig");
  s.zigStep = QStringLiteral("run");
  s.zigOptimize = QStringLiteral("ReleaseSafe");
  QVERIFY(ToolchainProjectDetector::saveWorkspaceSettings(wsRoot, s));

  const auto loaded = ToolchainProjectDetector::loadWorkspaceSettings(wsRoot);
  QCOMPARE(loaded.rustToolchain, QStringLiteral("nightly"));
  QCOMPARE(loaded.cargoBin, QStringLiteral("demo"));
  QCOMPARE(loaded.cargoFeatures, QStringLiteral("mpi,simd"));
  QVERIFY(loaded.odinDebugPreset);
  QVERIFY(loaded.odinVet);
  QCOMPARE(loaded.zigPath, QStringLiteral("/opt/zig/zig"));
  QCOMPARE(loaded.zigStep, QStringLiteral("run"));
  QCOMPARE(loaded.zigOptimize, QStringLiteral("ReleaseSafe"));

  QFile sf(wsRoot + QStringLiteral("/.gridlock/settings.toml"));
  QVERIFY(sf.open(QIODevice::ReadOnly | QIODevice::Text));
  const QString rawToml = QString::fromUtf8(sf.readAll());
  QVERIFY(rawToml.contains(QStringLiteral("projectName")));
  QVERIFY(!rawToml.contains(QStringLiteral("trusted_workspaces")));

  // 3. PATH cargo-shadows-rustup warning detection.
  QTemporaryDir fakeBin;
  QVERIFY(fakeBin.isValid());
  const QString sysCargo = fakeBin.path() + QStringLiteral("/sysbin/cargo");
  const QString rustupBin = fakeBin.path() + QStringLiteral("/cargobin/rustup");
  const QString proxyCargo = fakeBin.path() + QStringLiteral("/cargobin/cargo");
  writeTextFile(sysCargo, "#!/bin/sh\n");
  writeTextFile(rustupBin, "#!/bin/sh\n");
  writeTextFile(proxyCargo, "#!/bin/sh\n");
  QString shadowWarn;
  QVERIFY(ToolchainBuildRunner::detectCargoShadowsRustup(sysCargo, rustupBin, &shadowWarn));
  QVERIFY(shadowWarn.contains(QStringLiteral("precedes rustup")));
  QVERIFY(!ToolchainBuildRunner::detectCargoShadowsRustup(proxyCargo, rustupBin, nullptr));

  // 4. After trusting workspace, command specs synthesize cleanly with verified flags.
  ConfigManager::instance().trustWorkspace(wsRoot);
  const auto odinSpec = ToolchainBuildRunner::buildOdinCommand(wsRoot, odinDet, loaded, ToolchainBuildAction::Build);
  QVERIFY(!odinSpec.program.isEmpty());
  QVERIFY(odinSpec.arguments.contains(QStringLiteral("-debug")));
  QVERIFY(odinSpec.arguments.contains(QStringLiteral("-o:none")));
  QVERIFY(odinSpec.arguments.contains(QStringLiteral("-json-errors")));
  QVERIFY(odinSpec.arguments.contains(QStringLiteral("-collection:shared=shared")));
  QVERIFY(odinSpec.arguments.contains(QStringLiteral("-vet")));

  const auto zigSpec = ToolchainBuildRunner::buildZigCommand(wsRoot, zigDet, loaded, ToolchainBuildAction::Build);
  QCOMPARE(zigSpec.program, QStringLiteral("/opt/zig/zig"));
  QVERIFY(zigSpec.arguments.contains(QStringLiteral("-Doptimize=ReleaseSafe")));
  QVERIFY(zigSpec.arguments.contains(QStringLiteral("run")));
}

bool externalToolchainTestsEnabled() {
  return qEnvironmentVariable("GRIDLOCK_TEST_EXTERNAL_TOOLCHAINS") == QLatin1String("1");
}

void TestToolchainBuilds::testLiveCargoAndRustcSmoke() {
  if (!externalToolchainTestsEnabled()) {
    QSKIP("Live external toolchain checks disabled by default (set GRIDLOCK_TEST_EXTERNAL_TOOLCHAINS=1 to enable).");
  }
  const auto tools = ToolchainBuildRunner::detectTools();
  if (!tools.hasCargo || !tools.hasRustc) {
    QSKIP("cargo/rustc not installed locally; skipping live Rust smoke test.");
  }

  QStandardPaths::setTestModeEnabled(true);
  QTemporaryDir cfgTmp;
  QTemporaryDir wsTmp;
  QVERIFY(cfgTmp.isValid() && wsTmp.isValid());
  const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  auto restoreGuard = qScopeGuard([&]() {
    ConfigManager::setConfigDirectoryOverride(QString());
    if (prevEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
    ConfigManager::instance().loadConfig();
  });
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
  ConfigManager::setConfigDirectoryOverride(cfgTmp.path());
  ConfigManager::instance().loadConfig();

  const QString ws = wsTmp.path();
  writeTextFile(ws + QStringLiteral("/Cargo.toml"),
                "[package]\nname = \"smoke_rs\"\nversion = \"0.1.0\"\nedition = \"2021\"\n");
  writeTextFile(ws + QStringLiteral("/src/main.rs"), "fn main() { println!(\"RUST_OK\"); }\n");
  ConfigManager::instance().trustWorkspace(ws);

  const auto md = ToolchainBuildRunner::queryCargoMetadata(ws, ws);
  QVERIFY2(md.ok, qPrintable(md.errorMessage));
  QVERIFY(md.packages.contains(QStringLiteral("smoke_rs")));

  const auto det = ToolchainProjectDetector::detectProject(ws, ws);
  ToolchainWorkspaceSettings s;
  const auto spec = ToolchainBuildRunner::buildCargoCommand(ws, det, s, ToolchainBuildAction::Build);
  QVERIFY(!spec.program.isEmpty());

  QProcess proc;
  proc.setWorkingDirectory(spec.workingDirectory);
  proc.setProcessChannelMode(QProcess::MergedChannels);
  proc.start(spec.program, spec.arguments);
  QVERIFY(proc.waitForStarted(5000));
  QVERIFY(proc.waitForFinished(60000));
  const QString out = QString::fromUtf8(proc.readAllStandardOutput());
  QVERIFY2(proc.exitCode() == 0, qPrintable(out));
  const auto parsed = ToolchainProjectDetector::parseCargoBuildJsonOutput(out, ws);
  QVERIFY2(!parsed.lastExecutablePath.isEmpty() && QFileInfo::exists(parsed.lastExecutablePath),
           qPrintable(QStringLiteral("Expected executable from Cargo JSON, got: ") + parsed.lastExecutablePath));
}

void TestToolchainBuilds::testLiveOdinSmoke() {
  if (!externalToolchainTestsEnabled()) {
    QSKIP("Live external toolchain checks disabled by default (set GRIDLOCK_TEST_EXTERNAL_TOOLCHAINS=1 to enable).");
  }
  const auto tools = ToolchainBuildRunner::detectTools();
  if (!tools.hasOdin) {
    QSKIP("odin not installed locally; skipping live Odin smoke test.");
  }

  QStandardPaths::setTestModeEnabled(true);
  QTemporaryDir cfgTmp;
  QTemporaryDir wsTmp;
  QVERIFY(cfgTmp.isValid() && wsTmp.isValid());
  const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  auto restoreGuard = qScopeGuard([&]() {
    ConfigManager::setConfigDirectoryOverride(QString());
    if (prevEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
    ConfigManager::instance().loadConfig();
  });
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
  ConfigManager::setConfigDirectoryOverride(cfgTmp.path());
  ConfigManager::instance().loadConfig();

  const QString ws = wsTmp.path();
  writeTextFile(ws + QStringLiteral("/ols.json"), "{\"collections\":[]}\n");
  writeTextFile(ws + QStringLiteral("/main.odin"),
                "package main\nimport \"core:fmt\"\nmain :: proc() { fmt.println(\"ODIN_OK\") }\n");
  ConfigManager::instance().trustWorkspace(ws);

  const auto det = ToolchainProjectDetector::detectProject(ws, ws);
  ToolchainWorkspaceSettings s;
  QString outBin;
  const auto spec = ToolchainBuildRunner::buildOdinCommand(ws, det, s, ToolchainBuildAction::Build, &outBin);
  QVERIFY(!spec.program.isEmpty());

  QProcess proc;
  proc.setWorkingDirectory(spec.workingDirectory);
  proc.setProcessChannelMode(QProcess::MergedChannels);
  proc.start(spec.program, spec.arguments);
  QVERIFY(proc.waitForStarted(5000));
  QVERIFY(proc.waitForFinished(60000));
  const QString out = QString::fromUtf8(proc.readAllStandardOutput());
  QVERIFY2(proc.exitCode() == 0, qPrintable(out));
  QVERIFY2(QFileInfo::exists(outBin) && QFileInfo(outBin).isExecutable(), qPrintable(outBin));
}

void TestToolchainBuilds::testLiveZigSmoke() {
  if (!externalToolchainTestsEnabled()) {
    QSKIP("Live external toolchain checks disabled by default (set GRIDLOCK_TEST_EXTERNAL_TOOLCHAINS=1 to enable).");
  }
  const auto tools = ToolchainBuildRunner::detectTools();
  if (!tools.hasZig) {
    QSKIP("zig not installed locally; skipping live Zig smoke test.");
  }

  QStandardPaths::setTestModeEnabled(true);
  QTemporaryDir cfgTmp;
  QTemporaryDir wsTmp;
  QVERIFY(cfgTmp.isValid() && wsTmp.isValid());
  const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  auto restoreGuard = qScopeGuard([&]() {
    ConfigManager::setConfigDirectoryOverride(QString());
    if (prevEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
    ConfigManager::instance().loadConfig();
  });
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
  ConfigManager::setConfigDirectoryOverride(cfgTmp.path());
  ConfigManager::instance().loadConfig();

  const QString ws = wsTmp.path();
  writeTextFile(ws + QStringLiteral("/main.zig"), "pub fn main() void {}\n");
  ConfigManager::instance().trustWorkspace(ws);

  const auto det = ToolchainProjectDetector::detectProject(ws + QStringLiteral("/main.zig"), ws);
  QCOMPARE(det.kind, ToolchainBuildKind::ZigStandalone);
  ToolchainWorkspaceSettings s;
  QString outBin;
  const auto spec = ToolchainBuildRunner::buildZigCommand(ws, det, s, ToolchainBuildAction::Build, &outBin);
  QVERIFY(!spec.program.isEmpty());

  QProcess proc;
  proc.setWorkingDirectory(spec.workingDirectory);
  proc.setProcessChannelMode(QProcess::MergedChannels);
  proc.start(spec.program, spec.arguments);
  QVERIFY(proc.waitForStarted(5000));
  QVERIFY(proc.waitForFinished(60000));
  const QString out = QString::fromUtf8(proc.readAllStandardOutput());
  QVERIFY2(proc.exitCode() == 0, qPrintable(out));
  QVERIFY2(QFileInfo::exists(outBin) && QFileInfo(outBin).isExecutable(), qPrintable(outBin));
}

}  // namespace

QTEST_MAIN(TestToolchainBuilds)
#include "test_toolchain_builds.moc"
