/**
 * @file CargoBuildProvider.cpp
 * @brief Built-in provider implementation for Rust Cargo workspaces, crates, and standalone `.rs` files.
 */

#include "CargoBuildProvider.hpp"
#include "ToolchainProviderHelpers.hpp"

#include "../ToolchainBuildRunner.hpp"
#include "../ToolchainProjectDetector.hpp"

#include <QDir>
#include <QFileInfo>

namespace gridlock::core {

using toolchain_provider_detail::applyProfileDefaults;
using toolchain_provider_detail::effectiveOverrideForProvider;
using toolchain_provider_detail::trustRootForContext;

BuildDetectionMatch CargoBuildProvider::detect(const QString& dir,
                                               const ProjectFileSnapshot& snapshot) const {
  BuildDetectionMatch m;
  if (snapshot.dirHasFile(dir, QStringLiteral("Cargo.toml"))) {
    m.matched = true;
    m.providerId = id();
    m.displayName = displayName();
    m.toolKind = legacyToolKind();
    m.projectRoot = snapshot.normalizePath(dir);
    m.manifestPath = QDir::cleanPath(m.projectRoot + QStringLiteral("/Cargo.toml"));
    m.precedence = precedence();
    m.isFallback = false;
    return m;
  }
  const QString target = snapshot.targetPath();
  if (!target.isEmpty() && snapshot.isFile(target) &&
      QFileInfo(target).suffix().compare(QStringLiteral("rs"), Qt::CaseInsensitive) == 0 &&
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

QString CargoBuildProvider::resolveBuildDirectory(const QString& projectRoot,
                                                  const QString& configuredBuildDir) const {
  if (!configuredBuildDir.trimmed().isEmpty()) {
    return IBuildSystemProvider::resolveBuildDirectory(projectRoot, configuredBuildDir);
  }
  return QDir::cleanPath(QDir(projectRoot).filePath(QStringLiteral("target")));
}

QVector<BuildCommandSpec> CargoBuildProvider::buildSteps(const BuildContext& ctx) const {
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  auto settings = applyProfileDefaults(ToolchainProjectDetector::loadWorkspaceSettings(trustRoot),
                                       BuildToolKind::Cargo, ctx.profile);
  const QString probe = ctx.targetPath.trimmed().isEmpty() ? ctx.projectRoot : ctx.targetPath;
  const QString ov = effectiveOverrideForProvider(ctx, settings.buildSystemOverride);
  const auto det = ToolchainProjectDetector::detectProject(probe, trustRoot, ov);
  BuildCommandSpec spec;
  if (det.kind == ToolchainBuildKind::RustStandalone) {
    spec = ToolchainBuildRunner::buildRustcStandaloneCommand(trustRoot, det.singleSourceFile, settings,
                                                             nullptr, ctx.errorOut);
  } else {
    auto effDet = det;
    if (effDet.kind != ToolchainBuildKind::Cargo) {
      effDet = ToolchainProjectDetector::detectProject(probe, trustRoot, QStringLiteral("cargo"));
    }
    spec = ToolchainBuildRunner::buildCargoCommand(trustRoot, effDet, settings, ToolchainBuildAction::Build,
                                                   ctx.errorOut);
  }
  if (spec.isEmpty()) return {};
  spec.providerId = id();
  return {spec};
}

QVector<BuildCommandSpec> CargoBuildProvider::cleanSteps(const BuildContext& ctx) const {
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const auto settings = ToolchainProjectDetector::loadWorkspaceSettings(trustRoot);
  const QString probe = ctx.targetPath.trimmed().isEmpty() ? ctx.projectRoot : ctx.targetPath;
  const QString ov = effectiveOverrideForProvider(ctx, settings.buildSystemOverride);
  const auto det = ToolchainProjectDetector::detectProject(probe, trustRoot, ov);
  BuildCommandSpec spec;
  if (det.kind == ToolchainBuildKind::RustStandalone) {
    spec = ToolchainBuildRunner::buildRustcStandaloneCleanCommand(trustRoot, det.singleSourceFile, settings,
                                                                  nullptr, ctx.errorOut);
  } else {
    auto effDet = det;
    if (effDet.kind != ToolchainBuildKind::Cargo) {
      effDet = ToolchainProjectDetector::detectProject(probe, trustRoot, QStringLiteral("cargo"));
    }
    spec = ToolchainBuildRunner::buildCargoCommand(trustRoot, effDet, settings, ToolchainBuildAction::Clean,
                                                   ctx.errorOut);
  }
  if (spec.isEmpty()) return {};
  spec.providerId = id();
  return {spec};
}

QVector<BuildCommandSpec> CargoBuildProvider::testSteps(const BuildContext& ctx) const {
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const auto settings = ToolchainProjectDetector::loadWorkspaceSettings(trustRoot);
  const QString probe = ctx.targetPath.trimmed().isEmpty() ? ctx.projectRoot : ctx.targetPath;
  const auto det = ToolchainProjectDetector::detectProject(probe, trustRoot, QStringLiteral("cargo"));
  BuildCommandSpec spec =
      ToolchainBuildRunner::buildCargoCommand(trustRoot, det, settings, ToolchainBuildAction::Test, ctx.errorOut);
  if (spec.isEmpty()) return {};
  spec.providerId = id();
  return {spec};
}

std::shared_ptr<process::ProcessHandle> CargoBuildProvider::probeToolsAsync(
    process::IProcessRunner& runner,
    const BuildContext& ctx,
    std::function<void(ToolProbeResult)> onDone) const {
  process::ProcessRequest req;
  req.program = QStringLiteral("cargo");
  req.args = {QStringLiteral("--version")};
  req.workingDir = trustRootForContext(ctx);
  req.workspaceRoot = trustRootForContext(ctx);
  req.trustPolicy = process::ProcessTrustPolicy::SystemToolReadOnly;
  req.localePolicy = process::ProcessLocalePolicy::MachineParseUtf8;
  req.timeoutMs = 5000;
  return runner.runAsync(req, [pid = id(), cb = std::move(onDone)](process::ProcessResult pr) {
    if (!cb) return;
    ToolProbeResult out;
    out.providerId = pid;
    out.toolName = QStringLiteral("Cargo");
    out.toolPath = QStringLiteral("cargo");
    out.ok = pr.succeeded();
    out.available = out.ok;
    if (out.ok) {
      out.versionText = QString::fromUtf8(pr.stdoutBytes).trimmed().section(QLatin1Char('\n'), 0, 0).trimmed();
    } else {
      out.message = QStringLiteral("Cargo was not found on PATH.");
    }
    cb(std::move(out));
  });
}

}  // namespace gridlock::core
