/**
 * @file test_build_trust_and_shell_safety.cpp
 * @brief Red-Green TDD unit tests for build-layer workspace trust gates, POSIX shell quoting,
 *        /bin/sh -c elimination, Odin compiler identity validation, and Clean path containment.
 */

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QProcess>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/managers/ConfigManager.hpp"
#include "core/project/BuildProfileManager.hpp"
#include "core/project/MakeAutotoolsDetector.hpp"
#include "core/project/MakeAutotoolsRunner.hpp"
#include "core/project/ToolchainProjectDetector.hpp"
#include "core/project/ToolchainBuildRunner.hpp"
#include "core/utils/WorkspaceSecurityGuard.hpp"

using gridlock::core::BuildCommandSpec;
using gridlock::core::BuildProfile;
using gridlock::core::BuildProfileManager;
using gridlock::core::BuildToolKind;
using gridlock::core::ConfigManager;
using gridlock::core::MakeAutotoolsDetector;
using gridlock::core::MakeAutotoolsRunner;
using gridlock::core::MakeAutotoolsToolAvailability;
using gridlock::core::MakeAutotoolsWorkspaceSettings;
using gridlock::core::ToolchainBuildAction;
using gridlock::core::ToolchainProjectDetector;
using gridlock::core::ToolchainBuildKind;
using gridlock::core::ToolchainBuildRunner;
using gridlock::core::ToolchainWorkspaceSettings;
using gridlock::core::utils::WorkspaceSecurityGuard;

namespace {

void writeFile(const QString& path, const QByteArray& content, bool executable = false) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  QVERIFY2(f.open(QIODevice::WriteOnly | QIODevice::Truncate), qPrintable(path));
  QCOMPARE(f.write(content), content.size());
  f.close();
  if (executable) {
    QVERIFY(QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                            QFileDevice::ExeOwner | QFileDevice::ReadGroup |
                                            QFileDevice::ExeGroup | QFileDevice::ReadOther |
                                            QFileDevice::ExeOther));
  }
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

}  // namespace

class TestBuildTrustAndShellSafety : public QObject {
  Q_OBJECT

 private slots:
  void testPosixShellQuoteRoundTripsMetacharacters();
  void testUntrustedWorkspaceBlocksAllBuildSystems();
  void testBuildProfileAndBearAvoidShellInjection();
  void testOdinIdentityValidationRejectsFakeBinary();
  void testCleanContainmentAndStandaloneOdinRust();
};

void TestBuildTrustAndShellSafety::testPosixShellQuoteRoundTripsMetacharacters() {
  const QStringList payloads = {
      QString(),
      QStringLiteral("plain"),
      QStringLiteral("`id`"),
      QStringLiteral("$(whoami)"),
      QStringLiteral("a|b;c&d<e>f"),
      QStringLiteral("line1\nline2"),
      QStringLiteral("wild*card?#[a-z]\\slash"),
      QStringLiteral("it's a 'quoted' $HOME test"),
  };
  for (const QString& payload : payloads) {
    const QString quoted = WorkspaceSecurityGuard::shellQuotePosix(payload);
    QProcess p;
    p.start(QStringLiteral("/bin/sh"),
            {QStringLiteral("-c"), QStringLiteral("printf '%s' ") + quoted});
    QVERIFY(p.waitForFinished(5000));
    QCOMPARE(p.exitCode(), 0);
    QCOMPARE(QString::fromUtf8(p.readAllStandardOutput()), payload);
  }
}

void TestBuildTrustAndShellSafety::testUntrustedWorkspaceBlocksAllBuildSystems() {
  IsolatedConfigGuard cfg;
  QVERIFY(cfg.cfgTmp.isValid());
  QTemporaryDir wsTmp;
  QVERIFY(wsTmp.isValid());

  // CMake untrusted
  const QString cmakeDir = wsTmp.filePath(QStringLiteral("cmake_ws"));
  writeFile(cmakeDir + QStringLiteral("/CMakeLists.txt"), "cmake_minimum_required(VERSION 3.20)\nproject(t)\n");
  QVERIFY(!ConfigManager::instance().isWorkspaceTrusted(cmakeDir));
  QVERIFY(BuildProfileManager::configureCommand(BuildToolKind::CMake, cmakeDir, BuildProfile::Debug).program.isEmpty());
  QVERIFY(BuildProfileManager::buildCommand(cmakeDir, cmakeDir, BuildProfile::Debug).program.isEmpty());
  QVERIFY(BuildProfileManager::cleanCommand(cmakeDir, cmakeDir).program.isEmpty());

  // Meson untrusted
  const QString mesonDir = wsTmp.filePath(QStringLiteral("meson_ws"));
  writeFile(mesonDir + QStringLiteral("/meson.build"), "project('t', 'cpp')\n");
  QVERIFY(BuildProfileManager::configureCommand(BuildToolKind::Meson, mesonDir, BuildProfile::Debug).program.isEmpty());
  QVERIFY(BuildProfileManager::buildCommand(mesonDir, mesonDir, BuildProfile::Debug).program.isEmpty());
  QVERIFY(BuildProfileManager::cleanCommand(mesonDir, mesonDir).program.isEmpty());

  // Make untrusted (both via BuildProfileManager and direct MakeAutotoolsRunner::buildMakeCommand)
  const QString makeDir = wsTmp.filePath(QStringLiteral("make_ws"));
  writeFile(makeDir + QStringLiteral("/Makefile"), "all:\n\techo hi\n");
  const auto makeDet = MakeAutotoolsDetector::detectProject(makeDir, makeDir);
  MakeAutotoolsWorkspaceSettings maSettings;
  QVERIFY(MakeAutotoolsRunner::buildMakeCommand(makeDet, maSettings).program.isEmpty());
  QVERIFY(BuildProfileManager::buildCommand(makeDir, makeDir, BuildProfile::Debug).program.isEmpty());

  // SingleFileMPI untrusted
  const QString singleDir = wsTmp.filePath(QStringLiteral("single_ws"));
  const QString cppFile = singleDir + QStringLiteral("/main.cpp");
  writeFile(cppFile, "int main() { return 0; }\n");
  QVERIFY(BuildProfileManager::buildCommand(cppFile, singleDir, BuildProfile::Debug).program.isEmpty());
  QVERIFY(BuildProfileManager::cleanCommand(cppFile, singleDir).program.isEmpty());
}

void TestBuildTrustAndShellSafety::testBuildProfileAndBearAvoidShellInjection() {
  IsolatedConfigGuard cfg;
  QVERIFY(cfg.cfgTmp.isValid());
  QTemporaryDir wsTmp;
  QVERIFY(wsTmp.isValid());
  ConfigManager::instance().trustWorkspace(wsTmp.path());

  // 1. Unconfigured CMake and Meson builds must NOT use /bin/sh -c.
  const QString cmakeDir = wsTmp.filePath(QStringLiteral("cmake_unconf"));
  writeFile(cmakeDir + QStringLiteral("/CMakeLists.txt"), "cmake_minimum_required(VERSION 3.20)\nproject(t)\n");
  const BuildCommandSpec cmakeSpec = BuildProfileManager::buildCommand(cmakeDir, cmakeDir, BuildProfile::Debug);
  QVERIFY(!cmakeSpec.program.isEmpty());
  QVERIFY2(cmakeSpec.program != QLatin1String("/bin/sh"),
           "Unconfigured CMake build must use structured step queue, never /bin/sh -c");

  const QString mesonDir = wsTmp.filePath(QStringLiteral("meson_unconf"));
  writeFile(mesonDir + QStringLiteral("/meson.build"), "project('t', 'cpp')\n");
  const BuildCommandSpec mesonSpec = BuildProfileManager::buildCommand(mesonDir, mesonDir, BuildProfile::Debug);
  QVERIFY(!mesonSpec.program.isEmpty());
  QVERIFY2(mesonSpec.program != QLatin1String("/bin/sh"),
           "Unconfigured Meson build must use structured step queue, never /bin/sh -c");

  // 2. Bear 4.2+ dry-run pipeline must safely quote metacharacter payloads so /bin/sh cannot execute them.
  const QString makeDir = wsTmp.filePath(QStringLiteral("make_bear"));
  const QString pwnMarker = wsTmp.filePath(QStringLiteral("pwned_marker"));
  writeFile(makeDir + QStringLiteral("/Makefile"), "all:\n\t@true\n");
  const auto det = MakeAutotoolsDetector::detectProject(makeDir, makeDir);
  MakeAutotoolsWorkspaceSettings maSettings;
  maSettings.bearDryRun = true;
  maSettings.activeGoal = QStringLiteral("all|`touch %1`").arg(pwnMarker);
  MakeAutotoolsToolAvailability tools;
  tools.hasBear = true;
  tools.bearPath = QStringLiteral("/bin/true");
  tools.bearSupportsParseSh = true;
  QString err;
  const BuildCommandSpec bearSpec = MakeAutotoolsRunner::buildCompileDbCommand(makeDir, det, maSettings, tools, nullptr, &err);
  QVERIFY2(!bearSpec.program.isEmpty(), qPrintable(err));
  QVERIFY(bearSpec.shellCommand.contains(WorkspaceSecurityGuard::shellQuotePosix(maSettings.activeGoal)));
  // Executing the dry-run shell command must NEVER create pwnMarker.
  QProcess p;
  p.setWorkingDirectory(bearSpec.workingDirectory);
  p.start(bearSpec.program, bearSpec.arguments);
  QVERIFY(p.waitForFinished(5000));
  QVERIFY2(!QFileInfo::exists(pwnMarker), "Shell metacharacter payload executed inside Bear 4.2+ pipeline!");
}

void TestBuildTrustAndShellSafety::testOdinIdentityValidationRejectsFakeBinary() {
  QTemporaryDir binTmp;
  QVERIFY(binTmp.isValid());

  // Fake non-Odin binary (e.g., Debian medical-imaging /usr/bin/odin) returns exit 0 with unrelated output.
  const QString fakeOdin = binTmp.filePath(QStringLiteral("fake_odin"));
  writeFile(fakeOdin, "#!/bin/sh\necho 'ODIN Medical Imaging Simulator 2.0.5'\nexit 0\n", true);
  const auto fakeTools = ToolchainBuildRunner::detectTools(fakeOdin, QString());
  QVERIFY2(!fakeTools.hasOdin, "Non-compiler binary printing unrelated text must be rejected as Odin");

  // Genuine Odin compiler version output (bare name or absolute argv[0] path) is accepted.
  const QString realOdin = binTmp.filePath(QStringLiteral("real_odin"));
  writeFile(realOdin, "#!/bin/sh\necho 'odin version dev-2026-12:deadbeef'\nexit 0\n", true);
  const auto realTools = ToolchainBuildRunner::detectTools(realOdin, QString());
  QVERIFY2(realTools.hasOdin, "Valid 'odin version dev-2026-12:deadbeef' must be accepted");
  QVERIFY(realTools.odinVersion.contains(QStringLiteral("dev-2026-12")));
  QVERIFY(ToolchainBuildRunner::isValidOdinVersionOutput(QStringLiteral("/usr/bin/odin version dev-2026-12")));
  QVERIFY(!ToolchainBuildRunner::isValidOdinVersionOutput(QStringLiteral("/usr/bin/odin: MRI simulator 2.0.5")));
}

void TestBuildTrustAndShellSafety::testCleanContainmentAndStandaloneOdinRust() {
  IsolatedConfigGuard cfg;
  QVERIFY(cfg.cfgTmp.isValid());
  QTemporaryDir outerTmp;
  QVERIFY(outerTmp.isValid());

  const QString ws = outerTmp.filePath(QStringLiteral("ws"));
  const QString outsideFile = outerTmp.filePath(QStringLiteral("outside_secret.txt"));
  writeFile(outsideFile, "keep me\n");
  writeFile(ws + QStringLiteral("/hello.odin"), "package main\nmain :: proc() {}\n");
  writeFile(ws + QStringLiteral("/solo.zig"), "pub fn main() void {}\n");
  writeFile(ws + QStringLiteral("/solo.rs"), "fn main() {}\n");
  ConfigManager::instance().trustWorkspace(ws);

  // 1. Standalone Odin without ols.json must automatically pass `-file` without toggling odinSingleFileMode.
  const auto odinDet = ToolchainProjectDetector::detectProject(ws + QStringLiteral("/hello.odin"), ws);
  ToolchainWorkspaceSettings odinSettings;
  odinSettings.odinSingleFileMode = false;
  odinSettings.odinPath = QStringLiteral("/nonexistent/odin_for_argv_check");
  const BuildCommandSpec odinBuild =
      ToolchainBuildRunner::buildOdinCommand(ws, odinDet, odinSettings, ToolchainBuildAction::Build);
  QVERIFY2(odinBuild.arguments.contains(QStringLiteral("-file")),
           qPrintable(QStringLiteral("Expected -file in standalone Odin args: %1")
                          .arg(odinBuild.arguments.join(QLatin1Char(' ')))));

  // 2. Clean with outputBinaryOverride escaping workspace via `..` must be rejected.
  ToolchainWorkspaceSettings evilOdin = odinSettings;
  evilOdin.outputBinaryOverride = QStringLiteral("../outside_secret.txt");
  QString err;
  const BuildCommandSpec evilOdinClean =
      ToolchainBuildRunner::buildOdinCommand(ws, odinDet, evilOdin, ToolchainBuildAction::Clean, nullptr, &err);
  QVERIFY2(evilOdinClean.isEmpty(), "Odin Clean must reject outputBinaryOverride escaping workspace");
  QVERIFY(err.contains(QStringLiteral("outside workspace"), Qt::CaseInsensitive) ||
          err.contains(QStringLiteral("escapes workspace"), Qt::CaseInsensitive));
  QVERIFY(QFileInfo::exists(outsideFile));

  // 3. Clean with symlink inside workspace pointing outside must be rejected.
  const QString symPath = ws + QStringLiteral("/escape_link");
  QVERIFY(QFile::link(outsideFile, symPath));
  const auto zigDet =
      ToolchainProjectDetector::detectProject(ws + QStringLiteral("/solo.zig"), ws, QStringLiteral("zig_standalone"));
  QCOMPARE(zigDet.kind, ToolchainBuildKind::ZigStandalone);
  ToolchainWorkspaceSettings evilZig;
  evilZig.outputBinaryOverride = QStringLiteral("escape_link");
  err.clear();
  const BuildCommandSpec evilZigClean =
      ToolchainBuildRunner::buildZigCommand(ws, zigDet, evilZig, ToolchainBuildAction::Clean, nullptr, &err);
  QVERIFY2(evilZigClean.isEmpty(), "Zig Clean must reject symlink escaping workspace");
  QVERIFY(err.contains(QStringLiteral("symlink"), Qt::CaseInsensitive));
  QVERIFY(QFileInfo::exists(outsideFile));

  // 4. RustStandalone clean via BuildProfileManager must NOT spawn rm -f and must refuse outside override.
  ToolchainWorkspaceSettings rsEvil;
  rsEvil.buildSystemOverride = QStringLiteral("rust_standalone");
  rsEvil.outputBinaryOverride = QStringLiteral("../outside_secret.txt");
  QVERIFY(ToolchainProjectDetector::saveWorkspaceSettings(ws, rsEvil));
  err.clear();
  const BuildCommandSpec rsClean = BuildProfileManager::cleanCommand(ws + QStringLiteral("/solo.rs"), ws, QString(), &err);
  QVERIFY2(rsClean.isEmpty(), "RustStandalone Clean with outside override must be refused");
  QVERIFY(QFileInfo::exists(outsideFile));

  // Valid in-workspace RustStandalone clean uses validated fileToRemove without spawning rm -f or rustc.
  ToolchainWorkspaceSettings rsGood;
  rsGood.buildSystemOverride = QStringLiteral("rust_standalone");
  QVERIFY(ToolchainProjectDetector::saveWorkspaceSettings(ws, rsGood));
  const BuildCommandSpec rsGoodClean = BuildProfileManager::cleanCommand(ws + QStringLiteral("/solo.rs"), ws);
  QVERIFY(!rsGoodClean.isEmpty());
  QVERIFY(rsGoodClean.program.isEmpty());
  QVERIFY(!rsGoodClean.fileToRemove.isEmpty());
}

QTEST_GUILESS_MAIN(TestBuildTrustAndShellSafety)
#include "test_build_trust_and_shell_safety.moc"
