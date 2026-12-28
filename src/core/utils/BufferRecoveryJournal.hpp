/// @file BufferRecoveryJournal.hpp
/// @brief Crash-resilient unsaved-buffer recovery journal and defensive Qt state / `compile_commands.json` validators.

#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

namespace gridlock::core::utils {

/// @brief Serializable unsaved editor buffer snapshot stored in the recovery journal.
struct BufferRecoveryEntry {
  /// @brief Deterministic SHA-256 journal key computed by `computeJournalId()`.
  QString journalId;
  /// @brief Owning workspace root path (may be empty for standalone files).
  QString workspaceRoot;
  /// @brief Canonical or absolute path of the edited file on disk.
  QString originalPath;
  /// @brief Unique identifier for untitled buffers not yet saved to disk.
  QString tempUntitledId;
  /// @brief Full unsaved UTF-8 buffer contents.
  QString utf8Content;
  /// @brief 1-based cursor line at snapshot time.
  int cursorLine = 1;
  /// @brief 0-based cursor column at snapshot time.
  int cursorColumn = 0;
  /// @brief ISO-8601 UTC timestamp of the snapshot write.
  QString utcTimestamp;
};

/// @brief Parsed translation-unit entry from a Clang/Meson/CMake `compile_commands.json` database.
struct CompileCommandEntry {
  /// @brief Build working directory for the translation unit.
  QString directory;
  /// @brief Source file path relative to `directory` or absolute.
  QString file;
  /// @brief Raw shell command string (when `arguments` is not provided).
  QString command;
  /// @brief Tokenized compiler argument vector.
  QStringList arguments;
};

/// @brief Atomic crash-recovery journal for unsaved editor buffers plus defensive Qt state and JSON helpers.
/// @par Security & Atomicity
/// All snapshot files and session markers are written atomically with owner-only `0600` permissions
/// under `AppLocalDataLocation/recovery/` so sensitive source buffers are never exposed on shared
/// HPC filesystems.
class BufferRecoveryJournal {
 public:
  /// @brief Constructs a journal rooted at `overrideDir`, or `AppLocalDataLocation/recovery/` when empty.
  /// @param overrideDir Optional custom directory path for isolated tests.
  explicit BufferRecoveryJournal(const QString& overrideDir = QString());

  /// @brief Returns the directory storing recovery snapshots and `session.active`.
  /// @returns Absolute recovery journal directory path.
  QString journalDirectory() const { return m_journalDir; }

  /// @brief Creates the active-session marker (`session.active`) with `0600` permissions.
  /// @returns True if the marker was created cleanly.
  bool markSessionActive();

  /// @brief Removes `session.active` during graceful application shutdown.
  void markCleanShutdown();

  /// @brief Returns true when a previous run left `session.active` or pending recovery snapshots on disk.
  /// @returns True if unclean shutdown recovery data is present.
  bool hasUncleanShutdownMarker() const;

  /// @brief Atomically writes a `0600` JSON recovery snapshot for dirty buffer `entry`.
  /// @param entry Buffer recovery snapshot payload.
  /// @param errorOut Optional error message populated on write failure.
  /// @returns True on atomic write success.
  bool recordSnapshot(const BufferRecoveryEntry& entry, QString* errorOut = nullptr);

  /// @brief Removes the recovery snapshot associated with a saved or cleanly closed buffer.
  /// @param workspaceRoot Owning workspace root path.
  /// @param originalPath File path on disk.
  /// @param tempUntitledId Untitled buffer ID when `originalPath` is empty.
  /// @returns True if the snapshot was removed or absent.
  bool clearSnapshot(const QString& workspaceRoot,
                     const QString& originalPath,
                     const QString& tempUntitledId = QString());

  /// @brief Removes the recovery snapshot file with exact journal key `journalId`.
  /// @param journalId Valid alphanumeric SHA-256 journal identifier.
  /// @returns True if the file was removed or absent; false on invalid ID or unlink failure.
  bool clearSnapshotById(const QString& journalId);

  /// @brief Deletes legacy virtual/URI snapshots and older duplicate snapshots for the same target key.
  /// @returns Count of pruned snapshot files.
  int pruneVirtualAndDuplicateSnapshots();

  /// @brief Returns true when `path` is a virtual/plugin/playground URI (e.g. `gridlock://...`).
  static bool isVirtualOrNonFileUri(const QString& path);

  /// @brief Lists all valid pending recovery snapshots, optionally filtered to `workspaceRootFilter`.
  /// @param workspaceRootFilter Optional workspace root path filter.
  /// @returns Pending recovery snapshots.
  QVector<BufferRecoveryEntry> pendingSnapshots(const QString& workspaceRootFilter = QString()) const;

  /// @brief Deletes all recovery snapshot files from the journal directory and returns the number removed.
  /// @returns Count of purged snapshot files.
  int purgeAll();

  /// @brief Computes the deterministic SHA-256 journal key for a workspace plus original path or untitled buffer ID.
  /// @param workspaceRoot Owning workspace root path.
  /// @param originalPath File path on disk.
  /// @param tempUntitledId Untitled buffer identifier.
  /// @returns Deterministic SHA-256 hex key.
  static QString computeJournalId(const QString& workspaceRoot,
                                  const QString& originalPath,
                                  const QString& tempUntitledId = QString());

  /// @brief Validates that a saved Qt `State_v9` or `QSplitter` blob is non-empty, within `maxBytes`, and begins with a plausible Qt state magic header before passing it to `restoreState()`.
  /// @param blob Serialized Qt state byte array.
  /// @param maxBytes Maximum permitted blob size in bytes.
  /// @returns True if `blob` passes structural sanity checks.
  static bool isPlausibleQtStateBlob(const QByteArray& blob, qint64 maxBytes = 1024 * 1024);

  /// @brief Defensively parses `compile_commands.json` at `filePath`, filtering malformed entries.
  /// @param filePath Path to `compile_commands.json`.
  /// @param warningOut Optional warning message populated on invalid JSON, non-array roots, or unreadable files.
  /// @returns Valid parsed `CompileCommandEntry` records (empty on error).
  static QVector<CompileCommandEntry> parseCompileCommandsJson(const QString& filePath,
                                                               QString* warningOut = nullptr);

 private:
  QString snapshotFilePath(const QString& journalId) const;
  QString markerFilePath() const;

  QString m_journalDir;
};

}  // namespace gridlock::core::utils
