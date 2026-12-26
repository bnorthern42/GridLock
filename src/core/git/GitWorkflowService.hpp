/**
 * @file GitWorkflowService.hpp
 * @brief Async QProcess service for Git snapshotting, branching, merging, tagging, remoting, and inspection.
 */

#pragma once

#include <QHash>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVector>

#include "../process/ProcessTypes.hpp"
#include "../process/TrustedProcessRunner.hpp"

#include <cstdint>
#include <functional>
#include <memory>

class QProcess;

namespace gridlock::core::git {

enum class GitResetMode { Soft, Mixed, Hard };
enum class GitMergeMode { Default, FastForwardOnly, NoFastForward, Squash };

/** @brief Result envelope emitted by every async GitWorkflowService request. */
struct GitWorkflowOpResult {
  uint64_t requestId = 0;
  bool ok = false;
  int exitCode = -1;
  QString op;
  QString stdoutText;
  QString stderrText;
  QString errorMessage;
};

/** @brief Parsed branch entry from `git for-each-ref`. */
struct GitBranchEntry {
  QString name;
  QString shortHash;
  QString upstream;
  QString subject;
  bool current = false;
  bool isRemote = false;
};

/** @brief Parsed tag entry from `git tag -l`. */
struct GitTagEntry {
  QString name;
  QString shortHash;
  QString subject;
  QString dateIso;
};

/** @brief Parsed remote entry from `git remote -v`. */
struct GitRemoteEntry {
  QString name;
  QString fetchUrl;
  QString pushUrl;
};

/** @brief Parsed contributor count entry from `git shortlog -sn`. */
struct GitShortlogEntry {
  int commitCount = 0;
  QString author;
};

/** @brief Parsed search hit from `git grep -n`. */
struct GitGrepMatch {
  QString file;
  int line = 0;
  QString text;
};

/**
 * @class GitWorkflowService
 * @brief Async, argument-array QProcess service covering add/rm/mv/restore/reset,
 *        branch/switch/merge/mergetool, tag/remote/fetch/pull/push, and shortlog/describe/range-diff/grep.
 */
class GitWorkflowService final : public QObject {
  Q_OBJECT

 public:
  explicit GitWorkflowService(QObject* parent = nullptr);
  ~GitWorkflowService() override;

  void setTimeoutMs(int timeoutMs) noexcept { m_timeoutMs = timeoutMs > 0 ? timeoutMs : 60000; }
  [[nodiscard]] int timeoutMs() const noexcept { return m_timeoutMs; }

  void setGitExecutable(const QString& gitExe) {
    m_gitExecutable = gitExe.trimmed().isEmpty() ? QStringLiteral("git") : gitExe.trimmed();
  }
  [[nodiscard]] QString gitExecutable() const { return m_gitExecutable; }

  void cancelAll();
  void cancelRequest(uint64_t requestId);
  [[nodiscard]] int activeRequestCount() const noexcept { return m_activeHandles.size(); }

  // Pure validators & parsers (directly unit-testable).
  [[nodiscard]] static bool isSafeRefName(const QString& ref);
  [[nodiscard]] static bool isSafeRemoteName(const QString& name);
  [[nodiscard]] static QVector<GitBranchEntry> parseBranchOutput(const QString& stdoutText);
  [[nodiscard]] static QVector<GitTagEntry> parseTagOutput(const QString& stdoutText);
  [[nodiscard]] static QVector<GitRemoteEntry> parseRemoteOutput(const QString& stdoutText);
  [[nodiscard]] static QVector<GitShortlogEntry> parseShortlogOutput(const QString& stdoutText);
  [[nodiscard]] static QVector<GitGrepMatch> parseGrepOutput(const QString& stdoutText);

  // 1. Snapshotting
  uint64_t stagePaths(const QString& repoRoot, const QStringList& paths);
  uint64_t removePaths(const QString& repoRoot,
                       const QStringList& paths,
                       bool cachedOnly = false,
                       bool force = false);
  uint64_t movePath(const QString& repoRoot,
                    const QString& sourcePath,
                    const QString& destPath,
                    bool force = false);
  uint64_t restorePaths(const QString& repoRoot,
                        const QStringList& paths,
                        bool staged = false,
                        bool worktree = true,
                        const QString& sourceRef = QString());
  uint64_t resetToRef(const QString& repoRoot,
                      const QString& targetRef,
                      GitResetMode mode = GitResetMode::Mixed);

  // 2. Branching & Merging
  uint64_t listBranches(const QString& repoRoot, bool includeRemotes = true);
  uint64_t createBranch(const QString& repoRoot,
                        const QString& branchName,
                        const QString& startPoint = QString());
  uint64_t renameBranch(const QString& repoRoot,
                        const QString& oldName,
                        const QString& newName);
  uint64_t deleteBranch(const QString& repoRoot,
                        const QString& branchName,
                        bool force = false);
  uint64_t setBranchUpstream(const QString& repoRoot,
                             const QString& branchName,
                             const QString& upstream);
  uint64_t switchBranch(const QString& repoRoot,
                        const QString& target,
                        bool createNew = false,
                        bool detach = false,
                        const QString& startPoint = QString());
  uint64_t mergeRef(const QString& repoRoot,
                    const QString& targetRef,
                    GitMergeMode mode = GitMergeMode::Default);
  uint64_t mergeAbort(const QString& repoRoot);
  uint64_t mergeContinue(const QString& repoRoot);
  bool launchMergetool(const QString& repoRoot, const QString& tool = QString());

  // 3. Tags & Remotes
  uint64_t listTags(const QString& repoRoot);
  uint64_t createTag(const QString& repoRoot,
                     const QString& tagName,
                     const QString& targetRef = QString(),
                     bool annotated = false,
                     const QString& message = QString(),
                     bool signedTag = false);
  uint64_t deleteTag(const QString& repoRoot, const QString& tagName);
  uint64_t pushTag(const QString& repoRoot, const QString& remote, const QString& tagName);

  uint64_t listRemotes(const QString& repoRoot);
  uint64_t addRemote(const QString& repoRoot, const QString& name, const QString& url);
  uint64_t removeRemote(const QString& repoRoot, const QString& name);
  uint64_t renameRemote(const QString& repoRoot, const QString& oldName, const QString& newName);
  uint64_t setRemoteUrl(const QString& repoRoot, const QString& name, const QString& url);
  uint64_t pruneRemote(const QString& repoRoot, const QString& name);

  uint64_t fetchRemote(const QString& repoRoot,
                       const QString& remote = QString(),
                       bool all = false,
                       bool prune = false,
                       bool tags = false);
  uint64_t pullRemote(const QString& repoRoot,
                      const QString& remote = QString(),
                      const QString& branch = QString(),
                      bool ffOnly = false,
                      bool rebase = false);
  uint64_t pushRemote(const QString& repoRoot,
                      const QString& remote = QString(),
                      const QString& branch = QString(),
                      bool setUpstream = false,
                      bool forceWithLease = false,
                      bool tags = false,
                      bool deleteRemoteBranch = false);

  // 4. Inspection
  uint64_t shortlogSummary(const QString& repoRoot, const QString& ref = QStringLiteral("HEAD"));
  uint64_t describeRef(const QString& repoRoot, const QString& ref = QStringLiteral("HEAD"));
  uint64_t rangeDiff(const QString& repoRoot, const QString& rangeA, const QString& rangeB);
  uint64_t grepSearch(const QString& repoRoot,
                      const QString& pattern,
                      const QString& ref = QString(),
                      bool ignoreCase = false);

 signals:
  void branchesListed(quint64 requestId,
                      const QVector<GitBranchEntry>& branches,
                      const GitWorkflowOpResult& result);
  void tagsListed(quint64 requestId,
                  const QVector<GitTagEntry>& tags,
                  const GitWorkflowOpResult& result);
  void remotesListed(quint64 requestId,
                     const QVector<GitRemoteEntry>& remotes,
                     const GitWorkflowOpResult& result);
  void shortlogReady(quint64 requestId,
                     const QVector<GitShortlogEntry>& entries,
                     const GitWorkflowOpResult& result);
  void describeReady(quint64 requestId, const QString& description, const GitWorkflowOpResult& result);
  void rangeDiffReady(quint64 requestId, const QString& diffText, const GitWorkflowOpResult& result);
  void grepResultsReady(quint64 requestId,
                        const QVector<GitGrepMatch>& matches,
                        const GitWorkflowOpResult& result);
  void operationFinished(quint64 requestId, const QString& op, const GitWorkflowOpResult& result);

 private:
  using CompletionHandler = std::function<void(GitWorkflowOpResult&)>;

  uint64_t failAsync(const QString& op, const QString& errorMessage, CompletionHandler handler = {});
  uint64_t launchGit(const QString& repoRoot,
                     const QString& op,
                     const QStringList& args,
                     CompletionHandler handler = {},
                     const QMap<QString, QString>& extraEnv = {});

  QString m_gitExecutable = QStringLiteral("git");
  int m_timeoutMs = 60000;
  uint64_t m_generation = 1;
  uint64_t m_nextRequestId = 0;
  std::unique_ptr<process::TrustedProcessRunner> m_runner;
  QHash<uint64_t, std::shared_ptr<process::ProcessHandle>> m_activeHandles;
};

}  // namespace gridlock::core::git
