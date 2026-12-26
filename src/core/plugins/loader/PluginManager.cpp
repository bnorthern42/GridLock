/**
 * @file PluginManager.cpp
 * @brief Shared-library discovery, SHA-256 workspace trust gating, ABI v2.0 enforcement, and lifecycle dispatch.
 */

#include "PluginManager.hpp"

#include "PluginManifestParser.hpp"
#include "../../FileColorHighlightService.hpp"
#include "../../utils/ErrorLog.hpp"

#ifdef __linux__
#include <elf.h>
#ifndef STB_GNU_UNIQUE
#define STB_GNU_UNIQUE 10
#endif
#endif

#ifndef _WIN32
#include <sys/stat.h>
#endif

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <exception>
#include <utility>

#include <QCryptographicHash>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QIODevice>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSaveFile>
#include <QSettings>

#include "../../hpc/gdb/GdbRankCoordinator.hpp"
#include "../../managers/ConfigManager.hpp"

namespace gridlock::core::plugins {

namespace {

QString safeUtf8(const char* raw) { return (raw != nullptr) ? QString::fromUtf8(raw).trimmed() : QString(); }

bool isWorldWritablePosix(const QString& path) {
#ifndef _WIN32
  struct stat st{};
  return (::stat(QFile::encodeName(path).constData(), &st) != 0) || ((st.st_mode & 002) != 0);
#else
  Q_UNUSED(path);
  return false;
#endif
}

LoadedPluginInfo makeStatusInfo(const QString& id, const QString& name, const QString& path,
                                const QString& sha256Hex, PluginScope scope, bool trusted,
                                const QString& error = QString()) {
  LoadedPluginInfo info = {};
  info.id = id; info.name = name; info.libraryPath = path; info.sha256Hex = sha256Hex;
  info.scope = scope; info.trusted = trusted; info.enabled = false; info.errorMessage = error;
  return info;
}

struct ProvenanceTables {
  QVector<PluginLockEntry> locks;
  QVector<PluginManifestEntry> userManifest;
  QVector<PluginManifestEntry> wsManifest;

  static ProvenanceTables loadFromDisk() {
    ProvenanceTables t;
    (void)PluginManifest::loadLockFile(PluginManifest::userLockFilePath(), &t.locks, nullptr);
    (void)PluginManifest::loadManifestFile(PluginManifest::userManifestPath(), &t.userManifest, nullptr);
    if (const QString wsPath = PluginManifest::workspaceManifestPath(); !wsPath.isEmpty()) {
      (void)PluginManifest::loadManifestFile(wsPath, &t.wsManifest, nullptr);
    }
    return t;
  }
};

struct UserGlobalVerification {
  bool allowed = true;
  QString errorMessage;
};

UserGlobalVerification verifyUserGlobalBinary(const QString& canonicalPath,
                                              const QString& binName,
                                              const QString& binStem,
                                              const QString& sha256Hex) {
  const QString userPluginsRaw = QDir::cleanPath(ConfigManager::configDirectory() + QStringLiteral("/plugins"));
  const QFileInfo userPluginsFi(userPluginsRaw);
  const QString userPluginsCanon =
      !userPluginsFi.canonicalFilePath().isEmpty() ? userPluginsFi.canonicalFilePath() : QDir::cleanPath(userPluginsFi.absoluteFilePath());
  const QString userPluginsPrefix =
      userPluginsCanon.endsWith(QLatin1Char('/')) ? userPluginsCanon : (userPluginsCanon + QLatin1Char('/'));
  if (userPluginsCanon.isEmpty() || !canonicalPath.startsWith(userPluginsPrefix)) {
    return {};
  }

  const QString lockPath = PluginManifest::userLockFilePath();
  const PluginLockFileInspection lockInsp = PluginManifest::inspectLockFile(lockPath);
  if (lockInsp.exists && !lockInsp.validToml) {
    return {false, QStringLiteral("Rejected UserGlobal plugin '%1': invalid lockfile '%2' (%3)")
                       .arg(binName, lockPath, lockInsp.errorMessage)};
  }

  QVector<const PluginLockEntry*> matchedEntries;
  for (const PluginLockEntry& entry : lockInsp.entries) {
    if (entry.scope != QLatin1String("global")) continue;
    if (entry.binaryName.isEmpty() || entry.binaryName.contains(QLatin1Char('\\')) ||
        entry.binaryName.contains(QStringLiteral("..")) || QDir::isAbsolutePath(entry.binaryName)) {
      continue;
    }
    const QString expectedClean = QDir::cleanPath(QDir(userPluginsCanon).filePath(entry.binaryName));
    const QString expectedCanon = QFileInfo(expectedClean).canonicalFilePath();
    if (expectedClean == canonicalPath || (!expectedCanon.isEmpty() && expectedCanon == canonicalPath)) {
      matchedEntries.append(&entry);
    }
  }

  if (!matchedEntries.isEmpty()) {
    for (const PluginLockEntry* entry : matchedEntries) {
      if (!PluginManifest::isValidSha256Hex(entry->binarySha256)) {
        return {false, QStringLiteral("Rejected UserGlobal plugin '%1': empty or malformed binary_sha256 in lockfile '%2'")
                           .arg(binName, lockPath)};
      }
      if (!PluginManifest::constantTimeHexEquals(entry->binarySha256, sha256Hex)) {
        return {false, QStringLiteral("Rejected UserGlobal plugin '%1': SHA-256 mismatch (expected %2..., actual %3...; lockfile '%4')")
                           .arg(binName, entry->binarySha256.left(12), sha256Hex.left(12), lockPath)};
      }
    }
    return {};
  }

  if (lockInsp.exists && lockInsp.hasMalformedEntry) {
    return {false, QStringLiteral("Rejected UserGlobal plugin '%1': malformed entry in lockfile '%2'")
                       .arg(binName, lockPath)};
  }

  const QString userManifestPath = PluginManifest::userManifestPath();
  if (QFileInfo::exists(userManifestPath)) {
    QVector<PluginManifestEntry> userManifest;
    QString manErr;
    if (!PluginManifest::loadManifestFile(userManifestPath, &userManifest, &manErr)) {
      return {false, QStringLiteral("Rejected UserGlobal plugin '%1': failed to parse manifest '%2' (%3)")
                         .arg(binName, userManifestPath, manErr)};
    }
    for (const PluginManifestEntry& mf : userManifest) {
      if (!mf.repoSlug.isEmpty() &&
          (binStem == mf.repoSlug || binStem == QStringLiteral("lib") + mf.repoSlug)) {
        return {false, QStringLiteral("Rejected UserGlobal plugin '%1': declared in '%2' but missing verified binary_sha256 in lockfile '%3'")
                           .arg(binName, userManifestPath, lockPath)};
      }
    }
  }

  return {};
}

void resolveInfoProvenance(LoadedPluginInfo& info, const ProvenanceTables& tables) {
  info.gitCommitSha.clear();
  info.gitCommitShort.clear();
  info.gitRepo.clear();
  info.gitRef.clear();
  info.buildSystem.clear();
  if (info.libraryPath.isEmpty() || !PluginManifest::isValidSha256Hex(info.sha256Hex)) return;

  const QFileInfo binFi(info.libraryPath);
  const QString binName = binFi.fileName();
  const QString scopeTok = PluginManifest::scopeToString(info.scope);
  const PluginLockEntry* matchedLock = nullptr;

  // Require an exact constant-time SHA-256 match within the same scope; never trust binaryName-only matches.
  for (int pass = 0; pass < 2 && matchedLock == nullptr; ++pass) {
    for (const PluginLockEntry& cand : tables.locks) {
      if (cand.scope != scopeTok) continue;
      if (!PluginManifest::constantTimeHexEquals(cand.binarySha256, info.sha256Hex)) continue;
      if (pass == 0 && !binName.isEmpty() && cand.binaryName == binName) {
        matchedLock = &cand;
        break;
      }
      if (pass == 1) {
        matchedLock = &cand;
        break;
      }
    }
  }

  if (matchedLock == nullptr) return;

  info.gitCommitSha = matchedLock->commitSha;
  info.gitCommitShort = matchedLock->commitSha.left(7);
  info.gitRepo = matchedLock->repo;
  info.gitRef = matchedLock->ref;
  info.buildSystem = QStringLiteral("auto");

  const auto& primaryManifest = (info.scope == PluginScope::Workspace) ? tables.wsManifest : tables.userManifest;
  const auto& secondaryManifest = (info.scope == PluginScope::Workspace) ? tables.userManifest : tables.wsManifest;
  auto matchManifest = [&](const QVector<PluginManifestEntry>& manifest) -> const PluginManifestEntry* {
    for (const PluginManifestEntry& entry : manifest) {
      if (entry.normalizedUrl == matchedLock->repo) return &entry;
    }
    return nullptr;
  };

  const PluginManifestEntry* mf = matchManifest(primaryManifest);
  if (mf == nullptr) mf = matchManifest(secondaryManifest);
  if (mf != nullptr) {
    if (!mf->ref.isEmpty()) info.gitRef = mf->ref;
    info.buildSystem = mf->build.isEmpty() ? QStringLiteral("auto") : mf->build;
  }
}

QString formatLoadDiagnostic(const LoadedPluginInfo& info) {
  const QString title = info.name.isEmpty() ? info.id : info.name;
  QString diag = QStringLiteral("Loaded %1").arg(title);
  if (!info.version.isEmpty()) diag += QStringLiteral(" %1").arg(info.version);
  if (!info.gitCommitShort.isEmpty()) diag += QStringLiteral(" (%1)").arg(info.gitCommitShort);
  diag += QStringLiteral(" [ABI %1.%2]").arg(info.abiMajor).arg(info.abiMinor);
  return diag;
}

template <typename Fn>
void invokePluginHook(const char* hookName, const QString& pluginId, Fn&& fn) noexcept {
  try {
    fn();
  } catch (const std::exception& e) {
    qWarning() << "[Plugins] Exception in" << hookName << "for" << pluginId << ":" << e.what();
  } catch (...) {
    qWarning() << "[Plugins] Unknown exception in" << hookName << "for" << pluginId;
  }
}

}  // namespace

PluginManager::PluginManager(gridlock::GdbRankCoordinator* coordinator, QObject* parent)
    : QObject(parent), m_bridge(coordinator, this) {
  m_bridge.setCallbackScopeHook([this](bool entering) { if (entering) ++m_callbackDepth; else leaveCallbackScope(); });
  setCoordinator(coordinator);
}

PluginManager::~PluginManager() {
  emit aboutToDestroy();
  m_inDestructor = true; m_bridge.setCallbackScopeHook(nullptr);
  m_pendingDiscoverAndLoad = false; m_pendingUnloadAll = false; m_callbackDepth = 0;
  unloadAll();
}

void PluginManager::leaveCallbackScope() {
  if (m_callbackDepth > 0) --m_callbackDepth;
  if (m_callbackDepth != 0 || m_inDestructor) return;
  if (m_pendingDiscoverAndLoad) {
    m_pendingDiscoverAndLoad = false; m_pendingUnloadAll = false; (void)discoverAndLoad();
  } else if (m_pendingUnloadAll) {
    m_pendingUnloadAll = false; unloadAll();
  }
}

void PluginManager::setCoordinator(gridlock::GdbRankCoordinator* coordinator) {
  if (m_stopConn) QObject::disconnect(m_stopConn);
  m_coordinator = coordinator; m_bridge.setCoordinator(coordinator);
  if (coordinator == nullptr) return;
  m_stopConn = QObject::connect(
      coordinator, &::IBackendCoordinator::rankStopped, this,
      [this](int rankId, int threadId, const QString& reason, const QString& file,
             int line, const QString& func, uint64_t pc) {
        const QByteArray reasonUtf8 = reason.isEmpty() ? QByteArrayLiteral("stopped") : reason.toUtf8();
        const QByteArray fileUtf8 = file.toUtf8(), funcUtf8 = func.toUtf8();
        GridLockStopInfo info = {};
        info.struct_size = static_cast<uint32_t>(sizeof(GridLockStopInfo));
        info.abi_major = GRIDLOCK_PLUGIN_ABI_MAJOR; info.abi_minor = GRIDLOCK_PLUGIN_ABI_MINOR;
        info.rank = static_cast<int32_t>(rankId);
        info.thread_id = static_cast<int32_t>(threadId > 0 ? threadId : (rankId + 1));
        info.line = static_cast<int32_t>(line);
        info.frame_level = 0;
        info.pc_address = pc;
        info.reason_utf8 = reasonUtf8.constData();
        info.file_utf8 = fileUtf8.isEmpty() ? nullptr : fileUtf8.constData();
        info.function_utf8 = funcUtf8.isEmpty() ? nullptr : funcUtf8.constData();
        notifyRankStopped(info);
      });
}

bool PluginManager::hasSharedLibrarySuffix(const QString& fileName) {
#if defined(Q_OS_WIN)
  return fileName.endsWith(QStringLiteral(".dll"), Qt::CaseInsensitive);
#elif defined(Q_OS_MACOS) || defined(Q_OS_DARWIN)
  return fileName.endsWith(QStringLiteral(".dylib"), Qt::CaseInsensitive);
#else
  return fileName.endsWith(QStringLiteral(".so"), Qt::CaseInsensitive);
#endif
}

QString PluginManager::computeFileSha256Hex(const QString& filePath) {
  return PluginManifest::computeFileSha256Hex(filePath);
}

QStringList PluginManager::searchDirectories() const {
  QStringList dirs = {QDir::cleanPath(ConfigManager::configDirectory() + QStringLiteral("/plugins"))};
  const QString wsRoot = ConfigManager::instance().workspacePath().trimmed();
  if (!wsRoot.isEmpty()) {
    const QString wsPlugins = QDir::cleanPath(wsRoot + QStringLiteral("/.gridlock/plugins"));
    if (!dirs.contains(wsPlugins)) dirs.append(wsPlugins);
  }
  return dirs;
}

PluginScope PluginManager::inferScopeForPath(const QString& canonicalPath) const {
  const QString wsRoot = ConfigManager::instance().workspacePath().trimmed();
  if (wsRoot.isEmpty()) return PluginScope::UserGlobal;
  const QFileInfo wsInfo(wsRoot + QStringLiteral("/.gridlock/plugins"));
  const QString wsCanon = !wsInfo.canonicalFilePath().isEmpty() ? wsInfo.canonicalFilePath() : QDir::cleanPath(wsInfo.absoluteFilePath());
  const QString prefix = wsCanon.endsWith(QLatin1Char('/')) ? wsCanon : (wsCanon + QLatin1Char('/'));
  return canonicalPath.startsWith(prefix) ? PluginScope::Workspace : PluginScope::UserGlobal;
}

int PluginManager::discoverAndLoad() {
  if (m_callbackDepth > 0) { m_pendingDiscoverAndLoad = true; return 0; }
  unloadAll();
  ScopedCallbackDepth depthGuard(this);
  QStringList seenCanonicalPaths;
  int activeCount = 0;
  m_deferMetadataSync = true;
  const QString userRootClean = QDir::cleanPath(ConfigManager::configDirectory() + QStringLiteral("/plugins"));
  for (const QString& dirPath : searchDirectories()) {
    if (m_pendingUnloadAll || m_pendingDiscoverAndLoad) break;
    QDir dir(dirPath);
    if (!dir.exists() || isWorldWritablePosix(dirPath)) continue;
    const QString canonicalRoot = QFileInfo(dirPath).canonicalFilePath();
    if (canonicalRoot.isEmpty()) continue;
    const QString rootPrefix = canonicalRoot.endsWith(QLatin1Char('/')) ? canonicalRoot : (canonicalRoot + QLatin1Char('/'));
    const PluginScope scope = (QDir::cleanPath(dirPath) == userRootClean) ? PluginScope::UserGlobal : PluginScope::Workspace;
    for (const QFileInfo& fi : dir.entryInfoList(QDir::Files | QDir::Readable, QDir::Name | QDir::IgnoreCase)) {
      if (m_pendingUnloadAll || m_pendingDiscoverAndLoad) break;
      if (!hasSharedLibrarySuffix(fi.fileName())) continue;
      const QString canonical = fi.canonicalFilePath();
      if (canonical.isEmpty() || !canonical.startsWith(rootPrefix)) {
        m_pluginInfos.append(makeStatusInfo(fi.completeBaseName(), fi.fileName(), fi.absoluteFilePath(),
                                            QString(), scope, false, QStringLiteral("Rejected symlink escaping plugin directory")));
        continue;
      }
      if (seenCanonicalPaths.contains(canonical)) continue;
      seenCanonicalPaths.append(canonical);
      if (loadPluginInternal(canonical, scope)) ++activeCount;
    }
  }
  m_deferMetadataSync = false;
  flushMetadataCache();
  emit pluginsChanged();
  return activeCount;
}

PluginManager::LocalRecompileSummary PluginManager::recompileAndReloadLocalPlugins() {
  LocalRecompileSummary summary;
  if (m_callbackDepth > 0) {
    summary.loadedCount = -1;
    summary.messages.append(QStringLiteral("Refused recompile/reload while a plugin callback is active on the stack."));
    return summary;
  }

  auto locateIncludeDir = []() -> QString {
#ifdef GRIDLOCK_PLAYGROUND_INCLUDE_DIR
    if (QFileInfo::exists(QDir(QStringLiteral(GRIDLOCK_PLAYGROUND_INCLUDE_DIR))
                              .filePath(QStringLiteral("gridlock/plugin_api.h")))) {
      return QStringLiteral(GRIDLOCK_PLAYGROUND_INCLUDE_DIR);
    }
#endif
    const QString appDir = QCoreApplication::applicationDirPath();
    for (const QString& cand : {
             QDir(appDir).filePath(QStringLiteral("../include")),
             QDir(appDir).filePath(QStringLiteral("include")),
             QDir::current().filePath(QStringLiteral("include")),
             QStringLiteral("/usr/local/include"),
             QStringLiteral("/usr/include"),
         }) {
      if (QFileInfo::exists(QDir(cand).filePath(QStringLiteral("gridlock/plugin_api.h")))) {
        return cand;
      }
    }
    return {};
  };

  const QString incDir = locateIncludeDir();
  const QString userRootClean = QDir::cleanPath(ConfigManager::configDirectory() + QStringLiteral("/plugins"));
#if defined(Q_OS_WIN)
  const QString sharedSuffix = QStringLiteral(".dll");
#elif defined(Q_OS_MACOS) || defined(Q_OS_DARWIN)
  const QString sharedSuffix = QStringLiteral(".dylib");
#else
  const QString sharedSuffix = QStringLiteral(".so");
#endif

  // Unload active shared libraries first so old MCP registrations are purged and dlopen picks up rebuilt inodes.
  unloadAll();

  if (!incDir.isEmpty()) {
    for (const QString& dirPath : searchDirectories()) {
      QDir dir(dirPath);
      if (!dir.exists() || isWorldWritablePosix(dirPath)) continue;
      const QString canonicalRoot = QFileInfo(dirPath).canonicalFilePath();
      if (canonicalRoot.isEmpty()) continue;
      const QString rootPrefix =
          canonicalRoot.endsWith(QLatin1Char('/')) ? canonicalRoot : (canonicalRoot + QLatin1Char('/'));
      const bool isUserGlobal = (QDir::cleanPath(dirPath) == userRootClean);

      for (const QFileInfo& fi : dir.entryInfoList(
               {QStringLiteral("*.c")}, QDir::Files | QDir::Readable, QDir::Name | QDir::IgnoreCase)) {
        const QString srcCanon = fi.canonicalFilePath();
        if (srcCanon.isEmpty() || !srcCanon.startsWith(rootPrefix)) continue;

        const QString stem = fi.completeBaseName();
        const QString libPrefixed = dir.filePath(QStringLiteral("lib") + stem + sharedSuffix);
        const QString plainOut = dir.filePath(stem + sharedSuffix);
        const QString targetSo = QFileInfo::exists(libPrefixed) ? libPrefixed : plainOut;

        if (!isUserGlobal) {
          const QString wsRoot = ConfigManager::instance().workspacePath().trimmed();
          if (wsRoot.isEmpty() || !ConfigManager::instance().isWorkspaceTrusted(wsRoot)) {
            continue;
          }
          const QString oldSha = QFileInfo::exists(targetSo) ? computeFileSha256Hex(targetSo) : QString();
          if (oldSha.isEmpty() || !ConfigManager::instance().isWorkspacePluginTrusted(targetSo, oldSha)) {
            continue;
          }
        }

        const QString tmpOut = targetSo + QStringLiteral(".recompile.tmp");
        QFile::remove(tmpOut);
        QProcess cc;
        cc.start(QStringLiteral("cc"),
                 {QStringLiteral("-std=c99"), QStringLiteral("-shared"), QStringLiteral("-fPIC"),
                  QStringLiteral("-Wall"), QStringLiteral("-Wextra"),
                  QStringLiteral("-I") + incDir, srcCanon, QStringLiteral("-o"), tmpOut});
        if (!cc.waitForFinished(15000)) {
          cc.kill();
          (void)cc.waitForFinished(500);
          QFile::remove(tmpOut);
          ++summary.failedCount;
          summary.messages.append(QStringLiteral("Timed out recompiling %1").arg(fi.fileName()));
          continue;
        }
        if (cc.exitStatus() != QProcess::NormalExit || cc.exitCode() != 0) {
          const QString err = QString::fromUtf8(cc.readAllStandardError()).trimmed();
          QFile::remove(tmpOut);
          ++summary.failedCount;
          summary.messages.append(QStringLiteral("Failed to compile %1: %2").arg(fi.fileName(), err));
          continue;
        }
        QFile::remove(targetSo);
        if (!QFile::rename(tmpOut, targetSo)) {
          QFile::remove(tmpOut);
          ++summary.failedCount;
          summary.messages.append(QStringLiteral("Failed to install rebuilt %1").arg(QFileInfo(targetSo).fileName()));
          continue;
        }
        ++summary.recompiledCount;
        summary.messages.append(QStringLiteral("Recompiled %1 -> %2")
                                    .arg(fi.fileName(), QFileInfo(targetSo).fileName()));
      }
    }
  }

  summary.loadedCount = discoverAndLoad();
  return summary;
}

void PluginManager::cachePluginMetadata(const QString& canonicalPath, const LoadedPluginInfo& info) {
  if (canonicalPath.isEmpty() || info.id.isEmpty()) return;
  m_pathMetadataCache.insert(canonicalPath, info);
  m_dirtyMetadataCache.insert(canonicalPath, info);
  if (!m_deferMetadataSync) flushMetadataCache();
}

void PluginManager::flushMetadataCache() {
  if (m_dirtyMetadataCache.isEmpty()) return;
  const QString cachePath = ConfigManager::pluginCachePath();
  QJsonObject root;
  {
    QFile existing(cachePath);
    if (existing.open(QIODevice::ReadOnly)) {
      const QJsonDocument doc = QJsonDocument::fromJson(existing.readAll());
      if (doc.isObject()) root = doc.object();
    }
  }
  for (auto it = m_dirtyMetadataCache.cbegin(); it != m_dirtyMetadataCache.cend(); ++it) {
    if (it.value().id.isEmpty()) continue;
    QJsonObject entry;
    entry.insert(QStringLiteral("library_path"), it.key());
    entry.insert(QStringLiteral("name"), it.value().name);
    entry.insert(QStringLiteral("version"), it.value().version);
    entry.insert(QStringLiteral("description"), it.value().description);
    entry.insert(QStringLiteral("abi_major"), static_cast<int>(it.value().abiMajor));
    entry.insert(QStringLiteral("abi_minor"), static_cast<int>(it.value().abiMinor));
    root.insert(it.value().id, entry);
  }
  QDir().mkpath(QFileInfo(cachePath).absolutePath());
  QSaveFile sf(cachePath);
  if (sf.open(QIODevice::WriteOnly | QIODevice::Text)) {
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (sf.write(bytes) == bytes.size()) (void)sf.commit();
  }
  m_dirtyMetadataCache.clear();
}

bool PluginManager::lookupCachedMetadata(const QString& canonicalPath, LoadedPluginInfo* outInfo) const {
  if (m_pathMetadataCache.contains(canonicalPath)) { *outInfo = m_pathMetadataCache.value(canonicalPath); return true; }
  QFile f(ConfigManager::pluginCachePath());
  if (!f.open(QIODevice::ReadOnly)) return false;
  const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
  if (!doc.isObject()) return false;
  const QJsonObject root = doc.object();
  for (auto it = root.constBegin(); it != root.constEnd(); ++it) {
    if (!it.value().isObject()) continue;
    const QJsonObject obj = it.value().toObject();
    if (obj.value(QStringLiteral("library_path")).toString() == canonicalPath) {
      outInfo->id = it.key();
      outInfo->name = obj.value(QStringLiteral("name")).toString();
      outInfo->version = obj.value(QStringLiteral("version")).toString();
      outInfo->description = obj.value(QStringLiteral("description")).toString();
      outInfo->libraryPath = canonicalPath;
      outInfo->abiMajor = static_cast<uint32_t>(obj.value(QStringLiteral("abi_major")).toInt(2));
      outInfo->abiMinor = static_cast<uint32_t>(obj.value(QStringLiteral("abi_minor")).toInt(0));
      return true;
    }
  }
  return false;
}

void PluginManager::populateProvenance(LoadedPluginInfo& info) const {
  resolveInfoProvenance(info, ProvenanceTables::loadFromDisk());
}

bool PluginManager::refreshInstalledLockMetadata() {
  const ProvenanceTables tables = ProvenanceTables::loadFromDisk();
  bool anyShaChanged = false;
  for (LoadedPluginInfo& info : m_pluginInfos) {
    if (info.libraryPath.isEmpty()) continue;
    const QString diskSha = computeFileSha256Hex(info.libraryPath);
    if (!diskSha.isEmpty() && diskSha != info.sha256Hex) {
      info.sha256Hex = diskSha;
      info.requiresRestart = true;
      anyShaChanged = true;
      if (info.scope == PluginScope::Workspace) {
        info.trusted = ConfigManager::instance().isWorkspacePluginTrusted(info.libraryPath, diskSha);
      } else {
        const QFileInfo binFi(info.libraryPath);
        const UserGlobalVerification ver =
            verifyUserGlobalBinary(info.libraryPath, binFi.fileName(), binFi.completeBaseName(), diskSha);
        info.trusted = ver.allowed;
        if (!ver.allowed) info.errorMessage = ver.errorMessage;
      }
    }
    resolveInfoProvenance(info, tables);
  }
  if (anyShaChanged) setProperty("gl_restart_required", true);
  emit pluginsChanged();
  return anyShaChanged;
}

bool PluginManager::hasGnuUniqueSymbols(const QString& canonicalSoPath) {
#ifdef __linux__
  QFile f(canonicalSoPath);
  if (!f.open(QIODevice::ReadOnly)) return false;
  const QByteArray buf = f.readAll();
  const auto* raw = reinterpret_cast<const unsigned char*>(buf.constData());
  const size_t len = static_cast<size_t>(buf.size());
  if (len < sizeof(Elf64_Ehdr) || std::memcmp(raw, ELFMAG, SELFMAG) != 0) return false;
  if (raw[EI_CLASS] == ELFCLASS64 && raw[EI_DATA] == ELFDATA2LSB) {
    Elf64_Ehdr eh = {};
    std::memcpy(&eh, raw, sizeof(eh));
    if (eh.e_shoff == 0 || eh.e_shentsize < sizeof(Elf64_Shdr) || eh.e_shoff > len ||
        static_cast<uint64_t>(eh.e_shnum) * eh.e_shentsize > len - eh.e_shoff) return false;
    for (uint16_t i = 0; i < eh.e_shnum; ++i) {
      Elf64_Shdr sh = {};
      std::memcpy(&sh, raw + eh.e_shoff + static_cast<size_t>(i) * eh.e_shentsize, sizeof(sh));
      if (sh.sh_type != SHT_DYNSYM || sh.sh_entsize < sizeof(Elf64_Sym) ||
          sh.sh_offset > len || sh.sh_size > len - sh.sh_offset) continue;
      for (uint64_t off = 0; off <= sh.sh_size && (sh.sh_size - off) >= sizeof(Elf64_Sym);) {
        Elf64_Sym sym = {};
        std::memcpy(&sym, raw + sh.sh_offset + off, sizeof(sym));
        if (sym.st_shndx != SHN_UNDEF && ELF64_ST_BIND(sym.st_info) == STB_GNU_UNIQUE) return true;
        if (sh.sh_size - off < sh.sh_entsize) break;
        off += sh.sh_entsize;
      }
    }
  }
  return false;
#elif !defined(_WIN32)
  QProcess proc;
  proc.start(QStringLiteral("nm"),
             {QStringLiteral("-D"), QStringLiteral("--defined-only"), QStringLiteral("--"), canonicalSoPath});
  if (!proc.waitForFinished(3000)) {
    proc.kill();
    (void)proc.waitForFinished(500);
    return false;
  }
  if (proc.exitCode() != 0) return false;
  for (const QByteArray& line : proc.readAllStandardOutput().split('\n')) {
    const QList<QByteArray> cols = line.simplified().split(' ');
    if (cols.size() >= 2 && cols.at(1) == QByteArrayLiteral("u")) return true;
  }
  return false;
#else
  Q_UNUSED(canonicalSoPath);
  return false;
#endif
}

bool PluginManager::hasLoadedGnuUniquePlugins() const {
  for (const QString& pinned : m_pinnedGnuUniquePaths) {
    if (QFileInfo::exists(pinned)) return true;
  }
  return std::any_of(m_activePlugins.cbegin(), m_activePlugins.cend(),
                     [](const ActivePluginHandle& h) { return hasGnuUniqueSymbols(h.libraryPath); });
}

int PluginManager::activeCoordinatorRankCount() const {
  return m_coordinator ? m_coordinator->processCount() : 0;
}

int PluginManager::hotReloadPlugins(int activeSessionRankCount) {
  if (m_callbackDepth > 0) return -1;
  setProperty("gl_restart_required", false);
  setProperty("gl_gnu_unique_warning", false);
  const int loaded = discoverAndLoad();
  for (LoadedPluginInfo& info : m_pluginInfos) info.requiresRestart = false;
  if (activeSessionRankCount > 0) notifySessionStarted(static_cast<int32_t>(activeSessionRankCount));
  return loaded;
}

bool PluginManager::loadPluginFromPath(const QString& libraryPath) {
  const QFileInfo fi(libraryPath);
  const QString canonical = fi.canonicalFilePath().isEmpty() ? fi.absoluteFilePath() : fi.canonicalFilePath();
  return loadPluginInternal(canonical, inferScopeForPath(canonical));
}

bool PluginManager::loadPluginInternal(const QString& libraryPath, PluginScope scope) {
  (void)FileColorHighlightService::instance();
  const QFileInfo fi(libraryPath);
  const QString canonical = fi.canonicalFilePath();
  auto upsertInfo = [this](LoadedPluginInfo info) {
    populateProvenance(info);
    for (auto& existing : m_pluginInfos) if (existing.libraryPath == info.libraryPath) { existing = info; return info; }
    m_pluginInfos.append(info);
    return info;
  };
  if (canonical.isEmpty() || !fi.exists() || !fi.isFile()) {
    upsertInfo(makeStatusInfo(fi.completeBaseName(), fi.fileName(),
                              canonical.isEmpty() ? fi.absoluteFilePath() : canonical, QString(), scope, false,
                              QStringLiteral("Rejected missing or non-regular plugin binary")));
    return false;
  }
  if (isWorldWritablePosix(canonical)) {
    upsertInfo(makeStatusInfo(fi.completeBaseName(), fi.fileName(), canonical, QString(), scope, false,
                              QStringLiteral("Rejected world-writable plugin binary")));
    return false;
  }

  const QString sha256Hex = computeFileSha256Hex(canonical);
  if (!PluginManifest::isValidSha256Hex(sha256Hex)) {
    upsertInfo(makeStatusInfo(fi.completeBaseName(), fi.fileName(), canonical, QString(), scope, false,
                              QStringLiteral("Rejected unreadable plugin binary (SHA-256 computation failed)")));
    return false;
  }
  if (scope == PluginScope::UserGlobal) {
    const UserGlobalVerification ver =
        verifyUserGlobalBinary(canonical, fi.fileName(), fi.completeBaseName(), sha256Hex);
    if (!ver.allowed) {
      m_loadDiagnostics.append(ver.errorMessage);
      emit m_bridge.pluginLogReceived(fi.completeBaseName(), GRIDLOCK_LOG_WARN, ver.errorMessage);
      glLogWarn("plugins", QStringLiteral("Blocked UserGlobal plugin"), ver.errorMessage);
      upsertInfo(makeStatusInfo(fi.completeBaseName(), fi.fileName(), canonical, sha256Hex, scope, false,
                                ver.errorMessage));
      return false;
    }
  }
  auto& cfg = ConfigManager::instance();
  const bool isTrusted = (scope == PluginScope::UserGlobal) || cfg.isWorkspacePluginTrusted(canonical, sha256Hex);
  LoadedPluginInfo cached = {};
  const bool hasCached = lookupCachedMetadata(canonical, &cached);

  if (scope == PluginScope::Workspace && !isTrusted) {
    for (const auto& active : m_activePlugins) {
      if (!sha256Hex.isEmpty() && active.scope == PluginScope::UserGlobal && active.sha256Hex == sha256Hex) {
        upsertInfo(makeStatusInfo(active.id, fi.fileName(), canonical, sha256Hex, scope, false,
                                  QStringLiteral("Duplicate plugin ID '%1' rejected").arg(active.id)));
        return false;
      }
    }
    LoadedPluginInfo untrusted = makeStatusInfo(
        hasCached && !cached.id.isEmpty() ? cached.id : fi.completeBaseName(),
        hasCached && !cached.name.isEmpty() ? cached.name : fi.fileName(),
        canonical, sha256Hex, scope, false, QStringLiteral("Untrusted Workspace Plugin (Approval Required)"));
    untrusted.version = cached.version; untrusted.description = cached.description;
    untrusted.abiMajor = cached.abiMajor; untrusted.abiMinor = cached.abiMinor;
    upsertInfo(untrusted);
    return false;
  }
  if (hasCached && !cfg.effectivePluginEnabled(cached.id)) {
    cached.libraryPath = canonical; cached.sha256Hex = sha256Hex;
    cached.scope = scope; cached.trusted = isTrusted; cached.enabled = false; cached.errorMessage.clear();
    upsertInfo(cached); return false;
  }
  if (!cfg.effectivePluginEnabled(fi.completeBaseName()) || !cfg.effectivePluginEnabled(fi.fileName())) {
    upsertInfo(makeStatusInfo(fi.completeBaseName(), fi.fileName(), canonical, sha256Hex, scope, isTrusted));
    return false;
  }

  auto lib = std::make_unique<QLibrary>(canonical);
  lib->setLoadHints(QLibrary::ResolveAllSymbolsHint | QLibrary::ExportExternalSymbolsHint);
  if (!lib->load()) {
    upsertInfo(makeStatusInfo(fi.completeBaseName(), fi.fileName(), canonical, sha256Hex, scope, isTrusted,
                              QStringLiteral("Failed to load shared library: %1").arg(lib->errorString())));
    return false;
  }
  if (hasGnuUniqueSymbols(canonical)) m_pinnedGnuUniquePaths.insert(canonical);
  const QFunctionPointer rawSym = lib->resolve(GRIDLOCK_PLUGIN_INIT_SYMBOL);
  if (rawSym == nullptr) {
    const bool hasLegacyV1 = (lib->resolve("gridlock_plugin_init_v1") != nullptr);
    const QString err = lib->errorString();
    lib->unload();
    const QString diag = hasLegacyV1
        ? QStringLiteral("Legacy ABI v1.0 symbol 'gridlock_plugin_init_v1' rejected; host requires ABI v2.0 '%1'")
              .arg(QLatin1String(GRIDLOCK_PLUGIN_INIT_SYMBOL))
        : QStringLiteral("Missing entry point '%1': %2")
              .arg(QLatin1String(GRIDLOCK_PLUGIN_INIT_SYMBOL), err);
    upsertInfo(makeStatusInfo(fi.completeBaseName(), fi.fileName(), canonical, sha256Hex, scope, isTrusted, diag));
    return false;
  }

  const uint32_t numericId = m_nextNumericPluginId++;
  gridlock_plugin_descriptor_t desc = {};
  desc.api_version = GRIDLOCK_PLUGIN_API_VERSION;
  desc.struct_size = static_cast<uint32_t>(sizeof(gridlock_plugin_descriptor_t));
  auto bindingCtx = std::make_unique<PluginBindingContext>();
  bindingCtx->bridge = &m_bridge;
  bindingCtx->numericPluginId = numericId;
  bindingCtx->pluginId = fi.completeBaseName();
  bindingCtx->workspaceTrusted = isTrusted;
  auto pluginApi = std::make_unique<gridlock_host_api_t>(m_bridge.makeHostApi(bindingCtx.get()));
  bindingCtx->boundApi = pluginApi.get();

  GridLockStatus status = GRIDLOCK_ERR_UNSUPPORTED;
  QString initExceptionMsg;
  {
    ScopedCallbackDepth guard(this);
    mcp::McpPluginBridge::ScopedActiveOwner mcpOwner(m_bridge.mcpBridge(), numericId, bindingCtx->pluginId);
    try {
      status = reinterpret_cast<gridlock_plugin_init_fn_t>(rawSym)(pluginApi.get(), &desc);
    } catch (const std::exception& e) {
      initExceptionMsg = QStringLiteral("Uncaught std::exception in gridlock_plugin_init: %1")
                             .arg(QString::fromUtf8(e.what()));
    } catch (...) {
      initExceptionMsg = QStringLiteral("Uncaught non-standard exception in gridlock_plugin_init");
    }
  }
  const uint32_t reportedMajor = GRIDLOCK_API_VERSION_MAJOR(desc.api_version);
  const uint32_t reportedMinor = GRIDLOCK_API_VERSION_MINOR(desc.api_version);
  const bool abiMajorOk = (reportedMajor == GRIDLOCK_PLUGIN_ABI_MAJOR);
  const bool abiMinorOk = (reportedMinor <= GRIDLOCK_PLUGIN_ABI_MINOR);
  const bool structSizeOk = (desc.struct_size >= static_cast<uint32_t>(sizeof(gridlock_plugin_descriptor_t)) &&
                             desc.struct_size <= kMaxSupportedPluginDescriptorSize);
  const bool reservedFlagsOk = (desc.reserved_flags == 0u);

  auto teardownUncommitted = [&](bool canInvokeShutdown) {
    bindingCtx->shuttingDown.store(true, std::memory_order_release);
    if (canInvokeShutdown && desc.shutdown != nullptr) {
      ScopedCallbackDepth guard(this);
      invokePluginHook("shutdown", bindingCtx->pluginId, [&]() { desc.shutdown(desc.plugin_ctx, pluginApi.get()); });
    }
    if (const size_t reclaimed = m_bridge.reclaimPluginAllocations(bindingCtx.get()); reclaimed > 0u) {
      const QString msg = QStringLiteral("Reclaimed %1 leaked host allocation(s) from plugin '%2'")
                              .arg(reclaimed).arg(bindingCtx->pluginId);
      qWarning() << "[Plugins]" << msg;
      emit m_bridge.pluginLogReceived(bindingCtx->pluginId, GRIDLOCK_LOG_WARN, msg);
    }
    m_bridge.notifyPluginUnloading(numericId, bindingCtx->pluginId);
    lib->unload();
  };
  auto rejectPlugin = [&](const QString& reason, bool canInvokeShutdown) {
    const QString parsedId = (abiMajorOk && structSizeOk) ? safeUtf8(desc.plugin_id_utf8) : QString();
    const QString parsedName = (abiMajorOk && structSizeOk) ? safeUtf8(desc.plugin_name_utf8) : QString();
    teardownUncommitted(canInvokeShutdown);
    LoadedPluginInfo rejected = makeStatusInfo(
        !parsedId.isEmpty() ? parsedId : fi.completeBaseName(),
        !parsedName.isEmpty() ? parsedName : fi.fileName(), canonical, sha256Hex, scope, isTrusted, reason);
    rejected.abiMajor = reportedMajor; rejected.abiMinor = reportedMinor;
    upsertInfo(rejected);
    return false;
  };

  if (!initExceptionMsg.isEmpty()) return rejectPlugin(initExceptionMsg, false);
  if (status != GRIDLOCK_OK) return rejectPlugin(QStringLiteral("gridlock_plugin_init failed with status %1").arg(status), false);
  if (!abiMajorOk) {
    return rejectPlugin(QStringLiteral("ABI major mismatch: plugin reported v%1.%2, host requires v%3.x")
                            .arg(reportedMajor).arg(reportedMinor).arg(GRIDLOCK_PLUGIN_ABI_MAJOR), false);
  }
  if (!abiMinorOk) {
    return rejectPlugin(QStringLiteral("ABI minor too new: plugin reported v%1.%2, host supports up to v%3.%4")
                            .arg(reportedMajor).arg(reportedMinor)
                            .arg(GRIDLOCK_PLUGIN_ABI_MAJOR).arg(GRIDLOCK_PLUGIN_ABI_MINOR), false);
  }
  if (!structSizeOk) {
    return rejectPlugin(QStringLiteral("Invalid gridlock_plugin_descriptor_t struct_size (%1 bytes; expected %2..%3)")
                            .arg(desc.struct_size).arg(sizeof(gridlock_plugin_descriptor_t)).arg(kMaxSupportedPluginDescriptorSize), false);
  }
  if (!reservedFlagsOk) {
    return rejectPlugin(QStringLiteral("Invalid gridlock_plugin_descriptor_t reserved_flags (0x%1; must be 0)")
                            .arg(desc.reserved_flags, 0, 16), false);
  }

  const QString pluginId = safeUtf8(desc.plugin_id_utf8), pluginName = safeUtf8(desc.plugin_name_utf8);
  if (pluginId.isEmpty() || pluginName.isEmpty()) {
    return rejectPlugin(QStringLiteral("Plugin descriptor must provide non-empty UTF-8 id and name"), true);
  }
  bindingCtx->pluginId = pluginId;
  if (findActiveHandle(pluginId) != nullptr) {
    return rejectPlugin(QStringLiteral("Duplicate plugin ID '%1' rejected").arg(pluginId), true);
  }

  LoadedPluginInfo info = makeStatusInfo(pluginId, pluginName, canonical, sha256Hex, scope, isTrusted);
  info.version = safeUtf8(desc.plugin_version_utf8);
  info.description = safeUtf8(desc.description_utf8);
  info.abiMajor = reportedMajor;
  info.abiMinor = reportedMinor;
  cachePluginMetadata(canonical, info);

  if (!cfg.effectivePluginEnabled(pluginId)) {
    teardownUncommitted(true);
    upsertInfo(info);
    return false;
  }
  m_bridge.notifyPluginLoaded(numericId, pluginId);
  m_bridge.commandRegistry()->updatePluginIdentity(numericId, pluginId, pluginName);
  info.enabled = true;
  const LoadedPluginInfo committed = upsertInfo(info);
  const QString loadDiag = formatLoadDiagnostic(committed);
  m_loadDiagnostics.append(loadDiag);
  emit m_bridge.pluginLogReceived(pluginId, GRIDLOCK_LOG_INFO, loadDiag);
  m_activePlugins.push_back(ActivePluginHandle{
      numericId, pluginId, canonical, sha256Hex, scope, desc,
      std::move(bindingCtx), std::move(pluginApi), std::move(lib)});
  glLogInfo("plugins", QStringLiteral("Loaded plugin"),
            QStringLiteral("id=%1 path=%2").arg(pluginId, canonical));
  return true;
}

PluginManager::ActivePluginHandle* PluginManager::findActiveHandle(const QString& pluginId) {
  for (auto& handle : m_activePlugins) if (handle.id == pluginId) return &handle;
  return nullptr;
}


}  // namespace gridlock::core::plugins
