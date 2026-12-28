/**
 * @file ProjectScaffolderRunEnvTemplates.cpp
 * @brief Validation, starter manifest builders (Dockerfile, Containerfile, Compose, LXD/LXC, QEMU VM),
 *        and LaunchConfiguration synthesis for ProjectScaffolder run environments.
 */

#include "ProjectScaffolderRunEnvTemplates.hpp"

#include "../execution/ExecutionTargetSecurity.hpp"

#include <algorithm>

#include <QRegularExpression>

namespace gridlock::core {

QString ProjectScaffolder::runEnvironmentKey(ProjectRunEnvironment env) {
  switch (env) {
    case ProjectRunEnvironment::LocalHost: return QStringLiteral("local");
    case ProjectRunEnvironment::Docker: return QStringLiteral("docker");
    case ProjectRunEnvironment::Podman: return QStringLiteral("podman");
    case ProjectRunEnvironment::LxdLxc: return QStringLiteral("lxd_lxc");
    case ProjectRunEnvironment::QemuVm: return QStringLiteral("qemu_vm");
  }
  return QStringLiteral("local");
}

ProjectRunEnvironment ProjectScaffolder::runEnvironmentFromKey(const QString& key) {
  const QString k = key.trimmed().toLower();
  if (k == QLatin1String("docker")) return ProjectRunEnvironment::Docker;
  if (k == QLatin1String("podman")) return ProjectRunEnvironment::Podman;
  if (k == QLatin1String("lxd_lxc") || k == QLatin1String("lxd") || k == QLatin1String("lxc")) {
    return ProjectRunEnvironment::LxdLxc;
  }
  if (k == QLatin1String("qemu_vm") || k == QLatin1String("qemu")) return ProjectRunEnvironment::QemuVm;
  return ProjectRunEnvironment::LocalHost;
}

QString ProjectScaffolder::runEnvironmentDisplayName(ProjectRunEnvironment env) {
  switch (env) {
    case ProjectRunEnvironment::LocalHost: return QStringLiteral("Local Host");
    case ProjectRunEnvironment::Docker: return QStringLiteral("Docker Container");
    case ProjectRunEnvironment::Podman: return QStringLiteral("Podman Container");
    case ProjectRunEnvironment::LxdLxc: return QStringLiteral("LXD / LXC Container");
    case ProjectRunEnvironment::QemuVm: return QStringLiteral("QEMU Virtual Machine");
  }
  return QStringLiteral("Local Host");
}

QString ProjectScaffolder::containerInitModeKey(ContainerInitMode mode) {
  switch (mode) {
    case ContainerInitMode::Dockerfile: return QStringLiteral("dockerfile");
    case ContainerInitMode::Compose: return QStringLiteral("compose");
    case ContainerInitMode::DockerfileAndCompose: return QStringLiteral("dockerfile_and_compose");
    case ContainerInitMode::ExistingImageOnly: return QStringLiteral("existing_image");
  }
  return QStringLiteral("dockerfile");
}

ContainerInitMode ProjectScaffolder::containerInitModeFromKey(const QString& key) {
  const QString k = key.trimmed().toLower();
  if (k == QLatin1String("compose") || k == QLatin1String("docker_compose")) return ContainerInitMode::Compose;
  if (k == QLatin1String("dockerfile_and_compose") || k == QLatin1String("both")) {
    return ContainerInitMode::DockerfileAndCompose;
  }
  if (k == QLatin1String("existing_image") || k == QLatin1String("image")) {
    return ContainerInitMode::ExistingImageOnly;
  }
  return ContainerInitMode::Dockerfile;
}

QString ProjectScaffolder::defaultContainerImageForTemplate(ProjectTemplateId id) {
  switch (id) {
    case ProjectTemplateId::RustCargo:
      return QStringLiteral("rust:latest");
    case ProjectTemplateId::MpiCpp:
    case ProjectTemplateId::MpiC:
    case ProjectTemplateId::MpiOpenMpCpp:
    case ProjectTemplateId::MpiOpenMpC:
    case ProjectTemplateId::MpiFortran:
    case ProjectTemplateId::MpiOpenMpFortran:
    case ProjectTemplateId::OpenMpCpp:
    case ProjectTemplateId::OpenMpC:
    case ProjectTemplateId::OpenMpFortran:
    case ProjectTemplateId::PthreadsCpp:
    case ProjectTemplateId::PthreadsC:
    case ProjectTemplateId::Cpp23:
    case ProjectTemplateId::CApp:
    case ProjectTemplateId::FortranFpm:
    case ProjectTemplateId::OdinApp:
    case ProjectTemplateId::ZigApp:
    case ProjectTemplateId::AsmX86_64:
    case ProjectTemplateId::AsmArm64:
    case ProjectTemplateId::Custom:
    case ProjectTemplateId::ImportExisting:
    case ProjectTemplateId::ExistingBinarySlurm:
      return QStringLiteral("ubuntu:24.04");
  }
  return QStringLiteral("ubuntu:24.04");
}

QString ProjectScaffolder::defaultQemuArchForTemplate(ProjectTemplateId id) {
  if (id == ProjectTemplateId::AsmArm64) return QStringLiteral("aarch64");
  return QStringLiteral("x86_64");
}

namespace detail {
namespace {

QString resolvedContainerImage(const ProjectScaffoldSpec& spec) {
  const QString img = spec.containerImage.trimmed();
  return img.isEmpty() ? ProjectScaffolder::defaultContainerImageForTemplate(spec.templateId) : img;
}

QString resolvedLxdMode(const ProjectScaffoldSpec& spec) {
  return spec.lxdBackendMode.trimmed().toLower() == QLatin1String("lxc") ? QStringLiteral("lxc")
                                                                         : QStringLiteral("lxd");
}

QString resolvedLxdInstance(const ProjectScaffoldSpec& spec, const QString& targetId) {
  const QString raw = spec.lxdInstanceName.trimmed();
  if (!raw.isEmpty()) return raw;
  QString fallback = targetId;
  fallback.replace(QLatin1Char('_'), QLatin1Char('-'));
  if (fallback.isEmpty()) fallback = QStringLiteral("gridlock-app");
  return fallback + QStringLiteral("-dev");
}

QString resolvedQemuArch(const ProjectScaffoldSpec& spec) {
  const QString a = spec.qemuArch.trimmed().toLower();
  return a.isEmpty() ? ProjectScaffolder::defaultQemuArchForTemplate(spec.templateId) : a;
}

QString sanitizeContainerTagName(const QString& targetId) {
  QString tag = targetId.trimmed().toLower();
  tag.replace(QRegularExpression(QStringLiteral("[^a-z0-9._-]+")), QStringLiteral("-"));
  tag.remove(QRegularExpression(QStringLiteral("^[^a-z0-9]+|[^a-z0-9]+$")));
  if (tag.isEmpty()) tag = QStringLiteral("gridlock-app");
  return tag + QStringLiteral(":dev");
}

QString debianPackagesHintForTemplate(ProjectTemplateId tmpl, BuildSystemKind bs) {
  QStringList pkgs = {QStringLiteral("build-essential"), QStringLiteral("gdbserver")};
  if (ProjectScaffolder::templateUsesMpi(tmpl)) {
    pkgs << QStringLiteral("openmpi-bin") << QStringLiteral("libopenmpi-dev");
  }
  if (tmpl == ProjectTemplateId::MpiFortran || tmpl == ProjectTemplateId::MpiOpenMpFortran ||
      tmpl == ProjectTemplateId::OpenMpFortran || tmpl == ProjectTemplateId::FortranFpm) {
    pkgs << QStringLiteral("gfortran");
  }
  if (bs == BuildSystemKind::CMake) pkgs << QStringLiteral("cmake") << QStringLiteral("ninja-build");
  else if (bs == BuildSystemKind::Meson) pkgs << QStringLiteral("meson") << QStringLiteral("ninja-build");
  else if (bs == BuildSystemKind::Ninja) pkgs << QStringLiteral("ninja-build");
  else if (bs == BuildSystemKind::Autotools) pkgs << QStringLiteral("autoconf") << QStringLiteral("automake");
  pkgs.removeDuplicates();
  return pkgs.join(QLatin1Char(' '));
}

QString buildDockerfileContent(const ProjectScaffoldSpec& spec, const QString& relBin, bool isPodman) {
  const QString baseImg = resolvedContainerImage(spec);
  const QString pkgHint = debianPackagesHintForTemplate(spec.templateId, spec.buildSystem);
  const QString cmdBin = relBin.isEmpty() ? QStringLiteral("./a.out")
                                          : (relBin.startsWith(QLatin1Char('/')) || relBin.startsWith(QStringLiteral("./"))
                                                 ? relBin
                                                 : (QStringLiteral("./") + relBin));
  const QString runtimeName = isPodman ? QStringLiteral("Podman") : QStringLiteral("Docker");
  return QStringLiteral(
             "# Generated by GridLock New Project Wizard (%1)\n"
             "FROM %2\n\n"
             "# Uncomment for Debian/Ubuntu base images if build/debug tools are not pre-installed:\n"
             "# RUN apt-get update && apt-get install -y --no-install-recommends \\\n"
             "#     %3 \\\n"
             "#     && rm -rf /var/lib/apt/lists/*\n\n"
             "WORKDIR /workspace\n"
             "COPY . /workspace\n\n"
             "# Default debug server port expected by GridLock's Container execution target\n"
             "EXPOSE 2345\n\n"
             "CMD [\"%4\"]\n")
      .arg(runtimeName, baseImg, pkgHint, cmdBin);
}

QString buildComposeContent(const ProjectScaffoldSpec& spec,
                            const QString& targetId,
                            bool isPodman,
                            bool alsoGeneratesDockerfile) {
  const QString manifestFile = isPodman ? QStringLiteral("Containerfile") : QStringLiteral("Dockerfile");
  const QString serviceName = targetId.isEmpty() ? QStringLiteral("app") : targetId;
  QString imageBlock;
  if (alsoGeneratesDockerfile) {
    imageBlock = QStringLiteral(
                     "    build:\n"
                     "      context: .\n"
                     "      dockerfile: %1\n"
                     "    image: %2\n")
                     .arg(manifestFile, sanitizeContainerTagName(targetId));
  } else {
    imageBlock = QStringLiteral("    image: %1\n").arg(resolvedContainerImage(spec));
  }
  return QStringLiteral(
             "# Generated by GridLock New Project Wizard\n"
             "services:\n"
             "  %1:\n"
             "%2"
             "    working_dir: /workspace\n"
             "    volumes:\n"
             "      - .:/workspace\n"
             "    cap_add:\n"
             "      - SYS_PTRACE\n"
             "    security_opt:\n"
             "      - seccomp:unconfined\n"
             "    ports:\n"
             "      - \"2345:2345\"\n"
             "    stdin_open: true\n"
             "    tty: true\n")
      .arg(serviceName, imageBlock);
}

QString buildLxdSetupScript(const ProjectScaffoldSpec& spec, const QString& targetId) {
  const QString mode = resolvedLxdMode(spec);
  const QString inst = resolvedLxdInstance(spec, targetId);
  const QString remote = spec.lxdRemote.trimmed().isEmpty() ? QStringLiteral("local") : spec.lxdRemote.trimmed();
  const QString project = spec.lxdProject.trimmed().isEmpty() ? QStringLiteral("default") : spec.lxdProject.trimmed();
  if (mode == QLatin1String("lxc")) {
    return QStringLiteral(
               "#!/usr/bin/env bash\n"
               "# Generated by GridLock New Project Wizard (LXC helper)\n"
               "set -euo pipefail\n\n"
               "INSTANCE=\"%1\"\n"
               "echo \"Ensure LXC container '${INSTANCE}' is running:\"\n"
               "echo \"  lxc-start -n '${INSTANCE}'\"\n"
               "echo \"  lxc-attach -n '${INSTANCE}' -- /bin/sh\"\n")
        .arg(inst);
  }
  return QStringLiteral(
             "#!/usr/bin/env bash\n"
             "# Generated by GridLock New Project Wizard (LXD helper)\n"
             "set -euo pipefail\n\n"
             "INSTANCE=\"%1\"\n"
             "REMOTE=\"%2\"\n"
             "PROJECT=\"%3\"\n"
             "IMAGE=\"${LXD_BASE_IMAGE:-images:ubuntu/24.04}\"\n\n"
             "if ! lxc --project \"${PROJECT}\" info \"${REMOTE}:${INSTANCE}\" >/dev/null 2>&1; then\n"
             "  lxc --project \"${PROJECT}\" launch \"${IMAGE}\" \"${REMOTE}:${INSTANCE}\"\n"
             "fi\n"
             "lxc --project \"${PROJECT}\" config device add \"${REMOTE}:${INSTANCE}\" workspace disk "
             "source=\"$PWD\" path=/workspace 2>/dev/null || true\n"
             "echo \"LXD instance '${REMOTE}:${INSTANCE}' ready (workspace mounted at /workspace).\"\n")
      .arg(inst, remote, project);
}

QString buildQemuRemoteToml(const ProjectScaffoldSpec& spec, const QString& relBin) {
  const QString arch = resolvedQemuArch(spec);
  const QString gdbBin = (arch == QLatin1String("x86_64")) ? QStringLiteral("gdb") : QStringLiteral("gdb-multiarch");
  const QString name = spec.projectName.trimmed().isEmpty() ? QStringLiteral("qemu_app") : spec.projectName.trimmed();
  const QString symBin = relBin.isEmpty() ? QStringLiteral("build/app") : relBin;
  return QStringLiteral(
             "version = 1\n\n"
             "[target]\n"
             "name = \"%1 (QEMU %2)\"\n"
             "endpoints = \"localhost:%3\"\n"
             "symbol_binary = \"%4\"\n"
             "gdb_binary = \"%5\"\n"
             "protocol_mode = \"remote\"\n"
             "auto_connect = false\n")
      .arg(name, arch)
      .arg(std::clamp(spec.qemuGdbPort, 1, 65535))
      .arg(symBin, gdbBin);
}

QString buildQemuLaunchScript(const ProjectScaffoldSpec& spec, const QString& relBin) {
  const QString arch = resolvedQemuArch(spec);
  const int gdbPort = std::clamp(spec.qemuGdbPort, 1, 65535);
  const int sshPort = std::clamp(spec.qemuSshPort, 1, 65535);
  const QString bin = relBin.isEmpty() ? QStringLiteral("./a.out") : relBin;
  const QString vmImg = spec.qemuVmImagePath.trimmed();
  const QString machineFlag = (arch == QLatin1String("aarch64") || arch == QLatin1String("riscv64") ||
                               arch == QLatin1String("arm"))
                                  ? QStringLiteral(" -M virt -cpu max")
                                  : QString();

  if (!vmImg.isEmpty()) {
    return QStringLiteral(
               "#!/usr/bin/env bash\n"
               "# Generated by GridLock New Project Wizard (QEMU System VM)\n"
               "set -euo pipefail\n\n"
               "QEMU_BIN=\"qemu-system-%1\"\n"
               "VM_IMAGE=\"%2\"\n"
               "GDB_PORT=\"%3\"\n"
               "SSH_PORT=\"%4\"\n\n"
               "exec \"${QEMU_BIN}\"%5 -m 2048 -smp 2 \\\n"
               "  -drive file=\"${VM_IMAGE}\",if=virtio \\\n"
               "  -netdev user,id=net0,hostfwd=tcp::${SSH_PORT}-:22,hostfwd=tcp::${GDB_PORT}-:${GDB_PORT} \\\n"
               "  -device virtio-net-pci,netdev=net0 \\\n"
               "  -nographic\n")
        .arg(arch, vmImg)
        .arg(gdbPort)
        .arg(sshPort)
        .arg(machineFlag);
  }

  return QStringLiteral(
             "#!/usr/bin/env bash\n"
             "# Generated by GridLock New Project Wizard (QEMU User / VM Launcher)\n"
             "set -euo pipefail\n\n"
             "TARGET_BIN=\"${1:-%1}\"\n"
             "GDB_PORT=\"%2\"\n"
             "SSH_PORT=\"%3\"\n\n"
             "# User-mode emulation with GDB stub (attach via remote.toml or Run/Debug Configurations):\n"
             "exec qemu-%4 -g \"${GDB_PORT}\" \"${TARGET_BIN}\"\n\n"
             "# For a full QEMU system VM instead, pass a disk image:\n"
             "# qemu-system-%4%5 -m 2048 -smp 2 -drive file=vm.qcow2,if=virtio \\\n"
             "#   -netdev user,id=net0,hostfwd=tcp::${SSH_PORT}-:22,hostfwd=tcp::${GDB_PORT}-:${GDB_PORT} \\\n"
             "#   -device virtio-net-pci,netdev=net0 -nographic\n")
      .arg(bin)
      .arg(gdbPort)
      .arg(sshPort)
      .arg(arch, machineFlag);
}

QString normalizeRelativeContainerBinary(const QString& relBin, const QString& fallbackHostBin) {
  const QString trimmed = relBin.trimmed();
  if (!trimmed.isEmpty()) {
    if (trimmed.startsWith(QLatin1Char('/')) || trimmed.startsWith(QStringLiteral("./"))) return trimmed;
    return QStringLiteral("./") + trimmed;
  }
  return fallbackHostBin;
}

}  // namespace

bool validateRunEnvironmentSpec(const ProjectScaffoldSpec& spec, QString* errorOut, QString* warningOut) {
  Q_UNUSED(warningOut);
  switch (spec.runEnvironment) {
    case ProjectRunEnvironment::LocalHost:
      return true;
    case ProjectRunEnvironment::Docker:
    case ProjectRunEnvironment::Podman: {
      const QString img = spec.containerImage.trimmed();
      if (img.isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("Container image is required for Docker/Podman run environments.");
        return false;
      }
      return execution::validateSafeToken(img, QStringLiteral("Container image"), true, errorOut);
    }
    case ProjectRunEnvironment::LxdLxc: {
      const QString inst = spec.lxdInstanceName.trimmed();
      if (inst.isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("LXD/LXC instance name is required.");
        return false;
      }
      if (!execution::validateSafeToken(inst, QStringLiteral("LXD/LXC instance name"), false, errorOut)) {
        return false;
      }
      if (resolvedLxdMode(spec) == QLatin1String("lxd")) {
        if (!spec.lxdRemote.trimmed().isEmpty() &&
            !execution::validateSafeToken(spec.lxdRemote, QStringLiteral("LXD remote name"), false, errorOut)) {
          return false;
        }
        if (!spec.lxdProject.trimmed().isEmpty() &&
            !execution::validateSafeToken(spec.lxdProject, QStringLiteral("LXD project name"), false, errorOut)) {
          return false;
        }
      }
      return true;
    }
    case ProjectRunEnvironment::QemuVm: {
      const QString arch = resolvedQemuArch(spec);
      static const QRegularExpression kArchRx(QStringLiteral("^[a-z0-9_]+$"));
      if (!kArchRx.match(arch).hasMatch()) {
        if (errorOut) *errorOut = QStringLiteral("QEMU target architecture '%1' is invalid.").arg(arch);
        return false;
      }
      if (spec.qemuGdbPort < 1 || spec.qemuGdbPort > 65535) {
        if (errorOut) *errorOut = QStringLiteral("QEMU GDB port must be between 1 and 65535.");
        return false;
      }
      if (spec.qemuSshPort < 1 || spec.qemuSshPort > 65535) {
        if (errorOut) *errorOut = QStringLiteral("QEMU SSH port must be between 1 and 65535.");
        return false;
      }
      if (!spec.qemuVmImagePath.trimmed().isEmpty() &&
          !execution::validateSafePathArg(spec.qemuVmImagePath, QStringLiteral("QEMU VM disk image"), true, errorOut)) {
        return false;
      }
      return true;
    }
  }
  return true;
}

QList<ScaffoldedFilePreview> buildRunEnvironmentFiles(const ProjectScaffoldSpec& spec,
                                                      const QString& targetId,
                                                      const QString& relBin) {
  QList<ScaffoldedFilePreview> out;
  switch (spec.runEnvironment) {
    case ProjectRunEnvironment::LocalHost:
      break;
    case ProjectRunEnvironment::Docker:
    case ProjectRunEnvironment::Podman: {
      const bool isPodman = (spec.runEnvironment == ProjectRunEnvironment::Podman);
      const QString manifestName = isPodman ? QStringLiteral("Containerfile") : QStringLiteral("Dockerfile");
      const QString composeName = isPodman ? QStringLiteral("compose.yaml") : QStringLiteral("docker-compose.yml");
      const bool genDf = (spec.containerInitMode == ContainerInitMode::Dockerfile ||
                          spec.containerInitMode == ContainerInitMode::DockerfileAndCompose);
      const bool genCompose = (spec.containerInitMode == ContainerInitMode::Compose ||
                               spec.containerInitMode == ContainerInitMode::DockerfileAndCompose);
      if (genDf) {
        out.append({manifestName, buildDockerfileContent(spec, relBin, isPodman), false});
      }
      if (genCompose) {
        out.append({composeName, buildComposeContent(spec, targetId, isPodman, genDf), false});
      }
      break;
    }
    case ProjectRunEnvironment::LxdLxc:
      out.append({QStringLiteral("scripts/lxd-setup.sh"), buildLxdSetupScript(spec, targetId), true});
      break;
    case ProjectRunEnvironment::QemuVm:
      out.append({QStringLiteral("remote.toml"), buildQemuRemoteToml(spec, relBin), false});
      out.append({QStringLiteral("scripts/run-qemu.sh"), buildQemuLaunchScript(spec, relBin), true});
      break;
  }
  return out;
}

QString buildRunEnvironmentSettingsPreview(const ProjectScaffoldSpec& spec, const QString& targetId) {
  switch (spec.runEnvironment) {
    case ProjectRunEnvironment::LocalHost:
      return QString();
    case ProjectRunEnvironment::Docker:
    case ProjectRunEnvironment::Podman: {
      const bool isPodman = (spec.runEnvironment == ProjectRunEnvironment::Podman);
      const bool usesDf = (spec.containerInitMode == ContainerInitMode::Dockerfile ||
                           spec.containerInitMode == ContainerInitMode::DockerfileAndCompose);
      const QString runtime = isPodman ? QStringLiteral("podman") : QStringLiteral("docker");
      const QString image = usesDf ? sanitizeContainerTagName(targetId) : resolvedContainerImage(spec);
      return QStringLiteral(
                 "\n[[launch_config]]\n"
                 "execution_target = \"container\"\n"
                 "runtime = \"%1\"\n"
                 "source_mode = \"%2\"\n"
                 "image = \"%3\"\n")
          .arg(runtime, usesDf ? QStringLiteral("dockerfile") : QStringLiteral("image"), image);
    }
    case ProjectRunEnvironment::LxdLxc:
      return QStringLiteral(
                 "\n[[launch_config]]\n"
                 "execution_target = \"lxd_lxc\"\n"
                 "mode = \"%1\"\n"
                 "instance_name = \"%2\"\n")
          .arg(resolvedLxdMode(spec), resolvedLxdInstance(spec, targetId));
    case ProjectRunEnvironment::QemuVm:
      return QStringLiteral(
                 "\n[[launch_config]]\n"
                 "execution_target = \"remote\"\n"
                 "host = \"127.0.0.1\"\n"
                 "ssh_port = %1\n"
                 "debug_port = %2\n"
                 "qemu_arch = \"%3\"\n")
          .arg(std::clamp(spec.qemuSshPort, 1, 65535))
          .arg(std::clamp(spec.qemuGdbPort, 1, 65535))
          .arg(resolvedQemuArch(spec));
  }
  return QString();
}

LaunchConfiguration buildRunEnvironmentLaunchConfig(const ProjectScaffoldSpec& spec,
                                                    const QString& targetId,
                                                    const QString& relBin,
                                                    const QString& resolvedRoot,
                                                    const QString& resolvedHostBin) {
  LaunchConfiguration cfg;
  const QString projName = spec.projectName.trimmed().isEmpty() ? targetId : spec.projectName.trimmed();
  cfg.id = QStringLiteral("default");
  cfg.name = QStringLiteral("%1 (%2)").arg(projName, ProjectScaffolder::runEnvironmentDisplayName(spec.runEnvironment));
  cfg.providerId = ProjectScaffolder::isCreationTemplate(spec.templateId) &&
                           spec.templateId != ProjectTemplateId::Custom
                       ? ProjectScaffolder::buildSystemProviderId(spec.buildSystem)
                       : QStringLiteral("native");
  if (cfg.providerId.trimmed().isEmpty()) cfg.providerId = QStringLiteral("native");
  cfg.beforeLaunchSteps = LaunchConfigManager::defaultBeforeLaunchStepsForProvider(cfg.providerId);
  cfg.workingDirectory = resolvedRoot;
  cfg.programArgs = spec.targetArguments.trimmed();
  const bool usesMpi = ProjectScaffolder::templateUsesMpi(spec.templateId);
  cfg.mpiRanks = usesMpi ? std::clamp(spec.mpiRanks, 1, 4096) : 1;
  cfg.mpiArgs = usesMpi ? spec.mpiExtraFlags.trimmed() : QString();
  cfg.targetBinary = resolvedHostBin;

  switch (spec.runEnvironment) {
    case ProjectRunEnvironment::LocalHost:
      cfg.executionTarget.targetId = QStringLiteral("local");
      break;
    case ProjectRunEnvironment::Docker:
    case ProjectRunEnvironment::Podman: {
      const bool isPodman = (spec.runEnvironment == ProjectRunEnvironment::Podman);
      const bool usesDf = (spec.containerInitMode == ContainerInitMode::Dockerfile ||
                           spec.containerInitMode == ContainerInitMode::DockerfileAndCompose);
      cfg.targetBinary = normalizeRelativeContainerBinary(relBin, resolvedHostBin);
      cfg.executionTarget.targetId = QStringLiteral("container");
      auto& cs = cfg.executionTarget.container;
      cs.runtime = isPodman ? QStringLiteral("podman") : QStringLiteral("docker");
      cs.sourceMode = usesDf ? QStringLiteral("dockerfile") : QStringLiteral("image");
      cs.image = usesDf ? sanitizeContainerTagName(targetId) : resolvedContainerImage(spec);
      cs.dockerfilePath = isPodman ? QStringLiteral("Containerfile") : QStringLiteral("Dockerfile");
      cs.buildContext = QStringLiteral(".");
      cs.containerWorkDir = QStringLiteral("/workspace");
      cs.bindMounts.append(execution::ContainerBindMount{resolvedRoot, QStringLiteral("/workspace"), false});
      cs.runBuildInsideContainer = true;
      cs.debugServer = QStringLiteral("gdbserver");
      cs.debugPort = 2345;
      cs.enableMpiSsh = usesMpi;
      cfg.providerOptions.insert(QStringLiteral("container_base_image"), resolvedContainerImage(spec));
      cfg.providerOptions.insert(QStringLiteral("container_init_mode"),
                                 ProjectScaffolder::containerInitModeKey(spec.containerInitMode));
      break;
    }
    case ProjectRunEnvironment::LxdLxc: {
      cfg.executionTarget.targetId = QStringLiteral("lxd_lxc");
      auto& ls = cfg.executionTarget.lxdLxc;
      ls.mode = resolvedLxdMode(spec);
      ls.instanceName = resolvedLxdInstance(spec, targetId);
      ls.remoteName = spec.lxdRemote.trimmed().isEmpty() ? QStringLiteral("local") : spec.lxdRemote.trimmed();
      ls.projectName = spec.lxdProject.trimmed().isEmpty() ? QStringLiteral("default") : spec.lxdProject.trimmed();
      ls.containerWorkDir = QStringLiteral("/workspace");
      const QString containerRel = relBin.trimmed().isEmpty() ? targetId : relBin.trimmed();
      ls.remoteBinaryPath = containerRel.startsWith(QLatin1Char('/'))
                                ? containerRel
                                : (QStringLiteral("/workspace/") + containerRel);
      ls.pushBinaryBeforeLaunch = (ls.mode == QLatin1String("lxd"));
      ls.debugMode = QStringLiteral("gdbserver");
      ls.debugPort = 2345;
      break;
    }
    case ProjectRunEnvironment::QemuVm: {
      cfg.executionTarget.targetId = QStringLiteral("remote");
      auto& rs = cfg.executionTarget.remote;
      rs.host = QStringLiteral("127.0.0.1");
      rs.sshPort = std::clamp(spec.qemuSshPort, 1, 65535);
      rs.remoteWorkDir = QStringLiteral("/workspace");
      const QString remoteRel = relBin.trimmed().isEmpty() ? targetId : relBin.trimmed();
      rs.remoteBinaryPath = remoteRel.startsWith(QLatin1Char('/'))
                                ? remoteRel
                                : (QStringLiteral("/workspace/") + remoteRel);
      rs.authMethod = QStringLiteral("ssh_agent");
      rs.deployMethod = QStringLiteral("none");
      rs.debugMode = QStringLiteral("connect_gdbserver");
      rs.debugPort = std::clamp(spec.qemuGdbPort, 1, 65535);
      cfg.providerOptions.insert(QStringLiteral("qemu_arch"), resolvedQemuArch(spec));
      if (!spec.qemuVmImagePath.trimmed().isEmpty()) {
        cfg.providerOptions.insert(QStringLiteral("qemu_vm_image"), spec.qemuVmImagePath.trimmed());
      }
      break;
    }
  }
  return cfg;
}

}  // namespace detail
}  // namespace gridlock::core
