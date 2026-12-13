// Concrete Slurm cluster backend orchestrating `sbatch` submission, `squeue`
// polling, `scontrol` node expansion, optional SSH port forwarding, and
// `scancel` cleanup for multi-node `gdbserver --multi` debugging.

#pragma once

#include "../HpcBackend.hpp"
#include "RemoteTargetConfig.hpp"

#include <QList>
#include <QPointer>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <chrono>
#include <memory>

namespace gridlock::core {

// Concrete `HpcBackend` driving Slurm debug-job submission, queue polling,
// compute-node endpoint resolution, and SSH tunnel lifecycle.
//
// `submitDebugJob()` stages a per-rank `gdbserver --multi` POSIX wrapper script
// in a shared filesystem directory, submits an augmented `.sbatch` script via
// `sbatch --parsable`, polls `squeue` asynchronously until `RUNNING`, expands
// the allocated nodelist via `scontrol show hostnames`, optionally starts a
// multi-forward SSH tunnel on ephemeral local ports, and emits
// `attachTargetsReady()` with ordered `RemoteTargetSpec` entries. Destruction
// sets `m_shuttingDown`, cancels timers, and terminates any owned SSH tunnel
// process (`m_sshTunnelProcess`).
class LocalSlurmBackend : public HpcBackend {
  Q_OBJECT

 public:
  // Constructs the Slurm backend with its asynchronous polling timer.
  explicit LocalSlurmBackend(QObject* parent = nullptr);

  // Stops polling and tears down any owned SSH port-forwarding tunnel.
  ~LocalSlurmBackend() override;

  // Queries local Spack packages asynchronously via `HpcBackend`.
  void fetchPackages() override;

  // Submits a raw `.sbatch` script using the previously staged target binary.
  void submitSlurmJob(const QString& script) override;

  // Cancels Slurm job `jobId` asynchronously via `scancel`.
  void cancelSlurmJob(int jobId) override;

  // Stages a per-rank `gdbserver --multi` wrapper in a shared directory,
  // submits `scriptTemplate` via `sbatch --parsable`, and polls until `RUNNING`.
  void submitDebugJob(const QString& scriptTemplate,
                      const QString& targetBinary,
                      const QString& targetArgs = QString(),
                      const QString& workingDir = QString());

  // Cancels the currently tracked active or pending Slurm job and tears down
  // any associated SSH port-forwarding tunnel.
  void cancelActiveJob();

  // Sets the `squeue` poll interval (default `1000 ms`, clamped `>= 10 ms`).
  void setPollInterval(std::chrono::milliseconds interval);

  // Sets the starting TCP port (`basePort + rank`, default `2345`) for per-rank
  // `gdbserver` listeners on compute nodes.
  void setBasePort(int basePort);

  // Overrides the shared directory where staged wrapper and `.sbatch` scripts
  // are written.
  void setStagingDirectory(const QString& dirPath);

  // Stages `binaryPath` for use when `submitSlurmJob()` is invoked directly via
  // the base `HpcBackend` interface.
  void setTargetBinary(const QString& binaryPath) { m_stagedTargetBinary = binaryPath; }

  // Returns the active Slurm job ID, or `-1` when no job is tracked.
  int activeJobId() const { return m_activeJobId; }

  // Returns true when a submitted Slurm job is currently active or pending.
  bool isJobActive() const { return m_activeJobId > 0; }

  // Returns the effective base TCP port for per-rank `gdbserver` listeners.
  int basePort() const;

  // Returns the path of the most recently written staged `.sbatch` script.
  QString lastStagedScriptPath() const { return m_lastStagedScriptPath; }

  // Returns the path of the most recently written per-rank `gdbserver` wrapper.
  QString lastWrapperScriptPath() const { return m_lastWrapperScriptPath; }

  // Returns the raw compute-node `host:port` endpoints resolved for the last
  // running job.
  QStringList resolvedComputeEndpoints() const { return m_resolvedComputeEndpoints; }

  // Resolves a Slurm CLI binary (`sbatch`, `squeue`, `scontrol`, `scancel`)
  // from `configuredPath`, `siblingDirHint`, or system `PATH`.
  static QString resolveSlurmExecutable(const QString& configuredPath,
                                        const QString& defaultName,
                                        const QString& siblingDirHint = QString());

  // Computes total MPI rank count from `#SBATCH` directives (`--nodes`,
  // `--ntasks`, `--ntasks-per-node`) in `scriptText`, falling back to
  // `fallbackNodes * fallbackTasksPerNode`.
  static int inferTotalRanksFromScript(const QString& scriptText, int fallbackNodes, int fallbackTasksPerNode);

  // Maps expanded compute `hostnames` (`scontrol show hostnames`) to `totalRanks`
  // per-rank `host:(basePort + rank)` endpoints.
  static QStringList buildComputeRankEndpoints(const QStringList& hostnames, int totalRanks, int basePort);

  // Prunes old staged subdirectories and job scripts under `stagingRoot`,
  // retaining the `keepNewest` most recent entries, and returns the count
  // removed.
  static int pruneOldStagingDirectories(const QString& stagingRoot, int keepNewest = 10);

  // Returns true when `token` is non-empty and free of leading `'-'`,
  // whitespace, and control characters to prevent SSH/Slurm option injection.
  static bool isSafeSshOrSlurmToken(const QString& token);

  // Reserves `count` distinct free ephemeral TCP ports on `127.0.0.1` via
  // simultaneous `QTcpServer` binds, returning an empty vector on bind failure.
  static QVector<int> allocateEphemeralLocalPorts(int count);

 signals:
  // Emitted for live progress or error diagnostics routed to the HPC console
  // and status bar.
  void statusMessage(const QString& message, bool isError);

  // Emitted when `squeue` reports a Slurm state transition (`SUBMITTED`,
  // `PENDING`, `CONFIGURING`, `RUNNING`, etc.).
  void jobStateChanged(int jobId, const QString& slurmState);

  // Emitted once `jobId` reaches `RUNNING` and per-rank `RemoteTargetSpec`
  // attach endpoints (with optional SSH local-forward tunnels) are ready.
  void attachTargetsReady(int jobId,
                          const QList<gridlock::RemoteTargetSpec>& targets,
                          const QStringList& computeEndpoints);

  // Emitted if `sbatch`, `squeue`, `scontrol`, or SSH port forwarding fails
  // before attach completes.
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
