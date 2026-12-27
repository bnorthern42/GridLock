/**
 * @file ToolchainRunnerCommon.cpp
 * @brief Shared trust-gated tool probing, executable lookup, workspace-contained clean-file
 *        helpers, and `ToolchainBuildRunner::detectTools()`.
 */

#include "ToolchainRunnerCommon.hpp"

#include "MakeAutotoolsRunner.hpp"
#include "../process/TrustedProcessRunner.hpp"
#include "../utils/WorkspaceSecurityGuard.hpp"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

namespace gridlock::core {

namespace toolchain_runner_detail {

QString formatShellCommand(const QString& program, const QStringList& args) {
  return utils::WorkspaceSecurityGuard::formatShellCommandPreview(program, args);
}

QString probeToolFirstLine(const QString& exe, const QStringList& args, bool* exitOkOut,
                           int timeoutMs) {
  if (exitOkOut) *exitOkOut = false;
  if (exe.trimmed().isEmpty()) return {};
  process::ProcessRequest req;
  req.program = exe;
  req.args = args;
  req.trustPolicy = process::ProcessTrustPolicy::SystemToolReadOnly;
  req.localePolicy = process::ProcessLocalePolicy::MachineParseUtf8;
  req.timeoutMs = timeoutMs;
  req.maxStdoutBytes = 1024LL * 1024LL;
  req.mergeStderrIntoStdout = true;
  const process::ProcessResult res = process::TrustedProcessRunner::sharedDefault().runBoundedSync(req);
  if (!res.started || res.timedOut) return {};
  if (exitOkOut) *exitOkOut = res.succeeded();
  const QString out = QString::fromUtf8(res.stdoutBytes).trimmed();
  const int nl = out.indexOf(QLatin1Char('\n'));
  return (nl >= 0 ? out.left(nl) : out).trimmed();
}

QString resolveRustupExecutable() {
  QString rustupExe = QStandardPaths::findExecutable(QStringLiteral("rustup"));
  if (rustupExe.isEmpty()) {
    const QString homeRustup = QDir::home().filePath(QStringLiteral(".cargo/bin/rustup"));
    if (QFileInfo(homeRustup).isExecutable()) rustupExe = homeRustup;
  }
  return rustupExe;
}

QString resolveExecutable(const QString& customPath, const QString& defaultName) {
  const QString trimmed = customPath.trimmed();
  if (!trimmed.isEmpty()) {
    const QFileInfo fi(trimmed);
    if (fi.exists() && fi.isExecutable()) return fi.absoluteFilePath();
    const QString found = QStandardPaths::findExecutable(trimmed);
    if (!found.isEmpty()) return found;
    return trimmed;
  }
  return QStandardPaths::findExecutable(defaultName);
}

BuildCommandSpec makeSafeCleanFileSpec(BuildToolKind kind, const QString& workspaceRoot,
                                       const QString& workDir, const QString& candidatePath,
                                       QString* errorOut) {
  BuildCommandSpec spec;
  QString validatedPath;
  if (!utils::WorkspaceSecurityGuard::validatePathWithinWorkspace(candidatePath, workspaceRoot, &validatedPath,
                                                                  errorOut, false)) {
    return spec;
  }
  spec.buildSystem = kind;
  spec.workingDirectory = workDir;
  spec.resolvedBuildDir = workDir;
  spec.fileToRemove = validatedPath;
  spec.workspaceRoot = workspaceRoot;
  spec.shellCommand = QStringLiteral("remove %1").arg(utils::WorkspaceSecurityGuard::shellQuotePosix(validatedPath));
  return spec;
}

}  // namespace toolchain_runner_detail

bool ToolchainBuildRunner::checkWorkspaceTrust(const QString& workspaceRoot, QString* errorOut) {
  return MakeAutotoolsRunner::checkWorkspaceTrust(workspaceRoot, errorOut);
}

ToolchainAvailability ToolchainBuildRunner::detectTools(const QString& customOdinPath,
                                                        const QString& customZigPath,
                                                        bool allowCustomToolPaths) {
  using toolchain_runner_detail::probeToolFirstLine;
  using toolchain_runner_detail::resolveExecutable;
  using toolchain_runner_detail::resolveRustupExecutable;

  ToolchainAvailability t;
  t.cargoPath = QStandardPaths::findExecutable(QStringLiteral("cargo"));
  t.hasCargo = !t.cargoPath.isEmpty();
  if (t.hasCargo) {
    bool ok = false;
    const QString ver = probeToolFirstLine(t.cargoPath, {QStringLiteral("--version")}, &ok);
    if (ok) t.cargoVersion = ver;
  }

  t.rustcPath = QStandardPaths::findExecutable(QStringLiteral("rustc"));
  t.hasRustc = !t.rustcPath.isEmpty();
  if (t.hasRustc) {
    bool ok = false;
    const QString ver = probeToolFirstLine(t.rustcPath, {QStringLiteral("--version")}, &ok);
    if (ok) t.rustcVersion = ver;
  }

  t.rustupPath = resolveRustupExecutable();
  t.hasRustup = !t.rustupPath.isEmpty();
  t.systemCargoShadowsRustup = detectCargoShadowsRustup(t.cargoPath, t.rustupPath, &t.cargoShadowWarning);

  t.rustGdbPath = QStandardPaths::findExecutable(QStringLiteral("rust-gdb"));
  t.hasRustGdb = !t.rustGdbPath.isEmpty();
  t.rustLldbPath = QStandardPaths::findExecutable(QStringLiteral("rust-lldb"));
  t.hasRustLldb = !t.rustLldbPath.isEmpty();

  const QString customOdinTrim = customOdinPath.trimmed();
  if (!customOdinTrim.isEmpty() && !allowCustomToolPaths) {
    t.odinPath = customOdinTrim;
    t.hasOdin = false;
    t.customOdinPathDeferred = true;
  } else {
    t.odinPath = resolveExecutable(customOdinTrim, QStringLiteral("odin"));
    if (!t.odinPath.isEmpty() && QFileInfo(t.odinPath).isExecutable()) {
      bool exitOk = false;
      const QString ver = probeToolFirstLine(t.odinPath, {QStringLiteral("version")}, &exitOk);
      if (exitOk && isValidOdinVersionOutput(ver)) {
        t.hasOdin = true;
        t.odinVersion = ver;
      } else {
        t.hasOdin = false;
        t.odinRejected = true;
        t.odinRejectionReason =
            QStringLiteral("Executable '%1' does not identify as the Odin programming language compiler "
                           "(expected 'odin version ...').")
                .arg(t.odinPath);
      }
    }
  }

  const QString customZigTrim = customZigPath.trimmed();
  if (!customZigTrim.isEmpty() && !allowCustomToolPaths) {
    t.zigPath = customZigTrim;
    t.hasZig = false;
    t.customZigPathDeferred = true;
  } else {
    t.zigPath = resolveExecutable(customZigTrim, QStringLiteral("zig"));
    if (!t.zigPath.isEmpty() && QFileInfo(t.zigPath).isExecutable()) {
      bool exitOk = false;
      const QString ver = probeToolFirstLine(t.zigPath, {QStringLiteral("version")}, &exitOk);
      if (exitOk && !ver.isEmpty()) {
        t.hasZig = true;
        t.zigVersion = ver;
      }
    }
  }
  return t;
}

}  // namespace gridlock::core
