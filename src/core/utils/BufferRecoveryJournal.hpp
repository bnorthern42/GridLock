// Crash-resilient unsaved-buffer recovery journal and defensive Qt state /
// `compile_commands.json` validators.
//
// Persists atomic `0600` per-buffer recovery snapshots under
// `AppLocalDataLocation/recovery/` keyed by SHA-256 of workspace root and
// canonical path, tracks clean versus unclean session shutdowns via
// `session.active`, and validates Qt layout blobs and compilation databases
// defensively before deserialization.

#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

namespace gridlock::core::utils {

// Serializable unsaved editor buffer snapshot stored in the recovery journal.
struct BufferRecoveryEntry {
  // Deterministic SHA-256 journal key computed by `computeJournalId()`.
  QString journalId;
  // Owning workspace root path (may be empty for standalone files).
  QString workspaceRoot;
  // Canonical or absolute path of the edited file on disk.
  QString originalPath;
  // Unique identifier for untitled buffers not yet saved to disk.
  QString tempUntitledId;
  // Full unsaved UTF-8 buffer contents.
  QString utf8Content;
  // 1-based cursor line at snapshot time.
  int cursorLine = 1;
  // 0-based cursor column at snapshot time.
  int cursorColumn = 0;
  // ISO-8601 UTC timestamp of the snapshot write.
  QString utcTimestamp;
};

// Parsed translation-unit entry from a Clang/Meson/CMake
// `compile_commands.json` database.
struct CompileCommandEntry {
  // Build working directory for the translation unit.
  QString directory;
  // Source file path relative to `directory` or absolute.
  QString file;
  // Raw shell command string (when `arguments` is not provided).
  QString command;
  // Tokenized compiler argument vector.
  QStringList arguments;
};

// Atomic crash-recovery journal for unsaved editor buffers plus defensive Qt
// state and JSON helpers.
//
// All snapshot files and session markers are written atomically with owner-only
// `0600` permissions so sensitive source buffers are never exposed on shared
// HPC filesystems.
class BufferRecoveryJournal {
 public:
  // Constructs a journal rooted at `overrideDir`, or
  // `AppLocalDataLocation/recovery/` when empty.
  explicit BufferRecoveryJournal(const QString& overrideDir = QString());

  // Returns the directory storing recovery snapshots and `session.active`.
  QString journalDirectory() const { return m_journalDir; }

  // Creates the active-session marker (`session.active`) with `0600`
  // permissions.
  bool markSessionActive();

  // Removes `session.active` during graceful application shutdown.
  void markCleanShutdown();

  // Returns true when a previous run left `session.active` or pending recovery
  // snapshots on disk.
  bool hasUncleanShutdownMarker() const;

  // Atomically writes a `0600` JSON recovery snapshot for dirty buffer `entry`.
  bool recordSnapshot(const BufferRecoveryEntry& entry, QString* errorOut = nullptr);

  // Removes the recovery snapshot associated with a saved or cleanly closed
  // buffer.
  bool clearSnapshot(const QString& workspaceRoot,
                     const QString& originalPath,
                     const QString& tempUntitledId = QString());

  // Lists all valid pending recovery snapshots, optionally filtered to
  // `workspaceRootFilter`.
  QVector<BufferRecoveryEntry> pendingSnapshots(const QString& workspaceRootFilter = QString()) const;

  // Deletes all recovery snapshot files from the journal directory and returns
  // the number removed.
  int purgeAll();

  // Computes the deterministic SHA-256 journal key for a workspace plus
  // original path or untitled buffer ID.
  static QString computeJournalId(const QString& workspaceRoot,
                                  const QString& originalPath,
                                  const QString& tempUntitledId = QString());

  // Validates that a saved Qt `State_v9` or `QSplitter` blob is non-empty,
  // within `maxBytes`, and begins with a plausible Qt state magic header before
  // passing it to `restoreState()`.
  static bool isPlausibleQtStateBlob(const QByteArray& blob, qint64 maxBytes = 1024 * 1024);

  // Defensively parses `compile_commands.json` at `filePath`, filtering
  // malformed entries and returning an empty list with `warningOut` on invalid
  // JSON, non-array roots, or unreadable files.
  static QVector<CompileCommandEntry> parseCompileCommandsJson(const QString& filePath,
                                                               QString* warningOut = nullptr);

 private:
  QString snapshotFilePath(const QString& journalId) const;
  QString markerFilePath() const;

  QString m_journalDir;
};

}  // namespace gridlock::core::utils
