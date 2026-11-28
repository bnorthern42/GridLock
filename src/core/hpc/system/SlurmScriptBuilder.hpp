/**
 * @file SlurmScriptBuilder.hpp
 * @brief Pure `#SBATCH` directive parsing, staged wrapper/batch script generation, and Slurm endpoint synthesis.
 */

#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

namespace gridlock::core {

struct SlurmSettings;

/**
 * @class SlurmScriptBuilder
 * @brief Stateless helper synthesizing Slurm batch scripts, `gdbserver` wrappers, and per-rank compute endpoints.
 */
class SlurmScriptBuilder {
 public:
  /** @brief Shell-escapes @p raw inside double quotes for safe POSIX `sh`/`bash` substitution. */
  static QString escapeShellArg(const QString& raw);

  /** @brief Extracts a positive numeric `SLURM_JOB_ID` from `sbatch --parsable` or default stdout. */
  static int parseJobIdFromSbatchStdout(const QString& stdoutText);

  /** @brief Returns true if @p state is a queued/configuring Slurm state (`PENDING`, `PD`, `CF`, etc.). */
  static bool isPendingSlurmState(const QString& state);

  /** @brief Returns true if @p state is an active running Slurm state (`RUNNING` or `R`). */
  static bool isRunningSlurmState(const QString& state);

  /** @brief Returns true if @p state is a terminal Slurm state (`FAILED`, `CANCELLED`, `TIMEOUT`, `COMPLETED`, etc.). */
  static bool isTerminalFailureSlurmState(const QString& state);

  /** @brief Computes total MPI rank count from `#SBATCH` directives (`--nodes`, `--ntasks`, `--ntasks-per-node`). */
  static int inferTotalRanksFromScript(const QString& scriptText, int fallbackNodes, int fallbackTasksPerNode);

  /** @brief Maps expanded compute hostnames (`scontrol show hostnames`) to per-rank `host:(basePort + rank)` endpoints. */
  static QStringList buildComputeRankEndpoints(const QStringList& hostnames, int totalRanks, int basePort);

  /** @brief Returns the POSIX `/bin/sh` wrapper script launching per-rank `gdbserver --multi 0.0.0.0:<port>`. */
  static QByteArray gdbserverWrapperScriptBody();

  /**
   * @brief Builds a staged `.sbatch` script injecting `GRIDLOCK_GDBSERVER_BASE_PORT`, nodelist capture, and wrapper command.
   */
  static QString buildStagedBatchScript(const QString& rawScript,
                                        const SlurmSettings& defaults,
                                        const QString& wrapperPath,
                                        const QString& targetBinary,
                                        const QString& targetArgs,
                                        const QString& stagingDir,
                                        int basePort);
};

}  // namespace gridlock::core
