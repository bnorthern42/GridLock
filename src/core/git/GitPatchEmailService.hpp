/**
 * @file GitPatchEmailService.hpp
 * @brief Async QProcess service for Git patch and email-series workflows
 *        (apply, format-patch, am, request-pull, send-email, imap-send).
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

/** @brief Result envelope emitted by every async GitPatchEmailService request. */
struct GitPatchEmailResult {
  uint64_t requestId = 0;
  bool ok = false;
  int exitCode = -1;
  QString op;
  QString stdoutText;
  QString stderrText;
  QString errorMessage;
  bool helperMissing = false;
};

/**
 * @class GitPatchEmailService
 * @brief Non-blocking argument-array QProcess service for Git patching and mailing-list series.
 */
class GitPatchEmailService final : public QObject {
  Q_OBJECT

 public:
  explicit GitPatchEmailService(QObject* parent = nullptr);
  ~GitPatchEmailService() override;

  void setTimeoutMs(int timeoutMs) noexcept { m_timeoutMs = timeoutMs > 0 ? timeoutMs : 60000; }
  [[nodiscard]] int timeoutMs() const noexcept { return m_timeoutMs; }

  void setGitExecutable(const QString& gitExe) {
    m_gitExecutable = gitExe.trimmed().isEmpty() ? QStringLiteral("git") : gitExe.trimmed();
  }
  [[nodiscard]] QString gitExecutable() const { return m_gitExecutable; }

  void cancelAll();
  void cancelRequest(uint64_t requestId);
  [[nodiscard]] int activeRequestCount() const noexcept { return m_activeProcesses.size(); }

  // Pure validators & parsers (directly unit-testable).
  [[nodiscard]] static bool isSafeRefSpec(const QString& ref);
  [[nodiscard]] static bool isSafeFormatRange(const QString& range);
  [[nodiscard]] static bool isSafeEmailAddress(const QString& addr);
  [[nodiscard]] static bool isSafeSubjectPrefix(const QString& prefix);
  [[nodiscard]] static bool isSafeUrl(const QString& url);
  [[nodiscard]] static QStringList parseGeneratedPatchList(const QString& stdoutText);
  [[nodiscard]] static bool isMissingHelperStderr(const QString& stderrText);
  [[nodiscard]] static bool isAmInProgress(const QString& repoRoot);

  // 1. Patch application (`git apply`)
  uint64_t applyPatch(const QString& repoRoot,
                      const QString& patchPath,
                      bool checkOnly = true,
                      bool cached = false,
                      bool reverse = false,
                      bool threeWay = false);

  // 2. Patch series generation (`git format-patch`)
  uint64_t formatPatch(const QString& repoRoot,
                       const QString& range,
                       const QString& outDir,
                       bool coverLetter = false,
                       int rerollCount = 0,
                       const QString& subjectPrefix = QString());

  // 3. Mailbox application (`git am`)
  uint64_t applyMailbox(const QString& repoRoot,
                        const QStringList& patchPaths,
                        bool threeWay = true,
                        bool signOff = false);
  uint64_t amContinue(const QString& repoRoot);
  uint64_t amSkip(const QString& repoRoot);
  uint64_t amAbort(const QString& repoRoot);

  // 4. Pull request summary (`git request-pull`)
  uint64_t requestPull(const QString& repoRoot,
                       const QString& startRef,
                       const QString& url,
                       const QString& endRef = QStringLiteral("HEAD"));

  // 5. Email dispatch (`git send-email`, defaults to dryRun = true)
  uint64_t checkSendEmailAvailability(const QString& repoRoot = QString());
  uint64_t sendEmail(const QString& repoRoot,
                     const QStringList& patchPaths,
                     const QStringList& to,
                     const QStringList& cc = {},
                     bool dryRun = true,
                     bool smtpConfigCheck = true);

  // 6. IMAP draft check & dry-run preview (`git imap-send`)
  uint64_t imapSendCheck(const QString& repoRoot = QString());
  uint64_t imapSendDryRun(const QString& repoRoot,
                          const QString& mboxPath,
                          const QString& folder = QString());

 signals:
  void patchFormatted(quint64 requestId,
                      const QStringList& generatedFiles,
                      const GitPatchEmailResult& result);
  void pullRequestReady(quint64 requestId,
                        const QString& summaryText,
                        const GitPatchEmailResult& result);
  void sendEmailAvailabilityReady(quint64 requestId,
                                  bool available,
                                  bool smtpConfigured,
                                  const QString& detail,
                                  const GitPatchEmailResult& result);
  void imapSendAvailabilityReady(quint64 requestId,
                                 bool available,
                                 const QString& detail,
                                 const GitPatchEmailResult& result);
  void operationFinished(quint64 requestId, const QString& op, const GitPatchEmailResult& result);

 private:
  using CompletionHandler = std::function<void(GitPatchEmailResult&)>;

  uint64_t failAsync(const QString& op,
                     const QString& errorMessage,
                     bool helperMissing = false,
                     CompletionHandler handler = {});
  uint64_t launchGit(const QString& repoRoot,
                     const QString& op,
                     const QStringList& args,
                     CompletionHandler handler = {},
                     const QMap<QString, QString>& extraEnv = {},
                     bool closeStdin = true);

  QString m_gitExecutable = QStringLiteral("git");
  int m_timeoutMs = 60000;
  uint64_t m_generation = 1;
  uint64_t m_nextRequestId = 0;
  QHash<uint64_t, QPointer<QProcess>> m_activeProcesses;
};

}  // namespace gridlock::core::git
