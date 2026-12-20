/**
 * @file GitAdminService.hpp
 * @brief Async QProcess service for Git repository administration, maintenance,
 *        replace refs, commit-graph, and sparse-checkout workflows.
 */

#pragma once

#include <QHash>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <functional>

class QProcess;

namespace gridlock::core::git {

/** @brief Result envelope emitted by every async GitAdminService request. */
struct GitAdminOpResult {
  uint64_t requestId = 0;
  bool ok = false;
  int exitCode = -1;
  QString op;
  QString stdoutText;
  QString stderrText;
  QString errorMessage;
};

/**
 * @class GitAdminService
 * @brief Non-blocking argument-array QProcess service covering clean, gc, repack, prune, fsck,
 *        count-objects, maintenance, commit-graph, replace refs, sparse-checkout, and filter-branch notice.
 */
class GitAdminService final : public QObject {
  Q_OBJECT

 public:
  explicit GitAdminService(QObject* parent = nullptr);
  ~GitAdminService() override;

  void setTimeoutMs(int timeoutMs) noexcept { m_timeoutMs = timeoutMs > 0 ? timeoutMs : 120000; }
  [[nodiscard]] int timeoutMs() const noexcept { return m_timeoutMs; }

  void setGitExecutable(const QString& gitExe) {
    m_gitExecutable = gitExe.trimmed().isEmpty() ? QStringLiteral("git") : gitExe.trimmed();
  }
  [[nodiscard]] QString gitExecutable() const { return m_gitExecutable; }

  void cancelAll();
  void cancelRequest(uint64_t requestId);
  [[nodiscard]] int activeRequestCount() const noexcept { return m_activeProcesses.size(); }

  // Pure validators & parsers (directly unit-testable).
  [[nodiscard]] static bool isSafeObjectSpec(const QString& spec);
  [[nodiscard]] static bool isAllowedMaintenanceTask(const QString& task);
  [[nodiscard]] static QStringList parseCleanPreviewPaths(const QString& stdoutText);
  [[nodiscard]] static QMap<QString, QString> parseCountObjectsOutput(const QString& stdoutText);
  [[nodiscard]] static QStringList parseLineList(const QString& stdoutText);

  // 1. Clean (preview & confirmed delete)
  uint64_t previewClean(const QString& repoRoot,
                        bool includeDirs = true,
                        bool includeIgnored = false);
  uint64_t runClean(const QString& repoRoot,
                    bool includeDirs = true,
                    bool includeIgnored = false);

  // 2. GC, Repack & Prune
  uint64_t runGc(const QString& repoRoot, bool aggressive = false);
  uint64_t runRepack(const QString& repoRoot, bool all = true, bool removeRedundant = true);
  uint64_t runPrune(const QString& repoRoot, bool dryRun = true);

  // 3. Fsck & Count-Objects
  uint64_t runFsck(const QString& repoRoot, bool full = true, bool dangling = true);
  uint64_t countObjects(const QString& repoRoot);

  // 4. Maintenance
  uint64_t maintenanceRun(const QString& repoRoot, const QString& task = QString());
  uint64_t maintenanceRegister(const QString& repoRoot);

  // 5. Commit-Graph
  uint64_t commitGraphWrite(const QString& repoRoot, bool reachable = true);
  uint64_t commitGraphVerify(const QString& repoRoot);

  // 6. Replace Refs
  uint64_t listReplaceRefs(const QString& repoRoot);
  uint64_t createReplace(const QString& repoRoot,
                         const QString& object,
                         const QString& replacement,
                         bool force = false);
  uint64_t deleteReplace(const QString& repoRoot, const QString& object);

  // 7. Sparse-Checkout
  uint64_t sparseCheckoutInit(const QString& repoRoot, bool cone = true);
  uint64_t sparseCheckoutSet(const QString& repoRoot,
                             const QStringList& patterns,
                             bool cone = true);
  uint64_t sparseCheckoutAdd(const QString& repoRoot, const QStringList& patterns);
  uint64_t sparseCheckoutDisable(const QString& repoRoot);
  uint64_t sparseCheckoutList(const QString& repoRoot);

  // 8. Read-only filter-branch deprecation / filter-repo advisory
  uint64_t filterBranchAdvisory(const QString& repoRoot);

 signals:
  void cleanPreviewReady(quint64 requestId,
                         const QStringList& candidatePaths,
                         const GitAdminOpResult& result);
  void objectStatsReady(quint64 requestId,
                        const QMap<QString, QString>& stats,
                        const GitAdminOpResult& result);
  void replaceRefsListed(quint64 requestId,
                         const QStringList& refs,
                         const GitAdminOpResult& result);
  void sparseCheckoutListed(quint64 requestId,
                            const QStringList& patterns,
                            const GitAdminOpResult& result);
  void filterBranchAdvisoryReady(quint64 requestId,
                                 bool filterRepoInstalled,
                                 const QString& advisoryText,
                                 const GitAdminOpResult& result);
  void operationFinished(quint64 requestId, const QString& op, const GitAdminOpResult& result);

 private:
  using CompletionHandler = std::function<void(GitAdminOpResult&)>;

  uint64_t failAsync(const QString& op,
                     const QString& errorMessage,
                     CompletionHandler handler = {});
  uint64_t launchGit(const QString& repoRoot,
                     const QString& op,
                     const QStringList& args,
                     CompletionHandler handler = {});

  QString m_gitExecutable = QStringLiteral("git");
  int m_timeoutMs = 120000;
  uint64_t m_generation = 1;
  uint64_t m_nextRequestId = 0;
  QHash<uint64_t, QPointer<QProcess>> m_activeProcesses;
};

}  // namespace gridlock::core::git
