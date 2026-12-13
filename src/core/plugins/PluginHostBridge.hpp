// Assembles the modular C99 `gridlock_host_api_t` v2.0 vtable and coordinates
// all `IPluginSubsystem` instances.

#pragma once

#include "../hpc/analysis/MpiCollectiveAnalyzer.hpp"
#include "../hpc/analysis/MpiQueueAnalyzer.hpp"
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
#include "keymaps/CommandRegistry.hpp"
#include "keymaps/KeymapTrieEngine.hpp"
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

namespace gridlock {
class GdbRankCoordinator;
}  // namespace gridlock

namespace gridlock::core::plugins {

// Owns every ABI v2.0 `IPluginSubsystem` and constructs per-plugin
// `gridlock_host_api_t` vtables (`0x00020000u`).
//
// `PluginHostBridge` wires all 8 modular sub-tables (`core`, `buf`, `keymap`,
// `autocmd`, `dbg`, `ui`, `marks_regs`, `diag`) into a unified host surface
// bound to a per-plugin `PluginBindingContext`. Shared coordinator, rank, and
// timeout fields are guarded by `m_mutex`, while UI signals are emitted to the
// main window on the Qt GUI thread.
class PluginHostBridge : public QObject {
  Q_OBJECT

 public:
  // Constructs the host bridge and all owned subsystems, optionally binding
  // `coordinator`.
  explicit PluginHostBridge(gridlock::GdbRankCoordinator* coordinator = nullptr,
                            QObject* parent = nullptr);

  // Clears all subsystems and tears down host bindings.
  ~PluginHostBridge() override;

  // Returns the default `gridlock_host_api_t` vtable bound to
  // `m_defaultContext`.
  const gridlock_host_api_t* hostApi() const noexcept { return &m_hostApi; }

  // Builds a per-plugin `gridlock_host_api_t` v2.0 vtable bound to `bindingCtx`
  // with all 8 modular sub-tables (`core`, `buf`, `keymap`, `autocmd`, `dbg`,
  // `ui`, `marks_regs`, `diag`) populated.
  gridlock_host_api_t makeHostApi(PluginBindingContext* bindingCtx) const noexcept;

  // Returns the core allocation, logging, path, and deferred-timer subsystem.
  CoreApiSubSystem* coreSubSystem() noexcept { return &m_coreSubSystem; }
  // Returns the core subsystem (const overload).
  const CoreApiSubSystem* coreSubSystem() const noexcept { return &m_coreSubSystem; }

  // Returns the buffer text, extmark, and sign extension store.
  BufferExtensionStore* bufferStore() noexcept { return &m_bufferStore; }
  // Returns the buffer extension store (const overload).
  const BufferExtensionStore* bufferStore() const noexcept { return &m_bufferStore; }

  // Returns the plugin Ex-command and palette command registry.
  CommandRegistry* commandRegistry() noexcept { return &m_commandRegistry; }
  // Returns the command registry (const overload).
  const CommandRegistry* commandRegistry() const noexcept { return &m_commandRegistry; }

  // Returns the multi-key sequence keymap trie engine.
  KeymapTrieEngine* keymapEngine() noexcept { return &m_keymapEngine; }
  // Returns the keymap trie engine (const overload).
  const KeymapTrieEngine* keymapEngine() const noexcept { return &m_keymapEngine; }

  // Returns the autocmd subscription and dispatch engine.
  AutocmdDispatcher* autocmdDispatcher() noexcept { return &m_autocmdDispatcher; }
  // Returns the autocmd dispatcher (const overload).
  const AutocmdDispatcher* autocmdDispatcher() const noexcept { return &m_autocmdDispatcher; }

  // Returns the debugger action, memory, MPI, and GDB/MI bridge subsystem.
  DebuggerExtensionRegistry* debuggerRegistry() noexcept { return &m_debuggerRegistry; }
  // Returns the debugger extension registry (const overload).
  const DebuggerExtensionRegistry* debuggerRegistry() const noexcept { return &m_debuggerRegistry; }

  // Returns the custom variable type visualizer registry.
  TypeVisualizerBridge* typeVisualizerBridge() noexcept { return &m_typeVisualizerBridge; }
  // Returns the type visualizer bridge (const overload).
  const TypeVisualizerBridge* typeVisualizerBridge() const noexcept { return &m_typeVisualizerBridge; }

  // Returns the declarative UI panel, menu, status, and toast registry.
  DeclarativeUiRegistry* uiRegistry() noexcept { return &m_uiRegistry; }
  // Returns the declarative UI registry (const overload).
  const DeclarativeUiRegistry* uiRegistry() const noexcept { return &m_uiRegistry; }

  // Returns the marks and registers editor-extras store.
  MarksAndRegistersStore* marksRegsStore() noexcept { return &m_marksRegsStore; }
  // Returns the marks and registers store (const overload).
  const MarksAndRegistersStore* marksRegsStore() const noexcept { return &m_marksRegsStore; }

  // Returns the plugin diagnostics store.
  PluginDiagnosticsStore* diagnosticsStore() noexcept { return &m_diagnosticsStore; }
  // Returns the plugin diagnostics store (const overload).
  const PluginDiagnosticsStore* diagnosticsStore() const noexcept { return &m_diagnosticsStore; }

  // Broadcasts `onPluginLoaded` to every registered `IPluginSubsystem`.
  void notifyPluginLoaded(uint32_t numericPluginId, const QString& pluginId);

  // Broadcasts `onPluginUnloading` to every subsystem so all resources owned
  // by `numericPluginId` are purged prior to `QLibrary::unload()`.
  void notifyPluginUnloading(uint32_t numericPluginId, const QString& pluginId);

  // Resets every owned `IPluginSubsystem` to an empty state.
  void clearAllSubsystems();

  // Rebinds the `GdbRankCoordinator` used by debugger host callbacks.
  void setCoordinator(gridlock::GdbRankCoordinator* coordinator);

  // Returns the currently bound `GdbRankCoordinator`, or null if unbound or
  // destroyed.
  gridlock::GdbRankCoordinator* coordinator() const;

  // Binds an external `MpiCollectiveAnalyzer` (falling back to the owned
  // analyzer when null).
  void setCollectiveAnalyzer(gridlock::core::MpiCollectiveAnalyzer* analyzer);

  // Returns the active `MpiCollectiveAnalyzer` (external if alive, otherwise
  // owned).
  const gridlock::core::MpiCollectiveAnalyzer* collectiveAnalyzer() const noexcept;

  // Binds an external `MpiQueueAnalyzer` (falling back to the owned analyzer
  // when null).
  void setQueueAnalyzer(gridlock::core::MpiQueueAnalyzer* analyzer);

  // Returns the active `MpiQueueAnalyzer` (external if alive, otherwise owned).
  const gridlock::core::MpiQueueAnalyzer* queueAnalyzer() const noexcept;

  // Installs a re-entrancy scope hook invoked with `true` on entering a plugin
  // callback and `false` on exit.
  void setCallbackScopeHook(std::function<void(bool)> hook) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_callbackScopeHook = std::move(hook);
  }

  // Updates the default MPI rank used when plugin callbacks request rank `-1`.
  void setActiveRank(int32_t rank) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_activeRank = rank;
  }

  // Returns the currently focused MPI rank (`0` by default).
  int32_t activeRank() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_activeRank;
  }

  // Sets the synchronous GDB/MI request timeout, clamped to at least `10 ms`.
  void setRequestTimeout(std::chrono::milliseconds timeout) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_timeout = (std::max)(std::chrono::milliseconds(10), timeout);
  }

  // Returns the configured synchronous GDB/MI request timeout.
  std::chrono::milliseconds requestTimeout() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_timeout;
  }

  // Returns the total number of live host heap allocations tracked by
  // `CoreApiSubSystem`.
  int32_t liveAllocationCount() const noexcept { return m_coreSubSystem.liveAllocationCount(); }

  // Reclaims any tracked host heap allocations still owned by `ctx` after
  // plugin shutdown and returns the reclaimed block count.
  size_t reclaimPluginAllocations(PluginBindingContext* ctx) noexcept {
    return m_coreSubSystem.reclaimContextAllocations(ctx);
  }

  // Purges all UI, debugger, and editor resources associated with `pluginId`.
  void unregisterPluginResources(const QString& pluginId);

  // Returns all registered variable-inspector context actions.
  QVector<RegisteredVariableAction> variableActions() const;
  // Returns registered variable actions whose type regex matches `typeName`.
  QVector<RegisteredVariableAction> matchingVariableActions(const QString& typeName) const;
  // Returns all registered command-palette actions.
  QVector<RegisteredCommandAction> commandActions() const;
  // Returns all registered main-menu actions.
  QVector<RegisteredMenuAction> menuActions() const;
  // Returns all registered status-bar items.
  QVector<PluginStatusItem> statusItems() const;
  // Returns registered context-menu actions, optionally filtered by `surface`.
  QVector<RegisteredContextAction> contextActions(GridLockContextSurface surface = 0) const;
  // Returns context-menu actions matching `surface` and `filterTarget`.
  QVector<RegisteredContextAction> matchingContextActions(GridLockContextSurface surface,
                                                          const QString& filterTarget) const;
  // Returns editor annotations registered by plugins, optionally filtered by
  // `filePath`.
  QVector<PluginEditorAnnotation> editorAnnotations(const QString& filePath = QString()) const;
  // Returns all active plugin report panels.
  QVector<PluginReportPanel> reportPanels() const;

  // Invokes a registered variable action callback with `varCtx` inside the
  // bridge's re-entrancy scope.
  GridLockStatus invokeVariableAction(const QString& actionId, const GridLockVariableContext& varCtx);
  // Invokes a registered command action callback with `cmdSpec`.
  GridLockStatus invokeCommandAction(const QString& commandId, const GridLockCommandSpec& cmdSpec);
  // Invokes a registered menu action callback with `cmdSpec`.
  GridLockStatus invokeMenuAction(const QString& actionId, const GridLockCommandSpec& cmdSpec);
  // Invokes the click callback attached to status-bar item `itemId`.
  GridLockStatus invokeStatusItem(const QString& itemId);
  // Invokes a registered context-menu action callback with `surfaceCtx`.
  GridLockStatus invokeContextAction(const QString& actionId, const GridLockSurfaceContext& surfaceCtx);

 signals:
  // Emitted when a plugin logs a message through `core->log_message`.
  void pluginLogReceived(const QString& pluginId, int level, const QString& message);
  // Emitted when a plugin publishes a structured JSON telemetry event.
  void structuredEventEmitted(const QString& channel, const QString& jsonPayload);
  // Emitted when variable or command action registries change.
  void registeredActionsChanged();
  // Emitted synchronously to request a host message box on the GUI thread.
  void messageBoxRequested(const QString& pluginId, int severity, int buttons,
                           const QString& title, const QString& body,
                           int32_t* outResult, bool* outHandled);
  // Emitted synchronously to request a host text-input dialog on the GUI
  // thread.
  void promptInputRequested(const QString& pluginId, const QString& title, const QString& label,
                            const QString& defaultValue, QString* outValue,
                            bool* outAccepted, bool* outHandled);
  // Emitted when a plugin requests a transient toast notification.
  void toastRequested(const QString& pluginId, int severity, const QString& title,
                      const QString& body, int durationMs);
  // Emitted when plugin menu registrations change.
  void menuActionsChanged();
  // Emitted when a plugin inserts or updates a status-bar item.
  void statusItemUpdated(const gridlock::core::plugins::PluginStatusItem& item);
  // Emitted when a plugin removes a status-bar item.
  void statusItemRemoved(const QString& pluginId, const QString& itemId);
  // Emitted when plugin context-menu registrations change.
  void contextActionsChanged();
  // Emitted when a plugin requests source editor navigation to `filePath`.
  void navigateRequested(const QString& pluginId, const QString& filePath, int line, int column);
  // Emitted when a plugin inserts or updates an editor annotation.
  void editorAnnotationUpdated(const gridlock::core::plugins::PluginEditorAnnotation& annotation);
  // Emitted when a plugin clears editor annotations matching `idPrefix`.
  void editorAnnotationsCleared(const QString& pluginId, const QString& idPrefix);
  // Emitted synchronously to populate `outTheme` from the active `ThemeManager`.
  void themeInfoRequested(GridLockThemeInfo* outTheme, bool* outHandled);
  // Emitted when a plugin publishes or updates a dockable report panel.
  void reportViewPublished(const gridlock::core::plugins::PluginReportPanel& panel);
  // Emitted when a plugin closes a dockable report panel.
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
  std::vector<IPluginSubsystem*> m_subsystems;

  PluginBindingContext m_defaultContext = {};
  gridlock_host_api_t m_hostApi = {};
  mutable std::mutex m_mutex;
  QPointer<gridlock::GdbRankCoordinator> m_coordinator;
  gridlock::core::MpiCollectiveAnalyzer m_ownedCollectiveAnalyzer;
  QPointer<gridlock::core::MpiCollectiveAnalyzer> m_externalCollectiveAnalyzer;
  gridlock::core::MpiQueueAnalyzer m_ownedQueueAnalyzer;
  QPointer<gridlock::core::MpiQueueAnalyzer> m_externalQueueAnalyzer;
  std::function<void(bool)> m_callbackScopeHook;
  int32_t m_activeRank = 0;
  std::chrono::milliseconds m_timeout = std::chrono::milliseconds(2500);
};

}  // namespace gridlock::core::plugins
