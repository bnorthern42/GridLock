/**
 * @file EcosystemBuildProviders.cpp
 * @brief Implementations of Xmake, FPM, Ninja, and Spack build providers.
 */

#include "EcosystemBuildProviders.hpp"
#include "NativeBuildProviderHelpers.hpp"
#include "../../managers/ConfigManager.hpp"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

namespace gridlock::core {

namespace {

BuildDetectionMatch makeMarkerMatch(const IBuildSystemProvider& provider,
                                    const QString& dir,
                                    const ProjectFileSnapshot& snapshot,
                                    const QString& marker) {
  BuildDetectionMatch m;
  m.matched = true;
  m.providerId = provider.id();
  m.displayName = provider.displayName();
  m.toolKind = provider.legacyToolKind();
  m.projectRoot = snapshot.normalizePath(dir);
  m.manifestPath = QDir::cleanPath(m.projectRoot + QLatin1Char('/') + marker);
  m.precedence = provider.precedence();
  return m;
}

std::shared_ptr<process::ProcessHandle> runVersionProbe(process::IProcessRunner& runner,
                                                        const BuildContext& ctx,
                                                        const QString& providerId,
                                                        const QString& toolName,
                                                        const QString& program,
                                                        const QStringList& args,
                                                        std::function<void(ToolProbeResult)> onDone) {
  process::ProcessRequest req;
  req.program = program;
  req.args = args;
  req.workingDir = detail::effectiveRootForContext(ctx);
  req.workspaceRoot = detail::trustRootForContext(ctx);
  req.trustPolicy = process::ProcessTrustPolicy::SystemToolReadOnly;
  req.localePolicy = process::ProcessLocalePolicy::MachineParseUtf8;
  req.timeoutMs = 5000;
  return runner.runAsync(
      req,
      [providerId, toolName, program, cb = std::move(onDone)](process::ProcessResult pr) {
        if (!cb) return;
        ToolProbeResult out;
        out.providerId = providerId;
        out.toolName = toolName;
        out.toolPath = program;
        if (pr.succeeded()) {
          out.ok = true;
          out.available = true;
          const QString text = QString::fromUtf8(pr.stdoutBytes.isEmpty() ? pr.stderrBytes : pr.stdoutBytes).trimmed();
          out.versionText = text.section(QLatin1Char('\n'), 0, 0).trimmed();
        } else {
          out.ok = false;
          out.available = false;
          const QString reason = pr.timedOut
                                     ? QStringLiteral("probe timed out")
                                     : (!pr.errorString.trimmed().isEmpty()
                                            ? pr.errorString.trimmed()
                                            : QStringLiteral("not found on PATH"));
          out.message = QStringLiteral("%1 executable ('%2') is unavailable (%3). Install %1 to use this build provider.")
                            .arg(toolName, program, reason);
        }
        cb(std::move(out));
      });
}

QString xmakeModeForProfile(BuildProfile profile) {
  switch (profile) {
    case BuildProfile::Release:
    case BuildProfile::RelWithDebInfo:
      return QStringLiteral("release");
    case BuildProfile::Debug:
    case BuildProfile::Sanitizers:
    case BuildProfile::FpTrap:
    default:
      return QStringLiteral("debug");
  }
}

QString fpmProfileForBuildProfile(BuildProfile profile) {
  switch (profile) {
    case BuildProfile::Release:
    case BuildProfile::RelWithDebInfo:
      return QStringLiteral("release");
    case BuildProfile::Debug:
    case BuildProfile::Sanitizers:
    case BuildProfile::FpTrap:
    default:
      return QStringLiteral("debug");
  }
}

}  // namespace

// ============================================================================
// XmakeBuildProvider
// ============================================================================

BuildDetectionMatch XmakeBuildProvider::detect(const QString& dir, const ProjectFileSnapshot& snapshot) const {
  if (snapshot.dirHasFile(dir, QStringLiteral("xmake.lua"))) {
    return makeMarkerMatch(*this, dir, snapshot, QStringLiteral("xmake.lua"));
  }
  return {};
}

bool XmakeBuildProvider::isBuildDirectoryConfigured(const QString& projectRoot,
                                                    const QString& configuredBuildDir) const {
  Q_UNUSED(configuredBuildDir);
  if (projectRoot.trimmed().isEmpty()) return false;
  return QFileInfo::exists(QDir(projectRoot).filePath(QStringLiteral(".xmake")));
}

BuildCommandSpec XmakeBuildProvider::compileCommandsStep(const BuildContext& ctx) {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  const QStringList args = {QStringLiteral("project"), QStringLiteral("-k"),
                            QStringLiteral("compile_commands"), QStringLiteral("--lsp=clangd")};
  return detail::makeNativeBuildSpec(BuildToolKind::Custom, QStringLiteral("xmake"),
                                     QStringLiteral("xmake"), args, root, root);
}

QVector<BuildCommandSpec> XmakeBuildProvider::configureSteps(const BuildContext& ctx) const {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  const QString buildDir = resolveBuildDirectory(root, ctx.configuredBuildDir);
  QStringList args = {QStringLiteral("f"), QStringLiteral("-m"), xmakeModeForProfile(ctx.profile)};
  if (!ctx.configuredBuildDir.trimmed().isEmpty()) {
    args << QStringLiteral("-o") << buildDir;
  }
  QVector<BuildCommandSpec> steps;
  steps.append(detail::makeNativeBuildSpec(BuildToolKind::Custom, id(), QStringLiteral("xmake"),
                                           args, root, buildDir));
  const BuildCommandSpec compdb = compileCommandsStep(ctx);
  if (!compdb.isEmpty()) steps.append(compdb);
  return steps;
}

QVector<BuildCommandSpec> XmakeBuildProvider::buildSteps(const BuildContext& ctx) const {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  const QString buildDir = resolveBuildDirectory(root, ctx.configuredBuildDir);
  QStringList args = {QStringLiteral("build")};
  if (!ctx.goalOrTarget.trimmed().isEmpty()) args << ctx.goalOrTarget.trimmed();
  return {detail::makeNativeBuildSpec(BuildToolKind::Custom, id(), QStringLiteral("xmake"),
                                      args, root, buildDir)};
}

QVector<BuildCommandSpec> XmakeBuildProvider::cleanSteps(const BuildContext& ctx) const {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  const QString buildDir = resolveBuildDirectory(root, ctx.configuredBuildDir);
  return {detail::makeNativeBuildSpec(BuildToolKind::Custom, id(), QStringLiteral("xmake"),
                                      {QStringLiteral("clean")}, root, buildDir)};
}

QVector<BuildCommandSpec> XmakeBuildProvider::testSteps(const BuildContext& ctx) const {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  const QString buildDir = resolveBuildDirectory(root, ctx.configuredBuildDir);
  QStringList args = {QStringLiteral("test")};
  if (!ctx.goalOrTarget.trimmed().isEmpty()) args << ctx.goalOrTarget.trimmed();
  return {detail::makeNativeBuildSpec(BuildToolKind::Custom, id(), QStringLiteral("xmake"),
                                      args, root, buildDir)};
}

std::shared_ptr<process::ProcessHandle> XmakeBuildProvider::probeToolsAsync(
    process::IProcessRunner& runner,
    const BuildContext& ctx,
    std::function<void(ToolProbeResult)> onDone) const {
  return runVersionProbe(runner, ctx, id(), displayName(), QStringLiteral("xmake"),
                         {QStringLiteral("--version")}, std::move(onDone));
}

// ============================================================================
// FpmBuildProvider
// ============================================================================

BuildDetectionMatch FpmBuildProvider::detect(const QString& dir, const ProjectFileSnapshot& snapshot) const {
  if (snapshot.dirHasFile(dir, QStringLiteral("fpm.toml"))) {
    return makeMarkerMatch(*this, dir, snapshot, QStringLiteral("fpm.toml"));
  }
  return {};
}

QVector<BuildCommandSpec> FpmBuildProvider::buildSteps(const BuildContext& ctx) const {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  const QString buildDir = resolveBuildDirectory(root, ctx.configuredBuildDir);
  QStringList args = {QStringLiteral("build"), QStringLiteral("--profile"),
                      fpmProfileForBuildProfile(ctx.profile)};
  if (!ctx.goalOrTarget.trimmed().isEmpty()) {
    args << QStringLiteral("--target") << ctx.goalOrTarget.trimmed();
  }
  return {detail::makeNativeBuildSpec(BuildToolKind::Custom, id(), QStringLiteral("fpm"),
                                      args, root, buildDir)};
}

QVector<BuildCommandSpec> FpmBuildProvider::cleanSteps(const BuildContext& ctx) const {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  const QString buildDir = resolveBuildDirectory(root, ctx.configuredBuildDir);
  const QString flag = ctx.goalOrTarget.trimmed().compare(QStringLiteral("all"), Qt::CaseInsensitive) == 0
                           ? QStringLiteral("--all")
                           : QStringLiteral("--skip");
  return {detail::makeNativeBuildSpec(BuildToolKind::Custom, id(), QStringLiteral("fpm"),
                                      {QStringLiteral("clean"), flag}, root, buildDir)};
}

QVector<BuildCommandSpec> FpmBuildProvider::testSteps(const BuildContext& ctx) const {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  const QString buildDir = resolveBuildDirectory(root, ctx.configuredBuildDir);
  QStringList args = {QStringLiteral("test"), QStringLiteral("--profile"),
                      fpmProfileForBuildProfile(ctx.profile)};
  if (!ctx.goalOrTarget.trimmed().isEmpty()) args << ctx.goalOrTarget.trimmed();
  return {detail::makeNativeBuildSpec(BuildToolKind::Custom, id(), QStringLiteral("fpm"),
                                      args, root, buildDir)};
}

std::shared_ptr<process::ProcessHandle> FpmBuildProvider::probeToolsAsync(
    process::IProcessRunner& runner,
    const BuildContext& ctx,
    std::function<void(ToolProbeResult)> onDone) const {
  return runVersionProbe(runner, ctx, id(), displayName(), QStringLiteral("fpm"),
                         {QStringLiteral("--version")}, std::move(onDone));
}

// ============================================================================
// NinjaBuildProvider
// ============================================================================

BuildDetectionMatch NinjaBuildProvider::detect(const QString& dir, const ProjectFileSnapshot& snapshot) const {
  if (snapshot.dirHasFile(dir, QStringLiteral("build.ninja"))) {
    return makeMarkerMatch(*this, dir, snapshot, QStringLiteral("build.ninja"));
  }
  return {};
}

BuildCommandSpec NinjaBuildProvider::compdbStep(const BuildContext& ctx) {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  const QString trimmedDir = ctx.configuredBuildDir.trimmed();
  const QString buildDir =
      trimmedDir.isEmpty()
          ? root
          : QDir::cleanPath(QDir::isAbsolutePath(trimmedDir) ? trimmedDir : QDir(root).filePath(trimmedDir));
  QStringList args;
  if (buildDir != root) args << QStringLiteral("-C") << buildDir;
  args << QStringLiteral("-t") << QStringLiteral("compdb");
  return detail::makeNativeBuildSpec(BuildToolKind::Custom, QStringLiteral("ninja"),
                                     QStringLiteral("ninja"), args, root, buildDir);
}

QVector<BuildCommandSpec> NinjaBuildProvider::buildSteps(const BuildContext& ctx) const {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  const QString buildDir = resolveBuildDirectory(root, ctx.configuredBuildDir);
  QStringList args;
  if (buildDir != root) args << QStringLiteral("-C") << buildDir;
  if (!ctx.goalOrTarget.trimmed().isEmpty()) args << ctx.goalOrTarget.trimmed();
  return {detail::makeNativeBuildSpec(BuildToolKind::Custom, id(), QStringLiteral("ninja"),
                                      args, root, buildDir)};
}

QVector<BuildCommandSpec> NinjaBuildProvider::cleanSteps(const BuildContext& ctx) const {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  const QString buildDir = resolveBuildDirectory(root, ctx.configuredBuildDir);
  QStringList args;
  if (buildDir != root) args << QStringLiteral("-C") << buildDir;
  args << QStringLiteral("-t") << QStringLiteral("clean");
  return {detail::makeNativeBuildSpec(BuildToolKind::Custom, id(), QStringLiteral("ninja"),
                                      args, root, buildDir)};
}

std::shared_ptr<process::ProcessHandle> NinjaBuildProvider::probeToolsAsync(
    process::IProcessRunner& runner,
    const BuildContext& ctx,
    std::function<void(ToolProbeResult)> onDone) const {
  return runVersionProbe(runner, ctx, id(), displayName(), QStringLiteral("ninja"),
                         {QStringLiteral("--version")}, std::move(onDone));
}

// ============================================================================
// SpackBuildProvider
// ============================================================================

QString SpackBuildProvider::resolveSpackExecutable() {
  // Reuse the same ConfigManager::slurmSettings().spackRoot resolution contract used by LocalSlurmBackend/SpackManager.
  const QString configuredRoot = ConfigManager::instance().slurmSettings().spackRoot.trimmed();
  if (!configuredRoot.isEmpty()) {
    const QFileInfo rootInfo(configuredRoot);
    if (rootInfo.isFile()) return rootInfo.absoluteFilePath();
    const QFileInfo cand(QDir(configuredRoot).filePath(QStringLiteral("bin/spack")));
    if (cand.exists() || configuredRoot != QStringLiteral("/opt/spack")) {
      return cand.absoluteFilePath();
    }
  }
  const QString found = QStandardPaths::findExecutable(QStringLiteral("spack"));
  return found.isEmpty() ? QStringLiteral("spack") : found;
}

BuildDetectionMatch SpackBuildProvider::detect(const QString& dir, const ProjectFileSnapshot& snapshot) const {
  for (const QString& marker : {QStringLiteral("spack.yaml"), QStringLiteral("spack.lock")}) {
    if (snapshot.dirHasFile(dir, marker)) {
      return makeMarkerMatch(*this, dir, snapshot, marker);
    }
  }
  return {};
}

bool SpackBuildProvider::isBuildDirectoryConfigured(const QString& projectRoot,
                                                    const QString& configuredBuildDir) const {
  const QString envDir = resolveBuildDirectory(projectRoot, configuredBuildDir);
  if (envDir.isEmpty()) return false;
  return QFileInfo::exists(QDir(envDir).filePath(QStringLiteral("spack.lock"))) ||
         QFileInfo::exists(QDir(envDir).filePath(QStringLiteral(".spack-env")));
}

QVector<BuildCommandSpec> SpackBuildProvider::configureSteps(const BuildContext& ctx) const {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  const QString envDir = resolveBuildDirectory(root, ctx.configuredBuildDir);
  QStringList args = {QStringLiteral("-e"), envDir, QStringLiteral("concretize")};
  if (ctx.reconfigure) args << QStringLiteral("-f");
  return {detail::makeNativeBuildSpec(BuildToolKind::Custom, id(), resolveSpackExecutable(),
                                      args, root, envDir)};
}

QVector<BuildCommandSpec> SpackBuildProvider::buildSteps(const BuildContext& ctx) const {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  const QString envDir = resolveBuildDirectory(root, ctx.configuredBuildDir);
  QStringList args = {QStringLiteral("-e"), envDir, QStringLiteral("install")};
  if (!ctx.goalOrTarget.trimmed().isEmpty()) args << ctx.goalOrTarget.trimmed();
  return {detail::makeNativeBuildSpec(BuildToolKind::Custom, id(), resolveSpackExecutable(),
                                      args, root, envDir)};
}

QVector<BuildCommandSpec> SpackBuildProvider::cleanSteps(const BuildContext& ctx) const {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  const QString envDir = resolveBuildDirectory(root, ctx.configuredBuildDir);
  return {detail::makeNativeBuildSpec(BuildToolKind::Custom, id(), resolveSpackExecutable(),
                                      {QStringLiteral("-e"), envDir, QStringLiteral("clean")}, root, envDir)};
}

QVector<BuildCommandSpec> SpackBuildProvider::testSteps(const BuildContext& ctx) const {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const QString root = detail::effectiveRootForContext(ctx);
  const QString envDir = resolveBuildDirectory(root, ctx.configuredBuildDir);
  QStringList args = {QStringLiteral("-e"), envDir, QStringLiteral("test"), QStringLiteral("run")};
  if (!ctx.goalOrTarget.trimmed().isEmpty()) args << ctx.goalOrTarget.trimmed();
  return {detail::makeNativeBuildSpec(BuildToolKind::Custom, id(), resolveSpackExecutable(),
                                      args, root, envDir)};
}

std::shared_ptr<process::ProcessHandle> SpackBuildProvider::probeToolsAsync(
    process::IProcessRunner& runner,
    const BuildContext& ctx,
    std::function<void(ToolProbeResult)> onDone) const {
  return runVersionProbe(runner, ctx, id(), displayName(), resolveSpackExecutable(),
                         {QStringLiteral("--version")}, std::move(onDone));
}

}  // namespace gridlock::core
