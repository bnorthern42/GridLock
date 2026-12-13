/// @file SlurmScriptBuilder.hpp
/// @brief Pure `#SBATCH` directive parsing, staged `gdbserver` wrapper and batch script generation, and per-rank Slurm compute-endpoint synthesis.

#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

namespace gridlock::core {

struct SlurmSettings;

/// @brief Stateless helper synthesizing Slurm batch scripts, per-rank `gdbserver` wrappers, and compute-node TCP attach endpoints.
class SlurmScriptBuilder {
 public:
  /// @brief Shell-escapes `raw` for safe double-quoted POSIX `sh`/`bash` substitution.
  static QString escapeShellArg(const QString& raw);

  /// @brief Extracts a positive numeric `SLURM_JOB_ID` from `sbatch --parsable` or default `Submitted batch job <id>` stdout, returning `-1` if unparseable.
  static int parseJobIdFromSbatchStdout(const QString& stdoutText);

  /// @brief Returns true if `state` represents a queued or configuring Slurm job (`PENDING`, `PD`, `CF`, etc.).
  static bool isPendingSlurmState(const QString& state);

  /// @brief Returns true if `state` represents an actively running Slurm job (`RUNNING` or `R`).
  static bool isRunningSlurmState(const QString& state);

  /// @brief Returns true if `state` represents a terminal Slurm outcome (`FAILED`, `CANCELLED`, `TIMEOUT`, `COMPLETED`, etc.).
  static bool isTerminalFailureSlurmState(const QString& state);

  /// @brief Computes total MPI rank count from `#SBATCH` directives (`--nodes`, `--ntasks`, `--ntasks-per-node`) in `scriptText`, falling back to `fallbackNodes * fallbackTasksPerNode`.
  static int inferTotalRanksFromScript(const QString& scriptText, int fallbackNodes, int fallbackTasksPerNode);

  /// @brief Maps expanded compute `hostnames` (`scontrol show hostnames`) to `totalRanks` per-rank `host:(basePort + rank)` endpoints.
  static QStringList buildComputeRankEndpoints(const QStringList& hostnames, int totalRanks, int basePort);

  /// @brief Returns the POSIX `/bin/sh` wrapper body launched by `srun` on compute nodes to start `gdbserver --multi 0.0.0.0:(basePort + SLURM_PROCID)`.
  static QByteArray gdbserverWrapperScriptBody();

  /// @brief Builds a staged `.sbatch` script from `rawScript` and `defaults`, injecting `GRIDLOCK_GDBSERVER_BASE_PORT`, nodelist capture, and the `srun` wrapper invocation for `targetBinary` and `targetArgs`.
  static QString buildStagedBatchScript(const QString& rawScript,
                                        const SlurmSettings& defaults,
                                        const QString& wrapperPath,
                                        const QString& targetBinary,
                                        const QString& targetArgs,
                                        const QString& stagingDir,
                                        int basePort);
};

}  // namespace gridlock::core
