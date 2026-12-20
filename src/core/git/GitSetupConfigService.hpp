/**
 * @file GitSetupConfigService.hpp
 * @brief Async QProcess service for Git init, clone, config, aliases, credentials, help, and diagnostics.
 */

#pragma once

#include <QHash>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <functional>

class QProcess;

namespace gridlock::core::git {

/** @brief Git configuration file scope for `git config`. */
enum class GitConfigScope {
  Local,
  Global,
  System,
  All,
};

/** @brief Single parsed configuration entry from `git config --show-origin -z --list`. */
struct GitConfigEntry {
  QString origin;
  QString key;
  QString value;
};

/** @brief Parsed `alias.<name>` entry. */
struct GitAliasEntry {
  QString name;
  QString command;
  QString origin;
};

/** @brief Parsed `credential.*` helper entry. */
struct GitCredentialHelperEntry {
  QString origin;
  QString key;
  QString helper;
};

/** @brief Result envelope emitted by every async GitSetupConfigService request. */
struct GitSetupOpResult {
  uint64_t requestId = 0;
  bool ok = false;
  int exitCode = -1;
  QString op;
  QString stdoutText;
  QString stderrText;
  QString errorMessage;
  QString artifactPath;
};

/**
 * @class GitSetupConfigService
 * @brief Non-blocking async QProcess runner for Git setup, repository creation/cloning,
 *        config and alias CRUD, credential helper inspection, help text, and bugreport/diagnose.
 */
class GitSetupConfigService final : public QObject {
  Q_OBJECT

 public:
  explicit GitSetupConfigService(QObject* parent = nullptr);
  ~GitSetupConfigService() override;

  void setTimeoutMs(int timeoutMs) noexcept { m_timeoutMs = timeoutMs > 0 ? timeoutMs : 60000; }
  [[nodiscard]] int timeoutMs() const noexcept { return m_timeoutMs; }

  void setGitExecutable(const QString& gitExe) {
    m_gitExecutable = gitExe.trimmed().isEmpty() ? QStringLiteral("git") : gitExe.trimmed();
  }
  [[nodiscard]] QString gitExecutable() const { return m_gitExecutable; }

  void cancelAll();
  void cancelRequest(uint64_t requestId);
  [[nodiscard]] int activeRequestCount() const noexcept { return m_activeProcesses.size(); }

  // Pure validation & parsing helpers (directly unit-testable).
  [[nodiscard]] static bool isSafeConfigKey(const QString& key);
  [[nodiscard]] static bool isSafeAliasName(const QString& name);
  [[nodiscard]] static bool isSafeBranchName(const QString& branch);
  [[nodiscard]] static bool isSafeHelpTopic(const QString& topic);
  [[nodiscard]] static QVector<GitConfigEntry> parseNullDelimitedConfigOutput(const QByteArray& rawStdout);
  [[nodiscard]] static QVector<GitAliasEntry> extractAliases(const QVector<GitConfigEntry>& entries);
  [[nodiscard]] static QVector<GitCredentialHelperEntry> extractCredentialHelpers(
      const QVector<GitConfigEntry>& entries);

  // 1. Repository creation & cloning
  uint64_t initRepo(const QString& path,
                    bool bare = false,
                    const QString& initialBranch = QString());
  uint64_t cloneRepo(const QString& url,
                     const QString& destPath,
                     const QString& branch = QString(),
                     int depth = 0,
                     bool recursive = false);

  // 2. Configuration CRUD (--local, --global, --system, or combined)
  uint64_t listConfig(const QString& repoRoot, GitConfigScope scope = GitConfigScope::All);
  uint64_t getConfig(const QString& repoRoot,
                     const QString& key,
                     GitConfigScope scope = GitConfigScope::Local);
  uint64_t setConfig(const QString& repoRoot,
                     const QString& key,
                     const QString& value,
                     GitConfigScope scope = GitConfigScope::Local);
  uint64_t unsetConfig(const QString& repoRoot,
                       const QString& key,
                       GitConfigScope scope = GitConfigScope::Local);

  // 3. Aliases
  uint64_t listAliases(const QString& repoRoot);
  uint64_t setAlias(const QString& repoRoot,
                    const QString& name,
                    const QString& cmd,
                    GitConfigScope scope = GitConfigScope::Local);
  uint64_t unsetAlias(const QString& repoRoot,
                      const QString& name,
                      GitConfigScope scope = GitConfigScope::Local);

  // 4. Credentials, bugreport/diagnose, and help
  uint64_t listCredentialHelpers(const QString& repoRoot);
  uint64_t generateBugReport(const QString& repoRoot,
                             const QString& outDir,
                             bool includeDiagnose = false);
  uint64_t showHelp(const QString& topic);

 signals:
  void cloneProgress(quint64 requestId, const QString& progressLine);
  void configListed(quint64 requestId,
                    const QVector<GitConfigEntry>& entries,
                    const GitSetupOpResult& result);
  void configValueReady(quint64 requestId,
                        const QString& key,
                        const QString& value,
                        const GitSetupOpResult& result);
  void aliasesListed(quint64 requestId,
                     const QVector<GitAliasEntry>& aliases,
                     const GitSetupOpResult& result);
  void credentialHelpersListed(quint64 requestId,
                               const QVector<GitCredentialHelperEntry>& helpers,
                               const GitSetupOpResult& result);
  void helpTextReady(quint64 requestId,
                     const QString& topic,
                     const QString& helpText,
                     const GitSetupOpResult& result);
  void operationFinished(quint64 requestId, const QString& op, const GitSetupOpResult& result);

 private:
  using CompletionHandler = std::function<void(GitSetupOpResult&, const QByteArray&)>;

  uint64_t failAsync(const QString& op, const QString& errorMessage, CompletionHandler handler = {});
  uint64_t launchGit(const QString& workDir,
                     const QString& op,
                     const QStringList& args,
                     CompletionHandler handler = {},
                     bool streamStderrProgress = false,
                     const QMap<QString, QString>& extraEnv = {});

  QString m_gitExecutable = QStringLiteral("git");
  int m_timeoutMs = 60000;
  uint64_t m_generation = 1;
  uint64_t m_nextRequestId = 0;
  QHash<uint64_t, QPointer<QProcess>> m_activeProcesses;
};

}  // namespace gridlock::core::git
