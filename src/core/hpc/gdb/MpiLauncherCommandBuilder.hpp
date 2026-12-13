/// @file MpiLauncherCommandBuilder.hpp
/// @brief Implementation-aware MPI launcher family classifier and CLI flag builder.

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

/// @brief Supported MPI launcher CLI dialects plus raw custom pass-through.
enum class MpiLauncherFamily {
  /// @brief Auto-detect from `mpirun --version` (falling back to `OpenMpi`).
  Auto,
  /// @brief OpenMPI / OpenRTE / PRRTE (`-np`, `--hostfile`, `--map-by node`, `--tag-output`, `--oversubscribe`).
  OpenMpi,
  /// @brief MPICH Hydra / Intel MPI (`-n`, `-f`, `-ppn 1`, `-l`; strips `--oversubscribe`).
  MpichOrIntel,
  /// @brief Forward user-supplied `rawExtraFlags` verbatim without injecting dialect flags.
  Custom
};

/// @brief Converts `family` to its canonical persisted configuration key.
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

/// @brief Parses a persisted config key (`auto`, `openmpi`, `mpich`, `custom`) into `MpiLauncherFamily`.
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

/// @brief Portable MPI launch specification consumed by `MpiLauncherCommandBuilder`.
struct MpiLaunchOptions {
  /// @brief Configured dialect or `Auto`.
  MpiLauncherFamily family = MpiLauncherFamily::Auto;
  /// @brief Launcher binary name or absolute path (`mpirun`, `mpiexec`, etc.).
  QString launcherExecutable = QStringLiteral("mpirun");
  /// @brief Number of parallel MPI ranks to spawn (`>= 1`).
  int ranks = 1;
  /// @brief Bind each rank to a dedicated physical CPU core.
  bool bindToCore = false;
  /// @brief Distribute ranks round-robin across nodes (`--map-by node` / `-ppn 1`).
  bool mapByNode = false;
  /// @brief Allow OpenMPI to treat hardware threads as allocation slots.
  bool useHwThreads = false;
  /// @brief Permit launching more ranks than physical cores (OpenMPI only).
  bool oversubscribe = false;
  /// @brief Ask OpenMPI to report core bindings at startup.
  bool reportBindings = false;
  /// @brief Ask OpenMPI to display rank-to-node mapping at startup.
  bool displayMap = false;
  /// @brief Prefix stdout/stderr lines with rank tags (`--tag-output` / `-l`).
  bool tagOutput = false;
  /// @brief Prefix stdout/stderr lines with timestamps (OpenMPI only).
  bool timestampOutput = false;
  /// @brief Optional path to a machine/host file.
  QString hostfile;
  /// @brief Additional user-supplied raw launcher flags.
  QString rawExtraFlags;
  /// @brief Target executable path appended after launcher flags.
  QString targetBinary;
};

/// @brief Stateless helper for MPI launcher dialect probing, thread-safe caching, and dialect-aware CLI flag synthesis.
/// @par Caching & Threading
/// `detectFamilyForBinary()` caches probe results keyed by canonical binary path under a `QMutex`,
/// and only populates the cache on clean exit code `0` before `timeout` so transient NFS/Lustre
/// timeouts never poison the cache. Translates topology, hostfile, rank-tagging, and
/// oversubscription flags without emitting incompatible OpenMPI-only options on non-OpenMPI clusters.
class MpiLauncherCommandBuilder {
 public:
  /// @brief Classifies combined stdout/stderr from `mpirun --version` into `MpichOrIntel` or `OpenMpi`.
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

  /// @brief Returns the canonical filesystem path used as the launcher cache key.
  static QString canonicalCacheKey(const QString& mpiBinPath) {
    const QString trimmed = mpiBinPath.trimmed();
    if (trimmed.isEmpty()) return {};
    const QFileInfo fi(trimmed);
    return (fi.exists() && !fi.canonicalFilePath().isEmpty()) ? fi.canonicalFilePath() : trimmed;
  }

  /// @brief Non-blocking path-substring heuristic fallback used when `--version` probing is skipped or yields unrecognized output.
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

  /// @brief Returns a cached `MpiLauncherFamily` for `mpiBinPath` without spawning a subprocess, or `std::nullopt` on cache miss.
  static std::optional<MpiLauncherFamily> cachedFamilyForBinary(const QString& mpiBinPath) {
    const QString key = canonicalCacheKey(mpiBinPath);
    if (key.isEmpty()) return std::nullopt;
    QMutexLocker locker(&cacheMutex());
    const auto it = cacheMap().constFind(key);
    if (it != cacheMap().constEnd()) return it.value();
    return std::nullopt;
  }

  /// @brief Clears the in-memory launcher classification cache (used in unit tests).
  static void clearCacheForTesting() {
    QMutexLocker locker(&cacheMutex());
    cacheMap().clear();
  }

  /// @brief Probes `mpiBinPath --version` with a bounded `timeout` (`>= 50 ms`) and caches the detected dialect only on clean exit status `0`.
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

  /// @brief Pre-warms `detectFamilyForBinary()` on a `QtConcurrent` worker thread and delivers `onReady` via `Qt::QueuedConnection` guarded by `QPointer(context)`.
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

  /// @brief Resolves `MpiLauncherFamily::Auto` via `detectFamilyForBinary()`, leaving explicit presets untouched.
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
  /// @brief Returns the rank-count switch (`"-n"` for MPICH/Intel MPI, `"-np"` for OpenMPI/Custom).
  static QString rankCountFlag(MpiLauncherFamily resolvedFamily) {
    return (resolvedFamily == MpiLauncherFamily::MpichOrIntel) ? QStringLiteral("-n") : QStringLiteral("-np");
  }

  /// @brief Translates `opts` into dialect-appropriate launcher flags for `resolvedFamily`, stripping OpenMPI-only `--oversubscribe` on MPICH/Intel MPI and avoiding duplicate tokens already present in `opts.rawExtraFlags`.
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
        if (tok == QStringLiteral("--oversubscribe")) {
          continue;
        }
        flags << tok;
      }
      return flags;
    }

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

  /// @brief Synthesizes the complete shell-free command argument vector including launcher executable, rank switch, global flags, and target binary.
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
