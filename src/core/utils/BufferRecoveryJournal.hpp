/**
 * @file BufferRecoveryJournal.hpp
 * @brief Crash-resilient unsaved-buffer recovery journal and defensive state/JSON fallback validators.
 *
 * Persists atomic `0600` per-buffer recovery snapshots under `AppLocalDataLocation/recovery/`
 * keyed by canonical path + workspace root hash, tracks clean vs. unclean session shutdowns,
 * and validates Qt `State_v9` layout blobs and `compile_commands.json` databases defensively.
 */

#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

namespace gridlock::core::utils {

/** @brief Serializable unsaved editor buffer snapshot stored in the recovery journal. */
struct BufferRecoveryEntry {
  QString journalId;
  QString workspaceRoot;
  QString originalPath;
  QString tempUntitledId;
  QString utf8Content;
  int cursorLine = 1;
  int cursorColumn = 0;
  QString utcTimestamp;
};

/** @brief Parsed entry from a Clang/Meson/CMake `compile_commands.json` database. */
struct CompileCommandEntry {
  QString directory;
  QString file;
  QString command;
  QStringList arguments;
};

/**
 * @class BufferRecoveryJournal
 * @brief Atomic crash-recovery journal for unsaved editor buffers plus defensive state/JSON helpers.
 */
class BufferRecoveryJournal {
 public:
  /**
   * @brief Constructs a journal rooted at @p overrideDir, or `AppLocalDataLocation/recovery/` when empty.
   */
  explicit BufferRecoveryJournal(const QString& overrideDir = QString());

  /** @brief Returns the directory where recovery journals and session markers are stored. */
  QString journalDirectory() const { return m_journalDir; }

  /** @brief Creates the active-session marker (`session.active`) with `0600` permissions. */
  bool markSessionActive();

  /** @brief Removes the active-session marker during graceful application shutdown. */
  void markCleanShutdown();

  /** @brief Returns true if a previous session left `session.active` or pending recovery snapshots behind. */
  bool hasUncleanShutdownMarker() const;

  /** @brief Atomically writes a `0600` JSON recovery snapshot for a dirty buffer. */
  bool recordSnapshot(const BufferRecoveryEntry& entry, QString* errorOut = nullptr);

  /** @brief Removes the recovery snapshot associated with a saved or cleanly closed buffer. */
  bool clearSnapshot(const QString& workspaceRoot,
                     const QString& originalPath,
                     const QString& tempUntitledId = QString());

  /** @brief Lists all valid pending recovery snapshots (optionally filtered by @p workspaceRootFilter). */
  QVector<BufferRecoveryEntry> pendingSnapshots(const QString& workspaceRootFilter = QString()) const;

  /** @brief Deletes all recovery snapshot files from the journal directory and returns the count removed. */
  int purgeAll();

  /** @brief Computes the deterministic SHA-256 journal key for a workspace + file/untitled identifier. */
  static QString computeJournalId(const QString& workspaceRoot,
                                  const QString& originalPath,
                                  const QString& tempUntitledId = QString());

  /**
   * @brief Validates that a saved Qt `State_v9` / `QSplitter` state blob is structurally plausible
   *        (non-empty, bounded size, valid Qt state magic header) before calling `restoreState()`.
   */
  static bool isPlausibleQtStateBlob(const QByteArray& blob, qint64 maxBytes = 1024 * 1024);

  /**
   * @brief Defensively parses a `compile_commands.json` file, filtering malformed entries and returning
   *        an empty list with a non-fatal warning on invalid JSON, non-array root, or unreadable files.
   */
  static QVector<CompileCommandEntry> parseCompileCommandsJson(const QString& filePath,
                                                               QString* warningOut = nullptr);

 private:
  QString snapshotFilePath(const QString& journalId) const;
  QString markerFilePath() const;

  QString m_journalDir;
};

}  // namespace gridlock::core::utils
