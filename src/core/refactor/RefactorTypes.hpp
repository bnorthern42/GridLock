/**
 * @file RefactorTypes.hpp
 * @brief Immutable coordinate types, document snapshots, edit plans, availability states, and
 *        C++23 std::expected error model for GridLock's refactoring framework.
 */

#pragma once

#include "../editor/BufferEngine.hpp"
#include "../editor/PieceTable.hpp"

#include <QByteArray>
#include <QByteArrayView>
#include <QCryptographicHash>
#include <QDir>
#include <QString>

#include <compare>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace gridlock::core::refactor {

/** @brief Strong UTF-8 byte offset coordinate into a document buffer. */
struct ByteOffset {
  std::uint64_t value = 0;

  constexpr auto operator<=>(const ByteOffset&) const noexcept = default;
};

/** @brief Half-open UTF-8 byte range `[begin, end)` within a document buffer. */
struct ByteRange {
  ByteOffset begin{0};
  ByteOffset end{0};

  [[nodiscard]] constexpr bool isEmpty() const noexcept { return begin.value == end.value; }
  [[nodiscard]] constexpr bool isOrdered() const noexcept { return begin.value <= end.value; }
  [[nodiscard]] constexpr std::uint64_t length() const noexcept {
    return (end.value >= begin.value) ? (end.value - begin.value) : 0u;
  }

  constexpr auto operator<=>(const ByteRange&) const noexcept = default;
};

/** @brief Identifies a target document by canonicalized file path and/or open buffer ID. */
struct DocumentId {
  QString filePath;
  std::uint64_t bufferId = 0;

  [[nodiscard]] static DocumentId fromPath(const QString& path) {
    DocumentId id;
    const QString trimmed = path.trimmed();
    id.filePath = trimmed.isEmpty() ? QString() : QDir::cleanPath(trimmed);
    return id;
  }

  [[nodiscard]] static DocumentId fromBuffer(std::uint64_t bufId, const QString& path = {}) {
    DocumentId id = fromPath(path);
    id.bufferId = bufId;
    return id;
  }

  [[nodiscard]] bool isValid() const noexcept { return !filePath.isEmpty() || bufferId != 0; }

  [[nodiscard]] bool operator==(const DocumentId& other) const noexcept {
    if (bufferId != 0 && other.bufferId != 0) {
      return bufferId == other.bufferId &&
             (filePath.isEmpty() || other.filePath.isEmpty() || filePath == other.filePath);
    }
    return filePath == other.filePath && bufferId == other.bufferId;
  }
};

/**
 * @brief Optimistic concurrency revision token using a monotonic buffer version counter,
 *        a SHA-256 UTF-8 content fingerprint, or both.
 */
struct DocumentRevision {
  std::uint64_t version = 0;
  bool hasVersion = false;
  QByteArray contentHash;

  [[nodiscard]] static DocumentRevision fromVersion(std::uint64_t ver) noexcept {
    DocumentRevision rev;
    rev.version = ver;
    rev.hasVersion = true;
    return rev;
  }

  [[nodiscard]] static DocumentRevision fromContentHash(QByteArray sha256) noexcept {
    DocumentRevision rev;
    rev.contentHash = std::move(sha256);
    return rev;
  }

  [[nodiscard]] static DocumentRevision fromUtf8Bytes(QByteArrayView utf8) {
    return fromContentHash(QCryptographicHash::hash(utf8, QCryptographicHash::Sha256));
  }

  [[nodiscard]] static DocumentRevision fromVersionAndHash(std::uint64_t ver, QByteArray sha256) noexcept {
    DocumentRevision rev;
    rev.version = ver;
    rev.hasVersion = true;
    rev.contentHash = std::move(sha256);
    return rev;
  }

  [[nodiscard]] bool isEmpty() const noexcept { return !hasVersion && contentHash.isEmpty(); }

  /**
   * @brief Returns true when @p actual satisfies this expected revision.
   *        Requires at least one matching proof (version or hash) and zero conflicting proofs.
   */
  [[nodiscard]] bool matches(const DocumentRevision& actual) const noexcept {
    if (isEmpty() || actual.isEmpty()) return false;
    bool checkedAny = false;
    if (hasVersion) {
      if (!actual.hasVersion || version != actual.version) return false;
      checkedAny = true;
    }
    if (!contentHash.isEmpty()) {
      if (actual.contentHash.isEmpty() || contentHash != actual.contentHash) return false;
      checkedAny = true;
    }
    return checkedAny;
  }

  bool operator==(const DocumentRevision&) const noexcept = default;
};

/** @brief Language, dialect, and compilation target metadata for a document snapshot. */
struct LanguageContext {
  QString languageId;
  QString dialect;
  QString standard;
  QString targetTriple;
  bool preprocessed = false;
  bool embedded = false;

  bool operator==(const LanguageContext&) const noexcept = default;
};

/** @brief Immutable point-in-time UTF-8 view of a document for preflight validation and planning. */
struct DocumentSnapshot {
  DocumentId id;
  DocumentRevision revision;
  LanguageContext language;
  std::shared_ptr<const QByteArray> utf8Bytes;
  std::optional<editor::PieceTable::Snapshot> pieceSnapshot;

  [[nodiscard]] static DocumentSnapshot fromUtf8(DocumentId docId,
                                                 DocumentRevision rev,
                                                 QByteArray bytes,
                                                 LanguageContext lang = {}) {
    DocumentSnapshot snap;
    snap.id = std::move(docId);
    snap.revision = std::move(rev);
    snap.language = std::move(lang);
    snap.utf8Bytes = std::make_shared<const QByteArray>(std::move(bytes));
    return snap;
  }

  [[nodiscard]] static DocumentSnapshot fromPieceTable(DocumentId docId,
                                                       const editor::BufferEngine& engine,
                                                       LanguageContext lang = {}) {
    DocumentSnapshot snap;
    snap.id = std::move(docId);
    snap.revision = DocumentRevision::fromVersion(engine.revision());
    snap.language = std::move(lang);
    snap.pieceSnapshot = engine.snapshot();
    return snap;
  }

  [[nodiscard]] std::uint64_t byteSize() const noexcept {
    if (pieceSnapshot.has_value()) {
      return static_cast<std::uint64_t>(pieceSnapshot->byte_length());
    }
    return utf8Bytes ? static_cast<std::uint64_t>(utf8Bytes->size()) : 0u;
  }

  [[nodiscard]] bool isCharBoundary(std::uint64_t offset) const noexcept {
    if (pieceSnapshot.has_value()) {
      return pieceSnapshot->is_char_boundary(static_cast<size_t>(offset));
    }
    const std::uint64_t len = byteSize();
    if (offset == 0 || offset == len) return true;
    if (offset > len || !utf8Bytes) return false;
    const auto byte = static_cast<unsigned char>(utf8Bytes->at(static_cast<qsizetype>(offset)));
    return (byte & 0xC0u) != 0x80u;
  }

  [[nodiscard]] QByteArray materializeUtf8() const {
    if (utf8Bytes) return *utf8Bytes;
    if (pieceSnapshot.has_value()) {
      const std::string text = pieceSnapshot->text();
      return QByteArray(text.data(), static_cast<qsizetype>(text.size()));
    }
    return {};
  }
};

/** @brief Single UTF-8 byte-range replacement edit. */
struct TextEdit {
  ByteRange range;
  QByteArray replacementUtf8;

  bool operator==(const TextEdit&) const noexcept = default;
};

/** @brief Revision-guarded set of edits targeting one document. */
struct DocumentEdit {
  DocumentId document;
  DocumentRevision expectedRevision;
  std::vector<TextEdit> edits;

  bool operator==(const DocumentEdit&) const noexcept = default;
};

/** @brief File-level operation descriptor for future create/rename/delete plans. */
enum class FileOperationKind : std::uint8_t {
  Create,
  Rename,
  Delete,
};

struct FileOperation {
  FileOperationKind kind = FileOperationKind::Create;
  QString path;
  QString newPath;
  QByteArray initialContentUtf8;
  bool overwrite = false;

  bool operator==(const FileOperation&) const noexcept = default;
};

/** @brief Immutable multi-document refactoring plan returned by providers and consumed by executors. */
struct RefactorPlan {
  QString title;
  QString description;
  std::vector<DocumentEdit> documents;
  std::vector<FileOperation> fileOperations;
  std::vector<QString> diagnostics;
  bool requiresPreview = true;
};

/** @brief Standardized error categories for refactoring availability, planning, and validation. */
enum class RefactorErrorCode : std::uint8_t {
  Unsupported,
  InvalidSelection,
  InvalidArguments,
  SemanticConflict,
  StaleSnapshot,
  BackendUnavailable,
  Cancelled,
  Timeout,
  InvalidEdits,
  InternalError,
};

/** @brief Structured error payload paired with `std::expected`. */
struct RefactorError {
  RefactorErrorCode code = RefactorErrorCode::InternalError;
  QString message;

  bool operator==(const RefactorError&) const noexcept = default;
};

using PlanResult = std::expected<RefactorPlan, RefactorError>;

/** @brief Action enablement / availability classification for UI and command routing. */
enum class AvailabilityState : std::uint8_t {
  Available,
  Unsupported,
  InvalidSelection,
  MissingBackend,
  Indexing,
  ReadOnly,
  Unsafe,
  Ambiguous,
};

struct Availability {
  AvailabilityState state = AvailabilityState::Unsupported;
  QString reason;

  [[nodiscard]] constexpr bool isAvailable() const noexcept {
    return state == AvailabilityState::Available;
  }

  bool operator==(const Availability&) const noexcept = default;
};

/** @brief Canonical mapping from non-available AvailabilityState to RefactorErrorCode. */
[[nodiscard]] constexpr RefactorErrorCode availabilityToErrorCode(AvailabilityState state) noexcept {
  switch (state) {
    case AvailabilityState::InvalidSelection:
      return RefactorErrorCode::InvalidSelection;
    case AvailabilityState::MissingBackend:
    case AvailabilityState::Indexing:
      return RefactorErrorCode::BackendUnavailable;
    case AvailabilityState::Unsafe:
    case AvailabilityState::Ambiguous:
      return RefactorErrorCode::SemanticConflict;
    case AvailabilityState::ReadOnly:
    case AvailabilityState::Unsupported:
    case AvailabilityState::Available:
      return RefactorErrorCode::Unsupported;
  }
  return RefactorErrorCode::Unsupported;
}

}  // namespace gridlock::core::refactor
