/**
 * @file LaunchConfigParallel.cpp
 * @brief Implementation of parallel runtime configuration helpers (`MPI`, `OpenMP`, `Hybrid`, `Pthreads`).
 */

#include "LaunchConfigParallel.hpp"

#include "LaunchConfigManager.hpp"
#include "../utils/WorkspaceSecurityGuard.hpp"

#include <QProcess>
#include <QThread>

#include <algorithm>

namespace gridlock::core {

namespace {

bool isBuiltinSafeLauncherName(const QString& raw) {
  const QString clean = raw.trimmed();
  return clean == QLatin1String("mpirun") || clean == QLatin1String("mpiexec") ||
         clean == QLatin1String("srun");
}

bool isForbiddenRootEnvKey(const QString& key) {
  return key.contains(QStringLiteral("ALLOW_RUN_AS_ROOT"), Qt::CaseInsensitive);
}

QString sanitizeLauncherFamilyKey(const QString& raw) {
  const QString k = raw.trimmed().toLower();
  if (k == QLatin1String("openmpi") || k == QLatin1String("open-mpi")) return QStringLiteral("openmpi");
  if (k == QLatin1String("mpich") || k == QLatin1String("intel") || k == QLatin1String("hydra")) {
    return QStringLiteral("mpich");
  }
  if (k == QLatin1String("slurm") || k == QLatin1String("srun")) return QStringLiteral("slurm");
  if (k == QLatin1String("custom")) return QStringLiteral("custom");
  return QStringLiteral("auto");
}

QStringList filterSafeMpiTokens(const QString& rawFlags) {
  const QString trimmed = rawFlags.trimmed();
  if (trimmed.isEmpty()) return {};
  const QStringList rawTokens = QProcess::splitCommand(trimmed);
  QStringList out;
  out.reserve(rawTokens.size());
  for (const QString& tok : rawTokens) {
    if (tok.contains(QStringLiteral("ALLOW_RUN_AS_ROOT"), Qt::CaseInsensitive)) {
      continue;
    }
    out.append(tok);
  }
  return out;
}

bool isMpichLauncherPath(const QString& launcher) {
  const QString low = launcher.trimmed().toLower();
  return low.contains(QLatin1String("mpich")) || low.contains(QLatin1String("intel")) ||
         low.contains(QLatin1String("hydra")) || low.contains(QLatin1String("impi"));
}

QString resolveDialectKey(const QString& configuredFamily, const QString& launcher) {
  const QString fam = sanitizeLauncherFamilyKey(configuredFamily);
  if (fam != QLatin1String("auto")) return fam;
  if (launcher.trimmed().endsWith(QLatin1String("srun"), Qt::CaseInsensitive)) {
    return QStringLiteral("slurm");
  }
  return isMpichLauncherPath(launcher) ? QStringLiteral("mpich") : QStringLiteral("openmpi");
}

bool parseBoolFlag(const QString& val) {
  const QString v = val.trimmed().toLower();
  return v == QLatin1String("1") || v == QLatin1String("true") || v == QLatin1String("yes");
}

}  // namespace

QString LaunchConfigParallel::modeToKey(ParallelRuntimeMode mode) {
  switch (mode) {
    case ParallelRuntimeMode::Mpi: return QStringLiteral("mpi");
    case ParallelRuntimeMode::OpenMp: return QStringLiteral("openmp");
    case ParallelRuntimeMode::HybridMpiOpenMp: return QStringLiteral("hybrid");
    case ParallelRuntimeMode::Pthreads: return QStringLiteral("pthreads");
    case ParallelRuntimeMode::None:
    default:
      return QStringLiteral("none");
  }
}

ParallelRuntimeMode LaunchConfigParallel::modeFromKey(const QString& key) {
  const QString k = key.trimmed().toLower();
  if (k == QLatin1String("mpi") || k == QLatin1String("mpi_app")) return ParallelRuntimeMode::Mpi;
  if (k == QLatin1String("openmp") || k == QLatin1String("openmp_app")) return ParallelRuntimeMode::OpenMp;
  if (k == QLatin1String("hybrid") || k == QLatin1String("hybrid_mpi_openmp")) {
    return ParallelRuntimeMode::HybridMpiOpenMp;
  }
  if (k == QLatin1String("pthreads") || k == QLatin1String("pthreads_app")) {
    return ParallelRuntimeMode::Pthreads;
  }
  return ParallelRuntimeMode::None;
}

ParallelRuntimeMode LaunchConfigParallel::modeFromProviderId(const QString& providerId) {
  return modeFromKey(providerId);
}

bool LaunchConfigParallel::isParallelProviderId(const QString& providerId) {
  return modeFromProviderId(providerId) != ParallelRuntimeMode::None;
}

QString LaunchConfigParallel::effectiveBuildSystemOverride(const LaunchConfiguration& cfg) {
  const QString pid = cfg.providerId.trimmed().toLower();
  if (isParallelProviderId(pid)) {
    const QString opt = cfg.providerOptions.value(QStringLiteral("build_system")).trimmed().toLower();
    if (opt.isEmpty() || opt == QLatin1String("native") || opt == QLatin1String("auto")) {
      return {};
    }
    return opt;
  }
  if (pid == QLatin1String("cmake") || pid == QLatin1String("meson") ||
      pid == QLatin1String("ninja") || pid == QLatin1String("bazel") ||
      pid == QLatin1String("xmake") || pid == QLatin1String("spack") ||
      pid == QLatin1String("single_file_mpi")) {
    return pid;
  }
  return {};
}

bool LaunchConfigParallel::hasMpiSection(ParallelRuntimeMode mode) noexcept {
  return mode == ParallelRuntimeMode::Mpi || mode == ParallelRuntimeMode::HybridMpiOpenMp;
}

bool LaunchConfigParallel::hasOpenMpSection(ParallelRuntimeMode mode) noexcept {
  return mode == ParallelRuntimeMode::OpenMp || mode == ParallelRuntimeMode::HybridMpiOpenMp;
}

bool LaunchConfigParallel::hasPthreadsSection(ParallelRuntimeMode mode) noexcept {
  return mode == ParallelRuntimeMode::Pthreads;
}

QString LaunchConfigParallel::sanitizeSchedulerLocking(const QString& mode) {
  const QString m = mode.trimmed().toLower();
  if (m == QLatin1String("on") || m == QLatin1String("step") || m == QLatin1String("replay")) {
    return m;
  }
  return QStringLiteral("off");
}

void LaunchConfigParallel::applyTemplateDefaults(LaunchConfiguration& cfg, ParallelRuntimeMode mode) {
  cfg.parallel = ParallelRuntimeConfig{};
  cfg.parallel.mode = mode;
  cfg.mpiArgs.clear();
  cfg.mpiRanks = 1;

  if (mode == ParallelRuntimeMode::Mpi) {
    cfg.mpiRanks = 4;
    cfg.parallel.mpi.launcherExecutable = QStringLiteral("mpiexec");
    cfg.parallel.mpi.launcherFamily = QStringLiteral("auto");
  } else if (mode == ParallelRuntimeMode::OpenMp) {
    cfg.mpiRanks = 1;
    cfg.parallel.openmp.numThreads = 4;
    cfg.parallel.openmp.procBind = QStringLiteral("close");
    cfg.parallel.openmp.places = QStringLiteral("cores");
  } else if (mode == ParallelRuntimeMode::HybridMpiOpenMp) {
    cfg.mpiRanks = 2;
    cfg.parallel.mpi.launcherExecutable = QStringLiteral("mpiexec");
    cfg.parallel.mpi.launcherFamily = QStringLiteral("auto");
    cfg.parallel.openmp.numThreads = 2;
    cfg.parallel.openmp.procBind = QStringLiteral("close");
    cfg.parallel.openmp.places = QStringLiteral("cores");
  } else if (mode == ParallelRuntimeMode::Pthreads) {
    cfg.mpiRanks = 1;
    cfg.parallel.pthreads.schedulerLocking = QStringLiteral("step");
  }
}

QHash<QString, QString> LaunchConfigParallel::buildGeneratedEnvironment(
    const LaunchConfiguration& cfg) {
  QHash<QString, QString> env;
  const ParallelRuntimeMode mode = cfg.parallel.mode;

  if (hasOpenMpSection(mode)) {
    const auto& omp = cfg.parallel.openmp;
    if (omp.numThreads > 0) {
      env.insert(QStringLiteral("OMP_NUM_THREADS"), QString::number(omp.numThreads));
    }
    if (!omp.procBind.trimmed().isEmpty()) {
      env.insert(QStringLiteral("OMP_PROC_BIND"), omp.procBind.trimmed());
    }
    if (!omp.places.trimmed().isEmpty()) {
      env.insert(QStringLiteral("OMP_PLACES"), omp.places.trimmed());
    }
    if (!omp.schedule.trimmed().isEmpty()) {
      env.insert(QStringLiteral("OMP_SCHEDULE"), omp.schedule.trimmed());
    }
    if (!omp.waitPolicy.trimmed().isEmpty()) {
      env.insert(QStringLiteral("OMP_WAIT_POLICY"), omp.waitPolicy.trimmed().toUpper());
    }
    if (!omp.stackSize.trimmed().isEmpty()) {
      env.insert(QStringLiteral("OMP_STACKSIZE"), omp.stackSize.trimmed());
    }
    if (!omp.dynamicTeams.trimmed().isEmpty()) {
      env.insert(QStringLiteral("OMP_DYNAMIC"), omp.dynamicTeams.trimmed().toLower());
    }
    if (!omp.displayEnv.trimmed().isEmpty()) {
      env.insert(QStringLiteral("OMP_DISPLAY_ENV"), omp.displayEnv.trimmed().toUpper());
    }
    if (omp.displayAffinity) {
      env.insert(QStringLiteral("OMP_DISPLAY_AFFINITY"), QStringLiteral("TRUE"));
    }
    if (!omp.gompCpuAffinity.trimmed().isEmpty()) {
      env.insert(QStringLiteral("GOMP_CPU_AFFINITY"), omp.gompCpuAffinity.trimmed());
    }
    if (!omp.kmpAffinity.trimmed().isEmpty()) {
      env.insert(QStringLiteral("KMP_AFFINITY"), omp.kmpAffinity.trimmed());
    }
  }

  if (hasPthreadsSection(mode)) {
    const auto& pt = cfg.parallel.pthreads;
    if (!pt.tsanOptions.trimmed().isEmpty()) {
      env.insert(QStringLiteral("TSAN_OPTIONS"), pt.tsanOptions.trimmed());
    }
    if (!pt.asanOptions.trimmed().isEmpty()) {
      env.insert(QStringLiteral("ASAN_OPTIONS"), pt.asanOptions.trimmed());
    }
    if (!pt.mallocArenaMax.trimmed().isEmpty()) {
      env.insert(QStringLiteral("MALLOC_ARENA_MAX"), pt.mallocArenaMax.trimmed());
    }
  }

  return env;
}

QHash<QString, QString> LaunchConfigParallel::buildMergedEnvironment(
    const LaunchConfiguration& cfg,
    bool workspaceTrusted,
    bool* outBlockedUntrusted) {
  if (outBlockedUntrusted) *outBlockedUntrusted = false;

  QHash<QString, QString> merged = buildGeneratedEnvironment(cfg);
  for (auto it = cfg.environmentMap.constBegin(); it != cfg.environmentMap.constEnd(); ++it) {
    const QString k = it.key().trimmed();
    if (k.isEmpty() || isForbiddenRootEnvKey(k)) continue;
    merged.insert(k, it.value());
  }

  if (merged.isEmpty()) return {};
  if (!workspaceTrusted) {
    if (outBlockedUntrusted) *outBlockedUntrusted = true;
    return {};
  }
  return merged;
}

QString LaunchConfigParallel::resolveEffectiveMpiLauncher(
    const LaunchConfiguration& cfg,
    bool workspaceTrusted,
    bool* outBlockedUntrusted) {
  const QString requested = cfg.parallel.mpi.launcherExecutable.trimmed();
  const QString family = sanitizeLauncherFamilyKey(cfg.parallel.mpi.launcherFamily);

  if (!requested.isEmpty()) {
    if (isBuiltinSafeLauncherName(requested)) {
      return requested;
    }
    if (!workspaceTrusted) {
      if (outBlockedUntrusted) *outBlockedUntrusted = true;
      return (family == QLatin1String("slurm")) ? QStringLiteral("srun")
                                                : QStringLiteral("mpiexec");
    }
    return requested;
  }

  if (family == QLatin1String("slurm")) {
    return QStringLiteral("srun");
  }
  return QStringLiteral("mpiexec");
}

QStringList LaunchConfigParallel::buildEffectiveMpiFlags(
    const LaunchConfiguration& cfg,
    bool workspaceTrusted,
    bool* outBlockedUntrusted) {
  const auto& mpi = cfg.parallel.mpi;
  const QString familyKey = sanitizeLauncherFamilyKey(mpi.launcherFamily);
  const bool hasCustomOverrides = !cfg.mpiArgs.trimmed().isEmpty() ||
                                  !mpi.hostfile.trimmed().isEmpty() ||
                                  !mpi.rankfile.trimmed().isEmpty() ||
                                  mpi.bindToCore || mpi.mapByNode || mpi.oversubscribe ||
                                  mpi.reportBindings || mpi.tagOutput ||
                                  familyKey == QLatin1String("custom");

  if (!workspaceTrusted) {
    if (hasCustomOverrides && outBlockedUntrusted) *outBlockedUntrusted = true;
    return {};
  }

  const QStringList safeExtra = filterSafeMpiTokens(cfg.mpiArgs);
  const QString launcher = resolveEffectiveMpiLauncher(cfg, true);
  const QString dialect = resolveDialectKey(familyKey, launcher);

  if (dialect == QLatin1String("custom")) {
    return safeExtra;
  }

  if (dialect == QLatin1String("slurm")) {
    QStringList flags;
    if (mpi.bindToCore && !safeExtra.contains(QStringLiteral("--cpu-bind"))) {
      flags << QStringLiteral("--cpu-bind=cores");
    }
    if (mpi.mapByNode && !safeExtra.contains(QStringLiteral("--distribution"))) {
      flags << QStringLiteral("--distribution=cyclic");
    }
    if (mpi.tagOutput && !safeExtra.contains(QStringLiteral("--label"))) {
      flags << QStringLiteral("--label");
    }
    flags.append(safeExtra);
    return flags;
  }

  QStringList flags;
  const QString hf = mpi.hostfile.trimmed();
  if (dialect == QLatin1String("mpich")) {
    if (mpi.bindToCore && !safeExtra.contains(QStringLiteral("-bind-to"))) {
      flags << QStringLiteral("-bind-to") << QStringLiteral("core");
    }
    if (mpi.mapByNode && !safeExtra.contains(QStringLiteral("-ppn"))) {
      flags << QStringLiteral("-ppn") << QStringLiteral("1");
    }
    if (mpi.tagOutput && !safeExtra.contains(QStringLiteral("-l"))) {
      flags << QStringLiteral("-l");
    }
    if (!hf.isEmpty() && !safeExtra.contains(QStringLiteral("-f")) &&
        !safeExtra.contains(QStringLiteral("-hostfile"))) {
      flags << QStringLiteral("-f") << hf;
    }
    for (const QString& tok : safeExtra) {
      if (tok == QLatin1String("--oversubscribe")) continue;
      flags << tok;
    }
    return flags;
  }

  // Open MPI dialect
  if (mpi.bindToCore && !safeExtra.contains(QStringLiteral("--bind-to"))) {
    flags << QStringLiteral("--bind-to") << QStringLiteral("core");
  }
  if (mpi.mapByNode && !safeExtra.contains(QStringLiteral("--map-by"))) {
    flags << QStringLiteral("--map-by") << QStringLiteral("node");
  }
  if (mpi.oversubscribe && !safeExtra.contains(QStringLiteral("--oversubscribe"))) {
    flags << QStringLiteral("--oversubscribe");
  }
  if (mpi.reportBindings && !safeExtra.contains(QStringLiteral("--report-bindings"))) {
    flags << QStringLiteral("--report-bindings");
  }
  if (mpi.tagOutput && !safeExtra.contains(QStringLiteral("--tag-output"))) {
    flags << QStringLiteral("--tag-output");
  }
  if (!hf.isEmpty() && !safeExtra.contains(QStringLiteral("--hostfile"))) {
    flags << QStringLiteral("--hostfile") << hf;
  }
  const QString rf = mpi.rankfile.trimmed();
  if (!rf.isEmpty() && !safeExtra.contains(QStringLiteral("--rankfile"))) {
    flags << QStringLiteral("--rankfile") << rf;
  }
  flags.append(safeExtra);
  return flags;
}

QStringList LaunchConfigParallel::buildEffectiveRunCommand(
    const LaunchConfiguration& cfg,
    const QString& resolvedBinary,
    const QStringList& programArgs,
    bool workspaceTrusted,
    bool* outBlockedUntrusted) {
  if (outBlockedUntrusted) *outBlockedUntrusted = false;
  const QString bin = resolvedBinary.trimmed();
  if (bin.isEmpty()) return {};

  const bool useMpi = hasMpiSection(cfg.parallel.mode) || cfg.mpiRanks > 1;
  if (!useMpi) {
    QStringList direct;
    direct << bin;
    direct.append(programArgs);
    return direct;
  }

  const QString launcher = resolveEffectiveMpiLauncher(cfg, workspaceTrusted, outBlockedUntrusted);
  const QString familyKey = sanitizeLauncherFamilyKey(cfg.parallel.mpi.launcherFamily);
  const QString dialect = resolveDialectKey(familyKey, launcher);
  const QStringList flags = buildEffectiveMpiFlags(cfg, workspaceTrusted, outBlockedUntrusted);
  const int ranks = (std::max)(1, cfg.mpiRanks);

  QStringList cmd;
  cmd << launcher;
  if (dialect == QLatin1String("slurm") || dialect == QLatin1String("mpich")) {
    cmd << QStringLiteral("-n") << QString::number(ranks);
  } else if (dialect != QLatin1String("custom") || !workspaceTrusted) {
    cmd << QStringLiteral("-np") << QString::number(ranks);
  }
  cmd.append(flags);
  cmd << bin;
  cmd.append(programArgs);
  return cmd;
}

QString LaunchConfigParallel::buildCommandAndEnvPreview(
    const LaunchConfiguration& cfg,
    int detectedLogicalCores,
    QString* outOversubscriptionHint) {
  if (outOversubscriptionHint) outOversubscriptionHint->clear();

  const QHash<QString, QString> mergedEnv = buildMergedEnvironment(cfg, true);
  QStringList envKeys = mergedEnv.keys();
  std::sort(envKeys.begin(), envKeys.end());
  QStringList envParts;
  envParts.reserve(envKeys.size());
  for (const QString& k : envKeys) {
    envParts.append(QStringLiteral("%1=%2").arg(k, mergedEnv.value(k)));
  }

  const QString binPlaceholder = cfg.targetBinary.trimmed().isEmpty()
                                     ? QStringLiteral("<target_binary>")
                                     : cfg.targetBinary.trimmed();
  const QStringList progArgs = cfg.programArgs.trimmed().isEmpty()
                                   ? QStringList{}
                                   : QProcess::splitCommand(cfg.programArgs.trimmed());
  const QStringList cmd = buildEffectiveRunCommand(cfg, binPlaceholder, progArgs, true);
  const QString cmdLine = cmd.isEmpty()
                              ? QString()
                              : utils::WorkspaceSecurityGuard::formatShellCommandPreview(
                                    cmd.first(), cmd.mid(1));

  if (cfg.parallel.mode == ParallelRuntimeMode::HybridMpiOpenMp &&
      cfg.mpiRanks > 0 && cfg.parallel.openmp.numThreads > 0) {
    const int cores = (detectedLogicalCores > 0)
                          ? detectedLogicalCores
                          : (std::max)(1, QThread::idealThreadCount());
    const int total = cfg.mpiRanks * cfg.parallel.openmp.numThreads;
    if (total > cores && outOversubscriptionHint) {
      *outOversubscriptionHint =
          QStringLiteral("Oversubscription hint: %1 ranks x %2 OpenMP threads = %3 total threads exceeds %4 detected logical cores.")
              .arg(cfg.mpiRanks)
              .arg(cfg.parallel.openmp.numThreads)
              .arg(total)
              .arg(cores);
    }
  }

  QStringList lines;
  if (!envParts.isEmpty()) {
    lines.append(QStringLiteral("Env: %1").arg(envParts.join(QLatin1Char(' '))));
  }
  if (hasPthreadsSection(cfg.parallel.mode)) {
    const QString sl = sanitizeSchedulerLocking(cfg.parallel.pthreads.schedulerLocking);
    if (sl != QLatin1String("off")) {
      lines.append(QStringLiteral("GDB: set scheduler-locking %1").arg(sl));
    }
  }
  if (!cmdLine.isEmpty()) {
    lines.append(QStringLiteral("Cmd: %1").arg(cmdLine));
  }
  return lines.join(QLatin1Char('\n'));
}

QHash<QString, QString> LaunchConfigParallel::serializeToFlatMap(const ParallelRuntimeConfig& cfg) {
  QHash<QString, QString> out;
  if (cfg.mode != ParallelRuntimeMode::None) {
    out.insert(QStringLiteral("mode"), modeToKey(cfg.mode));
  }
  const auto& mpi = cfg.mpi;
  if (!mpi.launcherExecutable.trimmed().isEmpty()) {
    out.insert(QStringLiteral("mpi_launcher"), mpi.launcherExecutable.trimmed());
  }
  const QString fam = sanitizeLauncherFamilyKey(mpi.launcherFamily);
  if (fam != QLatin1String("auto")) {
    out.insert(QStringLiteral("mpi_family"), fam);
  }
  if (!mpi.hostfile.trimmed().isEmpty()) {
    out.insert(QStringLiteral("mpi_hostfile"), mpi.hostfile.trimmed());
  }
  if (!mpi.rankfile.trimmed().isEmpty()) {
    out.insert(QStringLiteral("mpi_rankfile"), mpi.rankfile.trimmed());
  }
  if (mpi.bindToCore) out.insert(QStringLiteral("mpi_bind_to_core"), QStringLiteral("true"));
  if (mpi.mapByNode) out.insert(QStringLiteral("mpi_map_by_node"), QStringLiteral("true"));
  if (mpi.oversubscribe) out.insert(QStringLiteral("mpi_oversubscribe"), QStringLiteral("true"));
  if (mpi.reportBindings) out.insert(QStringLiteral("mpi_report_bindings"), QStringLiteral("true"));
  if (mpi.tagOutput) out.insert(QStringLiteral("mpi_tag_output"), QStringLiteral("true"));

  const auto& omp = cfg.openmp;
  if (omp.numThreads > 0) {
    out.insert(QStringLiteral("omp_num_threads"), QString::number(omp.numThreads));
  }
  if (!omp.procBind.trimmed().isEmpty()) {
    out.insert(QStringLiteral("omp_proc_bind"), omp.procBind.trimmed());
  }
  if (!omp.places.trimmed().isEmpty()) {
    out.insert(QStringLiteral("omp_places"), omp.places.trimmed());
  }
  if (!omp.schedule.trimmed().isEmpty()) {
    out.insert(QStringLiteral("omp_schedule"), omp.schedule.trimmed());
  }
  if (!omp.waitPolicy.trimmed().isEmpty()) {
    out.insert(QStringLiteral("omp_wait_policy"), omp.waitPolicy.trimmed().toUpper());
  }
  if (!omp.stackSize.trimmed().isEmpty()) {
    out.insert(QStringLiteral("omp_stacksize"), omp.stackSize.trimmed());
  }
  if (!omp.dynamicTeams.trimmed().isEmpty()) {
    out.insert(QStringLiteral("omp_dynamic"), omp.dynamicTeams.trimmed().toLower());
  }
  if (!omp.displayEnv.trimmed().isEmpty()) {
    out.insert(QStringLiteral("omp_display_env"), omp.displayEnv.trimmed().toUpper());
  }
  if (omp.displayAffinity) {
    out.insert(QStringLiteral("omp_display_affinity"), QStringLiteral("true"));
  }
  if (!omp.gompCpuAffinity.trimmed().isEmpty()) {
    out.insert(QStringLiteral("gomp_cpu_affinity"), omp.gompCpuAffinity.trimmed());
  }
  if (!omp.kmpAffinity.trimmed().isEmpty()) {
    out.insert(QStringLiteral("kmp_affinity"), omp.kmpAffinity.trimmed());
  }

  const auto& pt = cfg.pthreads;
  const QString sl = sanitizeSchedulerLocking(pt.schedulerLocking);
  if (sl != QLatin1String("off")) {
    out.insert(QStringLiteral("pthreads_scheduler_locking"), sl);
  }
  if (!pt.tsanOptions.trimmed().isEmpty()) {
    out.insert(QStringLiteral("pthreads_tsan_options"), pt.tsanOptions.trimmed());
  }
  if (!pt.asanOptions.trimmed().isEmpty()) {
    out.insert(QStringLiteral("pthreads_asan_options"), pt.asanOptions.trimmed());
  }
  if (!pt.mallocArenaMax.trimmed().isEmpty()) {
    out.insert(QStringLiteral("pthreads_malloc_arena_max"), pt.mallocArenaMax.trimmed());
  }
  return out;
}

ParallelRuntimeConfig LaunchConfigParallel::deserializeFromFlatMap(
    const QHash<QString, QString>& map,
    const QString& fallbackProviderId) {
  ParallelRuntimeConfig cfg;
  if (map.contains(QStringLiteral("mode"))) {
    cfg.mode = modeFromKey(map.value(QStringLiteral("mode")));
  } else {
    cfg.mode = modeFromProviderId(fallbackProviderId);
  }

  cfg.mpi.launcherExecutable = map.value(QStringLiteral("mpi_launcher")).trimmed();
  cfg.mpi.launcherFamily = sanitizeLauncherFamilyKey(map.value(QStringLiteral("mpi_family")));
  cfg.mpi.hostfile = map.value(QStringLiteral("mpi_hostfile")).trimmed();
  cfg.mpi.rankfile = map.value(QStringLiteral("mpi_rankfile")).trimmed();
  cfg.mpi.bindToCore = parseBoolFlag(map.value(QStringLiteral("mpi_bind_to_core")));
  cfg.mpi.mapByNode = parseBoolFlag(map.value(QStringLiteral("mpi_map_by_node")));
  cfg.mpi.oversubscribe = parseBoolFlag(map.value(QStringLiteral("mpi_oversubscribe")));
  cfg.mpi.reportBindings = parseBoolFlag(map.value(QStringLiteral("mpi_report_bindings")));
  cfg.mpi.tagOutput = parseBoolFlag(map.value(QStringLiteral("mpi_tag_output")));

  bool okInt = false;
  const int nt = map.value(QStringLiteral("omp_num_threads")).trimmed().toInt(&okInt);
  cfg.openmp.numThreads = (okInt && nt > 0) ? nt : 0;
  cfg.openmp.procBind = map.value(QStringLiteral("omp_proc_bind")).trimmed();
  cfg.openmp.places = map.value(QStringLiteral("omp_places")).trimmed();
  cfg.openmp.schedule = map.value(QStringLiteral("omp_schedule")).trimmed();
  cfg.openmp.waitPolicy = map.value(QStringLiteral("omp_wait_policy")).trimmed().toUpper();
  cfg.openmp.stackSize = map.value(QStringLiteral("omp_stacksize")).trimmed();
  cfg.openmp.dynamicTeams = map.value(QStringLiteral("omp_dynamic")).trimmed().toLower();
  cfg.openmp.displayEnv = map.value(QStringLiteral("omp_display_env")).trimmed().toUpper();
  cfg.openmp.displayAffinity = parseBoolFlag(map.value(QStringLiteral("omp_display_affinity")));
  cfg.openmp.gompCpuAffinity = map.value(QStringLiteral("gomp_cpu_affinity")).trimmed();
  cfg.openmp.kmpAffinity = map.value(QStringLiteral("kmp_affinity")).trimmed();

  cfg.pthreads.schedulerLocking =
      sanitizeSchedulerLocking(map.value(QStringLiteral("pthreads_scheduler_locking")));
  cfg.pthreads.tsanOptions = map.value(QStringLiteral("pthreads_tsan_options")).trimmed();
  cfg.pthreads.asanOptions = map.value(QStringLiteral("pthreads_asan_options")).trimmed();
  cfg.pthreads.mallocArenaMax = map.value(QStringLiteral("pthreads_malloc_arena_max")).trimmed();
  return cfg;
}

}  // namespace gridlock::core
