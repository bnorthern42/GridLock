/**
 * @file MappedFileLoader.cpp
 * @brief Implementation of thread-safe zero-copy POSIX `::mmap` file loader with `QByteArray` fallback.
 */

#include "MappedFileLoader.hpp"

#include <QByteArray>
#include <QFile>
#include <QScopeGuard>

#include <memory>

#if defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace gridlock::services::editor {

namespace {

#if defined(__unix__) || defined(__APPLE__)
/**
 * @brief Pure RAII POSIX mmap owner with no QObject dependency so final shared_ptr
 *        release is safe from any worker thread (e.g., TreeSitterService).
 */
struct PosixMapOwner {
  void* mapped = MAP_FAILED;
  size_t length = 0u;

  PosixMapOwner() = default;
  PosixMapOwner(void* ptr, size_t len) noexcept : mapped(ptr), length(len) {}
  PosixMapOwner(const PosixMapOwner&) = delete;
  PosixMapOwner& operator=(const PosixMapOwner&) = delete;
  PosixMapOwner(PosixMapOwner&&) = delete;
  PosixMapOwner& operator=(PosixMapOwner&&) = delete;

  ~PosixMapOwner() {
    if (mapped != MAP_FAILED && mapped != nullptr && length > 0u) {
      ::munmap(mapped, length);
      mapped = MAP_FAILED;
      length = 0u;
    }
  }
};
#endif

}  // namespace

std::optional<core::editor::PieceTable::MappedBuffer> MappedFileLoader::load(
    const QString& filePath,
    QString* errorOut) {
  QFile file(filePath);
  if (!file.open(QIODevice::ReadOnly)) {
    if (errorOut != nullptr) {
      *errorOut = QStringLiteral("Failed to open '%1': %2").arg(filePath, file.errorString());
    }
    return std::nullopt;
  }

  const qint64 sz = file.size();

#if defined(__unix__) || defined(__APPLE__)
  // Use zero-copy POSIX ::mmap for medium/large on-disk files without retaining any QObject.
  // Skip mmap (not buffered read) when sz <= 0 so /proc and /sys virtual files still load cleanly.
  if (sz > 0 && static_cast<size_t>(sz) >= kMinMmapBytes) {
    const QByteArray nativePath = QFile::encodeName(filePath);
    const int fd = ::open(nativePath.constData(), O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
      struct stat st{};
      void* mapped = MAP_FAILED;
      size_t mapLen = 0u;
      if (::fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
        mapLen = static_cast<size_t>(st.st_size);
        mapped = ::mmap(nullptr, mapLen, PROT_READ, MAP_PRIVATE, fd, 0);
      }
      ::close(fd);
      if (mapped != MAP_FAILED && mapped != nullptr) {
        auto unmapGuard = qScopeGuard([&]() {
          if (mapped != MAP_FAILED && mapped != nullptr && mapLen > 0u) {
            ::munmap(mapped, mapLen);
            mapped = MAP_FAILED;
          }
        });
        file.close();
        auto owner = std::make_shared<PosixMapOwner>(mapped, mapLen);
        void* const rawPtr = mapped;
        mapped = MAP_FAILED;
        unmapGuard.dismiss();
        return core::editor::PieceTable::MappedBuffer{
            .data = static_cast<const char*>(rawPtr),
            .size = mapLen,
            .owner = std::move(owner),
            .is_memory_mapped = true,
        };
      }
    }
  }
#endif

  // Clean fallback to QByteArray for small files or virtual/unmappable filesystems.
  auto bytes = std::make_shared<QByteArray>(file.readAll());
  if (file.error() != QFileDevice::NoError) {
    if (errorOut != nullptr) {
      *errorOut = QStringLiteral("Failed to read '%1': %2").arg(filePath, file.errorString());
    }
    file.close();
    return std::nullopt;
  }
  file.close();
  if (bytes->isEmpty()) {
    return core::editor::PieceTable::MappedBuffer{};
  }
  return core::editor::PieceTable::MappedBuffer{
      .data = bytes->constData(),
      .size = static_cast<size_t>(bytes->size()),
      .owner = std::move(bytes),
      .is_memory_mapped = false,
  };
}

}  // namespace gridlock::services::editor
