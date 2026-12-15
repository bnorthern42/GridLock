/**
 * @file SnippetPackImporter.hpp
 * @brief Multi-forge and custom Git asynchronous snippet pack fetcher, validator, and atomic installer
 *        supporting GitHub, GitLab, Codeberg, Gitea/Forgejo, custom Git (HTTPS/SSH/local), Gist, and Pastebin.
 */

#pragma once

#include "SnippetRegistry.hpp"

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QVector>

#include <cstdint>
#include <memory>

namespace gridlock::core::editor {

enum class SnippetFetchStrategy : uint8_t {
  DirectRawHttp = 0,
  GitShallowClone = 1,
  GitHubGistApi = 2,
  LocalFilesystem = 3,
};

struct ResolvedSnippetSource {
  bool valid = false;
  SnippetFetchStrategy strategy = SnippetFetchStrategy::DirectRawHttp;
  QString forgeType;       ///< `"github"`, `"gitlab"`, `"codeberg"`, `"gitea"`, `"git"`, `"gist"`, `"pastebin"`, `"local"`.
  QString originalUrl;     ///< Cleaned user URL persisted as `sourceUrl` for one-click Update.
  QString fetchUrl;        ///< Normalized raw HTTP URL, clone URL, Gist API URL, or local filesystem path.
  QString fallbackGitUrl;  ///< Optional fallback Git clone URL (e.g. for Gists if API is rate-limited).
  QString inferredBranch;  ///< Branch extracted from `/tree/<branch>` or `/src/branch/<branch>`.
  QString subDirectory;    ///< Subdirectory extracted from `/tree/<branch>/<subdir>` or `/src/branch/<branch>/<subdir>`.
  QString suggestedSlug;   ///< Default slug when `[pack]` omits `slug` (e.g. from `snippets-<slug>.toml`).
  bool requiresSlugPrompt = false;  ///< True when source has no inherent slug (e.g. raw Pastebin without `[pack]`).
  QString error;
};

struct SnippetImportPreviewResult {
  bool success = false;
  ResolvedSnippetSource source;
  QString effectiveRef;
  QVector<SnippetPackDocument> packs;
  QString error;
};

class SnippetPackImporter : public QObject {
  Q_OBJECT

 public:
  explicit SnippetPackImporter(QObject* parent = nullptr);
  ~SnippetPackImporter() override;

  /// @brief Normalizes and classifies any GitHub, GitLab, Codeberg, Gitea/Forgejo, custom Git, Gist, or Pastebin URL.
  [[nodiscard]] static ResolvedSnippetSource resolveSourceUrl(const QString& rawInput,
                                                              const QString& explicitRef = QString());

  /// @brief Validates a raw TOML string as an installable snippet pack (requires >= 1 valid `[[snippet]]`).
  [[nodiscard]] static bool validatePackToml(const QString& tomlText,
                                             const ResolvedSnippetSource& src,
                                             const QString& effectiveRef,
                                             SnippetPackDocument* outDoc,
                                             QString* errorOut = nullptr);

  /// @brief Scans a cloned or local directory for `snippets-*.toml` and `snippets.toml` packs.
  [[nodiscard]] static QVector<SnippetPackDocument> scanDirectoryForPacks(
      const QString& rootDir,
      const QString& subDirectory,
      const ResolvedSnippetSource& src,
      const QString& effectiveRef,
      QStringList* warningsOut = nullptr);

  /// @brief Atomically installs `doc` into `~/.config/gridlock/snippets.d/snippets-<slug>.toml` (or workspace `.gridlock/snippets.d/`).
  static bool installPackAtomically(SnippetPackDocument doc,
                                    bool workspaceScope,
                                    const QString& slugOverride = QString(),
                                    const QString& workspaceRootOverride = QString(),
                                    QString* installedPathOut = nullptr,
                                    QString* errorOut = nullptr);

  /// @brief Merges `doc.snippets` by `(language, prefix)` into global or workspace `snippets.toml`.
  static bool mergePackIntoSnippetsToml(const SnippetPackDocument& doc,
                                        bool workspaceScope,
                                        const QString& workspaceRootOverride = QString(),
                                        QString* targetPathOut = nullptr,
                                        QString* errorOut = nullptr);

  /// @brief Removes an installed `snippets-*.toml` pack from disk.
  static bool removeInstalledPack(const QString& packFilePath, QString* errorOut = nullptr);

  [[nodiscard]] bool isRunning() const noexcept { return m_running; }

  /// @brief Begins an asynchronous Fetch & Preview operation (HTTP, Gist API, `git clone --depth 1`, or local scan).
  bool startFetchPreview(const QString& rawUrl, const QString& gitRef = QString());

  /// @brief Cancels any active HTTP or `git clone` fetch operation.
  void cancel();

 signals:
  void statusMessage(const QString& message);
  void previewReady(const gridlock::core::editor::SnippetImportPreviewResult& result);

 private:
  void startHttpFetch(const ResolvedSnippetSource& src, const QString& ref);
  void startGistFetch(const ResolvedSnippetSource& src, const QString& ref);
  void startGitShallowClone(const ResolvedSnippetSource& src,
                            const QString& cloneUrl,
                            const QString& ref);
  void finishWithResult(SnippetImportPreviewResult result);

  QNetworkAccessManager* m_nam = nullptr;
  QPointer<QNetworkReply> m_activeReply;
  QProcess* m_gitProcess = nullptr;
  std::unique_ptr<QTemporaryDir> m_tempDir;
  bool m_running = false;
};

}  // namespace gridlock::core::editor

Q_DECLARE_METATYPE(gridlock::core::editor::SnippetImportPreviewResult)
