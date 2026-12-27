/**
 * @file ZigBuildRunner.cpp
 * @brief Trust-gated `zig build --list-steps` discovery and `zig build` / `zig build-exe` synthesis.
 */

#include "ToolchainBuildRunner.hpp"
#include "ToolchainProjectDetector.hpp"
#include "ToolchainRunnerCommon.hpp"

#include "MakeAutotoolsDetector.hpp"
#include "../process/TrustedProcessRunner.hpp"

#include <QDir>
#include <QFileInfo>

namespace gridlock::core {

using toolchain_runner_detail::formatShellCommand;
using toolchain_runner_detail::kMaxDiscoveryBytes;
using toolchain_runner_detail::makeSafeCleanFileSpec;
using toolchain_runner_detail::resolveExecutable;

ZigStepsResult ToolchainBuildRunner::queryZigBuildSteps(const QString& workspaceRoot,
                                                        const QString& projectRoot,
                                                        const QString& customZigPath,
                                                        int timeoutMs) {
  ZigStepsResult res;
  if (!checkWorkspaceTrust(workspaceRoot, &res.errorMessage)) return res;

  const QString workDir = projectRoot.trimmed().isEmpty() ? workspaceRoot : projectRoot;
  if (!QFileInfo::exists(QDir(workDir).filePath(QStringLiteral("build.zig")))) {
    res.errorMessage = QStringLiteral("No build.zig found in %1.").arg(workDir);
    return res;
  }
  const QString zigExe = resolveExecutable(customZigPath, QStringLiteral("zig"));
  if (zigExe.isEmpty() || !QFileInfo(zigExe).isExecutable()) {
    res.errorMessage = QStringLiteral("zig executable not found.");
    return res;
  }

  process::ProcessRequest req;
  req.program = zigExe;
  req.args = {QStringLiteral("build"), QStringLiteral("--list-steps")};
  req.workingDir = workDir;
  req.workspaceRoot = workspaceRoot;
  req.trustPolicy = process::ProcessTrustPolicy::WorkspaceTrustedRequired;
  req.localePolicy = process::ProcessLocalePolicy::MachineParseUtf8;
  req.timeoutMs = timeoutMs;
  req.maxStdoutBytes = kMaxDiscoveryBytes;
  const process::ProcessResult procRes = process::TrustedProcessRunner::sharedDefault().runBoundedSync(req);
  if (!procRes.started || procRes.timedOut) {
    res.errorMessage = QStringLiteral("zig build --list-steps timed out or failed to start.");
    return res;
  }
  if (!procRes.succeeded()) {
    res.errorMessage = QString::fromUtf8(procRes.stderrBytes).trimmed();
    if (res.errorMessage.isEmpty()) res.errorMessage = QStringLiteral("zig build --list-steps failed.");
    return res;
  }
  res.steps = ToolchainProjectDetector::parseZigListSteps(QString::fromUtf8(procRes.stdoutBytes));
  res.ok = true;
  return res;
}

BuildCommandSpec ToolchainBuildRunner::buildZigCommand(const QString& workspaceRoot,
                                                       const ToolchainProjectDetection& detection,
                                                       const ToolchainWorkspaceSettings& settings,
                                                       ToolchainBuildAction action,
                                                       QString* outBinaryPath,
                                                       QString* errorOut) {
  BuildCommandSpec spec;
  if (!checkWorkspaceTrust(workspaceRoot, errorOut)) return spec;

  const QString workDir = !detection.projectRoot.isEmpty() ? detection.projectRoot : workspaceRoot;
  QString zigExe = resolveExecutable(settings.zigPath, QStringLiteral("zig"));
  if (zigExe.isEmpty()) zigExe = QStringLiteral("zig");

  const QString opt = settings.zigOptimize.trimmed().isEmpty() ? QStringLiteral("Debug")
                                                               : settings.zigOptimize.trimmed();

  const bool hasBuildZig = (detection.kind == ToolchainBuildKind::ZigBuild) &&
                           QFileInfo::exists(QDir(workDir).filePath(QStringLiteral("build.zig")));
  if (hasBuildZig) {
    spec.buildSystem = BuildToolKind::Zig;
    spec.program = zigExe;
    spec.workingDirectory = workDir;
    spec.resolvedBuildDir = QDir(workDir).filePath(QStringLiteral("zig-out"));
    if (action == ToolchainBuildAction::Clean) {
      spec.arguments << QStringLiteral("build") << QStringLiteral("uninstall");
      spec.shellCommand = formatShellCommand(spec.program, spec.arguments);
      return spec;
    }
    spec.arguments << QStringLiteral("build");
    if (action == ToolchainBuildAction::Test) {
      spec.arguments << QStringLiteral("test");
    } else if (!settings.zigStep.trimmed().isEmpty() && settings.zigStep.trimmed() != QLatin1String("install")) {
      spec.arguments << settings.zigStep.trimmed();
    }
    spec.arguments << QStringLiteral("-Doptimize=%1").arg(opt);
    if (!settings.zigTargetTriple.trimmed().isEmpty()) {
      spec.arguments << QStringLiteral("-Dtarget=%1").arg(settings.zigTargetTriple.trimmed());
    }
    for (const QString& extra : MakeAutotoolsDetector::splitCommandArgs(settings.zigExtraArgs)) {
      spec.arguments << extra;
    }
    spec.shellCommand = formatShellCommand(spec.program, spec.arguments);
    return spec;
  }

  // Standalone single-file fallback (`zig build-exe <file> -O <opt>`).
  const QFileInfo srcFi(detection.singleSourceFile.trimmed());
  if (!srcFi.exists() || !srcFi.isFile()) {
    if (errorOut) *errorOut = QStringLiteral("No build.zig or standalone .zig file found in %1.").arg(workDir);
    return {};
  }
  QString outBin;
  if (!settings.outputBinaryOverride.trimmed().isEmpty()) {
    outBin = QDir::isAbsolutePath(settings.outputBinaryOverride.trimmed())
                 ? settings.outputBinaryOverride.trimmed()
                 : QDir(srcFi.absolutePath()).filePath(settings.outputBinaryOverride.trimmed());
  } else {
    outBin = QDir(srcFi.absolutePath()).filePath(srcFi.completeBaseName());
  }
  if (outBinaryPath) *outBinaryPath = QDir::cleanPath(outBin);

  if (action == ToolchainBuildAction::Clean) {
    return makeSafeCleanFileSpec(BuildToolKind::Zig, workspaceRoot, srcFi.absolutePath(), outBin, errorOut);
  }

  spec.buildSystem = BuildToolKind::Zig;
  spec.program = zigExe;
  spec.workingDirectory = workDir;
  spec.resolvedBuildDir = QFileInfo(outBin).absolutePath();
  spec.arguments << ((action == ToolchainBuildAction::Test) ? QStringLiteral("test") : QStringLiteral("build-exe"))
                 << srcFi.absoluteFilePath() << QStringLiteral("-O") << opt;
  if (!settings.zigTargetTriple.trimmed().isEmpty()) {
    spec.arguments << QStringLiteral("-target") << settings.zigTargetTriple.trimmed();
  }
  if (action != ToolchainBuildAction::Test) {
    spec.arguments << QStringLiteral("-femit-bin=%1").arg(outBin);
  }
  for (const QString& extra : MakeAutotoolsDetector::splitCommandArgs(settings.zigExtraArgs)) {
    spec.arguments << extra;
  }
  spec.shellCommand = formatShellCommand(spec.program, spec.arguments);
  return spec;
}

}  // namespace gridlock::core
