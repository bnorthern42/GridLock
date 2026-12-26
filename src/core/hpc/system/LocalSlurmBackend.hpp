/// @file LocalSlurmBackend.hpp
/// @brief Concrete Slurm cluster backend orchestrating `sbatch` submission, `squeue` polling, `scontrol` node expansion, optional SSH port forwarding, and `scancel` cleanup for multi-node `gdbserver --multi` debugging.

#pragma once

#include "../HpcBackend.hpp"
#include "RemoteTargetConfig.hpp"
#include "../../process/IProcessRunner.hpp"
#include "../../process/TrustedProcessRunner.hpp"

#include <QList>
#include <QPointer>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <chrono>
#include <memory>

namespace gridlock::core {

/// @brief Concrete `HpcBackend` driving Slurm debug-job submission, queue polling, compute-node endpoint resolution, and SSH tunnel lifecycle.
/// @par Job Staging & Tunnel Lifecycle
/// `submitDebugJob()` stages a per-rank `gdbserver --multi` POSIX wrapper script in a shared
/// filesystem directory, submits an augmented `.sbatch` script via `sbatch --parsable`, polls
/// `squeue` asynchronously until `RUNNING`, expands the allocated nodelist via
/// `scontrol show hostnames`, optionally starts a multi-forward SSH tunnel on ephemeral local
/// ports, and emits `attachTargetsReady()` with ordered `RemoteTargetSpec` entries. Destruction
/// sets `m_shuttingDown`, cancels timers, and terminates any owned SSH tunnel process
/// (`m_sshTunnelProcess`).
class LocalSlurmBackend : public HpcBackend {
  Q_OBJECT

 public:
  /// @brief Constructs the Slurm backend with its asynchronous polling timer.
  /// @param parent Optional Qt parent object.
  explicit LocalSlurmBackend(QObject* parent = nullptr);

  /// @brief Stops polling and tears down any owned SSH port-forwarding tunnel.
  ~LocalSlurmBackend() override;

  /// @brief Queries local Spack packages asynchronously via `HpcBackend`.
  void fetchPackages() override;

  /// @brief Submits a raw `.sbatch` script using the previously staged target binary.
  void submitSlurmJob(const QString& script) override;

  /// @brief Cancels Slurm job `jobId` asynchronously via `scancel`.
  void cancelSlurmJob(int jobId) override;

  /// @brief Stages a per-rank `gdbserver --multi` wrapper in a shared directory, submits `scriptTemplate` via `sbatch --parsable`, and polls until `RUNNING`.
  /// @param scriptTemplate User `.sbatch` template text.
  /// @param targetBinary Target executable path launched under `gdbserver`.
  /// @param targetArgs Space-separated or raw inferior arguments.
  /// @param workingDir Shared working directory for job execution.
  [[nodiscard]] bool supportsDebugJobSubmission() const override { return true; }

  void submitDebugJob(const QString& scriptTemplate,
                      const QString& targetBinary,
                      const QString& targetArgs = QString(),
                      const QString& workingDir = QString()) override;

  /// @brief Cancels the currently tracked active or pending Slurm job and tears down any associated SSH port-forwarding tunnel.
  void cancelActiveJob() override;

  /// @brief Overrides the `IProcessRunner` used for `sbatch`/`squeue`/`scontrol`/`scancel`/`spack` (pass nullptr to restore default).
  void setProcessRunner(process::IProcessRunner* runner);

  /// @brief Returns true while an asynchronous `squeue` poll is in flight.
  [[nodiscard]] bool isPollInFlight() const noexcept { return m_pollInFlight; }

  /// @brief Sets the `squeue` poll interval (default `1000 ms`, clamped `>= 10 ms`).
  void setPollInterval(std::chrono::milliseconds interval);

  /// @brief Sets the starting TCP port (`basePort + rank`, default `2345`) for per-rank `gdbserver` listeners on compute nodes.
  void setBasePort(int basePort);

  /// @brief Overrides the shared directory where staged wrapper and `.sbatch` scripts are written.
  void setStagingDirectory(const QString& dirPath);

  /// @brief Stages `binaryPath` for use when `submitSlurmJob()` is invoked directly via the base `HpcBackend` interface.
  void setTargetBinary(const QString& binaryPath) { m_stagedTargetBinary = binaryPath; }

  /// @brief Returns the active Slurm job ID, or `-1` when no job is tracked.
  int activeJobId() const { return m_activeJobId; }

  /// @brief Returns true when a submitted Slurm job is currently active or pending.
  [[nodiscard]] bool isJobActive() const override { return m_activeJobId > 0; }

  /// @brief Returns the effective base TCP port for per-rank `gdbserver` listeners.
  int basePort() const;

  /// @brief Returns the path of the most recently written staged `.sbatch` script.
  QString lastStagedScriptPath() const { return m_lastStagedScriptPath; }

  /// @brief Returns the path of the most recently written per-rank `gdbserver` wrapper.
  QString lastWrapperScriptPath() const { return m_lastWrapperScriptPath; }

  /// @brief Returns the raw compute-node `host:port` endpoints resolved for the last running job.
  QStringList resolvedComputeEndpoints() const { return m_resolvedComputeEndpoints; }

  /// @brief Resolves a Slurm CLI binary (`sbatch`, `squeue`, `scontrol`, `scancel`) from `configuredPath`, `siblingDirHint`, or system `PATH`.
  static QString resolveSlurmExecutable(const QString& configuredPath,
                                        const QString& defaultName,
                                        const QString& siblingDirHint = QString());

  /// @brief Computes total MPI rank count from `#SBATCH` directives (`--nodes`, `--ntasks`, `--ntasks-per-node`) in `scriptText`, falling back to `fallbackNodes * fallbackTasksPerNode`.
  static int inferTotalRanksFromScript(const QString& scriptText, int fallbackNodes, int fallbackTasksPerNode);

  /// @brief Maps expanded compute `hostnames` (`scontrol show hostnames`) to `totalRanks` per-rank `host:(basePort + rank)` endpoints.
  static QStringList buildComputeRankEndpoints(const QStringList& hostnames, int totalRanks, int basePort);

  /// @brief Prunes old staged subdirectories and job scripts under `stagingRoot`, retaining the `keepNewest` most recent entries, and returns the count removed.
  static int pruneOldStagingDirectories(const QString& stagingRoot, int keepNewest = 10);

  /// @brief Returns true when `token` is non-empty and free of leading `'-'`, whitespace, and control characters to prevent SSH/Slurm option injection.
  static bool isSafeSshOrSlurmToken(const QString& token);

  /// @brief Reserves `count` distinct free ephemeral TCP ports on `127.0.0.1` via simultaneous `QTcpServer` binds, returning an empty vector on bind failure.
  static QVector<int> allocateEphemeralLocalPorts(int count);

 signals:
  /// @brief Emitted for live progress or error diagnostics routed to the HPC console and status bar.
  void statusMessage(const QString& message, bool isError);

  /// @brief Emitted when `squeue` reports a Slurm state transition (`SUBMITTED`, `PENDING`, `CONFIGURING`, `RUNNING`, etc.).
  void jobStateChanged(int jobId, const QString& slurmState);

  /// @brief Emitted once `jobId` reaches `RUNNING` and per-rank `RemoteTargetSpec` attach endpoints (with optional SSH local-forward tunnels) are ready.
  void attachTargetsReady(int jobId,
                          const QList<gridlock::RemoteTargetSpec>& targets,
                          const QStringList& computeEndpoints);

  /// @brief Emitted if `sbatch`, `squeue`, `scontrol`, or SSH port forwarding fails before attach completes.
  void jobFailed(int jobId, const QString& errorReason);

 private:
  void pollActiveJobState();
  void resolveRunningJobNodes(int jobId);
  void runScontrolShowHostnames(int jobId, const QString& nodelistExpr);
  void finalizeAttachTargets(int jobId, const QStringList& hostnames);
  void stopSshTunnel();
  QString resolveSharedStagingDirectory(const QString& workingDir, const QString& targetBinary) const;
  QString buildStagedBatchScript(const QString& rawScript,
                                 const QString& wrapperPath,
                                 const QString& targetBinary,
                                 const QString& targetArgs,
                                 const QString& stagingDir) const;

  QTimer* m_pollTimer = nullptr;
  std::chrono::milliseconds m_pollInterval = std::chrono::milliseconds(1000);
  int m_basePort = 2345;
  bool m_basePortOverridden = false;
  int m_activeJobId = -1;
  int m_expectedRanks = 1;
  int m_emptyPollRetries = 0;
  bool m_pollInFlight = false;
  bool m_shuttingDown = false;
  QString m_lastReportedState;
  std::unique_ptr<process::TrustedProcessRunner> m_ownedRunner;
  process::IProcessRunner* m_runner = nullptr;
  QVector<std::shared_ptr<process::ProcessHandle>> m_activeHandles;
  QString m_stagingDirOverride;
  QString m_activeStagingDir;
  QString m_stagedTargetBinary;
  QString m_activeTargetBinary;
  QString m_activeSiblingBinDir;
  QString m_lastStagedScriptPath;
  QString m_lastWrapperScriptPath;
  QStringList m_resolvedComputeEndpoints;
  std::unique_ptr<QProcess> m_sshTunnelProcess;
};

}  // namespace gridlock::core
