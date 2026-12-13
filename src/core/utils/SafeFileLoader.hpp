// Non-blocking, TOCTOU-hardened file inspection, bounded UTF-8 loading, and
// atomic checked saving.
//
// Guards against blocking on special filesystem entries (FIFOs, character/block
// devices such as `/dev/zero`, sockets, circular or broken symlinks), unbounded
// allocations on oversized or sparse files, silent binary truncation at
// embedded NUL bytes, and silent lossy `U+FFFD` overwrites of malformed UTF-8.

#pragma once

#include <QByteArray>
#include <QString>

namespace gridlock::core::utils {

// Outcome classification for `SafeFileLoader` read and write operations.
enum class SafeFileStatus {
  // Operation succeeded cleanly.
  Ok,
  // Target path does not exist.
  NotFound,
  // Target is a FIFO, socket, device, directory, broken/cyclic symlink, or
  // lacks read permission.
  SpecialOrUnreadableFile,
  // Regular file size exceeds the configured `maxBytes` ceiling.
  FileTooLarge,
  // Embedded NUL bytes or binary payload detected while `allowBinary` is false.
  BinaryContentDetected,
  // Underlying OS read or UTF-8 decoding error.
  ReadError,
  // Refused to overwrite a file originally containing invalid UTF-8 without
  // explicit `allowLossyUtf8Overwrite`.
  LossySaveRefused,
  // Underlying atomic write or commit error.
  WriteError,
};

// Policy options controlling `SafeFileLoader::inspectAndRead()`.
struct SafeFileLoadOptions {
  // Maximum regular-file byte length permitted (`0` disables the ceiling).
  qint64 maxBytes = 32LL * 1024 * 1024;
  // When true, allow loading files containing NUL bytes into `rawBytes`.
  bool allowBinary = false;
  // When true, decode malformed UTF-8 with replacement characters while
  // flagging `hasInvalidUtf8 = true`.
  bool allowInvalidUtf8 = true;
  // When true, read a bounded prefix of oversized files and mark `truncated`.
  bool allowTruncatedPreview = false;
  // When true, normalize `\r\n` line endings to `\n`.
  bool normalizeCrLf = false;
};

// Structured result returned by `SafeFileLoader::inspectRegularFile()` and
// `inspectAndRead()`.
struct SafeFileLoadResult {
  // Terminal status code.
  SafeFileStatus status = SafeFileStatus::Ok;
  // Decoded UTF-8 text when `isOk()` and not binary.
  QString text;
  // Raw file bytes read from disk.
  QByteArray rawBytes;
  // On-disk byte length reported by `stat()`.
  qint64 fileSizeBytes = 0;
  // True if a UTF-8 BOM (`EF BB BF`) was detected and stripped from `text`.
  bool hasBom = false;
  // True if malformed UTF-8 byte sequences were encountered during decoding.
  bool hasInvalidUtf8 = false;
  // True if NUL bytes or binary content heuristics triggered.
  bool isBinary = false;
  // True if only a bounded prefix was read (`allowTruncatedPreview`).
  bool truncated = false;
  // Human-readable diagnostic when `status != SafeFileStatus::Ok`.
  QString errorMessage;

  // Returns true when `status == SafeFileStatus::Ok`.
  bool isOk() const noexcept { return status == SafeFileStatus::Ok; }
};

// Policy options controlling `SafeFileLoader::writeAtomicChecked()` and
// `writeTextAtomicChecked()`.
struct SafeFileWriteOptions {
  // True when the buffer originally decoded malformed UTF-8 on load.
  bool sourceHadInvalidUtf8 = false;
  // Explicit user opt-in allowing lossy UTF-8 overwrite when
  // `sourceHadInvalidUtf8` is true.
  bool allowLossyUtf8Overwrite = false;
  // When true, prepend a UTF-8 BOM (`EF BB BF`) on write.
  bool preserveUtf8Bom = false;
  // Test hook forcing a simulated write failure before `QSaveFile::commit()`.
  bool simulateWriteFailure = false;
};

// Structured result returned by atomic checked write helpers.
struct SafeFileWriteResult {
  // Terminal write status code.
  SafeFileStatus status = SafeFileStatus::Ok;
  // Total bytes written and committed.
  qint64 bytesWritten = 0;
  // Human-readable diagnostic when `status != SafeFileStatus::Ok`.
  QString errorMessage;

  // Returns true when `status == SafeFileStatus::Ok`.
  bool isOk() const noexcept { return status == SafeFileStatus::Ok; }
};

// Stateless filesystem safety guard for non-blocking inspection, bounded
// reading, and atomic writing of workspace files.
//
// Uses `O_NONBLOCK` / `fstat` checks on POSIX to eliminate TOCTOU races between
// file-type inspection and open, preventing UI hangs on named pipes or device
// nodes.
class SafeFileLoader {
 public:
  // Default 32 MiB text-file load ceiling.
  static constexpr qint64 kDefaultMaxTextBytes = 32LL * 1024 * 1024;

  // Validates that `filePath` resolves to a regular file within `maxBytes`
  // without blocking on FIFOs, sockets, device nodes, directories, or cyclic
  // symlinks (`ELOOP`).
  static SafeFileLoadResult inspectRegularFile(const QString& filePath,
                                               qint64 maxBytes = kDefaultMaxTextBytes);

  // Inspects, bounds-reads, checks for NUL-byte binary payloads, and strictly
  // decodes UTF-8 according to `options`.
  static SafeFileLoadResult inspectAndRead(const QString& filePath,
                                           const SafeFileLoadOptions& options = {});

  // Atomically writes `bytes` to `filePath` via `QSaveFile`, verifying written
  // byte count and commit status.
  static SafeFileWriteResult writeAtomicChecked(const QString& filePath,
                                                const QByteArray& bytes,
                                                const SafeFileWriteOptions& options = {});

  // Encodes `text` as UTF-8 and delegates to `writeAtomicChecked()`, refusing
  // silent lossy overwrites when `options.sourceHadInvalidUtf8` is set without
  // `options.allowLossyUtf8Overwrite`.
  static SafeFileWriteResult writeTextAtomicChecked(const QString& filePath,
                                                    const QString& text,
                                                    const SafeFileWriteOptions& options = {});
};

}  // namespace gridlock::core::utils
