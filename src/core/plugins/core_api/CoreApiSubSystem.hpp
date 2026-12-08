/**
 * @file CoreApiSubSystem.hpp
 * @brief Implements `gridlock_core_api_t` (tracked heap allocation, logging, paths, trust, and GUI timers).
 */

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

/**
 * @class CoreApiSubSystem
 * @brief Thread-safe backing implementation for `gridlock_host_api_t::core`.
 */
class CoreApiSubSystem : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  explicit CoreApiSubSystem(QObject* parent = nullptr);
  ~CoreApiSubSystem() override;

  const gridlock_core_api_t* vtable() const noexcept { return &m_vtable; }

  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;
  void clearAll() override;

  int32_t liveAllocationCount() const noexcept {
    return m_liveAllocations.load(std::memory_order_relaxed);
  }
  size_t reclaimContextAllocations(const PluginBindingContext* ctx) noexcept;

  static GridLockStatus writeUtf8Output(const QByteArray& utf8,
                                        char* outBuf,
                                        size_t cap,
                                        size_t* outLen) noexcept;

 signals:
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
