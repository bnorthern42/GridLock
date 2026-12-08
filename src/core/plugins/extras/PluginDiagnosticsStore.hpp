/**
 * @file PluginDiagnosticsStore.hpp
 * @brief Implements `gridlock_diag_api_t` (namespaced per-buffer plugin diagnostics)
 *        with automatic `IPluginSubsystem` unload cleanup.
 */

#pragma once

#include "../IPluginSubsystem.hpp"
#include "core/editor/EditorTypes.hpp"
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

class BufferExtensionStore;

struct PluginDiagnosticRecord {
  uint32_t ownerPluginId = 0u;
  uint64_t bufferId = GRIDLOCK_INVALID_BUF_ID;
  uint32_t nsId = 0u;
  uint32_t line = 1u;
  uint32_t col = 0u;
  uint32_t endCol = 0u;
  core::editor::AnchorId startAnchorId = core::editor::kInvalidAnchorId;
  core::editor::AnchorId endAnchorId = core::editor::kInvalidAnchorId;
  int32_t severity = GRIDLOCK_DIAG_WARNING;
  QString code;
  QString message;
};

/**
 * @class PluginDiagnosticsStore
 * @brief Stores `AnchorStore`-tracked custom plugin diagnostics per `(bufferId, nsId)`.
 */
class PluginDiagnosticsStore : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  explicit PluginDiagnosticsStore(BufferExtensionStore* bufferStore = nullptr, QObject* parent = nullptr);
  ~PluginDiagnosticsStore() override = default;

  const gridlock_diag_api_t* vtable() const noexcept { return &m_vtable; }

  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;
  void clearAll() override;
  void prepareRebindBufferAnchors(uint64_t bufId);
  void rebindBufferAnchors(uint64_t bufId);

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

  PluginDiagnosticRecord resolveRecord(const PluginDiagnosticRecord& rec) const;
  void releaseBucketAnchors(const DiagnosticBucket& bucket);

  BufferExtensionStore* m_bufferStore = nullptr;
  gridlock_diag_api_t m_vtable = {};
  mutable std::mutex m_mutex;
  std::map<BucketKey, DiagnosticBucket> m_buckets;
};

}  // namespace gridlock::core::plugins
