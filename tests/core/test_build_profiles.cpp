/**
 * @file test_build_profiles.cpp
 * @brief Headless core unit tests for BuildProfileManager command synthesis and CompilerDiagnosticParser.
 */

#include <QDir>
#include <QFile>
#include <QObject>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/managers/ConfigManager.hpp"
#include "core/project/BuildProfileManager.hpp"

using gridlock::core::BuildCommandSpec;
using gridlock::core::BuildProfile;
using gridlock::core::BuildProfileManager;
using gridlock::core::BuildToolKind;
using gridlock::core::CompilerDiagnostic;
using gridlock::core::CompilerDiagnosticParser;
using gridlock::core::ConfigManager;
using gridlock::core::DiagnosticSeverity;

class TestBuildProfiles : public QObject {
  Q_OBJECT

 private slots:
  void testProfileCommandSynthesisAndDiagnosticParsing();
};

void TestBuildProfiles::testProfileCommandSynthesisAndDiagnosticParsing() {
  QTemporaryDir cfgTmp;
  QTemporaryDir wsTmp;
  QVERIFY(cfgTmp.isValid() && wsTmp.isValid());
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());

  // 1. Profile string round-trip & compiler flags across all 4 built-in profiles.
  QCOMPARE(BuildProfileManager::availableProfiles().size(), 4);
  QCOMPARE(BuildProfileManager::profileFromString(QStringLiteral("Release")), BuildProfile::Release);
  QCOMPARE(BuildProfileManager::profileFromString(QStringLiteral("RelWithDebInfo")), BuildProfile::RelWithDebInfo);
  QCOMPARE(BuildProfileManager::profileFromString(QStringLiteral("Sanitizers")), BuildProfile::Sanitizers);
  QCOMPARE(BuildProfileManager::profileFromString(QStringLiteral("unknown")), BuildProfile::Debug);
  QVERIFY(BuildProfileManager::compilerFlagsForProfile(BuildProfile::Debug).contains(QStringLiteral("-O0")));
  QVERIFY(BuildProfileManager::compilerFlagsForProfile(BuildProfile::Release).contains(QStringLiteral("-O3")));
  QVERIFY(BuildProfileManager::compilerFlagsForProfile(BuildProfile::RelWithDebInfo).contains(QStringLiteral("-O2")));
  const QStringList sanFlags = BuildProfileManager::compilerFlagsForProfile(BuildProfile::Sanitizers);
  QVERIFY(sanFlags.contains(QStringLiteral("-fsanitize=address,undefined")));
  QVERIFY(sanFlags.contains(QStringLiteral("-fno-omit-frame-pointer")));
  QVERIFY(sanFlags.contains(QStringLiteral("-g")));

  // 2. Meson configure, reconfigure, build, and clean commands.
  const QString mesonRoot = wsTmp.filePath(QStringLiteral("meson_proj"));
  QVERIFY(QDir().mkpath(mesonRoot));
  {
    QFile f(QDir(mesonRoot).filePath(QStringLiteral("meson.build")));
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    f.write("project('demo', 'cpp')\n");
  }
  QCOMPARE(BuildProfileManager::detectBuildSystem(mesonRoot, mesonRoot), BuildToolKind::Meson);
  const BuildCommandSpec mesonCfg = BuildProfileManager::configureCommand(
      BuildToolKind::Meson, mesonRoot, BuildProfile::Sanitizers, QStringLiteral("custom_build"));
  QVERIFY(mesonCfg.shellCommand.contains(QStringLiteral("meson setup")));
  QVERIFY(mesonCfg.shellCommand.contains(QStringLiteral("custom_build")));
  QVERIFY(mesonCfg.shellCommand.contains(QStringLiteral("-Db_sanitize=address,undefined")));

  const BuildCommandSpec mesonReconf = BuildProfileManager::reconfigureCommand(
      BuildToolKind::Meson, mesonRoot, BuildProfile::Release, QStringLiteral("custom_build"));
  QVERIFY(mesonReconf.shellCommand.contains(QStringLiteral("--reconfigure")));
  QVERIFY(mesonReconf.shellCommand.contains(QStringLiteral("--buildtype=release")));

  const BuildCommandSpec mesonBuild = BuildProfileManager::buildCommand(
      mesonRoot, mesonRoot, BuildProfile::Debug, QStringLiteral("custom_build"));
  QVERIFY(mesonBuild.shellCommand.contains(QStringLiteral("custom_build")));
  QVERIFY(mesonBuild.shellCommand.contains(QStringLiteral("ninja -C")));

  const BuildCommandSpec mesonClean = BuildProfileManager::cleanCommand(
      mesonRoot, mesonRoot, QStringLiteral("custom_build"));
  QVERIFY(mesonClean.shellCommand.contains(QStringLiteral("-t clean")));

  // 3. CMake configure, reconfigure, build, and clean commands.
  const QString cmakeRoot = wsTmp.filePath(QStringLiteral("cmake_proj"));
  QVERIFY(QDir().mkpath(cmakeRoot));
  {
    QFile f(QDir(cmakeRoot).filePath(QStringLiteral("CMakeLists.txt")));
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    f.write("cmake_minimum_required(VERSION 3.20)\nproject(demo)\n");
  }
  QCOMPARE(BuildProfileManager::detectBuildSystem(cmakeRoot, cmakeRoot), BuildToolKind::CMake);
  const BuildCommandSpec cmakeCfg = BuildProfileManager::configureCommand(
      BuildToolKind::CMake, cmakeRoot, BuildProfile::RelWithDebInfo, QStringLiteral("out_cmake"));
  QVERIFY(cmakeCfg.shellCommand.contains(QStringLiteral("cmake -S")));
  QVERIFY(cmakeCfg.shellCommand.contains(QStringLiteral("-DCMAKE_BUILD_TYPE=RelWithDebInfo")));
  QVERIFY(cmakeCfg.shellCommand.contains(QStringLiteral("out_cmake")));

  const BuildCommandSpec cmakeSan = BuildProfileManager::configureCommand(
      BuildToolKind::CMake, cmakeRoot, BuildProfile::Sanitizers, QStringLiteral("out_cmake"));
  QVERIFY(cmakeSan.shellCommand.contains(QStringLiteral("-fsanitize=address,undefined")));

  // 4. Make & single-file C/C++/Fortran command synthesis.
  const QString makeRoot = wsTmp.filePath(QStringLiteral("make_proj"));
  QVERIFY(QDir().mkpath(makeRoot));
  {
    QFile f(QDir(makeRoot).filePath(QStringLiteral("Makefile")));
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    f.write("all:\n\techo ok\n");
  }
  QCOMPARE(BuildProfileManager::detectBuildSystem(makeRoot, makeRoot), BuildToolKind::Make);
  QVERIFY(BuildProfileManager::buildCommand(makeRoot, makeRoot, BuildProfile::Debug).shellCommand.contains(QStringLiteral("make -C")));

  const QString fortFile = wsTmp.filePath(QStringLiteral("stencil.f90"));
  {
    QFile f(fortFile);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    f.write("program stencil\nend program\n");
  }
  const BuildCommandSpec fortBuild = BuildProfileManager::buildCommand(fortFile, wsTmp.path(), BuildProfile::Release);
  QCOMPARE(fortBuild.buildSystem, BuildToolKind::SingleFileMPI);
  QVERIFY(fortBuild.arguments.contains(QStringLiteral("-O3")));
  QVERIFY(!fortBuild.arguments.contains(QStringLiteral("-fopenmp")));

  const QString ompFortFile = wsTmp.filePath(QStringLiteral("stencil_omp.f90"));
  {
    QFile f(ompFortFile);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    f.write("program stencil_omp\n  use omp_lib\n  !$omp parallel\n  print *, omp_get_thread_num()\n  !$omp end parallel\nend program\n");
  }
  QVERIFY(BuildProfileManager::sourceFileUsesOpenMp(ompFortFile));
  const BuildCommandSpec ompFortBuild = BuildProfileManager::buildCommand(ompFortFile, wsTmp.path(), BuildProfile::Debug);
  QCOMPARE(ompFortBuild.buildSystem, BuildToolKind::SingleFileMPI);
  QVERIFY2(ompFortBuild.arguments.contains(QStringLiteral("-fopenmp")), qPrintable(ompFortBuild.arguments.join(QLatin1Char(' '))));
  QVERIFY(ompFortBuild.arguments.contains(QStringLiteral("-o")));
  QVERIFY(ompFortBuild.shellCommand.contains(QStringLiteral("-fopenmp")));

  const QString ompCppFile = wsTmp.filePath(QStringLiteral("solver.cpp"));
  {
    QFile f(ompCppFile);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    f.write("#include <omp.h>\nint main() { #pragma omp parallel\n return 0; }\n");
  }
  QVERIFY(BuildProfileManager::sourceFileUsesOpenMp(ompCppFile));
  const BuildCommandSpec ompCppBuild = BuildProfileManager::buildCommand(ompCppFile, wsTmp.path(), BuildProfile::Debug);
  QVERIFY(ompCppBuild.arguments.contains(QStringLiteral("-fopenmp")));
  QVERIFY(ompCppBuild.arguments.contains(QStringLiteral("-o")));

  // 5. ProjectSettings build_profile & build_directory persistence in .gridlock/settings.toml.
  auto& cfg = ConfigManager::instance();
  cfg.setWorkspace(wsTmp.path());
  auto ps = cfg.loadProjectSettings();
  ps.buildProfile = QStringLiteral("Sanitizers");
  ps.buildDirectory = QStringLiteral("build_asan");
  cfg.saveProjectSettings(ps);
  const auto reloaded = cfg.loadProjectSettings();
  QCOMPARE(reloaded.buildProfile, QStringLiteral("Sanitizers"));
  QCOMPARE(reloaded.buildDirectory, QStringLiteral("build_asan"));

  // 6. Streaming CompilerDiagnosticParser across GCC, Clang, GFortran, CMake, linker, and benign Ninja progress.
  CompilerDiagnosticParser parser(wsTmp.path());
  const QString sampleLog = QStringLiteral(
      "[1/42] Compiling C++ object libgridlock.a.p/src_main.cpp.o\n"
      "ninja: Entering directory `/tmp/build'\n"
      "src/solver.cpp:14:9: error: expected ';' before '}' token\n"
      "   14 |     x = 1\n"
      "      |         ^\n"
      "src/solver.cpp:20:5: warning: unused variable 'tmp' [-Wunused-variable]\n"
      "stencil.f90:7:12:\n"
      "\n"
      "    7 |   call foo(\n"
      "      |            1\n"
      "Error: Syntax error in argument list at (1)\n"
      "CMake Error at CMakeLists.txt:42 (find_package):\n"
      "  Could not find MPI\n"
      "/usr/bin/ld: solver.o: in function `main':\n"
      "src/solver.cpp:31: undefined reference to `MPI_Barrier'\n");
  parser.feedChunk(sampleLog);
  const QVector<CompilerDiagnostic> diags = parser.diagnostics();
  QCOMPARE(diags.size(), 5);
  QCOMPARE(diags[0].line, 14);
  QCOMPARE(diags[0].column, 9);
  QCOMPARE(diags[0].severity, DiagnosticSeverity::Error);
  QVERIFY(diags[0].message.contains(QStringLiteral("expected ';'")));

  QCOMPARE(diags[1].line, 20);
  QCOMPARE(diags[1].severity, DiagnosticSeverity::Warning);

  QVERIFY(diags[2].filePath.endsWith(QStringLiteral("stencil.f90")));
  QCOMPARE(diags[2].line, 7);
  QCOMPARE(diags[2].column, 12);
  QCOMPARE(diags[2].severity, DiagnosticSeverity::Error);
  QVERIFY(diags[2].message.contains(QStringLiteral("Syntax error")));

  QVERIFY(diags[3].filePath.endsWith(QStringLiteral("CMakeLists.txt")));
  QCOMPARE(diags[3].line, 42);
  QCOMPARE(diags[3].severity, DiagnosticSeverity::Error);

  QVERIFY(diags[4].filePath.endsWith(QStringLiteral("solver.cpp")));
  QCOMPARE(diags[4].line, 31);
  QCOMPARE(diags[4].severity, DiagnosticSeverity::Error);
  QVERIFY(diags[4].message.contains(QStringLiteral("undefined reference")));
}

QTEST_MAIN(TestBuildProfiles)
#include "test_build_profiles.moc"
