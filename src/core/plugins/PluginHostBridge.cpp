/**
 * @file PluginHostBridge.cpp
 * @brief Implementation of `PluginHostBridge` v2.0 vtable assembly and `IPluginSubsystem` lifecycle routing.
 */

#include "PluginHostBridge.hpp"

#include "../hpc/gdb/GdbRankCoordinator.hpp"

namespace gridlock::core::plugins {

PluginHostBridge::PluginHostBridge(gridlock::GdbRankCoordinator* coordinator, QObject* parent)
    : QObject(parent),
      m_coreSubSystem(this),
      m_bufferStore(this),
      m_commandRegistry(this),
      m_autocmdDispatcher(this),
      m_keymapEngine(&m_commandRegistry, &m_autocmdDispatcher, this),
      m_typeVisualizerBridge(this),
      m_debuggerRegistry(&m_typeVisualizerBridge, this),
      m_uiRegistry(this),
      m_marksRegsStore(&m_bufferStore, this),
      m_diagnosticsStore(&m_bufferStore, this),
      m_coordinator(coordinator),
      m_ownedCollectiveAnalyzer(coordinator, this) {
  qRegisterMetaType<gridlock::core::plugins::PluginStatusItem>("gridlock::core::plugins::PluginStatusItem");
  qRegisterMetaType<gridlock::core::plugins::PluginEditorAnnotation>("gridlock::core::plugins::PluginEditorAnnotation");
  qRegisterMetaType<gridlock::core::plugins::PluginReportPanel>("gridlock::core::plugins::PluginReportPanel");

  m_subsystems = {
      &m_coreSubSystem,
      &m_bufferStore,
      &m_commandRegistry,
      &m_keymapEngine,
      &m_autocmdDispatcher,
      &m_typeVisualizerBridge,
      &m_debuggerRegistry,
      &m_uiRegistry,
      &m_marksRegsStore,
      &m_diagnosticsStore,
  };

  m_defaultContext.bridge = this;
  m_defaultContext.numericPluginId = 0u;
  m_defaultContext.pluginId = QStringLiteral("host");
  m_hostApi = makeHostApi(&m_defaultContext);
  m_defaultContext.boundApi = &m_hostApi;

  connect(&m_coreSubSystem, &CoreApiSubSystem::logMessageReceived,
          this, &PluginHostBridge::pluginLogReceived);
  connect(&m_commandRegistry, &CommandRegistry::commandsChanged,
          this, &PluginHostBridge::registeredActionsChanged);
  connect(&m_keymapEngine, &KeymapTrieEngine::keymapsChanged,
          this, &PluginHostBridge::registeredActionsChanged);
  connect(&m_bufferStore, &BufferExtensionStore::bufferEngineRebound,
          this, [this](uint64_t bufId) {
            m_marksRegsStore.rebindBufferAnchors(bufId);
            m_diagnosticsStore.rebindBufferAnchors(bufId);
          });
}

PluginHostBridge::~PluginHostBridge() {
  clearAllSubsystems();
}

gridlock_host_api_t PluginHostBridge::makeHostApi(PluginBindingContext* bindingCtx) const noexcept {
  gridlock_host_api_t api{};
  api.api_version = GRIDLOCK_PLUGIN_API_VERSION;
  api.struct_size = static_cast<uint32_t>(sizeof(gridlock_host_api_t));
  api.host_ctx = bindingCtx;
  api.core = m_coreSubSystem.vtable();
  api.buf = m_bufferStore.vtable();
  api.keymap = m_keymapEngine.vtable();
  api.autocmd = m_autocmdDispatcher.vtable();
  api.dbg = m_debuggerRegistry.vtable();
  api.ui = m_uiRegistry.vtable();
  api.marks_regs = m_marksRegsStore.vtable();
  api.diag = m_diagnosticsStore.vtable();
  return api;
}

void PluginHostBridge::notifyPluginLoaded(uint32_t numericPluginId, const QString& pluginId) {
  for (IPluginSubsystem* subsystem : m_subsystems) {
    subsystem->onPluginLoaded(numericPluginId, pluginId);
  }
}

void PluginHostBridge::notifyPluginUnloading(uint32_t numericPluginId, const QString& pluginId) {
  for (auto it = m_subsystems.rbegin(); it != m_subsystems.rend(); ++it) {
    (*it)->onPluginUnloading(numericPluginId, pluginId);
  }
  if (!pluginId.isEmpty()) {
    unregisterPluginResources(pluginId);
  }
}

void PluginHostBridge::clearAllSubsystems() {
  for (auto it = m_subsystems.rbegin(); it != m_subsystems.rend(); ++it) {
    (*it)->clearAll();
  }
}

void PluginHostBridge::setCoordinator(gridlock::GdbRankCoordinator* coordinator) {
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_coordinator = coordinator;
  }
  m_ownedCollectiveAnalyzer.setCoordinator(coordinator);
  m_ownedQueueAnalyzer.setCoordinator(coordinator);
}

gridlock::GdbRankCoordinator* PluginHostBridge::coordinator() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_coordinator.data();
}

void PluginHostBridge::setCollectiveAnalyzer(gridlock::core::MpiCollectiveAnalyzer* analyzer) {
  m_externalCollectiveAnalyzer = analyzer;
}

const gridlock::core::MpiCollectiveAnalyzer* PluginHostBridge::collectiveAnalyzer() const noexcept {
  return m_externalCollectiveAnalyzer ? m_externalCollectiveAnalyzer.data()
                                      : &m_ownedCollectiveAnalyzer;
}

void PluginHostBridge::setQueueAnalyzer(gridlock::core::MpiQueueAnalyzer* analyzer) {
  m_externalQueueAnalyzer = analyzer;
}

const gridlock::core::MpiQueueAnalyzer* PluginHostBridge::queueAnalyzer() const noexcept {
  return m_externalQueueAnalyzer ? m_externalQueueAnalyzer.data()
                                 : &m_ownedQueueAnalyzer;
}

void PluginHostBridge::unregisterPluginResources(const QString& pluginId) {
  if (pluginId.isEmpty()) return;
  QVector<PluginStatusItem> removedStatus;
  QVector<PluginReportPanel> removedPanels;
  bool hadAnnotations = false;
  bool actionsRemoved = false;
  bool menuRemoved = false;
  bool ctxRemoved = false;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto sweep = [&](auto& vec) {
      const qsizetype before = vec.size();
      vec.erase(std::remove_if(vec.begin(), vec.end(),
                               [&](const auto& r) { return r.pluginId == pluginId; }),
                vec.end());
      return vec.size() != before;
    };
    actionsRemoved = sweep(m_variableActions) | sweep(m_commandActions);
    menuRemoved = sweep(m_menuActions);
    ctxRemoved = sweep(m_contextActions);
    hadAnnotations = sweep(m_editorAnnotations);
    for (const auto& s : m_statusItems) {
      if (s.pluginId == pluginId) removedStatus.append(s);
    }
    (void)sweep(m_statusItems);
    for (const auto& p : m_reportPanels) {
      if (p.pluginId == pluginId) removedPanels.append(p);
    }
    (void)sweep(m_reportPanels);
  }
  if (actionsRemoved) emit registeredActionsChanged();
  if (menuRemoved) emit menuActionsChanged();
  if (ctxRemoved) emit contextActionsChanged();
  if (hadAnnotations) emit editorAnnotationsCleared(pluginId, QString());
  for (const auto& s : removedStatus) emit statusItemRemoved(pluginId, s.itemId);
  for (const auto& p : removedPanels) emit reportViewClosed(pluginId, p.panelId);
}

QVector<RegisteredVariableAction> PluginHostBridge::variableActions() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_variableActions;
}

QVector<RegisteredVariableAction> PluginHostBridge::matchingVariableActions(const QString& typeName) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  QVector<RegisteredVariableAction> matches;
  for (const auto& act : m_variableActions) {
    if (!act.compiledRegex.isValid() || act.compiledRegex.match(typeName).hasMatch()) {
      matches.append(act);
    }
  }
  return matches;
}

QVector<RegisteredCommandAction> PluginHostBridge::commandActions() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_commandActions;
}

QVector<RegisteredMenuAction> PluginHostBridge::menuActions() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_menuActions;
}

QVector<PluginStatusItem> PluginHostBridge::statusItems() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_statusItems;
}

QVector<RegisteredContextAction> PluginHostBridge::contextActions(GridLockContextSurface surface) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (surface == 0) return m_contextActions;
  QVector<RegisteredContextAction> out;
  for (const auto& a : m_contextActions) {
    if (a.surface == surface) out.append(a);
  }
  return out;
}

QVector<RegisteredContextAction> PluginHostBridge::matchingContextActions(
    GridLockContextSurface surface, const QString& filterTarget) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  QVector<RegisteredContextAction> out;
  for (const auto& a : m_contextActions) {
    if (a.surface != surface) continue;
    if (!a.hasFilterRegex || a.compiledRegex.match(filterTarget).hasMatch()) {
      out.append(a);
    }
  }
  return out;
}

QVector<PluginEditorAnnotation> PluginHostBridge::editorAnnotations(const QString& filePath) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (filePath.isEmpty()) return m_editorAnnotations;
  QVector<PluginEditorAnnotation> out;
  for (const auto& ann : m_editorAnnotations) {
    if (ann.filePath == filePath) out.append(ann);
  }
  return out;
}

QVector<PluginReportPanel> PluginHostBridge::reportPanels() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_reportPanels;
}

GridLockStatus PluginHostBridge::invokeVariableAction(const QString& actionId,
                                                      const GridLockVariableContext& varCtx) {
  RegisteredVariableAction target;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& a : m_variableActions) {
      if (a.actionId == actionId) { target = a; break; }
    }
  }
  if (!target.callback) return GRIDLOCK_ERR_NOT_FOUND;
  const gridlock_host_api_t* api = target.hostApi ? target.hostApi : &m_hostApi;
  return target.callback(target.pluginCtx, api, &varCtx);
}

GridLockStatus PluginHostBridge::invokeCommandAction(const QString& commandId,
                                                     const GridLockCommandSpec& cmdSpec) {
  RegisteredCommandAction target;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& a : m_commandActions) {
      if (a.commandId == commandId) { target = a; break; }
    }
  }
  if (target.callback) {
    const gridlock_host_api_t* api = target.hostApi ? target.hostApi : &m_hostApi;
    return target.callback(target.pluginCtx, api, &cmdSpec);
  }
  const QString args = cmdSpec.args_utf8 ? QString::fromUtf8(cmdSpec.args_utf8) : QString();
  return m_commandRegistry.invokeCommand(commandId, args);
}

GridLockStatus PluginHostBridge::invokeMenuAction(const QString& actionId,
                                                  const GridLockCommandSpec& cmdSpec) {
  RegisteredMenuAction target;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& a : m_menuActions) {
      if (a.actionId == actionId) { target = a; break; }
    }
  }
  if (!target.callback) return GRIDLOCK_ERR_NOT_FOUND;
  const gridlock_host_api_t* api = target.hostApi ? target.hostApi : &m_hostApi;
  return target.callback(target.pluginCtx, api, &cmdSpec);
}

GridLockStatus PluginHostBridge::invokeStatusItem(const QString& itemId) {
  PluginStatusItem target;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& s : m_statusItems) {
      if (s.itemId == itemId) { target = s; break; }
    }
  }
  if (!target.callback) return GRIDLOCK_ERR_NOT_FOUND;
  const gridlock_host_api_t* api = target.hostApi ? target.hostApi : &m_hostApi;
  const QByteArray idUtf8 = itemId.toUtf8();
  return target.callback(target.pluginCtx, api, idUtf8.constData());
}

GridLockStatus PluginHostBridge::invokeContextAction(const QString& actionId,
                                                     const GridLockSurfaceContext& surfaceCtx) {
  RegisteredContextAction target;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& a : m_contextActions) {
      if (a.actionId == actionId) { target = a; break; }
    }
  }
  if (!target.callback) return GRIDLOCK_ERR_NOT_FOUND;
  const gridlock_host_api_t* api = target.hostApi ? target.hostApi : &m_hostApi;
  return target.callback(target.pluginCtx, api, &surfaceCtx);
}

}  // namespace gridlock::core::plugins
