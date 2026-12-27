/**
 * @file MakeAutotoolsBuildProviders.cpp
 * @brief Built-in `AutotoolsBuildProvider` and `MakeBuildProvider` implementations.
 */

#include "NativeBuildProviders.hpp"
#include "NativeBuildProviderHelpers.hpp"

#include "../MakeAutotoolsDetector.hpp"
#include "../MakeAutotoolsRunner.hpp"

#include <QDir>
#include <QFileInfo>

namespace gridlock::core {

// ============================================================================
// AutotoolsBuildProvider
// ============================================================================

BuildDetectionMatch AutotoolsBuildProvider::detect(const QString& dir,
                                                   const ProjectFileSnapshot& snapshot) const {
  BuildDetectionMatch m;
  QString manifest;
  if (snapshot.dirHasFile(dir, QStringLiteral("configure.ac"))) {
    manifest = QStringLiteral("configure.ac");
  } else if (snapshot.dirHasFile(dir, QStringLiteral("configure.in"))) {
    manifest = QStringLiteral("configure.in");
  } else if (snapshot.dirHasFile(dir, QStringLiteral("config.status"))) {
    manifest = QStringLiteral("config.status");
  }
  if (manifest.isEmpty()) return m;

  QString root = snapshot.normalizePath(dir);
  if (manifest == QLatin1String("config.status")) {
    const QStringList chain = snapshot.ancestorChain(dir, snapshot.workspaceRoot());
    for (const QString& anc : chain) {
      if (snapshot.dirHasFile(anc, QStringLiteral("configure.ac"))) {
        root = anc;
        manifest = QStringLiteral("configure.ac");
        break;
      }
      if (snapshot.dirHasFile(anc, QStringLiteral("configure.in"))) {
        root = anc;
        manifest = QStringLiteral("configure.in");
        break;
      }
    }
  }

  m.matched = true;
  m.providerId = id();
  m.displayName = displayName();
  m.toolKind = legacyToolKind();
  m.projectRoot = root;
  m.manifestPath = QDir::cleanPath(root + QLatin1Char('/') + manifest);
  m.precedence = precedence();
  return m;
}

QString AutotoolsBuildProvider::resolveBuildDirectory(const QString& projectRoot,
                                                      const QString& configuredBuildDir) const {
  const auto maSettings = MakeAutotoolsDetector::loadWorkspaceSettings(projectRoot);
  const QString effBuildDir = !configuredBuildDir.trimmed().isEmpty() ? configuredBuildDir : maSettings.buildDirectory;
  const auto det = MakeAutotoolsDetector::detectProject(projectRoot, projectRoot, effBuildDir);
  if (!det.buildDirectory.isEmpty()) return det.buildDirectory;
  if (!effBuildDir.trimmed().isEmpty()) {
    return QDir::cleanPath(QDir::isAbsolutePath(effBuildDir) ? effBuildDir : QDir(projectRoot).filePath(effBuildDir));
  }
  return QDir::cleanPath(QDir(projectRoot).filePath(QStringLiteral("build-autotools")));
}

bool AutotoolsBuildProvider::isBuildDirectoryConfigured(const QString& projectRoot,
                                                        const QString& configuredBuildDir) const {
  const QString buildDir = resolveBuildDirectory(projectRoot, configuredBuildDir);
  return QFileInfo::exists(QDir(buildDir).filePath(QStringLiteral("config.status")));
}

QVector<BuildCommandSpec> AutotoolsBuildProvider::configureSteps(const BuildContext& ctx) const {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  const auto maSettings = MakeAutotoolsDetector::loadWorkspaceSettings(root);
  const QString effBuildDir = !ctx.configuredBuildDir.trimmed().isEmpty()
                                  ? ctx.configuredBuildDir
                                  : maSettings.buildDirectory;
  const auto det = MakeAutotoolsDetector::detectProject(ctx.targetPath.isEmpty() ? root : ctx.targetPath,
                                                        root, effBuildDir);
  BuildCommandSpec spec;
  if (ctx.reconfigure && !det.configStatusPath.isEmpty()) {
    spec = MakeAutotoolsRunner::buildConfigStatusRecheckCommand(trustRoot, det, ctx.errorOut);
  } else if (det.configureScriptPath.isEmpty()) {
    spec = MakeAutotoolsRunner::buildAutoreconfCommand(trustRoot, det, maSettings.autoreconfForce,
                                                       maSettings.autoreconfSymlink, ctx.errorOut);
  } else {
    spec = MakeAutotoolsRunner::buildConfigureCommand(trustRoot, det, maSettings, {}, ctx.errorOut);
  }
  if (spec.isEmpty()) return {};
  spec.buildSystem = BuildToolKind::Autotools;
  spec.providerId = id();
  return {spec};
}

QVector<BuildCommandSpec> AutotoolsBuildProvider::buildSteps(const BuildContext& ctx) const {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  const auto maSettings = MakeAutotoolsDetector::loadWorkspaceSettings(root);
  const QString effBuildDir = !ctx.configuredBuildDir.trimmed().isEmpty()
                                  ? ctx.configuredBuildDir
                                  : maSettings.buildDirectory;
  const auto det = MakeAutotoolsDetector::detectProject(ctx.targetPath.isEmpty() ? root : ctx.targetPath,
                                                        root, effBuildDir);
  BuildCommandSpec spec = MakeAutotoolsRunner::buildMakeCommand(det, maSettings, ctx.goalOrTarget, trustRoot, ctx.errorOut);
  if (spec.isEmpty()) return {};
  spec.buildSystem = BuildToolKind::Autotools;
  spec.providerId = id();
  return {spec};
}

QVector<BuildCommandSpec> AutotoolsBuildProvider::cleanSteps(const BuildContext& ctx) const {
  BuildContext cleanCtx = ctx;
  cleanCtx.goalOrTarget = QStringLiteral("clean");
  return buildSteps(cleanCtx);
}

QVector<BuildCommandSpec> AutotoolsBuildProvider::testSteps(const BuildContext& ctx) const {
  BuildContext testCtx = ctx;
  testCtx.goalOrTarget = QStringLiteral("check");
  return buildSteps(testCtx);
}

// ============================================================================
// MakeBuildProvider
// ============================================================================

BuildDetectionMatch MakeBuildProvider::detect(const QString& dir,
                                              const ProjectFileSnapshot& snapshot) const {
  BuildDetectionMatch m;
  QString manifest;
  for (const QString& cand : {QStringLiteral("GNUmakefile"), QStringLiteral("makefile"), QStringLiteral("Makefile")}) {
    if (snapshot.dirHasFile(dir, cand)) {
      manifest = cand;
      break;
    }
  }
  if (manifest.isEmpty()) return m;
  m.matched = true;
  m.providerId = id();
  m.displayName = displayName();
  m.toolKind = legacyToolKind();
  m.projectRoot = snapshot.normalizePath(dir);
  m.manifestPath = QDir::cleanPath(m.projectRoot + QLatin1Char('/') + manifest);
  m.precedence = precedence();
  return m;
}

QString MakeBuildProvider::resolveBuildDirectory(const QString& projectRoot,
                                                 const QString& configuredBuildDir) const {
  const auto maSettings = MakeAutotoolsDetector::loadWorkspaceSettings(projectRoot);
  const QString effBuildDir = !configuredBuildDir.trimmed().isEmpty() ? configuredBuildDir : maSettings.buildDirectory;
  const auto det = MakeAutotoolsDetector::detectProject(projectRoot, projectRoot, effBuildDir);
  if (!det.buildDirectory.isEmpty()) return det.buildDirectory;
  return IBuildSystemProvider::resolveBuildDirectory(projectRoot, configuredBuildDir);
}

QVector<BuildCommandSpec> MakeBuildProvider::buildSteps(const BuildContext& ctx) const {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  const auto maSettings = MakeAutotoolsDetector::loadWorkspaceSettings(root);
  const QString effBuildDir = !ctx.configuredBuildDir.trimmed().isEmpty()
                                  ? ctx.configuredBuildDir
                                  : maSettings.buildDirectory;
  const auto det = MakeAutotoolsDetector::detectProject(ctx.targetPath.isEmpty() ? root : ctx.targetPath,
                                                        root, effBuildDir);
  BuildCommandSpec spec = MakeAutotoolsRunner::buildMakeCommand(det, maSettings, ctx.goalOrTarget, trustRoot, ctx.errorOut);
  if (spec.isEmpty()) return {};
  spec.buildSystem = BuildToolKind::Make;
  spec.providerId = id();
  return {spec};
}

QVector<BuildCommandSpec> MakeBuildProvider::cleanSteps(const BuildContext& ctx) const {
  BuildContext cleanCtx = ctx;
  cleanCtx.goalOrTarget = QStringLiteral("clean");
  return buildSteps(cleanCtx);
}

QVector<BuildCommandSpec> MakeBuildProvider::testSteps(const BuildContext& ctx) const {
  BuildContext testCtx = ctx;
  testCtx.goalOrTarget = QStringLiteral("test");
  return buildSteps(testCtx);
}

}  // namespace gridlock::core
