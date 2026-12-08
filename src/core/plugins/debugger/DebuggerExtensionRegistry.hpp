/**
 * @file DebuggerExtensionRegistry.hpp
 * @brief Implements `gridlock_dbg_api_t` (`active_rank`, `rank_count`, `rank_state`, `send_mi_async`,
 *        `register_type_visualizer`, and `set_rank_badge`).
 */

#pragma once

#include "../IPluginSubsystem.hpp"
#include "TypeVisualizerBridge.hpp"
#include "gridlock/plugin_dbg_api.h"

#include <cstdint>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

#include <QObject>
#include <QPointer>
#include <QString>

namespace gridlock::core::plugins {

struct RankBadgeOverride {
  uint32_t ownerPluginId = 0u;
  QString pluginIdStr;
  int32_t rank = -1;
  QString badgeText;
  QString tooltip;
  GridLockBadgeSeverity severity = GRIDLOCK_BADGE_INFO;
};

/**
 * @class DebuggerExtensionRegistry
 * @brief Backing subsystem for `gridlock_host_api_t::dbg` with automatic unload cleanup.
 */
class DebuggerExtensionRegistry : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  explicit DebuggerExtensionRegistry(TypeVisualizerBridge* visualizerBridge,
                                     QObject* parent = nullptr);
  ~DebuggerExtensionRegistry() override = default;

  const gridlock_dbg_api_t* vtable() const noexcept { return &m_vtable; }

  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;
  void clearAll() override;

  GridLockStatus setRankBadge(uint32_t ownerPluginId,
                              const QString& pluginIdStr,
                              const gridlock_rank_badge_desc_t* desc);
  GridLockStatus clearRankBadge(uint32_t ownerPluginId, int32_t rank);
  std::optional<RankBadgeOverride> rankBadgeForRank(int32_t rank) const;

 signals:
  void rankBadgesChanged();

 private:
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

  void removeBreakpointRecords(std::vector<PluginBreakpointRecord> records);
  void completePendingMiRequest(uint64_t reqId, int32_t rank, GridLockStatus status, const QString& payload);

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
  static GridLockStatus GRIDLOCK_CALL cbSetBreakpoint(void* hostCtx,
                                                      const char* fileUtf8,
                                                      int32_t line,
                                                      const char* conditionUtf8,
                                                      int32_t* outBpId) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbRemoveBreakpoint(void* hostCtx, int32_t bpId) noexcept;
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

  gridlock_dbg_api_t m_vtable = {};
  TypeVisualizerBridge* m_visualizerBridge = nullptr;
  mutable std::mutex m_mutex;
  std::unordered_map<int32_t, RankBadgeOverride> m_rankBadges;
  uint64_t m_nextMiReqId = 1u;
  std::unordered_map<uint64_t, PendingMiRequest> m_pendingMi;
  int32_t m_nextPluginBpId = 1;
  int m_evalDepth = 0;
  std::unordered_map<int32_t, PluginBreakpointRecord> m_pluginBreakpoints;
};

}  // namespace gridlock::core::plugins
