/**
 * @file MappedFileLoader.hpp
 * @brief Zero-copy `QFile::map` loader returning a `PieceTable::MappedBuffer` with
 *        automatic `QByteArray` fallback for small or unmappable/virtual files.
 */

#pragma once

#include "core/editor/PieceTable.hpp"

#include <QString>

#include <cstddef>
#include <optional>

namespace gridlock::services::editor {

/**
 * @class MappedFileLoader
 * @brief Opens on-disk source/disassembly files into a `PieceTable::MappedBuffer` via `QFile::map`
 *        (zero-copy read-only view) with clean fallback to `QByteArray` for small/virtual files.
 */
class MappedFileLoader {
 public:
  /** @brief Files smaller than this threshold (64 KB) use a `QByteArray` read instead of `mmap`. */
  static constexpr size_t kMinMmapBytes = 64 * 1024;

  /**
   * @brief Loads `filePath` into a `PieceTable::MappedBuffer`.
   * @param filePath Path to an existing readable file on disk.
   * @param errorOut Optional output string populated on failure.
   * @return A valid `MappedBuffer` (empty if the file is 0 bytes), or `std::nullopt` on open/read error.
   */
  [[nodiscard]] static std::optional<core::editor::PieceTable::MappedBuffer> load(
      const QString& filePath,
      QString* errorOut = nullptr);
};

}  // namespace gridlock::services::editor
