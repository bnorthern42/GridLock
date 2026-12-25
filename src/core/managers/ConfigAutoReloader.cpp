/**
 * @file ConfigAutoReloader.cpp
 * @brief Implementation of debounced TOML config watching, atomic-save re-watch, and loop suppression.
 */

#include "ConfigAutoReloader.hpp"

#include "ConfigManager.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <algorithm>

namespace gridlock::core {

namespace {

QString cleanAbsPath(const QString& path) {
  const QString trimmed = path.trimmed();
  if (trimmed.isEmpty()) return {};
  return QDir::cleanPath(QFileInfo(trimmed).absoluteFilePath());
}

}  // namespace

ConfigAutoReloader::ConfigAutoReloader(QObject* parent) : QObject(parent) {
  m_debounceTimer.setSingleShot(true);
  m_debounceTimer.setInterval(m_debounceMs);
  connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, &ConfigAutoReloader::onFileChanged);
  connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this,
          &ConfigAutoReloader::onDirectoryChanged);
  connect(&m_debounceTimer, &QTimer::timeout, this, &ConfigAutoReloader::processPendingReloads);
}

void ConfigAutoReloader::setDebounceMs(int ms) {
  m_debounceMs = std::clamp(ms, 10, 5000);
  m_debounceTimer.setInterval(m_debounceMs);
}

void ConfigAutoReloader::setWatchedPaths(const QString& globalConfigPath,
                                         const QString& workspaceConfigPath) {
  m_debounceTimer.stop();
  m_pendingGlobal = false;
  m_pendingWorkspace = false;

  if (!m_watcher.files().isEmpty()) m_watcher.removePaths(m_watcher.files());
  if (!m_watcher.directories().isEmpty()) m_watcher.removePaths(m_watcher.directories());

  m_globalPath = cleanAbsPath(globalConfigPath);
  m_workspacePath = cleanAbsPath(workspaceConfigPath);
  m_lastAppliedHashes.clear();

  auto watchTarget = [&](const QString& filePath) {
    if (filePath.isEmpty()) return;
    const QFileInfo fi(filePath);
    const QString parentDir = fi.absolutePath();
    if (!parentDir.isEmpty() && QDir(parentDir).exists() && !m_watcher.directories().contains(parentDir)) {
      m_watcher.addPath(parentDir);
    }
    if (fi.exists()) {
      if (!m_watcher.files().contains(filePath)) m_watcher.addPath(filePath);
      const QByteArray sha = computeFileSha256(filePath);
      if (!sha.isEmpty()) m_lastAppliedHashes.insert(filePath, sha);
    }
  };

  watchTarget(m_globalPath);
  watchTarget(m_workspacePath);
}

void ConfigAutoReloader::refreshWatchedPaths() {
  const auto& cfg = ConfigManager::instance();
  const QString globalPath = ConfigManager::configDirectory() + QStringLiteral("/config.toml");
  const QString wsPath = cfg.activeWorkspaceConfigPath();
  setWatchedPaths(globalPath, wsPath);
}

void ConfigAutoReloader::ensureFileWatched(const QString& filePath) {
  if (filePath.isEmpty()) return;
  const QFileInfo fi(filePath);
  const QString parentDir = fi.absolutePath();
  if (!parentDir.isEmpty() && QDir(parentDir).exists() && !m_watcher.directories().contains(parentDir)) {
    m_watcher.addPath(parentDir);
  }
  if (fi.exists() && !m_watcher.files().contains(filePath)) {
    m_watcher.addPath(filePath);
  }
}

void ConfigAutoReloader::onFileChanged(const QString& path) {
  const QString norm = cleanAbsPath(path);
  ensureFileWatched(norm);
  if (!m_globalPath.isEmpty() && norm == m_globalPath) {
    m_pendingGlobal = true;
    m_debounceTimer.start(m_debounceMs);
  } else if (!m_workspacePath.isEmpty() && norm == m_workspacePath) {
    m_pendingWorkspace = true;
    m_debounceTimer.start(m_debounceMs);
  }
}

void ConfigAutoReloader::onDirectoryChanged(const QString& dirPath) {
  const QString normDir = cleanAbsPath(dirPath);
  bool matched = false;
  if (!m_globalPath.isEmpty() && cleanAbsPath(QFileInfo(m_globalPath).absolutePath()) == normDir) {
    ensureFileWatched(m_globalPath);
    m_pendingGlobal = true;
    matched = true;
  }
  if (!m_workspacePath.isEmpty() && cleanAbsPath(QFileInfo(m_workspacePath).absolutePath()) == normDir) {
    ensureFileWatched(m_workspacePath);
    m_pendingWorkspace = true;
    matched = true;
  }
  if (matched) {
    m_debounceTimer.start(m_debounceMs);
  }
}

void ConfigAutoReloader::processPendingReloads() {
  const bool doGlobal = m_pendingGlobal;
  const bool doWorkspace = m_pendingWorkspace;
  m_pendingGlobal = false;
  m_pendingWorkspace = false;

  if (doGlobal && !m_globalPath.isEmpty()) {
    ensureFileWatched(m_globalPath);
    evaluateFile(m_globalPath, false);
  }
  if (doWorkspace && !m_workspacePath.isEmpty()) {
    ensureFileWatched(m_workspacePath);
    evaluateFile(m_workspacePath, true);
  }
}

void ConfigAutoReloader::evaluateFile(const QString& filePath, bool isWorkspace) {
  if (!QFileInfo::exists(filePath)) return;

  const QByteArray sha = computeFileSha256(filePath);
  if (sha.isEmpty()) return;

  // Suppress reload loops when GridLock itself wrote this exact content, or when already applied.
  const QByteArray internalSha = ConfigManager::lastInternalWriteHash(filePath);
  if ((!internalSha.isEmpty() && sha == internalSha) ||
      m_lastAppliedHashes.value(filePath) == sha) {
    m_lastAppliedHashes.insert(filePath, sha);
    return;
  }

  auto& cfg = ConfigManager::instance();
  const ConfigReloadResult res =
      isWorkspace ? cfg.reloadWorkspaceConfigStaged(filePath) : cfg.reloadGlobalConfigStaged(filePath);
  m_lastAppliedHashes.insert(filePath, sha);

  if (res.ok) {
    emit configReloaded(filePath, isWorkspace, res.restartRequired, res.restartRequiredKeys);
  } else {
    emit configReloadFailed(filePath, isWorkspace, res.errorMessage);
  }
}

QByteArray ConfigAutoReloader::computeFileSha256(const QString& filePath) {
  QFile f(filePath);
  if (!f.open(QIODevice::ReadOnly)) return {};
  return QCryptographicHash::hash(f.readAll(), QCryptographicHash::Sha256);
}

}  // namespace gridlock::core
