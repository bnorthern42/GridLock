/**
 * @file SnippetPackImporter.hpp
 * @brief Multi-forge and custom Git asynchronous snippet pack fetcher, multi-pack repository/Gist
 *        discoverer, validator, and atomic batch installer supporting GitHub, GitLab, Codeberg,
 *        Gitea/Forgejo, custom Git (HTTPS/SSH/local), Gist, and Pastebin.
 */

#pragma once

#include "SnippetRegistry.hpp"
#include "../process/ProcessTypes.hpp"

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
  QString repoApiTreeUrl;  ///< Optional forge recursive tree API URL template (`{branch}` placeholder).
  QString repoDefaultBranchApiUrl;  ///< Optional forge repo metadata API URL to resolve default branch.
  QString rawUrlTemplate;  ///< Optional raw file URL template (`{branch}` and `{path}` placeholders).
  QString inferredBranch;  ///< Branch extracted from `/tree/<branch>` or `/src/branch/<branch>`.
  QString subDirectory;    ///< Subdirectory extracted from `/tree/<branch>/<subdir>` or `/src/branch/<branch>/<subdir>`.
  QString suggestedSlug;   ///< Default slug when `[pack]` omits `slug` (e.g. from `snippets-<slug>.toml`).
  bool requiresSlugPrompt = false;  ///< True when source has no inherent slug (e.g. raw Pastebin without `[pack]`).
  QString error;
};

struct DiscoveredSnippetPack {
  QString relativePath;    ///< Relative path in repo/Gist (e.g. `"snippets-mpi_cpp.toml"` or `"asm/snippets-avx2.toml"`).
  QString slug;            ///< Deduplicated pack slug derived from `snippets-<slug>.toml` or `[pack].slug`.
  QString rawUrl;          ///< Direct raw HTTP URL or local file path for this pack.
  QString sourceRepoUrl;   ///< Repository, Gist, or source URL persisted for future Update.
  QString branch;          ///< Effective branch / git ref.
  QString forgeType;       ///< Forge identifier (`"github"`, `"gitlab"`, `"codeberg"`, `"gitea"`, `"git"`, `"gist"`, `"pastebin"`, `"local"`).
  SnippetPackDocument document;  ///< Parsed `[pack]` metadata and `QVector<SnippetTemplate>` entries.
  bool valid = false;
  QString errorMessage;
  bool alreadyInstalled = false;
  QString installedVersion;
  QString installedFilePath;
  bool selected = true;    ///< UI selection checkbox state (true by default for valid packs, false for invalid).
};

struct BatchInstallResult {
  int installedCount = 0;
  int failedCount = 0;
  QStringList installedPaths;
  QStringList errors;
};

struct SnippetImportPreviewResult {
  bool success = false;
  ResolvedSnippetSource source;
  QString effectiveRef;
  QVector<SnippetPackDocument> packs;             ///< Valid parsed pack documents (for compatibility).
  QVector<DiscoveredSnippetPack> discoveredPacks;  ///< Full list of discovered packs (valid and invalid).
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

  /// @brief Filters candidate relative paths from a repo tree, preferring `snippets-*.toml` and falling back to `snippets.toml`.
  [[nodiscard]] static QStringList filterCandidatePackPaths(const QStringList& allPaths,
                                                            const QString& subDirectory = QString());

  /// @brief Extracts matching snippet pack paths from GitHub/Gitea/GitLab recursive tree API JSON.
  [[nodiscard]] static QStringList parseForgeTreeApiJson(const QByteArray& jsonPayload,
                                                         const QString& forgeType,
                                                         const QString& subDirectory = QString());

  /// @brief Disambiguates duplicate slugs across discovered packs (using parent directory or numeric suffix).
  static void disambiguatePackSlugs(QVector<DiscoveredSnippetPack>& packs);

  /// @brief Annotates `alreadyInstalled`, `installedVersion`, and `installedFilePath` against installed packs.
  static void annotateInstalledStatus(QVector<DiscoveredSnippetPack>& packs,
                                      const QString& workspaceRoot = QString());

  /// @brief Recursively scans a cloned or local directory for all `snippets-*.toml` (or fallback `snippets.toml`) packs.
  [[nodiscard]] static QVector<DiscoveredSnippetPack> scanDirectoryForDiscoveredPacks(
      const QString& rootDir,
      const QString& subDirectory,
      const ResolvedSnippetSource& src,
      const QString& effectiveRef,
      const QString& workspaceRoot = QString());

  /// @brief Scans a cloned or local directory and returns only the valid `SnippetPackDocument` entries.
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

  /// @brief Atomically installs all selected valid packs in `packs` into `snippets.d/`.
  static BatchInstallResult installSelectedPacksAtomically(
      const QVector<DiscoveredSnippetPack>& packs,
      bool workspaceScope,
      const QString& workspaceRootOverride = QString());

  /// @brief Merges `doc.snippets` by `(language, prefix)` into global or workspace `snippets.toml`.
  static bool mergePackIntoSnippetsToml(const SnippetPackDocument& doc,
                                        bool workspaceScope,
                                        const QString& workspaceRootOverride = QString(),
                                        QString* targetPathOut = nullptr,
                                        QString* errorOut = nullptr);

  /// @brief Removes an installed `snippets-*.toml` pack from disk.
  static bool removeInstalledPack(const QString& packFilePath, QString* errorOut = nullptr);

  [[nodiscard]] bool isRunning() const noexcept { return m_running; }

  /// @brief Begins an asynchronous Fetch & Preview operation (Forge Tree API, HTTP, Gist API, `git clone --depth 1`, or local scan).
  bool startFetchPreview(const QString& rawUrl,
                         const QString& gitRef = QString(),
                         const QString& workspaceRoot = QString());

  /// @brief Cancels any active HTTP or `git clone` fetch operation.
  void cancel();

 signals:
  void statusMessage(const QString& message);
  void previewReady(const gridlock::core::editor::SnippetImportPreviewResult& result);

 private:
  void startHttpFetch(const ResolvedSnippetSource& src, const QString& ref);
  void startGistFetch(const ResolvedSnippetSource& src, const QString& ref);
  void startForgeTreeApiFetch(const ResolvedSnippetSource& src, const QString& ref);
  void fetchForgeTreePaths(const ResolvedSnippetSource& src, const QString& branch);
  void fetchRawFilesInParallel(const ResolvedSnippetSource& src,
                               const QString& branch,
                               const QStringList& relativePaths,
                               const QStringList& rawUrls);
  void startGitShallowClone(const ResolvedSnippetSource& src,
                            const QString& cloneUrl,
                            const QString& ref);
  void finalizeDiscoveredPreview(ResolvedSnippetSource src,
                                 const QString& effectiveRef,
                                 QVector<DiscoveredSnippetPack> discovered,
                                 const QString& emptyError);
  void finishWithResult(SnippetImportPreviewResult result);

  QNetworkAccessManager* m_nam = nullptr;
  QVector<QPointer<QNetworkReply>> m_activeReplies;
  std::shared_ptr<process::ProcessHandle> m_gitCloneHandle;
  std::unique_ptr<QTemporaryDir> m_tempDir;
  QString m_activeWorkspaceRoot;
  uint64_t m_fetchGeneration = 0;
  bool m_running = false;
};

}  // namespace gridlock::core::editor

Q_DECLARE_METATYPE(gridlock::core::editor::DiscoveredSnippetPack)
Q_DECLARE_METATYPE(gridlock::core::editor::SnippetImportPreviewResult)
