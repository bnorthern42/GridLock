#pragma once

/**
 * @file LaunchConfigParallel.hpp
 * @brief Parallel runtime configuration model (`MPI`, `OpenMP`, `Hybrid MPI + OpenMP`, `Pthreads`),
 *        trust-gated environment/argv synthesis, oversubscription hints, and flat map serialization.
 */

#include <QHash>
#include <QString>
#include <QStringList>

namespace gridlock::core {

struct LaunchConfiguration;

/// @brief Parallel runtime template/mode attached to a `LaunchConfiguration`.
enum class ParallelRuntimeMode {
  None = 0,
  Mpi,
  OpenMp,
  HybridMpiOpenMp,
  Pthreads,
};

/// @brief Structured MPI launcher settings paired with `LaunchConfiguration::mpiRanks` and `mpiArgs`.
struct ParallelMpiSettings {
  /// @brief Launcher executable (`mpiexec`, `mpirun`, `srun`, or trusted custom path; empty = auto).
  QString launcherExecutable;
  /// @brief Launcher dialect (`auto`, `openmpi`, `mpich`, `slurm`, `custom`).
  QString launcherFamily = QStringLiteral("auto");
  /// @brief Optional hostfile / machinefile path.
  QString hostfile;
  /// @brief Optional Open MPI rankfile path (`--rankfile`).
  QString rankfile;
  /// @brief Bind ranks to cores (`--bind-to core` / `-bind-to core` / `--cpu-bind=cores`).
  bool bindToCore = false;
  /// @brief Distribute ranks across nodes (`--map-by node` / `-ppn 1`).
  bool mapByNode = false;
  /// @brief Permit oversubscription on Open MPI (`--oversubscribe`).
  bool oversubscribe = false;
  /// @brief Ask Open MPI to report bindings at startup (`--report-bindings`).
  bool reportBindings = false;
  /// @brief Tag output lines with rank prefix (`--tag-output` / `-l` / `--label`).
  bool tagOutput = false;
};

/// @brief Optional OpenMP runtime environment overrides (empty/0 = leave unset).
struct ParallelOpenMpSettings {
  /// @brief `OMP_NUM_THREADS` (`0` = unset / runtime default).
  int numThreads = 0;
  /// @brief `OMP_PROC_BIND` (`""`, `false`, `true`, `primary`, `master`, `close`, `spread`).
  QString procBind;
  /// @brief `OMP_PLACES` (`""`, `threads`, `cores`, `sockets`, or custom place list).
  QString places;
  /// @brief `OMP_SCHEDULE` (e.g., `static`, `dynamic,16`, `guided`).
  QString schedule;
  /// @brief `OMP_WAIT_POLICY` (`""`, `ACTIVE`, `PASSIVE`).
  QString waitPolicy;
  /// @brief `OMP_STACKSIZE` (e.g., `8M`).
  QString stackSize;
  /// @brief `OMP_DYNAMIC` (`""`, `true`, `false`).
  QString dynamicTeams;
  /// @brief `OMP_DISPLAY_ENV` (`""`, `TRUE`, `VERBOSE`, `FALSE`).
  QString displayEnv;
  /// @brief Emits `OMP_DISPLAY_AFFINITY=TRUE` when enabled.
  bool displayAffinity = false;
  /// @brief Optional GNU libgomp `GOMP_CPU_AFFINITY` override (empty by default).
  QString gompCpuAffinity;
  /// @brief Optional Intel/LLVM `KMP_AFFINITY` override (empty by default).
  QString kmpAffinity;
};

/// @brief Real multi-threaded / POSIX-threads debugger and sanitizer runtime knobs.
struct ParallelPthreadsSettings {
  /// @brief GDB `set scheduler-locking` mode (`off`, `on`, `step`, `replay`); ignored on LLDB-DAP.
  QString schedulerLocking = QStringLiteral("off");
  /// @brief Optional `TSAN_OPTIONS` override.
  QString tsanOptions;
  /// @brief Optional `ASAN_OPTIONS` override.
  QString asanOptions;
  /// @brief Optional glibc `MALLOC_ARENA_MAX` override.
  QString mallocArenaMax;
};

/// @brief Combined parallel runtime configuration embedded in `LaunchConfiguration`.
struct ParallelRuntimeConfig {
  ParallelRuntimeMode mode = ParallelRuntimeMode::None;
  ParallelMpiSettings mpi;
  ParallelOpenMpSettings openmp;
  ParallelPthreadsSettings pthreads;
};

/// @brief Stateless helpers for parallel runtime serialization, env merge, argv synthesis, and previews.
class LaunchConfigParallel {
 public:
  [[nodiscard]] static QString modeToKey(ParallelRuntimeMode mode);
  [[nodiscard]] static ParallelRuntimeMode modeFromKey(const QString& key);
  [[nodiscard]] static ParallelRuntimeMode modeFromProviderId(const QString& providerId);
  [[nodiscard]] static bool isParallelProviderId(const QString& providerId);
  /// @brief Resolves an explicit build-system override ID from @p cfg
  ///        (`providerOptions["build_system"]` for parallel runtime configs, or a concrete
  ///        native build subtype `providerId`). Returns empty string for Auto-Detect.
  [[nodiscard]] static QString effectiveBuildSystemOverride(const LaunchConfiguration& cfg);
  [[nodiscard]] static bool hasMpiSection(ParallelRuntimeMode mode) noexcept;
  [[nodiscard]] static bool hasOpenMpSection(ParallelRuntimeMode mode) noexcept;
  [[nodiscard]] static bool hasPthreadsSection(ParallelRuntimeMode mode) noexcept;
  [[nodiscard]] static QString sanitizeSchedulerLocking(const QString& mode);

  /// @brief Resets only the parallel runtime fields (`cfg.parallel`, `cfg.mpiRanks`, `cfg.mpiArgs`)
  ///        on @p cfg to the template defaults for @p mode without touching general fields or custom env.
  static void applyTemplateDefaults(LaunchConfiguration& cfg, ParallelRuntimeMode mode);

  /// @brief Emits template-derived runtime env overrides (`OMP_*`, `TSAN_OPTIONS`, etc.) for @p cfg.
  ///        Never emits fabricated `PTHREAD_*` variables or `*_ALLOW_RUN_AS_ROOT*`.
  [[nodiscard]] static QHash<QString, QString> buildGeneratedEnvironment(
      const LaunchConfiguration& cfg);

  /// @brief Merges generated runtime env with explicit `cfg.environmentMap` (explicit table wins).
  ///        Returns an empty map and sets @p outBlockedUntrusted when `!workspaceTrusted` and non-empty.
  [[nodiscard]] static QHash<QString, QString> buildMergedEnvironment(
      const LaunchConfiguration& cfg,
      bool workspaceTrusted,
      bool* outBlockedUntrusted = nullptr);

  /// @brief Resolves effective MPI launcher executable, blocking custom untrusted overrides.
  [[nodiscard]] static QString resolveEffectiveMpiLauncher(
      const LaunchConfiguration& cfg,
      bool workspaceTrusted,
      bool* outBlockedUntrusted = nullptr);

  /// @brief Synthesizes structured MPI launcher flags (zero `/bin/sh -c`, trust-gated).
  [[nodiscard]] static QStringList buildEffectiveMpiFlags(
      const LaunchConfiguration& cfg,
      bool workspaceTrusted,
      bool* outBlockedUntrusted = nullptr);

  /// @brief Synthesizes the complete structured argv for running @p cfg without a debugger.
  [[nodiscard]] static QStringList buildEffectiveRunCommand(
      const LaunchConfiguration& cfg,
      const QString& resolvedBinary,
      const QStringList& programArgs,
      bool workspaceTrusted,
      bool* outBlockedUntrusted = nullptr);

  /// @brief Builds a concise read-only preview of runtime env overrides + command line and
  ///        optionally computes a soft oversubscription hint for Hybrid MPI + OpenMP configs.
  [[nodiscard]] static QString buildCommandAndEnvPreview(
      const LaunchConfiguration& cfg,
      int detectedLogicalCores = 0,
      QString* outOversubscriptionHint = nullptr);

  /// @brief Serializes non-default parallel settings into a deterministic flat string map for TOML storage.
  [[nodiscard]] static QHash<QString, QString> serializeToFlatMap(const ParallelRuntimeConfig& cfg);

  /// @brief Deserializes a flat TOML string map back into `ParallelRuntimeConfig`.
  [[nodiscard]] static ParallelRuntimeConfig deserializeFromFlatMap(
      const QHash<QString, QString>& map,
      const QString& fallbackProviderId = QString());
};

}  // namespace gridlock::core
