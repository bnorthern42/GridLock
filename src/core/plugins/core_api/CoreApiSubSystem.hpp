/// @file CoreApiSubSystem.hpp
/// @brief Implements `gridlock_core_api_t` (tracked heap allocation, logging, paths, workspace trust, and GUI deferred timers).

#pragma once

#include "../IPluginSubsystem.hpp"
#include "../PluginUiModels.hpp"
#include "gridlock/plugin_core_api.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

#include <QObject>
#include <QSet>
#include <QString>

namespace gridlock::core::plugins {

/// @brief Thread-safe backing implementation for `gridlock_host_api_t::core`.
/// @par Resource & Timer Safety
/// Tracks every plugin heap allocation per `PluginBindingContext` under `m_allocMutex` and cancels
/// pending deferred GUI timers keyed by monotonic token under `m_timerMutex` when
/// `onPluginUnloading()` fires, preventing post-unload callbacks or leaked host buffers.
class CoreApiSubSystem : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  /// @brief Constructs the subsystem and populates the C99 `gridlock_core_api_t` callback table.
  /// @param parent Optional Qt parent object.
  explicit CoreApiSubSystem(QObject* parent = nullptr);

  /// @brief Reclaims all remaining tracked allocations and cancels pending timers.
  ~CoreApiSubSystem() override;

  /// @brief Returns the immutable C99 `gridlock_core_api_t` vtable pointer.
  /// @returns Pointer to the subsystem's `gridlock_core_api_t` dispatch table.
  const gridlock_core_api_t* vtable() const noexcept { return &m_vtable; }

  /// @brief Cancels deferred timers and reclaims tracked allocations owned by `numericPluginId`.
  /// @param numericPluginId Host-assigned numeric plugin identifier.
  /// @param pluginId Canonical UTF-8 plugin identifier string.
  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;

  /// @brief Cancels all pending deferred timers and frees all tracked plugin allocations.
  void clearAll() override;

  /// @brief Returns the current number of unfreed blocks allocated via `core->alloc_bytes`.
  /// @returns Count of live host-tracked plugin allocations.
  int32_t liveAllocationCount() const noexcept {
    return m_liveAllocations.load(std::memory_order_relaxed);
  }

  /// @brief Frees any tracked allocations still associated with `ctx` and returns the number of reclaimed blocks.
  /// @param ctx Binding context whose tracked allocations should be freed.
  /// @returns Count of reclaimed heap blocks.
  size_t reclaimContextAllocations(const PluginBindingContext* ctx) noexcept;

  /// @brief Copies NUL-terminated `utf8` into `outBuf` (`cap` bytes), writing the full byte length to `outLen`.
  /// @param utf8 Source UTF-8 byte sequence to copy.
  /// @param outBuf Destination caller buffer (may be null when querying required size).
  /// @param cap Capacity of `outBuf` in bytes.
  /// @param outLen Optional output receiving the full UTF-8 byte length excluding NUL.
  /// @returns `GRIDLOCK_OK` on success, or `GRIDLOCK_STATUS_BUFFER_TOO_SMALL` if `cap` cannot hold the string plus NUL.
  static GridLockStatus writeUtf8Output(const QByteArray& utf8,
                                        char* outBuf,
                                        size_t cap,
                                        size_t* outLen) noexcept;

 signals:
  /// @brief Emitted on `core->log_message` with `pluginId`, `GridLockLogLevel`, and UTF-8 `message`.
  /// @param pluginId Canonical identifier of the logging plugin.
  /// @param level Numeric `GridLockLogLevel` severity value.
  /// @param message Decoded UTF-8 log message text.
  void logMessageReceived(const QString& pluginId, int level, const QString& message);

 private:
  static void* GRIDLOCK_CALL cbAllocBytes(void* hostCtx, size_t numBytes) noexcept;
  static void GRIDLOCK_CALL cbFreeBytes(void* hostCtx, void* ptr) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbLogMessage(void* hostCtx,
                                                   GridLockLogLevel level,
                                                   const char* utf8Msg) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbGetConfigDir(void* hostCtx,
                                                     char* outUtf8,
                                                     size_t cap,
                                                     size_t* outLen) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbGetDataDir(void* hostCtx,
                                                   char* outUtf8,
                                                   size_t cap,
                                                   size_t* outLen) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbGetWorkspaceRoot(void* hostCtx,
                                                         char* outUtf8,
                                                         size_t cap,
                                                         size_t* outLen) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbIsWorkspaceTrusted(void* hostCtx,
                                                           bool* outTrusted) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbDeferFn(void* hostCtx,
                                                uint32_t delayMs,
                                                gridlock_deferred_fn_t fn,
                                                void* userData) noexcept;

  gridlock_core_api_t m_vtable = {};
  mutable std::mutex m_allocMutex;
  std::unordered_map<const PluginBindingContext*, std::unordered_set<void*>> m_ownedAllocs;
  std::unordered_map<uint32_t, std::unordered_set<const PluginBindingContext*>> m_contextsByPluginId;
  std::atomic<int32_t> m_liveAllocations{0};

  mutable std::mutex m_timerMutex;
  uint64_t m_nextTimerToken = 1u;
  std::unordered_map<uint64_t, uint32_t> m_activeTimersByToken;
};

}  // namespace gridlock::core::plugins
