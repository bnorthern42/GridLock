/**
 * @file MpiLauncherCommandBuilder.hpp
 * @brief Implementation-aware MPI launcher family classifier and CLI flag builder.
 *
 * Classifies `mpirun --version` output into OpenMPI (Open MPI / OpenRTE / PRRTE)
 * vs. MPICH / Intel MPI (Hydra / MPICH / Intel(R) MPI) and translates topology,
 * hostfile, rank tagging, and oversubscription options without emitting incompatible
 * OpenMPI-only flags on non-OpenMPI clusters.
 */

#pragma once

#include <QFileInfo>
#include <QHash>
#include <QProcess>
#include <QString>
#include <QStringList>

namespace gridlock::core {

/**
 * @enum MpiLauncherFamily
 * @brief Supported MPI launcher CLI dialects plus raw custom pass-through.
 */
enum class MpiLauncherFamily {
  Auto,          ///< Auto-detect from `mpirun --version` (fallback: OpenMPI).
  OpenMpi,       ///< OpenMPI / OpenRTE / PRRTE (`-np`, `--hostfile`, `--map-by node`, `--tag-output`, `--oversubscribe`).
  MpichOrIntel,  ///< MPICH Hydra / Intel MPI (`-n`, `-f`, `-ppn 1`, `-l`, no `--oversubscribe`).
  Custom         ///< Pass user-supplied raw launcher arguments verbatim without injecting family flags.
};

/** @brief Converts an `MpiLauncherFamily` enum value to its canonical persisted config key. */
inline QString mpiLauncherFamilyToKey(MpiLauncherFamily family) {
  switch (family) {
    case MpiLauncherFamily::OpenMpi: return QStringLiteral("openmpi");
    case MpiLauncherFamily::MpichOrIntel: return QStringLiteral("mpich");
    case MpiLauncherFamily::Custom: return QStringLiteral("custom");
    case MpiLauncherFamily::Auto:
    default:
      return QStringLiteral("auto");
  }
}

/** @brief Parses a persisted config key (`auto`, `openmpi`, `mpich`, `custom`) into `MpiLauncherFamily`. */
inline MpiLauncherFamily mpiLauncherFamilyFromKey(const QString& rawKey) {
  const QString k = rawKey.trimmed().toLower();
  if (k == QStringLiteral("openmpi") || k == QStringLiteral("open-mpi")) {
    return MpiLauncherFamily::OpenMpi;
  }
  if (k == QStringLiteral("mpich") || k == QStringLiteral("intel") ||
      k == QStringLiteral("hydra") || k == QStringLiteral("mpich_intel")) {
    return MpiLauncherFamily::MpichOrIntel;
  }
  if (k == QStringLiteral("custom")) {
    return MpiLauncherFamily::Custom;
  }
  return MpiLauncherFamily::Auto;
}

/**
 * @struct MpiLaunchOptions
 * @brief Portable MPI launch specification consumed by `MpiLauncherCommandBuilder`.
 */
struct MpiLaunchOptions {
  MpiLauncherFamily family = MpiLauncherFamily::Auto;
  QString launcherExecutable = QStringLiteral("mpirun");
  int ranks = 1;
  bool bindToCore = false;
  bool mapByNode = false;
  bool useHwThreads = false;
  bool oversubscribe = false;
  bool reportBindings = false;
  bool displayMap = false;
  bool tagOutput = false;
  bool timestampOutput = false;
  QString hostfile;
  QString rawExtraFlags;
  QString targetBinary;
};

/**
 * @class MpiLauncherCommandBuilder
 * @brief Pure helper for MPI launcher dialect detection and flag translation.
 */
class MpiLauncherCommandBuilder {
 public:
  /**
   * @brief Classifies raw `mpirun --version` output text into `OpenMpi` or `MpichOrIntel`.
   * @param versionOutput Combined stdout/stderr from `mpirun --version`.
   * @return `MpichOrIntel` for Hydra / MPICH / Intel MPI; `OpenMpi` for Open MPI / OpenRTE / PRRTE or unknown text.
   */
  static MpiLauncherFamily classifyVersionOutput(const QString& versionOutput) {
    if (versionOutput.contains(QStringLiteral("HYDRA"), Qt::CaseInsensitive) ||
        versionOutput.contains(QStringLiteral("MPICH"), Qt::CaseInsensitive) ||
        versionOutput.contains(QStringLiteral("Intel(R) MPI"), Qt::CaseInsensitive) ||
        versionOutput.contains(QStringLiteral("Intel MPI"), Qt::CaseInsensitive)) {
      return MpiLauncherFamily::MpichOrIntel;
    }
    if (versionOutput.contains(QStringLiteral("Open MPI"), Qt::CaseInsensitive) ||
        versionOutput.contains(QStringLiteral("OpenRTE"), Qt::CaseInsensitive) ||
        versionOutput.contains(QStringLiteral("PRRTE"), Qt::CaseInsensitive) ||
        versionOutput.contains(QStringLiteral("open-mpi.org"), Qt::CaseInsensitive)) {
      return MpiLauncherFamily::OpenMpi;
    }
    return MpiLauncherFamily::OpenMpi;
  }

  /**
   * @brief Probes `mpiBinPath --version` (cached per canonical binary path) to classify the launcher.
   * @param mpiBinPath Resolved filesystem path to `mpirun` or `mpiexec`.
   * @return Detected concrete `MpiLauncherFamily` (`OpenMpi` or `MpichOrIntel`).
   */
  static MpiLauncherFamily detectFamilyForBinary(const QString& mpiBinPath) {
    const QString trimmed = mpiBinPath.trimmed();
    if (trimmed.isEmpty()) {
      return MpiLauncherFamily::OpenMpi;
    }
    const QFileInfo fi(trimmed);
    const QString cacheKey = (fi.exists() && !fi.canonicalFilePath().isEmpty()) ? fi.canonicalFilePath() : trimmed;
    static QHash<QString, MpiLauncherFamily> s_cache;
    if (s_cache.contains(cacheKey)) {
      return s_cache.value(cacheKey);
    }

    MpiLauncherFamily detected = MpiLauncherFamily::OpenMpi;
    bool classifiedFromOutput = false;
    if (fi.exists() && fi.isExecutable()) {
      QProcess proc;
      proc.start(cacheKey, {QStringLiteral("--version")});
      if (proc.waitForFinished(1500)) {
        const QString out = QString::fromUtf8(proc.readAllStandardOutput()) + QLatin1Char('\n') +
                            QString::fromUtf8(proc.readAllStandardError());
        if (out.contains(QStringLiteral("HYDRA"), Qt::CaseInsensitive) ||
            out.contains(QStringLiteral("MPICH"), Qt::CaseInsensitive) ||
            out.contains(QStringLiteral("Intel(R) MPI"), Qt::CaseInsensitive) ||
            out.contains(QStringLiteral("Intel MPI"), Qt::CaseInsensitive) ||
            out.contains(QStringLiteral("Open MPI"), Qt::CaseInsensitive) ||
            out.contains(QStringLiteral("OpenRTE"), Qt::CaseInsensitive) ||
            out.contains(QStringLiteral("PRRTE"), Qt::CaseInsensitive) ||
            out.contains(QStringLiteral("open-mpi.org"), Qt::CaseInsensitive)) {
          detected = classifyVersionOutput(out);
          classifiedFromOutput = true;
        }
      }
    }
    if (!classifiedFromOutput) {
      const QString lowerPath = cacheKey.toLower();
      if (lowerPath.contains(QStringLiteral("mpich")) ||
          lowerPath.contains(QStringLiteral("intel")) ||
          lowerPath.contains(QStringLiteral("hydra")) ||
          lowerPath.contains(QStringLiteral("impi"))) {
        detected = MpiLauncherFamily::MpichOrIntel;
      }
    }
    s_cache.insert(cacheKey, detected);
    return detected;
  }

  /**
   * @brief Resolves `Auto` into a concrete family via `detectFamilyForBinary`, preserving explicit presets.
   */
  static MpiLauncherFamily resolveEffectiveFamily(MpiLauncherFamily configured, const QString& mpiBinPath) {
    if (configured != MpiLauncherFamily::Auto) {
      return configured;
    }
    return detectFamilyForBinary(mpiBinPath);
  }

  /** @brief Returns the rank-count CLI switch (`-n` for MPICH/Intel MPI, `-np` for OpenMPI/Custom). */
  static QString rankCountFlag(MpiLauncherFamily resolvedFamily) {
    return (resolvedFamily == MpiLauncherFamily::MpichOrIntel) ? QStringLiteral("-n") : QStringLiteral("-np");
  }

  /**
   * @brief Builds global launcher flags (excluding executable, rank count, and target binary).
   *
   * - `Custom`: emits ONLY tokenized `opts.rawExtraFlags` verbatim.
   * - `OpenMpi`: emits OpenMPI flags (`--bind-to core`, `--map-by node`, `--use-hwthread-cpus`,
   *   `--oversubscribe`, `--report-bindings`, `--display-map`, `--tag-output`, `--timestamp-output`,
   *   `--hostfile <path>`) followed by any non-duplicate `opts.rawExtraFlags`.
   * - `MpichOrIntel`: emits Hydra/Intel MPI flags (`-bind-to core`, `-ppn 1`, `-l`, `-f <path>`),
   *   omitting `--oversubscribe` (including filtering bare `--oversubscribe` from legacy defaults).
   */
  static QStringList buildGlobalFlags(const MpiLaunchOptions& opts, MpiLauncherFamily resolvedFamily) {
    const QStringList rawTokens =
        opts.rawExtraFlags.trimmed().isEmpty() ? QStringList{} : QProcess::splitCommand(opts.rawExtraFlags.trimmed());

    if (resolvedFamily == MpiLauncherFamily::Custom) {
      return rawTokens;
    }

    QStringList flags;
    if (resolvedFamily == MpiLauncherFamily::MpichOrIntel) {
      if (opts.bindToCore && !rawTokens.contains(QStringLiteral("-bind-to"))) {
        flags << QStringLiteral("-bind-to") << QStringLiteral("core");
      }
      if (opts.mapByNode && !rawTokens.contains(QStringLiteral("-ppn"))) {
        flags << QStringLiteral("-ppn") << QStringLiteral("1");
      }
      if (opts.tagOutput && !rawTokens.contains(QStringLiteral("-l"))) {
        flags << QStringLiteral("-l");
      }
      const QString hf = opts.hostfile.trimmed();
      if (!hf.isEmpty() && !rawTokens.contains(QStringLiteral("-f")) && !rawTokens.contains(QStringLiteral("-hostfile"))) {
        flags << QStringLiteral("-f") << hf;
      }
      for (const QString& tok : rawTokens) {
        // Never forward OpenMPI-only `--oversubscribe` to MPICH Hydra or Intel MPI.
        if (tok == QStringLiteral("--oversubscribe")) {
          continue;
        }
        flags << tok;
      }
      return flags;
    }

    // OpenMPI (and safe fallback when Auto is passed directly without resolving first).
    if (opts.bindToCore && !rawTokens.contains(QStringLiteral("--bind-to"))) {
      flags << QStringLiteral("--bind-to") << QStringLiteral("core");
    }
    if (opts.mapByNode && !rawTokens.contains(QStringLiteral("--map-by"))) {
      flags << QStringLiteral("--map-by") << QStringLiteral("node");
    }
    if (opts.useHwThreads && !rawTokens.contains(QStringLiteral("--use-hwthread-cpus"))) {
      flags << QStringLiteral("--use-hwthread-cpus");
    }
    if (opts.oversubscribe && !rawTokens.contains(QStringLiteral("--oversubscribe"))) {
      flags << QStringLiteral("--oversubscribe");
    }
    if (opts.reportBindings && !rawTokens.contains(QStringLiteral("--report-bindings"))) {
      flags << QStringLiteral("--report-bindings");
    }
    if (opts.displayMap && !rawTokens.contains(QStringLiteral("--display-map"))) {
      flags << QStringLiteral("--display-map");
    }
    if (opts.tagOutput && !rawTokens.contains(QStringLiteral("--tag-output"))) {
      flags << QStringLiteral("--tag-output");
    }
    if (opts.timestampOutput && !rawTokens.contains(QStringLiteral("--timestamp-output"))) {
      flags << QStringLiteral("--timestamp-output");
    }
    const QString hf = opts.hostfile.trimmed();
    if (!hf.isEmpty() && !rawTokens.contains(QStringLiteral("--hostfile"))) {
      flags << QStringLiteral("--hostfile") << hf;
    }
    for (const QString& tok : rawTokens) {
      flags << tok;
    }
    return flags;
  }

  /**
   * @brief Builds the complete preview/command token list including executable, rank count, flags, and target binary.
   */
  static QStringList buildLaunchCommand(const MpiLaunchOptions& opts, MpiLauncherFamily resolvedFamily) {
    QStringList cmd;
    const QString exe = opts.launcherExecutable.trimmed().isEmpty() ? QStringLiteral("mpirun") : opts.launcherExecutable.trimmed();
    cmd << exe;

    if (resolvedFamily != MpiLauncherFamily::Custom) {
      cmd << rankCountFlag(resolvedFamily) << QString::number(qMax(1, opts.ranks));
    }
    cmd << buildGlobalFlags(opts, resolvedFamily);

    const QString target = opts.targetBinary.trimmed();
    if (!target.isEmpty()) {
      cmd << target;
    }
    return cmd;
  }
};

}  // namespace gridlock::core
