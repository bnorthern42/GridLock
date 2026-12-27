/**
 * @file ContainerExecutionTarget.cpp
 * @brief Implementation of Docker / Podman execution target provider.
 */

#include "ContainerExecutionTarget.hpp"

#include "ExecutionTargetSecurity.hpp"
#include "../managers/LaunchConfigManager.hpp"
#include "../process/TrustedProcessRunner.hpp"

#include <algorithm>

namespace gridlock::core::execution {
namespace {

bool probeTool(const QString& program,
               const QString& workspaceRoot,
               process::IProcessRunner* runner,
               QString* outDetail) {
  process::ProcessRequest req;
  req.program = program;
  req.args = {QStringLiteral("--version")};
  req.workspaceRoot = workspaceRoot;
  req.trustPolicy = process::ProcessTrustPolicy::WorkspaceTrustedRequired;
  req.timeoutMs = 3000;
  const auto res = runner->runBoundedSync(req);
  if (res.succeeded()) {
    if (outDetail) {
      const QString line = QString::fromUtf8(res.stdoutBytes).trimmed().section(QLatin1Char('\n'), 0, 0);
      *outDetail = line.isEmpty() ? QStringLiteral("%1 available").arg(program) : line;
    }
    return true;
  }
  return false;
}

bool appendCommonRunOptions(const ContainerTargetSettings& cs,
                            const LaunchConfiguration& cfg,
                            bool forDebug,
                            QStringList& args,
                            QString* outError) {
  args << QStringLiteral("run") << QStringLiteral("--rm") << QStringLiteral("--init");

  if (forDebug) {
    args << QStringLiteral("--cap-add=SYS_PTRACE")
         << QStringLiteral("--security-opt=seccomp=unconfined");
  }

  if (!cs.containerWorkDir.trimmed().isEmpty()) {
    if (!validateSafePathArg(cs.containerWorkDir, QStringLiteral("Container working directory"), true, outError)) {
      return false;
    }
    args << QStringLiteral("-w") << cs.containerWorkDir.trimmed();
  }

  if (!cs.userSpec.trimmed().isEmpty()) {
    if (!validateUserSpec(cs.userSpec, outError)) return false;
    args << QStringLiteral("-u") << cs.userSpec.trimmed();
  }

  for (const auto& m : cs.bindMounts) {
    if (m.hostPath.trimmed().isEmpty() && m.containerPath.trimmed().isEmpty()) continue;
    if (!validateSafePathArg(m.hostPath, QStringLiteral("Bind mount host path"), false, outError) ||
        !validateSafePathArg(m.containerPath, QStringLiteral("Bind mount container path"), false, outError)) {
      return false;
    }
    if (m.hostPath.contains(QLatin1Char(':')) || m.containerPath.contains(QLatin1Char(':'))) {
      if (outError) *outError = QStringLiteral("Bind mount paths must not contain ':'.");
      return false;
    }
    args << QStringLiteral("-v")
         << QStringLiteral("%1:%2:%3").arg(m.hostPath.trimmed(), m.containerPath.trimmed(),
                                           m.readOnly ? QStringLiteral("ro") : QStringLiteral("rw"));
  }

  QStringList ports = cs.portMappings;
  if (forDebug && cs.debugPort > 0 && cs.debugPort <= 65535) {
    const QString dbgMap = QStringLiteral("%1:%1").arg(cs.debugPort);
    if (!ports.contains(dbgMap)) ports.append(dbgMap);
  }
  for (const QString& p : ports) {
    const QString trimmed = p.trimmed();
    if (trimmed.isEmpty()) continue;
    if (!validatePortMapping(trimmed, outError)) return false;
    args << QStringLiteral("-p") << trimmed;
  }

  QStringList envKeys = cfg.environmentMap.keys();
  std::sort(envKeys.begin(), envKeys.end());
  for (const QString& key : envKeys) {
    const QString k = key.trimmed();
    if (k.isEmpty()) continue;
    if (!validateSafeToken(k, QStringLiteral("Environment variable key"), false, outError)) return false;
    args << QStringLiteral("-e") << QStringLiteral("%1=%2").arg(k, cfg.environmentMap.value(key));
  }

  if (!cs.extraFlags.trimmed().isEmpty()) {
    QStringList extraTokens;
    if (!parseSafeArgvTokens(cs.extraFlags, &extraTokens, true, outError)) return false;
    args << extraTokens;
  }
  return true;
}

}  // namespace

TargetAvailabilityResult ContainerExecutionTarget::checkAvailability(
    const QString& workspaceRoot,
    process::IProcessRunner* runner) const {
  return checkAvailabilityForRuntime(QStringLiteral("auto"), workspaceRoot, runner);
}

TargetAvailabilityResult ContainerExecutionTarget::checkAvailabilityForRuntime(
    const QString& requestedRuntime,
    const QString& workspaceRoot,
    process::IProcessRunner* runner) const {
  process::IProcessRunner* eff = runner ? runner : &process::TrustedProcessRunner::sharedDefault();
  if (!eff->isWorkspaceTrusted(workspaceRoot)) {
    return TargetAvailabilityResult{
        false, true, QString(),
        QStringLiteral("Workspace is untrusted; trust workspace to probe Docker/Podman.")};
  }
  const QString req = requestedRuntime.trimmed().toLower();
  QStringList candidates;
  if (req == QLatin1String("docker")) {
    candidates = {QStringLiteral("docker")};
  } else if (req == QLatin1String("podman")) {
    candidates = {QStringLiteral("podman")};
  } else {
    candidates = {QStringLiteral("docker"), QStringLiteral("podman")};
  }

  for (const QString& tool : candidates) {
    QString detail;
    if (probeTool(tool, workspaceRoot, eff, &detail)) {
      return TargetAvailabilityResult{true, false, tool, detail};
    }
  }
  return TargetAvailabilityResult{
      false, false, QString(),
      QStringLiteral("Neither docker nor podman responded to --version.")};
}

QString ContainerExecutionTarget::resolveRuntimeProgram(const QString& requestedRuntime,
                                                        const QString& workspaceRoot,
                                                        process::IProcessRunner* runner) const {
  const QString req = requestedRuntime.trimmed().toLower();
  if (req == QLatin1String("docker") || req == QLatin1String("podman")) return req;
  const auto avail = checkAvailabilityForRuntime(QStringLiteral("auto"), workspaceRoot, runner);
  return avail.available && !avail.resolvedTool.isEmpty() ? avail.resolvedTool
                                                          : QStringLiteral("docker");
}

ExecutionCommandSpec ContainerExecutionTarget::beforeLaunchCommand(
    const LaunchConfiguration& cfg,
    const QString& workspaceRoot,
    process::IProcessRunner* runner) const {
  ExecutionCommandSpec spec;
  const auto& cs = cfg.executionTarget.container;
  if (cs.sourceMode.trimmed().toLower() != QLatin1String("dockerfile")) return spec;

  QString err;
  const QString imageTag = cs.image.trimmed().isEmpty() ? QStringLiteral("gridlock-target:latest")
                                                        : cs.image.trimmed();
  if (!validateSafeToken(imageTag, QStringLiteral("Container image tag"), true, &err) ||
      !validateSafePathArg(cs.dockerfilePath, QStringLiteral("Dockerfile path"), true, &err) ||
      !validateSafePathArg(cs.buildContext, QStringLiteral("Build context"), true, &err)) {
    spec.errorMessage = err;
    return spec;
  }
  if (!cs.buildTarget.trimmed().isEmpty() &&
      !validateSafeToken(cs.buildTarget, QStringLiteral("Build target"), false, &err)) {
    spec.errorMessage = err;
    return spec;
  }

  spec.program = resolveRuntimeProgram(cs.runtime, workspaceRoot, runner);
  spec.args << QStringLiteral("build") << QStringLiteral("-f") << cs.dockerfilePath.trimmed();
  if (!cs.buildTarget.trimmed().isEmpty()) {
    spec.args << QStringLiteral("--target") << cs.buildTarget.trimmed();
  }
  spec.args << QStringLiteral("-t") << imageTag << cs.buildContext.trimmed();
  spec.workingDir = workspaceRoot;
  spec.valid = true;
  spec.requiresWorkspaceTrust = true;
  return spec;
}

ExecutionCommandSpec ContainerExecutionTarget::buildCommand(
    const LaunchConfiguration& cfg,
    const QString& workspaceRoot,
    process::IProcessRunner* runner) const {
  ExecutionCommandSpec spec;
  const auto& cs = cfg.executionTarget.container;
  QString err;
  const QString image = cs.image.trimmed();
  if (!validateSafeToken(image, QStringLiteral("Container image"), true, &err)) {
    spec.errorMessage = err;
    return spec;
  }
  const QString binary = cfg.targetBinary.trimmed();
  if (!validateSafePathArg(binary, QStringLiteral("Target binary"), true, &err)) {
    spec.errorMessage = err;
    return spec;
  }
  QStringList progArgs;
  if (!parseSafeArgvTokens(cfg.programArgs, &progArgs, true, &err)) {
    spec.errorMessage = err;
    return spec;
  }

  QStringList args;
  if (!appendCommonRunOptions(cs, cfg, false, args, &err)) {
    spec.errorMessage = err;
    return spec;
  }
  args << image << binary;
  args << progArgs;

  spec.program = resolveRuntimeProgram(cs.runtime, workspaceRoot, runner);
  spec.args = std::move(args);
  spec.workingDir = workspaceRoot;
  spec.valid = true;
  spec.requiresWorkspaceTrust = true;
  return spec;
}

ExecutionDebugAttachSpec ContainerExecutionTarget::debugAttachSpec(
    const LaunchConfiguration& cfg,
    const QString& workspaceRoot,
    process::IProcessRunner* runner) const {
  ExecutionDebugAttachSpec dbg;
  const auto& cs = cfg.executionTarget.container;
  const QString srv = cs.debugServer.trimmed().toLower();
  if (srv == QLatin1String("none")) {
    dbg.launchServerCommand = buildCommand(cfg, workspaceRoot, runner);
    dbg.valid = dbg.launchServerCommand.valid;
    dbg.usesRemoteDebugServer = false;
    dbg.debugServerKind = QStringLiteral("none");
    dbg.errorMessage = dbg.launchServerCommand.errorMessage;
    return dbg;
  }

  QString err;
  const QString image = cs.image.trimmed();
  const QString binary = cfg.targetBinary.trimmed();
  if (!validateSafeToken(image, QStringLiteral("Container image"), true, &err) ||
      !validateSafePathArg(binary, QStringLiteral("Target binary"), true, &err)) {
    dbg.errorMessage = err;
    return dbg;
  }
  QStringList progArgs;
  if (!parseSafeArgvTokens(cfg.programArgs, &progArgs, true, &err)) {
    dbg.errorMessage = err;
    return dbg;
  }
  const int port = std::clamp(cs.debugPort, 1, 65535);

  QStringList args;
  if (!appendCommonRunOptions(cs, cfg, true, args, &err)) {
    dbg.errorMessage = err;
    return dbg;
  }
  args << image;
  if (srv == QLatin1String("lldb-server")) {
    args << QStringLiteral("lldb-server") << QStringLiteral("gdbserver")
         << QStringLiteral("*:%1").arg(port) << QStringLiteral("--") << binary;
    dbg.debugServerKind = QStringLiteral("lldb-server");
  } else {
    args << QStringLiteral("gdbserver") << QStringLiteral(":%1").arg(port) << binary;
    dbg.debugServerKind = QStringLiteral("gdbserver");
  }
  args << progArgs;

  dbg.launchServerCommand.program = resolveRuntimeProgram(cs.runtime, workspaceRoot, runner);
  dbg.launchServerCommand.args = std::move(args);
  dbg.launchServerCommand.workingDir = workspaceRoot;
  dbg.launchServerCommand.valid = true;
  dbg.launchServerCommand.requiresWorkspaceTrust = true;
  dbg.beforeLaunchCommand = beforeLaunchCommand(cfg, workspaceRoot, runner);
  dbg.usesRemoteDebugServer = true;
  dbg.host = QStringLiteral("127.0.0.1");
  dbg.port = port;
  dbg.valid = true;
  return dbg;
}

QHash<QString, QString> ContainerExecutionTarget::serialize(const ExecutionTargetConfig& cfg) const {
  const auto& c = cfg.container;
  QHash<QString, QString> m;
  m.insert(QStringLiteral("runtime"), c.runtime.trimmed().isEmpty() ? QStringLiteral("auto") : c.runtime.trimmed().toLower());
  m.insert(QStringLiteral("source_mode"), c.sourceMode.trimmed().isEmpty() ? QStringLiteral("image") : c.sourceMode.trimmed().toLower());
  if (!c.image.trimmed().isEmpty()) m.insert(QStringLiteral("image"), c.image.trimmed());
  if (!c.dockerfilePath.trimmed().isEmpty()) m.insert(QStringLiteral("dockerfile_path"), c.dockerfilePath.trimmed());
  if (!c.buildContext.trimmed().isEmpty()) m.insert(QStringLiteral("build_context"), c.buildContext.trimmed());
  if (!c.buildTarget.trimmed().isEmpty()) m.insert(QStringLiteral("build_target"), c.buildTarget.trimmed());
  if (!c.containerWorkDir.trimmed().isEmpty()) m.insert(QStringLiteral("workdir"), c.containerWorkDir.trimmed());
  if (!c.userSpec.trimmed().isEmpty()) m.insert(QStringLiteral("user"), c.userSpec.trimmed());
  if (!c.extraFlags.trimmed().isEmpty()) m.insert(QStringLiteral("extra_flags"), c.extraFlags.trimmed());
  m.insert(QStringLiteral("run_build_inside"), c.runBuildInsideContainer ? QStringLiteral("true") : QStringLiteral("false"));
  m.insert(QStringLiteral("debug_server"), c.debugServer.trimmed().isEmpty() ? QStringLiteral("gdbserver") : c.debugServer.trimmed().toLower());
  m.insert(QStringLiteral("debug_port"), QString::number(std::clamp(c.debugPort, 1, 65535)));
  m.insert(QStringLiteral("enable_mpi_ssh"), c.enableMpiSsh ? QStringLiteral("true") : QStringLiteral("false"));
  if (!c.portMappings.isEmpty()) {
    m.insert(QStringLiteral("ports"), c.portMappings.join(QLatin1Char(',')));
  }
  if (!c.bindMounts.isEmpty()) {
    QStringList encoded;
    encoded.reserve(c.bindMounts.size());
    for (const auto& bm : c.bindMounts) {
      if (bm.hostPath.trimmed().isEmpty() && bm.containerPath.trimmed().isEmpty()) continue;
      encoded.append(QStringLiteral("%1|%2|%3")
                         .arg(bm.hostPath.trimmed(), bm.containerPath.trimmed(),
                              bm.readOnly ? QStringLiteral("ro") : QStringLiteral("rw")));
    }
    if (!encoded.isEmpty()) m.insert(QStringLiteral("mounts"), encoded.join(QLatin1Char('\n')));
  }
  return m;
}

void ContainerExecutionTarget::deserialize(const QHash<QString, QString>& map,
                                           ExecutionTargetConfig& cfg) const {
  auto& c = cfg.container;
  if (map.contains(QStringLiteral("runtime"))) c.runtime = map.value(QStringLiteral("runtime")).trimmed().toLower();
  if (map.contains(QStringLiteral("source_mode"))) c.sourceMode = map.value(QStringLiteral("source_mode")).trimmed().toLower();
  c.image = map.value(QStringLiteral("image")).trimmed();
  if (map.contains(QStringLiteral("dockerfile_path"))) c.dockerfilePath = map.value(QStringLiteral("dockerfile_path")).trimmed();
  if (map.contains(QStringLiteral("build_context"))) c.buildContext = map.value(QStringLiteral("build_context")).trimmed();
  c.buildTarget = map.value(QStringLiteral("build_target")).trimmed();
  if (map.contains(QStringLiteral("workdir"))) c.containerWorkDir = map.value(QStringLiteral("workdir")).trimmed();
  c.userSpec = map.value(QStringLiteral("user")).trimmed();
  c.extraFlags = map.value(QStringLiteral("extra_flags")).trimmed();
  c.runBuildInsideContainer = (map.value(QStringLiteral("run_build_inside")).trimmed().toLower() == QLatin1String("true"));
  if (map.contains(QStringLiteral("debug_server"))) c.debugServer = map.value(QStringLiteral("debug_server")).trimmed().toLower();
  bool portOk = false;
  const int p = map.value(QStringLiteral("debug_port")).toInt(&portOk);
  if (portOk && p >= 1 && p <= 65535) c.debugPort = p;
  c.enableMpiSsh = (map.value(QStringLiteral("enable_mpi_ssh")).trimmed().toLower() == QLatin1String("true"));

  c.portMappings.clear();
  for (const QString& rawPort : map.value(QStringLiteral("ports")).split(QLatin1Char(','), Qt::SkipEmptyParts)) {
    if (!rawPort.trimmed().isEmpty()) c.portMappings.append(rawPort.trimmed());
  }

  c.bindMounts.clear();
  for (const QString& line : map.value(QStringLiteral("mounts")).split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
    const QStringList parts = line.split(QLatin1Char('|'));
    if (parts.size() >= 2) {
      ContainerBindMount bm;
      bm.hostPath = parts[0].trimmed();
      bm.containerPath = parts[1].trimmed();
      bm.readOnly = (parts.size() >= 3 && parts[2].trimmed().toLower() == QLatin1String("ro"));
      c.bindMounts.append(std::move(bm));
    }
  }
}

}  // namespace gridlock::core::execution
