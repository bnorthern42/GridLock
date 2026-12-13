/// @file SafeFileLoader.hpp
/// @brief Non-blocking, TOCTOU-hardened file inspection, bounded UTF-8 loading, and atomic checked saving.

#pragma once

#include <QByteArray>
#include <QString>

namespace gridlock::core::utils {

/// @brief Outcome classification for `SafeFileLoader` read and write operations.
enum class SafeFileStatus {
  /// @brief Operation succeeded cleanly.
  Ok,
  /// @brief Target path does not exist.
  NotFound,
  /// @brief Target is a FIFO, socket, device, directory, broken/cyclic symlink, or lacks read permission.
  SpecialOrUnreadableFile,
  /// @brief Regular file size exceeds the configured `maxBytes` ceiling.
  FileTooLarge,
  /// @brief Embedded NUL bytes or binary payload detected while `allowBinary` is false.
  BinaryContentDetected,
  /// @brief Underlying OS read or UTF-8 decoding error.
  ReadError,
  /// @brief Refused to overwrite a file originally containing invalid UTF-8 without explicit `allowLossyUtf8Overwrite`.
  LossySaveRefused,
  /// @brief Underlying atomic write or commit error.
  WriteError,
};

/// @brief Policy options controlling `SafeFileLoader::inspectAndRead()`.
struct SafeFileLoadOptions {
  /// @brief Maximum regular-file byte length permitted (`0` disables the ceiling).
  qint64 maxBytes = 32LL * 1024 * 1024;
  /// @brief When true, allow loading files containing NUL bytes into `rawBytes`.
  bool allowBinary = false;
  /// @brief When true, decode malformed UTF-8 with replacement characters while flagging `hasInvalidUtf8 = true`.
  bool allowInvalidUtf8 = true;
  /// @brief When true, read a bounded prefix of oversized files and mark `truncated`.
  bool allowTruncatedPreview = false;
  /// @brief When true, normalize `\r\n` line endings to `\n`.
  bool normalizeCrLf = false;
};

/// @brief Structured result returned by `SafeFileLoader::inspectRegularFile()` and `inspectAndRead()`.
struct SafeFileLoadResult {
  /// @brief Terminal status code.
  SafeFileStatus status = SafeFileStatus::Ok;
  /// @brief Decoded UTF-8 text when `isOk()` and not binary.
  QString text;
  /// @brief Raw file bytes read from disk.
  QByteArray rawBytes;
  /// @brief On-disk byte length reported by `stat()`.
  qint64 fileSizeBytes = 0;
  /// @brief True if a UTF-8 BOM (`EF BB BF`) was detected and stripped from `text`.
  bool hasBom = false;
  /// @brief True if malformed UTF-8 byte sequences were encountered during decoding.
  bool hasInvalidUtf8 = false;
  /// @brief True if NUL bytes or binary content heuristics triggered.
  bool isBinary = false;
  /// @brief True if only a bounded prefix was read (`allowTruncatedPreview`).
  bool truncated = false;
  /// @brief Human-readable diagnostic when `status != SafeFileStatus::Ok`.
  QString errorMessage;

  /// @brief Returns true when `status == SafeFileStatus::Ok`.
  bool isOk() const noexcept { return status == SafeFileStatus::Ok; }
};

/// @brief Policy options controlling `SafeFileLoader::writeAtomicChecked()` and `writeTextAtomicChecked()`.
struct SafeFileWriteOptions {
  /// @brief True when the buffer originally decoded malformed UTF-8 on load.
  bool sourceHadInvalidUtf8 = false;
  /// @brief Explicit user opt-in allowing lossy UTF-8 overwrite when `sourceHadInvalidUtf8` is true.
  bool allowLossyUtf8Overwrite = false;
  /// @brief When true, prepend a UTF-8 BOM (`EF BB BF`) on write.
  bool preserveUtf8Bom = false;
  /// @brief Test hook forcing a simulated write failure before `QSaveFile::commit()`.
  bool simulateWriteFailure = false;
};

/// @brief Structured result returned by atomic checked write helpers.
struct SafeFileWriteResult {
  /// @brief Terminal write status code.
  SafeFileStatus status = SafeFileStatus::Ok;
  /// @brief Total bytes written and committed.
  qint64 bytesWritten = 0;
  /// @brief Human-readable diagnostic when `status != SafeFileStatus::Ok`.
  QString errorMessage;

  /// @brief Returns true when `status == SafeFileStatus::Ok`.
  bool isOk() const noexcept { return status == SafeFileStatus::Ok; }
};

/// @brief Stateless filesystem safety guard for non-blocking inspection, bounded reading, and atomic writing of workspace files.
/// @par POSIX Hardening
/// Guards against blocking on FIFOs, character/block devices (such as `/dev/zero`), sockets,
/// circular/broken symlinks (`ELOOP`), unbounded allocations on sparse files, silent NUL truncation,
/// and lossy `U+FFFD` overwrites by using `O_NONBLOCK` / `fstat` checks on POSIX to eliminate TOCTOU races.
class SafeFileLoader {
 public:
  /// @brief Default 32 MiB text-file load ceiling.
  static constexpr qint64 kDefaultMaxTextBytes = 32LL * 1024 * 1024;

  /// @brief Validates that `filePath` resolves to a regular file within `maxBytes` without blocking on special nodes.
  /// @param filePath Filesystem path to inspect.
  /// @param maxBytes Maximum permitted regular file size in bytes.
  /// @returns Inspection result with `status == SafeFileStatus::Ok` if safe to read.
  static SafeFileLoadResult inspectRegularFile(const QString& filePath,
                                               qint64 maxBytes = kDefaultMaxTextBytes);

  /// @brief Inspects, bounds-reads, checks for NUL-byte binary payloads, and strictly decodes UTF-8 according to `options`.
  /// @param filePath Filesystem path to read.
  /// @param options Bounded load and decoding policy options.
  /// @returns Load result containing decoded text or raw bytes and status flags.
  static SafeFileLoadResult inspectAndRead(const QString& filePath,
                                           const SafeFileLoadOptions& options = {});

  /// @brief Atomically writes `bytes` to `filePath` via `QSaveFile`, verifying written byte count and commit status.
  /// @param filePath Destination file path.
  /// @param bytes Raw payload bytes to persist atomically.
  /// @param options Write policy and test-simulation options.
  /// @returns Atomic write result with committed byte count or error detail.
  static SafeFileWriteResult writeAtomicChecked(const QString& filePath,
                                                const QByteArray& bytes,
                                                const SafeFileWriteOptions& options = {});

  /// @brief Encodes `text` as UTF-8 and delegates to `writeAtomicChecked()`, refusing silent lossy overwrites when `options.sourceHadInvalidUtf8` is set without `options.allowLossyUtf8Overwrite`.
  /// @param filePath Destination file path.
  /// @param text Unicode string content to encode as UTF-8.
  /// @param options Write policy options (including BOM preservation and lossy-save guard).
  /// @returns Atomic write result with `LossySaveRefused` or commit status.
  static SafeFileWriteResult writeTextAtomicChecked(const QString& filePath,
                                                    const QString& text,
                                                    const SafeFileWriteOptions& options = {});
};

}  // namespace gridlock::core::utils
