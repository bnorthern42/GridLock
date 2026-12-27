/**
 * @file RemoteExecutionTarget.cpp
 * @brief Implementation of Remote SSH / gdbserver / lldb-server execution target provider.
 */

#include "RemoteExecutionTarget.hpp"

#include "ExecutionTargetSecurity.hpp"
#include "../managers/LaunchConfigManager.hpp"
#include "../process/TrustedProcessRunner.hpp"
#include "../utils/WorkspaceSecurityGuard.hpp"

#include <algorithm>

namespace gridlock::core::execution {
namespace {

bool validateRemoteFields(const RemoteTargetSettings& r, QString* outError) {
  if (!validateSafeToken(r.host, QStringLiteral("Remote host"), false, outError)) return false;
  if (!r.user.trimmed().isEmpty() &&
      !validateSafeToken(r.user, QStringLiteral("SSH username"), false, outError)) {
    return false;
  }
  if (r.sshPort < 1 || r.sshPort > 65535) {
    if (outError) *outError = QStringLiteral("SSH port must be in range 1..65535.");
    return false;
  }
  if (r.authMethod.trimmed().toLower() == QLatin1String("identity_file")) {
    if (!validateSafePathArg(r.identityFile, QStringLiteral("SSH identity file"), true, outError)) {
      return false;
    }
  }
  if (!r.remoteWorkDir.trimmed().isEmpty() &&
      !validateSafePathArg(r.remoteWorkDir, QStringLiteral("Remote working directory"), true, outError)) {
    return false;
  }
  return true;
}

QString formatSshDestination(const RemoteTargetSettings& r) {
  const QString u = r.user.trimmed();
  return u.isEmpty() ? r.host.trimmed() : QStringLiteral("%1@%2").arg(u, r.host.trimmed());
}

QStringList buildBaseSshArgs(const RemoteTargetSettings& r, bool includeConnectTimeout) {
  QStringList args;
  args << QStringLiteral("-o") << QStringLiteral("BatchMode=yes");
  if (includeConnectTimeout) {
    args << QStringLiteral("-o") << QStringLiteral("ConnectTimeout=5");
  }
  args << QStringLiteral("-p") << QString::number(std::clamp(r.sshPort, 1, 65535));
  if (r.authMethod.trimmed().toLower() == QLatin1String("identity_file") &&
      !r.identityFile.trimmed().isEmpty()) {
    args << QStringLiteral("-i") << r.identityFile.trimmed();
  }
  args << QStringLiteral("--") << formatSshDestination(r);
  return args;
}

QString quoteRemoteExecChain(const RemoteTargetSettings& r,
                             const QHash<QString, QString>& envMap,
                             const QStringList& remoteTokens) {
  using utils::WorkspaceSecurityGuard;
  QStringList parts;
  if (!r.remoteWorkDir.trimmed().isEmpty()) {
    parts << QStringLiteral("cd %1 &&").arg(WorkspaceSecurityGuard::shellQuotePosix(r.remoteWorkDir.trimmed()));
  }
  QStringList envKeys = envMap.keys();
  std::sort(envKeys.begin(), envKeys.end());
  for (const QString& k : envKeys) {
    const QString key = k.trimmed();
    if (key.isEmpty()) continue;
    parts << QStringLiteral("%1=%2").arg(key, WorkspaceSecurityGuard::shellQuotePosix(envMap.value(k)));
  }
  for (const QString& tok : remoteTokens) {
    parts << WorkspaceSecurityGuard::shellQuotePosix(tok);
  }
  return parts.join(QLatin1Char(' '));
}

}  // namespace

TargetAvailabilityResult RemoteExecutionTarget::checkAvailability(
    const QString& workspaceRoot,
    process::IProcessRunner* runner) const {
  process::IProcessRunner* eff = runner ? runner : &process::TrustedProcessRunner::sharedDefault();
  if (!eff->isWorkspaceTrusted(workspaceRoot)) {
    return TargetAvailabilityResult{
        false, true, QString(),
        QStringLiteral("Workspace is untrusted; trust workspace to probe SSH.")};
  }
  process::ProcessRequest req;
  req.program = QStringLiteral("ssh");
  req.args = {QStringLiteral("-V")};
  req.workspaceRoot = workspaceRoot;
  req.trustPolicy = process::ProcessTrustPolicy::WorkspaceTrustedRequired;
  req.mergeStderrIntoStdout = true;
  req.timeoutMs = 3000;
  const auto res = eff->runBoundedSync(req);
  if (res.succeeded()) {
    const QString ver = QString::fromUtf8(res.stdoutBytes).trimmed().section(QLatin1Char('\n'), 0, 0);
    return TargetAvailabilityResult{true, false, QStringLiteral("ssh"),
                                    ver.isEmpty() ? QStringLiteral("ssh available") : ver};
  }
  return TargetAvailabilityResult{false, false, QString(),
                                  QStringLiteral("OpenSSH client (ssh) not found on PATH.")};
}

ExecutionCommandSpec RemoteExecutionTarget::buildTestConnectionCommand(
    const RemoteTargetSettings& settings,
    const QString& workspaceRoot) const {
  ExecutionCommandSpec spec;
  QString err;
  if (!validateRemoteFields(settings, &err)) {
    spec.errorMessage = err;
    return spec;
  }
  spec.program = QStringLiteral("ssh");
  spec.args = buildBaseSshArgs(settings, true);
  spec.args << QStringLiteral("true");
  spec.workingDir = workspaceRoot;
  spec.valid = true;
  spec.requiresWorkspaceTrust = true;
  return spec;
}

ExecutionCommandSpec RemoteExecutionTarget::beforeLaunchCommand(
    const LaunchConfiguration& cfg,
    const QString& workspaceRoot,
    process::IProcessRunner*) const {
  ExecutionCommandSpec spec;
  const auto& r = cfg.executionTarget.remote;
  const QString deploy = r.deployMethod.trimmed().toLower();
  if (deploy != QLatin1String("scp") && deploy != QLatin1String("rsync")) return spec;

  QString err;
  if (!validateRemoteFields(r, &err)) {
    spec.errorMessage = err;
    return spec;
  }
  const QString localBin = cfg.targetBinary.trimmed();
  const QString remoteBin = r.remoteBinaryPath.trimmed().isEmpty() ? localBin : r.remoteBinaryPath.trimmed();
  if (!validateSafePathArg(localBin, QStringLiteral("Local binary path"), true, &err) ||
      !validateSafePathArg(remoteBin, QStringLiteral("Remote binary path"), true, &err)) {
    spec.errorMessage = err;
    return spec;
  }
  const QString remoteDest = QStringLiteral("%1:%2").arg(formatSshDestination(r), remoteBin);

  if (deploy == QLatin1String("scp")) {
    spec.program = QStringLiteral("scp");
    spec.args << QStringLiteral("-o") << QStringLiteral("BatchMode=yes")
              << QStringLiteral("-P") << QString::number(std::clamp(r.sshPort, 1, 65535));
    if (r.authMethod.trimmed().toLower() == QLatin1String("identity_file") &&
        !r.identityFile.trimmed().isEmpty()) {
      spec.args << QStringLiteral("-i") << r.identityFile.trimmed();
    }
    spec.args << QStringLiteral("--") << localBin << remoteDest;
  } else {
    spec.program = QStringLiteral("rsync");
    QString rsh = QStringLiteral("ssh -o BatchMode=yes -p %1").arg(std::clamp(r.sshPort, 1, 65535));
    if (r.authMethod.trimmed().toLower() == QLatin1String("identity_file") &&
        !r.identityFile.trimmed().isEmpty()) {
      rsh += QStringLiteral(" -i ") + utils::WorkspaceSecurityGuard::shellQuotePosix(r.identityFile.trimmed());
    }
    spec.args << QStringLiteral("-az") << QStringLiteral("-e") << rsh
              << QStringLiteral("--") << localBin << remoteDest;
  }
  spec.workingDir = workspaceRoot;
  spec.valid = true;
  spec.requiresWorkspaceTrust = true;
  return spec;
}

ExecutionCommandSpec RemoteExecutionTarget::buildCommand(
    const LaunchConfiguration& cfg,
    const QString& workspaceRoot,
    process::IProcessRunner*) const {
  ExecutionCommandSpec spec;
  const auto& r = cfg.executionTarget.remote;
  QString err;
  if (!validateRemoteFields(r, &err)) {
    spec.errorMessage = err;
    return spec;
  }
  const QString remoteBin = r.remoteBinaryPath.trimmed().isEmpty() ? cfg.targetBinary.trimmed()
                                                                   : r.remoteBinaryPath.trimmed();
  if (!validateSafePathArg(remoteBin, QStringLiteral("Remote binary path"), true, &err)) {
    spec.errorMessage = err;
    return spec;
  }
  QStringList progArgs;
  if (!parseSafeArgvTokens(cfg.programArgs, &progArgs, true, &err)) {
    spec.errorMessage = err;
    return spec;
  }
  for (auto it = cfg.environmentMap.constBegin(); it != cfg.environmentMap.constEnd(); ++it) {
    if (!it.key().trimmed().isEmpty() &&
        !validateSafeToken(it.key(), QStringLiteral("Environment variable key"), false, &err)) {
      spec.errorMessage = err;
      return spec;
    }
  }

  QStringList remoteTokens;
  remoteTokens << remoteBin << progArgs;
  spec.program = QStringLiteral("ssh");
  spec.args = buildBaseSshArgs(r, false);
  spec.args << quoteRemoteExecChain(r, cfg.environmentMap, remoteTokens);
  spec.workingDir = workspaceRoot;
  spec.valid = true;
  spec.requiresWorkspaceTrust = true;
  return spec;
}

ExecutionDebugAttachSpec RemoteExecutionTarget::debugAttachSpec(
    const LaunchConfiguration& cfg,
    const QString& workspaceRoot,
    process::IProcessRunner* runner) const {
  ExecutionDebugAttachSpec dbg;
  const auto& r = cfg.executionTarget.remote;
  QString err;
  if (!validateRemoteFields(r, &err)) {
    dbg.errorMessage = err;
    return dbg;
  }
  const int port = std::clamp(r.debugPort, 1, 65535);
  const QString mode = r.debugMode.trimmed().toLower();
  dbg.beforeLaunchCommand = beforeLaunchCommand(cfg, workspaceRoot, runner);
  dbg.usesRemoteDebugServer = true;
  dbg.host = r.host.trimmed();
  dbg.port = port;

  if (mode == QLatin1String("connect_gdbserver")) {
    dbg.debugServerKind = QStringLiteral("gdbserver");
    dbg.valid = true;
    return dbg;
  }

  const QString remoteBin = r.remoteBinaryPath.trimmed().isEmpty() ? cfg.targetBinary.trimmed()
                                                                   : r.remoteBinaryPath.trimmed();
  if (!validateSafePathArg(remoteBin, QStringLiteral("Remote binary path"), true, &err)) {
    dbg.errorMessage = err;
    return dbg;
  }
  QStringList progArgs;
  if (!parseSafeArgvTokens(cfg.programArgs, &progArgs, true, &err)) {
    dbg.errorMessage = err;
    return dbg;
  }

  QStringList remoteTokens;
  if (mode == QLatin1String("lldb-server")) {
    remoteTokens << QStringLiteral("lldb-server") << QStringLiteral("gdbserver")
                 << QStringLiteral("*:%1").arg(port) << QStringLiteral("--") << remoteBin << progArgs;
    dbg.debugServerKind = QStringLiteral("lldb-server");
  } else {
    remoteTokens << QStringLiteral("gdbserver") << QStringLiteral(":%1").arg(port)
                 << remoteBin << progArgs;
    dbg.debugServerKind = QStringLiteral("gdbserver");
  }

  dbg.launchServerCommand.program = QStringLiteral("ssh");
  dbg.launchServerCommand.args = buildBaseSshArgs(r, false);
  dbg.launchServerCommand.args << quoteRemoteExecChain(r, cfg.environmentMap, remoteTokens);
  dbg.launchServerCommand.workingDir = workspaceRoot;
  dbg.launchServerCommand.valid = true;
  dbg.launchServerCommand.requiresWorkspaceTrust = true;
  dbg.valid = true;
  return dbg;
}

QHash<QString, QString> RemoteExecutionTarget::serialize(const ExecutionTargetConfig& cfg) const {
  const auto& r = cfg.remote;
  QHash<QString, QString> m;
  if (!r.host.trimmed().isEmpty()) m.insert(QStringLiteral("host"), r.host.trimmed());
  m.insert(QStringLiteral("ssh_port"), QString::number(std::clamp(r.sshPort, 1, 65535)));
  if (!r.user.trimmed().isEmpty()) m.insert(QStringLiteral("user"), r.user.trimmed());
  if (!r.remoteWorkDir.trimmed().isEmpty()) m.insert(QStringLiteral("remote_workdir"), r.remoteWorkDir.trimmed());
  m.insert(QStringLiteral("auth_method"),
           r.authMethod.trimmed().toLower() == QLatin1String("identity_file")
               ? QStringLiteral("identity_file")
               : QStringLiteral("ssh_agent"));
  if (!r.identityFile.trimmed().isEmpty()) m.insert(QStringLiteral("identity_file"), r.identityFile.trimmed());
  if (!r.remoteBinaryPath.trimmed().isEmpty()) m.insert(QStringLiteral("remote_binary"), r.remoteBinaryPath.trimmed());
  m.insert(QStringLiteral("deploy_method"),
           r.deployMethod.trimmed().isEmpty() ? QStringLiteral("none") : r.deployMethod.trimmed().toLower());
  m.insert(QStringLiteral("debug_mode"),
           r.debugMode.trimmed().isEmpty() ? QStringLiteral("gdbserver") : r.debugMode.trimmed().toLower());
  m.insert(QStringLiteral("debug_port"), QString::number(std::clamp(r.debugPort, 1, 65535)));
  return m;
}

void RemoteExecutionTarget::deserialize(const QHash<QString, QString>& map,
                                        ExecutionTargetConfig& cfg) const {
  auto& r = cfg.remote;
  r.host = map.value(QStringLiteral("host")).trimmed();
  bool sshOk = false;
  const int sp = map.value(QStringLiteral("ssh_port")).toInt(&sshOk);
  if (sshOk && sp >= 1 && sp <= 65535) r.sshPort = sp;
  r.user = map.value(QStringLiteral("user")).trimmed();
  r.remoteWorkDir = map.value(QStringLiteral("remote_workdir")).trimmed();
  const QString auth = map.value(QStringLiteral("auth_method")).trimmed().toLower();
  r.authMethod = (auth == QLatin1String("identity_file")) ? QStringLiteral("identity_file")
                                                          : QStringLiteral("ssh_agent");
  r.identityFile = map.value(QStringLiteral("identity_file")).trimmed();
  r.remoteBinaryPath = map.value(QStringLiteral("remote_binary")).trimmed();
  if (map.contains(QStringLiteral("deploy_method"))) {
    r.deployMethod = map.value(QStringLiteral("deploy_method")).trimmed().toLower();
  }
  if (map.contains(QStringLiteral("debug_mode"))) {
    r.debugMode = map.value(QStringLiteral("debug_mode")).trimmed().toLower();
  }
  bool dbgOk = false;
  const int dp = map.value(QStringLiteral("debug_port")).toInt(&dbgOk);
  if (dbgOk && dp >= 1 && dp <= 65535) r.debugPort = dp;
}

}  // namespace gridlock::core::execution
