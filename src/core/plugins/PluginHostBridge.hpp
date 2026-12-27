/// @file PluginHostBridge.hpp
/// @brief Assembles the modular C99 `gridlock_host_api_t` v2.0 vtable and coordinates all `IPluginSubsystem` instances.

#pragma once

#include "../hpc/analysis/MpiCollectiveAnalyzer.hpp"
#include "../hpc/analysis/MpiQueueAnalyzer.hpp"
#include "../mcp/McpPluginBridge.hpp"
#include "IPluginSubsystem.hpp"
#include "PluginUiModels.hpp"
#include "autocmds/AutocmdDispatcher.hpp"
#include "buffers/BufferExtensionStore.hpp"
#include "core_api/CoreApiSubSystem.hpp"
#include "debugger/DebuggerExtensionRegistry.hpp"
#include "debugger/TypeVisualizerBridge.hpp"
#include "extras/MarksAndRegistersStore.hpp"
#include "extras/PluginDiagnosticsStore.hpp"
#include "gridlock/plugin_api.h"
#include "ide/PluginIdeProviderRegistry.hpp"
#include "keymaps/CommandRegistry.hpp"
#include "keymaps/KeymapTrieEngine.hpp"
#include "language/LanguageProviderRegistry.hpp"
#include "ui_surfaces/DeclarativeUiRegistry.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <vector>

#include <QObject>
#include <QPointer>
#include <QString>
#include <QVector>

class IBackendCoordinator;

namespace gridlock::core::plugins {

/// @brief Owns every ABI v2.0 `IPluginSubsystem` and constructs per-plugin `gridlock_host_api_t` vtables (`0x00020000u`).
/// @par Architecture
/// `PluginHostBridge` wires all 8 modular sub-tables (`core`, `buf`, `keymap`, `autocmd`, `dbg`,
/// `ui`, `marks_regs`, `diag`) into a unified host surface bound to a per-plugin
/// `PluginBindingContext`. Shared coordinator, rank, and timeout fields are guarded by `m_mutex`,
/// while UI signals are emitted to the main window on the Qt GUI thread.
class PluginHostBridge : public QObject {
  Q_OBJECT

 public:
  /// @brief Constructs the host bridge and all owned subsystems, optionally binding `coordinator`.
  /// @param coordinator Optional active debugger rank coordinator.
  /// @param parent Optional Qt parent object.
  explicit PluginHostBridge(::IBackendCoordinator* coordinator = nullptr,
                            QObject* parent = nullptr);

  /// @brief Clears all subsystems and tears down host bindings.
  ~PluginHostBridge() override;

  /// @brief Returns the default `gridlock_host_api_t` vtable bound to `m_defaultContext`.
  /// @returns Pointer to the default host API vtable.
  const gridlock_host_api_t* hostApi() const noexcept { return &m_hostApi; }

  /// @brief Builds a per-plugin `gridlock_host_api_t` v2.0 vtable bound to `bindingCtx` with all 8 modular sub-tables populated.
  /// @param bindingCtx Per-plugin binding context stored as `host_ctx`.
  /// @returns Populated `gridlock_host_api_t` value copy.
  gridlock_host_api_t makeHostApi(PluginBindingContext* bindingCtx) const noexcept;

  /// @brief Returns the core allocation, logging, path, and deferred-timer subsystem.
  CoreApiSubSystem* coreSubSystem() noexcept { return &m_coreSubSystem; }
  /// @brief Returns the core subsystem (const overload).
  const CoreApiSubSystem* coreSubSystem() const noexcept { return &m_coreSubSystem; }

  /// @brief Returns the buffer text, extmark, and sign extension store.
  BufferExtensionStore* bufferStore() noexcept { return &m_bufferStore; }
  /// @brief Returns the buffer extension store (const overload).
  const BufferExtensionStore* bufferStore() const noexcept { return &m_bufferStore; }

  /// @brief Returns the plugin Ex-command and palette command registry.
  CommandRegistry* commandRegistry() noexcept { return &m_commandRegistry; }
  /// @brief Returns the command registry (const overload).
  const CommandRegistry* commandRegistry() const noexcept { return &m_commandRegistry; }

  /// @brief Returns the multi-key sequence keymap trie engine.
  KeymapTrieEngine* keymapEngine() noexcept { return &m_keymapEngine; }
  /// @brief Returns the keymap trie engine (const overload).
  const KeymapTrieEngine* keymapEngine() const noexcept { return &m_keymapEngine; }

  /// @brief Returns the autocmd subscription and dispatch engine.
  AutocmdDispatcher* autocmdDispatcher() noexcept { return &m_autocmdDispatcher; }
  /// @brief Returns the autocmd dispatcher (const overload).
  const AutocmdDispatcher* autocmdDispatcher() const noexcept { return &m_autocmdDispatcher; }

  /// @brief Returns the debugger action, memory, MPI, and GDB/MI bridge subsystem.
  DebuggerExtensionRegistry* debuggerRegistry() noexcept { return &m_debuggerRegistry; }
  /// @brief Returns the debugger extension registry (const overload).
  const DebuggerExtensionRegistry* debuggerRegistry() const noexcept { return &m_debuggerRegistry; }

  /// @brief Returns the custom variable type visualizer registry.
  TypeVisualizerBridge* typeVisualizerBridge() noexcept { return &m_typeVisualizerBridge; }
  /// @brief Returns the type visualizer bridge (const overload).
  const TypeVisualizerBridge* typeVisualizerBridge() const noexcept { return &m_typeVisualizerBridge; }

  /// @brief Returns the declarative UI panel, menu, status, and toast registry.
  DeclarativeUiRegistry* uiRegistry() noexcept { return &m_uiRegistry; }
  /// @brief Returns the declarative UI registry (const overload).
  const DeclarativeUiRegistry* uiRegistry() const noexcept { return &m_uiRegistry; }

  /// @brief Returns the marks and registers editor-extras store.
  MarksAndRegistersStore* marksRegsStore() noexcept { return &m_marksRegsStore; }
  /// @brief Returns the marks and registers store (const overload).
  const MarksAndRegistersStore* marksRegsStore() const noexcept { return &m_marksRegsStore; }

  /// @brief Returns the plugin diagnostics store.
  PluginDiagnosticsStore* diagnosticsStore() noexcept { return &m_diagnosticsStore; }
  /// @brief Returns the plugin diagnostics store (const overload).
  const PluginDiagnosticsStore* diagnosticsStore() const noexcept { return &m_diagnosticsStore; }

  /// @brief Returns the unified C99/Lua MCP plugin tool & resource bridge (`host->mcp`).
  gridlock::core::mcp::McpPluginBridge* mcpBridge() noexcept { return &m_mcpBridge; }
  /// @brief Returns the MCP plugin bridge (const overload).
  const gridlock::core::mcp::McpPluginBridge* mcpBridge() const noexcept { return &m_mcpBridge; }

  /// @brief Returns the ABI v2.2 language highlight, injection, fold, and outline provider registry (`host->lang`).
  LanguageProviderRegistry* languageProviderRegistry() noexcept { return &m_langRegistry; }
  /// @brief Returns the language provider registry (const overload).
  const LanguageProviderRegistry* languageProviderRegistry() const noexcept { return &m_langRegistry; }

  /// @brief Returns the ABI v2.2 IDE provider registry (build, refactor, LSP, formatter, icons; `host->ide`).
  PluginIdeProviderRegistry* ideProviderRegistry() noexcept { return &m_ideRegistry; }
  /// @brief Returns the IDE provider registry (const overload).
  const PluginIdeProviderRegistry* ideProviderRegistry() const noexcept { return &m_ideRegistry; }

  /// @brief Broadcasts `onPluginLoaded` to every registered `IPluginSubsystem`.
  /// @param numericPluginId Host-assigned numeric plugin identifier.
  /// @param pluginId Canonical string plugin identifier.
  void notifyPluginLoaded(uint32_t numericPluginId, const QString& pluginId);

  /// @brief Broadcasts `onPluginUnloading` to every subsystem so all resources owned by `numericPluginId` are purged prior to `QLibrary::unload()`.
  /// @param numericPluginId Host-assigned numeric plugin identifier.
  /// @param pluginId Canonical string plugin identifier.
  void notifyPluginUnloading(uint32_t numericPluginId, const QString& pluginId);

  /// @brief Resets every owned `IPluginSubsystem` to an empty state.
  void clearAllSubsystems();

  /// @brief Rebinds the `IBackendCoordinator` used by debugger host callbacks.
  /// @param coordinator Coordinator instance, or null to unbind.
  void setCoordinator(::IBackendCoordinator* coordinator);

  /// @brief Returns the currently bound `IBackendCoordinator`, or null if unbound or destroyed.
  /// @returns Active coordinator pointer or null.
  ::IBackendCoordinator* coordinator() const;

  /// @brief Binds an external `MpiCollectiveAnalyzer` (falling back to the owned analyzer when null).
  /// @param analyzer External collective analyzer or null.
  void setCollectiveAnalyzer(gridlock::core::MpiCollectiveAnalyzer* analyzer);

  /// @brief Returns the active `MpiCollectiveAnalyzer` (external if alive, otherwise owned).
  /// @returns Non-null pointer to the active collective analyzer.
  const gridlock::core::MpiCollectiveAnalyzer* collectiveAnalyzer() const noexcept;

  /// @brief Binds an external `MpiQueueAnalyzer` (falling back to the owned analyzer when null).
  /// @param analyzer External queue analyzer or null.
  void setQueueAnalyzer(gridlock::core::MpiQueueAnalyzer* analyzer);

  /// @brief Returns the active `MpiQueueAnalyzer` (external if alive, otherwise owned).
  /// @returns Non-null pointer to the active queue analyzer.
  const gridlock::core::MpiQueueAnalyzer* queueAnalyzer() const noexcept;

  /// @brief Installs a re-entrancy scope hook invoked with `true` on entering a plugin callback and `false` on exit.
  /// @param hook Scope entry/exit callback hook.
  void setCallbackScopeHook(std::function<void(bool)> hook) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_callbackScopeHook = std::move(hook);
  }

  /// @brief Updates the default MPI rank used when plugin callbacks request rank `-1`.
  /// @param rank Focused MPI rank index.
  void setActiveRank(int32_t rank) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_activeRank = rank;
  }

  /// @brief Returns the currently focused MPI rank (`0` by default).
  /// @returns Active MPI rank index.
  int32_t activeRank() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_activeRank;
  }

  /// @brief Sets the synchronous GDB/MI request timeout, clamped to at least `10 ms`.
  /// @param timeout Request timeout duration.
  void setRequestTimeout(std::chrono::milliseconds timeout) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_timeout = (std::max)(std::chrono::milliseconds(10), timeout);
  }

  /// @brief Returns the configured synchronous GDB/MI request timeout.
  /// @returns Request timeout in milliseconds.
  std::chrono::milliseconds requestTimeout() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_timeout;
  }

  /// @brief Returns the total number of live host heap allocations tracked by `CoreApiSubSystem`.
  /// @returns Count of unfreed host-tracked plugin allocations.
  int32_t liveAllocationCount() const noexcept { return m_coreSubSystem.liveAllocationCount(); }

  /// @brief Reclaims any tracked host heap allocations still owned by `ctx` after plugin shutdown.
  /// @param ctx Plugin binding context to clean up.
  /// @returns Number of reclaimed heap blocks.
  size_t reclaimPluginAllocations(PluginBindingContext* ctx) noexcept {
    return m_coreSubSystem.reclaimContextAllocations(ctx);
  }

  /// @brief Purges all UI, debugger, and editor resources associated with `pluginId`.
  /// @param pluginId Canonical string identifier of the plugin.
  void unregisterPluginResources(const QString& pluginId);

  /// @brief Returns all registered variable-inspector context actions.
  QVector<RegisteredVariableAction> variableActions() const;
  /// @brief Returns registered variable actions whose type regex matches `typeName`.
  /// @param typeName Variable C/C++ type string.
  QVector<RegisteredVariableAction> matchingVariableActions(const QString& typeName) const;
  /// @brief Returns all registered command-palette actions.
  QVector<RegisteredCommandAction> commandActions() const;
  /// @brief Returns all registered main-menu actions.
  QVector<RegisteredMenuAction> menuActions() const;
  /// @brief Returns all registered status-bar items.
  QVector<PluginStatusItem> statusItems() const;
  /// @brief Returns registered context-menu actions, optionally filtered by `surface`.
  /// @param surface Target IDE surface enum (`0` returns all surfaces).
  QVector<RegisteredContextAction> contextActions(GridLockContextSurface surface = 0) const;
  /// @brief Returns context-menu actions matching `surface` and `filterTarget`.
  /// @param surface Target IDE surface enum.
  /// @param filterTarget Type, symbol, or file string matched against action regexes.
  QVector<RegisteredContextAction> matchingContextActions(GridLockContextSurface surface,
                                                          const QString& filterTarget) const;
  /// @brief Returns editor annotations registered by plugins, optionally filtered by `filePath`.
  /// @param filePath Optional source path filter.
  QVector<PluginEditorAnnotation> editorAnnotations(const QString& filePath = QString()) const;
  /// @brief Returns all active plugin report panels.
  QVector<PluginReportPanel> reportPanels() const;

  /// @brief Invokes a registered variable action callback with `varCtx` inside the bridge's re-entrancy scope.
  /// @param actionId Registered variable action identifier.
  /// @param varCtx Variable metadata payload passed to the plugin.
  /// @returns `GRIDLOCK_OK` on success or an error status.
  GridLockStatus invokeVariableAction(const QString& actionId, const GridLockVariableContext& varCtx);
  /// @brief Invokes a registered command action callback with `cmdSpec`.
  /// @param commandId Registered command identifier.
  /// @param cmdSpec Command invocation arguments.
  /// @returns `GRIDLOCK_OK` on success or an error status.
  GridLockStatus invokeCommandAction(const QString& commandId, const GridLockCommandSpec& cmdSpec);
  /// @brief Invokes a registered menu action callback with `cmdSpec`.
  /// @param actionId Registered menu action identifier.
  /// @param cmdSpec Command invocation arguments.
  /// @returns `GRIDLOCK_OK` on success or an error status.
  GridLockStatus invokeMenuAction(const QString& actionId, const GridLockCommandSpec& cmdSpec);
  /// @brief Invokes the click callback attached to status-bar item `itemId`.
  /// @param itemId Registered status item identifier.
  /// @returns `GRIDLOCK_OK` on success or an error status.
  GridLockStatus invokeStatusItem(const QString& itemId);
  /// @brief Invokes a registered context-menu action callback with `surfaceCtx`.
  /// @param actionId Registered context action identifier.
  /// @param surfaceCtx Target surface context payload.
  /// @returns `GRIDLOCK_OK` on success or an error status.
  GridLockStatus invokeContextAction(const QString& actionId, const GridLockSurfaceContext& surfaceCtx);

 signals:
  /// @brief Emitted when a plugin logs a message through `core->log_message`.
  void pluginLogReceived(const QString& pluginId, int level, const QString& message);
  /// @brief Emitted when a plugin publishes a structured JSON telemetry event.
  void structuredEventEmitted(const QString& channel, const QString& jsonPayload);
  /// @brief Emitted when variable or command action registries change.
  void registeredActionsChanged();
  /// @brief Emitted synchronously to request a host message box on the GUI thread.
  void messageBoxRequested(const QString& pluginId, int severity, int buttons,
                           const QString& title, const QString& body,
                           int32_t* outResult, bool* outHandled);
  /// @brief Emitted synchronously to request a host text-input dialog on the GUI thread.
  void promptInputRequested(const QString& pluginId, const QString& title, const QString& label,
                            const QString& defaultValue, QString* outValue,
                            bool* outAccepted, bool* outHandled);
  /// @brief Emitted when a plugin requests a transient toast notification.
  void toastRequested(const QString& pluginId, int severity, const QString& title,
                      const QString& body, int durationMs);
  /// @brief Emitted when plugin menu registrations change.
  void menuActionsChanged();
  /// @brief Emitted when a plugin inserts or updates a status-bar item.
  void statusItemUpdated(const gridlock::core::plugins::PluginStatusItem& item);
  /// @brief Emitted when a plugin removes a status-bar item.
  void statusItemRemoved(const QString& pluginId, const QString& itemId);
  /// @brief Emitted when plugin context-menu registrations change.
  void contextActionsChanged();
  /// @brief Emitted when a plugin requests source editor navigation to `filePath`.
  void navigateRequested(const QString& pluginId, const QString& filePath, int line, int column);
  /// @brief Emitted when a plugin inserts or updates an editor annotation.
  void editorAnnotationUpdated(const gridlock::core::plugins::PluginEditorAnnotation& annotation);
  /// @brief Emitted when a plugin clears editor annotations matching `idPrefix`.
  void editorAnnotationsCleared(const QString& pluginId, const QString& idPrefix);
  /// @brief Emitted synchronously to populate `outTheme` from the active `ThemeManager`.
  void themeInfoRequested(GridLockThemeInfo* outTheme, bool* outHandled);
  /// @brief Emitted when a plugin publishes or updates a dockable report panel.
  void reportViewPublished(const gridlock::core::plugins::PluginReportPanel& panel);
  /// @brief Emitted when a plugin closes a dockable report panel.
  void reportViewClosed(const QString& pluginId, const QString& panelId);

 private:
  CoreApiSubSystem m_coreSubSystem;
  BufferExtensionStore m_bufferStore;
  CommandRegistry m_commandRegistry;
  AutocmdDispatcher m_autocmdDispatcher;
  KeymapTrieEngine m_keymapEngine;
  TypeVisualizerBridge m_typeVisualizerBridge;
  DebuggerExtensionRegistry m_debuggerRegistry;
  DeclarativeUiRegistry m_uiRegistry;
  MarksAndRegistersStore m_marksRegsStore;
  PluginDiagnosticsStore m_diagnosticsStore;
  gridlock::core::mcp::McpPluginBridge m_mcpBridge;
  LanguageProviderRegistry m_langRegistry;
  PluginIdeProviderRegistry m_ideRegistry;
  std::vector<IPluginSubsystem*> m_subsystems;

  PluginBindingContext m_defaultContext = {};
  gridlock_host_api_t m_hostApi = {};
  mutable std::mutex m_mutex;
  QPointer<::IBackendCoordinator> m_coordinator;
  gridlock::core::MpiCollectiveAnalyzer m_ownedCollectiveAnalyzer;
  QPointer<gridlock::core::MpiCollectiveAnalyzer> m_externalCollectiveAnalyzer;
  gridlock::core::MpiQueueAnalyzer m_ownedQueueAnalyzer;
  QPointer<gridlock::core::MpiQueueAnalyzer> m_externalQueueAnalyzer;
  std::function<void(bool)> m_callbackScopeHook;
  int32_t m_activeRank = 0;
  std::chrono::milliseconds m_timeout = std::chrono::milliseconds(2500);
};

}  // namespace gridlock::core::plugins
