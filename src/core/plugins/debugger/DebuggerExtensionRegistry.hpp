// Implements `gridlock_dbg_api_t` (`active_rank`, `rank_count`, `rank_state`,
// `send_mi_async`, `eval_expr`, breakpoints, MPI collective/queue queries,
// EventPoints, Timepoints, type visualizers, and rank badges).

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

// Plugin-supplied status badge rendered onto a rank card in `ServerRackView`.
struct RankBadgeOverride {
  // Numeric plugin ID owning this badge override.
  uint32_t ownerPluginId = 0u;
  // String plugin identifier.
  QString pluginIdStr;
  // Target MPI rank index.
  int32_t rank = -1;
  // Short pill text displayed on the rank card.
  QString badgeText;
  // Optional hover tooltip explaining the badge.
  QString tooltip;
  // Visual severity level (`Info`, `Warning`, `Error`, `Success`).
  GridLockBadgeSeverity severity = GRIDLOCK_BADGE_INFO;
};

// Backing subsystem for `gridlock_host_api_t::dbg` with automatic unload
// cleanup of rank badges, pending async GDB/MI replies, and plugin-created
// breakpoints.
//
// Guards internal maps with `m_mutex` and tracks nested synchronous
// `eval_expr` depth (`m_evalDepth`) to prevent runaway recursive evaluation
// during nested Qt event loops.
class DebuggerExtensionRegistry : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  // Constructs the registry wired to `visualizerBridge` and populates the C99
  // `gridlock_dbg_api_t` vtable.
  explicit DebuggerExtensionRegistry(TypeVisualizerBridge* visualizerBridge,
                                     QObject* parent = nullptr);

  // Default virtual destructor.
  ~DebuggerExtensionRegistry() override = default;

  // Returns the immutable C99 `gridlock_dbg_api_t` vtable pointer.
  const gridlock_dbg_api_t* vtable() const noexcept { return &m_vtable; }

  // Removes rank badges, cancels pending async MI callbacks, and deletes
  // plugin-created breakpoints owned by `numericPluginId`.
  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;

  // Clears all rank badges, pending MI requests, and plugin breakpoint records.
  void clearAll() override;

  // Sets or updates a custom rank card badge described by `desc`.
  GridLockStatus setRankBadge(uint32_t ownerPluginId,
                              const QString& pluginIdStr,
                              const gridlock_rank_badge_desc_t* desc);

  // Clears the rank badge for `rank` when owned by `ownerPluginId`.
  GridLockStatus clearRankBadge(uint32_t ownerPluginId, int32_t rank);

  // Returns the active `RankBadgeOverride` for `rank`, or `std::nullopt` if
  // none is registered.
  std::optional<RankBadgeOverride> rankBadgeForRank(int32_t rank) const;

 signals:
  // Emitted whenever any rank badge override is added, updated, or cleared.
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
