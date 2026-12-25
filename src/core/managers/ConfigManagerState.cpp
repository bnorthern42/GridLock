/**
 * @file ConfigManagerState.cpp
 * @brief XDG state/cache path resolution and `state.toml` persistence.
 */

#include "ConfigManager.hpp"
#include "ConfigTomlState.hpp"
#include "../utils/SafeFileLoader.hpp"

#include <sstream>
#include <string_view>

#include <QDir>
#include <QFileInfo>
#include <QIODevice>
#include <QSaveFile>
#include <QStandardPaths>

namespace gridlock::core {

QString ConfigManager::stateDirectory() {
  if (hasConfigDirectoryOverride() || QStandardPaths::isTestModeEnabled()) {
    return QDir::cleanPath(configDirectory() + QStringLiteral("/state"));
  }
  if (const QString xdgState = qEnvironmentVariable("XDG_STATE_HOME").trimmed(); !xdgState.isEmpty()) {
    return QDir::cleanPath(QDir::isAbsolutePath(xdgState) ? xdgState : QDir::current().filePath(xdgState)) +
           QStringLiteral("/gridlock");
  }
  return QDir::cleanPath(QDir::homePath() + QStringLiteral("/.local/state/gridlock"));
}

QString ConfigManager::cacheDirectory() {
  if (hasConfigDirectoryOverride() || QStandardPaths::isTestModeEnabled()) {
    return QDir::cleanPath(configDirectory() + QStringLiteral("/cache"));
  }
  if (const QString xdgCache = qEnvironmentVariable("XDG_CACHE_HOME").trimmed(); !xdgCache.isEmpty()) {
    return QDir::cleanPath(QDir::isAbsolutePath(xdgCache) ? xdgCache : QDir::current().filePath(xdgCache)) +
           QStringLiteral("/gridlock");
  }
  const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
  return QDir::cleanPath((base.isEmpty() ? (QDir::homePath() + QStringLiteral("/.cache")) : base) +
                         QStringLiteral("/gridlock"));
}

QString ConfigManager::stateFilePath() {
  return stateDirectory() + QStringLiteral("/state.toml");
}

QString ConfigManager::pluginCachePath() {
  return cacheDirectory() + QStringLiteral("/plugin_cache.json");
}

QString ConfigManager::resolveGdbHistoryFilePath() {
  if (!s_gdbHistoryPathOverride().trimmed().isEmpty()) {
    return s_gdbHistoryPathOverride().trimmed();
  }
  return stateDirectory() + QStringLiteral("/gdb_history");
}

void ConfigManager::loadState() {
  m_stateFilePath = stateFilePath();
  m_tomlState->state = toml::table();
  if (!QFileInfo::exists(m_stateFilePath)) return;

  utils::SafeFileLoadOptions opts;
  opts.maxBytes = 4LL * 1024 * 1024;
  opts.allowBinary = false;
  opts.allowInvalidUtf8 = false;
  const auto loaded = utils::SafeFileLoader::inspectAndRead(m_stateFilePath, opts);
  if (!loaded.isOk() || loaded.rawBytes.trimmed().isEmpty()) return;
  try {
    m_tomlState->state = toml::parse(std::string_view(loaded.rawBytes.constData(),
                                                      static_cast<size_t>(loaded.rawBytes.size())));
  } catch (...) {
    m_tomlState->state = toml::table();
  }
}

void ConfigManager::saveState() {
  if (m_stateFilePath.isEmpty()) m_stateFilePath = stateFilePath();
  std::ostringstream oss;
  oss << m_tomlState->state << "\n";
  const QByteArray payload = QByteArray::fromStdString(oss.str());
  const QFileInfo fi(m_stateFilePath);
  if (!fi.dir().exists()) fi.dir().mkpath(QStringLiteral("."));
  QSaveFile sf(m_stateFilePath);
  if (sf.open(QIODevice::WriteOnly | QIODevice::Text) && sf.write(payload) == payload.size()) {
    (void)sf.commit();
  }
}

}  // namespace gridlock::core
