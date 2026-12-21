/**
 * @file test_project_scaffolder.cpp
 * @brief Unit tests for ProjectScaffolder, HostToolchainInfo, and recursive .gridlock TOML creation.
 */

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/core/project/CustomProjectTemplateLoader.hpp"
#include "../../src/core/project/ProjectScaffolder.hpp"

namespace {

struct ScopedTestConfigEnv {
  QByteArray prevEnv;
  bool hadPrevEnv = false;
  QString prevWorkspace;
  gridlock::core::DebuggerSettings prevDebugger;
  QTemporaryDir tempConfigDir;

  ScopedTestConfigEnv() {
    hadPrevEnv = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    auto& cfg = gridlock::core::ConfigManager::instance();
    prevWorkspace = cfg.workspacePath();
    prevDebugger = cfg.debuggerSettings();
    if (tempConfigDir.isValid()) {
      qputenv("GRIDLOCK_TEST_CONFIG_DIR", tempConfigDir.path().toUtf8());
      QSettings::setDefaultFormat(QSettings::IniFormat);
      QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, tempConfigDir.path());
      cfg.loadConfig();
    }
  }

  ~ScopedTestConfigEnv() {
    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.setWorkspace(prevWorkspace);
    cfg.saveDebuggerSettings(prevDebugger);
    if (hadPrevEnv) {
      qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
    } else {
      qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    }
  }
};

void createFakeExecutable(const QString& dirPath, const QString& name) {
  const QString fullPath = QDir(dirPath).filePath(name);
  QFile f(fullPath);
  QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
  f.write("#!/bin/sh\nexit 0\n");
  f.close();
  QVERIFY(QFile::setPermissions(
      fullPath, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner |
                    QFileDevice::ReadGroup | QFileDevice::ExeGroup));
}

QString readUtf8File(const QString& path) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return QString();
  return QString::fromUtf8(f.readAll());
}

}  // namespace

class TestProjectScaffolder : public QObject {
  Q_OBJECT

 private slots:
  void testDetectHostToolchainHermeticAndOverrides() {
    ScopedTestConfigEnv env;
    using namespace gridlock::core;

    QTemporaryDir fakeBin;
    QVERIFY(fakeBin.isValid());
    for (const QString& tool : {QStringLiteral("mpicxx"), QStringLiteral("mpicc"),
                                QStringLiteral("mpifort"), QStringLiteral("mpirun"),
                                QStringLiteral("cmake"), QStringLiteral("ninja"),
                                QStringLiteral("gdb"), QStringLiteral("sbatch")}) {
      createFakeExecutable(fakeBin.path(), tool);
    }

    const HostToolchainInfo info = ProjectScaffolder::detectHostToolchain({fakeBin.path()});
    QCOMPARE(info.mpicxxPath, fakeBin.filePath(QStringLiteral("mpicxx")));
    QCOMPARE(info.mpiccPath, fakeBin.filePath(QStringLiteral("mpicc")));
    QCOMPARE(info.mpifortPath, fakeBin.filePath(QStringLiteral("mpifort")));
    QCOMPARE(info.mpirunPath, fakeBin.filePath(QStringLiteral("mpirun")));
    QCOMPARE(info.cmakePath, fakeBin.filePath(QStringLiteral("cmake")));
    QCOMPARE(info.ninjaPath, fakeBin.filePath(QStringLiteral("ninja")));
    QCOMPARE(info.gdbPath, fakeBin.filePath(QStringLiteral("gdb")));
    QCOMPARE(info.sbatchPath, fakeBin.filePath(QStringLiteral("sbatch")));
    QVERIFY(info.mesonPath.isEmpty());
    QVERIFY(info.hasCompilerForTemplate(ProjectTemplateId::MpiCpp));
    QVERIFY(info.hasCompilerForTemplate(ProjectTemplateId::MpiFortran));
    QVERIFY(info.hasBuildTool(BuildSystemKind::CMake));
    QVERIFY(!info.hasBuildTool(BuildSystemKind::Meson));
    QVERIFY(info.missingToolsFor(ProjectTemplateId::MpiCpp, BuildSystemKind::CMake).isEmpty());
    QVERIFY(info.missingToolsFor(ProjectTemplateId::MpiCpp, BuildSystemKind::Meson)
                .contains(QStringLiteral("meson")));

    // Verify system-mode probing honors custom executable paths configured in ConfigManager.
    QTemporaryDir customDir;
    QVERIFY(customDir.isValid());
    createFakeExecutable(customDir.path(), QStringLiteral("gdb"));
    auto ds = ConfigManager::instance().debuggerSettings();
    ds.gdbPath = customDir.filePath(QStringLiteral("gdb"));
    ConfigManager::instance().saveDebuggerSettings(ds);
    const HostToolchainInfo sysInfo = ProjectScaffolder::detectHostToolchain();
    QCOMPARE(sysInfo.gdbPath, customDir.filePath(QStringLiteral("gdb")));
  }

  void testScaffoldCreationTemplatesAndBuildSystems() {
    ScopedTestConfigEnv env;
    using namespace gridlock::core;

    QTemporaryDir sandbox;
    QVERIFY(sandbox.isValid());

    // 1. MpiCpp + CMake + nested non-existent directory + .gitignore + job.sbatch
    {
      ProjectScaffoldSpec spec;
      spec.templateId = ProjectTemplateId::MpiCpp;
      spec.buildSystem = BuildSystemKind::CMake;
      spec.projectName = QStringLiteral("Heat Solver 2D");
      spec.projectRootDir = sandbox.filePath(QStringLiteral("nested/projects/heat_solver"));
      spec.targetArguments = QStringLiteral("--nx 128 --steps 50");
      spec.mpiLauncher = QStringLiteral("mpirun");
      spec.mpiLauncherFamily = QStringLiteral("openmpi");
      spec.mpiExtraFlags = QStringLiteral("--bind-to core");
      spec.mpiRanks = 8;
      spec.createGitIgnore = true;
      spec.generateSlurmBatchScript = true;

      const auto previews = ProjectScaffolder::generatedFilePreview(spec);
      QCOMPARE(previews.size(), 5);

      const ProjectScaffoldResult res = ProjectScaffolder::scaffoldProject(spec);
      QVERIFY2(res.success, qPrintable(res.errorMessage));
      QVERIFY(QFileInfo::exists(res.primarySourcePath));
      QVERIFY(res.suggestedBreakpointLine > 0);

      const QString cppText = readUtf8File(res.primarySourcePath);
      QVERIFY(cppText.contains(QStringLiteral("MPI_Init")));
      QVERIFY(cppText.contains(QStringLiteral("MPI_Allreduce")));

      const QString cmakeText = readUtf8File(QDir(res.resolvedProjectRoot).filePath(QStringLiteral("CMakeLists.txt")));
      QVERIFY(cmakeText.contains(QStringLiteral("CMAKE_EXPORT_COMPILE_COMMANDS ON")));
      QVERIFY(cmakeText.contains(QStringLiteral("-g -O0")));
      QVERIFY(cmakeText.contains(QStringLiteral("MPI::MPI_CXX")));

      QVERIFY(QFileInfo::exists(QDir(res.resolvedProjectRoot).filePath(QStringLiteral(".gitignore"))));
      const QString sbatchPath = QDir(res.resolvedProjectRoot).filePath(QStringLiteral("job.sbatch"));
      QVERIFY(QFileInfo(sbatchPath).isExecutable());
      QVERIFY(readUtf8File(sbatchPath).contains(QStringLiteral("--ntasks=8")));

      const ProjectSettings ps = ConfigManager::instance().loadProjectSettings();
      QCOMPARE(ps.projectName, QStringLiteral("Heat Solver 2D"));
      QCOMPARE(ps.mpiRanks, 8);
      QCOMPARE(ps.mpiArgs, QStringLiteral("--bind-to core"));
      QCOMPARE(ps.targetArguments, QStringLiteral("--nx 128 --steps 50"));
      QVERIFY(QString::fromStdString(ps.targetBinary).endsWith(QStringLiteral("/build/heat_solver_2d")));
    }

    // 2. MpiC + Meson
    {
      ProjectScaffoldSpec spec;
      spec.templateId = ProjectTemplateId::MpiC;
      spec.buildSystem = BuildSystemKind::Meson;
      spec.projectName = QStringLiteral("ring_ping");
      spec.projectRootDir = sandbox.filePath(QStringLiteral("ring_ping"));
      spec.mpiRanks = 4;

      const ProjectScaffoldResult res = ProjectScaffolder::scaffoldProject(spec);
      QVERIFY2(res.success, qPrintable(res.errorMessage));
      QVERIFY(res.primarySourcePath.endsWith(QStringLiteral("/src/main.c")));
      QVERIFY(res.configuredTargetBinaryPath.endsWith(QStringLiteral("/builddir/ring_ping")));
      const QString mesonText = readUtf8File(QDir(res.resolvedProjectRoot).filePath(QStringLiteral("meson.build")));
      QVERIFY(mesonText.contains(QStringLiteral("c_std=c17")));
      QVERIFY(mesonText.contains(QStringLiteral("optimization=0")));
      QVERIFY(mesonText.contains(QStringLiteral("debug=true")));
    }

    // 3. MpiOpenMpCpp + Make
    {
      ProjectScaffoldSpec spec;
      spec.templateId = ProjectTemplateId::MpiOpenMpCpp;
      spec.buildSystem = BuildSystemKind::Make;
      spec.projectName = QStringLiteral("hybrid_jacobi");
      spec.projectRootDir = sandbox.filePath(QStringLiteral("hybrid_jacobi"));
      spec.mpiRanks = 2;

      const ProjectScaffoldResult res = ProjectScaffolder::scaffoldProject(spec);
      QVERIFY2(res.success, qPrintable(res.errorMessage));
      const QString srcText = readUtf8File(res.primarySourcePath);
      QVERIFY(srcText.contains(QStringLiteral("MPI_Init_thread")));
      QVERIFY(srcText.contains(QStringLiteral("#pragma omp parallel")));
      const QString makeText = readUtf8File(QDir(res.resolvedProjectRoot).filePath(QStringLiteral("Makefile")));
      QVERIFY(makeText.contains(QStringLiteral("-fopenmp")));
      QVERIFY(makeText.contains(QStringLiteral("-g -O0")));
    }

    // 4. MpiFortran + SingleFile
    {
      ProjectScaffoldSpec spec;
      spec.templateId = ProjectTemplateId::MpiFortran;
      spec.buildSystem = BuildSystemKind::SingleFile;
      spec.projectName = QStringLiteral("advect_f90");
      spec.projectRootDir = sandbox.filePath(QStringLiteral("advect_f90"));
      spec.createGitIgnore = false;
      spec.mpiRanks = 4;

      const ProjectScaffoldResult res = ProjectScaffolder::scaffoldProject(spec);
      QVERIFY2(res.success, qPrintable(res.errorMessage));
      QVERIFY(res.primarySourcePath.endsWith(QStringLiteral("/src/main.f90")));
      QVERIFY(res.configuredTargetBinaryPath.endsWith(QStringLiteral("/src/advect_f90")));
      QVERIFY(!QFileInfo::exists(QDir(res.resolvedProjectRoot).filePath(QStringLiteral("CMakeLists.txt"))));
      QVERIFY(!QFileInfo::exists(QDir(res.resolvedProjectRoot).filePath(QStringLiteral(".gitignore"))));
      const QString f90Text = readUtf8File(res.primarySourcePath);
      QVERIFY(f90Text.contains(QStringLiteral("program advect_f90")));
      QVERIFY(f90Text.contains(QStringLiteral("call MPI_Init")));
    }
  }

  void testImportExistingBinaryAndValidationGuards() {
    ScopedTestConfigEnv env;
    using namespace gridlock::core;

    QTemporaryDir sandbox;
    QVERIFY(sandbox.isValid());

    // 1. ImportExisting preserves user files and discovers Fortran entry source
    const QString importRoot = sandbox.filePath(QStringLiteral("existing_fortran_repo"));
    QVERIFY(QDir().mkpath(QDir(importRoot).filePath(QStringLiteral("src"))));
    const QString existingF90 = QDir(importRoot).filePath(QStringLiteral("src/ocean_model.F90"));
    const QByteArray originalPayload = "program ocean_model\n  implicit none\n  print *, 'hello'\nend program ocean_model\n";
    {
      QFile f(existingF90);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write(originalPayload);
    }

    ProjectScaffoldSpec importSpec;
    importSpec.templateId = ProjectTemplateId::ImportExisting;
    importSpec.projectName = QStringLiteral("OceanModel");
    importSpec.projectRootDir = importRoot;
    importSpec.mpiRanks = 16;

    const ProjectScaffoldResult importRes = ProjectScaffolder::scaffoldProject(importSpec);
    QVERIFY2(importRes.success, qPrintable(importRes.errorMessage));
    QCOMPARE(readUtf8File(existingF90).toUtf8(), originalPayload);
    QCOMPARE(QFileInfo(importRes.primarySourcePath).canonicalFilePath(),
             QFileInfo(existingF90).canonicalFilePath());
    QVERIFY(QFileInfo::exists(QDir(importRoot).filePath(QStringLiteral(".gridlock/settings.toml"))));
    QVERIFY(QFileInfo::exists(QDir(importRoot).filePath(QStringLiteral(".gridlock/workspace.toml"))));

    // 2. ExistingBinarySlurm validates binary existence and writes .gridlock + job.sbatch
    const QString binRoot = sandbox.filePath(QStringLiteral("slurm_bin_proj"));
    QVERIFY(QDir().mkpath(binRoot));
    createFakeExecutable(binRoot, QStringLiteral("solver_bin"));

    ProjectScaffoldSpec binSpec;
    binSpec.templateId = ProjectTemplateId::ExistingBinarySlurm;
    binSpec.projectName = QStringLiteral("SlurmSolver");
    binSpec.projectRootDir = binRoot;
    binSpec.targetBinaryPath = QDir(binRoot).filePath(QStringLiteral("solver_bin"));
    binSpec.generateSlurmBatchScript = true;
    binSpec.mpiRanks = 32;

    const ProjectScaffoldResult binRes = ProjectScaffolder::scaffoldProject(binSpec);
    QVERIFY2(binRes.success, qPrintable(binRes.errorMessage));
    QCOMPARE(binRes.configuredTargetBinaryPath, QDir(binRoot).filePath(QStringLiteral("solver_bin")));
    QVERIFY(QFileInfo::exists(QDir(binRoot).filePath(QStringLiteral("job.sbatch"))));

    // 3. Validation guards: traversal, non-empty overwrite protection, and recursive ConfigManager mkpath
    ProjectScaffoldSpec badNameSpec = binSpec;
    badNameSpec.projectName = QStringLiteral("../escape");
    QString err;
    QVERIFY(!ProjectScaffolder::validateSpec(badNameSpec, &err) && !err.isEmpty());

    ProjectScaffoldSpec overwriteSpec;
    overwriteSpec.templateId = ProjectTemplateId::MpiCpp;
    overwriteSpec.buildSystem = BuildSystemKind::SingleFile;
    overwriteSpec.projectName = QStringLiteral("collide");
    overwriteSpec.projectRootDir = sandbox.filePath(QStringLiteral("collide_dir"));
    QVERIFY(QDir().mkpath(QDir(overwriteSpec.projectRootDir).filePath(QStringLiteral("src"))));
    const QString preExistingMain = QDir(overwriteSpec.projectRootDir).filePath(QStringLiteral("src/main.cpp"));
    {
      QFile f(preExistingMain);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write("// user code\nint main() { return 0; }\n");
    }
    QString warn;
    QVERIFY(!ProjectScaffolder::validateSpec(overwriteSpec, &err, &warn));
    QVERIFY(!warn.isEmpty());
    overwriteSpec.allowNonEmptyDir = true;
    const ProjectScaffoldResult safeRes = ProjectScaffolder::scaffoldProject(overwriteSpec);
    QVERIFY2(safeRes.success, qPrintable(safeRes.errorMessage));
    QVERIFY(readUtf8File(preExistingMain).startsWith(QStringLiteral("// user code")));

    // Direct ConfigManager recursive .gridlock creation for brand-new workspace path
    const QString brandNewWs = sandbox.filePath(QStringLiteral("deep/uncreated/workspace"));
    auto& cfg = ConfigManager::instance();
    cfg.setWorkspace(brandNewWs);
    ProjectSettings ps;
    ps.projectName = QStringLiteral("DirectSaveTest");
    ps.mpiRanks = 6;
    cfg.saveProjectSettings(ps);
    QVERIFY(QFileInfo::exists(QDir(brandNewWs).filePath(QStringLiteral(".gridlock/settings.toml"))));
    QVERIFY(QFileInfo::exists(QDir(brandNewWs).filePath(QStringLiteral(".gridlock/workspace.toml"))));
  }

  void testMissingCompilerDiagnosticsAndInvalidSpecErrors() {
    ScopedTestConfigEnv env;
    using namespace gridlock::core;

    QTemporaryDir emptyBin;
    QVERIFY(emptyBin.isValid());

    const HostToolchainInfo emptyInfo = ProjectScaffolder::detectHostToolchain({emptyBin.path()});
    QCOMPARE(emptyInfo.preferredMpiLauncher(), QStringLiteral("mpirun"));
    QVERIFY(!emptyInfo.hasCompilerForTemplate(ProjectTemplateId::MpiCpp));
    QVERIFY(!emptyInfo.hasCompilerForTemplate(ProjectTemplateId::MpiC));
    QVERIFY(!emptyInfo.hasCompilerForTemplate(ProjectTemplateId::MpiOpenMpCpp));
    QVERIFY(!emptyInfo.hasCompilerForTemplate(ProjectTemplateId::MpiFortran));
    QVERIFY(emptyInfo.hasCompilerForTemplate(ProjectTemplateId::ImportExisting));
    QVERIFY(!emptyInfo.hasBuildTool(BuildSystemKind::CMake));
    QVERIFY(!emptyInfo.hasBuildTool(BuildSystemKind::Meson));
    QVERIFY(!emptyInfo.hasBuildTool(BuildSystemKind::Make));
    QVERIFY(emptyInfo.hasBuildTool(BuildSystemKind::SingleFile));

    const QStringList cppCmakeMissing =
        emptyInfo.missingToolsFor(ProjectTemplateId::MpiCpp, BuildSystemKind::CMake);
    QVERIFY(cppCmakeMissing.contains(QStringLiteral("mpicxx")));
    QVERIFY(cppCmakeMissing.contains(QStringLiteral("cmake")));
    QVERIFY(cppCmakeMissing.contains(QStringLiteral("ninja/make")));
    QVERIFY(cppCmakeMissing.contains(QStringLiteral("mpirun/mpiexec")));
    QVERIFY(cppCmakeMissing.contains(QStringLiteral("gdb")));

    const QStringList fortranMesonMissing =
        emptyInfo.missingToolsFor(ProjectTemplateId::MpiFortran, BuildSystemKind::Meson);
    QVERIFY(fortranMesonMissing.contains(QStringLiteral("mpifort")));
    QVERIFY(fortranMesonMissing.contains(QStringLiteral("meson")));
    QVERIFY(fortranMesonMissing.contains(QStringLiteral("ninja")));

    const QStringList cMakeMissing =
        emptyInfo.missingToolsFor(ProjectTemplateId::MpiC, BuildSystemKind::Make);
    QVERIFY(cMakeMissing.contains(QStringLiteral("mpicc")));
    QVERIFY(cMakeMissing.contains(QStringLiteral("make")));

    // Validation errors for empty project name, empty root directory, and missing target binary.
    QString err;
    ProjectScaffoldSpec badSpec;
    badSpec.projectName = QStringLiteral("   ");
    badSpec.projectRootDir = emptyBin.filePath(QStringLiteral("proj"));
    QVERIFY(!ProjectScaffolder::validateSpec(badSpec, &err) && !err.isEmpty());

    err.clear();
    badSpec.projectName = QStringLiteral("valid_app");
    badSpec.projectRootDir.clear();
    QVERIFY(!ProjectScaffolder::validateSpec(badSpec, &err) && !err.isEmpty());

    err.clear();
    badSpec.templateId = ProjectTemplateId::ExistingBinarySlurm;
    badSpec.projectRootDir = emptyBin.path();
    badSpec.targetBinaryPath = emptyBin.filePath(QStringLiteral("does_not_exist_elf"));
    QVERIFY(!ProjectScaffolder::validateSpec(badSpec, &err) && !err.isEmpty());
  }

  void testAsmX86_64AndArm64Templates() {
    ScopedTestConfigEnv env;
    using namespace gridlock::core;

    QTemporaryDir sandbox;
    QVERIFY(sandbox.isValid());

    // 1. x86-64 Assembly + Makefile
    {
      ProjectScaffoldSpec spec;
      spec.templateId = ProjectTemplateId::AsmX86_64;
      spec.buildSystem = BuildSystemKind::Make;
      spec.projectName = QStringLiteral("asm_x86_demo");
      spec.projectRootDir = sandbox.filePath(QStringLiteral("asm_x86_demo"));

      const ProjectScaffoldResult res = ProjectScaffolder::scaffoldProject(spec);
      QVERIFY2(res.success, qPrintable(res.errorMessage));
      QVERIFY(res.primarySourcePath.endsWith(QStringLiteral("/src/main.s")));
      QVERIFY(res.suggestedBreakpointLine > 0);

      const QString asmSrc = readUtf8File(res.primarySourcePath);
      QVERIFY(asmSrc.contains(QStringLiteral(".globl main")));
      QVERIFY(asmSrc.contains(QStringLiteral("%rax")));
      QVERIFY(asmSrc.contains(QStringLiteral("%rbx")));
      QVERIFY(asmSrc.contains(QStringLiteral("%rcx")));
      QVERIFY(asmSrc.contains(QStringLiteral("%rdx")));
      QVERIFY(!asmSrc.contains(QStringLiteral("%1")));

      const QString makefile = readUtf8File(QDir(res.resolvedProjectRoot).filePath(QStringLiteral("Makefile")));
      QVERIFY(makefile.contains(QStringLiteral("-g -no-pie")));
      QVERIFY(makefile.contains(QStringLiteral("src/main.s")));

      // Verify missingToolsFor does not require MPI tools for assembly templates.
      QTemporaryDir emptyBin;
      QVERIFY(emptyBin.isValid());
      const HostToolchainInfo emptyInfo = ProjectScaffolder::detectHostToolchain({emptyBin.path()});
      const QStringList asmMissing = emptyInfo.missingToolsFor(ProjectTemplateId::AsmX86_64, BuildSystemKind::Make);
      QVERIFY(asmMissing.contains(QStringLiteral("gcc/cc")));
      QVERIFY(!asmMissing.contains(QStringLiteral("mpirun/mpiexec")));

#if defined(__x86_64__) || defined(_M_X64)
      const QString gccPath = QStandardPaths::findExecutable(QStringLiteral("gcc"));
      if (!gccPath.isEmpty()) {
        const QString outBin = QDir(res.resolvedProjectRoot).filePath(QStringLiteral("asm_x86_bin"));
        QProcess cc;
        cc.start(gccPath, {QStringLiteral("-g"), QStringLiteral("-no-pie"), res.primarySourcePath,
                           QStringLiteral("-o"), outBin});
        QVERIFY(cc.waitForFinished(15000));
        QCOMPARE(cc.exitStatus(), QProcess::NormalExit);
        QCOMPARE(cc.exitCode(), 0);

        QProcess runProc;
        runProc.start(outBin);
        QVERIFY(runProc.waitForFinished(5000));
        QCOMPARE(runProc.exitStatus(), QProcess::NormalExit);
        QCOMPARE(runProc.exitCode(), 0);
      }
#endif
    }

    // 2. ARM64 / AArch64 Assembly + Makefile & CMake
    {
      ProjectScaffoldSpec spec;
      spec.templateId = ProjectTemplateId::AsmArm64;
      spec.buildSystem = BuildSystemKind::Make;
      spec.projectName = QStringLiteral("asm_arm64_demo");
      spec.projectRootDir = sandbox.filePath(QStringLiteral("asm_arm64_demo"));

      const ProjectScaffoldResult res = ProjectScaffolder::scaffoldProject(spec);
      QVERIFY2(res.success, qPrintable(res.errorMessage));
      QVERIFY(res.primarySourcePath.endsWith(QStringLiteral("/src/main.s")));
      QVERIFY(res.suggestedBreakpointLine > 0);

      const QString asmSrc = readUtf8File(res.primarySourcePath);
      QVERIFY(asmSrc.contains(QStringLiteral(".global main")));
      QVERIFY(asmSrc.contains(QStringLiteral("x0")));
      QVERIFY(asmSrc.contains(QStringLiteral("x1")));
      QVERIFY(asmSrc.contains(QStringLiteral("x2")));
      QVERIFY(asmSrc.contains(QStringLiteral("x3")));
      QVERIFY(!asmSrc.contains(QStringLiteral("%1")));

      const QString makefile = readUtf8File(QDir(res.resolvedProjectRoot).filePath(QStringLiteral("Makefile")));
      QVERIFY(makefile.contains(QStringLiteral("CROSS_COMPILE")));
      QVERIFY(makefile.contains(QStringLiteral("-g -no-pie")));

#if defined(__aarch64__) || defined(_M_ARM64)
      const QString gccPath = QStandardPaths::findExecutable(QStringLiteral("gcc"));
      if (!gccPath.isEmpty()) {
        const QString outBin = QDir(res.resolvedProjectRoot).filePath(QStringLiteral("asm_arm64_bin"));
        QProcess cc;
        cc.start(gccPath, {QStringLiteral("-g"), QStringLiteral("-no-pie"), res.primarySourcePath,
                           QStringLiteral("-o"), outBin});
        QVERIFY(cc.waitForFinished(15000));
        QCOMPARE(cc.exitStatus(), QProcess::NormalExit);
        QCOMPARE(cc.exitCode(), 0);

        QProcess runProc;
        runProc.start(outBin);
        QVERIFY(runProc.waitForFinished(5000));
        QCOMPARE(runProc.exitStatus(), QProcess::NormalExit);
        QCOMPARE(runProc.exitCode(), 0);
      }
#endif
    }
  }

  void testGlobalTomlTemplatesAndSecurity() {
    ScopedTestConfigEnv env;
    using namespace gridlock::core;

    const QString templatesDir = CustomProjectTemplateLoader::globalTemplatesDirectory();
    QVERIFY(QDir().mkpath(templatesDir));

    auto writeText = [](const QString& path, const QByteArray& content) {
      QFile f(path);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      QCOMPARE(f.write(content), content.size());
    };

    // Valid TOML template with [[files]] array and placeholder substitution.
    writeText(QDir(templatesDir).filePath(QStringLiteral("01_valid.toml")),
              "id = \"custom_cli_c\"\n"
              "name = \"Custom C CLI\"\n"
              "description = \"Minimal C CLI template\"\n"
              "category = \"Custom\"\n"
              "language = \"c\"\n"
              "entry_file = \"src/main.c\"\n"
              "target_binary = \"build/{{target_id}}\"\n\n"
              "[[files]]\n"
              "path = \"src/main.c\"\n"
              "content = \"// {{project_name}}\\nint main(void) { return 0; }\\n\"\n\n"
              "[[files]]\n"
              "path = \"README.md\"\n"
              "content = \"# {{project_name}} ({{target_id}})\\n\"\n");

    // Duplicate ID in a later-sorted file (must warn and keep first).
    writeText(QDir(templatesDir).filePath(QStringLiteral("02_dup.toml")),
              "id = \"custom_cli_c\"\n"
              "name = \"Duplicate Should Lose\"\n"
              "[files]\n"
              "\"a.txt\" = \"dup\"\n");

    // Reserved built-in ID collision (must warn and skip).
    writeText(QDir(templatesDir).filePath(QStringLiteral("03_reserved.toml")),
              "id = \"asm_x86_64\"\n"
              "name = \"Shadow Builtin\"\n"
              "[files]\n"
              "\"a.txt\" = \"shadow\"\n");

    // Malformed TOML (must produce non-fatal warning and not break valid templates).
    writeText(QDir(templatesDir).filePath(QStringLiteral("04_broken.toml")),
              "id = \"broken\nname = [unterminated");

    // Path traversal template (must be rejected during validation/scaffolding).
    writeText(QDir(templatesDir).filePath(QStringLiteral("05_traversal.toml")),
              "id = \"bad_traversal\"\n"
              "name = \"Bad Traversal\"\n"
              "[[files]]\n"
              "path = \"../escape.txt\"\n"
              "content = \"escaped\"\n");

    const CustomTemplateLoadReport report = CustomProjectTemplateLoader::loadTemplatesFromDirectory();
    QVERIFY(report.warnings.size() >= 3);
    bool foundValid = false;
    bool foundTraversal = false;
    for (const auto& t : report.templates) {
      if (t.id == QStringLiteral("custom_cli_c")) {
        foundValid = true;
        QCOMPARE(t.name, QStringLiteral("Custom C CLI"));
      }
      if (t.id == QStringLiteral("bad_traversal")) foundTraversal = true;
      QVERIFY(t.id != QStringLiteral("asm_x86_64"));
    }
    QVERIFY(foundValid);
    QVERIFY(!foundTraversal);

    // Scaffold valid TOML template.
    QTemporaryDir sandbox;
    QVERIFY(sandbox.isValid());
    ProjectScaffoldSpec spec;
    spec.templateId = ProjectTemplateId::Custom;
    spec.customTemplateId = QStringLiteral("custom_cli_c");
    spec.projectName = QStringLiteral("My Tool");
    spec.projectRootDir = sandbox.filePath(QStringLiteral("my_tool"));

    const ProjectScaffoldResult res = ProjectScaffolder::scaffoldProject(spec);
    QVERIFY2(res.success, qPrintable(res.errorMessage));
    QVERIFY(res.primarySourcePath.endsWith(QStringLiteral("/src/main.c")));
    QVERIFY(readUtf8File(res.primarySourcePath).contains(QStringLiteral("// My Tool")));
    QVERIFY(readUtf8File(QDir(res.resolvedProjectRoot).filePath(QStringLiteral("README.md")))
                .contains(QStringLiteral("# My Tool (my_tool)")));

    // Reject path traversal template at load, validation, and direct render layers.
    ProjectScaffoldSpec badSpec;
    badSpec.templateId = ProjectTemplateId::Custom;
    badSpec.customTemplateId = QStringLiteral("bad_traversal");
    badSpec.projectName = QStringLiteral("BadProj");
    badSpec.projectRootDir = sandbox.filePath(QStringLiteral("bad_proj"));
    QString err;
    QVERIFY(!ProjectScaffolder::validateSpec(badSpec, &err));
    QVERIFY(!err.isEmpty());
    QVERIFY(!QFileInfo::exists(sandbox.filePath(QStringLiteral("escape.txt"))));

    CustomProjectTemplate memTraversal;
    memTraversal.id = QStringLiteral("mem_traversal");
    memTraversal.name = QStringLiteral("Mem Traversal");
    memTraversal.staticFiles.append({QStringLiteral("../escape.txt"), QStringLiteral("bad"), QString(), false});
    QList<ScaffoldedFilePreview> rendered;
    QString renderErr;
    QVERIFY(!CustomProjectTemplateLoader::renderTemplateFiles(
        memTraversal, {QStringLiteral("BadProj"), QStringLiteral("bad_proj"), sandbox.path(), QString()},
        &rendered, &renderErr));
    QVERIFY(!renderErr.isEmpty());

    // Direct path validator checks.
    QVERIFY(!CustomProjectTemplateLoader::validateSafeRelativeOutputPath(QStringLiteral("/tmp/escape.txt")));
    QVERIFY(!CustomProjectTemplateLoader::validateSafeRelativeOutputPath(QStringLiteral("../escape.txt")));
    QVERIFY(CustomProjectTemplateLoader::validateSafeRelativeOutputPath(QStringLiteral("src/main.c")));
  }

  void testGlobalLuaTemplateHandling() {
    ScopedTestConfigEnv env;
    using namespace gridlock::core;

    const QString templatesDir = CustomProjectTemplateLoader::globalTemplatesDirectory();
    QVERIFY(QDir().mkpath(templatesDir));

    auto writeText = [](const QString& path, const QByteArray& content) {
      QFile f(path);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      QCOMPARE(f.write(content), content.size());
    };

    writeText(QDir(templatesDir).filePath(QStringLiteral("01_toml_ok.toml")),
              "id = \"toml_fallback_ok\"\n"
              "name = \"TOML Still Loads\"\n"
              "[[files]]\n"
              "path = \"hello.txt\"\n"
              "content = \"Hello {{project_name}}\\n\"\n");

    writeText(QDir(templatesDir).filePath(QStringLiteral("02_lua_gen.lua")),
              "return {\n"
              "  id = 'lua_dynamic_demo',\n"
              "  name = 'Lua Dynamic Demo',\n"
              "  category = 'Custom',\n"
              "  entry_file = 'src/app.txt',\n"
              "  generate = function(ctx)\n"
              "    return {\n"
              "      { path = 'src/app.txt', content = 'Project=' .. ctx.project_name .. ' Target=' .. ctx.target_id .. '\\n' }\n"
              "    }\n"
              "  end\n"
              "}\n");

    writeText(QDir(templatesDir).filePath(QStringLiteral("03_lua_broken.lua")),
              "this is not valid lua syntax ((((");

    const CustomTemplateLoadReport report = CustomProjectTemplateLoader::loadTemplatesFromDirectory();
    bool hasToml = false;
    bool hasLua = false;
    for (const auto& t : report.templates) {
      if (t.id == QStringLiteral("toml_fallback_ok")) hasToml = true;
      if (t.id == QStringLiteral("lua_dynamic_demo")) hasLua = true;
    }
    QVERIFY(hasToml);
    QVERIFY(!report.warnings.isEmpty());

#if defined(GRIDLOCK_HAS_LUA) && GRIDLOCK_HAS_LUA
    QVERIFY(hasLua);
    QTemporaryDir sandbox;
    QVERIFY(sandbox.isValid());
    ProjectScaffoldSpec spec;
    spec.templateId = ProjectTemplateId::Custom;
    spec.customTemplateId = QStringLiteral("lua_dynamic_demo");
    spec.projectName = QStringLiteral("Lua App");
    spec.projectRootDir = sandbox.filePath(QStringLiteral("lua_app"));
    const ProjectScaffoldResult res = ProjectScaffolder::scaffoldProject(spec);
    QVERIFY2(res.success, qPrintable(res.errorMessage));
    QCOMPARE(readUtf8File(res.primarySourcePath), QStringLiteral("Project=Lua App Target=lua_app\n"));
#else
    QVERIFY(!hasLua);
#endif
  }
};

QTEST_MAIN(TestProjectScaffolder)
#include "test_project_scaffolder.moc"
