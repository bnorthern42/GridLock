/**
 * @file GitPowerOpsService.hpp
 * @brief Async, non-blocking QProcess service for power-user Git operations.
 */

#pragma once

#include "GitPowerOpsTypes.hpp"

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

/**
 * @class GitPowerOpsService
 * @brief Executes bisect, worktree, reflog, stash, rerere, commit/history, and extra Git
 *        operations asynchronously via QProcess argument arrays with zero shell interpolation.
 */
class GitPowerOpsService final : public QObject {
  Q_OBJECT

 public:
  explicit GitPowerOpsService(QObject* parent = nullptr);
  ~GitPowerOpsService() override;

  void setTimeoutMs(int timeoutMs) noexcept { m_timeoutMs = timeoutMs > 0 ? timeoutMs : 30000; }
  [[nodiscard]] int timeoutMs() const noexcept { return m_timeoutMs; }

  void setGitExecutable(const QString& gitExe) {
    m_gitExecutable = gitExe.trimmed().isEmpty() ? QStringLiteral("git") : gitExe.trimmed();
  }
  [[nodiscard]] QString gitExecutable() const { return m_gitExecutable; }

  void cancelAll();
  void cancelRequest(uint64_t requestId);
  [[nodiscard]] int activeRequestCount() const noexcept { return m_activeHandles.size(); }

  // Pure parsing & validation helpers (directly unit-testable).
  [[nodiscard]] static bool isSafeRevisionToken(const QString& token);
  [[nodiscard]] static bool isSafeBranchName(const QString& branch);
  [[nodiscard]] static QVector<GitWorktreeEntry> parseWorktreePorcelain(const QString& stdoutText);
  [[nodiscard]] static QVector<GitReflogEntry> parseReflogOutput(const QString& stdoutText);
  [[nodiscard]] static QVector<GitStashEntry> parseStashListOutput(const QString& stdoutText);
  [[nodiscard]] static GitBisectState parseBisectOutput(const QString& repoRoot,
                                                        const QString& stdoutText,
                                                        const QString& currentHead);
  [[nodiscard]] static GitSignatureInfo parseSignatureOutput(const QString& stdoutText);
  [[nodiscard]] static QVector<GitSubmoduleEntry> parseSubmoduleStatusOutput(const QString& stdoutText);
  [[nodiscard]] static QString detectBlameIgnoreRevsFile(const QString& repoRoot);

  // 1. Bisect
  uint64_t bisectStart(const QString& repoRoot,
                       const QString& badRev = QString(),
                       const QString& goodRev = QString());
  uint64_t bisectGood(const QString& repoRoot, const QString& rev = QString());
  uint64_t bisectBad(const QString& repoRoot, const QString& rev = QString());
  uint64_t bisectSkip(const QString& repoRoot, const QString& rev = QString());
  uint64_t bisectReset(const QString& repoRoot, const QString& commit = QString());
  uint64_t bisectStatus(const QString& repoRoot);

  // 2. Worktrees
  uint64_t worktreeList(const QString& repoRoot);
  uint64_t worktreeAdd(const QString& repoRoot,
                       const QString& worktreePath,
                       const QString& branchOrCommit,
                       bool createBranch = false,
                       const QString& startPoint = QString());
  uint64_t worktreeRemove(const QString& repoRoot, const QString& worktreePath, bool force = false);
  uint64_t worktreeLock(const QString& repoRoot, const QString& worktreePath, const QString& reason = QString());
  uint64_t worktreeUnlock(const QString& repoRoot, const QString& worktreePath);
  uint64_t worktreePrune(const QString& repoRoot);

  // 3. Reflog
  uint64_t reflogList(const QString& repoRoot, int limit = 100, const QString& ref = QStringLiteral("HEAD"));
  uint64_t reflogCheckoutDetached(const QString& repoRoot, const QString& selector);
  uint64_t reflogCreateBranch(const QString& repoRoot, const QString& branchName, const QString& selector);

  // 4. Stash
  uint64_t stashList(const QString& repoRoot);
  uint64_t stashPush(const QString& repoRoot,
                     const QString& message = QString(),
                     bool includeUntracked = false,
                     bool keepIndex = false);
  uint64_t stashApply(const QString& repoRoot, const QString& selector = QStringLiteral("stash@{0}"));
  uint64_t stashPop(const QString& repoRoot, const QString& selector = QStringLiteral("stash@{0}"));
  uint64_t stashDrop(const QString& repoRoot, const QString& selector = QStringLiteral("stash@{0}"));
  uint64_t stashBranch(const QString& repoRoot,
                       const QString& branchName,
                       const QString& selector = QStringLiteral("stash@{0}"));
  uint64_t stashShowPatch(const QString& repoRoot, const QString& selector = QStringLiteral("stash@{0}"));

  // 5. Rerere
  uint64_t rerereStatus(const QString& repoRoot);
  uint64_t rerereDiff(const QString& repoRoot);
  uint64_t rerereGc(const QString& repoRoot);
  uint64_t rerereForget(const QString& repoRoot, const QString& pathspec);

  // 6. Commit & History Ops
  uint64_t commitAmend(const QString& repoRoot,
                       const QString& message = QString(),
                       bool noEdit = false,
                       bool noVerify = false);
  uint64_t commitFixup(const QString& repoRoot, const QString& targetCommit, bool noVerify = false);
  uint64_t rebaseAutosquash(const QString& repoRoot, const QString& upstream);
  uint64_t cherryPick(const QString& repoRoot, const QString& commit, bool noVerify = false);
  uint64_t revertCommit(const QString& repoRoot, const QString& commit, bool noVerify = false);
  uint64_t rebaseOnto(const QString& repoRoot,
                      const QString& newBase,
                      const QString& upstream,
                      const QString& branch = QString());

  // 7. Extras
  uint64_t blameWithIgnoreRevs(const QString& repoRoot,
                               const QString& filePath,
                               const QString& ignoreRevsFile = QString());
  uint64_t bundleCreate(const QString& repoRoot,
                        const QString& outputFile,
                        const QStringList& revListArgs = {QStringLiteral("--all")});
  uint64_t bundleVerify(const QString& repoRoot, const QString& bundleFile);
  uint64_t archiveExport(const QString& repoRoot,
                         const QString& treeIsh,
                         const QString& outputFile,
                         const QString& format = QString());
  uint64_t inspectCommitSignature(const QString& repoRoot, const QString& commit = QStringLiteral("HEAD"));
  uint64_t submoduleStatus(const QString& repoRoot);
  uint64_t lfsStatus(const QString& repoRoot);

 signals:
  void bisectUpdated(quint64 requestId, const GitBisectState& state, const GitOpResult& result);
  void worktreesListed(quint64 requestId, const QVector<GitWorktreeEntry>& entries, const GitOpResult& result);
  void reflogListed(quint64 requestId, const QVector<GitReflogEntry>& entries, const GitOpResult& result);
  void stashesListed(quint64 requestId, const QVector<GitStashEntry>& entries, const GitOpResult& result);
  void stashPatchReady(quint64 requestId, const QString& selector, const QString& patch, const GitOpResult& result);
  void rerereOutputReady(quint64 requestId, const QString& op, const QString& output, const GitOpResult& result);
  void signatureInspected(quint64 requestId, const GitSignatureInfo& info, const GitOpResult& result);
  void submodulesListed(quint64 requestId, const QVector<GitSubmoduleEntry>& entries, const GitOpResult& result);
  void lfsStatusReady(quint64 requestId, const GitLfsStatus& status, const GitOpResult& result);
  void operationFinished(quint64 requestId, const QString& op, const GitOpResult& result);

 private:
  using CompletionHandler = std::function<void(GitOpResult)>;

  uint64_t failAsync(const QString& op, const QString& errorMessage, CompletionHandler handler = {});
  uint64_t launchGit(const QString& repoRoot,
                     const QString& op,
                     const QStringList& args,
                     CompletionHandler handler = {},
                     const QByteArray& stdinPayload = {},
                     const QMap<QString, QString>& extraEnv = {});

  QString m_gitExecutable = QStringLiteral("git");
  int m_timeoutMs = 30000;
  uint64_t m_generation = 1;
  uint64_t m_nextRequestId = 0;
  std::unique_ptr<process::TrustedProcessRunner> m_runner;
  QHash<uint64_t, std::shared_ptr<process::ProcessHandle>> m_activeHandles;
};

}  // namespace gridlock::core::git
