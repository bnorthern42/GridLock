/**
 * @file LxdLxcExecutionTarget.cpp
 * @brief Implementation of LXD (`lxc exec` / `lxc file push`) and LXC (`lxc-attach`) execution target.
 */

#include "LxdLxcExecutionTarget.hpp"

#include "ExecutionTargetSecurity.hpp"
#include "../managers/LaunchConfigManager.hpp"
#include "../process/TrustedProcessRunner.hpp"

#include <algorithm>

namespace gridlock::core::execution {
namespace {

bool validateLxdInstanceFields(const LxdLxcTargetSettings& s, bool isLxd, QString* outError) {
  if (!validateSafeToken(s.instanceName, QStringLiteral("LXD/LXC instance name"), false, outError)) {
    return false;
  }
  if (isLxd) {
    if (!s.remoteName.trimmed().isEmpty() &&
        !validateSafeToken(s.remoteName, QStringLiteral("LXD remote name"), false, outError)) {
      return false;
    }
    if (!s.projectName.trimmed().isEmpty() &&
        !validateSafeToken(s.projectName, QStringLiteral("LXD project name"), false, outError)) {
      return false;
    }
  }
  if (!s.containerWorkDir.trimmed().isEmpty() &&
      !validateSafePathArg(s.containerWorkDir, QStringLiteral("Container working directory"), true, outError)) {
    return false;
  }
  if (!s.userSpec.trimmed().isEmpty() && !validateUserSpec(s.userSpec, outError)) {
    return false;
  }
  return true;
}

QString formatLxdInstanceTarget(const LxdLxcTargetSettings& s) {
  const QString inst = s.instanceName.trimmed();
  const QString rem = s.remoteName.trimmed();
  return rem.isEmpty() ? inst : QStringLiteral("%1:%2").arg(rem, inst);
}

ExecutionCommandSpec buildContainerExec(const LaunchConfiguration& cfg,
                                        const QString& workspaceRoot,
                                        const QStringList& innerCommand) {
  ExecutionCommandSpec spec;
  const auto& s = cfg.executionTarget.lxdLxc;
  const bool isLxd = (s.mode.trimmed().toLower() != QLatin1String("lxc"));
  QString err;
  if (!validateLxdInstanceFields(s, isLxd, &err)) {
    spec.errorMessage = err;
    return spec;
  }
  QStringList extraTokens;
  if (!s.extraFlags.trimmed().isEmpty() &&
      !parseSafeArgvTokens(s.extraFlags, &extraTokens, true, &err)) {
    spec.errorMessage = err;
    return spec;
  }

  QStringList envKeys = cfg.environmentMap.keys();
  std::sort(envKeys.begin(), envKeys.end());
  for (const QString& k : envKeys) {
    if (!k.trimmed().isEmpty() &&
        !validateSafeToken(k, QStringLiteral("Environment variable key"), false, &err)) {
      spec.errorMessage = err;
      return spec;
    }
  }

  if (isLxd) {
    spec.program = QStringLiteral("lxc");
    if (!s.projectName.trimmed().isEmpty() && s.projectName.trimmed() != QLatin1String("default")) {
      spec.args << QStringLiteral("--project") << s.projectName.trimmed();
    }
    spec.args << QStringLiteral("exec");
    if (!s.containerWorkDir.trimmed().isEmpty()) {
      spec.args << QStringLiteral("--cwd") << s.containerWorkDir.trimmed();
    }
    if (!s.userSpec.trimmed().isEmpty()) {
      spec.args << QStringLiteral("--user") << s.userSpec.trimmed();
    }
    for (const QString& k : envKeys) {
      if (!k.trimmed().isEmpty()) {
        spec.args << QStringLiteral("--env")
                  << QStringLiteral("%1=%2").arg(k.trimmed(), cfg.environmentMap.value(k));
      }
    }
    spec.args << extraTokens << formatLxdInstanceTarget(s) << QStringLiteral("--") << innerCommand;
  } else {
    spec.program = QStringLiteral("lxc-attach");
    spec.args << QStringLiteral("-n") << s.instanceName.trimmed();
    for (const QString& k : envKeys) {
      if (!k.trimmed().isEmpty()) {
        spec.args << QStringLiteral("-v")
                  << QStringLiteral("%1=%2").arg(k.trimmed(), cfg.environmentMap.value(k));
      }
    }
    spec.args << extraTokens << QStringLiteral("--") << innerCommand;
  }

  spec.workingDir = workspaceRoot;
  spec.valid = true;
  spec.requiresWorkspaceTrust = true;
  return spec;
}

}  // namespace

TargetAvailabilityResult LxdLxcExecutionTarget::checkAvailability(
    const QString& workspaceRoot,
    process::IProcessRunner* runner) const {
  return checkAvailabilityForMode(QStringLiteral("lxd"), workspaceRoot, runner);
}

TargetAvailabilityResult LxdLxcExecutionTarget::checkAvailabilityForMode(
    const QString& mode,
    const QString& workspaceRoot,
    process::IProcessRunner* runner) const {
  process::IProcessRunner* eff = runner ? runner : &process::TrustedProcessRunner::sharedDefault();
  if (!eff->isWorkspaceTrusted(workspaceRoot)) {
    return TargetAvailabilityResult{
        false, true, QString(),
        QStringLiteral("Workspace is untrusted; trust workspace to probe LXD/LXC.")};
  }
  const bool isLxc = (mode.trimmed().toLower() == QLatin1String("lxc"));
  const QStringList candidates = isLxc ? QStringList{QStringLiteral("lxc-attach")}
                                       : QStringList{QStringLiteral("lxc"), QStringLiteral("lxc-attach")};
  for (const QString& tool : candidates) {
    process::ProcessRequest req;
    req.program = tool;
    req.args = {QStringLiteral("--version")};
    req.workspaceRoot = workspaceRoot;
    req.trustPolicy = process::ProcessTrustPolicy::WorkspaceTrustedRequired;
    req.timeoutMs = 3000;
    const auto res = eff->runBoundedSync(req);
    if (res.succeeded()) {
      const QString ver = QString::fromUtf8(res.stdoutBytes).trimmed().section(QLatin1Char('\n'), 0, 0);
      return TargetAvailabilityResult{true, false, tool,
                                      ver.isEmpty() ? QStringLiteral("%1 available").arg(tool) : ver};
    }
  }
  return TargetAvailabilityResult{
      false, false, QString(),
      QStringLiteral("Neither lxc nor lxc-attach responded to --version.")};
}

ExecutionCommandSpec LxdLxcExecutionTarget::beforeLaunchCommand(
    const LaunchConfiguration& cfg,
    const QString& workspaceRoot,
    process::IProcessRunner*) const {
  ExecutionCommandSpec spec;
  const auto& s = cfg.executionTarget.lxdLxc;
  if (s.mode.trimmed().toLower() == QLatin1String("lxc") || !s.pushBinaryBeforeLaunch) {
    return spec;
  }
  QString err;
  if (!validateLxdInstanceFields(s, true, &err)) {
    spec.errorMessage = err;
    return spec;
  }
  const QString localBin = cfg.targetBinary.trimmed();
  const QString remoteBin = s.remoteBinaryPath.trimmed().isEmpty() ? localBin : s.remoteBinaryPath.trimmed();
  if (!validateSafePathArg(localBin, QStringLiteral("Local binary path"), true, &err) ||
      !validateSafePathArg(remoteBin, QStringLiteral("Container binary path"), true, &err)) {
    spec.errorMessage = err;
    return spec;
  }
  const QString normRemote = remoteBin.startsWith(QLatin1Char('/'))
                                 ? remoteBin
                                 : (QStringLiteral("/") + remoteBin);
  spec.program = QStringLiteral("lxc");
  if (!s.projectName.trimmed().isEmpty() && s.projectName.trimmed() != QLatin1String("default")) {
    spec.args << QStringLiteral("--project") << s.projectName.trimmed();
  }
  spec.args << QStringLiteral("file") << QStringLiteral("push") << localBin
            << QStringLiteral("%1%2").arg(formatLxdInstanceTarget(s), normRemote);
  spec.workingDir = workspaceRoot;
  spec.valid = true;
  spec.requiresWorkspaceTrust = true;
  return spec;
}

ExecutionCommandSpec LxdLxcExecutionTarget::buildCommand(
    const LaunchConfiguration& cfg,
    const QString& workspaceRoot,
    process::IProcessRunner*) const {
  ExecutionCommandSpec spec;
  const auto& s = cfg.executionTarget.lxdLxc;
  const QString bin = s.remoteBinaryPath.trimmed().isEmpty() ? cfg.targetBinary.trimmed()
                                                             : s.remoteBinaryPath.trimmed();
  QString err;
  if (!validateSafePathArg(bin, QStringLiteral("Container binary path"), true, &err)) {
    spec.errorMessage = err;
    return spec;
  }
  QStringList progArgs;
  if (!parseSafeArgvTokens(cfg.programArgs, &progArgs, true, &err)) {
    spec.errorMessage = err;
    return spec;
  }
  QStringList inner;
  inner << bin << progArgs;
  return buildContainerExec(cfg, workspaceRoot, inner);
}

ExecutionDebugAttachSpec LxdLxcExecutionTarget::debugAttachSpec(
    const LaunchConfiguration& cfg,
    const QString& workspaceRoot,
    process::IProcessRunner* runner) const {
  ExecutionDebugAttachSpec dbg;
  const auto& s = cfg.executionTarget.lxdLxc;
  const QString mode = s.debugMode.trimmed().toLower();
  if (mode == QLatin1String("direct")) {
    dbg.launchServerCommand = buildCommand(cfg, workspaceRoot, runner);
    dbg.beforeLaunchCommand = beforeLaunchCommand(cfg, workspaceRoot, runner);
    dbg.valid = dbg.launchServerCommand.valid;
    dbg.usesRemoteDebugServer = false;
    dbg.debugServerKind = QStringLiteral("none");
    dbg.errorMessage = dbg.launchServerCommand.errorMessage;
    return dbg;
  }

  const QString bin = s.remoteBinaryPath.trimmed().isEmpty() ? cfg.targetBinary.trimmed()
                                                             : s.remoteBinaryPath.trimmed();
  QString err;
  if (!validateSafePathArg(bin, QStringLiteral("Container binary path"), true, &err)) {
    dbg.errorMessage = err;
    return dbg;
  }
  QStringList progArgs;
  if (!parseSafeArgvTokens(cfg.programArgs, &progArgs, true, &err)) {
    dbg.errorMessage = err;
    return dbg;
  }
  const int port = std::clamp(s.debugPort, 1, 65535);
  QStringList inner;
  if (mode == QLatin1String("lldb-server")) {
    inner << QStringLiteral("lldb-server") << QStringLiteral("gdbserver")
          << QStringLiteral("*:%1").arg(port) << QStringLiteral("--") << bin << progArgs;
    dbg.debugServerKind = QStringLiteral("lldb-server");
  } else {
    inner << QStringLiteral("gdbserver") << QStringLiteral(":%1").arg(port) << bin << progArgs;
    dbg.debugServerKind = QStringLiteral("gdbserver");
  }
  dbg.launchServerCommand = buildContainerExec(cfg, workspaceRoot, inner);
  dbg.beforeLaunchCommand = beforeLaunchCommand(cfg, workspaceRoot, runner);
  dbg.valid = dbg.launchServerCommand.valid;
  dbg.usesRemoteDebugServer = true;
  dbg.host = QStringLiteral("127.0.0.1");
  dbg.port = port;
  dbg.errorMessage = dbg.launchServerCommand.errorMessage;
  return dbg;
}

QHash<QString, QString> LxdLxcExecutionTarget::serialize(const ExecutionTargetConfig& cfg) const {
  const auto& s = cfg.lxdLxc;
  QHash<QString, QString> m;
  m.insert(QStringLiteral("mode"), s.mode.trimmed().isEmpty() ? QStringLiteral("lxd") : s.mode.trimmed().toLower());
  if (!s.instanceName.trimmed().isEmpty()) m.insert(QStringLiteral("instance"), s.instanceName.trimmed());
  if (!s.remoteName.trimmed().isEmpty()) m.insert(QStringLiteral("remote"), s.remoteName.trimmed());
  if (!s.projectName.trimmed().isEmpty()) m.insert(QStringLiteral("project"), s.projectName.trimmed());
  if (!s.containerWorkDir.trimmed().isEmpty()) m.insert(QStringLiteral("workdir"), s.containerWorkDir.trimmed());
  if (!s.remoteBinaryPath.trimmed().isEmpty()) m.insert(QStringLiteral("remote_binary"), s.remoteBinaryPath.trimmed());
  m.insert(QStringLiteral("push_binary"), s.pushBinaryBeforeLaunch ? QStringLiteral("true") : QStringLiteral("false"));
  if (!s.userSpec.trimmed().isEmpty()) m.insert(QStringLiteral("user"), s.userSpec.trimmed());
  if (!s.extraFlags.trimmed().isEmpty()) m.insert(QStringLiteral("extra_flags"), s.extraFlags.trimmed());
  m.insert(QStringLiteral("debug_mode"), s.debugMode.trimmed().isEmpty() ? QStringLiteral("gdbserver") : s.debugMode.trimmed().toLower());
  m.insert(QStringLiteral("debug_port"), QString::number(std::clamp(s.debugPort, 1, 65535)));
  return m;
}

void LxdLxcExecutionTarget::deserialize(const QHash<QString, QString>& map,
                                        ExecutionTargetConfig& cfg) const {
  auto& s = cfg.lxdLxc;
  if (map.contains(QStringLiteral("mode"))) s.mode = map.value(QStringLiteral("mode")).trimmed().toLower();
  s.instanceName = map.value(QStringLiteral("instance")).trimmed();
  if (map.contains(QStringLiteral("remote"))) s.remoteName = map.value(QStringLiteral("remote")).trimmed();
  if (map.contains(QStringLiteral("project"))) s.projectName = map.value(QStringLiteral("project")).trimmed();
  if (map.contains(QStringLiteral("workdir"))) s.containerWorkDir = map.value(QStringLiteral("workdir")).trimmed();
  s.remoteBinaryPath = map.value(QStringLiteral("remote_binary")).trimmed();
  s.pushBinaryBeforeLaunch = (map.value(QStringLiteral("push_binary")).trimmed().toLower() == QLatin1String("true"));
  s.userSpec = map.value(QStringLiteral("user")).trimmed();
  s.extraFlags = map.value(QStringLiteral("extra_flags")).trimmed();
  if (map.contains(QStringLiteral("debug_mode"))) s.debugMode = map.value(QStringLiteral("debug_mode")).trimmed().toLower();
  bool portOk = false;
  const int p = map.value(QStringLiteral("debug_port")).toInt(&portOk);
  if (portOk && p >= 1 && p <= 65535) s.debugPort = p;
}

}  // namespace gridlock::core::execution
