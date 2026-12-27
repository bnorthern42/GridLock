/**
 * @file GpuSdkDetector.cpp
 * @brief Lightweight, non-executing, cacheable detector for installed CUDA / ROCm-HIP SDKs
 *        and explicit per-project GPU compilation settings (`compile_commands.json`, `.clangd`).
 */

#include "GpuSdkDetector.hpp"
#include "ClangdLspClient.hpp"
#include "ClangdLspTextHelpers.hpp"
#include "../managers/ConfigManager.hpp"
#include "../utils/ErrorLog.hpp"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSet>
#include <QStandardPaths>

#include <algorithm>
#include <mutex>

namespace gridlock::core {

namespace {

using detail::normalizeLocalPath;

struct ConfigCacheEntry {
  qint64 mtimeMs = -1;
  qint64 fileSize = -1;
  std::uint64_t contentHash = 0;
  bool hasCudaConfig = false;
  bool hasHipConfig = false;
  QSet<QString> cudaFiles;
  QSet<QString> hipFiles;
  bool anyCudaEntry = false;
  bool anyHipEntry = false;
};

constexpr qint64 kFastHashThresholdBytes = 256LL * 1024LL;

std::uint64_t computeFastFileHash(const QString& path, qint64 fileSize) {
  if (fileSize <= 0 || fileSize > kFastHashThresholdBytes) return 0u;
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return 0u;
  const QByteArray bytes = f.read(fileSize);
  std::uint64_t h = 14695981039346656037ULL;
  for (char c : bytes) {
    h ^= static_cast<unsigned char>(c);
    h *= 1099511628211ULL;
  }
  return h;
}

struct DetectorState {
  std::mutex mutex;
  std::optional<GpuSdkProbeOptions> testOptions;
  bool cudaCached = false;
  CudaSdkProbeResult cudaResult;
  bool hipCached = false;
  HipSdkProbeResult hipResult;
  QHash<QString, ConfigCacheEntry> compileDbCache;
  QHash<QString, ConfigCacheEntry> clangdCfgCache;
  QSet<QString> loggedSkips;
};

DetectorState& state() {
  static DetectorState s;
  return s;
}

GpuSdkProbeOptions effectiveOptionsLocked(const DetectorState& st,
                                          const GpuSdkProbeOptions* overrideOpts) {
  if (overrideOpts != nullptr) return *overrideOpts;
  if (st.testOptions.has_value()) return *st.testOptions;
  return GpuSdkProbeOptions{};
}

QString lookupEnv(const GpuSdkProbeOptions& opts, const QString& name) {
  if (opts.envLookup) return opts.envLookup(name).trimmed();
  return qEnvironmentVariable(name.toUtf8().constData()).trimmed();
}

QString lookupExecutable(const GpuSdkProbeOptions& opts, const QString& name) {
  if (opts.findExecutable) return opts.findExecutable(name).trimmed();
  return QStandardPaths::findExecutable(name).trimmed();
}

bool checkWorkspaceTrusted(const GpuSdkProbeOptions& opts, const QString& workspaceRoot) {
  if (workspaceRoot.trimmed().isEmpty()) return false;
  if (opts.isWorkspaceTrusted) return opts.isWorkspaceTrusted(workspaceRoot);
  return ConfigManager::instance().isWorkspaceTrusted(workspaceRoot);
}

QString prefixFromExecutable(const QString& exePath) {
  if (exePath.isEmpty()) return {};
  const QFileInfo fi(exePath);
  const QString resolved = fi.canonicalFilePath().isEmpty() ? fi.absoluteFilePath() : fi.canonicalFilePath();
  QDir binDir = QFileInfo(resolved).absoluteDir();
  if (binDir.dirName() == QLatin1String("bin") && binDir.cdUp()) {
    return binDir.absolutePath();
  }
  return QFileInfo(resolved).absolutePath();
}

bool hasCudaHeadersAt(const QString& root) {
  if (root.isEmpty()) return false;
  const QDir d(root);
  if (!d.exists()) return false;
  if (QFileInfo::exists(d.filePath(QStringLiteral("include/cuda_runtime.h")))) return true;
  const QDir targetsDir(d.filePath(QStringLiteral("targets")));
  if (targetsDir.exists()) {
    for (const QString& arch : targetsDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
      if (QFileInfo::exists(targetsDir.filePath(arch + QStringLiteral("/include/cuda_runtime.h")))) {
        return true;
      }
    }
  }
  return false;
}

bool hasLibdeviceFilesIn(const QString& dirPath) {
  const QDir d(dirPath);
  if (!d.exists()) return false;
  const QStringList bcs =
      d.entryList({QStringLiteral("libdevice*.bc")}, QDir::Files | QDir::Readable);
  return !bcs.isEmpty();
}

bool hasCudaLibdeviceAt(const QString& root) {
  if (root.isEmpty()) return false;
  const QDir d(root);
  if (!d.exists()) return false;
  const QStringList relDirs = {
      QStringLiteral("nvvm/libdevice"),
      QStringLiteral("lib/nvidia-cuda-toolkit/libdevice"),
      QStringLiteral("share/nvidia-cuda-toolkit/libdevice"),
      QStringLiteral("lib64/nvidia-cuda-toolkit/libdevice"),
  };
  for (const QString& rel : relDirs) {
    if (hasLibdeviceFilesIn(d.filePath(rel))) return true;
  }
  return false;
}

bool hasHipHeadersAt(const QString& root) {
  if (root.isEmpty()) return false;
  const QDir d(root);
  if (!d.exists()) return false;
  return QFileInfo::exists(d.filePath(QStringLiteral("include/hip/hip_runtime.h"))) ||
         QFileInfo::exists(d.filePath(QStringLiteral("hip/include/hip/hip_runtime.h")));
}

QStringList defaultCudaCandidateDirs() {
  QStringList dirs = {QStringLiteral("/usr/local/cuda")};
  const QDir usrLocal(QStringLiteral("/usr/local"));
  if (usrLocal.exists()) {
    QStringList versioned = usrLocal.entryList({QStringLiteral("cuda-*")},
                                               QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    std::reverse(versioned.begin(), versioned.end());
    for (const QString& v : versioned) dirs.append(usrLocal.filePath(v));
  }
  dirs.append(QStringLiteral("/opt/cuda"));
  dirs.append(QStringLiteral("/usr"));
  return dirs;
}

QStringList defaultHipCandidateDirs() {
  QStringList dirs = {QStringLiteral("/opt/rocm")};
  const QDir optDir(QStringLiteral("/opt"));
  if (optDir.exists()) {
    QStringList versioned = optDir.entryList({QStringLiteral("rocm-*")},
                                             QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    std::reverse(versioned.begin(), versioned.end());
    for (const QString& v : versioned) dirs.append(optDir.filePath(v));
  }
  dirs.append(QStringLiteral("/usr"));
  return dirs;
}

bool isConfinedWithinRoot(const QString& filePath, const QString& workspaceRoot) {
  if (workspaceRoot.trimmed().isEmpty()) return true;
  const QString canonRoot = QFileInfo(workspaceRoot).canonicalFilePath();
  const QString canonFile = QFileInfo(filePath).canonicalFilePath();
  if (canonRoot.isEmpty() || canonFile.isEmpty()) return false;
  const QString prefix = canonRoot.endsWith(QLatin1Char('/')) ? canonRoot : (canonRoot + QLatin1Char('/'));
  return canonFile == canonRoot || canonFile.startsWith(prefix);
}

bool tokensHaveExplicitCudaConfig(const QStringList& tokens) {
  for (int i = 0; i < tokens.size(); ++i) {
    const QString& tok = tokens.at(i);
    if (i == 0) {
      const QString base = QFileInfo(tok).fileName().toLower();
      if (base == QLatin1String("nvcc") || base == QLatin1String("nvcc.exe")) return true;
    }
    if (tok == QLatin1String("--cuda-path") || tok.startsWith(QLatin1String("--cuda-path=")) ||
        tok == QLatin1String("-nocudalib") || tok == QLatin1String("--no-cuda-lib") ||
        tok == QLatin1String("-xcuda")) {
      return true;
    }
    if (tok == QLatin1String("-x") && i + 1 < tokens.size() &&
        tokens.at(i + 1).compare(QLatin1String("cuda"), Qt::CaseInsensitive) == 0) {
      return true;
    }
    if ((tok.startsWith(QLatin1String("-I")) || tok.startsWith(QLatin1String("-isystem"))) &&
        tok.contains(QLatin1String("cuda"), Qt::CaseInsensitive)) {
      return true;
    }
    if ((tok == QLatin1String("-I") || tok == QLatin1String("-isystem")) && i + 1 < tokens.size() &&
        tokens.at(i + 1).contains(QLatin1String("cuda"), Qt::CaseInsensitive)) {
      return true;
    }
  }
  return false;
}

bool tokensHaveExplicitHipConfig(const QStringList& tokens) {
  for (int i = 0; i < tokens.size(); ++i) {
    const QString& tok = tokens.at(i);
    if (i == 0) {
      const QString base = QFileInfo(tok).fileName().toLower();
      if (base == QLatin1String("hipcc") || base == QLatin1String("amdclang++") ||
          base == QLatin1String("amdclang")) {
        return true;
      }
    }
    if (tok == QLatin1String("--hip-path") || tok.startsWith(QLatin1String("--hip-path=")) ||
        tok == QLatin1String("--rocm-path") || tok.startsWith(QLatin1String("--rocm-path=")) ||
        tok == QLatin1String("--rocm-device-lib-path") ||
        tok.startsWith(QLatin1String("--rocm-device-lib-path=")) ||
        tok == QLatin1String("-nogpulib") || tok == QLatin1String("-xhip")) {
      return true;
    }
    if (tok == QLatin1String("-x") && i + 1 < tokens.size() &&
        tokens.at(i + 1).compare(QLatin1String("hip"), Qt::CaseInsensitive) == 0) {
      return true;
    }
    if ((tok.startsWith(QLatin1String("-I")) || tok.startsWith(QLatin1String("-isystem"))) &&
        (tok.contains(QLatin1String("rocm"), Qt::CaseInsensitive) ||
         tok.contains(QLatin1String("/hip"), Qt::CaseInsensitive))) {
      return true;
    }
    if ((tok == QLatin1String("-I") || tok == QLatin1String("-isystem")) && i + 1 < tokens.size() &&
        (tokens.at(i + 1).contains(QLatin1String("rocm"), Qt::CaseInsensitive) ||
         tokens.at(i + 1).contains(QLatin1String("/hip"), Qt::CaseInsensitive))) {
      return true;
    }
  }
  return false;
}

bool parseCompileDbIntoCache(const QString& ccPath,
                             qint64 maxBytes,
                             ConfigCacheEntry& out) {
  const QFileInfo fi(ccPath);
  if (!fi.exists() || !fi.isFile() || fi.size() <= 0 || fi.size() > maxBytes) {
    return false;
  }
  QFile f(ccPath);
  if (!f.open(QIODevice::ReadOnly)) return false;
  const QByteArray raw = f.read(maxBytes + 1);
  if (raw.size() > maxBytes) return false;
  const QJsonDocument doc = QJsonDocument::fromJson(raw);
  if (!doc.isArray()) return false;

  out = ConfigCacheEntry{};
  out.mtimeMs = fi.lastModified().toMSecsSinceEpoch();
  out.fileSize = fi.size();
  out.contentHash = computeFastFileHash(ccPath, fi.size());

  for (const QJsonValue& val : doc.array()) {
    if (!val.isObject()) continue;
    const QJsonObject obj = val.toObject();
    const QString file = obj.value(QStringLiteral("file")).toString().trimmed();
    if (file.isEmpty()) continue;
    const QString dir = obj.value(QStringLiteral("directory")).toString().trimmed();
    const QString rawPath = QFileInfo(file).isAbsolute() ? file : QDir(dir).filePath(file);
    const QString normFile = normalizeLocalPath(rawPath);
    const GpuLanguageKind entryKind = GpuSdkDetector::gpuKindForFile(normFile);
    if (entryKind == GpuLanguageKind::None) continue;

    QStringList tokens;
    if (obj.contains(QStringLiteral("arguments")) && obj.value(QStringLiteral("arguments")).isArray()) {
      for (const QJsonValue& arg : obj.value(QStringLiteral("arguments")).toArray()) {
        if (arg.isString()) tokens.append(arg.toString());
      }
    } else {
      const QString cmd = obj.value(QStringLiteral("command")).toString();
      if (!cmd.isEmpty()) tokens = QProcess::splitCommand(cmd);
    }

    if (entryKind == GpuLanguageKind::Cuda && tokensHaveExplicitCudaConfig(tokens)) {
      out.cudaFiles.insert(normFile);
      out.anyCudaEntry = true;
    } else if (entryKind == GpuLanguageKind::Hip && tokensHaveExplicitHipConfig(tokens)) {
      out.hipFiles.insert(normFile);
      out.anyHipEntry = true;
    }
  }
  return true;
}

bool parseClangdConfigIntoCache(const QString& cfgPath,
                                qint64 maxBytes,
                                ConfigCacheEntry& out) {
  const QFileInfo fi(cfgPath);
  if (!fi.exists() || !fi.isFile() || fi.size() <= 0 || fi.size() > maxBytes) {
    return false;
  }
  QFile f(cfgPath);
  if (!f.open(QIODevice::ReadOnly)) return false;
  const QByteArray raw = f.read(maxBytes + 1);
  if (raw.size() > maxBytes) return false;
  const QString text = QString::fromUtf8(raw);

  out = ConfigCacheEntry{};
  out.mtimeMs = fi.lastModified().toMSecsSinceEpoch();
  out.fileSize = fi.size();
  out.contentHash = computeFastFileHash(cfgPath, fi.size());
  out.hasCudaConfig =
      text.contains(QLatin1String("--cuda-path"), Qt::CaseInsensitive) ||
      text.contains(QLatin1String("-nocudalib"), Qt::CaseInsensitive) ||
      text.contains(QLatin1String("cuda_runtime"), Qt::CaseInsensitive) ||
      text.contains(QLatin1String("-xcuda"), Qt::CaseInsensitive) ||
      text.contains(QLatin1String("-x cuda"), Qt::CaseInsensitive);
  out.hasHipConfig =
      text.contains(QLatin1String("--hip-path"), Qt::CaseInsensitive) ||
      text.contains(QLatin1String("--rocm-path"), Qt::CaseInsensitive) ||
      text.contains(QLatin1String("--rocm-device-lib-path"), Qt::CaseInsensitive) ||
      text.contains(QLatin1String("-nogpulib"), Qt::CaseInsensitive) ||
      text.contains(QLatin1String("hip_runtime"), Qt::CaseInsensitive) ||
      text.contains(QLatin1String("-xhip"), Qt::CaseInsensitive) ||
      text.contains(QLatin1String("-x hip"), Qt::CaseInsensitive);
  return true;
}

}  // namespace

GpuLanguageKind GpuSdkDetector::gpuKindForFile(const QString& filePath) {
  const QString ext = QFileInfo(filePath.trimmed()).suffix().toLower();
  if (ext == QLatin1String("cu") || ext == QLatin1String("cuh")) {
    return GpuLanguageKind::Cuda;
  }
  if (ext == QLatin1String("hip")) {
    return GpuLanguageKind::Hip;
  }
  return GpuLanguageKind::None;
}

CudaSdkProbeResult GpuSdkDetector::probeCudaSdk(const GpuSdkProbeOptions* optionsOverride) {
  auto& st = state();
  std::unique_lock lock(st.mutex);
  const bool useCache = (optionsOverride == nullptr);
  if (useCache && st.cudaCached) return st.cudaResult;
  const GpuSdkProbeOptions opts = effectiveOptionsLocked(st, optionsOverride);
  lock.unlock();

  QStringList candidates;
  auto addUnique = [&candidates](const QString& dir) {
    const QString cleaned = dir.trimmed();
    if (!cleaned.isEmpty() && !candidates.contains(cleaned)) candidates.append(cleaned);
  };
  addUnique(lookupEnv(opts, QStringLiteral("CUDA_PATH")));
  addUnique(lookupEnv(opts, QStringLiteral("CUDA_HOME")));
  addUnique(prefixFromExecutable(lookupExecutable(opts, QStringLiteral("nvcc"))));
  const QStringList baseDirs =
      opts.cudaCandidateDirs.has_value() ? *opts.cudaCandidateDirs : defaultCudaCandidateDirs();
  for (const QString& d : baseDirs) addUnique(d);

  CudaSdkProbeResult partial;
  CudaSdkProbeResult found;
  for (const QString& root : candidates) {
    const bool hdrs = hasCudaHeadersAt(root);
    const bool dev = hdrs ? hasCudaLibdeviceAt(root) : false;
    if (hdrs && dev) {
      found = CudaSdkProbeResult{true, true, root};
      break;
    }
    if (hdrs && !partial.hasHeaders) {
      partial = CudaSdkProbeResult{true, false, root};
    }
  }
  const CudaSdkProbeResult result = found.isUsableForClangd() ? found : partial;

  if (useCache) {
    std::scoped_lock wlock(st.mutex);
    st.cudaResult = result;
    st.cudaCached = true;
  }
  return result;
}

HipSdkProbeResult GpuSdkDetector::probeHipSdk(const GpuSdkProbeOptions* optionsOverride) {
  auto& st = state();
  std::unique_lock lock(st.mutex);
  const bool useCache = (optionsOverride == nullptr);
  if (useCache && st.hipCached) return st.hipResult;
  const GpuSdkProbeOptions opts = effectiveOptionsLocked(st, optionsOverride);
  lock.unlock();

  QStringList candidates;
  auto addUnique = [&candidates](const QString& dir) {
    const QString cleaned = dir.trimmed();
    if (!cleaned.isEmpty() && !candidates.contains(cleaned)) candidates.append(cleaned);
  };
  addUnique(lookupEnv(opts, QStringLiteral("HIP_PATH")));
  addUnique(lookupEnv(opts, QStringLiteral("ROCM_PATH")));
  addUnique(prefixFromExecutable(lookupExecutable(opts, QStringLiteral("hipcc"))));
  const QStringList baseDirs =
      opts.hipCandidateDirs.has_value() ? *opts.hipCandidateDirs : defaultHipCandidateDirs();
  for (const QString& d : baseDirs) addUnique(d);

  HipSdkProbeResult result;
  for (const QString& root : candidates) {
    if (hasHipHeadersAt(root)) {
      result = HipSdkProbeResult{true, root};
      break;
    }
  }

  if (useCache) {
    std::scoped_lock wlock(st.mutex);
    st.hipResult = result;
    st.hipCached = true;
  }
  return result;
}

bool GpuSdkDetector::hasExplicitProjectGpuConfig(GpuLanguageKind kind,
                                                 const QString& filePath,
                                                 const QString& workspaceRoot,
                                                 const QString& explicitCompileCommandsDir,
                                                 const GpuSdkProbeOptions* optionsOverride) {
  if (kind == GpuLanguageKind::None) return false;
  auto& st = state();
  GpuSdkProbeOptions opts;
  {
    std::scoped_lock lock(st.mutex);
    opts = effectiveOptionsLocked(st, optionsOverride);
  }

  const QString normFile = filePath.trimmed().isEmpty() ? QString() : normalizeLocalPath(filePath);
  const QString searchStart =
      !workspaceRoot.trimmed().isEmpty()
          ? workspaceRoot.trimmed()
          : (!normFile.isEmpty() ? QFileInfo(normFile).absolutePath() : QString());

  // 1. Check `compile_commands.json` (confined to workspaceRoot when set, invalidated on mtime/size).
  if (!searchStart.isEmpty()) {
    const QString ccDir =
        ClangdLspClient::discoverCompileCommandsDir(searchStart, explicitCompileCommandsDir);
    if (!ccDir.isEmpty()) {
      const QString ccPath = QDir(ccDir).filePath(QStringLiteral("compile_commands.json"));
      const bool confined = explicitCompileCommandsDir.trimmed().isEmpty()
                                ? isConfinedWithinRoot(ccPath, workspaceRoot)
                                : true;
      const QFileInfo ccInfo(ccPath);
      if (confined && ccInfo.exists() && ccInfo.isFile()) {
        const qint64 mtime = ccInfo.lastModified().toMSecsSinceEpoch();
        const qint64 sz = ccInfo.size();
        const std::uint64_t fastHash = computeFastFileHash(ccPath, sz);
        ConfigCacheEntry entry;
        bool cacheHit = false;
        {
          std::scoped_lock lock(st.mutex);
          const auto it = st.compileDbCache.constFind(ccPath);
          if (it != st.compileDbCache.constEnd() && it->mtimeMs == mtime && it->fileSize == sz &&
              it->contentHash == fastHash) {
            entry = *it;
            cacheHit = true;
          }
        }
        bool parsedOk = cacheHit;
        if (!cacheHit) {
          parsedOk = parseCompileDbIntoCache(ccPath, opts.maxCompileCommandsBytes, entry);
          if (parsedOk) {
            std::scoped_lock lock(st.mutex);
            st.compileDbCache.insert(ccPath, entry);
          }
        }
        if (parsedOk) {
          if (kind == GpuLanguageKind::Cuda) {
            const bool isHeader = QFileInfo(normFile).suffix().compare(QLatin1String("cuh"),
                                                                       Qt::CaseInsensitive) == 0;
            if (normFile.isEmpty() || isHeader) {
              if (entry.anyCudaEntry) return true;
            } else if (entry.cudaFiles.contains(normFile)) {
              return true;
            }
          } else if (kind == GpuLanguageKind::Hip) {
            if (normFile.isEmpty()) {
              if (entry.anyHipEntry) return true;
            } else if (entry.hipFiles.contains(normFile)) {
              return true;
            }
          }
        }
      }
    }
  }

  // 2. Check workspace `.clangd` ONLY in trusted workspaces, symlink-confined and size-bounded.
  if (!workspaceRoot.trimmed().isEmpty() && checkWorkspaceTrusted(opts, workspaceRoot)) {
    const QString cfgPath = QDir(workspaceRoot).filePath(QStringLiteral(".clangd"));
    const QFileInfo cfgInfo(cfgPath);
    if (cfgInfo.exists() && cfgInfo.isFile() && isConfinedWithinRoot(cfgPath, workspaceRoot)) {
      const qint64 mtime = cfgInfo.lastModified().toMSecsSinceEpoch();
      const qint64 sz = cfgInfo.size();
      const std::uint64_t fastHash = computeFastFileHash(cfgPath, sz);
      ConfigCacheEntry entry;
      bool cacheHit = false;
      {
        std::scoped_lock lock(st.mutex);
        const auto it = st.clangdCfgCache.constFind(cfgPath);
        if (it != st.clangdCfgCache.constEnd() && it->mtimeMs == mtime && it->fileSize == sz &&
            it->contentHash == fastHash) {
          entry = *it;
          cacheHit = true;
        }
      }
      bool parsedOk = cacheHit;
      if (!cacheHit) {
        parsedOk = parseClangdConfigIntoCache(cfgPath, opts.maxClangdConfigBytes, entry);
        if (parsedOk) {
          std::scoped_lock lock(st.mutex);
          st.clangdCfgCache.insert(cfgPath, entry);
        }
      }
      if (parsedOk) {
        if (kind == GpuLanguageKind::Cuda && entry.hasCudaConfig) return true;
        if (kind == GpuLanguageKind::Hip && entry.hasHipConfig) return true;
      }
    }
  }

  return false;
}

bool GpuSdkDetector::isGpuFileClangdEnabled(GpuLanguageKind kind,
                                            const QString& filePath,
                                            const QString& workspaceRoot,
                                            const QString& explicitCompileCommandsDir,
                                            const GpuSdkProbeOptions* optionsOverride) {
  if (kind == GpuLanguageKind::None) return false;
  if (kind == GpuLanguageKind::Cuda) {
    if (probeCudaSdk(optionsOverride).isUsableForClangd()) return true;
    return hasExplicitProjectGpuConfig(kind, filePath, workspaceRoot, explicitCompileCommandsDir,
                                       optionsOverride);
  }
  if (kind == GpuLanguageKind::Hip) {
    if (probeHipSdk(optionsOverride).isUsableForClangd()) return true;
    return hasExplicitProjectGpuConfig(kind, filePath, workspaceRoot, explicitCompileCommandsDir,
                                       optionsOverride);
  }
  return false;
}

QString GpuSdkDetector::formatSkipHint(GpuLanguageKind kind, const QString& filePath) {
  const QString base = QFileInfo(filePath.trimmed()).fileName();
  const QString name = base.isEmpty() ? filePath : base;
  if (kind == GpuLanguageKind::Cuda) {
    return QStringLiteral(
               "CUDA SDK not detected; clangd skipped for %1 (add compile_commands.json or .clangd to enable).")
        .arg(name);
  }
  if (kind == GpuLanguageKind::Hip) {
    return QStringLiteral(
               "ROCm/HIP SDK not detected; clangd skipped for %1 (add compile_commands.json or .clangd to enable).")
        .arg(name);
  }
  return {};
}

bool GpuSdkDetector::recordAndLogSkipOnce(GpuLanguageKind kind,
                                          const QString& filePath,
                                          const QString& workspaceRoot) {
  if (kind == GpuLanguageKind::None) return false;
  const QString rawRoot =
      !workspaceRoot.trimmed().isEmpty() ? workspaceRoot.trimmed() : QFileInfo(filePath).absolutePath();
  const QFileInfo ri(rawRoot);
  const QString canonRoot =
      !ri.canonicalFilePath().isEmpty() ? ri.canonicalFilePath() : normalizeLocalPath(rawRoot);
  const QString key = canonRoot + QLatin1Char('|') +
                      ((kind == GpuLanguageKind::Cuda) ? QStringLiteral("cuda") : QStringLiteral("hip"));
  {
    auto& st = state();
    std::scoped_lock lock(st.mutex);
    if (st.loggedSkips.contains(key)) return false;
    st.loggedSkips.insert(key);
  }
  const QString hint = formatSkipHint(kind, filePath);
  qInfo().noquote() << QStringLiteral("[gridlock][lsp]") << hint;
  return true;
}

void GpuSdkDetector::invalidateCache() {
  auto& st = state();
  std::scoped_lock lock(st.mutex);
  st.cudaCached = false;
  st.cudaResult = {};
  st.hipCached = false;
  st.hipResult = {};
  st.compileDbCache.clear();
  st.clangdCfgCache.clear();
}

void GpuSdkDetector::setProbeOptionsForTesting(std::optional<GpuSdkProbeOptions> options) {
  auto& st = state();
  std::scoped_lock lock(st.mutex);
  st.testOptions = std::move(options);
  st.cudaCached = false;
  st.hipCached = false;
  st.compileDbCache.clear();
  st.clangdCfgCache.clear();
}

void GpuSdkDetector::resetSkipLogDedupeForTesting() {
  auto& st = state();
  std::scoped_lock lock(st.mutex);
  st.loggedSkips.clear();
}

}  // namespace gridlock::core
