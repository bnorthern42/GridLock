/**
 * @file test_build_profiles.cpp
 * @brief Headless core unit tests for BuildProfileManager command synthesis and CompilerDiagnosticParser.
 */

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QProcess>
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
  void testSingleFileAssemblyBuildProfilesAndAssemblerDiagnostics();
  void testMesonRootDiscoveryWalksUpFromNestedSubdir();
  void testDiagnosticParserAnsiFlushInterleavingLinkerAndDedup();
};

void TestBuildProfiles::testProfileCommandSynthesisAndDiagnosticParsing() {
  QTemporaryDir cfgTmp;
  QTemporaryDir wsTmp;
  QVERIFY(cfgTmp.isValid() && wsTmp.isValid());
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
  ConfigManager::setConfigDirectoryOverride(cfgTmp.path());
  ConfigManager::instance().loadConfig();
  ConfigManager::instance().trustWorkspace(wsTmp.path());

  // 1. Profile string round-trip & compiler flags across all 5 built-in profiles.
  QCOMPARE(BuildProfileManager::availableProfiles().size(), 5);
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

void TestBuildProfiles::testSingleFileAssemblyBuildProfilesAndAssemblerDiagnostics() {
  QTemporaryDir cfgTmp;
  QTemporaryDir wsTmp;
  QVERIFY(cfgTmp.isValid() && wsTmp.isValid());
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
  ConfigManager::setConfigDirectoryOverride(cfgTmp.path());
  ConfigManager::instance().loadConfig();
  ConfigManager::instance().trustWorkspace(wsTmp.path());

  QVERIFY(BuildProfileManager::isAssemblySourceExt(QStringLiteral("s")));
  QVERIFY(BuildProfileManager::isAssemblySourceExt(QStringLiteral("S")));
  QVERIFY(BuildProfileManager::isAssemblySourceExt(QStringLiteral("asm")));
  QVERIFY(BuildProfileManager::isCompilableSourceExt(QStringLiteral("s")));
  QVERIFY(BuildProfileManager::isCompilableSourceExt(QStringLiteral("S")));
  QVERIFY(BuildProfileManager::isCompilableSourceExt(QStringLiteral("asm")));

  // 1. Standard assembly file defining `main` -> -g -no-pie, no -nostartfiles.
  const QString mainAsm = wsTmp.filePath(QStringLiteral("hello.s"));
  {
    QFile f(mainAsm);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    f.write(".globl main\nmain:\n  xor %eax, %eax\n  ret\n");
  }
  QCOMPARE(BuildProfileManager::detectBuildSystem(mainAsm, wsTmp.path()), BuildToolKind::SingleFileMPI);
  QVERIFY(!BuildProfileManager::assemblySourceDefinesStartWithoutMain(mainAsm));
  QVERIFY(!BuildProfileManager::assemblySourceUsesMpi(mainAsm));
  const BuildCommandSpec mainSpec = BuildProfileManager::buildCommand(mainAsm, wsTmp.path(), BuildProfile::Debug);
  QCOMPARE(mainSpec.buildSystem, BuildToolKind::SingleFileMPI);
  QVERIFY(mainSpec.arguments.contains(QStringLiteral("-g")));
  QVERIFY(mainSpec.arguments.contains(QStringLiteral("-no-pie")));
  QVERIFY(!mainSpec.arguments.contains(QStringLiteral("-nostartfiles")));
  QVERIFY(mainSpec.arguments.contains(QStringLiteral("-o")));

  // 2. Freestanding assembly file defining `_start` without `main` -> adds -nostartfiles.
  const QString startAsm = wsTmp.filePath(QStringLiteral("boot.S"));
  {
    QFile f(startAsm);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    f.write("#define SYS_EXIT 60\n.globl _start\n_start:\n  mov $SYS_EXIT, %rax\n  xor %rdi, %rdi\n  syscall\n");
  }
  QVERIFY(BuildProfileManager::assemblySourceDefinesStartWithoutMain(startAsm));
  const BuildCommandSpec startSpec = BuildProfileManager::buildCommand(startAsm, wsTmp.path(), BuildProfile::Debug);
  QVERIFY(startSpec.arguments.contains(QStringLiteral("-g")));
  QVERIFY(startSpec.arguments.contains(QStringLiteral("-no-pie")));
  QVERIFY(startSpec.arguments.contains(QStringLiteral("-nostartfiles")));

  // 3. Assembly file referencing MPI_Init -> uses mpicc with -g.
  const QString mpiAsm = wsTmp.filePath(QStringLiteral("mpi_kernel.s"));
  {
    QFile f(mpiAsm);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    f.write(".globl main\nmain:\n  call MPI_Init\n  call MPI_Finalize\n  ret\n");
  }
  QVERIFY(BuildProfileManager::assemblySourceUsesMpi(mpiAsm));
  const BuildCommandSpec mpiSpec = BuildProfileManager::buildCommand(mpiAsm, wsTmp.path(), BuildProfile::Debug);
  QVERIFY2(mpiSpec.program.contains(QStringLiteral("mpicc"), Qt::CaseInsensitive) ||
               mpiSpec.shellCommand.contains(QStringLiteral("mpicc"), Qt::CaseInsensitive),
           qPrintable(mpiSpec.program + QLatin1Char(' ') + mpiSpec.shellCommand));
  QVERIFY(mpiSpec.arguments.contains(QStringLiteral("-g")));

  // 4. `.asm` extension passes `-x assembler-with-cpp` so GCC/Clang assembles it cleanly.
  const QString dotAsm = wsTmp.filePath(QStringLiteral("vector_add.asm"));
  {
    QFile f(dotAsm);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    f.write(".globl main\nmain:\n  ret\n");
  }
  const BuildCommandSpec dotAsmSpec = BuildProfileManager::buildCommand(dotAsm, wsTmp.path(), BuildProfile::Debug);
  QVERIFY(dotAsmSpec.arguments.contains(QStringLiteral("-x")));
  QVERIFY(dotAsmSpec.arguments.contains(QStringLiteral("assembler-with-cpp")));

  // 5. GNU `as` / GCC / Clang assembler diagnostics parsing (`Error:` / `Warning:`).
  CompilerDiagnosticParser parser(wsTmp.path());
  const QString asmLog = QStringLiteral(
      "hello.s: Assembler messages:\n"
      "hello.s:42: Error: invalid instruction suffix for `push'\n"
      "hello.s:45: Warning: indirect jmp without `*'\n"
      "aarch64-linux-gnu-as: boot.S:18: Error: unknown mnemonic `movq'\n");
  parser.feedChunk(asmLog);
  const QVector<CompilerDiagnostic> diags = parser.diagnostics();
  QCOMPARE(diags.size(), 3);
  QVERIFY(diags[0].filePath.endsWith(QStringLiteral("hello.s")));
  QCOMPARE(diags[0].line, 42);
  QCOMPARE(diags[0].severity, DiagnosticSeverity::Error);
  QVERIFY(diags[0].message.contains(QStringLiteral("invalid instruction suffix")));

  QVERIFY(diags[1].filePath.endsWith(QStringLiteral("hello.s")));
  QCOMPARE(diags[1].line, 45);
  QCOMPARE(diags[1].severity, DiagnosticSeverity::Warning);

  QVERIFY(diags[2].filePath.endsWith(QStringLiteral("boot.S")));
  QCOMPARE(diags[2].line, 18);
  QCOMPARE(diags[2].severity, DiagnosticSeverity::Error);
  QVERIFY(diags[2].message.contains(QStringLiteral("unknown mnemonic")));

#if defined(__x86_64__)
  // 6. Verify bundled tutorial/x86_64_asm_demo.s builds cleanly on x86_64 hosts with -g -no-pie.
  QString asmTutorialSrc = QStringLiteral("tutorial/x86_64_asm_demo.s");
  if (!QFileInfo::exists(asmTutorialSrc)) asmTutorialSrc = QStringLiteral("../tutorial/x86_64_asm_demo.s");
  QVERIFY2(QFileInfo::exists(asmTutorialSrc), qPrintable(asmTutorialSrc));
  const QString asmCc = BuildProfileManager::resolveCompilerExecutable(BuildProfileManager::SourceLanguage::Assembly);
  if (!asmCc.isEmpty()) {
    const QString outBin = wsTmp.filePath(QStringLiteral("x86_64_asm_demo"));
    QProcess ccProc;
    ccProc.start(asmCc, {QStringLiteral("-g"), QStringLiteral("-no-pie"),
                         QFileInfo(asmTutorialSrc).absoluteFilePath(),
                         QStringLiteral("-o"), outBin});
    QVERIFY2(ccProc.waitForFinished(15000), qPrintable(ccProc.errorString()));
    QCOMPARE(ccProc.exitStatus(), QProcess::NormalExit);
    QVERIFY2(ccProc.exitCode() == 0, qPrintable(QString::fromUtf8(ccProc.readAllStandardError())));
    QVERIFY(QFileInfo::exists(outBin));

    QProcess runProc;
    runProc.start(outBin, {});
    QVERIFY2(runProc.waitForFinished(5000), qPrintable(runProc.errorString()));
    QCOMPARE(runProc.exitStatus(), QProcess::NormalExit);
    QCOMPARE(runProc.exitCode(), 0);
    const QString stdoutText = QString::fromUtf8(runProc.readAllStandardOutput());
    QVERIFY2(stdoutText.contains(QStringLiteral("weighted_sum=185 (expected=205)")), qPrintable(stdoutText));
  }
#elif defined(__aarch64__)
  // 6. Verify bundled tutorial/armv8_asm_demo.s builds and runs cleanly on native aarch64 hosts.
  QString asmTutorialSrc = QStringLiteral("tutorial/armv8_asm_demo.s");
  if (!QFileInfo::exists(asmTutorialSrc)) asmTutorialSrc = QStringLiteral("../tutorial/armv8_asm_demo.s");
  QVERIFY2(QFileInfo::exists(asmTutorialSrc), qPrintable(asmTutorialSrc));
  const QString asmCc = BuildProfileManager::resolveCompilerExecutable(BuildProfileManager::SourceLanguage::Assembly);
  if (!asmCc.isEmpty()) {
    const QString outBin = wsTmp.filePath(QStringLiteral("armv8_asm_demo"));
    QProcess ccProc;
    ccProc.start(asmCc, {QStringLiteral("-g"),
                         QFileInfo(asmTutorialSrc).absoluteFilePath(),
                         QStringLiteral("-o"), outBin});
    QVERIFY2(ccProc.waitForFinished(15000), qPrintable(ccProc.errorString()));
    QCOMPARE(ccProc.exitStatus(), QProcess::NormalExit);
    QVERIFY2(ccProc.exitCode() == 0, qPrintable(QString::fromUtf8(ccProc.readAllStandardError())));
    QVERIFY(QFileInfo::exists(outBin));

    QProcess runProc;
    runProc.start(outBin, {});
    QVERIFY2(runProc.waitForFinished(5000), qPrintable(runProc.errorString()));
    QCOMPARE(runProc.exitStatus(), QProcess::NormalExit);
    QCOMPARE(runProc.exitCode(), 0);
    const QString stdoutText = QString::fromUtf8(runProc.readAllStandardOutput());
    QVERIFY2(stdoutText.contains(QStringLiteral("weighted_sum=185 (expected=205)")), qPrintable(stdoutText));
  }
#endif
}

void TestBuildProfiles::testMesonRootDiscoveryWalksUpFromNestedSubdir() {
  QTemporaryDir tmpDir;
  QVERIFY(tmpDir.isValid());

  const QString rootPath = QDir::cleanPath(tmpDir.path());
  const QString subPath = QDir::cleanPath(tmpDir.filePath(QStringLiteral("sub")));
  QVERIFY(QDir().mkpath(subPath));

  {
    QFile rootMeson(rootPath + QStringLiteral("/meson.build"));
    QVERIFY(rootMeson.open(QIODevice::WriteOnly | QIODevice::Text));
    rootMeson.write("# Top-level comment\n\nproject('demo', 'cpp')\nsubdir('sub')\n");
  }
  {
    QFile subMeson(subPath + QStringLiteral("/meson.build"));
    QVERIFY(subMeson.open(QIODevice::WriteOnly | QIODevice::Text));
    subMeson.write("# Nested target only\nexecutable('demo_sub', 'main.cpp')\n");
  }
  const QString subSrc = subPath + QStringLiteral("/main.cpp");
  {
    QFile src(subSrc);
    QVERIFY(src.open(QIODevice::WriteOnly | QIODevice::Text));
    src.write("int main() { return 0; }\n");
  }

  QCOMPARE(BuildProfileManager::findMesonProjectRoot(subPath), rootPath);
  QCOMPARE(BuildProfileManager::findMesonProjectRoot(subSrc), rootPath);
  QCOMPARE(BuildProfileManager::resolveProjectRoot(subSrc, subPath), rootPath);
}

void TestBuildProfiles::testDiagnosticParserAnsiFlushInterleavingLinkerAndDedup() {
  QTemporaryDir wsTmp;
  QVERIFY(wsTmp.isValid());

  // 1. ANSI-colored GCC/Clang and CMake error/warning lines.
  {
    const QString coloredLog = QStringLiteral(
        "\x1B[01m\x1B[Ksrc/main.cpp:10:5:\x1B[m\x1B[K \x1B[01;31m\x1B[Kerror:\x1B[m\x1B[K use of undeclared identifier 'x'\n"
        "\x1B[1msrc/main.cpp:14:2:\x1B[0m \x1B[1;35mwarning:\x1B[0m unused variable 'y'\n"
        "\x1B[31mCMake Error at CMakeLists.txt:27 (target_link_libraries):\x1B[0m\n"
        "  \x1B[33mCannot specify link libraries for target \"foo\"\x1B[0m\n");
    const auto diags = CompilerDiagnosticParser::parseOutput(coloredLog, wsTmp.path());
    QCOMPARE(diags.size(), 3);
    QCOMPARE(diags[0].filePath, QStringLiteral("src/main.cpp"));
    QCOMPARE(diags[0].line, 10);
    QCOMPARE(diags[0].column, 5);
    QCOMPARE(diags[0].severity, DiagnosticSeverity::Error);
    QVERIFY(diags[0].message.contains(QStringLiteral("undeclared identifier 'x'")));

    QCOMPARE(diags[1].line, 14);
    QCOMPARE(diags[1].column, 2);
    QCOMPARE(diags[1].severity, DiagnosticSeverity::Warning);

    QCOMPARE(diags[2].filePath, QStringLiteral("CMakeLists.txt"));
    QCOMPARE(diags[2].line, 27);
    QCOMPARE(diags[2].severity, DiagnosticSeverity::Error);
    QVERIFY(diags[2].message.contains(QStringLiteral("Cannot specify link libraries")));
  }

  // 2. feedChunk with an unterminated trailing line followed by flush().
  {
    CompilerDiagnosticParser parser(wsTmp.path());
    parser.feedChunk(QStringLiteral("src/tail.cpp:99:3: error: missing return statement\r"));
    QCOMPARE(parser.diagnostics().size(), 0);
    parser.flush();
    const auto diags = parser.diagnostics();
    QCOMPARE(diags.size(), 1);
    QCOMPARE(diags[0].filePath, QStringLiteral("src/tail.cpp"));
    QCOMPARE(diags[0].line, 99);
    QCOMPARE(diags[0].column, 3);
    QCOMPARE(diags[0].severity, DiagnosticSeverity::Error);
    QCOMPARE(diags[0].message, QStringLiteral("missing return statement"));
  }

  // 3. Parallel-build line interleaving resets stale GFortran location header.
  {
    const QString interleaved = QStringLiteral(
        "stencil.f90:7:12:\n"
        "In file included from other.hpp:4:\n"
        "Error: Unrelated error from another parallel job\n");
    const auto diags = CompilerDiagnosticParser::parseOutput(interleaved, wsTmp.path());
    QCOMPARE(diags.size(), 0);
  }

  // 4. Expanded linker diagnostics: ld.lld, lld, ld.gold, collect2, and ld (with and without file:line).
  {
    const QString linkLog = QStringLiteral(
        "/usr/bin/ld.lld: error: src/a.cpp:12: undefined reference to `foo()'\n"
        "ld.gold: src/b.cpp:25: multiple definition of `bar'\n"
        "ld.lld: error: undefined reference to `MPI_Init'\n"
        "collect2: error: cannot find -lfoo\n"
        "ld: multiple definition of `baz'\n"
        "lld: cannot find -lbar: No such file or directory\n");
    const auto diags = CompilerDiagnosticParser::parseOutput(linkLog, wsTmp.path());
    QCOMPARE(diags.size(), 6);
    QCOMPARE(diags[0].filePath, QStringLiteral("src/a.cpp"));
    QCOMPARE(diags[0].line, 12);
    QVERIFY(diags[0].message.startsWith(QStringLiteral("undefined reference to")));

    QCOMPARE(diags[1].filePath, QStringLiteral("src/b.cpp"));
    QCOMPARE(diags[1].line, 25);
    QVERIFY(diags[1].message.startsWith(QStringLiteral("multiple definition of")));

    QCOMPARE(diags[2].filePath, QString());
    QCOMPARE(diags[2].line, 1);
    QVERIFY(diags[2].message.startsWith(QStringLiteral("undefined reference to")));

    QCOMPARE(diags[3].filePath, QString());
    QVERIFY(diags[3].message.startsWith(QStringLiteral("cannot find -lfoo")));

    QCOMPARE(diags[4].filePath, QString());
    QVERIFY(diags[4].message.startsWith(QStringLiteral("multiple definition of")));

    QCOMPARE(diags[5].filePath, QString());
    QVERIFY(diags[5].message.startsWith(QStringLiteral("cannot find -lbar")));
  }

  // 5. O(1) duplicate suppression and preservation when severity or line differs (plus clear() reset).
  {
    CompilerDiagnosticParser parser(wsTmp.path());
    const QString dupLog = QStringLiteral(
        "src/dup.cpp:5:1: error: bad value\n"
        "src/dup.cpp:5:1: error: bad value\n"
        "src/dup.cpp:5:1: warning: bad value\n"
        "src/dup.cpp:6:1: error: bad value\n");
    parser.feedChunk(dupLog);
    parser.flush();
    QCOMPARE(parser.diagnostics().size(), 3);

    parser.clear();
    parser.feedChunk(QStringLiteral("src/dup.cpp:5:1: error: bad value"));
    parser.flush();
    QCOMPARE(parser.diagnostics().size(), 1);
  }
}

QTEST_MAIN(TestBuildProfiles)
#include "test_build_profiles.moc"
