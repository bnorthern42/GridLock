/**
 * @file NativeBuildProviders.cpp
 * @brief Built-in provider implementations for Meson, Bazel, CMake, Autotools, GNU Make, and SingleFileMPI.
 */

#include "NativeBuildProviders.hpp"

#include "../MakeAutotoolsDetector.hpp"
#include "../MakeAutotoolsRunner.hpp"
#include "../../utils/WorkspaceSecurityGuard.hpp"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

namespace gridlock::core {

namespace {

QString trustRootForContext(const BuildContext& ctx) {
  if (!ctx.workspaceRoot.trimmed().isEmpty()) return ctx.workspaceRoot.trimmed();
  if (!ctx.projectRoot.trimmed().isEmpty()) return ctx.projectRoot.trimmed();
  const QFileInfo fi(ctx.targetPath.trimmed());
  return fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath();
}

QString effectiveRootForContext(const BuildContext& ctx) {
  if (!ctx.projectRoot.trimmed().isEmpty()) return QDir::cleanPath(ctx.projectRoot.trimmed());
  if (!ctx.workspaceRoot.trimmed().isEmpty()) return QDir::cleanPath(ctx.workspaceRoot.trimmed());
  const QFileInfo fi(ctx.targetPath.trimmed());
  return QDir::cleanPath(fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath());
}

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

bool isRunnableElfFile(const QString& path) {
  const QFileInfo fi(path);
  if (!fi.exists() || !fi.isFile() || !fi.isExecutable() || fi.size() < 20) return false;
  const QString name = fi.fileName();
  if (name.endsWith(QStringLiteral(".so")) || name.contains(QStringLiteral(".so.")) ||
      name.endsWith(QStringLiteral(".o")) || name.endsWith(QStringLiteral(".a"))) {
    return false;
  }
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return false;
  const QByteArray hdr = f.read(20);
  if (hdr.size() < 20 || hdr[0] != '\x7f' || hdr[1] != 'E' || hdr[2] != 'L' || hdr[3] != 'F') return false;
  const auto eType =
      static_cast<uint16_t>(static_cast<uint8_t>(hdr[16]) | (static_cast<uint16_t>(static_cast<uint8_t>(hdr[17])) << 8U));
  return eType == 2U || eType == 3U;
}

BuildCommandSpec makeSpec(BuildToolKind kind,
                          const QString& providerId,
                          const QString& program,
                          const QStringList& args,
                          const QString& workDir,
                          const QString& buildDir = QString()) {
  BuildCommandSpec spec;
  spec.buildSystem = kind;
  spec.providerId = providerId;
  spec.program = program;
  spec.arguments = args;
  spec.workingDirectory = workDir;
  spec.resolvedBuildDir = buildDir.isEmpty() ? workDir : buildDir;
  spec.shellCommand = utils::WorkspaceSecurityGuard::formatShellCommandPreview(program, args);
  return spec;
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
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = effectiveRootForContext(ctx);
  const QString buildDir = resolveBuildDirectory(root, ctx.configuredBuildDir);
  const bool useReconfigure =
      ctx.reconfigure && (!ctx.fallbackIfUnconfigured || isBuildDirectoryConfigured(root, ctx.configuredBuildDir));

  QStringList args{QStringLiteral("setup")};
  if (useReconfigure) args << QStringLiteral("--reconfigure");
  args << buildDir << root << QStringLiteral("--buildtype=%1").arg(mesonBuildTypeForProfile(ctx.profile));
  if (ctx.profile == BuildProfile::Sanitizers) {
    args << QStringLiteral("-Db_sanitize=address,undefined");
  }
  return {makeSpec(BuildToolKind::Meson, id(), QStringLiteral("meson"), args, root, buildDir)};
}

QVector<BuildCommandSpec> MesonBuildProvider::buildSteps(const BuildContext& ctx) const {
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = effectiveRootForContext(ctx);
  const QString buildDir = resolveBuildDirectory(root, ctx.configuredBuildDir);
  const BuildCommandSpec ninjaStep = makeSpec(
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
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = effectiveRootForContext(ctx);
  const QString buildDir = resolveBuildDirectory(root, ctx.configuredBuildDir);
  return {makeSpec(BuildToolKind::Meson, id(), QStringLiteral("ninja"),
                   {QStringLiteral("-C"), buildDir, QStringLiteral("-t"), QStringLiteral("clean")},
                   root, buildDir)};
}

QVector<BuildCommandSpec> MesonBuildProvider::testSteps(const BuildContext& ctx) const {
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = effectiveRootForContext(ctx);
  const QString buildDir = resolveBuildDirectory(root, ctx.configuredBuildDir);
  return {makeSpec(BuildToolKind::Meson, id(), QStringLiteral("meson"),
                   {QStringLiteral("test"), QStringLiteral("-C"), buildDir}, root, buildDir)};
}

// ============================================================================
// BazelBuildProvider
// ============================================================================

QString BazelBuildProvider::resolveBazelExecutable() {
  for (const QString& cand : {QStringLiteral("bazel"), QStringLiteral("bazelisk")}) {
    const QString found = QStandardPaths::findExecutable(cand);
    if (!found.isEmpty()) return cand;
  }
  return QStringLiteral("bazel");
}

QStringList BazelBuildProvider::profileFlags(BuildProfile profile) {
  switch (profile) {
    case BuildProfile::Release:
      return {QStringLiteral("-c"), QStringLiteral("opt")};
    case BuildProfile::RelWithDebInfo:
      return {QStringLiteral("-c"), QStringLiteral("opt"), QStringLiteral("--copt=-g")};
    case BuildProfile::Sanitizers:
      return {QStringLiteral("-c"), QStringLiteral("dbg"),
              QStringLiteral("--copt=-fsanitize=address,undefined"),
              QStringLiteral("--linkopt=-fsanitize=address,undefined")};
    case BuildProfile::FpTrap:
      return {QStringLiteral("-c"), QStringLiteral("dbg"),
              QStringLiteral("--copt=-ffpe-trap=invalid,zero,overflow")};
    case BuildProfile::Debug:
    default:
      return {QStringLiteral("-c"), QStringLiteral("dbg")};
  }
}

BuildDetectionMatch BazelBuildProvider::detect(const QString& dir,
                                               const ProjectFileSnapshot& snapshot) const {
  BuildDetectionMatch m;
  static const QStringList kRootMarkers = {
      QStringLiteral("MODULE.bazel"), QStringLiteral("WORKSPACE.bazel"), QStringLiteral("WORKSPACE")};
  static const QStringList kPkgMarkers = {QStringLiteral("BUILD.bazel"), QStringLiteral("BUILD")};

  QString matchedMarker;
  bool isWorkspaceMarker = false;
  for (const QString& marker : kRootMarkers) {
    if (snapshot.dirHasFile(dir, marker)) {
      matchedMarker = marker;
      isWorkspaceMarker = true;
      break;
    }
  }
  if (matchedMarker.isEmpty()) {
    for (const QString& marker : kPkgMarkers) {
      if (snapshot.dirHasFile(dir, marker)) {
        matchedMarker = marker;
        break;
      }
    }
  }
  if (matchedMarker.isEmpty()) return m;

  QString root = snapshot.normalizePath(dir);
  if (!isWorkspaceMarker) {
    const QStringList chain = snapshot.ancestorChain(dir, snapshot.workspaceRoot());
    for (const QString& anc : chain) {
      for (const QString& rm : kRootMarkers) {
        if (snapshot.dirHasFile(anc, rm)) {
          root = anc;
          matchedMarker = rm;
          isWorkspaceMarker = true;
          break;
        }
      }
      if (isWorkspaceMarker) break;
    }
  }

  m.matched = true;
  m.providerId = id();
  m.displayName = displayName();
  m.toolKind = legacyToolKind();
  m.projectRoot = root;
  m.manifestPath = QDir::cleanPath(root + QLatin1Char('/') + matchedMarker);
  m.precedence = precedence();
  return m;
}

QString BazelBuildProvider::resolveRoot(const QString& startPath,
                                        const ProjectFileSnapshot& snapshot) const {
  const QStringList chain = snapshot.ancestorChain(startPath, snapshot.workspaceRoot());
  for (const QString& dir : chain) {
    for (const QString& rm : {QStringLiteral("MODULE.bazel"), QStringLiteral("WORKSPACE.bazel"),
                              QStringLiteral("WORKSPACE")}) {
      if (snapshot.dirHasFile(dir, rm)) return dir;
    }
  }
  return IBuildSystemProvider::resolveRoot(startPath, snapshot);
}

QString BazelBuildProvider::resolveBuildDirectory(const QString& projectRoot,
                                                  const QString& configuredBuildDir) const {
  const QString trimmed = configuredBuildDir.trimmed();
  if (!trimmed.isEmpty()) {
    return QDir::cleanPath(QDir::isAbsolutePath(trimmed) ? trimmed : QDir(projectRoot).filePath(trimmed));
  }
  return QDir::cleanPath(QDir(projectRoot).filePath(QStringLiteral("bazel-bin")));
}

QVector<BuildCommandSpec> BazelBuildProvider::buildSteps(const BuildContext& ctx) const {
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = effectiveRootForContext(ctx);
  const QString target = ctx.goalOrTarget.trimmed().isEmpty() ? QStringLiteral("//...") : ctx.goalOrTarget.trimmed();
  QStringList args{QStringLiteral("build")};
  args.append(profileFlags(ctx.profile));
  args << target;
  return {makeSpec(BuildToolKind::Bazel, id(), resolveBazelExecutable(), args, root,
                   resolveBuildDirectory(root, ctx.configuredBuildDir))};
}

QVector<BuildCommandSpec> BazelBuildProvider::cleanSteps(const BuildContext& ctx) const {
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = effectiveRootForContext(ctx);
  return {makeSpec(BuildToolKind::Bazel, id(), resolveBazelExecutable(), {QStringLiteral("clean")}, root,
                   resolveBuildDirectory(root, ctx.configuredBuildDir))};
}

QVector<BuildCommandSpec> BazelBuildProvider::testSteps(const BuildContext& ctx) const {
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = effectiveRootForContext(ctx);
  const QString target = ctx.goalOrTarget.trimmed().isEmpty() ? QStringLiteral("//...") : ctx.goalOrTarget.trimmed();
  QStringList args{QStringLiteral("test")};
  args.append(profileFlags(ctx.profile));
  args << QStringLiteral("--test_output=errors") << target;
  return {makeSpec(BuildToolKind::Bazel, id(), resolveBazelExecutable(), args, root,
                   resolveBuildDirectory(root, ctx.configuredBuildDir))};
}

QVector<BuildTargetInfo> BazelBuildProvider::discoverTargets(const BuildContext& ctx) const {
  QVector<BuildTargetInfo> targets;
  const QString root = effectiveRootForContext(ctx);
  const QString bazelBin = resolveBuildDirectory(root, ctx.configuredBuildDir);
  if (QFileInfo(bazelBin).isDir()) {
    QDirIterator it(bazelBin, QDir::Files | QDir::Executable | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    int scanned = 0;
    while (it.hasNext() && scanned < 512) {
      const QString cand = it.next();
      ++scanned;
      if (!isRunnableElfFile(cand)) continue;
      BuildTargetInfo info;
      info.name = QFileInfo(cand).fileName();
      info.kind = QStringLiteral("bin");
      info.path = QFileInfo(cand).absoluteFilePath();
      targets.append(std::move(info));
    }
  }
  return targets;
}

std::shared_ptr<process::ProcessHandle> BazelBuildProvider::probeToolsAsync(
    process::IProcessRunner& runner,
    const BuildContext& ctx,
    std::function<void(ToolProbeResult)> onDone) const {
  process::ProcessRequest req;
  req.program = resolveBazelExecutable();
  req.args = {QStringLiteral("--version")};
  req.workingDir = effectiveRootForContext(ctx);
  req.workspaceRoot = trustRootForContext(ctx);
  req.trustPolicy = process::ProcessTrustPolicy::SystemToolReadOnly;
  req.localePolicy = process::ProcessLocalePolicy::MachineParseUtf8;
  req.timeoutMs = 5000;
  return runner.runAsync(req, [pid = id(), prog = req.program, cb = std::move(onDone)](process::ProcessResult pr) {
    if (!cb) return;
    ToolProbeResult out;
    out.providerId = pid;
    out.toolName = QStringLiteral("Bazel");
    out.toolPath = prog;
    if (pr.succeeded()) {
      out.ok = true;
      out.available = true;
      out.versionText = QString::fromUtf8(pr.stdoutBytes).trimmed().section(QLatin1Char('\n'), 0, 0).trimmed();
    } else {
      out.ok = false;
      out.available = false;
      out.message = QStringLiteral(
          "Bazel executable ('bazel' or 'bazelisk') is not installed or unavailable on PATH. "
          "Install Bazel or Bazelisk to build this workspace.");
    }
    cb(std::move(out));
  });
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
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = effectiveRootForContext(ctx);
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
  return {makeSpec(BuildToolKind::CMake, id(), QStringLiteral("cmake"), args, root, buildDir)};
}

QVector<BuildCommandSpec> CMakeBuildProvider::buildSteps(const BuildContext& ctx) const {
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = effectiveRootForContext(ctx);
  const QString buildDir = resolveBuildDirectory(root, ctx.configuredBuildDir);
  const BuildCommandSpec buildStep = makeSpec(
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
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = effectiveRootForContext(ctx);
  const QString buildDir = resolveBuildDirectory(root, ctx.configuredBuildDir);
  return {makeSpec(BuildToolKind::CMake, id(), QStringLiteral("cmake"),
                   {QStringLiteral("--build"), buildDir, QStringLiteral("--target"), QStringLiteral("clean")},
                   root, buildDir)};
}

QVector<BuildCommandSpec> CMakeBuildProvider::testSteps(const BuildContext& ctx) const {
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = effectiveRootForContext(ctx);
  const QString buildDir = resolveBuildDirectory(root, ctx.configuredBuildDir);
  return {makeSpec(BuildToolKind::CMake, id(), QStringLiteral("ctest"),
                   {QStringLiteral("--test-dir"), buildDir, QStringLiteral("--output-on-failure")},
                   root, buildDir)};
}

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
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = effectiveRootForContext(ctx);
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
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = effectiveRootForContext(ctx);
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
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = effectiveRootForContext(ctx);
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

// ============================================================================
// SingleFileMpiBuildProvider
// ============================================================================

QString SingleFileMpiBuildProvider::findSiblingCompilableSource(const QString& targetPath) {
  const QString trimmed = targetPath.trimmed();
  if (trimmed.isEmpty()) return {};
  const QFileInfo fi(trimmed);
  if ((fi.exists() && fi.isDir()) || !fi.suffix().isEmpty()) return {};
  for (const QString& ext : {QStringLiteral(".cpp"), QStringLiteral(".c"), QStringLiteral(".cc"),
                             QStringLiteral(".cxx"), QStringLiteral(".f90"), QStringLiteral(".F90"),
                             QStringLiteral(".s"), QStringLiteral(".S"), QStringLiteral(".asm")}) {
    const QFileInfo cand(trimmed + ext);
    if (cand.exists() && cand.isFile()) {
      return !cand.canonicalFilePath().isEmpty() ? cand.canonicalFilePath() : cand.absoluteFilePath();
    }
  }
  return {};
}

BuildDetectionMatch SingleFileMpiBuildProvider::detect(const QString& dir,
                                                       const ProjectFileSnapshot& snapshot) const {
  Q_UNUSED(dir);
  BuildDetectionMatch m;
  QString target = snapshot.targetPath();
  if (target.isEmpty() || snapshot.isDir(target)) return m;
  QString ext = QFileInfo(target).suffix().toLower();
  if (ext.isEmpty() && !snapshot.isVirtual()) {
    const QString sib = findSiblingCompilableSource(target);
    if (!sib.isEmpty()) {
      target = sib;
      ext = QFileInfo(target).suffix().toLower();
    }
  }
  // Strictly refuse non-C/C++/Fortran/Assembly files (never compile .rs, .zig, .odin via mpicxx/g++).
  if (!BuildProfileManager::isCompilableSourceExt(ext)) return m;

  m.matched = true;
  m.providerId = id();
  m.displayName = displayName();
  m.toolKind = legacyToolKind();
  m.projectRoot = snapshot.leafDirectory(target);
  m.manifestPath = target;
  m.precedence = precedence();
  m.isFallback = true;
  return m;
}

QVector<BuildCommandSpec> SingleFileMpiBuildProvider::buildSteps(const BuildContext& ctx) const {
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};

  QString singleSrc = ctx.targetPath.trimmed();
  if (const QString sib = findSiblingCompilableSource(singleSrc); !sib.isEmpty()) singleSrc = sib;
  const QFileInfo srcInfo(singleSrc);
  const QString extLower = srcInfo.suffix().toLower();
  if (!BuildProfileManager::isCompilableSourceExt(extLower)) {
    if (ctx.errorOut) {
      *ctx.errorOut = QStringLiteral(
          "SingleFileMPI refuses unsupported source extension '.%1' (only C/C++/Fortran/Assembly sources are supported).")
                          .arg(extLower);
    }
    return {};
  }

  const QString absSrc = srcInfo.absoluteFilePath();
  const QString outBin = srcInfo.dir().filePath(srcInfo.completeBaseName());

  if (BuildProfileManager::isAssemblySourceExt(extLower)) {
    const bool usesMpi = BuildProfileManager::assemblySourceUsesMpi(absSrc);
    const bool startOnly = BuildProfileManager::assemblySourceDefinesStartWithoutMain(absSrc);
    const QString resolvedCc = BuildProfileManager::resolveCompilerExecutable(
        usesMpi ? BuildProfileManager::SourceLanguage::C : BuildProfileManager::SourceLanguage::Assembly);
    const QString prog = resolvedCc.isEmpty() ? (usesMpi ? QStringLiteral("mpicc") : QStringLiteral("gcc")) : resolvedCc;
    QStringList args = {QStringLiteral("-g")};
    if (!usesMpi) args << QStringLiteral("-no-pie");
    if (startOnly) args << QStringLiteral("-nostartfiles");
    if (extLower == QStringLiteral("asm")) {
      args << QStringLiteral("-x") << QStringLiteral("assembler-with-cpp");
    }
    args << absSrc << QStringLiteral("-o") << outBin;
    return {makeSpec(BuildToolKind::SingleFileMPI, id(), prog, args, srcInfo.absolutePath(), srcInfo.absolutePath())};
  }

  const bool isC = (extLower == QStringLiteral("c"));
  const bool isFort = BuildProfileManager::isFortranSourceExt(extLower);
  const auto lang = isFort ? BuildProfileManager::SourceLanguage::Fortran
                           : (isC ? BuildProfileManager::SourceLanguage::C : BuildProfileManager::SourceLanguage::Cxx);
  const QString resolvedCc = BuildProfileManager::resolveCompilerExecutable(lang);
  const QString prog = resolvedCc.isEmpty()
                           ? (isFort ? QStringLiteral("mpifort") : (isC ? QStringLiteral("gcc") : QStringLiteral("g++")))
                           : resolvedCc;
  QStringList args = isFort
                         ? BuildProfileManager::fortranFlagsForProfile(
                               ctx.profile, BuildProfileManager::detectFortranToolchain(prog))
                         : BuildProfileManager::compilerFlagsForProfile(ctx.profile);
  if (BuildProfileManager::sourceFileUsesOpenMp(absSrc) && !args.contains(QStringLiteral("-fopenmp"))) {
    args << QStringLiteral("-fopenmp");
  }
  args << absSrc << QStringLiteral("-o") << outBin;
  return {makeSpec(BuildToolKind::SingleFileMPI, id(), prog, args, srcInfo.absolutePath(), srcInfo.absolutePath())};
}

QVector<BuildCommandSpec> SingleFileMpiBuildProvider::cleanSteps(const BuildContext& ctx) const {
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};

  QString singleSrc = ctx.targetPath.trimmed();
  if (const QString sib = findSiblingCompilableSource(singleSrc); !sib.isEmpty()) singleSrc = sib;
  const QFileInfo srcInfo(singleSrc);
  const QString outBin = srcInfo.dir().filePath(srcInfo.completeBaseName());
  QString validatedBin;
  if (!utils::WorkspaceSecurityGuard::validatePathWithinWorkspace(outBin, trustRoot, &validatedBin,
                                                                  ctx.errorOut, false)) {
    return {};
  }
  BuildCommandSpec spec;
  spec.buildSystem = BuildToolKind::SingleFileMPI;
  spec.providerId = id();
  spec.workingDirectory = srcInfo.absolutePath();
  spec.resolvedBuildDir = srcInfo.absolutePath();
  spec.fileToRemove = validatedBin;
  spec.workspaceRoot = trustRoot;
  spec.shellCommand =
      QStringLiteral("remove %1").arg(utils::WorkspaceSecurityGuard::shellQuotePosix(validatedBin));
  return {spec};
}

}  // namespace gridlock::core
