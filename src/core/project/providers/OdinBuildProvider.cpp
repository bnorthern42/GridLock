/**
 * @file OdinBuildProvider.cpp
 * @brief Built-in provider implementation for Odin packages, `ols.json`, and standalone `.odin` files.
 */

#include "OdinBuildProvider.hpp"
#include "ToolchainProviderHelpers.hpp"

#include "../ToolchainBuildRunner.hpp"
#include "../ToolchainProjectDetector.hpp"

#include <QDir>
#include <QFileInfo>

namespace gridlock::core {

using toolchain_provider_detail::applyProfileDefaults;
using toolchain_provider_detail::trustRootForContext;

BuildDetectionMatch OdinBuildProvider::detect(const QString& dir,
                                              const ProjectFileSnapshot& snapshot) const {
  BuildDetectionMatch m;
  const bool hasOls = snapshot.dirHasFile(dir, QStringLiteral("ols.json"));
  const bool hasOdinSrc = snapshot.dirHasExtension(dir, QStringLiteral("odin"));
  if (hasOls || hasOdinSrc) {
    m.matched = true;
    m.providerId = id();
    m.displayName = displayName();
    m.toolKind = legacyToolKind();
    m.projectRoot = snapshot.normalizePath(dir);
    m.manifestPath = hasOls ? QDir::cleanPath(m.projectRoot + QStringLiteral("/ols.json")) : m.projectRoot;
    m.precedence = precedence();
    m.isFallback = false;
    return m;
  }
  const QString target = snapshot.targetPath();
  if (!target.isEmpty() && snapshot.isFile(target) &&
      QFileInfo(target).suffix().compare(QStringLiteral("odin"), Qt::CaseInsensitive) == 0 &&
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

QVector<BuildCommandSpec> OdinBuildProvider::buildSteps(const BuildContext& ctx) const {
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  auto settings = applyProfileDefaults(ToolchainProjectDetector::loadWorkspaceSettings(trustRoot),
                                       BuildToolKind::Odin, ctx.profile);
  const QString probe = ctx.targetPath.trimmed().isEmpty() ? ctx.projectRoot : ctx.targetPath;
  const auto det = ToolchainProjectDetector::detectProject(probe, trustRoot, QStringLiteral("odin"));
  BuildCommandSpec spec = ToolchainBuildRunner::buildOdinCommand(trustRoot, det, settings, ToolchainBuildAction::Build,
                                                                 nullptr, ctx.errorOut);
  if (spec.isEmpty()) return {};
  spec.providerId = id();
  return {spec};
}

QVector<BuildCommandSpec> OdinBuildProvider::cleanSteps(const BuildContext& ctx) const {
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const auto settings = ToolchainProjectDetector::loadWorkspaceSettings(trustRoot);
  const QString probe = ctx.targetPath.trimmed().isEmpty() ? ctx.projectRoot : ctx.targetPath;
  const auto det = ToolchainProjectDetector::detectProject(probe, trustRoot, QStringLiteral("odin"));
  BuildCommandSpec spec = ToolchainBuildRunner::buildOdinCommand(trustRoot, det, settings, ToolchainBuildAction::Clean,
                                                                 nullptr, ctx.errorOut);
  if (spec.isEmpty()) return {};
  spec.providerId = id();
  return {spec};
}

QVector<BuildCommandSpec> OdinBuildProvider::testSteps(const BuildContext& ctx) const {
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const auto settings = ToolchainProjectDetector::loadWorkspaceSettings(trustRoot);
  const QString probe = ctx.targetPath.trimmed().isEmpty() ? ctx.projectRoot : ctx.targetPath;
  const auto det = ToolchainProjectDetector::detectProject(probe, trustRoot, QStringLiteral("odin"));
  BuildCommandSpec spec = ToolchainBuildRunner::buildOdinCommand(trustRoot, det, settings, ToolchainBuildAction::Test,
                                                                 nullptr, ctx.errorOut);
  if (spec.isEmpty()) return {};
  spec.providerId = id();
  return {spec};
}

std::shared_ptr<process::ProcessHandle> OdinBuildProvider::probeToolsAsync(
    process::IProcessRunner& runner,
    const BuildContext& ctx,
    std::function<void(ToolProbeResult)> onDone) const {
  const QString trustRoot = trustRootForContext(ctx);
  const auto settings = ToolchainProjectDetector::loadWorkspaceSettings(trustRoot);
  const bool trusted = runner.isWorkspaceTrusted(trustRoot);
  const QString prog = (trusted && !settings.odinPath.trimmed().isEmpty())
                           ? settings.odinPath.trimmed()
                           : QStringLiteral("odin");
  process::ProcessRequest req;
  req.program = prog;
  req.args = {QStringLiteral("version")};
  req.workingDir = trustRoot;
  req.workspaceRoot = trustRoot;
  req.trustPolicy = (prog == QLatin1String("odin"))
                        ? process::ProcessTrustPolicy::SystemToolReadOnly
                        : process::ProcessTrustPolicy::WorkspaceTrustedRequired;
  req.localePolicy = process::ProcessLocalePolicy::MachineParseUtf8;
  req.timeoutMs = 5000;
  return runner.runAsync(req, [pid = id(), prog, cb = std::move(onDone)](process::ProcessResult pr) {
    if (!cb) return;
    ToolProbeResult out;
    out.providerId = pid;
    out.toolName = QStringLiteral("Odin");
    out.toolPath = prog;
    const QString line = QString::fromUtf8(pr.stdoutBytes).trimmed().section(QLatin1Char('\n'), 0, 0).trimmed();
    if (pr.succeeded() && ToolchainBuildRunner::isValidOdinVersionOutput(line)) {
      out.ok = true;
      out.available = true;
      out.versionText = line;
    } else if (pr.succeeded()) {
      out.ok = false;
      out.available = false;
      out.message = QStringLiteral("Rejected '%1': output '%2' is not the Odin compiler.").arg(prog, line);
    } else {
      out.ok = false;
      out.available = false;
      out.message = QStringLiteral("Odin compiler was not found on PATH.");
    }
    cb(std::move(out));
  });
}

}  // namespace gridlock::core
