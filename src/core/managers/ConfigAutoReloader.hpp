/**
 * @file ConfigAutoReloader.hpp
 * @brief Debounced `QFileSystemWatcher` monitor for live global and workspace TOML config autoreload.
 */

#pragma once

#include <QByteArray>
#include <QFileSystemWatcher>
#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>

namespace gridlock::core {

/**
 * @class ConfigAutoReloader
 * @brief Watches global `config.toml` and active workspace config files with atomic-save
 *        re-attachment, debounce coalescing, and internal-write loop suppression.
 */
class ConfigAutoReloader : public QObject {
  Q_OBJECT

 public:
  explicit ConfigAutoReloader(QObject* parent = nullptr);
  ~ConfigAutoReloader() override = default;

  /** @brief Configures debounce interval in milliseconds (default: 200 ms, min 10 ms). */
  void setDebounceMs(int ms);
  [[nodiscard]] int debounceMs() const noexcept { return m_debounceMs; }

  /** @brief Updates the watched global and optional workspace config file paths. */
  void setWatchedPaths(const QString& globalConfigPath, const QString& workspaceConfigPath = {});

  /** @brief Refreshes watched paths from `ConfigManager::instance()`. */
  void refreshWatchedPaths();

  /** @brief Returns the currently watched global config path. */
  [[nodiscard]] QString watchedGlobalPath() const { return m_globalPath; }
  /** @brief Returns the currently watched workspace config path. */
  [[nodiscard]] QString watchedWorkspacePath() const { return m_workspacePath; }

 signals:
  /** @brief Emitted after valid TOML changes are applied cleanly from @p filePath. */
  void configReloaded(const QString& filePath,
                      bool isWorkspace,
                      bool restartRequired,
                      const QStringList& restartRequiredKeys);

  /** @brief Emitted when @p filePath contains invalid/unreadable TOML; last valid config stays active. */
  void configReloadFailed(const QString& filePath, bool isWorkspace, const QString& errorMessage);

 private:
  void onFileChanged(const QString& path);
  void onDirectoryChanged(const QString& dirPath);
  void processPendingReloads();
  void ensureFileWatched(const QString& filePath);
  void evaluateFile(const QString& filePath, bool isWorkspace);
  [[nodiscard]] static QByteArray computeFileSha256(const QString& filePath);

  QFileSystemWatcher m_watcher;
  QTimer m_debounceTimer;
  int m_debounceMs = 200;
  QString m_globalPath;
  QString m_workspacePath;
  bool m_pendingGlobal = false;
  bool m_pendingWorkspace = false;
  QHash<QString, QByteArray> m_lastAppliedHashes;
};

}  // namespace gridlock::core
