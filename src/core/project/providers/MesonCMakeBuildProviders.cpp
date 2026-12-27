/**
 * @file MesonCMakeBuildProviders.cpp
 * @brief Built-in `MesonBuildProvider` and `CMakeBuildProvider` implementations.
 */

#include "NativeBuildProviders.hpp"
#include "NativeBuildProviderHelpers.hpp"

#include <QDir>
#include <QFileInfo>

namespace gridlock::core {

namespace {

QString mesonBuildTypeForProfile(BuildProfile profile) {
  switch (profile) {
    case BuildProfile::Release: return QStringLiteral("release");
    case BuildProfile::RelWithDebInfo: return QStringLiteral("debugoptimized");
    case BuildProfile::Sanitizers:
    case BuildProfile::Debug:
    default: return QStringLiteral("debug");
  }
}

QString cmakeBuildTypeForProfile(BuildProfile profile) {
  switch (profile) {
    case BuildProfile::Release: return QStringLiteral("Release");
    case BuildProfile::RelWithDebInfo: return QStringLiteral("RelWithDebInfo");
    case BuildProfile::Sanitizers:
    case BuildProfile::Debug:
    default: return QStringLiteral("Debug");
  }
}

bool hasMesonProjectHeader(const QString& mesonFilePath, const ProjectFileSnapshot& snapshot) {
  const QString content = snapshot.readHeadText(mesonFilePath, 32768);
  if (content.isEmpty()) return false;
  const QStringList lines = content.split(QLatin1Char('\n'));
  for (const QString& rawLine : lines) {
    const QString line = rawLine.trimmed();
    if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) continue;
    return line.startsWith(QStringLiteral("project("));
  }
  return false;
}

}  // namespace

// ============================================================================
// MesonBuildProvider
// ============================================================================

QString MesonBuildProvider::findMesonProjectRoot(const QString& startPath,
                                                 const ProjectFileSnapshot& snapshot) {
  const QString leaf = snapshot.leafDirectory(startPath);
  if (leaf.isEmpty()) return {};
  QString cur = leaf;
  for (int depth = 0; depth < 64; ++depth) {
    const QString candidate = QDir::cleanPath(cur + QStringLiteral("/meson.build"));
    if (snapshot.isFile(candidate) && hasMesonProjectHeader(candidate, snapshot)) {
      return cur;
    }
    if (cur == QLatin1String("/")) break;
    const int slash = cur.lastIndexOf(QLatin1Char('/'));
    if (slash < 0) break;
    const QString up = (slash == 0) ? QStringLiteral("/") : cur.left(slash);
    if (up.isEmpty() || up == cur) break;
    cur = up;
  }
  return {};
}

BuildDetectionMatch MesonBuildProvider::detect(const QString& dir,
                                               const ProjectFileSnapshot& snapshot) const {
  BuildDetectionMatch m;
  if (!snapshot.dirHasFile(dir, QStringLiteral("meson.build"))) return m;
  const QString mesonRoot = findMesonProjectRoot(dir, snapshot);
  m.matched = true;
  m.providerId = id();
  m.displayName = displayName();
  m.toolKind = legacyToolKind();
  m.projectRoot = !mesonRoot.isEmpty() ? mesonRoot : snapshot.normalizePath(dir);
  m.manifestPath = QDir::cleanPath(m.projectRoot + QStringLiteral("/meson.build"));
  m.precedence = precedence();
  return m;
}

QString MesonBuildProvider::resolveRoot(const QString& startPath,
                                        const ProjectFileSnapshot& snapshot) const {
  if (const QString mesonRoot = findMesonProjectRoot(startPath, snapshot); !mesonRoot.isEmpty()) {
    return mesonRoot;
  }
  return IBuildSystemProvider::resolveRoot(startPath, snapshot);
}

QString MesonBuildProvider::resolveBuildDirectory(const QString& projectRoot,
                                                  const QString& configuredBuildDir) const {
  const QString trimmed = configuredBuildDir.trimmed();
  if (!trimmed.isEmpty()) {
    return QDir::cleanPath(QDir::isAbsolutePath(trimmed) ? trimmed : QDir(projectRoot).filePath(trimmed));
  }
  const QDir root(projectRoot);
  for (const QString& b : {QStringLiteral("build_meson"), QStringLiteral("builddir"), QStringLiteral("build")}) {
    if (root.exists(b + QStringLiteral("/build.ninja")) ||
        root.exists(b + QStringLiteral("/meson-private/coredata.dat"))) {
      return QDir::cleanPath(root.filePath(b));
    }
  }
  return QDir::cleanPath(root.filePath(QStringLiteral("builddir")));
}

bool MesonBuildProvider::isBuildDirectoryConfigured(const QString& projectRoot,
                                                    const QString& configuredBuildDir) const {
  const QString buildDir = resolveBuildDirectory(projectRoot, configuredBuildDir);
  return QFileInfo::exists(QDir(buildDir).filePath(QStringLiteral("meson-private/coredata.dat")));
}

QVector<BuildCommandSpec> MesonBuildProvider::configureSteps(const BuildContext& ctx) const {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  const QString buildDir = resolveBuildDirectory(root, ctx.configuredBuildDir);
  const bool useReconfigure =
      ctx.reconfigure && (!ctx.fallbackIfUnconfigured || isBuildDirectoryConfigured(root, ctx.configuredBuildDir));

  QStringList args{QStringLiteral("setup")};
  if (useReconfigure) args << QStringLiteral("--reconfigure");
  args << buildDir << root << QStringLiteral("--buildtype=%1").arg(mesonBuildTypeForProfile(ctx.profile));
  if (ctx.profile == BuildProfile::Sanitizers) {
    args << QStringLiteral("-Db_sanitize=address,undefined");
  }
  return {detail::makeNativeBuildSpec(BuildToolKind::Meson, id(), QStringLiteral("meson"), args, root, buildDir)};
}

QVector<BuildCommandSpec> MesonBuildProvider::buildSteps(const BuildContext& ctx) const {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  const QString buildDir = resolveBuildDirectory(root, ctx.configuredBuildDir);
  const BuildCommandSpec ninjaStep = detail::makeNativeBuildSpec(
      BuildToolKind::Meson, id(), QStringLiteral("ninja"), {QStringLiteral("-C"), buildDir}, root, buildDir);
  if (QFileInfo::exists(QDir(buildDir).filePath(QStringLiteral("build.ninja")))) {
    return {ninjaStep};
  }
  BuildContext cfgCtx = ctx;
  cfgCtx.projectRoot = root;
  cfgCtx.reconfigure = false;
  QVector<BuildCommandSpec> steps = configureSteps(cfgCtx);
  if (steps.isEmpty()) return {};
  steps.append(ninjaStep);
  return steps;
}

QVector<BuildCommandSpec> MesonBuildProvider::cleanSteps(const BuildContext& ctx) const {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  const QString buildDir = resolveBuildDirectory(root, ctx.configuredBuildDir);
  return {detail::makeNativeBuildSpec(BuildToolKind::Meson, id(), QStringLiteral("ninja"),
                                      {QStringLiteral("-C"), buildDir, QStringLiteral("-t"), QStringLiteral("clean")},
                                      root, buildDir)};
}

QVector<BuildCommandSpec> MesonBuildProvider::testSteps(const BuildContext& ctx) const {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  const QString buildDir = resolveBuildDirectory(root, ctx.configuredBuildDir);
  return {detail::makeNativeBuildSpec(BuildToolKind::Meson, id(), QStringLiteral("meson"),
                                      {QStringLiteral("test"), QStringLiteral("-C"), buildDir}, root, buildDir)};
}

// ============================================================================
// CMakeBuildProvider
// ============================================================================

BuildDetectionMatch CMakeBuildProvider::detect(const QString& dir,
                                               const ProjectFileSnapshot& snapshot) const {
  BuildDetectionMatch m;
  if (!snapshot.dirHasFile(dir, QStringLiteral("CMakeLists.txt"))) return m;
  m.matched = true;
  m.providerId = id();
  m.displayName = displayName();
  m.toolKind = legacyToolKind();
  m.projectRoot = snapshot.normalizePath(dir);
  m.manifestPath = QDir::cleanPath(m.projectRoot + QStringLiteral("/CMakeLists.txt"));
  m.precedence = precedence();
  return m;
}

QString CMakeBuildProvider::resolveBuildDirectory(const QString& projectRoot,
                                                  const QString& configuredBuildDir) const {
  const QString trimmed = configuredBuildDir.trimmed();
  if (!trimmed.isEmpty()) {
    return QDir::cleanPath(QDir::isAbsolutePath(trimmed) ? trimmed : QDir(projectRoot).filePath(trimmed));
  }
  const QDir root(projectRoot);
  for (const QString& b : {QStringLiteral("build_cmake"), QStringLiteral("build-cmake"), QStringLiteral("build")}) {
    if (root.exists(b + QStringLiteral("/CMakeCache.txt")) || root.exists(b)) {
      return QDir::cleanPath(root.filePath(b));
    }
  }
  return QDir::cleanPath(root.filePath(QStringLiteral("build")));
}

bool CMakeBuildProvider::isBuildDirectoryConfigured(const QString& projectRoot,
                                                    const QString& configuredBuildDir) const {
  const QString buildDir = resolveBuildDirectory(projectRoot, configuredBuildDir);
  return QFileInfo::exists(QDir(buildDir).filePath(QStringLiteral("CMakeCache.txt")));
}

QVector<BuildCommandSpec> CMakeBuildProvider::configureSteps(const BuildContext& ctx) const {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  const QString buildDir = resolveBuildDirectory(root, ctx.configuredBuildDir);
  QStringList args{
      QStringLiteral("-S"),
      root,
      QStringLiteral("-B"),
      buildDir,
      QStringLiteral("-DCMAKE_BUILD_TYPE=%1").arg(cmakeBuildTypeForProfile(ctx.profile)),
      QStringLiteral("-DCMAKE_EXPORT_COMPILE_COMMANDS=ON"),
  };
  if (ctx.profile == BuildProfile::Sanitizers) {
    const QString sanStr = QStringLiteral("-fsanitize=address,undefined -fno-omit-frame-pointer -g");
    args << QStringLiteral("-DCMAKE_CXX_FLAGS=%1").arg(sanStr)
         << QStringLiteral("-DCMAKE_C_FLAGS=%1").arg(sanStr);
  }
  return {detail::makeNativeBuildSpec(BuildToolKind::CMake, id(), QStringLiteral("cmake"), args, root, buildDir)};
}

QVector<BuildCommandSpec> CMakeBuildProvider::buildSteps(const BuildContext& ctx) const {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  const QString buildDir = resolveBuildDirectory(root, ctx.configuredBuildDir);
  const BuildCommandSpec buildStep = detail::makeNativeBuildSpec(
      BuildToolKind::CMake, id(), QStringLiteral("cmake"),
      {QStringLiteral("--build"), buildDir, QStringLiteral("-j")}, root, buildDir);
  if (QFileInfo::exists(QDir(buildDir).filePath(QStringLiteral("CMakeCache.txt")))) {
    return {buildStep};
  }
  BuildContext cfgCtx = ctx;
  cfgCtx.projectRoot = root;
  QVector<BuildCommandSpec> steps = configureSteps(cfgCtx);
  if (steps.isEmpty()) return {};
  steps.append(buildStep);
  return steps;
}

QVector<BuildCommandSpec> CMakeBuildProvider::cleanSteps(const BuildContext& ctx) const {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  const QString buildDir = resolveBuildDirectory(root, ctx.configuredBuildDir);
  return {detail::makeNativeBuildSpec(BuildToolKind::CMake, id(), QStringLiteral("cmake"),
                                      {QStringLiteral("--build"), buildDir, QStringLiteral("--target"), QStringLiteral("clean")},
                                      root, buildDir)};
}

QVector<BuildCommandSpec> CMakeBuildProvider::testSteps(const BuildContext& ctx) const {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  const QString buildDir = resolveBuildDirectory(root, ctx.configuredBuildDir);
  return {detail::makeNativeBuildSpec(BuildToolKind::CMake, id(), QStringLiteral("ctest"),
                                      {QStringLiteral("--test-dir"), buildDir, QStringLiteral("--output-on-failure")},
                                      root, buildDir)};
}

}  // namespace gridlock::core
