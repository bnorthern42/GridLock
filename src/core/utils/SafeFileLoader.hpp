/**
 * @file SafeFileLoader.hpp
 * @brief Non-blocking, TOCTOU-hardened file inspection, bounded UTF-8 loading, and atomic saving.
 *
 * Guards against blocking on special filesystem entries (FIFOs, character/block devices such as
 * `/dev/zero`, sockets, circular/broken symlinks), unbounded allocations on oversized/sparse files,
 * silent binary truncation at embedded NUL bytes, and silent lossy `U+FFFD` overwrites of malformed
 * UTF-8 files.
 */

#pragma once

#include <QByteArray>
#include <QString>

namespace gridlock::core::utils {

/** @brief Outcome classification for SafeFileLoader read and write operations. */
enum class SafeFileStatus {
  Ok,
  NotFound,
  SpecialOrUnreadableFile,
  FileTooLarge,
  BinaryContentDetected,
  ReadError,
  LossySaveRefused,
  WriteError,
};

/** @brief Policy options for SafeFileLoader::inspectAndRead(). */
struct SafeFileLoadOptions {
  qint64 maxBytes = 32LL * 1024 * 1024;
  bool allowBinary = false;
  bool allowInvalidUtf8 = true;
  bool allowTruncatedPreview = false;
  bool normalizeCrLf = false;
};

/** @brief Structured result returned by SafeFileLoader::inspectRegularFile() and inspectAndRead(). */
struct SafeFileLoadResult {
  SafeFileStatus status = SafeFileStatus::Ok;
  QString text;
  QByteArray rawBytes;
  qint64 fileSizeBytes = 0;
  bool hasBom = false;
  bool hasInvalidUtf8 = false;
  bool isBinary = false;
  bool truncated = false;
  QString errorMessage;

  bool isOk() const noexcept { return status == SafeFileStatus::Ok; }
};

/** @brief Policy options for SafeFileLoader::writeAtomicChecked() and writeTextAtomicChecked(). */
struct SafeFileWriteOptions {
  bool sourceHadInvalidUtf8 = false;
  bool allowLossyUtf8Overwrite = false;
  bool preserveUtf8Bom = false;
  bool simulateWriteFailure = false;
};

/** @brief Structured result returned by atomic checked writes. */
struct SafeFileWriteResult {
  SafeFileStatus status = SafeFileStatus::Ok;
  qint64 bytesWritten = 0;
  QString errorMessage;

  bool isOk() const noexcept { return status == SafeFileStatus::Ok; }
};

/**
 * @class SafeFileLoader
 * @brief Stateless filesystem safety guard for reading and atomically writing workspace files.
 */
class SafeFileLoader {
 public:
  static constexpr qint64 kDefaultMaxTextBytes = 32LL * 1024 * 1024;

  /**
   * @brief Validates that @p filePath resolves to a regular file without blocking on special entries.
   *
   * Rejects FIFOs, sockets, character/block devices, directories, broken symlinks, circular symlinks
   * (`ELOOP`), and files exceeding @p maxBytes (when `maxBytes > 0`).
   */
  static SafeFileLoadResult inspectRegularFile(const QString& filePath,
                                               qint64 maxBytes = kDefaultMaxTextBytes);

  /**
   * @brief Inspects, bounds-reads, checks for NUL-byte binary payloads, and strictly decodes UTF-8.
   */
  static SafeFileLoadResult inspectAndRead(const QString& filePath,
                                           const SafeFileLoadOptions& options = {});

  /**
   * @brief Atomically writes @p bytes to @p filePath via `QSaveFile`, verifying byte count and commit.
   */
  static SafeFileWriteResult writeAtomicChecked(const QString& filePath,
                                                const QByteArray& bytes,
                                                const SafeFileWriteOptions& options = {});

  /**
   * @brief Encodes @p text as UTF-8 and delegates to writeAtomicChecked(), refusing silent lossy overwrites.
   */
  static SafeFileWriteResult writeTextAtomicChecked(const QString& filePath,
                                                    const QString& text,
                                                    const SafeFileWriteOptions& options = {});
};

}  // namespace gridlock::core::utils
