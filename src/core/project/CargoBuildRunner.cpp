/**
 * @file CargoBuildRunner.cpp
 * @brief Trust-gated Rust/Cargo/rustup discovery, command synthesis, standalone `rustc` builds,
 *        and trusted Rust debugger resolution.
 */

#include "ToolchainBuildRunner.hpp"
#include "ToolchainProjectDetector.hpp"
#include "ToolchainRunnerCommon.hpp"

#include "MakeAutotoolsDetector.hpp"
#include "../managers/ConfigManager.hpp"
#include "../process/TrustedProcessRunner.hpp"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

namespace gridlock::core {

using toolchain_runner_detail::formatShellCommand;
using toolchain_runner_detail::kMaxDiscoveryBytes;
using toolchain_runner_detail::makeSafeCleanFileSpec;
using toolchain_runner_detail::resolveRustupExecutable;

namespace {

QString defaultRustcStandaloneOutputPath(const QFileInfo& srcFi,
                                         const ToolchainWorkspaceSettings& settings,
                                         bool createBuildDir) {
  if (!settings.outputBinaryOverride.trimmed().isEmpty()) {
    const QString ov = settings.outputBinaryOverride.trimmed();
    return QDir::cleanPath(QDir::isAbsolutePath(ov) ? ov : QDir(srcFi.absolutePath()).filePath(ov));
  }
  const QString outDir = QDir(srcFi.absolutePath()).filePath(QStringLiteral("build"));
  if (createBuildDir) (void)QDir().mkpath(outDir);
  return QDir::cleanPath(QDir(outDir).filePath(srcFi.completeBaseName()));
}

}  // namespace

bool ToolchainBuildRunner::detectCargoShadowsRustup(const QString& cargoPath,
                                                    const QString& rustupPath,
                                                    QString* warningOut) {
  if (rustupPath.trimmed().isEmpty() || cargoPath.trimmed().isEmpty()) return false;
  const QFileInfo cargoFi(cargoPath);
  const QFileInfo rustupFi(rustupPath);
  const QString cargoDir = QDir::cleanPath(cargoFi.absolutePath());
  const QString rustupDir = QDir::cleanPath(rustupFi.absolutePath());
  if (cargoDir == rustupDir) return false;
  const QString cargoCanon = cargoFi.canonicalFilePath();
  const QString rustupCanon = rustupFi.canonicalFilePath();
  if (!cargoCanon.isEmpty() && cargoCanon == rustupCanon) return false;
  // If rustup exists in another directory (e.g. ~/.cargo/bin) while cargo resolves to /usr/bin/cargo,
  // `cargo +<toolchain>` fails with "error: no such command: +...".
  if (QFileInfo::exists(QDir(rustupDir).filePath(QStringLiteral("cargo")))) {
    if (warningOut) {
      *warningOut = QStringLiteral(
                        "System cargo (%1) precedes rustup's proxy (%2) on PATH; "
                        "'cargo +<toolchain>' may fail with 'no such command: +...'. "
                        "Prepend %3 to PATH or leave toolchain as default.")
                        .arg(cargoPath, QDir(rustupDir).filePath(QStringLiteral("cargo")), rustupDir);
    }
    return true;
  }
  return false;
}

RustupProbeResult ToolchainBuildRunner::queryRustupToolchains(const QString& workspaceRoot, int timeoutMs) {
  RustupProbeResult res;
  if (!checkWorkspaceTrust(workspaceRoot, &res.errorMessage)) return res;

  res.cargoPath = QStandardPaths::findExecutable(QStringLiteral("cargo"));
  res.rustupPath = resolveRustupExecutable();
  res.hasRustup = !res.rustupPath.isEmpty();
  res.systemCargoShadowsRustup = detectCargoShadowsRustup(res.cargoPath, res.rustupPath, &res.warningMessage);
  if (!res.hasRustup) {
    res.errorMessage = QStringLiteral("rustup is not installed on PATH.");
    return res;
  }

  process::ProcessRequest req;
  req.program = res.rustupPath;
  req.args = {QStringLiteral("toolchain"), QStringLiteral("list")};
  req.workingDir = workspaceRoot;
  req.workspaceRoot = workspaceRoot;
  req.trustPolicy = process::ProcessTrustPolicy::WorkspaceTrustedRequired;
  req.localePolicy = process::ProcessLocalePolicy::MachineParseUtf8;
  req.timeoutMs = timeoutMs;
  const process::ProcessResult procRes = process::TrustedProcessRunner::sharedDefault().runBoundedSync(req);
  if (!procRes.started || procRes.timedOut) {
    res.errorMessage = QStringLiteral("rustup toolchain list timed out or failed to start.");
    return res;
  }
  if (!procRes.succeeded()) {
    res.errorMessage = QString::fromUtf8(procRes.stderrBytes).trimmed();
    if (res.errorMessage.isEmpty()) res.errorMessage = QStringLiteral("rustup toolchain list failed.");
    return res;
  }
  res.toolchains = ToolchainProjectDetector::parseRustupToolchainList(QString::fromUtf8(procRes.stdoutBytes));
  res.ok = true;
  return res;
}

CargoMetadataResult ToolchainBuildRunner::queryCargoMetadata(const QString& workspaceRoot,
                                                             const QString& projectRoot,
                                                             const QString& rustToolchain,
                                                             int timeoutMs) {
  CargoMetadataResult res;
  if (!checkWorkspaceTrust(workspaceRoot, &res.errorMessage)) return res;

  QString cargoExe = QStandardPaths::findExecutable(QStringLiteral("cargo"));
  const QString rustupExe = resolveRustupExecutable();
  const bool shadows = detectCargoShadowsRustup(cargoExe, rustupExe, nullptr);
  if (cargoExe.isEmpty() && !rustupExe.isEmpty()) {
    const QString homeCargo = QDir(QFileInfo(rustupExe).absolutePath()).filePath(QStringLiteral("cargo"));
    if (QFileInfo(homeCargo).isExecutable()) cargoExe = homeCargo;
  }
  if (cargoExe.isEmpty()) {
    res.errorMessage = QStringLiteral("cargo executable not found on PATH.");
    return res;
  }

  QStringList args;
  QMap<QString, QString> extraEnv;
  const QString tc = rustToolchain.trimmed();
  if (!tc.isEmpty()) {
    if (shadows) {
      const QString proxyCargo = QDir(QFileInfo(rustupExe).absolutePath()).filePath(QStringLiteral("cargo"));
      if (QFileInfo(proxyCargo).isExecutable()) {
        cargoExe = proxyCargo;
        args << (QLatin1Char('+') + tc);
      } else {
        extraEnv.insert(QStringLiteral("RUSTUP_TOOLCHAIN"), tc);
      }
    } else {
      args << (QLatin1Char('+') + tc);
    }
  }
  args << QStringLiteral("metadata") << QStringLiteral("--format-version") << QStringLiteral("1")
       << QStringLiteral("--no-deps");

  process::ProcessRequest req;
  req.program = cargoExe;
  req.args = args;
  req.workingDir = projectRoot.trimmed().isEmpty() ? workspaceRoot : projectRoot;
  req.workspaceRoot = workspaceRoot;
  req.extraEnv = extraEnv;
  req.trustPolicy = process::ProcessTrustPolicy::WorkspaceTrustedRequired;
  req.localePolicy = process::ProcessLocalePolicy::MachineParseUtf8;
  req.timeoutMs = timeoutMs;
  req.maxStdoutBytes = kMaxDiscoveryBytes;
  const process::ProcessResult procRes = process::TrustedProcessRunner::sharedDefault().runBoundedSync(req);
  if (!procRes.started) {
    res.errorMessage = QStringLiteral("Failed to launch cargo metadata.");
    return res;
  }
  if (procRes.truncated) {
    res.errorMessage = QStringLiteral("cargo metadata output exceeded size limit.");
    return res;
  }
  if (procRes.timedOut) {
    res.errorMessage = QStringLiteral("cargo metadata timed out.");
    return res;
  }
  if (!procRes.succeeded()) {
    res.errorMessage = QString::fromUtf8(procRes.stderrBytes).trimmed();
    if (res.errorMessage.isEmpty()) res.errorMessage = QStringLiteral("cargo metadata exited with an error.");
    return res;
  }
  return ToolchainProjectDetector::parseCargoMetadataJson(QString::fromUtf8(procRes.stdoutBytes));
}

BuildCommandSpec ToolchainBuildRunner::buildCargoCommand(const QString& workspaceRoot,
                                                         const ToolchainProjectDetection& detection,
                                                         const ToolchainWorkspaceSettings& settings,
                                                         ToolchainBuildAction action,
                                                         QString* errorOut) {
  BuildCommandSpec spec;
  if (!checkWorkspaceTrust(workspaceRoot, errorOut)) return spec;

  const QString workDir = !detection.projectRoot.isEmpty() ? detection.projectRoot : workspaceRoot;
  QString cargoExe = QStandardPaths::findExecutable(QStringLiteral("cargo"));
  if (cargoExe.isEmpty()) cargoExe = QStringLiteral("cargo");

  const QString rustupExe = resolveRustupExecutable();
  if (cargoExe == QLatin1String("cargo") && !rustupExe.isEmpty()) {
    const QString homeCargo = QDir(QFileInfo(rustupExe).absolutePath()).filePath(QStringLiteral("cargo"));
    if (QFileInfo(homeCargo).isExecutable()) cargoExe = homeCargo;
  }
  const bool shadows = detectCargoShadowsRustup(cargoExe, rustupExe, nullptr);
  const QString tc = settings.rustToolchain.trimmed();

  spec.buildSystem = BuildToolKind::Cargo;
  spec.program = cargoExe;
  spec.workingDirectory = workDir;
  spec.resolvedBuildDir = QDir(workDir).filePath(QStringLiteral("target"));

  if (!tc.isEmpty()) {
    if (shadows) {
      // Avoid `no such command: +...` if system cargo precedes rustup proxy; if ~/.cargo/bin/cargo exists, prefer it.
      const QString proxyCargo = QDir(QFileInfo(rustupExe).absolutePath()).filePath(QStringLiteral("cargo"));
      if (QFileInfo(proxyCargo).isExecutable()) {
        spec.program = proxyCargo;
        spec.arguments << (QLatin1Char('+') + tc);
      } else {
        spec.environmentOverrides.insert(QStringLiteral("RUSTUP_TOOLCHAIN"), tc);
      }
    } else {
      spec.arguments << (QLatin1Char('+') + tc);
    }
  }

  switch (action) {
    case ToolchainBuildAction::Clean:
      spec.arguments << QStringLiteral("clean");
      if (!settings.cargoPackage.trimmed().isEmpty()) {
        spec.arguments << QStringLiteral("--package") << settings.cargoPackage.trimmed();
      }
      spec.shellCommand = formatShellCommand(spec.program, spec.arguments);
      return spec;
    case ToolchainBuildAction::Check:
      spec.arguments << QStringLiteral("check");
      break;
    case ToolchainBuildAction::TestNoRun:
      spec.arguments << QStringLiteral("test") << QStringLiteral("--no-run");
      break;
    case ToolchainBuildAction::Test:
      spec.arguments << QStringLiteral("test");
      break;
    case ToolchainBuildAction::Build:
    default:
      spec.arguments << QStringLiteral("build");
      break;
  }

  spec.arguments << QStringLiteral("--message-format=json-render-diagnostics");

  if (!settings.cargoPackage.trimmed().isEmpty()) {
    spec.arguments << QStringLiteral("--package") << settings.cargoPackage.trimmed();
  }
  if (!settings.cargoBin.trimmed().isEmpty() && action != ToolchainBuildAction::Test) {
    spec.arguments << QStringLiteral("--bin") << settings.cargoBin.trimmed();
  }
  const QString prof = settings.cargoProfile.trimmed();
  if (prof == QLatin1String("release")) {
    spec.arguments << QStringLiteral("--release");
  } else if (!prof.isEmpty() && prof != QLatin1String("dev") && prof != QLatin1String("debug")) {
    spec.arguments << QStringLiteral("--profile") << prof;
  }
  if (settings.cargoNoDefaultFeatures) {
    spec.arguments << QStringLiteral("--no-default-features");
  }
  if (!settings.cargoFeatures.trimmed().isEmpty()) {
    spec.arguments << QStringLiteral("--features") << settings.cargoFeatures.trimmed();
  }
  if (!settings.cargoTargetTriple.trimmed().isEmpty()) {
    spec.arguments << QStringLiteral("--target") << settings.cargoTargetTriple.trimmed();
  }
  for (const QString& extra : MakeAutotoolsDetector::splitCommandArgs(settings.cargoExtraArgs)) {
    spec.arguments << extra;
  }

  spec.shellCommand = formatShellCommand(spec.program, spec.arguments);
  return spec;
}

BuildCommandSpec ToolchainBuildRunner::buildRustcStandaloneCommand(const QString& workspaceRoot,
                                                                   const QString& sourceFile,
                                                                   const ToolchainWorkspaceSettings& settings,
                                                                   QString* outBinaryPath,
                                                                   QString* errorOut) {
  BuildCommandSpec spec;
  if (!checkWorkspaceTrust(workspaceRoot, errorOut)) return spec;

  const QFileInfo srcFi(sourceFile.trimmed());
  if (!srcFi.exists() || !srcFi.isFile()) {
    if (errorOut) *errorOut = QStringLiteral("Standalone Rust source file not found: %1").arg(sourceFile);
    return spec;
  }
  QString rustcExe = QStandardPaths::findExecutable(QStringLiteral("rustc"));
  if (rustcExe.isEmpty()) rustcExe = QStringLiteral("rustc");

  const QString outBin = defaultRustcStandaloneOutputPath(srcFi, settings, true);
  if (outBinaryPath) *outBinaryPath = outBin;

  spec.buildSystem = BuildToolKind::Cargo;
  spec.program = rustcExe;
  spec.workingDirectory = srcFi.absolutePath();
  spec.resolvedBuildDir = QFileInfo(outBin).absolutePath();
  if (!settings.rustToolchain.trimmed().isEmpty()) {
    spec.environmentOverrides.insert(QStringLiteral("RUSTUP_TOOLCHAIN"), settings.rustToolchain.trimmed());
  }
  spec.arguments << QStringLiteral("-g");
  if (settings.cargoProfile.trimmed() == QLatin1String("release")) {
    spec.arguments << QStringLiteral("-O");
  }
  if (!settings.cargoTargetTriple.trimmed().isEmpty()) {
    spec.arguments << QStringLiteral("--target") << settings.cargoTargetTriple.trimmed();
  }
  for (const QString& extra : MakeAutotoolsDetector::splitCommandArgs(settings.cargoExtraArgs)) {
    spec.arguments << extra;
  }
  spec.arguments << srcFi.absoluteFilePath() << QStringLiteral("-o") << outBin;
  spec.shellCommand = formatShellCommand(spec.program, spec.arguments);
  return spec;
}

BuildCommandSpec ToolchainBuildRunner::buildRustcStandaloneCleanCommand(const QString& workspaceRoot,
                                                                        const QString& sourceFile,
                                                                        const ToolchainWorkspaceSettings& settings,
                                                                        QString* outBinaryPath,
                                                                        QString* errorOut) {
  BuildCommandSpec spec;
  if (!checkWorkspaceTrust(workspaceRoot, errorOut)) return spec;

  const QFileInfo srcFi(sourceFile.trimmed());
  if (!srcFi.exists() || !srcFi.isFile()) {
    if (errorOut) *errorOut = QStringLiteral("Standalone Rust source file not found: %1").arg(sourceFile);
    return spec;
  }
  const QString outBin = defaultRustcStandaloneOutputPath(srcFi, settings, false);
  if (outBinaryPath) *outBinaryPath = outBin;
  return makeSafeCleanFileSpec(BuildToolKind::Cargo, workspaceRoot, srcFi.absolutePath(), outBin, errorOut);
}

QString ToolchainBuildRunner::resolveRustDebuggerPath(const ToolchainWorkspaceSettings& settings, bool preferLldb) {
  if (preferLldb) {
    if (!settings.rustLldbPath.trimmed().isEmpty()) return settings.rustLldbPath.trimmed();
    return QStandardPaths::findExecutable(QStringLiteral("rust-lldb"));
  }
  if (!settings.rustGdbPath.trimmed().isEmpty()) return settings.rustGdbPath.trimmed();
  return QStandardPaths::findExecutable(QStringLiteral("rust-gdb"));
}

QString ToolchainBuildRunner::resolveTrustedRustDebuggerPath(const QString& workspaceRoot,
                                                             bool preferLldb,
                                                             const QString& targetBinary) {
  QString root = workspaceRoot.trimmed();
  auto hasCargoToml = [](const QString& dirPath) -> bool {
    return !dirPath.isEmpty() && QFileInfo::exists(QDir(dirPath).filePath(QStringLiteral("Cargo.toml")));
  };
  bool isRustProject = hasCargoToml(root);
  if (!isRustProject && !targetBinary.trimmed().isEmpty()) {
    QDir probe(QFileInfo(targetBinary.trimmed()).absolutePath());
    for (int depth = 0; depth < 6; ++depth) {
      if (hasCargoToml(probe.absolutePath())) {
        if (root.isEmpty()) root = probe.absolutePath();
        isRustProject = true;
        break;
      }
      if (!probe.cdUp()) break;
    }
  }
  if (!isRustProject || root.isEmpty()) return {};
  if (!ConfigManager::instance().isWorkspaceTrusted(root)) return {};

  const ToolchainWorkspaceSettings settings = ToolchainProjectDetector::loadWorkspaceSettings(root);
  QString candidate;
  if (preferLldb) {
    // Only honor an explicit user-configured rust_lldb_path for DAP; never auto-substitute CLI rust-lldb.
    if (settings.rustLldbPath.trimmed().isEmpty()) return {};
    candidate = resolveRustDebuggerPath(settings, true);
  } else {
    candidate = resolveRustDebuggerPath(settings, false);
  }
  candidate = candidate.trimmed();
  if (candidate.isEmpty()) return {};
  if (candidate.contains(QLatin1Char('/'))) {
    const QFileInfo fi(candidate);
    return (fi.exists() && fi.isFile() && fi.isExecutable()) ? fi.absoluteFilePath() : QString();
  }
  return QStandardPaths::findExecutable(candidate);
}

}  // namespace gridlock::core
