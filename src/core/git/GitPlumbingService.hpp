/**
 * @file GitPlumbingService.hpp
 * @brief Async argument-array QProcess service for Git plumbing inspection and dynamic command catalog.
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

enum class GitCatFileMode { Type, Size, PrettyPrint };

/** @brief Result envelope emitted by every async GitPlumbingService request. */
struct GitPlumbingResult {
  uint64_t requestId = 0;
  bool ok = false;
  int exitCode = -1;
  QString op;
  QStringList args;
  QString stdoutText;
  QString stderrText;
  QString errorMessage;
};

/** @brief Catalog entry returned by dynamic `git --list-cmds` discovery. */
struct GitCommandCatalogEntry {
  QString name;
  QString description;
};

/**
 * @class GitPlumbingService
 * @brief Safe, zero-shell QProcess service providing typed Git plumbing helpers,
 *        dynamic command discovery (`git --list-cmds=main,others,plumbing`),
 *        and an argument-array custom Git command runner.
 */
class GitPlumbingService final : public QObject {
  Q_OBJECT

 public:
  explicit GitPlumbingService(QObject* parent = nullptr);
  ~GitPlumbingService() override;

  void setTimeoutMs(int timeoutMs) noexcept { m_timeoutMs = timeoutMs > 0 ? timeoutMs : 60000; }
  [[nodiscard]] int timeoutMs() const noexcept { return m_timeoutMs; }

  void setGitExecutable(const QString& gitExe) {
    const QString next = gitExe.trimmed().isEmpty() ? QStringLiteral("git") : gitExe.trimmed();
    if (next != m_gitExecutable) {
      m_gitExecutable = next;
      m_cachedCommands.clear();
    }
  }
  [[nodiscard]] QString gitExecutable() const { return m_gitExecutable; }

  void cancelAll();
  void cancelRequest(uint64_t requestId);
  [[nodiscard]] int activeRequestCount() const noexcept { return m_activeProcesses.size(); }

  // Pure validators, tokenizer & parsers (directly unit-testable).
  [[nodiscard]] static bool isSafeRefOrObject(const QString& rev);
  [[nodiscard]] static bool isSafeCommandName(const QString& cmd);
  [[nodiscard]] static QStringList tokenizeArguments(const QString& commandLine,
                                                     QString* errorOut = nullptr);
  [[nodiscard]] static QVector<GitCommandCatalogEntry> parseCommandList(const QString& stdoutText);
  [[nodiscard]] static QString commandDescription(const QString& commandName);

  // 1. Dynamic command discovery (`git --list-cmds=builtins,main,others`)
  uint64_t discoverCommands(const QString& repoRoot = QString(), bool forceRefresh = false);

  // 2. Typed plumbing helpers
  uint64_t catFile(const QString& repoRoot, const QString& rev, bool prettyPrint = true);
  uint64_t catFile(const QString& repoRoot, const QString& rev, GitCatFileMode mode);
  uint64_t checkIgnore(const QString& repoRoot, const QStringList& paths);
  uint64_t checkAttr(const QString& repoRoot, const QString& attr, const QStringList& paths);
  uint64_t forEachRef(const QString& repoRoot, const QString& format = QString());
  uint64_t lsFiles(const QString& repoRoot, const QStringList& flags = {});
  uint64_t lsTree(const QString& repoRoot,
                  const QString& rev = QStringLiteral("HEAD"),
                  bool recursive = false);
  uint64_t revParse(const QString& repoRoot, const QString& rev = QStringLiteral("HEAD"));
  uint64_t revList(const QString& repoRoot, const QStringList& args);
  uint64_t showRef(const QString& repoRoot);
  uint64_t symbolicRef(const QString& repoRoot, const QString& name = QStringLiteral("HEAD"));
  uint64_t verifyCommit(const QString& repoRoot, const QString& rev = QStringLiteral("HEAD"));
  uint64_t verifyTag(const QString& repoRoot, const QString& tag);

  // 3. Safe custom command runner & help lookup (zero shell)
  uint64_t runCommandArgs(const QString& repoRoot, const QStringList& args);
  uint64_t runCommandLine(const QString& repoRoot, const QString& commandLine);
  uint64_t fetchCommandHelp(const QString& repoRoot, const QString& commandName);

 signals:
  void commandsDiscovered(quint64 requestId,
                          const QVector<GitCommandCatalogEntry>& commands,
                          const GitPlumbingResult& result);
  void operationFinished(quint64 requestId, const QString& op, const GitPlumbingResult& result);

 private:
  using CompletionHandler = std::function<void(GitPlumbingResult&)>;

  uint64_t failAsync(const QString& op,
                     const QString& errorMessage,
                     CompletionHandler handler = {});
  uint64_t launchGit(const QString& repoRoot,
                     const QString& op,
                     const QStringList& args,
                     CompletionHandler handler = {});

  QString m_gitExecutable = QStringLiteral("git");
  int m_timeoutMs = 60000;
  uint64_t m_generation = 1;
  uint64_t m_nextRequestId = 0;
  QVector<GitCommandCatalogEntry> m_cachedCommands;
  QHash<uint64_t, QPointer<QProcess>> m_activeProcesses;
};

}  // namespace gridlock::core::git
