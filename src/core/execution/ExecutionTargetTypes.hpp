/**
 * @file ExecutionTargetTypes.hpp
 * @brief Value types for Local, Container (Docker/Podman), LXD/LXC, Remote (SSH/gdbserver),
 *        and extensible custom execution targets.
 */

#pragma once

#include <QHash>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>

namespace gridlock::core::execution {

/// @brief Bind mount specification for container runtimes (`hostPath:containerPath[:ro|rw]`).
struct ContainerBindMount {
  QString hostPath;
  QString containerPath;
  bool readOnly = false;
};

/// @brief Docker / Podman container execution target configuration.
struct ContainerTargetSettings {
  /// @brief Container runtime (`"auto"`, `"docker"`, `"podman"`).
  QString runtime = QStringLiteral("auto");
  /// @brief Image source (`"image"` for existing tag or `"dockerfile"` for build-before-run).
  QString sourceMode = QStringLiteral("image");
  /// @brief Existing image tag or target tag built from `dockerfilePath`.
  QString image;
  /// @brief Path to Dockerfile relative to workspace or absolute.
  QString dockerfilePath = QStringLiteral("Dockerfile");
  /// @brief Build context directory for `docker/podman build`.
  QString buildContext = QStringLiteral(".");
  /// @brief Optional multi-stage `--target` stage name.
  QString buildTarget;
  /// @brief Bind mounts passed via `-v host:container[:ro|rw]`.
  QVector<ContainerBindMount> bindMounts;
  /// @brief Port mappings passed via `-p hostPort:containerPort`.
  QStringList portMappings;
  /// @brief Working directory inside the container (`-w`).
  QString containerWorkDir = QStringLiteral("/workspace");
  /// @brief Optional container user / UID:GID (`-u`).
  QString userSpec;
  /// @brief Extra runtime flags parsed into safe argv tokens (never via `/bin/sh`).
  QString extraFlags;
  /// @brief Execute project build commands inside the container when true.
  bool runBuildInsideContainer = false;
  /// @brief Debug server inside container (`"gdbserver"`, `"lldb-server"`, `"none"`).
  QString debugServer = QStringLiteral("gdbserver");
  /// @brief Debug server listen port mapped to host (`1..65535`).
  int debugPort = 2345;
  /// @brief Optional MPI/SSH coordination inside container.
  bool enableMpiSsh = false;
};

/// @brief LXD (`lxc exec`) and LXC (`lxc-attach`) container execution target configuration.
struct LxdLxcTargetSettings {
  /// @brief Container backend mode (`"lxd"` or `"lxc"`).
  QString mode = QStringLiteral("lxd");
  /// @brief Target container / instance name (required; must not start with `-`).
  QString instanceName;
  /// @brief Optional LXD remote name (e.g., `"local"`).
  QString remoteName = QStringLiteral("local");
  /// @brief Optional LXD project name (e.g., `"default"`).
  QString projectName = QStringLiteral("default");
  /// @brief Working directory inside the container.
  QString containerWorkDir = QStringLiteral("/root");
  /// @brief Executable path inside the container.
  QString remoteBinaryPath;
  /// @brief Push local binary via `lxc file push` before launch (LXD mode).
  bool pushBinaryBeforeLaunch = false;
  /// @brief Optional UID/GID or user inside container.
  QString userSpec;
  /// @brief Extra runtime flags parsed into safe argv tokens (never via `/bin/sh`).
  QString extraFlags;
  /// @brief Debug mode (`"gdbserver"`, `"lldb-server"`, `"direct"`).
  QString debugMode = QStringLiteral("gdbserver");
  /// @brief Debug server TCP port (`1..65535`).
  int debugPort = 2345;
};

/// @brief Remote SSH / gdbserver execution target configuration (no plaintext credentials).
struct RemoteTargetSettings {
  /// @brief Remote hostname or IP address (must not start with `-`).
  QString host;
  /// @brief SSH port (`1..65535`).
  int sshPort = 22;
  /// @brief Optional SSH username (must not start with `-`).
  QString user;
  /// @brief Remote working directory.
  QString remoteWorkDir;
  /// @brief Authentication method (`"ssh_agent"` or `"identity_file"`). Never stores passwords/key contents.
  QString authMethod = QStringLiteral("ssh_agent");
  /// @brief Path to SSH private key file when `authMethod == "identity_file"`.
  QString identityFile;
  /// @brief Path to executable on the remote host.
  QString remoteBinaryPath;
  /// @brief Pre-launch deploy method (`"none"`, `"scp"`, `"rsync"`).
  QString deployMethod = QStringLiteral("none");
  /// @brief Debug mode (`"gdbserver"`, `"connect_gdbserver"`, `"lldb-server"`).
  QString debugMode = QStringLiteral("gdbserver");
  /// @brief Remote debug server TCP port (`1..65535`).
  int debugPort = 2345;
};

/// @brief Unified execution target configuration stored per `LaunchConfiguration`.
struct ExecutionTargetConfig {
  /// @brief Execution target provider ID (`"local"`, `"container"`, `"lxd_lxc"`, `"remote"`, or custom).
  QString targetId = QStringLiteral("local");
  ContainerTargetSettings container;
  LxdLxcTargetSettings lxdLxc;
  RemoteTargetSettings remote;
  /// @brief Extensibility map for custom/plugin execution target providers.
  QHash<QString, QString> customOptions;
};

/// @brief Structured argv-only command specification produced by an execution target provider.
struct ExecutionCommandSpec {
  bool valid = false;
  QString program;
  QStringList args;
  QString workingDir;
  QMap<QString, QString> extraEnv;
  QString errorMessage;
  bool requiresWorkspaceTrust = true;
};

/// @brief Debug server launch / attach specification produced by an execution target provider.
struct ExecutionDebugAttachSpec {
  bool valid = false;
  bool usesRemoteDebugServer = false;
  QString debugServerKind;
  QString host = QStringLiteral("127.0.0.1");
  int port = 0;
  ExecutionCommandSpec launchServerCommand;
  ExecutionCommandSpec beforeLaunchCommand;
  QString errorMessage;
};

/// @brief Runtime tool availability probe outcome for an execution target provider.
struct TargetAvailabilityResult {
  bool available = false;
  bool trustBlocked = false;
  QString resolvedTool;
  QString detail;
};

}  // namespace gridlock::core::execution
