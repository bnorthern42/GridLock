/**
 * @file GitNotesService.hpp
 * @brief Async, non-blocking QProcess service for `git notes` operations with custom namespaces.
 */

#pragma once

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <functional>

class QProcess;

namespace gridlock::core::git {

/** @brief Single entry returned by `git notes list` (`<noteBlobHash> <objectHash>`). */
struct GitNoteEntry {
  QString noteBlobHash;
  QString objectHash;
};

/** @brief Result envelope emitted by every async GitNotesService request. */
struct GitNotesOpResult {
  uint64_t requestId = 0;
  bool ok = false;
  int exitCode = -1;
  bool notFound = false;
  bool conflict = false;
  QString ref;
  QString stdoutText;
  QString stderrText;
  QString errorMessage;
};

/**
 * @class GitNotesService
 * @brief Runs `git notes` and notes-ref sync commands asynchronously via QProcess argument arrays.
 *
 * Never calls `waitForFinished()` on the GUI thread and never invokes a shell. Every request is
 * tracked by a monotonic request ID and guarded by a cancellation generation counter.
 */
class GitNotesService final : public QObject {
  Q_OBJECT

 public:
  explicit GitNotesService(QObject* parent = nullptr);
  ~GitNotesService() override;

  /** @brief Configures per-command timeout in milliseconds (default 30000 ms). */
  void setTimeoutMs(int timeoutMs) noexcept { m_timeoutMs = timeoutMs > 0 ? timeoutMs : 30000; }
  [[nodiscard]] int timeoutMs() const noexcept { return m_timeoutMs; }

  /** @brief Overrides the `git` executable path (defaults to `"git"`). */
  void setGitExecutable(const QString& gitExe) {
    m_gitExecutable = gitExe.trimmed().isEmpty() ? QStringLiteral("git") : gitExe.trimmed();
  }
  [[nodiscard]] QString gitExecutable() const { return m_gitExecutable; }

  /** @brief Normalizes a namespace or full ref to `refs/notes/<ns>` (empty on invalid input). */
  [[nodiscard]] static QString normalizeNotesRef(const QString& ref);

  /** @brief Validates a commit hash / revision token against option injection and control chars. */
  [[nodiscard]] static bool isValidObjectToken(const QString& token);

  /** @brief Validates a Git remote name against option injection and invalid whitespace. */
  [[nodiscard]] static bool isValidRemoteName(const QString& remote);

  /** @brief Cancels all active in-flight Git processes and advances the generation guard. */
  void cancelAll();

  /** @brief Cancels a specific in-flight request by ID. */
  void cancelRequest(uint64_t requestId);

  /** @brief Returns the number of currently running async Git processes. */
  [[nodiscard]] int activeRequestCount() const noexcept { return m_activeProcesses.size(); }

  uint64_t listNotes(const QString& repoRoot,
                     const QString& ref = QStringLiteral("commits"));

  uint64_t showNote(const QString& repoRoot,
                    const QString& commitHash,
                    const QString& ref = QStringLiteral("commits"));

  uint64_t addNote(const QString& repoRoot,
                   const QString& commitHash,
                   const QString& message,
                   bool force = false,
                   const QString& ref = QStringLiteral("commits"));

  uint64_t appendNote(const QString& repoRoot,
                      const QString& commitHash,
                      const QString& message,
                      const QString& ref = QStringLiteral("commits"));

  uint64_t removeNote(const QString& repoRoot,
                      const QString& commitHash,
                      const QString& ref = QStringLiteral("commits"));

  uint64_t copyNote(const QString& repoRoot,
                    const QString& fromCommit,
                    const QString& toCommit,
                    bool force = false,
                    const QString& ref = QStringLiteral("commits"));

  uint64_t pruneNotes(const QString& repoRoot,
                      const QString& ref = QStringLiteral("commits"));

  uint64_t getRef(const QString& repoRoot,
                  const QString& ref = QStringLiteral("commits"));

  uint64_t listRefs(const QString& repoRoot);

  uint64_t fetchNotes(const QString& repoRoot,
                      const QString& remote = QStringLiteral("origin"),
                      const QString& ref = QStringLiteral("commits"));

  uint64_t pushNotes(const QString& repoRoot,
                     const QString& remote = QStringLiteral("origin"),
                     const QString& ref = QStringLiteral("commits"));

 signals:
  void notesListed(quint64 requestId, const QVector<GitNoteEntry>& entries, const GitNotesOpResult& result);
  void noteShown(quint64 requestId, const QString& commitHash, const QString& noteText, const GitNotesOpResult& result);
  void noteModified(quint64 requestId, const QString& op, const GitNotesOpResult& result);
  void refResolved(quint64 requestId, const QString& resolvedRef, const GitNotesOpResult& result);
  void refsListed(quint64 requestId, const QStringList& refs, const GitNotesOpResult& result);
  void notesSynced(quint64 requestId, const QString& op, const GitNotesOpResult& result);
  void operationFinished(quint64 requestId, const QString& op, const GitNotesOpResult& result);

 private:
  using CompletionHandler = std::function<void(GitNotesOpResult)>;

  uint64_t failAsync(const QString& op,
                     const QString& normalizedRef,
                     const QString& errorMessage,
                     CompletionHandler handler);

  uint64_t launchGit(const QString& repoRoot,
                     const QString& op,
                     const QString& normalizedRef,
                     const QStringList& args,
                     const QByteArray& stdinPayload,
                     CompletionHandler handler);

  QString m_gitExecutable = QStringLiteral("git");
  int m_timeoutMs = 30000;
  uint64_t m_generation = 1;
  uint64_t m_nextRequestId = 0;
  QHash<uint64_t, QPointer<QProcess>> m_activeProcesses;
};

}  // namespace gridlock::core::git
