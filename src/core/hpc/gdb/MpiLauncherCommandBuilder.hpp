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

#include <QCoreApplication>
#include <QFileInfo>
#include <QHash>
#include <QMetaObject>
#include <QMutex>
#include <QMutexLocker>
#include <QPointer>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>
#include <chrono>
#include <functional>
#include <optional>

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

  /** @brief Returns the canonical cache key for an MPI launcher binary path. */
  static QString canonicalCacheKey(const QString& mpiBinPath) {
    const QString trimmed = mpiBinPath.trimmed();
    if (trimmed.isEmpty()) return {};
    const QFileInfo fi(trimmed);
    return (fi.exists() && !fi.canonicalFilePath().isEmpty()) ? fi.canonicalFilePath() : trimmed;
  }

  /** @brief Non-blocking path-name heuristic fallback used when `--version` output is unavailable. */
  static MpiLauncherFamily pathFallbackFamily(const QString& mpiBinPath) {
    const QString lowerPath = mpiBinPath.trimmed().toLower();
    if (lowerPath.contains(QStringLiteral("mpich")) ||
        lowerPath.contains(QStringLiteral("intel")) ||
        lowerPath.contains(QStringLiteral("hydra")) ||
        lowerPath.contains(QStringLiteral("impi"))) {
      return MpiLauncherFamily::MpichOrIntel;
    }
    return MpiLauncherFamily::OpenMpi;
  }

  /** @brief Returns the cached launcher family for @p mpiBinPath without spawning any subprocess. */
  static std::optional<MpiLauncherFamily> cachedFamilyForBinary(const QString& mpiBinPath) {
    const QString key = canonicalCacheKey(mpiBinPath);
    if (key.isEmpty()) return std::nullopt;
    QMutexLocker locker(&cacheMutex());
    const auto it = cacheMap().constFind(key);
    if (it != cacheMap().constEnd()) return it.value();
    return std::nullopt;
  }

  /** @brief Clears the in-memory `mpirun --version` classification cache (primarily for unit tests). */
  static void clearCacheForTesting() {
    QMutexLocker locker(&cacheMutex());
    cacheMap().clear();
  }

  /**
   * @brief Probes `mpiBinPath --version` (cached per canonical binary path) to classify the launcher.
   *
   * Only caches results when `mpirun --version` exits normally (`QProcess::NormalExit` and exit code `0`)
   * before @p timeoutMs so transient Lustre/NFS timeouts never poison the cache with a stale fallback.
   *
   * @param mpiBinPath Resolved filesystem path to `mpirun` or `mpiexec`.
   * @param timeoutMs Maximum time in milliseconds to wait for `--version` output.
   * @return Detected concrete `MpiLauncherFamily` (`OpenMpi` or `MpichOrIntel`).
   */
  static MpiLauncherFamily detectFamilyForBinary(const QString& mpiBinPath,
                                                 std::chrono::milliseconds timeout = std::chrono::milliseconds(1500)) {
    const QString trimmed = mpiBinPath.trimmed();
    if (trimmed.isEmpty()) {
      return MpiLauncherFamily::OpenMpi;
    }
    const QFileInfo fi(trimmed);
    const QString cacheKey = canonicalCacheKey(trimmed);
    if (const auto cached = cachedFamilyForBinary(trimmed); cached.has_value()) {
      return cached.value();
    }

    if (!fi.exists() || !fi.isExecutable()) {
      return pathFallbackFamily(cacheKey);
    }

    QProcess proc;
    proc.start(cacheKey, {QStringLiteral("--version")});
    const auto clamped = (std::max)(std::chrono::milliseconds(50), timeout);
    if (!proc.waitForFinished(static_cast<int>(clamped / std::chrono::milliseconds(1)))) {
      if (proc.state() != QProcess::NotRunning) {
        proc.kill();
        proc.waitForFinished(200);
      }
      return MpiLauncherFamily::OpenMpi;
    }
    if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
      return MpiLauncherFamily::OpenMpi;
    }

    const QString out = QString::fromUtf8(proc.readAllStandardOutput()) + QLatin1Char('\n') +
                        QString::fromUtf8(proc.readAllStandardError());
    MpiLauncherFamily detected = MpiLauncherFamily::OpenMpi;
    if (out.contains(QStringLiteral("HYDRA"), Qt::CaseInsensitive) ||
        out.contains(QStringLiteral("MPICH"), Qt::CaseInsensitive) ||
        out.contains(QStringLiteral("Intel(R) MPI"), Qt::CaseInsensitive) ||
        out.contains(QStringLiteral("Intel MPI"), Qt::CaseInsensitive) ||
        out.contains(QStringLiteral("Open MPI"), Qt::CaseInsensitive) ||
        out.contains(QStringLiteral("OpenRTE"), Qt::CaseInsensitive) ||
        out.contains(QStringLiteral("PRRTE"), Qt::CaseInsensitive) ||
        out.contains(QStringLiteral("open-mpi.org"), Qt::CaseInsensitive)) {
      detected = classifyVersionOutput(out);
    } else {
      detected = pathFallbackFamily(cacheKey);
    }

    {
      QMutexLocker locker(&cacheMutex());
      cacheMap().insert(cacheKey, detected);
    }
    return detected;
  }

  /**
   * @brief Pre-warms `detectFamilyForBinary()` on a background thread without blocking the GUI thread.
   * @param mpiBinPath Resolved path to `mpirun` or `mpiexec`.
   * @param context Optional QObject receiver guarded via `QPointer` for queued callback delivery.
   * @param onReady Optional callback invoked on @p context's thread once probing finishes.
   */
  static void warmCacheAsync(const QString& mpiBinPath, QObject* context = nullptr,
                             std::function<void(MpiLauncherFamily)> onReady = {}) {
    const QString trimmed = mpiBinPath.trimmed();
    if (trimmed.isEmpty()) return;
    if (const auto cached = cachedFamilyForBinary(trimmed); cached.has_value()) {
      if (onReady && context) {
        QMetaObject::invokeMethod(context, [cb = std::move(onReady), fam = cached.value()]() { cb(fam); },
                                  Qt::QueuedConnection);
      }
      return;
    }
    const QPointer<QObject> guard(context);
    (void)QtConcurrent::run([trimmed, guard, cb = std::move(onReady)]() mutable {
      const MpiLauncherFamily detected = detectFamilyForBinary(trimmed);
      if (cb) {
        if (QCoreApplication* app = QCoreApplication::instance()) {
          QMetaObject::invokeMethod(
              app,
              [guard, cb = std::move(cb), detected]() {
                if (guard) cb(detected);
              },
              Qt::QueuedConnection);
        }
      }
    });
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

 private:
  static QMutex& cacheMutex() {
    static QMutex s_mutex;
    return s_mutex;
  }
  static QHash<QString, MpiLauncherFamily>& cacheMap() {
    static QHash<QString, MpiLauncherFamily> s_cache;
    return s_cache;
  }

 public:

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
      cmd << rankCountFlag(resolvedFamily) << QString::number((std::max)(1, opts.ranks));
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
