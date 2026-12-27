/**
 * @file test_project_wizard_templates_and_lsp_log.cpp
 * @brief Headless verification of expanded ProjectScaffolder build systems/templates,
 *        ProjectWizard dynamic UI adaptation, and untrusted-workspace LSP warning deduplication.
 */

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGroupBox>
#include <QPlainTextEdit>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <sstream>
#include <string>

#include "../../src/core/lsp/ClangdLspClient.hpp"
#include "../../src/core/lsp/FortlsLspClient.hpp"
#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/core/project/ProjectScaffolder.hpp"
#include "../../src/core/project/providers/BuildSystemRegistry.hpp"
#include "../../src/core/project/providers/GenericScriptBuildProvider.hpp"
#include "../../src/core/utils/GridlockLog.hpp"
#include "../../src/ui/dialogs/project/ProjectWizard.hpp"

using namespace gridlock::core;
using namespace gridlock::ui::dialogs;

namespace {

int countOccurrences(const std::string& haystack, const std::string& needle) {
  if (needle.empty()) return 0;
  int count = 0;
  std::size_t pos = 0;
  while ((pos = haystack.find(needle, pos)) != std::string::npos) {
    ++count;
    pos += needle.size();
  }
  return count;
}

QString readTextFile(const QString& path) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return {};
  return QString::fromUtf8(f.readAll());
}

QVector<BuildSystemKind> comboBuildSystems(const QComboBox* combo) {
  QVector<BuildSystemKind> out;
  if (!combo) return out;
  out.reserve(combo->count());
  for (int i = 0; i < combo->count(); ++i) {
    out.push_back(static_cast<BuildSystemKind>(combo->itemData(i).toInt()));
  }
  return out;
}

}  // namespace

class ProjectWizardTemplatesAndLspLogTests : public QObject {
  Q_OBJECT

 private slots:
  void testScaffolderCpp23AllBuildSystems() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    ConfigManager::setConfigDirectoryOverride(cfgDir.path());
    auto restoreCfg = qScopeGuard([]() {
      ConfigManager::setConfigDirectoryOverride(QString());
      (void)ConfigManager::instance().reloadGlobalConfigStaged();
    });
    (void)ConfigManager::instance().reloadGlobalConfigStaged();

    struct Case {
      BuildSystemKind kind;
      QString dirName;
      QStringList expectedFiles;
      QString expectedProviderId;
    };

    const QVector<Case> cases = {
        {BuildSystemKind::CMake, QStringLiteral("cpp23_cmake"),
         {QStringLiteral("CMakeLists.txt"), QStringLiteral("src/main.cpp")},
         QStringLiteral("cmake")},
        {BuildSystemKind::Meson, QStringLiteral("cpp23_meson"),
         {QStringLiteral("meson.build"), QStringLiteral("src/main.cpp")},
         QStringLiteral("meson")},
        {BuildSystemKind::Bazel, QStringLiteral("cpp23_bazel"),
         {QStringLiteral("BUILD.bazel"), QStringLiteral("MODULE.bazel"), QStringLiteral("src/main.cpp")},
         QStringLiteral("bazel")},
        {BuildSystemKind::Ninja, QStringLiteral("cpp23_ninja"),
         {QStringLiteral("build.ninja"), QStringLiteral("src/main.cpp")},
         QStringLiteral("ninja")},
        {BuildSystemKind::Xmake, QStringLiteral("cpp23_xmake"),
         {QStringLiteral("xmake.lua"), QStringLiteral("src/main.cpp")},
         QStringLiteral("xmake")},
        {BuildSystemKind::Autotools, QStringLiteral("cpp23_autotools"),
         {QStringLiteral("configure.ac"), QStringLiteral("Makefile.am"), QStringLiteral("src/main.cpp")},
         QStringLiteral("autotools")},
        {BuildSystemKind::Make, QStringLiteral("cpp23_make"),
         {QStringLiteral("Makefile"), QStringLiteral("src/main.cpp")},
         QStringLiteral("make")},
        {BuildSystemKind::GenericScript, QStringLiteral("cpp23_generic"),
         {QStringLiteral("scripts/build.sh"), QStringLiteral(".gridlock/workspace.toml"),
          QStringLiteral("src/main.cpp")},
         QStringLiteral("generic_script")},
    };

    QTemporaryDir tmpRoot;
    QVERIFY(tmpRoot.isValid());

    for (const auto& c : cases) {
      const QString projRoot = QDir(tmpRoot.path()).filePath(c.dirName);
      ProjectScaffoldSpec spec;
      spec.templateId = ProjectTemplateId::Cpp23;
      spec.buildSystem = c.kind;
      spec.projectName = c.dirName;
      spec.projectRootDir = projRoot;
      spec.createGitIgnore = true;
      spec.generateSlurmBatchScript = false;

      const ProjectScaffoldResult res = ProjectScaffolder::scaffoldProject(spec);
      QVERIFY2(res.success, qPrintable(c.dirName + QStringLiteral(": ") + res.errorMessage));
      for (const QString& rel : c.expectedFiles) {
        QVERIFY2(QFileInfo::exists(QDir(projRoot).filePath(rel)),
                 qPrintable(c.dirName + QStringLiteral(" missing ") + rel));
      }

      const BuildDetectionMatch det =
          BuildSystemRegistry::instance().detectBest(projRoot, projRoot);
      QVERIFY2(det.matched, qPrintable(c.dirName + QStringLiteral(" not detected")));
      QCOMPARE(det.providerId, c.expectedProviderId);

      if (c.kind == BuildSystemKind::GenericScript) {
        const GenericBuildConfig gcfg = GenericScriptBuildProvider::loadConfig(projRoot);
        QVERIFY(gcfg.present);
        QCOMPARE(gcfg.program, QStringLiteral("scripts/build.sh"));
      }
      QVERIFY2(!ConfigManager::instance().isWorkspaceTrusted(projRoot),
               "Scaffolding must never auto-trust the newly generated workspace");
    }
  }

  void testScaffolderNewLanguageTemplatesAndSpackOverlay() {
    QTemporaryDir tmpRoot;
    QVERIFY(tmpRoot.isValid());

    // 1. Fortran Application (FPM) + spack.yaml overlay
    {
      const QString root = QDir(tmpRoot.path()).filePath(QStringLiteral("fort_solver"));
      ProjectScaffoldSpec spec;
      spec.templateId = ProjectTemplateId::FortranFpm;
      spec.buildSystem = BuildSystemKind::Fpm;
      spec.projectName = QStringLiteral("fort_solver");
      spec.projectRootDir = root;
      spec.generateSpackEnvironment = true;
      spec.generateSlurmBatchScript = false;

      const ProjectScaffoldResult res = ProjectScaffolder::scaffoldProject(spec);
      QVERIFY2(res.success, qPrintable(res.errorMessage));
      QVERIFY(QFileInfo::exists(QDir(root).filePath(QStringLiteral("fpm.toml"))));
      QVERIFY(QFileInfo::exists(QDir(root).filePath(QStringLiteral("app/main.f90"))));
      QVERIFY(QFileInfo::exists(QDir(root).filePath(QStringLiteral("src/fort_solver.f90"))));
      QVERIFY(QFileInfo::exists(QDir(root).filePath(QStringLiteral("test/check.f90"))));
      QVERIFY(QFileInfo::exists(QDir(root).filePath(QStringLiteral("spack.yaml"))));
      QVERIFY(readTextFile(QDir(root).filePath(QStringLiteral("spack.yaml")))
                  .contains(QStringLiteral("spack:")));

      const BuildDetectionMatch det = BuildSystemRegistry::instance().detectBest(root, root);
      QVERIFY(det.matched);
      QCOMPARE(det.providerId, QStringLiteral("fpm"));
    }

    // 2. Rust Application (Cargo) + spack.yaml overlay
    {
      const QString root = QDir(tmpRoot.path()).filePath(QStringLiteral("rust_app"));
      ProjectScaffoldSpec spec;
      spec.templateId = ProjectTemplateId::RustCargo;
      spec.buildSystem = BuildSystemKind::Cargo;
      spec.projectName = QStringLiteral("rust_app");
      spec.projectRootDir = root;
      spec.generateSpackEnvironment = true;

      const ProjectScaffoldResult res = ProjectScaffolder::scaffoldProject(spec);
      QVERIFY2(res.success, qPrintable(res.errorMessage));
      QVERIFY(QFileInfo::exists(QDir(root).filePath(QStringLiteral("Cargo.toml"))));
      QVERIFY(QFileInfo::exists(QDir(root).filePath(QStringLiteral("src/main.rs"))));
      QVERIFY(QFileInfo::exists(QDir(root).filePath(QStringLiteral("spack.yaml"))));

      const BuildDetectionMatch det = BuildSystemRegistry::instance().detectBest(root, root);
      QVERIFY(det.matched);
      QCOMPARE(det.providerId, QStringLiteral("cargo"));
    }

    // 3. Rust Application (Bazel)
    {
      const QString root = QDir(tmpRoot.path()).filePath(QStringLiteral("rust_bazel"));
      ProjectScaffoldSpec spec;
      spec.templateId = ProjectTemplateId::RustCargo;
      spec.buildSystem = BuildSystemKind::Bazel;
      spec.projectName = QStringLiteral("rust_bazel");
      spec.projectRootDir = root;

      const ProjectScaffoldResult res = ProjectScaffolder::scaffoldProject(spec);
      QVERIFY2(res.success, qPrintable(res.errorMessage));
      QVERIFY(QFileInfo::exists(QDir(root).filePath(QStringLiteral("BUILD.bazel"))));
      QVERIFY(QFileInfo::exists(QDir(root).filePath(QStringLiteral("MODULE.bazel"))));
      QVERIFY(QFileInfo::exists(QDir(root).filePath(QStringLiteral("src/main.rs"))));

      const BuildDetectionMatch det = BuildSystemRegistry::instance().detectBest(root, root);
      QVERIFY(det.matched);
      QCOMPARE(det.providerId, QStringLiteral("bazel"));
    }

    // 4. Odin Application
    {
      const QString root = QDir(tmpRoot.path()).filePath(QStringLiteral("odin_app"));
      ProjectScaffoldSpec spec;
      spec.templateId = ProjectTemplateId::OdinApp;
      spec.buildSystem = BuildSystemKind::Odin;
      spec.projectName = QStringLiteral("odin_app");
      spec.projectRootDir = root;

      const ProjectScaffoldResult res = ProjectScaffolder::scaffoldProject(spec);
      QVERIFY2(res.success, qPrintable(res.errorMessage));
      QVERIFY(QFileInfo::exists(QDir(root).filePath(QStringLiteral("ols.json"))));
      QVERIFY(QFileInfo::exists(QDir(root).filePath(QStringLiteral("src/main.odin"))));

      const BuildDetectionMatch det = BuildSystemRegistry::instance().detectBest(root, root);
      QVERIFY(det.matched);
      QCOMPARE(det.providerId, QStringLiteral("odin"));
    }

    // 5. Zig Application
    {
      const QString root = QDir(tmpRoot.path()).filePath(QStringLiteral("zig_app"));
      ProjectScaffoldSpec spec;
      spec.templateId = ProjectTemplateId::ZigApp;
      spec.buildSystem = BuildSystemKind::Zig;
      spec.projectName = QStringLiteral("zig_app");
      spec.projectRootDir = root;

      const ProjectScaffoldResult res = ProjectScaffolder::scaffoldProject(spec);
      QVERIFY2(res.success, qPrintable(res.errorMessage));
      QVERIFY(QFileInfo::exists(QDir(root).filePath(QStringLiteral("build.zig"))));
      QVERIFY(QFileInfo::exists(QDir(root).filePath(QStringLiteral("build.zig.zon"))));
      QVERIFY(QFileInfo::exists(QDir(root).filePath(QStringLiteral("src/main.zig"))));

      const BuildDetectionMatch det = BuildSystemRegistry::instance().detectBest(root, root);
      QVERIFY(det.matched);
      QCOMPARE(det.providerId, QStringLiteral("zig"));
    }
  }

  void testProjectWizardDynamicBuildSystemsAndNonMpiUi() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    ConfigManager::setConfigDirectoryOverride(cfgDir.path());
    auto restoreCfg = qScopeGuard([]() {
      ConfigManager::setConfigDirectoryOverride(QString());
      (void)ConfigManager::instance().reloadGlobalConfigStaged();
    });
    (void)ConfigManager::instance().reloadGlobalConfigStaged();

    ProjectWizard wizard;
    auto* buildCombo = wizard.findChild<QComboBox*>(QStringLiteral("wizardBuildSystemCombo"));
    auto* spackCheck = wizard.findChild<QCheckBox*>(QStringLiteral("wizardSpackEnvCheck"));
    auto* execGroup = wizard.findChild<QGroupBox*>(QStringLiteral("wizardExecutionGroup"));
    auto* mpiContainer = wizard.findChild<QWidget*>(QStringLiteral("wizardMpiControlsContainer"));
    auto* previewEdit = wizard.findChild<QPlainTextEdit*>(QStringLiteral("wizardFilesPreviewEdit"));

    QVERIFY(buildCombo != nullptr);
    QVERIFY(spackCheck != nullptr);
    QVERIFY(execGroup != nullptr);
    QVERIFY(mpiContainer != nullptr);
    QVERIFY(previewEdit != nullptr);

    // Default MPI C++ template keeps MPI controls visible and excludes Cargo/Odin/Zig/Fpm.
    wizard.setSelectedTemplate(ProjectTemplateId::MpiCpp);
    const QVector<BuildSystemKind> mpiSystems = comboBuildSystems(buildCombo);
    QVERIFY(mpiSystems.contains(BuildSystemKind::CMake));
    QVERIFY(mpiSystems.contains(BuildSystemKind::Meson));
    QVERIFY(mpiSystems.contains(BuildSystemKind::Bazel));
    QVERIFY(mpiSystems.contains(BuildSystemKind::Ninja));
    QVERIFY(mpiSystems.contains(BuildSystemKind::Xmake));
    QVERIFY(mpiSystems.contains(BuildSystemKind::Autotools));
    QVERIFY(mpiSystems.contains(BuildSystemKind::Make));
    QVERIFY(mpiSystems.contains(BuildSystemKind::SingleFile));
    QVERIFY(mpiSystems.contains(BuildSystemKind::GenericScript));
    QVERIFY(!mpiSystems.contains(BuildSystemKind::Cargo));
    QVERIFY(!mpiSystems.contains(BuildSystemKind::Odin));
    QVERIFY(!mpiSystems.contains(BuildSystemKind::Zig));
    QVERIFY(!mpiSystems.contains(BuildSystemKind::Fpm));
    QVERIFY(!mpiContainer->isHidden());
    QVERIFY(execGroup->title().contains(QStringLiteral("MPI")));
    QVERIFY(wizard.ranks() >= 2);
    QVERIFY(wizard.mpiLaunchCommand().contains(QStringLiteral("-np")));

    struct TemplateExpectation {
      ProjectTemplateId id;
      BuildSystemKind defaultBuild;
      QString expectedPreviewToken;
    };
    const QVector<TemplateExpectation> nonMpiTemplates = {
        {ProjectTemplateId::Cpp23, BuildSystemKind::CMake, QStringLiteral("CMakeLists.txt")},
        {ProjectTemplateId::FortranFpm, BuildSystemKind::Fpm, QStringLiteral("fpm.toml")},
        {ProjectTemplateId::RustCargo, BuildSystemKind::Cargo, QStringLiteral("Cargo.toml")},
        {ProjectTemplateId::OdinApp, BuildSystemKind::Odin, QStringLiteral("ols.json")},
        {ProjectTemplateId::ZigApp, BuildSystemKind::Zig, QStringLiteral("build.zig")},
    };

    for (const auto& exp : nonMpiTemplates) {
      wizard.setSelectedTemplate(exp.id);
      QCOMPARE(wizard.selectedBuildSystem(), exp.defaultBuild);
      QCOMPARE(comboBuildSystems(buildCombo),
               ProjectScaffolder::supportedBuildSystemsForTemplate(exp.id));
      QVERIFY2(mpiContainer->isHidden(),
               "Non-MPI template must hide MPI launcher/ranks/topology controls");
      QCOMPARE(execGroup->title(), QStringLiteral("Execution Settings"));
      QCOMPARE(wizard.ranks(), 1);
      const QString cmd = wizard.mpiLaunchCommand();
      QVERIFY2(!cmd.contains(QStringLiteral("mpiexec")) &&
                   !cmd.contains(QStringLiteral("mpirun")) &&
                   !cmd.contains(QStringLiteral("-np")),
               qPrintable(QStringLiteral("Unexpected MPI prefix in non-MPI command: ") + cmd));
      QVERIFY2(previewEdit->toPlainText().contains(exp.expectedPreviewToken),
               qPrintable(QStringLiteral("Preview missing ") + exp.expectedPreviewToken));
    }

    // Toggling spack.yaml updates both scaffoldSpec() and Generated Workspace Files preview.
    spackCheck->setChecked(false);
    QVERIFY(!wizard.scaffoldSpec().generateSpackEnvironment);
    QVERIFY(!previewEdit->toPlainText().contains(QStringLiteral("spack.yaml")));

    spackCheck->setChecked(true);
    QVERIFY(wizard.scaffoldSpec().generateSpackEnvironment);
    QVERIFY(previewEdit->toPlainText().contains(QStringLiteral("spack.yaml")));
  }

  void testUntrustedLspWarningDeduplication() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsA;
    QTemporaryDir wsB;
    QVERIFY(cfgDir.isValid());
    QVERIFY(wsA.isValid());
    QVERIFY(wsB.isValid());

    ConfigManager::setConfigDirectoryOverride(cfgDir.path());
    (void)ConfigManager::instance().reloadGlobalConfigStaged();
    ConfigManager::instance().setGlobalClangdPath(
        QStringLiteral("/nonexistent/gridlock-test-clangd"));

    const auto prevLevel = log::currentLogLevel();
    std::ostringstream clogCapture;
    std::streambuf* prevClogBuf = std::clog.rdbuf(clogCapture.rdbuf());
    log::setLogLevel(log::LogLevel::Warn);

    auto cleanup = qScopeGuard([prevLevel, prevClogBuf]() {
      std::clog.rdbuf(prevClogBuf);
      log::setLogLevel(prevLevel);
      ConfigManager::setConfigDirectoryOverride(QString());
      (void)ConfigManager::instance().reloadGlobalConfigStaged();
    });

    const QString rootA = QDir::cleanPath(wsA.path());
    const QString rootB = QDir::cleanPath(wsB.path());
    QVERIFY(!ConfigManager::instance().isWorkspaceTrusted(rootA));
    QVERIFY(!ConfigManager::instance().isWorkspaceTrusted(rootB));

    // 1. ClangdLspClient deduplicates repeated untrusted calls per canonical root.
    ClangdLspClient clangd;
    QSignalSpy clangdWarnSpy(&clangd, &ClangdLspClient::serverStatusWarning);
    for (int i = 0; i < 5; ++i) {
      QVERIFY(!clangd.start(rootA));
    }
    const std::string clangdNeedle = "Skipped clangd launch in untrusted workspace";
    QCOMPARE(countOccurrences(clogCapture.str(), clangdNeedle), 1);
    QCOMPARE(clangdWarnSpy.count(), 1);

    // Distinct untrusted root logs once more (total 2); revisiting rootA does not re-log.
    for (int i = 0; i < 3; ++i) {
      QVERIFY(!clangd.start(rootB));
    }
    QCOMPARE(countOccurrences(clogCapture.str(), clangdNeedle), 2);
    QVERIFY(!clangd.start(rootA));
    QCOMPARE(countOccurrences(clogCapture.str(), clangdNeedle), 2);

    // Trusting rootA clears its dedupe entry; revoking trust allows one fresh warning.
    ConfigManager::instance().trustWorkspace(rootA);
    QVERIFY(!clangd.start(rootA));
    ConfigManager::instance().revokeWorkspaceTrust(rootA);
    QVERIFY(!clangd.start(rootA));
    QVERIFY(!clangd.start(rootA));
    QCOMPARE(countOccurrences(clogCapture.str(), clangdNeedle), 3);

    // 2. FortlsLspClient deduplicates repeated untrusted calls per canonical root.
    FortlsLspClient fortls;
    fortls.setFortlsExecutableOverride(QStringLiteral("/nonexistent/gridlock-test-fortls"));
    const QString fileA = QDir(rootA).filePath(QStringLiteral("main.f90"));
    const QString fileB = QDir(rootB).filePath(QStringLiteral("main.f90"));
    for (int i = 0; i < 5; ++i) {
      fortls.syncDocument(fileA, QStringLiteral("program p\nend program p\n"));
    }
    const std::string fortlsNeedle = "Skipped fortls launch in untrusted workspace";
    QCOMPARE(countOccurrences(clogCapture.str(), fortlsNeedle), 1);

    for (int i = 0; i < 3; ++i) {
      fortls.syncDocument(fileB, QStringLiteral("program p\nend program p\n"));
    }
    QCOMPARE(countOccurrences(clogCapture.str(), fortlsNeedle), 2);
    fortls.syncDocument(fileA, QStringLiteral("program p\nend program p\n"));
    QCOMPARE(countOccurrences(clogCapture.str(), fortlsNeedle), 2);

    // Trusting rootA clears its dedupe entry; revoking trust allows one fresh warning.
    ConfigManager::instance().trustWorkspace(rootA);
    fortls.syncDocument(fileA, QStringLiteral("program p\nend program p\n"));
    ConfigManager::instance().revokeWorkspaceTrust(rootA);
    fortls.syncDocument(fileA, QStringLiteral("program p\nend program p\n"));
    fortls.syncDocument(fileA, QStringLiteral("program p\nend program p\n"));
    QCOMPARE(countOccurrences(clogCapture.str(), fortlsNeedle), 3);
  }
};

QTEST_MAIN(ProjectWizardTemplatesAndLspLogTests)
#include "test_project_wizard_templates_and_lsp_log.moc"
