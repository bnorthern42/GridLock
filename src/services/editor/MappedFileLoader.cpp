/**
 * @file MappedFileLoader.cpp
 * @brief Implementation of zero-copy `QFile::map` file loader with `QByteArray` fallback.
 */

#include "MappedFileLoader.hpp"

#include <QByteArray>
#include <QFile>

#include <memory>

namespace gridlock::services::editor {

namespace {

struct QFileMapOwner {
  std::unique_ptr<QFile> file;
  uchar* mapped = nullptr;

  ~QFileMapOwner() {
    if (file && mapped != nullptr) {
      file->unmap(mapped);
      mapped = nullptr;
    }
    if (file && file->isOpen()) {
      file->close();
    }
  }
};

}  // namespace

std::optional<core::editor::PieceTable::MappedBuffer> MappedFileLoader::load(
    const QString& filePath,
    QString* errorOut) {
  auto file = std::make_unique<QFile>(filePath);
  if (!file->open(QIODevice::ReadOnly)) {
    if (errorOut != nullptr) {
      *errorOut = QStringLiteral("Failed to open '%1': %2").arg(filePath, file->errorString());
    }
    return std::nullopt;
  }

  const qint64 sz = file->size();
  if (sz <= 0) {
    return core::editor::PieceTable::MappedBuffer{};
  }

  // Use zero-copy QFile::map for medium/large on-disk files.
  if (static_cast<size_t>(sz) >= kMinMmapBytes) {
    uchar* ptr = file->map(0, sz);
    if (ptr != nullptr) {
      auto owner = std::make_shared<QFileMapOwner>();
      owner->file = std::move(file);
      owner->mapped = ptr;
      return core::editor::PieceTable::MappedBuffer{
          .data = reinterpret_cast<const char*>(ptr),
          .size = static_cast<size_t>(sz),
          .owner = std::move(owner),
          .is_memory_mapped = true,
      };
    }
  }

  // Clean fallback to QByteArray for small files or virtual/unmappable filesystems.
  auto bytes = std::make_shared<QByteArray>(file->readAll());
  file->close();
  return core::editor::PieceTable::MappedBuffer{
      .data = bytes->constData(),
      .size = static_cast<size_t>(bytes->size()),
      .owner = std::move(bytes),
      .is_memory_mapped = false,
  };
}

}  // namespace gridlock::services::editor
