/**
 * @file PluginHostBridge.hpp
 * @brief Assembles the modular C99 `gridlock_host_api_t` v2.0 vtable and coordinates `IPluginSubsystem` instances.
 */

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

/**
 * @class PluginHostBridge
 * @brief Owns the v2.0 `IPluginSubsystem` instances (`core_api`, `buffers`, `keymaps`, `autocmds`)
 *        and exposes `gridlock_host_api_t` (`0x00020000u`) with Milestone 2 sub-tables set to `NULL`.
 */
class PluginHostBridge : public QObject {
  Q_OBJECT

 public:
  explicit PluginHostBridge(gridlock::GdbRankCoordinator* coordinator = nullptr,
                            QObject* parent = nullptr);
  ~PluginHostBridge() override;

  const gridlock_host_api_t* hostApi() const noexcept { return &m_hostApi; }

  /**
   * @brief Builds a per-plugin `gridlock_host_api_t` v2.0 vtable bound to @p bindingCtx.
   *
   * Populates `core`, `buf`, `keymap`, and `autocmd` in Milestone 1 while keeping
   * Milestone 2 pointers (`dbg`, `ui`, `marks_regs`, `diag`) explicitly `nullptr`.
   */
  gridlock_host_api_t makeHostApi(PluginBindingContext* bindingCtx) const noexcept;

  CoreApiSubSystem* coreSubSystem() noexcept { return &m_coreSubSystem; }
  const CoreApiSubSystem* coreSubSystem() const noexcept { return &m_coreSubSystem; }

  BufferExtensionStore* bufferStore() noexcept { return &m_bufferStore; }
  const BufferExtensionStore* bufferStore() const noexcept { return &m_bufferStore; }

  CommandRegistry* commandRegistry() noexcept { return &m_commandRegistry; }
  const CommandRegistry* commandRegistry() const noexcept { return &m_commandRegistry; }

  KeymapTrieEngine* keymapEngine() noexcept { return &m_keymapEngine; }
  const KeymapTrieEngine* keymapEngine() const noexcept { return &m_keymapEngine; }

  AutocmdDispatcher* autocmdDispatcher() noexcept { return &m_autocmdDispatcher; }
  const AutocmdDispatcher* autocmdDispatcher() const noexcept { return &m_autocmdDispatcher; }

  DebuggerExtensionRegistry* debuggerRegistry() noexcept { return &m_debuggerRegistry; }
  const DebuggerExtensionRegistry* debuggerRegistry() const noexcept { return &m_debuggerRegistry; }

  TypeVisualizerBridge* typeVisualizerBridge() noexcept { return &m_typeVisualizerBridge; }
  const TypeVisualizerBridge* typeVisualizerBridge() const noexcept { return &m_typeVisualizerBridge; }

  DeclarativeUiRegistry* uiRegistry() noexcept { return &m_uiRegistry; }
  const DeclarativeUiRegistry* uiRegistry() const noexcept { return &m_uiRegistry; }

  MarksAndRegistersStore* marksRegsStore() noexcept { return &m_marksRegsStore; }
  const MarksAndRegistersStore* marksRegsStore() const noexcept { return &m_marksRegsStore; }

  PluginDiagnosticsStore* diagnosticsStore() noexcept { return &m_diagnosticsStore; }
  const PluginDiagnosticsStore* diagnosticsStore() const noexcept { return &m_diagnosticsStore; }

  void notifyPluginLoaded(uint32_t numericPluginId, const QString& pluginId);
  void notifyPluginUnloading(uint32_t numericPluginId, const QString& pluginId);
  void clearAllSubsystems();

  void setCoordinator(gridlock::GdbRankCoordinator* coordinator);
  gridlock::GdbRankCoordinator* coordinator() const;

  void setCollectiveAnalyzer(gridlock::core::MpiCollectiveAnalyzer* analyzer);
  const gridlock::core::MpiCollectiveAnalyzer* collectiveAnalyzer() const noexcept;

  void setQueueAnalyzer(gridlock::core::MpiQueueAnalyzer* analyzer);
  const gridlock::core::MpiQueueAnalyzer* queueAnalyzer() const noexcept;

  void setCallbackScopeHook(std::function<void(bool)> hook) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_callbackScopeHook = std::move(hook);
  }
  void setActiveRank(int32_t rank) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_activeRank = rank;
  }
  int32_t activeRank() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_activeRank;
  }
  void setRequestTimeoutMs(int timeoutMs) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_timeoutMs = std::max(10, timeoutMs);
  }
  int requestTimeoutMs() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_timeoutMs;
  }

  int32_t liveAllocationCount() const noexcept { return m_coreSubSystem.liveAllocationCount(); }
  size_t reclaimPluginAllocations(PluginBindingContext* ctx) noexcept {
    return m_coreSubSystem.reclaimContextAllocations(ctx);
  }

  void unregisterPluginResources(const QString& pluginId);

  // Workstation dock/menu models (wired to `dbg` / `ui` sub-tables in Milestone 2).
  QVector<RegisteredVariableAction> variableActions() const;
  QVector<RegisteredVariableAction> matchingVariableActions(const QString& typeName) const;
  QVector<RegisteredCommandAction> commandActions() const;
  QVector<RegisteredMenuAction> menuActions() const;
  QVector<PluginStatusItem> statusItems() const;
  QVector<RegisteredContextAction> contextActions(GridLockContextSurface surface = 0) const;
  QVector<RegisteredContextAction> matchingContextActions(GridLockContextSurface surface,
                                                          const QString& filterTarget) const;
  QVector<PluginEditorAnnotation> editorAnnotations(const QString& filePath = QString()) const;
  QVector<PluginReportPanel> reportPanels() const;

  GridLockStatus invokeVariableAction(const QString& actionId, const GridLockVariableContext& varCtx);
  GridLockStatus invokeCommandAction(const QString& commandId, const GridLockCommandSpec& cmdSpec);
  GridLockStatus invokeMenuAction(const QString& actionId, const GridLockCommandSpec& cmdSpec);
  GridLockStatus invokeStatusItem(const QString& itemId);
  GridLockStatus invokeContextAction(const QString& actionId, const GridLockSurfaceContext& surfaceCtx);

 signals:
  void pluginLogReceived(const QString& pluginId, int level, const QString& message);
  void structuredEventEmitted(const QString& channel, const QString& jsonPayload);
  void registeredActionsChanged();
  void messageBoxRequested(const QString& pluginId, int severity, int buttons,
                           const QString& title, const QString& body,
                           int32_t* outResult, bool* outHandled);
  void promptInputRequested(const QString& pluginId, const QString& title, const QString& label,
                            const QString& defaultValue, QString* outValue,
                            bool* outAccepted, bool* outHandled);
  void toastRequested(const QString& pluginId, int severity, const QString& title,
                      const QString& body, int durationMs);
  void menuActionsChanged();
  void statusItemUpdated(const gridlock::core::plugins::PluginStatusItem& item);
  void statusItemRemoved(const QString& pluginId, const QString& itemId);
  void contextActionsChanged();
  void navigateRequested(const QString& pluginId, const QString& filePath, int line, int column);
  void editorAnnotationUpdated(const gridlock::core::plugins::PluginEditorAnnotation& annotation);
  void editorAnnotationsCleared(const QString& pluginId, const QString& idPrefix);
  void themeInfoRequested(GridLockThemeInfo* outTheme, bool* outHandled);
  void reportViewPublished(const gridlock::core::plugins::PluginReportPanel& panel);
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

  PluginBindingContext m_defaultContext{};
  gridlock_host_api_t m_hostApi{};
  mutable std::mutex m_mutex;
  QPointer<gridlock::GdbRankCoordinator> m_coordinator;
  gridlock::core::MpiCollectiveAnalyzer m_ownedCollectiveAnalyzer;
  QPointer<gridlock::core::MpiCollectiveAnalyzer> m_externalCollectiveAnalyzer;
  gridlock::core::MpiQueueAnalyzer m_ownedQueueAnalyzer;
  QPointer<gridlock::core::MpiQueueAnalyzer> m_externalQueueAnalyzer;
  std::function<void(bool)> m_callbackScopeHook;
  int32_t m_activeRank = 0;
  int m_timeoutMs = 2500;

  QVector<RegisteredVariableAction> m_variableActions;
  QVector<RegisteredCommandAction> m_commandActions;
  QVector<RegisteredMenuAction> m_menuActions;
  QVector<PluginStatusItem> m_statusItems;
  QVector<RegisteredContextAction> m_contextActions;
  QVector<PluginEditorAnnotation> m_editorAnnotations;
  QVector<PluginReportPanel> m_reportPanels;
};

}  // namespace gridlock::core::plugins
