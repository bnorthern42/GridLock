/// @file PluginDiagnosticsStore.hpp
/// @brief Implements `gridlock_diag_api_t` (namespaced per-buffer plugin diagnostics) with automatic `IPluginSubsystem` unload cleanup.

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

/// @brief Single plugin-published diagnostic anchored to a buffer span via `AnchorStore`.
struct PluginDiagnosticRecord {
  /// @brief Numeric plugin ID that published this diagnostic.
  uint32_t ownerPluginId = 0u;
  /// @brief Target buffer handle.
  uint64_t bufferId = GRIDLOCK_INVALID_BUF_ID;
  /// @brief Diagnostic namespace ID allowing independent replacement or clearing.
  uint32_t nsId = 0u;
  /// @brief Resolved 1-based line number.
  uint32_t line = 1u;
  /// @brief Resolved 0-based inclusive start column (UTF-8 byte offset).
  uint32_t col = 0u;
  /// @brief Resolved 0-based exclusive end column (UTF-8 byte offset).
  uint32_t endCol = 0u;
  /// @brief Start `AnchorStore` handle tracking edits on `bufferId`.
  core::editor::AnchorId startAnchorId = core::editor::kInvalidAnchorId;
  /// @brief End `AnchorStore` handle tracking edits on `bufferId`.
  core::editor::AnchorId endAnchorId = core::editor::kInvalidAnchorId;
  /// @brief Diagnostic severity (`GRIDLOCK_DIAG_ERROR`, `WARNING`, `INFO`, or `HINT`).
  int32_t severity = GRIDLOCK_DIAG_WARNING;
  /// @brief Optional rule or diagnostic code string.
  QString code;
  /// @brief Human-readable diagnostic message.
  QString message;
};

/// @brief Single file-path-addressed plugin diagnostic pushed via `diag->set_file_diagnostics` (ABI v2.1).
struct PluginFileDiagnosticRecord {
  uint32_t ownerPluginId = 0u;
  QString sourceName;
  QString filePath;
  uint32_t line = 1u;
  uint32_t col = 0u;
  uint32_t endCol = 0u;
  int32_t severity = GRIDLOCK_DIAG_WARNING;
  int32_t rank = -1;
  QString code;
  QString message;
};

/// @brief Stores `AnchorStore`-tracked custom plugin diagnostics keyed by `(bufferId, nsId)`.
/// @par Namespace Isolation & Rebinding
/// Each `(bufferId, nsId)` bucket is replaced atomically on `diag->set_diagnostics()` and
/// re-anchored across `BufferEngine` bind/unbind transitions via `prepareRebindBufferAnchors()`
/// and `rebindBufferAnchors()`.
class PluginDiagnosticsStore : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  /// @brief Constructs the store wired to optional `bufferStore` and populates the C99 `gridlock_diag_api_t` vtable.
  /// @param bufferStore Optional buffer extension store providing `AnchorStore` backing.
  /// @param parent Optional Qt parent object.
  explicit PluginDiagnosticsStore(BufferExtensionStore* bufferStore = nullptr, QObject* parent = nullptr);

  /// @brief Default virtual destructor.
  ~PluginDiagnosticsStore() override = default;

  /// @brief Returns the immutable C99 `gridlock_diag_api_t` vtable pointer.
  /// @returns Pointer to the `gridlock_diag_api_t` dispatch table.
  const gridlock_diag_api_t* vtable() const noexcept { return &m_vtable; }

  /// @brief Releases anchors and removes all diagnostic buckets owned by `numericPluginId`.
  /// @param numericPluginId Host-assigned numeric plugin identifier.
  /// @param pluginId Canonical UTF-8 plugin identifier string.
  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;

  /// @brief Clears all diagnostic buckets across every buffer and plugin.
  void clearAll() override;

  /// @brief Snapshots resolved diagnostic coordinates on `bufId` before its `BufferEngine` rebinds.
  /// @param bufId Target buffer handle.
  void prepareRebindBufferAnchors(uint64_t bufId);

  /// @brief Re-creates `AnchorStore` spans on `bufId`'s newly bound `BufferEngine`.
  /// @param bufId Target buffer handle.
  void rebindBufferAnchors(uint64_t bufId);

  /// @brief Returns all resolved diagnostics registered for `bufferId`.
  /// @param bufferId Target buffer handle.
  /// @returns Resolved list of diagnostics in `bufferId`.
  QVector<PluginDiagnosticRecord> diagnosticsForBuffer(uint64_t bufferId) const;

  /// @brief Returns all resolved diagnostics on `bufferId` matching 1-based `lineOneBased`.
  /// @param bufferId Target buffer handle.
  /// @param lineOneBased 1-based source line number.
  /// @returns Matching diagnostics on that line.
  QVector<PluginDiagnosticRecord> diagnosticsForBufferLine(uint64_t bufferId, uint32_t lineOneBased) const;

  /// @brief Returns a flat list of all resolved diagnostics across every open buffer.
  /// @returns All active plugin diagnostics.
  QVector<PluginDiagnosticRecord> allDiagnostics() const;

  /// @brief Returns all file-path-addressed diagnostics across all plugins/sources (including unopened files).
  QVector<PluginFileDiagnosticRecord> allFileDiagnostics() const;

  /// @brief Returns file-path-addressed diagnostics matching `filePath`.
  QVector<PluginFileDiagnosticRecord> fileDiagnosticsForPath(const QString& filePath) const;

 signals:
  /// @brief Emitted when diagnostics change for `bufferId`.
  /// @param bufferId Buffer handle whose diagnostics changed.
  void diagnosticsChanged(uint64_t bufferId);

  /// @brief Emitted after any diagnostic mutation across any buffer.
  void allDiagnosticsChanged();

  /// @brief Emitted after any file-path diagnostic mutation (`set_file_diagnostics` / `clear_file_diagnostics`).
  void fileDiagnosticsChanged();

 private:
  struct BucketKey {
    uint64_t bufferId = 0u;
    uint32_t nsId = 0u;
    bool operator<(const BucketKey& o) const noexcept {
      return std::tie(bufferId, nsId) < std::tie(o.bufferId, o.nsId);
    }
  };

  struct FileBucketKey {
    uint32_t ownerPluginId = 0u;
    QString sourceName;
    bool operator<(const FileBucketKey& o) const noexcept {
      return std::tie(ownerPluginId, sourceName) < std::tie(o.ownerPluginId, o.sourceName);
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
  static GridLockStatus GRIDLOCK_CALL cbSetFileDiagnostics(void* hostCtx,
                                                           const char* sourceUtf8,
                                                           const gridlock_file_diagnostic_item_t* items,
                                                           size_t itemCount) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbClearFileDiagnostics(void* hostCtx,
                                                             const char* sourceUtf8) noexcept;

  PluginDiagnosticRecord resolveRecord(const PluginDiagnosticRecord& rec) const;
  void releaseBucketAnchors(const DiagnosticBucket& bucket);

  BufferExtensionStore* m_bufferStore = nullptr;
  gridlock_diag_api_t m_vtable = {};
  mutable std::mutex m_mutex;
  std::map<BucketKey, DiagnosticBucket> m_buckets;
  std::map<FileBucketKey, QVector<PluginFileDiagnosticRecord>> m_fileBuckets;
};

}  // namespace gridlock::core::plugins
