/// @file PluginManager.hpp
/// @brief Native shared-library discovery, ABI v2.0 validator, and plugin lifecycle manager.

#pragma once

#include "../PluginHostBridge.hpp"
#include "gridlock/plugin_api.h"

#include <cstdint>
#include <memory>
#include <vector>

#include <QByteArray>
#include <QHash>
#include <QLibrary>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QQueue>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

namespace gridlock {
class GdbRankCoordinator;
}  // namespace gridlock

namespace gridlock::core::plugins {

/// @brief Discovery trust origin for a native plugin shared library.
enum class PluginScope : uint8_t {
  /// @brief Installed in user-owned `~/.config/gridlock/plugins/` and implicitly trusted.
  UserGlobal = 0,
  /// @brief Discovered inside `<workspace>/.gridlock/plugins/`; requires explicit SHA-256 approval in `ConfigManager` before `QLibrary::load()`.
  Workspace = 1
};

/// @brief Diagnostic, trust, and enablement snapshot for a discovered or rejected native plugin.
struct LoadedPluginInfo {
  /// @brief Unique plugin identifier (`desc.plugin_id_utf8`), or filename stem if rejected before symbol resolution.
  QString id;
  /// @brief Human-readable plugin title (`desc.plugin_name_utf8`).
  QString name;
  /// @brief Semantic version string (`desc.plugin_version_utf8`).
  QString version;
  /// @brief Short capability summary (`desc.description_utf8`).
  QString description;
  /// @brief Canonical filesystem path to the `.so`, `.dylib`, or `.dll` binary.
  QString libraryPath;
  /// @brief Lowercase SHA-256 hex digest computed prior to `QLibrary::load()`.
  QString sha256Hex;
  /// @brief Full 40-character lowercase Git commit SHA from `plugins-lock.toml` (empty for local builds).
  QString gitCommitSha;
  /// @brief 7-character short SHA of `gitCommitSha` (empty for local builds).
  QString gitCommitShort;
  /// @brief Git repository source URL resolved from `plugins-lock.toml` or `plugins.toml`.
  QString gitRepo;
  /// @brief Declared branch, tag, or commit ref from `plugins.toml` or `plugins-lock.toml`.
  QString gitRef;
  /// @brief Build mode (`"auto"`, `"meson"`, `"cmake"`, `"make"`, or `"single"`) used for in-place updates.
  QString buildSystem;
  /// @brief Discovery scope (`UserGlobal` vs `Workspace`).
  PluginScope scope = PluginScope::UserGlobal;
  /// @brief Reported `desc.abi_major` (`0` when symbol resolution failed).
  uint32_t abiMajor = 0u;
  /// @brief Reported `desc.abi_minor`.
  uint32_t abiMinor = 0u;
  /// @brief True for `UserGlobal` plugins or SHA-256 approved `Workspace` binaries.
  bool trusted = true;
  /// @brief True when loaded, ABI-valid, trusted, and effectively enabled.
  bool enabled = false;
  /// @brief True when enablement, trust, or on-disk binary hash changed and awaits an IDE restart (for example when `STB_GNU_UNIQUE` prevents `dlclose()`).
  bool requiresRestart = false;
  /// @brief Human-readable diagnostic populated when load, trust, or ABI gating fails.
  QString errorMessage;
};

/// @brief Manages native C99 plugin shared libraries, SHA-256 trust gates, ABI validation, and serialized lifecycle event routing.
/// @par Threading, Re-Entrancy & Unmap Safety
/// `PluginManager` lives on the Qt GUI thread and owns the `PluginHostBridge`. Re-entrant
/// `unloadAll()` or `discoverAndLoad()` calls triggered from inside a plugin callback
/// (`m_callbackDepth > 0`) are deferred until the outermost `ScopedCallbackDepth` unwinds, preventing
/// use-after-unmap crashes. On Linux ELF targets, plugins exporting `STB_GNU_UNIQUE` symbols are
/// tracked in `m_pinnedGnuUniquePaths` because glibc refuses to unmap them on `dlclose()`.
class PluginManager : public QObject {
  Q_OBJECT

 public:
  /// @brief Upper bound on accepted `GridLockPluginDescriptor::struct_size` to tolerate forward-compatible minor-ABI descriptor growth without accepting corrupt sizes.
  static constexpr uint32_t kMaxSupportedPluginDescriptorSize =
      static_cast<uint32_t>(sizeof(GridLockPluginDescriptor)) + 256u;

  /// @brief Constructs a manager owning a `PluginHostBridge` optionally bound to `coordinator` and `parent`.
  /// @param coordinator Optional active debugger rank coordinator.
  /// @param parent Optional Qt parent object.
  explicit PluginManager(gridlock::GdbRankCoordinator* coordinator = nullptr,
                         QObject* parent = nullptr);

  /// @brief Shuts down and unloads all active plugins in reverse load order before destroying `m_bridge`.
  ~PluginManager() override;

  /// @brief Returns the owned `PluginHostBridge` serving `GridLockHostApi` callbacks.
  PluginHostBridge* hostBridge() noexcept { return &m_bridge; }

  /// @brief Returns the owned `PluginHostBridge` (const overload).
  const PluginHostBridge* hostBridge() const noexcept { return &m_bridge; }

  /// @brief Rebinds the `GdbRankCoordinator` used for host callbacks and stop notifications.
  /// @param coordinator Active coordinator instance or null.
  void setCoordinator(gridlock::GdbRankCoordinator* coordinator);

  /// @brief Returns the ordered search directories (`~/.config/gridlock/plugins`, then `<workspace>/.gridlock/plugins` when a workspace is active).
  /// @returns Ordered plugin discovery directory paths.
  QStringList searchDirectories() const;

  /// @brief Unloads active plugins, scans `searchDirectories()`, and loads all trusted enabled plugins.
  /// @returns Number of active loaded plugins, or `0` if execution was deferred because `m_callbackDepth > 0`.
  int discoverAndLoad();

  /// @brief Loads, validates, and initializes a single plugin shared library from `libraryPath`.
  /// @par Validation
  /// Verifies SHA-256 trust before `QLibrary::load()`, checks the exported `gridlock_plugin_init`
  /// symbol and ABI v2.0 header, and returns true only when the plugin initialized cleanly and remains active.
  /// @param libraryPath Filesystem path to the plugin shared library.
  /// @returns True if loaded and initialized cleanly.
  bool loadPluginFromPath(const QString& libraryPath);

  /// @brief Enables or disables `pluginId`, updating persisted config and loading or unloading live.
  /// @param pluginId Canonical plugin identifier.
  /// @param enabled Target enablement state.
  /// @returns False if `pluginId` is unknown, untrusted, or fails to reload.
  bool setPluginEnabled(const QString& pluginId, bool enabled);

  /// @brief Returns true when `pluginId` is enabled globally across workspaces.
  /// @param pluginId Canonical plugin identifier.
  /// @returns True if globally enabled.
  bool isPluginGloballyEnabled(const QString& pluginId) const;

  /// @brief Persists global enablement for `pluginId` and flags `requiresRestart` without invoking `dlclose()`.
  /// @param pluginId Canonical plugin identifier.
  /// @param enabled Target global enablement state.
  /// @returns True if `pluginId` was found and updated.
  bool setPluginGloballyEnabled(const QString& pluginId, bool enabled);

  /// @brief Returns true when `pluginId` is enabled in the active workspace.
  /// @param pluginId Canonical plugin identifier.
  /// @returns True if enabled for the active workspace.
  bool isPluginWorkspaceEnabled(const QString& pluginId) const;

  /// @brief Persists active-workspace enablement for `pluginId` and flags `requiresRestart`.
  /// @param pluginId Canonical plugin identifier.
  /// @param enabled Target workspace enablement state.
  /// @returns True if `pluginId` was found and updated.
  bool setPluginWorkspaceEnabled(const QString& pluginId, bool enabled);

  /// @brief Returns true when `pluginId` is globally enabled, workspace-enabled, and trusted (when workspace-scoped).
  /// @param pluginId Canonical plugin identifier.
  /// @returns True if effectively enabled.
  bool effectivePluginEnabled(const QString& pluginId) const;

  /// @brief Approves a workspace plugin's current SHA-256 digest in `ConfigManager` and loads it if effectively enabled.
  /// @param pluginId Canonical plugin identifier.
  /// @returns True if trust was recorded.
  bool trustWorkspacePlugin(const QString& pluginId);

  /// @brief Revokes SHA-256 trust for a workspace plugin in `ConfigManager` and flags `requiresRestart` if it is currently active.
  /// @param pluginId Canonical plugin identifier.
  /// @returns True if trust was revoked.
  bool revokeWorkspacePluginTrust(const QString& pluginId);

  /// @brief Shuts down and unloads all active plugins, deferring safely if invoked while `m_callbackDepth > 0`.
  void unloadAll();

  /// @brief Returns status records for every discovered plugin, including rejected, disabled, and untrusted entries.
  /// @returns Immutable reference to discovered plugin info entries.
  const QVector<LoadedPluginInfo>& plugins() const noexcept { return m_pluginInfos; }

  /// @brief Re-hashes discovered binaries and refreshes `plugins-lock.toml` and `plugins.toml` provenance without invoking `dlclose()`.
  /// @returns True when one or more discovered binaries changed SHA-256 on disk, marking those entries with `requiresRestart = true`.
  bool refreshInstalledLockMetadata();

  /// @brief Inspects `canonicalSoPath` on POSIX/ELF for defined `STB_GNU_UNIQUE` (`'u'`) dynamic symbols that prevent glibc `dlclose()` from unmapping the library.
  /// @param canonicalSoPath Canonical filesystem path to the shared library.
  /// @returns True if `STB_GNU_UNIQUE` symbols are present.
  static bool hasGnuUniqueSymbols(const QString& canonicalSoPath);

  /// @brief Returns true if any active or previously `dlopen`-pinned plugin on disk exports `STB_GNU_UNIQUE` symbols.
  /// @returns True if any pinned `STB_GNU_UNIQUE` library is loaded.
  bool hasLoadedGnuUniquePlugins() const;

  /// @brief Returns the active process or rank count from the bound `GdbRankCoordinator` (`0` when idle or unbound).
  /// @returns Active rank count.
  int activeCoordinatorRankCount() const;

  /// @brief Result summary for local C99 plugin `.c -> .so` recompilation and reload.
  struct LocalRecompileSummary {
    int recompiledCount = 0;
    int failedCount = 0;
    int loadedCount = 0;
    QStringList messages;
  };

  /// @brief Unloads active plugins, recompiles any local C99 `.c` plugin sources found alongside plugin binaries
  ///        against GridLock's `include/` headers, and reloads all C99/Lua plugins via `discoverAndLoad()`.
  LocalRecompileSummary recompileAndReloadLocalPlugins();

  /// @brief Hot-reloads all discovered plugins in place and replays `on_session_start` when `activeSessionRankCount > 0`.
  /// @param activeSessionRankCount Active debugged rank count (`0` when no session is running).
  /// @returns Active loaded plugin count, or `-1` if refused because a plugin callback is currently executing (`m_callbackDepth > 0`).
  int hotReloadPlugins(int activeSessionRankCount);

  /// @brief Returns formatted load diagnostic lines from the latest discovery pass.
  /// @returns Diagnostic log lines.
  const QStringList& loadDiagnostics() const noexcept { return m_loadDiagnostics; }

  /// @brief Dispatches `on_session_start` with `rankCount` to every active plugin that defines the hook.
  /// @param rankCount Number of ranks in the started debug session.
  void notifySessionStarted(int32_t rankCount);

  /// @brief Alias for `notifySessionStarted(rankCount)`.
  /// @param rankCount Number of ranks in the started debug session.
  void notifySessionStart(int32_t rankCount) { notifySessionStarted(rankCount); }

  /// @brief Dispatches `on_rank_stopped` serially through `m_pendingStops`.
  /// @par Serialized Dispatch
  /// Nested Qt event loops inside a plugin callback cannot re-enter stop handlers out of order.
  /// @param stopInfo Stop metadata describing the halted rank and source location.
  void notifyRankStopped(const GridLockStopInfo& stopInfo);

  /// @brief Builds a `GridLockStopInfo` from Qt strings and dispatches `on_rank_stopped` through the serialized FIFO queue.
  /// @param rank Stopped MPI rank index.
  /// @param file Source file path.
  /// @param line 1-based source line number.
  /// @param function Demangled or symbol function name.
  /// @param pcAddress Program counter address.
  /// @param reason Stop reason string.
  void notifyRankStopped(int32_t rank,
                         const QString& file,
                         int32_t line,
                         const QString& function = QString(),
                         uint64_t pcAddress = 0u,
                         const QString& reason = QStringLiteral("stopped"));

  /// @brief Dispatches `on_session_end` to every active plugin that defines the hook.
  void notifySessionEnded();

  /// @brief Broadcasts `on_theme_changed` with `theme` to every active plugin that defines the hook.
  /// @param theme Updated theme palette metadata.
  void notifyThemeChanged(const GridLockThemeInfo& theme);

 signals:
  /// @brief Emitted whenever the discovered, enabled, or trusted plugin list changes.
  void pluginsChanged();

  /// @brief Emitted at the start of `~PluginManager()` before `PluginHostBridge` and active plugins are torn down.
  void aboutToDestroy();

 private:
  struct ActivePluginHandle {
    uint32_t numericId = 0u;
    QString id;
    QString libraryPath;
    QString sha256Hex;
    PluginScope scope = PluginScope::UserGlobal;
    gridlock_plugin_descriptor_t descriptor = {};
    std::unique_ptr<PluginBindingContext> bindingCtx;
    std::unique_ptr<gridlock_host_api_t> hostApi;
    std::unique_ptr<QLibrary> library;
  };

  struct PendingStopEvent {
    uint32_t reservedFlags = 0u;
    int32_t rank = 0;
    int32_t threadId = 0;
    int32_t line = -1;
    int32_t frameLevel = 0;
    uint64_t pcAddress = 0u;
    QByteArray reasonUtf8;
    QByteArray fileUtf8;
    QByteArray functionUtf8;
    bool hasReason = false;
    bool hasFile = false;
    bool hasFunction = false;
  };

  class ScopedCallbackDepth {
   public:
    explicit ScopedCallbackDepth(PluginManager* owner) noexcept : m_owner(owner) {
      ++m_owner->m_callbackDepth;
    }
    ~ScopedCallbackDepth() { m_owner->leaveCallbackScope(); }
    ScopedCallbackDepth(const ScopedCallbackDepth&) = delete;
    ScopedCallbackDepth& operator=(const ScopedCallbackDepth&) = delete;

   private:
    PluginManager* m_owner;
  };

  static bool hasSharedLibrarySuffix(const QString& fileName);
  static QString computeFileSha256Hex(const QString& filePath);
  PluginScope inferScopeForPath(const QString& canonicalPath) const;
  bool loadPluginInternal(const QString& libraryPath, PluginScope scope);
  ActivePluginHandle* findActiveHandle(const QString& pluginId);
  void shutdownAndUnloadHandle(ActivePluginHandle& handle);
  void leaveCallbackScope();
  void cachePluginMetadata(const QString& canonicalPath, const LoadedPluginInfo& info);
  void flushMetadataCache();
  bool lookupCachedMetadata(const QString& canonicalPath, LoadedPluginInfo* outInfo) const;
  void populateProvenance(LoadedPluginInfo& info) const;

  PluginHostBridge m_bridge;
  QPointer<gridlock::GdbRankCoordinator> m_coordinator;
  QMetaObject::Connection m_stopConn;
  QVector<LoadedPluginInfo> m_pluginInfos;
  QStringList m_loadDiagnostics;
  std::vector<ActivePluginHandle> m_activePlugins;
  QQueue<PendingStopEvent> m_pendingStops;
  QHash<QString, LoadedPluginInfo> m_pathMetadataCache;
  QHash<QString, LoadedPluginInfo> m_dirtyMetadataCache;
  QSet<QString> m_pinnedGnuUniquePaths;
  uint32_t m_nextNumericPluginId = 1u;
  int m_callbackDepth = 0;
  bool m_dispatchingStop = false;
  bool m_sessionActive = false;
  bool m_pendingUnloadAll = false;
  bool m_pendingDiscoverAndLoad = false;
  bool m_inDestructor = false;
  bool m_deferMetadataSync = false;
};

}  // namespace gridlock::core::plugins
