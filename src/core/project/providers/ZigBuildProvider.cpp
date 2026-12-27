/**
 * @file ZigBuildProvider.cpp
 * @brief Built-in provider implementation for Zig (`build.zig`, `build.zig.zon`, standalone `.zig`).
 */

#include "ZigBuildProvider.hpp"
#include "ToolchainProviderHelpers.hpp"

#include "../ToolchainBuildRunner.hpp"
#include "../ToolchainProjectDetector.hpp"

#include <QDir>
#include <QFileInfo>

namespace gridlock::core {

using toolchain_provider_detail::applyProfileDefaults;
using toolchain_provider_detail::effectiveOverrideForProvider;
using toolchain_provider_detail::trustRootForContext;

BuildDetectionMatch ZigBuildProvider::detect(const QString& dir,
                                             const ProjectFileSnapshot& snapshot) const {
  BuildDetectionMatch m;
  const bool hasBuildZig = snapshot.dirHasFile(dir, QStringLiteral("build.zig"));
  const bool hasBuildZon = snapshot.dirHasFile(dir, QStringLiteral("build.zig.zon"));
  if (hasBuildZig || hasBuildZon) {
    m.matched = true;
    m.providerId = id();
    m.displayName = displayName();
    m.toolKind = legacyToolKind();
    m.projectRoot = snapshot.normalizePath(dir);
    m.manifestPath = QDir::cleanPath(m.projectRoot + (hasBuildZig ? QStringLiteral("/build.zig")
                                                                  : QStringLiteral("/build.zig.zon")));
    m.precedence = precedence();
    m.isFallback = false;
    return m;
  }
  const QString target = snapshot.targetPath();
  if (!target.isEmpty() && snapshot.isFile(target) &&
      QFileInfo(target).suffix().compare(QStringLiteral("zig"), Qt::CaseInsensitive) == 0 &&
      snapshot.leafDirectory(target) == snapshot.normalizePath(dir)) {
    m.matched = true;
    m.providerId = id();
    m.displayName = displayName();
    m.toolKind = legacyToolKind();
    m.projectRoot = snapshot.normalizePath(dir);
    m.manifestPath = target;
    m.precedence = precedence();
    m.isFallback = true;
  }
  return m;
}

QString ZigBuildProvider::resolveBuildDirectory(const QString& projectRoot,
                                                const QString& configuredBuildDir) const {
  if (!configuredBuildDir.trimmed().isEmpty()) {
    return IBuildSystemProvider::resolveBuildDirectory(projectRoot, configuredBuildDir);
  }
  return QDir::cleanPath(QDir(projectRoot).filePath(QStringLiteral("zig-out")));
}

QVector<BuildCommandSpec> ZigBuildProvider::buildSteps(const BuildContext& ctx) const {
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  auto settings = applyProfileDefaults(ToolchainProjectDetector::loadWorkspaceSettings(trustRoot),
                                       BuildToolKind::Zig, ctx.profile);
  const QString probe = ctx.targetPath.trimmed().isEmpty() ? ctx.projectRoot : ctx.targetPath;
  const QString ov = effectiveOverrideForProvider(ctx, settings.buildSystemOverride);
  auto det = ToolchainProjectDetector::detectProject(probe, trustRoot, ov);
  if (det.kind != ToolchainBuildKind::ZigBuild && det.kind != ToolchainBuildKind::ZigStandalone) {
    det = ToolchainProjectDetector::detectProject(probe, trustRoot, QStringLiteral("zig"));
  }
  BuildCommandSpec spec = ToolchainBuildRunner::buildZigCommand(trustRoot, det, settings, ToolchainBuildAction::Build,
                                                                nullptr, ctx.errorOut);
  if (spec.isEmpty()) return {};
  spec.providerId = id();
  return {spec};
}

QVector<BuildCommandSpec> ZigBuildProvider::cleanSteps(const BuildContext& ctx) const {
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const auto settings = ToolchainProjectDetector::loadWorkspaceSettings(trustRoot);
  const QString probe = ctx.targetPath.trimmed().isEmpty() ? ctx.projectRoot : ctx.targetPath;
  const QString ov = effectiveOverrideForProvider(ctx, settings.buildSystemOverride);
  auto det = ToolchainProjectDetector::detectProject(probe, trustRoot, ov);
  if (det.kind != ToolchainBuildKind::ZigBuild && det.kind != ToolchainBuildKind::ZigStandalone) {
    det = ToolchainProjectDetector::detectProject(probe, trustRoot, QStringLiteral("zig"));
  }
  BuildCommandSpec spec = ToolchainBuildRunner::buildZigCommand(trustRoot, det, settings, ToolchainBuildAction::Clean,
                                                                nullptr, ctx.errorOut);
  if (spec.isEmpty()) return {};
  spec.providerId = id();
  return {spec};
}

QVector<BuildCommandSpec> ZigBuildProvider::testSteps(const BuildContext& ctx) const {
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const auto settings = ToolchainProjectDetector::loadWorkspaceSettings(trustRoot);
  const QString probe = ctx.targetPath.trimmed().isEmpty() ? ctx.projectRoot : ctx.targetPath;
  const auto det = ToolchainProjectDetector::detectProject(probe, trustRoot, QStringLiteral("zig"));
  BuildCommandSpec spec = ToolchainBuildRunner::buildZigCommand(trustRoot, det, settings, ToolchainBuildAction::Test,
                                                                nullptr, ctx.errorOut);
  if (spec.isEmpty()) return {};
  spec.providerId = id();
  return {spec};
}

std::shared_ptr<process::ProcessHandle> ZigBuildProvider::probeToolsAsync(
    process::IProcessRunner& runner,
    const BuildContext& ctx,
    std::function<void(ToolProbeResult)> onDone) const {
  const QString trustRoot = trustRootForContext(ctx);
  const auto settings = ToolchainProjectDetector::loadWorkspaceSettings(trustRoot);
  const bool trusted = runner.isWorkspaceTrusted(trustRoot);
  const QString prog = (trusted && !settings.zigPath.trimmed().isEmpty())
                           ? settings.zigPath.trimmed()
                           : QStringLiteral("zig");
  const QString root = !ctx.projectRoot.trimmed().isEmpty() ? ctx.projectRoot.trimmed() : trustRoot;
  const QString zonPath = QDir(root).filePath(QStringLiteral("build.zig.zon"));
  QString minZig;
  if (QFileInfo::exists(zonPath)) {
    const auto zon = ToolchainProjectDetector::parseZigZon(zonPath);
    if (zon.parseOk) minZig = zon.minimumZigVersion;
  }

  process::ProcessRequest req;
  req.program = prog;
  req.args = {QStringLiteral("version")};
  req.workingDir = root;
  req.workspaceRoot = trustRoot;
  req.trustPolicy = (prog == QLatin1String("zig"))
                        ? process::ProcessTrustPolicy::SystemToolReadOnly
                        : process::ProcessTrustPolicy::WorkspaceTrustedRequired;
  req.localePolicy = process::ProcessLocalePolicy::MachineParseUtf8;
  req.timeoutMs = 5000;
  return runner.runAsync(req, [pid = id(), prog, minZig, cb = std::move(onDone)](process::ProcessResult pr) {
    if (!cb) return;
    ToolProbeResult out;
    out.providerId = pid;
    out.toolName = QStringLiteral("Zig");
    out.toolPath = prog;
    if (pr.succeeded()) {
      out.ok = true;
      out.available = true;
      out.versionText = QString::fromUtf8(pr.stdoutBytes).trimmed().section(QLatin1Char('\n'), 0, 0).trimmed();
      if (!minZig.isEmpty() && ToolchainProjectDetector::compareSemver(out.versionText, minZig) < 0) {
        out.versionWarning = true;
        out.message = QStringLiteral("Installed Zig %1 is older than build.zig.zon minimum_zig_version %2.")
                          .arg(out.versionText, minZig);
      }
    } else {
      out.ok = false;
      out.available = false;
      out.message = QStringLiteral("Zig compiler was not found on PATH.");
    }
    cb(std::move(out));
  });
}

}  // namespace gridlock::core
