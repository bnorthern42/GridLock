/**
 * @file BazelBuildProvider.cpp
 * @brief Built-in `BazelBuildProvider` implementation (`MODULE.bazel`, `WORKSPACE*`, `BUILD*`).
 */

#include "NativeBuildProviders.hpp"
#include "NativeBuildProviderHelpers.hpp"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QStandardPaths>

namespace gridlock::core {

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
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  const QString target = ctx.goalOrTarget.trimmed().isEmpty() ? QStringLiteral("//...") : ctx.goalOrTarget.trimmed();
  QStringList args{QStringLiteral("build")};
  args.append(profileFlags(ctx.profile));
  args << target;
  return {detail::makeNativeBuildSpec(BuildToolKind::Bazel, id(), resolveBazelExecutable(), args, root,
                                      resolveBuildDirectory(root, ctx.configuredBuildDir))};
}

QVector<BuildCommandSpec> BazelBuildProvider::cleanSteps(const BuildContext& ctx) const {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  return {detail::makeNativeBuildSpec(BuildToolKind::Bazel, id(), resolveBazelExecutable(), {QStringLiteral("clean")},
                                      root, resolveBuildDirectory(root, ctx.configuredBuildDir))};
}

QVector<BuildCommandSpec> BazelBuildProvider::testSteps(const BuildContext& ctx) const {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  const QString target = ctx.goalOrTarget.trimmed().isEmpty() ? QStringLiteral("//...") : ctx.goalOrTarget.trimmed();
  QStringList args{QStringLiteral("test")};
  args.append(profileFlags(ctx.profile));
  args << QStringLiteral("--test_output=errors") << target;
  return {detail::makeNativeBuildSpec(BuildToolKind::Bazel, id(), resolveBazelExecutable(), args, root,
                                      resolveBuildDirectory(root, ctx.configuredBuildDir))};
}

QVector<BuildTargetInfo> BazelBuildProvider::discoverTargets(const BuildContext& ctx) const {
  QVector<BuildTargetInfo> targets;
  const QString root = detail::effectiveRootForContext(ctx);
  const QString bazelBin = resolveBuildDirectory(root, ctx.configuredBuildDir);
  if (QFileInfo(bazelBin).isDir()) {
    QDirIterator it(bazelBin, QDir::Files | QDir::Executable | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    int scanned = 0;
    while (it.hasNext() && scanned < 512) {
      const QString cand = it.next();
      ++scanned;
      if (!detail::isRunnableElfFile(cand)) continue;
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
  req.workingDir = detail::effectiveRootForContext(ctx);
  req.workspaceRoot = detail::trustRootForContext(ctx);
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

}  // namespace gridlock::core
