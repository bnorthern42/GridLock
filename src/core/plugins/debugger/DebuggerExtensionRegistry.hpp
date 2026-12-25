/// @file DebuggerExtensionRegistry.hpp
/// @brief Implements `gridlock_dbg_api_t` (`active_rank`, `rank_count`, `rank_state`, `send_mi_async`, `eval_expr`, breakpoints, MPI queries, EventPoints, Timepoints, type visualizers, and rank badges).

#pragma once

#include "../IPluginSubsystem.hpp"
#include "../PluginUiModels.hpp"
#include "TypeVisualizerBridge.hpp"
#include "gridlock/plugin_dbg_api.h"

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

#include <QObject>
#include <QPointer>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

namespace gridlock::core::plugins {

/// @brief Plugin-supplied status badge rendered onto a rank card in `ServerRackView`.
struct RankBadgeOverride {
  /// @brief Numeric plugin ID owning this badge override.
  uint32_t ownerPluginId = 0u;
  /// @brief String plugin identifier.
  QString pluginIdStr;
  /// @brief Target MPI rank index.
  int32_t rank = -1;
  /// @brief Short pill text displayed on the rank card.
  QString badgeText;
  /// @brief Optional hover tooltip explaining the badge.
  QString tooltip;
  /// @brief Visual severity level (`Info`, `Warning`, `Error`, `Success`).
  GridLockBadgeSeverity severity = GRIDLOCK_BADGE_INFO;
};

/// @brief Backing subsystem for `gridlock_host_api_t::dbg` with automatic unload cleanup.
/// @par Re-Entrancy & Cleanup
/// Guards internal maps with `m_mutex` and tracks nested synchronous `eval_expr` depth (`m_evalDepth`)
/// to prevent runaway recursive evaluation during nested Qt event loops. Unloading a plugin cleans up
/// rank badges, pending async GDB/MI replies, and plugin-created breakpoints automatically.
class DebuggerExtensionRegistry : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  /// @brief Constructs the registry wired to `visualizerBridge` and populates the C99 `gridlock_dbg_api_t` vtable.
  /// @param visualizerBridge Type visualizer registry used to delegate visualizer registrations.
  /// @param parent Optional Qt parent object.
  explicit DebuggerExtensionRegistry(TypeVisualizerBridge* visualizerBridge,
                                     QObject* parent = nullptr);

  /// @brief Default virtual destructor.
  ~DebuggerExtensionRegistry() override = default;

  /// @brief Returns the immutable C99 `gridlock_dbg_api_t` vtable pointer.
  /// @returns Pointer to the `gridlock_dbg_api_t` dispatch table.
  const gridlock_dbg_api_t* vtable() const noexcept { return &m_vtable; }

  /// @brief Removes rank badges, cancels pending async MI callbacks, and deletes plugin-created breakpoints owned by `numericPluginId`.
  /// @param numericPluginId Host-assigned numeric plugin identifier.
  /// @param pluginId Canonical UTF-8 plugin identifier string.
  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;

  /// @brief Clears all rank badges, pending MI requests, and plugin breakpoint records.
  void clearAll() override;

  /// @brief Sets or updates a custom rank card badge described by `desc`.
  /// @param ownerPluginId Numeric plugin ID of the badge owner.
  /// @param pluginIdStr Canonical string ID of the badge owner.
  /// @param desc C99 rank badge descriptor.
  /// @returns `GRIDLOCK_OK` on success, or an error status if `desc` is invalid.
  GridLockStatus setRankBadge(uint32_t ownerPluginId,
                              const QString& pluginIdStr,
                              const gridlock_rank_badge_desc_t* desc);

  /// @brief Clears the rank badge for `rank` when owned by `ownerPluginId`.
  /// @param ownerPluginId Numeric plugin ID of the badge owner.
  /// @param rank Target MPI rank index.
  /// @returns `GRIDLOCK_OK` on removal, or `GRIDLOCK_ERR_NOT_FOUND` if absent or owned by another plugin.
  GridLockStatus clearRankBadge(uint32_t ownerPluginId, int32_t rank);

  /// @brief Returns the active `RankBadgeOverride` for `rank`, or `std::nullopt` if none is registered.
  /// @param rank Target MPI rank index.
  /// @returns Active badge override if present.
  std::optional<RankBadgeOverride> rankBadgeForRank(int32_t rank) const;

  /// @brief Invokes all registered plugin launch hooks in ascending priority order prior to spawning a target.
  void runLaunchHooks(const QString& targetPath,
                      const QString& workingDir,
                      int32_t rankCount,
                      uint32_t launchFlags,
                      QProcessEnvironment& env,
                      QStringList& wrapperArgs,
                      QStringList& targetArgs);

  /// @brief Returns the number of currently registered plugin launch hooks.
  [[nodiscard]] size_t launchHookCount() const;

  using FocusRankHandler = std::function<GridLockStatus(int32_t rank, int32_t frameLevel)>;
  /// @brief Installs a host callback invoked by `dbg->focus_rank(rank, frame_level)`.
  void setFocusRankHandler(FocusRankHandler handler);

  /// @brief Optional rank-count override used when no live coordinator is attached (headless tests).
  void setHeadlessRankCount(int32_t rankCount);

  /// @brief Returns all registered variable context-menu actions across loaded plugins.
  [[nodiscard]] QVector<RegisteredVariableAction> variableActions() const;

  /// @brief Returns registered variable actions whose `compiledRegex` matches `typeName`.
  [[nodiscard]] QVector<RegisteredVariableAction> matchingVariableActions(const QString& typeName) const;

  /// @brief Looks up a single registered variable action by `actionId`.
  [[nodiscard]] std::optional<RegisteredVariableAction> findVariableAction(const QString& actionId) const;

 signals:
  /// @brief Emitted whenever any rank badge override is added, updated, or cleared.
  void rankBadgesChanged();
  /// @brief Emitted after `dbg->focus_rank` validates and selects `(rank, frameLevel)`.
  void focusRankRequested(int32_t rank, int32_t frameLevel);

 private:
  struct RegisteredLaunchHook {
    uint32_t ownerPluginId = 0u;
    QString pluginIdStr;
    QString hookId;
    int32_t priority = 0;
    uint64_t registrationOrder = 0u;
    gridlock_launch_hook_fn_t callback = nullptr;
    void* pluginCtx = nullptr;
    const gridlock_host_api_t* hostApi = nullptr;
  };
  struct PluginBreakpointRecord {
    uint32_t ownerPluginId = 0u;
    QString pluginIdStr;
    QPointer<QObject> bridge;
    QString file;
    int32_t line = 0;
    QString symbol;
  };

  struct PendingMiRequest {
    uint32_t ownerPluginId = 0u;
    int32_t rank = 0;
    gridlock_mi_reply_fn_t callback = nullptr;
    void* userData = nullptr;
  };
  struct OwnedVariableAction {
    uint32_t ownerPluginId = 0u;
    RegisteredVariableAction action;
  };

  void removeBreakpointRecords(std::vector<PluginBreakpointRecord> records);
  void completePendingMiRequest(uint64_t reqId, int32_t rank, GridLockStatus status, const QString& payload);
  GridLockStatus runSyncMiCommand(PluginBindingContext* ctx,
                                  int32_t rank,
                                  const QString& miCommand,
                                  QString* outPayload,
                                  bool requireStopped = true);

  static GridLockStatus GRIDLOCK_CALL cbActiveRank(void* hostCtx, int32_t* outRank) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbRankCount(void* hostCtx, int32_t* outRanks) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbRankState(void* hostCtx,
                                                  int32_t rank,
                                                  char* outStateUtf8,
                                                  size_t cap,
                                                  size_t* outLen) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbSendMiAsync(void* hostCtx,
                                                    int32_t rank,
                                                    const char* miCommandUtf8,
                                                    gridlock_mi_reply_fn_t replyCb,
                                                    void* userData) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbRegisterTypeVisualizer(void* hostCtx,
                                                               const gridlock_type_visualizer_desc_t* desc) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbUnregisterTypeVisualizer(void* hostCtx,
                                                                 const char* visualizerIdUtf8) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbSetRankBadge(void* hostCtx,
                                                     const gridlock_rank_badge_desc_t* desc) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbClearRankBadge(void* hostCtx, int32_t rank) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbEvalExpr(void* hostCtx,
                                                 int32_t rank,
                                                 const char* exprUtf8,
                                                 char* outUtf8,
                                                 size_t cap,
                                                 size_t* outLen) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbReadMemory(void* hostCtx,
                                                   int32_t rank,
                                                   uint64_t address,
                                                   void* outBytes,
                                                   size_t numBytes,
                                                   size_t* outRead) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbWriteMemory(void* hostCtx,
                                                    int32_t rank,
                                                    uint64_t address,
                                                    const void* inBytes,
                                                    size_t numBytes,
                                                    size_t* outWritten) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbSetBreakpoint(void* hostCtx,
                                                      const char* fileUtf8,
                                                      int32_t line,
                                                      const char* conditionUtf8,
                                                      int32_t* outBpId) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbRemoveBreakpoint(void* hostCtx, int32_t bpId) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbQueryTypeInfo(void* hostCtx,
                                                      int32_t rank,
                                                      const char* exprUtf8,
                                                      GridLockTypeInfo* outInfo) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbResolveContiguousRange(void* hostCtx,
                                                               int32_t rank,
                                                               const char* exprUtf8,
                                                               GridLockContiguousRange* outRange) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbRegisterVariableAction(void* hostCtx,
                                                               const char* actionId,
                                                               const char* menuLabel,
                                                               const char* typeRegex,
                                                               GridLockVariableActionCallback cb,
                                                               void* pluginCtx) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbQueryMpiCollectives(void* hostCtx,
                                                            gridlock_mpi_collective_info_t* outEntries,
                                                            size_t maxEntries,
                                                            size_t* outCount) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbQueryMpiQueues(void* hostCtx,
                                                       int32_t rankFilter,
                                                       gridlock_mpi_queue_record_t* outRecords,
                                                       size_t maxRecords,
                                                       size_t* outCount) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbQueryEventPoints(void* hostCtx,
                                                         gridlock_event_point_record_t* outRecords,
                                                         size_t maxRecords,
                                                         size_t* outCount) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbAddEventPoint(void* hostCtx,
                                                      const gridlock_event_point_create_desc_t* desc,
                                                      uint64_t* outId) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbQueryTimepoints(void* hostCtx,
                                                        gridlock_timepoint_record_t* outRecords,
                                                        size_t maxRecords,
                                                        size_t* outCount) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbRegisterLaunchHook(void* hostCtx,
                                                           const gridlock_launch_hook_desc_t* desc) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbUnregisterLaunchHook(void* hostCtx,
                                                             const char* hookIdUtf8) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbFocusRank(void* hostCtx,
                                                  int32_t rank,
                                                  int32_t frameLevel) noexcept;

  gridlock_dbg_api_t m_vtable = {};
  TypeVisualizerBridge* m_visualizerBridge = nullptr;
  mutable std::mutex m_mutex;
  std::unordered_map<int32_t, RankBadgeOverride> m_rankBadges;
  uint64_t m_nextMiReqId = 1u;
  std::unordered_map<uint64_t, PendingMiRequest> m_pendingMi;
  int32_t m_nextPluginBpId = 1;
  int m_evalDepth = 0;
  std::unordered_map<int32_t, PluginBreakpointRecord> m_pluginBreakpoints;
  uint64_t m_nextLaunchHookOrder = 1u;
  std::vector<RegisteredLaunchHook> m_launchHooks;
  std::vector<OwnedVariableAction> m_variableActions;
  FocusRankHandler m_focusRankHandler;
  int32_t m_headlessRankCount = -1;
};

}  // namespace gridlock::core::plugins
