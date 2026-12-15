/// @file McpPluginBridge.hpp
/// @brief Unified C99 & Lua plugin MCP tool/resource bridge implementing `gridlock_mcp_api_t`
///        and `IPluginSubsystem` with strict namespace, permission, size-cap, and thread guards.

#pragma once

#include "core/plugins/IPluginSubsystem.hpp"
#include "gridlock/plugin_mcp_api.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>

namespace gridlock::core::plugins {
class PluginManager;
}  // namespace gridlock::core::plugins

namespace gridlock::core::mcp {

/// @brief Bridges `host->mcp` C99/Lua plugin registrations into `McpToolRegistry`.
///
/// @par Thread Safety & Lifecycle
/// Registrations are guarded by `m_mutex` and never hold locks during plugin callback execution.
/// Tool and resource callbacks are always marshaled onto this object's owning (Qt main) thread
/// so plugins can safely access `host->dbg`, `host->buf`, and `host->ui`. Implementing
/// `IPluginSubsystem` guarantees automatic cleanup via `unregisterAllForOwner()` on every
/// plugin unload, disable, or hot-reload.
class McpPluginBridge : public QObject, public plugins::IPluginSubsystem {
  Q_OBJECT

 public:
  /// @brief Hard cap on serialized output returned by any plugin MCP tool or resource (256 KiB).
  static constexpr size_t kMaxOutputBytes = GRIDLOCK_MCP_MAX_OUTPUT_BYTES;
  /// @brief Hard cap on registered MCP tools per plugin.
  static constexpr int kMaxToolsPerPlugin = static_cast<int>(GRIDLOCK_MCP_MAX_TOOLS_PER_PLUGIN);
  /// @brief Hard cap on registered MCP resources per plugin.
  static constexpr int kMaxResourcesPerPlugin = static_cast<int>(GRIDLOCK_MCP_MAX_RESOURCES_PER_PLUGIN);

  /// @brief RAII scope attributing `host->mcp` calls on the current thread to a specific plugin.
  class ScopedActiveOwner {
   public:
    ScopedActiveOwner(McpPluginBridge* bridge,
                      uint32_t numericPluginId,
                      const QString& ownerId,
                      const QString& kind = QString());
    ~ScopedActiveOwner();
    ScopedActiveOwner(const ScopedActiveOwner&) = delete;
    ScopedActiveOwner& operator=(const ScopedActiveOwner&) = delete;

   private:
    bool m_pushed = false;
  };

  /// @brief Summary of MCP tools and resources currently registered by one plugin owner.
  struct OwnerRegistrationSummary {
    uint32_t numericPluginId = 0u;
    QString ownerId;
    QString kind;  ///< `"c99"` or `"lua"`.
    QStringList toolNames;
    QStringList resourceUris;
  };

  explicit McpPluginBridge(QObject* parent = nullptr);
  ~McpPluginBridge() override;

  /// @brief Returns the C99 `gridlock_mcp_api_t` vtable wired into `gridlock_host_api_t::mcp`.
  [[nodiscard]] const gridlock_mcp_api_t* vtable() const noexcept { return &m_vtable; }

  /// @brief Updates live MCP transport/access flags surfaced to plugins via `is_enabled()` and `is_read_write_enabled()`.
  void setMcpServerState(bool enabled, bool readWriteEnabled) noexcept;
  [[nodiscard]] bool isMcpEnabled() const noexcept { return m_mcpEnabled.load(std::memory_order_acquire); }
  [[nodiscard]] bool isReadWriteEnabled() const noexcept {
    return m_readWriteEnabled.load(std::memory_order_acquire);
  }

  /// @brief Records a fallback owner context used only when no `ScopedActiveOwner` is active on the thread.
  void setFallbackOwner(uint32_t numericPluginId, const QString& ownerId, const QString& kind = QString());

  /// @brief IPluginSubsystem hook: rebinds provisional init-time registrations to final canonical `pluginId`.
  void onPluginLoaded(uint32_t numericPluginId, const QString& pluginId) override;

  /// @brief IPluginSubsystem hook: removes all MCP tools and resources owned by the unloading plugin.
  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;

  /// @brief IPluginSubsystem hook: purges all plugin MCP registrations.
  void clearAll() override;

  /// @brief Unregisters every MCP tool and resource owned by `ownerId`.
  void unregisterAllForOwner(const QString& ownerId);

  /// @brief Unregisters every MCP tool and resource owned by `numericPluginId` or `ownerId`.
  void unregisterAllForPlugin(uint32_t numericPluginId, const QString& ownerId);

  /// @brief Returns MCP `tools/list` descriptors for all registered plugin tools.
  [[nodiscard]] QJsonArray listPluginTools() const;

  /// @brief Returns MCP `resources/list` descriptors for all registered plugin resources.
  [[nodiscard]] QJsonArray listPluginResources() const;

  /// @brief Returns true when `fullName` matches a registered plugin MCP tool.
  [[nodiscard]] bool hasPluginTool(const QString& fullName) const;

  /// @brief Returns true when `fullUri` matches a registered plugin MCP resource.
  [[nodiscard]] bool hasPluginResource(const QString& fullUri) const;

  /// @brief Executes a registered plugin MCP tool on the main thread with read-only and 256 KiB guards.
  [[nodiscard]] bool invokePluginTool(const QString& fullName,
                                      const QJsonObject& args,
                                      bool readWriteAllowed,
                                      QJsonObject* outPayload,
                                      int* outErrorCode,
                                      QString* outErrorMessage);

  /// @brief Reads a registered plugin MCP resource on the main thread with 256 KiB output cap.
  [[nodiscard]] bool readPluginResource(const QString& fullUri,
                                        QString* outMimeType,
                                        QString* outText,
                                        int* outErrorCode,
                                        QString* outErrorMessage);

  /// @brief Returns per-owner summaries of registered MCP tools and resources for `list_loaded_plugins`.
  [[nodiscard]] QVector<OwnerRegistrationSummary> ownerSummaries() const;

  /// @brief Builds the structured JSON payload for the built-in `list_loaded_plugins` MCP tool.
  [[nodiscard]] QJsonObject buildLoadedPluginsPayload(const plugins::PluginManager* pluginManager) const;

  /// @brief Returns true when `name` is a valid short MCP tool identifier.
  [[nodiscard]] static bool isValidShortToolName(const QString& name);

  /// @brief Returns true when `suffix` is a valid MCP resource URI suffix.
  [[nodiscard]] static bool isValidResourceSuffix(const QString& suffix);

  /// @brief Normalizes a plugin identifier into a safe namespace segment.
  [[nodiscard]] static QString sanitizeOwnerSlug(const QString& ownerId);

  /// @brief Infers `"lua"` vs `"c99"` plugin kind from identifier.
  [[nodiscard]] static QString inferPluginKind(const QString& ownerId);

 signals:
  /// @brief Emitted when plugin MCP tools or resources are registered, rebound, or removed.
  void pluginMcpRegistrationsChanged();

 private:
  struct RegisteredTool {
    QString ownerId;
    QString ownerSlug;
    QString kind;
    QString shortName;
    QString fullName;
    QString description;
    QJsonObject inputSchema;
    gridlock_mcp_tool_cb_t callback = nullptr;
    void* userData = nullptr;
    uint32_t numericPluginId = 0u;
    bool readOnly = true;
  };

  struct RegisteredResource {
    uint32_t numericPluginId = 0u;
    QString ownerId;
    QString ownerSlug;
    QString kind;
    QString uriSuffix;
    QString fullUri;
    QString name;
    QString description;
    QString mimeType;
    gridlock_mcp_resource_cb_t callback = nullptr;
    void* userData = nullptr;
  };

  static int GRIDLOCK_CALL cbIsEnabled() noexcept;
  static int GRIDLOCK_CALL cbIsReadWriteEnabled() noexcept;
  static int GRIDLOCK_CALL cbRegisterTool(const gridlock_mcp_tool_spec_t* spec,
                                          gridlock_mcp_tool_cb_t callback,
                                          void* userData) noexcept;
  static int GRIDLOCK_CALL cbUnregisterTool(const char* name) noexcept;
  static int GRIDLOCK_CALL cbRegisterResource(const gridlock_mcp_resource_spec_t* spec,
                                              gridlock_mcp_resource_cb_t callback,
                                              void* userData) noexcept;
  static int GRIDLOCK_CALL cbUnregisterResource(const char* uriSuffix) noexcept;

  static McpPluginBridge* resolveActiveBridge(uint32_t* outNumericId,
                                              QString* outOwnerId,
                                              QString* outKind) noexcept;

  int registerToolInternal(uint32_t numericPluginId,
                           const QString& ownerId,
                           const QString& kind,
                           const gridlock_mcp_tool_spec_t* spec,
                           gridlock_mcp_tool_cb_t callback,
                           void* userData);
  int unregisterToolInternal(uint32_t numericPluginId,
                             const QString& ownerId,
                             const QString& rawName);
  int registerResourceInternal(uint32_t numericPluginId,
                               const QString& ownerId,
                               const QString& kind,
                               const gridlock_mcp_resource_spec_t* spec,
                               gridlock_mcp_resource_cb_t callback,
                               void* userData);
  int unregisterResourceInternal(uint32_t numericPluginId,
                                 const QString& ownerId,
                                 const QString& rawSuffix);

  gridlock_mcp_api_t m_vtable = {};
  std::atomic<bool> m_mcpEnabled{false};
  std::atomic<bool> m_readWriteEnabled{false};
  alignas(64) mutable std::mutex m_mutex;
  uint32_t m_fallbackNumericId = 0u;
  QString m_fallbackOwnerId;
  QString m_fallbackKind;
  QVector<RegisteredTool> m_tools;
  QVector<RegisteredResource> m_resources;
};

}  // namespace gridlock::core::mcp
