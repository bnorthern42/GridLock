/**
 * @file PluginDiagnosticsStore.hpp
 * @brief Implements `gridlock_diag_api_t` (namespaced per-buffer plugin diagnostics)
 *        with automatic `IPluginSubsystem` unload cleanup.
 */

#pragma once

#include "../IPluginSubsystem.hpp"
#include "gridlock/plugin_api.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <utility>

#include <QObject>
#include <QString>
#include <QVector>

namespace gridlock::core::plugins {

struct PluginDiagnosticRecord {
  uint32_t ownerPluginId = 0u;
  uint64_t bufferId = GRIDLOCK_INVALID_BUF_ID;
  uint32_t nsId = 0u;
  uint32_t line = 1u;
  uint32_t col = 0u;
  uint32_t endCol = 0u;
  int32_t severity = GRIDLOCK_DIAG_WARNING;
  QString code;
  QString message;
};

/**
 * @class PluginDiagnosticsStore
 * @brief Stores custom plugin-published static-analysis/linter diagnostics per `(bufferId, nsId)`.
 */
class PluginDiagnosticsStore : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  explicit PluginDiagnosticsStore(QObject* parent = nullptr);
  ~PluginDiagnosticsStore() override = default;

  const gridlock_diag_api_t* vtable() const noexcept { return &m_vtable; }

  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;
  void clearAll() override;

  QVector<PluginDiagnosticRecord> diagnosticsForBuffer(uint64_t bufferId) const;
  QVector<PluginDiagnosticRecord> diagnosticsForBufferLine(uint64_t bufferId, uint32_t lineOneBased) const;
  QVector<PluginDiagnosticRecord> allDiagnostics() const;

 signals:
  void diagnosticsChanged(uint64_t bufferId);
  void allDiagnosticsChanged();

 private:
  struct BucketKey {
    uint64_t bufferId = 0u;
    uint32_t nsId = 0u;
    bool operator<(const BucketKey& o) const noexcept {
      return std::tie(bufferId, nsId) < std::tie(o.bufferId, o.nsId);
    }
  };

  struct DiagnosticBucket {
    uint32_t ownerPluginId = 0u;
    QVector<PluginDiagnosticRecord> items;
  };

  static GridLockStatus GRIDLOCK_CALL cbSetDiagnostics(void* hostCtx,
                                                       gridlock_buf_id_t bufId,
                                                       uint32_t nsId,
                                                       const gridlock_diagnostic_item_t* items,
                                                       size_t itemCount) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbClearDiagnostics(void* hostCtx,
                                                         gridlock_buf_id_t bufId,
                                                         uint32_t nsId) noexcept;

  gridlock_diag_api_t m_vtable{};
  mutable std::mutex m_mutex;
  std::map<BucketKey, DiagnosticBucket> m_buckets;
};

}  // namespace gridlock::core::plugins
