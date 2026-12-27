/**
 * @file test_open_project_from_build_file.cpp
 * @brief Headless unit and UI tests for opening a project by selecting its main build file:
 *        dynamic BuildSystemRegistry filter generation (including ABI v2.2 plugin markers),
 *        project-root resolution (nested BUILD.bazel, .gridlock/workspace.toml, error paths),
 *        File menu hygiene, workspace trust preservation, recent workspaces dedup, and
 *        in-workspace drag-and-drop safety.
 */

#include "ScopedEnvGuard.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/project/ProjectBuildFileResolver.hpp"
#include "core/project/providers/BuildSystemRegistry.hpp"
#include "core/project/providers/IBuildSystemProvider.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMenu>
#include <QMenuBar>
#include <QScopeGuard>
#include <QSet>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <memory>

namespace {

using gridlock::core::BuildContext;
using gridlock::core::BuildCommandSpec;
using gridlock::core::BuildDetectionMatch;
using gridlock::core::BuildSystemRegistry;
using gridlock::core::IBuildSystemProvider;
using gridlock::core::ProjectBuildFileResolver;
using gridlock::core::ProjectFileSnapshot;

class SyntheticToyPluginProvider final : public IBuildSystemProvider {
 public:
  QString id() const override { return QStringLiteral("toy_plugin"); }
  QString displayName() const override { return QStringLiteral("ToyBuild"); }
  int precedence() const override { return 120; }
  QStringList manifestMarkers() const override { return {QStringLiteral("Toyfile")}; }
  BuildDetectionMatch detect(const QString& dir, const ProjectFileSnapshot& snapshot) const override {
    BuildDetectionMatch m;
    if (!snapshot.dirHasFile(dir, QStringLiteral("Toyfile"))) return m;
    m.matched = true;
    m.providerId = id();
    m.displayName = displayName();
    m.projectRoot = snapshot.normalizePath(dir);
    m.manifestPath = QDir(m.projectRoot).filePath(QStringLiteral("Toyfile"));
    m.precedence = precedence();
    return m;
  }
  QVector<BuildCommandSpec> buildSteps(const BuildContext&) const override { return {}; }
  QVector<BuildCommandSpec> cleanSteps(const BuildContext&) const override { return {}; }
};

bool writeTextFile(const QString& path, const QByteArray& content) {
  QFileInfo fi(path);
  QDir().mkpath(fi.absolutePath());
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  f.write(content);
  return true;
}

QString canonicalDirPath(const QString& path) {
  const QFileInfo fi(path);
  return !fi.canonicalFilePath().isEmpty() ? fi.canonicalFilePath() : QDir::cleanPath(fi.absoluteFilePath());
}

}  // namespace

class TestOpenProjectFromBuildFile : public QObject {
  Q_OBJECT

 private slots:
  void testBuildFileFilterIncludesAllProvidersAndDynamicPluginMarkers() {
    auto& reg = BuildSystemRegistry::instance();
    const QString filter = ProjectBuildFileResolver::buildProjectFileNameFilter(reg);
    QVERIFY2(!filter.isEmpty(), "Project build-file filter must not be empty");

    const QStringList parts = filter.split(QStringLiteral(";;"), Qt::SkipEmptyParts);
    QVERIFY(parts.size() >= 10);
    QVERIFY2(parts.first().startsWith(QStringLiteral("All Supported Build Files (")), qPrintable(parts.first()));
    QCOMPARE(parts.last(), QStringLiteral("All Files (*)"));

    const int lp = parts.first().indexOf(QLatin1Char('('));
    const int rp = parts.first().lastIndexOf(QLatin1Char(')'));
    QVERIFY(lp >= 0 && rp > lp);
    const QStringList allPatterns =
        parts.first().mid(lp + 1, rp - lp - 1).split(QLatin1Char(' '), Qt::SkipEmptyParts);

    // Zero duplicate tokens inside All Supported Build Files.
    QSet<QString> seen;
    for (const QString& pat : allPatterns) {
      QVERIFY2(!seen.contains(pat), qPrintable(QStringLiteral("Duplicate marker in filter: %1").arg(pat)));
      seen.insert(pat);
    }

    for (const QString& expected : {
             QStringLiteral("CMakeLists.txt"),
             QStringLiteral("meson.build"),
             QStringLiteral("MODULE.bazel"),
             QStringLiteral("WORKSPACE"),
             QStringLiteral("WORKSPACE.bazel"),
             QStringLiteral("BUILD.bazel"),
             QStringLiteral("BUILD"),
             QStringLiteral("Makefile"),
             QStringLiteral("GNUmakefile"),
             QStringLiteral("makefile"),
             QStringLiteral("configure.ac"),
             QStringLiteral("build.ninja"),
             QStringLiteral("fpm.toml"),
             QStringLiteral("xmake.lua"),
             QStringLiteral("Cargo.toml"),
             QStringLiteral("ols.json"),
             QStringLiteral("build.zig"),
             QStringLiteral("build.zig.zon"),
             QStringLiteral("spack.yaml"),
             QStringLiteral("workspace.toml"),
         }) {
      QVERIFY2(seen.contains(expected), qPrintable(QStringLiteral("Missing expected marker: %1").arg(expected)));
    }

    // Dynamic C99 ABI v2.2 plugin provider registration/unregistration updates filter cleanly.
    const auto cleanupPlugin = qScopeGuard([&reg]() { (void)reg.unregisterProvider(QStringLiteral("toy_plugin")); });
    QVERIFY(reg.registerProvider(std::make_shared<SyntheticToyPluginProvider>()));
    const QString withPlugin = ProjectBuildFileResolver::buildProjectFileNameFilter(reg);
    QVERIFY(withPlugin.contains(QStringLiteral("Toyfile")));
    QVERIFY(withPlugin.contains(QStringLiteral("ToyBuild (Toyfile)")));

    QVERIFY(reg.unregisterProvider(QStringLiteral("toy_plugin")));
    const QString withoutPlugin = ProjectBuildFileResolver::buildProjectFileNameFilter(reg);
    QVERIFY(!withoutPlugin.contains(QStringLiteral("Toyfile")));
  }

  void testResolveProjectRootForBuiltinNestedWorkspaceTomlAndInvalidPaths() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString base = canonicalDirPath(tmp.path());

    // 1. CMake project root.
    const QString cmakeDir = QDir(base).filePath(QStringLiteral("cmake_proj"));
    const QString cmakeFile = QDir(cmakeDir).filePath(QStringLiteral("CMakeLists.txt"));
    QVERIFY(writeTextFile(cmakeFile, "cmake_minimum_required(VERSION 3.20)\nproject(demo)\n"));
    const auto cmakeRes = ProjectBuildFileResolver::resolveProjectFromBuildFile(cmakeFile);
    QVERIFY2(cmakeRes.ok, qPrintable(cmakeRes.errorMessage));
    QCOMPARE(cmakeRes.projectRoot, canonicalDirPath(cmakeDir));
    QCOMPARE(cmakeRes.matchedProviderId, QStringLiteral("cmake"));

    // 2. Cargo project root.
    const QString cargoDir = QDir(base).filePath(QStringLiteral("cargo_proj"));
    const QString cargoFile = QDir(cargoDir).filePath(QStringLiteral("Cargo.toml"));
    QVERIFY(writeTextFile(cargoFile, "[package]\nname = \"demo\"\nversion = \"0.1.0\"\n"));
    const auto cargoRes = ProjectBuildFileResolver::resolveProjectFromBuildFile(cargoFile);
    QVERIFY2(cargoRes.ok, qPrintable(cargoRes.errorMessage));
    QCOMPARE(cargoRes.projectRoot, canonicalDirPath(cargoDir));
    QCOMPARE(cargoRes.matchedProviderId, QStringLiteral("cargo"));

    // 3. Nested Bazel sub/BUILD.bazel walks up to enclosing MODULE.bazel root.
    const QString bazelDir = QDir(base).filePath(QStringLiteral("bazel_proj"));
    QVERIFY(writeTextFile(QDir(bazelDir).filePath(QStringLiteral("MODULE.bazel")), "module(name = \"demo\")\n"));
    const QString subBuild = QDir(bazelDir).filePath(QStringLiteral("sub/BUILD.bazel"));
    QVERIFY(writeTextFile(subBuild, "cc_library(name = \"lib\")\n"));
    const auto bazelRes = ProjectBuildFileResolver::resolveProjectFromBuildFile(subBuild);
    QVERIFY2(bazelRes.ok, qPrintable(bazelRes.errorMessage));
    QCOMPARE(bazelRes.projectRoot, canonicalDirPath(bazelDir));
    QCOMPARE(bazelRes.matchedProviderId, QStringLiteral("bazel"));

    // 4. .gridlock/workspace.toml resolves to parent project root, never .gridlock/.
    const QString glDir = QDir(base).filePath(QStringLiteral("gl_proj"));
    const QString glToml = QDir(glDir).filePath(QStringLiteral(".gridlock/workspace.toml"));
    QVERIFY(writeTextFile(glToml, "[workspace]\nwatchExpressions = []\n"));
    const auto glRes = ProjectBuildFileResolver::resolveProjectFromBuildFile(glToml);
    QVERIFY2(glRes.ok, qPrintable(glRes.errorMessage));
    QCOMPARE(glRes.projectRoot, canonicalDirPath(glDir));
    QVERIFY(!glRes.projectRoot.endsWith(QStringLiteral(".gridlock")));

    // 5. Missing file, directory path, and broken symlink are rejected cleanly.
    const auto missingRes = ProjectBuildFileResolver::resolveProjectFromBuildFile(
        QDir(base).filePath(QStringLiteral("does_not_exist/CMakeLists.txt")));
    QVERIFY(!missingRes.ok);
    QVERIFY(!missingRes.errorMessage.isEmpty());

    const auto dirRes = ProjectBuildFileResolver::resolveProjectFromBuildFile(cmakeDir);
    QVERIFY(!dirRes.ok);
    QVERIFY(!dirRes.errorMessage.isEmpty());

    const QString brokenLink = QDir(base).filePath(QStringLiteral("broken_CMakeLists.txt"));
    QVERIFY(QFile::link(QDir(base).filePath(QStringLiteral("nonexistent_target")), brokenLink));
    const auto brokenRes = ProjectBuildFileResolver::resolveProjectFromBuildFile(brokenLink);
    QVERIFY(!brokenRes.ok);
    QVERIFY(!brokenRes.errorMessage.isEmpty());
  }

  void testMainWindowOpenProjectFromBuildFileTrustGateRecentDedupAndDropSafety() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsRoot;
    QVERIFY(cfgDir.isValid());
    QVERIFY(wsRoot.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    const QString projA = QDir(canonicalDirPath(wsRoot.path())).filePath(QStringLiteral("proj_a"));
    const QString projB = QDir(canonicalDirPath(wsRoot.path())).filePath(QStringLiteral("proj_b"));
    const QString cmakeA = QDir(projA).filePath(QStringLiteral("CMakeLists.txt"));
    const QString mainA = QDir(projA).filePath(QStringLiteral("main.cpp"));
    const QString cargoB = QDir(projB).filePath(QStringLiteral("Cargo.toml"));
    QVERIFY(writeTextFile(cmakeA, "cmake_minimum_required(VERSION 3.20)\nproject(proj_a)\n"));
    QVERIFY(writeTextFile(mainA, "int main() { return 0; }\n"));
    QVERIFY(writeTextFile(cargoB, "[package]\nname = \"proj_b\"\nversion = \"0.1.0\"\n"));

    gridlock::ui::MainWindow mw;
    mw.show();
    QApplication::processEvents();

    // Verify File menu exposes actionOpenProjectBuildFile while staying <= 12 direct items.
    QMenu* fileMenu = nullptr;
    for (QAction* act : mw.menuBar()->actions()) {
      if (act && act->menu() && act->menu()->objectName() == QLatin1String("menuFile")) {
        fileMenu = act->menu();
        break;
      }
    }
    QVERIFY(fileMenu != nullptr);
    int directItems = 0;
    bool foundOpenBuildFileAct = false;
    for (QAction* act : fileMenu->actions()) {
      if (!act || act->isSeparator() || !act->isVisible()) continue;
      ++directItems;
      if (act->objectName() == QLatin1String("actionOpenProjectBuildFile")) {
        foundOpenBuildFileAct = true;
      }
    }
    QVERIFY2(foundOpenBuildFileAct, "File menu must include #actionOpenProjectBuildFile");
    QVERIFY2(directItems <= 12, qPrintable(QStringLiteral("File menu has %1 direct items (> 12)").arg(directItems)));

    // Open proj_a via CMakeLists.txt.
    QString err;
    QVERIFY2(mw.openProjectFromBuildFile(cmakeA, &err), qPrintable(err));
    QApplication::processEvents();

    const QString canonProjA = canonicalDirPath(projA);
    const QString canonCmakeA = canonicalDirPath(cmakeA);
    QCOMPARE(mw.activeWorkspaceDirectory(), canonProjA);

    // Selected build file is open in an editor tab.
    auto* etm = mw.editorTabManager();
    QVERIFY(etm != nullptr);
    bool cmakeTabOpen = false;
    for (auto* view : etm->openViews()) {
      if (view && canonicalDirPath(view->currentFile()) == canonCmakeA) {
        cmakeTabOpen = true;
        break;
      }
    }
    QVERIFY2(cmakeTabOpen, "Opening project from CMakeLists.txt must open CMakeLists.txt in an editor tab");

    // Workspace trust MUST remain strictly untrusted (zero auto-trust, zero build dir created).
    QVERIFY(!gridlock::core::ConfigManager::instance().isWorkspaceTrusted(canonProjA));
    QVERIFY(!QDir(QDir(canonProjA).filePath(QStringLiteral("build"))).exists());

    // Canonical project root recorded in recent workspaces without duplicates.
    QVERIFY(mw.openProjectFromBuildFile(cmakeA, &err));
    QApplication::processEvents();
    const QStringList recents = gridlock::core::ConfigManager::instance().recentSessions();
    QVERIFY(recents.contains(canonProjA));
    QCOMPARE(recents.count(canonProjA), 1);

    // Invalid path must fail cleanly without wiping active workspace.
    QString badErr;
    QVERIFY(!mw.openProjectFromBuildFile(QDir(wsRoot.path()).filePath(QStringLiteral("missing/CMakeLists.txt")), &badErr));
    QVERIFY(!badErr.isEmpty());
    QCOMPARE(mw.activeWorkspaceDirectory(), canonProjA);

    // Dropping proj_a/CMakeLists.txt while proj_a is already open opens it as a tab without reloading workspace.
    QVERIFY(mw.handleDroppedLocalFiles({cmakeA}));
    QCOMPARE(mw.activeWorkspaceDirectory(), canonProjA);

    // Dropping proj_b/Cargo.toml while proj_a is already open opens it as a tab without hijacking proj_a.
    QVERIFY(mw.handleDroppedLocalFiles({cargoB}));
    QCOMPARE(mw.activeWorkspaceDirectory(), canonProjA);

    mw.close();
  }
};

QTEST_MAIN(TestOpenProjectFromBuildFile)
#include "test_open_project_from_build_file.moc"
