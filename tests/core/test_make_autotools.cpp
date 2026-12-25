/**
 * @file test_make_autotools.cpp
 * @brief Unit and conditional live smoke tests for GNU Make & GNU Autotools detection,
 *        static/database Makefile parsing, Autotools `--help` & `config.status` parsing,
 *        recursive Make directory tracking in CompilerDiagnosticParser, trust-gate enforcement,
 *        workspace settings persistence, and Bear/compiledb command synthesis.
 */

#include "core/managers/ConfigManager.hpp"
#include "core/project/BuildProfileManager.hpp"
#include "core/project/MakeAutotoolsDetector.hpp"
#include "core/project/MakeAutotoolsRunner.hpp"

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

class TestMakeAutotools : public QObject {
  Q_OBJECT

 private slots:
  void testProjectDetectionAllStates();
  void testStaticMakefileParserIncludesCyclesAndVars();
  void testMakeDatabaseParserCapturedOutput();
  void testAutotoolsConfigureHelpAndConfigStatusParsers();
  void testRecursiveMakeDirectoryStackDiagnostics();
  void testTrustGateWorkspaceSettingsAndBearCommands();
  void testLiveMakeAndOptionalAutotoolsSmoke();
};

void TestMakeAutotools::testProjectDetectionAllStates() {
  QTemporaryDir tmp;
  QVERIFY(tmp.isValid());
  const QString root = tmp.path();

  // 1. Empty dir -> None
  const QString emptyDir = root + QStringLiteral("/empty");
  QVERIFY(QDir().mkpath(emptyDir));
  QCOMPARE(MakeAutotoolsDetector::detectProject(emptyDir, emptyDir).kind, MakeAutotoolsProjectKind::None);

  // 2. PlainMake (Makefile and GNUmakefile)
  const QString plainDir = root + QStringLiteral("/plain_make");
  writeTextFile(plainDir + QStringLiteral("/Makefile"), "all:\n\t@true\n");
  const auto plainDet = MakeAutotoolsDetector::detectProject(plainDir, plainDir);
  QCOMPARE(plainDet.kind, MakeAutotoolsProjectKind::PlainMake);
  QVERIFY(plainDet.makefilePath.endsWith(QStringLiteral("/Makefile")));

  const QString gnuDir = root + QStringLiteral("/gnu_make");
  writeTextFile(gnuDir + QStringLiteral("/GNUmakefile"), "all:\n\t@true\n");
  const auto gnuDet = MakeAutotoolsDetector::detectProject(gnuDir, gnuDir);
  QCOMPARE(gnuDet.kind, MakeAutotoolsProjectKind::PlainMake);
  QVERIFY(gnuDet.makefilePath.endsWith(QStringLiteral("/GNUmakefile")));

  // 3. AutotoolsUnconfigured (configure.ac only, no config.status)
  const QString autoUnconf = root + QStringLiteral("/auto_unconf");
  writeTextFile(autoUnconf + QStringLiteral("/configure.ac"), "AC_INIT([demo],[1.0])\nAC_CONFIG_SUBDIRS([submod])\nAC_OUTPUT\n");
  writeTextFile(autoUnconf + QStringLiteral("/Makefile.am"), "bin_PROGRAMS = demo\n");
  writeTextFile(autoUnconf + QStringLiteral("/submod/configure.ac"), "AC_INIT([sub],[1.0])\nAC_OUTPUT\n");
  const auto unconfDet = MakeAutotoolsDetector::detectProject(autoUnconf, autoUnconf);
  QCOMPARE(unconfDet.kind, MakeAutotoolsProjectKind::AutotoolsUnconfigured);
  QVERIFY(unconfDet.isOutOfTree);
  QVERIFY(unconfDet.hasConfigSubdirs);
  QCOMPARE(unconfDet.subprojectDirs.size(), 1);

  // 4. AutotoolsConfigured in-tree (config.status at root)
  const QString autoInTree = root + QStringLiteral("/auto_intree");
  writeTextFile(autoInTree + QStringLiteral("/configure.ac"), "AC_INIT([demo],[1.0])\nAC_OUTPUT\n");
  writeTextFile(autoInTree + QStringLiteral("/config.status"), "#!/bin/sh\n");
  writeTextFile(autoInTree + QStringLiteral("/Makefile"), "all:\n\t@true\n");
  const auto inTreeDet = MakeAutotoolsDetector::detectProject(autoInTree, autoInTree);
  QCOMPARE(inTreeDet.kind, MakeAutotoolsProjectKind::AutotoolsConfigured);
  QVERIFY(!inTreeDet.isOutOfTree);
  QVERIFY(inTreeDet.configStatusPath.endsWith(QStringLiteral("/config.status")));

  // 5. AutotoolsConfigured out-of-tree VPATH (build/config.status)
  const QString autoVpath = root + QStringLiteral("/auto_vpath");
  writeTextFile(autoVpath + QStringLiteral("/configure.ac"), "AC_INIT([demo],[1.0])\nAC_OUTPUT\n");
  writeTextFile(autoVpath + QStringLiteral("/build/config.status"), "#!/bin/sh\n");
  writeTextFile(autoVpath + QStringLiteral("/build/Makefile"), "all:\n\t@true\n");
  const auto vpathDet = MakeAutotoolsDetector::detectProject(autoVpath + QStringLiteral("/build"), autoVpath);
  QCOMPARE(vpathDet.kind, MakeAutotoolsProjectKind::AutotoolsConfigured);
  QVERIFY(vpathDet.isOutOfTree);
  QCOMPARE(QFileInfo(vpathDet.projectRoot).canonicalFilePath(), QFileInfo(autoVpath).canonicalFilePath());
  QCOMPARE(QFileInfo(vpathDet.buildDirectory).canonicalFilePath(),
           QFileInfo(autoVpath + QStringLiteral("/build")).canonicalFilePath());
}

void TestMakeAutotools::testStaticMakefileParserIncludesCyclesAndVars() {
  QTemporaryDir tmp;
  QVERIFY(tmp.isValid());
  const QString root = tmp.path();

  writeTextFile(root + QStringLiteral("/Makefile"),
                "CC ?= gcc\n"
                "CFLAGS := -O2 -g # optimization flags\n"
                "-include rules.mk\n"
                ".PHONY: all clean check\n"
                "%.o: %.c\n"
                "\t$(CC) -c $< -o $@\n"
                "all: app\n"
                "app: main.o util.o\n"
                "\t$(CC) $^ -o $@\n"
                "clean:\n"
                "\trm -f app *.o\n");
  writeTextFile(root + QStringLiteral("/rules.mk"),
                "LDFLAGS = -lm\n"
                "include cycle.mk\n"
                "check: app\n"
                "\t./app --test\n");
  writeTextFile(root + QStringLiteral("/cycle.mk"),
                "-include rules.mk\n"
                "extra_goal: all\n");

  const MakeParseResult res = MakeAutotoolsDetector::parseMakefileStatic(root + QStringLiteral("/Makefile"));
  QVERIFY(res.ok);
  QVERIFY(!res.fromIntrospection);
  QCOMPARE(res.includedFiles.size(), 2);

  auto findTarget = [&](const QString& name) -> const MakeTargetInfo* {
    for (const auto& t : res.targets) {
      if (t.name == name) return &t;
    }
    return nullptr;
  };
  auto findVar = [&](const QString& name) -> const MakeVariableInfo* {
    for (const auto& v : res.variables) {
      if (v.name == name) return &v;
    }
    return nullptr;
  };

  const auto* allT = findTarget(QStringLiteral("all"));
  const auto* appT = findTarget(QStringLiteral("app"));
  const auto* checkT = findTarget(QStringLiteral("check"));
  const auto* extraT = findTarget(QStringLiteral("extra_goal"));
  QVERIFY(allT != nullptr && allT->isPhony && allT->isStatic && allT->definingLine == 7);
  QVERIFY(appT != nullptr && !appT->isPhony && appT->prerequisites.contains(QStringLiteral("main.o")));
  QVERIFY(checkT != nullptr && checkT->isPhony && checkT->definingFile.endsWith(QStringLiteral("rules.mk")));
  QVERIFY(extraT != nullptr && extraT->definingFile.endsWith(QStringLiteral("cycle.mk")));
  QVERIFY(findTarget(QStringLiteral("%.o")) == nullptr);
  QVERIFY(findTarget(QStringLiteral(".PHONY")) == nullptr);

  const auto* ccVar = findVar(QStringLiteral("CC"));
  const auto* cflagsVar = findVar(QStringLiteral("CFLAGS"));
  const auto* ldVar = findVar(QStringLiteral("LDFLAGS"));
  QVERIFY(ccVar != nullptr && ccVar->value == QStringLiteral("gcc") && ccVar->definingLine == 1);
  QVERIFY(cflagsVar != nullptr && cflagsVar->value == QStringLiteral("-O2 -g"));
  QVERIFY(ldVar != nullptr && ldVar->value == QStringLiteral("-lm") && ldVar->definingFile.endsWith(QStringLiteral("rules.mk")));
}

void TestMakeAutotools::testMakeDatabaseParserCapturedOutput() {
  const QString sampleDb = QStringLiteral(
      "# GNU Make 4.4.1\n"
      "# Make data base, printed on Thu Dec 24 20:50:00 2026\n"
      "\n"
      "# Variables\n"
      "\n"
      "# makefile (from 'Makefile', line 2)\n"
      "CC = mpicc\n"
      "# makefile (from 'Makefile', line 3)\n"
      "CFLAGS := -O2 -g -Wall\n"
      "# default\n"
      "RM = rm -f\n"
      "\n"
      "# Files\n"
      "\n"
      "# Not a target:\n"
      "main.c:\n"
      "#  Implicit rule search has not been done.\n"
      "\n"
      ".PHONY: all clean test\n"
      "\n"
      "all: solver\n"
      "#  Phony target (prerequisite of .PHONY).\n"
      "#  recipe to execute (from 'Makefile', line 10):\n"
      "\t@echo built\n"
      "\n"
      "solver: main.o\n"
      "#  recipe to execute (from 'Makefile', line 14):\n"
      "\t$(CC) $(CFLAGS) -o $@ $^\n"
      "\n"
      "# Directories\n");

  const MakeParseResult res = MakeAutotoolsDetector::parseMakeDatabaseOutput(sampleDb, QStringLiteral("/work/proj"));
  QVERIFY(res.ok);
  QVERIFY(res.fromIntrospection);

  bool sawAll = false;
  bool sawSolver = false;
  bool sawMainC = false;
  for (const auto& t : res.targets) {
    if (t.name == QLatin1String("all")) {
      sawAll = true;
      QVERIFY(t.isPhony);
      QVERIFY(!t.isStatic);
      QCOMPARE(t.definingFile, QStringLiteral("/work/proj/Makefile"));
      QCOMPARE(t.definingLine, 10);
    } else if (t.name == QLatin1String("solver")) {
      sawSolver = true;
      QVERIFY(!t.isPhony);
      QCOMPARE(t.definingLine, 14);
      QCOMPARE(t.prerequisites, QStringList{QStringLiteral("main.o")});
    } else if (t.name == QLatin1String("main.c")) {
      sawMainC = true;
    }
  }
  QVERIFY(sawAll);
  QVERIFY(sawSolver);
  QVERIFY2(!sawMainC, "# Not a target: entries must be excluded");

  bool sawCc = false;
  bool sawRm = false;
  for (const auto& v : res.variables) {
    if (v.name == QLatin1String("CC")) {
      sawCc = true;
      QCOMPARE(v.value, QStringLiteral("mpicc"));
      QCOMPARE(v.definingLine, 2);
    } else if (v.name == QLatin1String("RM")) {
      sawRm = true;
    }
  }
  QVERIFY(sawCc);
  QVERIFY2(!sawRm, "Built-in # default variables should not clutter user variables");
}

void TestMakeAutotools::testAutotoolsConfigureHelpAndConfigStatusParsers() {
  const QString sampleHelp = QStringLiteral(
      "Configuration of demo 1.0:\n"
      "\n"
      "Optional Features:\n"
      "  --disable-option-checking  ignore unrecognized --enable/--with options\n"
      "  --disable-FEATURE       do not include FEATURE (same as --enable-FEATURE=no)\n"
      "  --enable-mpi            enable MPI parallel support\n"
      "  --enable-openmp=yes     enable OpenMP threading\n"
      "                          across solver loops\n"
      "\n"
      "Optional Packages:\n"
      "  --with-PACKAGE[=ARG]    use PACKAGE [ARG=yes]\n"
      "  --with-hdf5=DIR         path to HDF5 installation\n"
      "\n"
      "Some influential environment variables:\n"
      "  CC          C compiler command\n"
      "  CFLAGS      C compiler flags\n"
      "  PKG_CONFIG_PATH\n"
      "              directories to add to pkg-config's search path\n");

  const AutotoolsConfigureHelp help = MakeAutotoolsDetector::parseConfigureHelp(sampleHelp);
  QVERIFY(help.ok);
  QVERIFY(help.hasSubdirs);

  bool sawMpi = false;
  bool sawOmp = false;
  bool sawHdf5 = false;
  bool sawCc = false;
  for (const auto& o : help.options) {
    if (o.flag == QLatin1String("--enable-mpi")) {
      sawMpi = true;
      QCOMPARE(o.category, AutotoolsOptionCategory::Feature);
    } else if (o.flag == QLatin1String("--enable-openmp")) {
      sawOmp = true;
      QCOMPARE(o.argHint, QStringLiteral("=yes"));
      QVERIFY(o.description.contains(QStringLiteral("across solver loops")));
    } else if (o.flag == QLatin1String("--with-hdf5")) {
      sawHdf5 = true;
      QCOMPARE(o.category, AutotoolsOptionCategory::Package);
      QCOMPARE(o.argHint, QStringLiteral("=DIR"));
    } else if (o.flag == QLatin1String("CC")) {
      sawCc = true;
      QCOMPARE(o.category, AutotoolsOptionCategory::EnvVar);
    }
  }
  QVERIFY(sawMpi && sawOmp && sawHdf5 && sawCc);

  // config.status --config shell-quoted args preservation
  const QString sampleCfgStatus =
      QStringLiteral("'--prefix=/opt/hpc app' '--enable-mpi' 'CFLAGS=-O2 -g -Wall' 'CC=mpicc'");
  const QStringList parsed = MakeAutotoolsDetector::parseShellQuotedArgs(sampleCfgStatus);
  QCOMPARE(parsed.size(), 4);
  QCOMPARE(parsed[0], QStringLiteral("--prefix=/opt/hpc app"));
  QCOMPARE(parsed[1], QStringLiteral("--enable-mpi"));
  QCOMPARE(parsed[2], QStringLiteral("CFLAGS=-O2 -g -Wall"));
  QCOMPARE(parsed[3], QStringLiteral("CC=mpicc"));
}

void TestMakeAutotools::testRecursiveMakeDirectoryStackDiagnostics() {
  const QString log = QStringLiteral(
      "make[1]: Entering directory '/a/b'\n"
      "foo.c:12:5: error: undeclared identifier 'x'\n"
      "make[2]: Entering directory `/a/b/sub'\n"
      "bar.c:8:1: warning: unused variable 'tmp'\n"
      "make[2]: Leaving directory '/a/b/sub'\n"
      "baz.c:4:2: error: expected ';'\n"
      "make[1]: Leaving directory '/a/b'\n"
      "top.c:1:1: warning: top level warning\n");

  const auto diags = CompilerDiagnosticParser::parseOutput(log, QStringLiteral("/a"));
  QCOMPARE(diags.size(), 4);
  QCOMPARE(diags[0].filePath, QStringLiteral("/a/b/foo.c"));
  QCOMPARE(diags[0].line, 12);
  QCOMPARE(diags[0].column, 5);
  QCOMPARE(diags[0].severity, DiagnosticSeverity::Error);

  QCOMPARE(diags[1].filePath, QStringLiteral("/a/b/sub/bar.c"));
  QCOMPARE(diags[1].line, 8);
  QCOMPARE(diags[1].severity, DiagnosticSeverity::Warning);

  QCOMPARE(diags[2].filePath, QStringLiteral("/a/b/baz.c"));
  QCOMPARE(diags[2].line, 4);

  QCOMPARE(diags[3].filePath, QStringLiteral("top.c"));
  QCOMPARE(diags[3].line, 1);
}

void TestMakeAutotools::testTrustGateWorkspaceSettingsAndBearCommands() {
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
  ConfigManager::setConfigDirectoryOverride(cfgTmp.path());
  ConfigManager::instance().loadConfig();

  const QString wsRoot = wsTmp.path();
  writeTextFile(wsRoot + QStringLiteral("/Makefile"), ".PHONY: all\nall:\n\t@echo ok\n");
  writeTextFile(wsRoot + QStringLiteral("/configure.ac"), "AC_INIT([demo],[1.0])\nAC_OUTPUT\n");
  writeTextFile(wsRoot + QStringLiteral("/configure"), "#!/bin/sh\necho ok\n");
  writeTextFile(wsRoot + QStringLiteral("/config.status"), "#!/bin/sh\necho ok\n");

  // 1. Untrusted workspace MUST refuse every subprocess invocation while static parse works.
  QVERIFY(!ConfigManager::instance().isWorkspaceTrusted(wsRoot));
  const auto staticRes = MakeAutotoolsDetector::parseMakefileStatic(wsRoot + QStringLiteral("/Makefile"));
  QVERIFY(staticRes.ok && staticRes.targets.size() == 1);

  const auto introUntrusted = MakeAutotoolsRunner::introspectMakeDatabase(wsRoot, wsRoot);
  QVERIFY(!introUntrusted.ok);
  QVERIFY(introUntrusted.errorMessage.contains(QStringLiteral("untrusted"), Qt::CaseInsensitive));

  QString err;
  QCOMPARE(MakeAutotoolsRunner::probeTargetUpToDate(wsRoot, wsRoot, QStringLiteral("all"), QString(), {}, 2000, &err),
           MakeUpToDateStatus::Untrusted);

  const auto det = MakeAutotoolsDetector::detectProject(wsRoot, wsRoot);
  QVERIFY(MakeAutotoolsRunner::buildAutoreconfCommand(wsRoot, det, false, false, &err).program.isEmpty());
  QVERIFY(err.contains(QStringLiteral("untrusted"), Qt::CaseInsensitive));

  MakeAutotoolsWorkspaceSettings wsSettings;
  wsSettings.buildDirectory = QStringLiteral("build_vpath");
  wsSettings.activeGoal = QStringLiteral("all");
  wsSettings.jobs = 4;
  wsSettings.extraMakeVars = QStringLiteral("V=1 CFLAGS=\"-O2 -g\"");
  wsSettings.traceEnabled = true;
  wsSettings.configureArgs = QStringLiteral("--enable-mpi --prefix=/opt/demo");
  wsSettings.configureEnv.insert(QStringLiteral("CC"), QStringLiteral("mpicc"));

  QVERIFY(MakeAutotoolsRunner::buildConfigureCommand(wsRoot, det, wsSettings, {}, &err).program.isEmpty());
  QVERIFY(MakeAutotoolsRunner::buildConfigStatusRecheckCommand(wsRoot, det, &err).program.isEmpty());

  MakeAutotoolsToolAvailability fakeTools;
  fakeTools.hasBear = true;
  fakeTools.bearPath = QStringLiteral("/usr/bin/bear");
  fakeTools.bearVersion = QStringLiteral("bear 4.2.1");
  fakeTools.bearSupportsParseSh = MakeAutotoolsRunner::bearVersionSupportsParseSh(fakeTools.bearVersion);
  QVERIFY(fakeTools.bearSupportsParseSh);
  QVERIFY(!MakeAutotoolsRunner::bearVersionSupportsParseSh(QStringLiteral("bear 3.1.3")));
  QVERIFY(MakeAutotoolsRunner::buildCompileDbCommand(wsRoot, det, wsSettings, fakeTools, nullptr, &err).program.isEmpty());

  // 2. Settings round-trip in .gridlock/settings.toml preserves existing [project] table and omits trust keys.
  writeTextFile(wsRoot + QStringLiteral("/.gridlock/settings.toml"), "[project]\nprojectName = \"demo\"\n");
  QVERIFY(MakeAutotoolsDetector::saveWorkspaceSettings(wsRoot, wsSettings));
  const auto loaded = MakeAutotoolsDetector::loadWorkspaceSettings(wsRoot);
  QCOMPARE(loaded.buildDirectory, QStringLiteral("build_vpath"));
  QCOMPARE(loaded.activeGoal, QStringLiteral("all"));
  QCOMPARE(loaded.jobs, 4);
  QCOMPARE(loaded.extraMakeVars, QStringLiteral("V=1 CFLAGS=\"-O2 -g\""));
  QVERIFY(loaded.traceEnabled);
  QCOMPARE(loaded.configureEnv.value(QStringLiteral("CC")), QStringLiteral("mpicc"));
  QFile sf(wsRoot + QStringLiteral("/.gridlock/settings.toml"));
  QVERIFY(sf.open(QIODevice::ReadOnly | QIODevice::Text));
  const QString settingsText = QString::fromUtf8(sf.readAll());
  QVERIFY(settingsText.contains(QStringLiteral("projectName = 'demo'")) ||
          settingsText.contains(QStringLiteral("projectName = \"demo\"")));
  QVERIFY(!settingsText.contains(QStringLiteral("trusted_workspaces")));

  // 3. After trusting workspace in global config.toml, Bear / Bear 4.2+ dry-run / compiledb / missing-tool work cleanly.
  ConfigManager::instance().trustWorkspace(wsRoot);
  QVERIFY(ConfigManager::instance().isWorkspaceTrusted(wsRoot));

  QString dbPath;
  const auto bearSpec = MakeAutotoolsRunner::buildCompileDbCommand(wsRoot, det, wsSettings, fakeTools, &dbPath, &err);
  QCOMPARE(bearSpec.program, QStringLiteral("/usr/bin/bear"));
  QVERIFY(bearSpec.arguments.contains(QStringLiteral("--")));
  QVERIFY(dbPath.endsWith(QStringLiteral("/compile_commands.json")));

  wsSettings.bearDryRun = true;
  const auto drySpec = MakeAutotoolsRunner::buildCompileDbCommand(wsRoot, det, wsSettings, fakeTools, &dbPath, &err);
  QCOMPARE(drySpec.program, QStringLiteral("/bin/sh"));
  QVERIFY(drySpec.shellCommand.contains(QStringLiteral("parse-sh")));
  QVERIFY(drySpec.shellCommand.contains(QStringLiteral("semantic")));

  MakeAutotoolsToolAvailability compiledbOnly;
  compiledbOnly.hasCompiledb = true;
  compiledbOnly.compiledbPath = QStringLiteral("/usr/bin/compiledb");
  wsSettings.bearDryRun = false;
  const auto cdbSpec = MakeAutotoolsRunner::buildCompileDbCommand(wsRoot, det, wsSettings, compiledbOnly, &dbPath, &err);
  QCOMPARE(cdbSpec.program, QStringLiteral("/usr/bin/compiledb"));

  MakeAutotoolsToolAvailability noTools;
  const auto noneSpec = MakeAutotoolsRunner::buildCompileDbCommand(wsRoot, det, wsSettings, noTools, &dbPath, &err);
  QVERIFY(noneSpec.program.isEmpty());
  QVERIFY(err.contains(QStringLiteral("bear")) && err.contains(QStringLiteral("compiledb")));
}

void TestMakeAutotools::testLiveMakeAndOptionalAutotoolsSmoke() {
  const auto tools = MakeAutotoolsRunner::detectTools();
  if (!tools.hasMake) {
    QSKIP("GNU Make not installed on PATH; skipping live Make smoke test.");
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
  ConfigManager::setConfigDirectoryOverride(cfgTmp.path());
  ConfigManager::instance().loadConfig();

  const QString ws = wsTmp.path();
  ConfigManager::instance().trustWorkspace(ws);
  writeTextFile(ws + QStringLiteral("/input.txt"), "hello\n");
  writeTextFile(ws + QStringLiteral("/Makefile"),
                "OUT = stamp.out\n"
                ".PHONY: all clean\n"
                "all: $(OUT)\n"
                "$(OUT): input.txt\n"
                "\tcp input.txt $(OUT)\n"
                "clean:\n"
                "\trm -f $(OUT)\n");

  // 1. Live make -rRp -n introspection expands $(OUT) -> stamp.out
  const auto intro = MakeAutotoolsRunner::introspectMakeDatabase(ws, ws);
  QVERIFY2(intro.ok, qPrintable(intro.errorMessage));
  bool foundStamp = false;
  for (const auto& t : intro.targets) {
    if (t.name == QLatin1String("stamp.out")) foundStamp = true;
  }
  QVERIFY2(foundStamp, "make -rRp -n must expand $(OUT) into real target 'stamp.out'");

  // 2. make -q reports NeedsRebuild -> build -> make -q reports UpToDate
  QCOMPARE(MakeAutotoolsRunner::probeTargetUpToDate(ws, ws, QStringLiteral("stamp.out")),
           MakeUpToDateStatus::NeedsRebuild);
  const auto det = MakeAutotoolsDetector::detectProject(ws, ws);
  MakeAutotoolsWorkspaceSettings s;
  s.jobs = 2;
  const auto buildSpec = MakeAutotoolsRunner::buildMakeCommand(det, s, QStringLiteral("stamp.out"));
  QProcess proc;
  proc.setWorkingDirectory(buildSpec.workingDirectory);
  proc.start(buildSpec.program, buildSpec.arguments);
  QVERIFY(proc.waitForFinished(10000));
  QCOMPARE(proc.exitCode(), 0);
  QVERIFY(QFileInfo::exists(ws + QStringLiteral("/stamp.out")));
  QCOMPARE(MakeAutotoolsRunner::probeTargetUpToDate(ws, ws, QStringLiteral("stamp.out")),
           MakeUpToDateStatus::UpToDate);

  // 3. Optional live Autotools end-to-end (only when autoconf + automake + autoreconf are installed)
  if (tools.hasAutoreconf && tools.hasAutoconf && tools.hasAutomake) {
    QTemporaryDir autoTmp;
    QVERIFY(autoTmp.isValid());
    const QString aRoot = autoTmp.path();
    ConfigManager::instance().trustWorkspace(aRoot);
    writeTextFile(aRoot + QStringLiteral("/configure.ac"),
                  "AC_INIT([gridlock_demo],[1.0])\n"
                  "AM_INIT_AUTOMAKE([foreign])\n"
                  "AC_CONFIG_FILES([Makefile])\n"
                  "AC_OUTPUT\n");
    writeTextFile(aRoot + QStringLiteral("/Makefile.am"),
                  "all-local:\n"
                  "\t@echo autotools_ok > out.stamp\n");
    const auto aDet = MakeAutotoolsDetector::detectProject(aRoot, aRoot);
    QString err;
    const auto reconfSpec = MakeAutotoolsRunner::buildAutoreconfCommand(aRoot, aDet, false, false, &err);
    QVERIFY2(!reconfSpec.program.isEmpty(), qPrintable(err));
    QProcess p1;
    p1.setWorkingDirectory(reconfSpec.workingDirectory);
    p1.start(reconfSpec.program, reconfSpec.arguments);
    QVERIFY(p1.waitForFinished(20000) && p1.exitCode() == 0);

    const auto aDet2 = MakeAutotoolsDetector::detectProject(aRoot, aRoot);
    MakeAutotoolsWorkspaceSettings aSettings;
    aSettings.buildDirectory = QStringLiteral("build_vpath");
    const auto cfgSpec = MakeAutotoolsRunner::buildConfigureCommand(aRoot, aDet2, aSettings, {}, &err);
    QVERIFY2(!cfgSpec.program.isEmpty(), qPrintable(err));
    QProcess p2;
    p2.setWorkingDirectory(cfgSpec.workingDirectory);
    p2.start(cfgSpec.program, cfgSpec.arguments);
    QVERIFY(p2.waitForFinished(20000) && p2.exitCode() == 0);

    const auto aDet3 = MakeAutotoolsDetector::detectProject(aRoot, aRoot, QStringLiteral("build_vpath"));
    QCOMPARE(aDet3.kind, MakeAutotoolsProjectKind::AutotoolsConfigured);
    QVERIFY(aDet3.isOutOfTree);
  } else {
    qInfo() << "Autotools live smoke skipped: requires autoreconf + autoconf + automake on PATH.";
  }
}

}  // namespace

QTEST_MAIN(TestMakeAutotools)
#include "test_make_autotools.moc"
