/**
 * @file PolyglotBuildProviders.cpp
 * @brief Built-in provider implementations for Cargo (Rust), Odin, and Zig.
 */

#include "PolyglotBuildProviders.hpp"

#include "../PolyglotBuildDetector.hpp"
#include "../PolyglotBuildRunner.hpp"

#include <QDir>
#include <QFileInfo>

namespace gridlock::core {

namespace {

QString trustRootForContext(const BuildContext& ctx) {
  if (!ctx.workspaceRoot.trimmed().isEmpty()) return ctx.workspaceRoot.trimmed();
  if (!ctx.projectRoot.trimmed().isEmpty()) return ctx.projectRoot.trimmed();
  const QFileInfo fi(ctx.targetPath.trimmed());
  return fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath();
}

PolyglotWorkspaceSettings applyProfileDefaults(PolyglotWorkspaceSettings s,
                                               BuildToolKind kind,
                                               BuildProfile profile) {
  if (profile == BuildProfile::Release) {
    if (kind == BuildToolKind::Cargo && s.cargoProfile == QLatin1String("dev")) {
      s.cargoProfile = QStringLiteral("release");
    } else if (kind == BuildToolKind::Odin && s.odinDebugPreset) {
      s.odinDebugPreset = false;
      s.odinOptMode = QStringLiteral("speed");
    } else if (kind == BuildToolKind::Zig && s.zigOptimize == QLatin1String("Debug")) {
      s.zigOptimize = QStringLiteral("ReleaseFast");
    }
  }
  return s;
}

QString effectiveOverrideForProvider(const BuildContext& ctx, const QString& providerOverride) {
  if (!ctx.buildSystemOverride.trimmed().isEmpty() &&
      ctx.buildSystemOverride.trimmed().compare(QStringLiteral("auto"), Qt::CaseInsensitive) != 0) {
    return ctx.buildSystemOverride.trimmed();
  }
  return providerOverride;
}

}  // namespace

// ============================================================================
// CargoBuildProvider
// ============================================================================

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
  auto settings = applyProfileDefaults(PolyglotBuildDetector::loadWorkspaceSettings(trustRoot),
                                       BuildToolKind::Cargo, ctx.profile);
  const QString probe = ctx.targetPath.trimmed().isEmpty() ? ctx.projectRoot : ctx.targetPath;
  const QString ov = effectiveOverrideForProvider(ctx, settings.buildSystemOverride);
  const auto det = PolyglotBuildDetector::detectProject(probe, trustRoot, ov);
  BuildCommandSpec spec;
  if (det.kind == PolyglotBuildKind::RustStandalone) {
    spec = PolyglotBuildRunner::buildRustcStandaloneCommand(trustRoot, det.singleSourceFile, settings,
                                                            nullptr, ctx.errorOut);
  } else {
    auto effDet = det;
    if (effDet.kind != PolyglotBuildKind::Cargo) {
      effDet = PolyglotBuildDetector::detectProject(probe, trustRoot, QStringLiteral("cargo"));
    }
    spec = PolyglotBuildRunner::buildCargoCommand(trustRoot, effDet, settings, PolyglotBuildAction::Build, ctx.errorOut);
  }
  if (spec.isEmpty()) return {};
  spec.providerId = id();
  return {spec};
}

QVector<BuildCommandSpec> CargoBuildProvider::cleanSteps(const BuildContext& ctx) const {
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const auto settings = PolyglotBuildDetector::loadWorkspaceSettings(trustRoot);
  const QString probe = ctx.targetPath.trimmed().isEmpty() ? ctx.projectRoot : ctx.targetPath;
  const QString ov = effectiveOverrideForProvider(ctx, settings.buildSystemOverride);
  const auto det = PolyglotBuildDetector::detectProject(probe, trustRoot, ov);
  BuildCommandSpec spec;
  if (det.kind == PolyglotBuildKind::RustStandalone) {
    spec = PolyglotBuildRunner::buildRustcStandaloneCleanCommand(trustRoot, det.singleSourceFile, settings,
                                                                 nullptr, ctx.errorOut);
  } else {
    auto effDet = det;
    if (effDet.kind != PolyglotBuildKind::Cargo) {
      effDet = PolyglotBuildDetector::detectProject(probe, trustRoot, QStringLiteral("cargo"));
    }
    spec = PolyglotBuildRunner::buildCargoCommand(trustRoot, effDet, settings, PolyglotBuildAction::Clean, ctx.errorOut);
  }
  if (spec.isEmpty()) return {};
  spec.providerId = id();
  return {spec};
}

QVector<BuildCommandSpec> CargoBuildProvider::testSteps(const BuildContext& ctx) const {
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const auto settings = PolyglotBuildDetector::loadWorkspaceSettings(trustRoot);
  const QString probe = ctx.targetPath.trimmed().isEmpty() ? ctx.projectRoot : ctx.targetPath;
  const auto det = PolyglotBuildDetector::detectProject(probe, trustRoot, QStringLiteral("cargo"));
  BuildCommandSpec spec =
      PolyglotBuildRunner::buildCargoCommand(trustRoot, det, settings, PolyglotBuildAction::Test, ctx.errorOut);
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

// ============================================================================
// OdinBuildProvider
// ============================================================================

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
  auto settings = applyProfileDefaults(PolyglotBuildDetector::loadWorkspaceSettings(trustRoot),
                                       BuildToolKind::Odin, ctx.profile);
  const QString probe = ctx.targetPath.trimmed().isEmpty() ? ctx.projectRoot : ctx.targetPath;
  const auto det = PolyglotBuildDetector::detectProject(probe, trustRoot, QStringLiteral("odin"));
  BuildCommandSpec spec = PolyglotBuildRunner::buildOdinCommand(trustRoot, det, settings, PolyglotBuildAction::Build,
                                                                nullptr, ctx.errorOut);
  if (spec.isEmpty()) return {};
  spec.providerId = id();
  return {spec};
}

QVector<BuildCommandSpec> OdinBuildProvider::cleanSteps(const BuildContext& ctx) const {
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const auto settings = PolyglotBuildDetector::loadWorkspaceSettings(trustRoot);
  const QString probe = ctx.targetPath.trimmed().isEmpty() ? ctx.projectRoot : ctx.targetPath;
  const auto det = PolyglotBuildDetector::detectProject(probe, trustRoot, QStringLiteral("odin"));
  BuildCommandSpec spec = PolyglotBuildRunner::buildOdinCommand(trustRoot, det, settings, PolyglotBuildAction::Clean,
                                                                nullptr, ctx.errorOut);
  if (spec.isEmpty()) return {};
  spec.providerId = id();
  return {spec};
}

QVector<BuildCommandSpec> OdinBuildProvider::testSteps(const BuildContext& ctx) const {
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const auto settings = PolyglotBuildDetector::loadWorkspaceSettings(trustRoot);
  const QString probe = ctx.targetPath.trimmed().isEmpty() ? ctx.projectRoot : ctx.targetPath;
  const auto det = PolyglotBuildDetector::detectProject(probe, trustRoot, QStringLiteral("odin"));
  BuildCommandSpec spec = PolyglotBuildRunner::buildOdinCommand(trustRoot, det, settings, PolyglotBuildAction::Test,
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
  const auto settings = PolyglotBuildDetector::loadWorkspaceSettings(trustRoot);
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
    if (pr.succeeded() && PolyglotBuildRunner::isValidOdinVersionOutput(line)) {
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

// ============================================================================
// ZigBuildProvider
// ============================================================================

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
  auto settings = applyProfileDefaults(PolyglotBuildDetector::loadWorkspaceSettings(trustRoot),
                                       BuildToolKind::Zig, ctx.profile);
  const QString probe = ctx.targetPath.trimmed().isEmpty() ? ctx.projectRoot : ctx.targetPath;
  const QString ov = effectiveOverrideForProvider(ctx, settings.buildSystemOverride);
  auto det = PolyglotBuildDetector::detectProject(probe, trustRoot, ov);
  if (det.kind != PolyglotBuildKind::ZigBuild && det.kind != PolyglotBuildKind::ZigStandalone) {
    det = PolyglotBuildDetector::detectProject(probe, trustRoot, QStringLiteral("zig"));
  }
  BuildCommandSpec spec = PolyglotBuildRunner::buildZigCommand(trustRoot, det, settings, PolyglotBuildAction::Build,
                                                               nullptr, ctx.errorOut);
  if (spec.isEmpty()) return {};
  spec.providerId = id();
  return {spec};
}

QVector<BuildCommandSpec> ZigBuildProvider::cleanSteps(const BuildContext& ctx) const {
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const auto settings = PolyglotBuildDetector::loadWorkspaceSettings(trustRoot);
  const QString probe = ctx.targetPath.trimmed().isEmpty() ? ctx.projectRoot : ctx.targetPath;
  const QString ov = effectiveOverrideForProvider(ctx, settings.buildSystemOverride);
  auto det = PolyglotBuildDetector::detectProject(probe, trustRoot, ov);
  if (det.kind != PolyglotBuildKind::ZigBuild && det.kind != PolyglotBuildKind::ZigStandalone) {
    det = PolyglotBuildDetector::detectProject(probe, trustRoot, QStringLiteral("zig"));
  }
  BuildCommandSpec spec = PolyglotBuildRunner::buildZigCommand(trustRoot, det, settings, PolyglotBuildAction::Clean,
                                                               nullptr, ctx.errorOut);
  if (spec.isEmpty()) return {};
  spec.providerId = id();
  return {spec};
}

QVector<BuildCommandSpec> ZigBuildProvider::testSteps(const BuildContext& ctx) const {
  const QString trustRoot = trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
  const auto settings = PolyglotBuildDetector::loadWorkspaceSettings(trustRoot);
  const QString probe = ctx.targetPath.trimmed().isEmpty() ? ctx.projectRoot : ctx.targetPath;
  const auto det = PolyglotBuildDetector::detectProject(probe, trustRoot, QStringLiteral("zig"));
  BuildCommandSpec spec = PolyglotBuildRunner::buildZigCommand(trustRoot, det, settings, PolyglotBuildAction::Test,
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
  const auto settings = PolyglotBuildDetector::loadWorkspaceSettings(trustRoot);
  const bool trusted = runner.isWorkspaceTrusted(trustRoot);
  const QString prog = (trusted && !settings.zigPath.trimmed().isEmpty())
                           ? settings.zigPath.trimmed()
                           : QStringLiteral("zig");
  const QString root = !ctx.projectRoot.trimmed().isEmpty() ? ctx.projectRoot.trimmed() : trustRoot;
  const QString zonPath = QDir(root).filePath(QStringLiteral("build.zig.zon"));
  QString minZig;
  if (QFileInfo::exists(zonPath)) {
    const auto zon = PolyglotBuildDetector::parseZigZon(zonPath);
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
      if (!minZig.isEmpty() && PolyglotBuildDetector::compareSemver(out.versionText, minZig) < 0) {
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
