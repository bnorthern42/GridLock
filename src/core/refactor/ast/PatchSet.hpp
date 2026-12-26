/**
 * @file PatchSet.hpp
 * @brief Language-agnostic structural `PatchSet`, `FileEdit`, `SpanEdit`, IDE `ActionKind`
 *        categories, strict preflight validator, atomic in-memory applier, and direct
 *        `core::refactor::RefactorPlan` conversion.
 */

#pragma once

#include "../RefactorTypes.hpp"
#include "../RefactorValidator.hpp"
#include "SyntaxSpan.hpp"

#include <QByteArray>
#include <QString>

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace gridlock::core::refactor::ast {

/** @brief Standardized IDE refactoring action categories shared across Rust, Zig, and Odin. */
enum class ActionKind : std::uint8_t {
  Extract,
  Inline,
  Signature,
  Move,
  Organize,
  Convert,
  Generate,
  Rename,
};

/** @brief Returns the human-readable UI menu category label for @p kind. */
[[nodiscard]] QString actionKindCategoryName(ActionKind kind);

/** @brief Returns true if @p category is one of the structured `ActionKind` menu categories. */
[[nodiscard]] bool isStructuredActionCategory(const QString& category);

/** @brief Single UTF-8 span replacement inside a `FileEdit`. */
struct SpanEdit {
  SyntaxSpan span;
  std::string replacementUtf8;

  [[nodiscard]] TextEdit toTextEdit() const {
    return TextEdit{
        span.toByteRange(),
        QByteArray(replacementUtf8.data(), static_cast<qsizetype>(replacementUtf8.size())),
    };
  }

  bool operator==(const SpanEdit&) const noexcept = default;
};

/** @brief File-level operation kind inside a `PatchSet`. */
enum class FileEditKind : std::uint8_t {
  Modify,
  CreateFile,
  DeleteFile,
  MoveFile,
};

/** @brief Single-file structural edit or file-system operation (Create/Delete/Move). */
struct FileEdit {
  FileEditKind kind = FileEditKind::Modify;
  DocumentId document;
  DocumentRevision expectedRevision;
  QString newPath;
  QByteArray initialContentUtf8;
  bool overwrite = false;
  std::vector<SpanEdit> edits;

  bool operator==(const FileEdit&) const noexcept = default;
};

/**
 * @struct PatchSet
 * @brief Multi-file structural refactoring edit plan with validation, reverse-offset atomic
 *        application, rollback, and zero-loss conversion to `core::refactor::RefactorPlan`.
 */
struct PatchSet {
  QString title;
  QString description;
  ActionKind actionKind = ActionKind::Extract;
  std::vector<FileEdit> fileEdits;
  std::vector<QString> warnings;
  bool requiresPreview = false;
  std::optional<SyntaxSpan> selectionAfter;
  std::optional<std::uint64_t> cursorAfter;

  [[nodiscard]] bool isEmpty() const noexcept { return fileEdits.empty(); }

  /** @brief Validates every edit against snapshots resolved via @p lookup without mutating anything. */
  [[nodiscard]] std::expected<void, RefactorError> validate(
      const RefactorValidator::SnapshotLookup& lookup) const;

  /**
   * @brief Validates and applies all `Modify` edits targeting @p docId to @p originalUtf8,
   *        sorting reverse-offset automatically and preserving `\r\n` vs `\n` verbatim.
   */
  [[nodiscard]] std::expected<std::string, RefactorError> applyToString(
      std::string_view originalUtf8,
      const DocumentId& docId,
      const DocumentRevision& currentRevision) const;

  /**
   * @brief Applies every `FileEdit` (`Modify`, `CreateFile`, `MoveFile`, `DeleteFile`) atomically
   *        against an in-memory virtual workspace map (`path -> {utf8Bytes, revision}`), rolling
   *        back completely with zero partial mutations if any check fails.
   */
  [[nodiscard]] std::expected<void, RefactorError> applyTransactional(
      std::unordered_map<std::string, std::pair<std::string, DocumentRevision>>& files) const;

  /** @brief Converts this `PatchSet` directly into GridLock's `core::refactor::RefactorPlan`. */
  [[nodiscard]] RefactorPlan toRefactorPlan() const;
};

}  // namespace gridlock::core::refactor::ast
