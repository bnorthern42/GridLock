/**
 * @file SnippetPackImporter.cpp
 * @brief Implementation of multi-forge URL normalization, TOML validation, recursive multi-pack
 *        directory scanning, slug disambiguation, and atomic single/batch pack installation.
 */

#include "SnippetPackImporter.hpp"

#include "../managers/ConfigManager.hpp"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>

#include <algorithm>

namespace gridlock::core::editor {

namespace {

bool hasUnsafeControlChars(const QString& s) {
  for (const QChar c : s) {
    if (c.unicode() < 0x20 || c.unicode() == 0x7f) return true;
  }
  return false;
}

QString slugFromUrlTail(const QString& pathOrUrl, const QString& fallback) {
  const QString clean = pathOrUrl.split(QLatin1Char('?')).first().split(QLatin1Char('#')).first();
  QString tail = clean.section(QLatin1Char('/'), -1);
  if (tail.endsWith(QStringLiteral(".git"), Qt::CaseInsensitive)) tail.chop(4);
  if (tail.isEmpty()) return SnippetRegistry::sanitizePackSlug(fallback);
  if (tail.endsWith(QStringLiteral(".toml"), Qt::CaseInsensitive)) {
    const QString extracted = SnippetRegistry::extractSlugFromFileName(tail);
    if (!extracted.isEmpty() && extracted != QLatin1String("snippets")) return extracted;
  }
  return SnippetRegistry::sanitizePackSlug(tail);
}

QString utcTimestampIso() {
  return QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
}

QString normalizeRelPath(QString path) {
  path.replace(QLatin1Char('\\'), QLatin1Char('/'));
  while (path.startsWith(QStringLiteral("./"))) path.remove(0, 2);
  while (path.startsWith(QLatin1Char('/'))) path.remove(0, 1);
  while (path.endsWith(QLatin1Char('/'))) path.chop(1);
  return path;
}

bool isSnippetPackFileName(const QString& fileName) {
  return fileName.startsWith(QStringLiteral("snippets-"), Qt::CaseInsensitive) &&
         fileName.endsWith(QStringLiteral(".toml"), Qt::CaseInsensitive);
}

bool isFallbackSnippetsFileName(const QString& fileName) {
  return fileName.compare(QStringLiteral("snippets.toml"), Qt::CaseInsensitive) == 0;
}

}  // namespace

SnippetPackImporter::SnippetPackImporter(QObject* parent)
    : QObject(parent), m_nam(new QNetworkAccessManager(this)) {
  qRegisterMetaType<gridlock::core::editor::DiscoveredSnippetPack>(
      "gridlock::core::editor::DiscoveredSnippetPack");
  qRegisterMetaType<gridlock::core::editor::SnippetImportPreviewResult>(
      "gridlock::core::editor::SnippetImportPreviewResult");
}

SnippetPackImporter::~SnippetPackImporter() {
  cancel();
}

ResolvedSnippetSource SnippetPackImporter::resolveSourceUrl(const QString& rawInput,
                                                            const QString& explicitRef) {
  ResolvedSnippetSource out;
  QString input = rawInput.trimmed();
  if (input.isEmpty()) {
    out.error = QStringLiteral("Snippet source URL cannot be empty.");
    return out;
  }
  if (input.startsWith(QLatin1Char('-')) || hasUnsafeControlChars(input)) {
    out.error = QStringLiteral("Invalid or unsafe characters in snippet source URL.");
    return out;
  }
  if (!explicitRef.trimmed().isEmpty()) {
    const QString ref = explicitRef.trimmed();
    if (ref.startsWith(QLatin1Char('-')) || hasUnsafeControlChars(ref) ||
        ref.contains(QLatin1Char(' ')) || ref.contains(QStringLiteral(".."))) {
      out.error = QStringLiteral("Invalid or unsafe git ref/branch name.");
      return out;
    }
  }

  // Expand forge shorthand prefixes: `github:owner/repo`, `gitlab:group/repo`, `codeberg:owner/repo`
  if (input.startsWith(QStringLiteral("github:"), Qt::CaseInsensitive)) {
    input = QStringLiteral("https://github.com/") + input.mid(7).trimmed();
  } else if (input.startsWith(QStringLiteral("gitlab:"), Qt::CaseInsensitive)) {
    input = QStringLiteral("https://gitlab.com/") + input.mid(7).trimmed();
  } else if (input.startsWith(QStringLiteral("codeberg:"), Qt::CaseInsensitive)) {
    input = QStringLiteral("https://codeberg.org/") + input.mid(9).trimmed();
  }

  out.originalUrl = input;

  // 1. Local filesystem path or `file://` URL
  if (input.startsWith(QStringLiteral("file://"), Qt::CaseInsensitive)) {
    const QUrl u(input);
    const QString local = u.toLocalFile();
    if (local.isEmpty()) {
      out.error = QStringLiteral("Invalid file:// URL.");
      return out;
    }
    out.valid = true;
    out.forgeType = QStringLiteral("local");
    out.strategy = SnippetFetchStrategy::LocalFilesystem;
    out.fetchUrl = local;
    out.suggestedSlug = slugFromUrlTail(local, QStringLiteral("local_pack"));
    return out;
  }
  if (input.startsWith(QLatin1Char('/')) || input.startsWith(QStringLiteral("./")) ||
      input.startsWith(QStringLiteral("../")) || input.startsWith(QStringLiteral("~/"))) {
    QString expanded = input;
    if (expanded.startsWith(QStringLiteral("~/"))) {
      expanded = QDir::homePath() + expanded.mid(1);
    }
    out.valid = true;
    out.forgeType = QStringLiteral("local");
    out.strategy = SnippetFetchStrategy::LocalFilesystem;
    out.fetchUrl = QDir::cleanPath(expanded);
    out.suggestedSlug = slugFromUrlTail(out.fetchUrl, QStringLiteral("local_pack"));
    return out;
  }

  // 2. SCP-like SSH Git URL (`git@host:owner/repo.git`) or `ssh://`
  static const QRegularExpression scpSshRe(
      QStringLiteral("^([A-Za-z0-9._-]+)@([A-Za-z0-9.-]+):([A-Za-z0-9._/-]+)$"));
  const QRegularExpressionMatch sshMatch = scpSshRe.match(input);
  if (sshMatch.hasMatch() || input.startsWith(QStringLiteral("ssh://"), Qt::CaseInsensitive)) {
    const QString host = sshMatch.hasMatch() ? sshMatch.captured(2).toLower()
                                             : QUrl(input).host().toLower();
    out.valid = true;
    out.strategy = SnippetFetchStrategy::GitShallowClone;
    out.fetchUrl = input;
    out.forgeType = (host == QLatin1String("github.com"))     ? QStringLiteral("github")
                  : host.contains(QStringLiteral("gitlab"))   ? QStringLiteral("gitlab")
                  : (host == QLatin1String("codeberg.org"))   ? QStringLiteral("codeberg")
                  : (host.contains(QStringLiteral("gitea")) ||
                     host.contains(QStringLiteral("forgejo"))) ? QStringLiteral("gitea")
                                                               : QStringLiteral("git");
    out.suggestedSlug = slugFromUrlTail(input, QStringLiteral("git_pack"));
    return out;
  }

  // Bare `owner/repo` shorthand -> GitHub repository
  static const QRegularExpression shorthandRe(
      QStringLiteral("^([A-Za-z0-9_.-]+)/([A-Za-z0-9_.-]+)$"));
  if (shorthandRe.match(input).hasMatch() && !input.contains(QStringLiteral("://"))) {
    input = QStringLiteral("https://github.com/") + input;
    out.originalUrl = input;
  }

  const QUrl url(input);
  const QString scheme = url.scheme().toLower();
  if (!url.isValid() || (scheme != QLatin1String("https") && scheme != QLatin1String("http"))) {
    out.error = QStringLiteral("Unsupported URL scheme (expected https://, ssh://, git@, or file://).");
    return out;
  }

  const QString host = url.host().toLower();
  QString path = url.path();
  while (path.endsWith(QLatin1Char('/')) && path.size() > 1) path.chop(1);
  const QStringList segs = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);

  // 3. Pastebin (`pastebin.com/<id>` or `pastebin.com/raw/<id>`)
  if (host == QLatin1String("pastebin.com") || host == QLatin1String("www.pastebin.com")) {
    QString pasteId;
    if (segs.size() >= 2 && segs[0].compare(QStringLiteral("raw"), Qt::CaseInsensitive) == 0) {
      pasteId = segs[1];
    } else if (segs.size() == 1) {
      pasteId = segs[0];
    }
    if (pasteId.isEmpty()) {
      out.error = QStringLiteral("Pastebin URL is missing a paste ID.");
      return out;
    }
    out.valid = true;
    out.forgeType = QStringLiteral("pastebin");
    out.strategy = SnippetFetchStrategy::DirectRawHttp;
    out.fetchUrl = QStringLiteral("https://pastebin.com/raw/%1").arg(pasteId);
    out.suggestedSlug = SnippetRegistry::sanitizePackSlug(QStringLiteral("pastebin_") + pasteId);
    out.requiresSlugPrompt = true;
    return out;
  }

  // 4. GitHub Gist (`gist.github.com` or `gist.githubusercontent.com`)
  if (host == QLatin1String("gist.githubusercontent.com")) {
    out.valid = true;
    out.forgeType = QStringLiteral("gist");
    out.strategy = SnippetFetchStrategy::DirectRawHttp;
    out.fetchUrl = input;
    out.suggestedSlug = slugFromUrlTail(path, QStringLiteral("gist_pack"));
    return out;
  }
  if (host == QLatin1String("gist.github.com")) {
    if (path.contains(QStringLiteral("/raw"))) {
      out.valid = true;
      out.forgeType = QStringLiteral("gist");
      out.strategy = SnippetFetchStrategy::DirectRawHttp;
      out.fetchUrl = input;
      out.suggestedSlug = slugFromUrlTail(path, QStringLiteral("gist_pack"));
      return out;
    }
    QString gistId = segs.isEmpty() ? QString() : segs.last();
    if (gistId.endsWith(QStringLiteral(".git"), Qt::CaseInsensitive)) gistId.chop(4);
    if (gistId.isEmpty()) {
      out.error = QStringLiteral("GitHub Gist URL is missing a Gist ID.");
      return out;
    }
    out.valid = true;
    out.forgeType = QStringLiteral("gist");
    out.strategy = SnippetFetchStrategy::GitHubGistApi;
    out.fetchUrl = QStringLiteral("https://api.github.com/gists/%1").arg(gistId);
    out.fallbackGitUrl = QStringLiteral("https://gist.github.com/%1.git").arg(gistId);
    out.suggestedSlug =
        SnippetRegistry::sanitizePackSlug(QStringLiteral("gist_") + gistId.left(10));
    return out;
  }

  // 5. GitHub (`raw.githubusercontent.com` and `github.com`)
  if (host == QLatin1String("raw.githubusercontent.com")) {
    out.valid = true;
    out.forgeType = QStringLiteral("github");
    out.strategy = SnippetFetchStrategy::DirectRawHttp;
    out.fetchUrl = input;
    out.suggestedSlug = slugFromUrlTail(path, QStringLiteral("github_pack"));
    return out;
  }
  if (host == QLatin1String("github.com") || host == QLatin1String("www.github.com")) {
    if (segs.size() < 2) {
      out.error = QStringLiteral("GitHub URL must include <owner>/<repo>.");
      return out;
    }
    const QString owner = segs[0];
    QString repo = segs[1];
    if (repo.endsWith(QStringLiteral(".git"), Qt::CaseInsensitive)) repo.chop(4);
    out.forgeType = QStringLiteral("github");

    if (segs.size() >= 5 && (segs[2] == QLatin1String("blob") || segs[2] == QLatin1String("raw"))) {
      const QString branch = segs[3];
      const QString relPath = segs.mid(4).join(QLatin1Char('/'));
      out.valid = true;
      out.strategy = SnippetFetchStrategy::DirectRawHttp;
      out.inferredBranch = branch;
      out.fetchUrl = QStringLiteral("https://raw.githubusercontent.com/%1/%2/%3/%4")
                         .arg(owner, repo, branch, relPath);
      out.suggestedSlug = slugFromUrlTail(relPath, repo);
      return out;
    }

    if (segs.size() >= 4 && segs[2] == QLatin1String("tree")) {
      out.inferredBranch = segs[3];
      if (segs.size() >= 5) out.subDirectory = segs.mid(4).join(QLatin1Char('/'));
    }
    out.valid = true;
    out.strategy = SnippetFetchStrategy::GitShallowClone;
    out.fetchUrl = QStringLiteral("https://github.com/%1/%2.git").arg(owner, repo);
    out.repoDefaultBranchApiUrl =
        QStringLiteral("https://api.github.com/repos/%1/%2").arg(owner, repo);
    out.repoApiTreeUrl =
        QStringLiteral("https://api.github.com/repos/%1/%2/git/trees/{branch}?recursive=1")
            .arg(owner, repo);
    out.rawUrlTemplate =
        QStringLiteral("https://raw.githubusercontent.com/%1/%2/{branch}/{path}")
            .arg(owner, repo);
    out.suggestedSlug = SnippetRegistry::sanitizePackSlug(repo);
    return out;
  }

  // 6. GitLab (`gitlab.com` or self-hosted GitLab `/-/blob/`, `/-/raw/`, `/-/tree/`)
  const int glDashIdx = segs.indexOf(QStringLiteral("-"));
  if (host == QLatin1String("gitlab.com") || host.contains(QStringLiteral("gitlab")) ||
      glDashIdx >= 2) {
    out.forgeType = QStringLiteral("gitlab");
    const QString origin = QStringLiteral("%1://%2").arg(scheme, url.authority());
    if (glDashIdx >= 2 && segs.size() > glDashIdx + 2) {
      const QString repoPath = segs.mid(0, glDashIdx).join(QLatin1Char('/'));
      const QString action = segs[glDashIdx + 1];
      const QString branch = segs[glDashIdx + 2];
      const QString rest = segs.mid(glDashIdx + 3).join(QLatin1Char('/'));
      if ((action == QLatin1String("blob") || action == QLatin1String("raw")) && !rest.isEmpty()) {
        out.valid = true;
        out.strategy = SnippetFetchStrategy::DirectRawHttp;
        out.inferredBranch = branch;
        out.fetchUrl = QStringLiteral("%1/%2/-/raw/%3/%4").arg(origin, repoPath, branch, rest);
        out.suggestedSlug = slugFromUrlTail(rest, segs[glDashIdx - 1]);
        return out;
      }
      if (action == QLatin1String("tree")) {
        const QString encodedProj = QString::fromUtf8(QUrl::toPercentEncoding(repoPath));
        out.valid = true;
        out.strategy = SnippetFetchStrategy::GitShallowClone;
        out.inferredBranch = branch;
        out.subDirectory = rest;
        out.fetchUrl = QStringLiteral("%1/%2.git").arg(origin, repoPath);
        out.repoDefaultBranchApiUrl =
            QStringLiteral("%1/api/v4/projects/%2").arg(origin, encodedProj);
        out.repoApiTreeUrl =
            QStringLiteral("%1/api/v4/projects/%2/repository/tree?recursive=true&per_page=100&ref={branch}")
                .arg(origin, encodedProj);
        out.rawUrlTemplate =
            QStringLiteral("%1/%2/-/raw/{branch}/{path}").arg(origin, repoPath);
        out.suggestedSlug = SnippetRegistry::sanitizePackSlug(segs[glDashIdx - 1]);
        return out;
      }
    }
    if (segs.size() < 2) {
      out.error = QStringLiteral("GitLab URL must include <group>/<repo>.");
      return out;
    }
    QString repoPath = segs.join(QLatin1Char('/'));
    if (repoPath.endsWith(QStringLiteral(".git"), Qt::CaseInsensitive)) repoPath.chop(4);
    const QString encodedProj = QString::fromUtf8(QUrl::toPercentEncoding(repoPath));
    out.valid = true;
    out.strategy = SnippetFetchStrategy::GitShallowClone;
    out.fetchUrl = QStringLiteral("%1/%2.git").arg(origin, repoPath);
    out.repoDefaultBranchApiUrl =
        QStringLiteral("%1/api/v4/projects/%2").arg(origin, encodedProj);
    out.repoApiTreeUrl =
        QStringLiteral("%1/api/v4/projects/%2/repository/tree?recursive=true&per_page=100&ref={branch}")
            .arg(origin, encodedProj);
    out.rawUrlTemplate =
        QStringLiteral("%1/%2/-/raw/{branch}/{path}").arg(origin, repoPath);
    out.suggestedSlug = slugFromUrlTail(segs.last(), QStringLiteral("gitlab_pack"));
    return out;
  }

  // 7. Codeberg (`codeberg.org`) and Gitea / Forgejo (`/src/branch/...` or `/raw/branch/...`)
  const bool isCodeberg = (host == QLatin1String("codeberg.org") ||
                           host == QLatin1String("www.codeberg.org"));
  const bool hasGiteaBranchRoute =
      segs.size() >= 4 &&
      (segs[2] == QLatin1String("src") || segs[2] == QLatin1String("raw")) &&
      (segs[3] == QLatin1String("branch") || segs[3] == QLatin1String("commit") ||
       segs[3] == QLatin1String("tag"));
  if (isCodeberg || hasGiteaBranchRoute || host.contains(QStringLiteral("gitea")) ||
      host.contains(QStringLiteral("forgejo"))) {
    if (segs.size() < 2) {
      out.error = QStringLiteral("Repository URL must include <owner>/<repo>.");
      return out;
    }
    out.forgeType = isCodeberg ? QStringLiteral("codeberg") : QStringLiteral("gitea");
    const QString origin = QStringLiteral("%1://%2").arg(scheme, url.authority());
    const QString owner = segs[0];
    QString repo = segs[1];
    if (repo.endsWith(QStringLiteral(".git"), Qt::CaseInsensitive)) repo.chop(4);

    if (hasGiteaBranchRoute && segs.size() >= 5) {
      const QString refKind = segs[3];
      const QString branch = segs[4];
      const QString rest = segs.mid(5).join(QLatin1Char('/'));
      if (segs[2] == QLatin1String("raw") ||
          rest.endsWith(QStringLiteral(".toml"), Qt::CaseInsensitive)) {
        out.valid = true;
        out.strategy = SnippetFetchStrategy::DirectRawHttp;
        out.inferredBranch = branch;
        out.fetchUrl =
            QStringLiteral("%1/%2/%3/raw/%4/%5/%6").arg(origin, owner, repo, refKind, branch, rest);
        out.suggestedSlug = slugFromUrlTail(rest, repo);
        return out;
      }
      out.inferredBranch = branch;
      out.subDirectory = rest;
    }
    out.valid = true;
    out.strategy = SnippetFetchStrategy::GitShallowClone;
    out.fetchUrl = QStringLiteral("%1/%2/%3.git").arg(origin, owner, repo);
    out.repoDefaultBranchApiUrl =
        QStringLiteral("%1/api/v1/repos/%2/%3").arg(origin, owner, repo);
    out.repoApiTreeUrl =
        QStringLiteral("%1/api/v1/repos/%2/%3/git/trees/{branch}?recursive=1")
            .arg(origin, owner, repo);
    out.rawUrlTemplate =
        QStringLiteral("%1/%2/%3/raw/branch/{branch}/{path}").arg(origin, owner, repo);
    out.suggestedSlug = SnippetRegistry::sanitizePackSlug(repo);
    return out;
  }

  // 8. Direct `.toml` raw HTTP URL or Custom Git HTTPS URL
  if (path.endsWith(QStringLiteral(".toml"), Qt::CaseInsensitive) ||
      path.contains(QStringLiteral("/raw/"))) {
    out.valid = true;
    out.forgeType = QStringLiteral("git");
    out.strategy = SnippetFetchStrategy::DirectRawHttp;
    out.fetchUrl = input;
    out.suggestedSlug = slugFromUrlTail(path, QStringLiteral("remote_pack"));
    return out;
  }

  out.valid = true;
  out.forgeType = QStringLiteral("git");
  out.strategy = SnippetFetchStrategy::GitShallowClone;
  out.fetchUrl = input;
  out.suggestedSlug = slugFromUrlTail(path, QStringLiteral("git_pack"));
  return out;
}

bool SnippetPackImporter::validatePackToml(const QString& tomlText,
                                           const ResolvedSnippetSource& src,
                                           const QString& effectiveRef,
                                           SnippetPackDocument* outDoc,
                                           QString* errorOut) {
  QString parseErr;
  auto parsed =
      SnippetRegistry::parseTomlString(tomlText, QString(), SnippetOrigin::ImportedPack, &parseErr);
  if (!parsed.has_value()) {
    if (errorOut) *errorOut = parseErr;
    return false;
  }
  if (parsed->snippets.isEmpty()) {
    if (errorOut) {
      *errorOut = QStringLiteral(
          "No valid [[snippet]] entries with non-empty 'prefix' and 'body' were found.");
    }
    return false;
  }
  if (parsed->pack.slug.isEmpty()) {
    parsed->pack.slug = SnippetRegistry::sanitizePackSlug(src.suggestedSlug);
  }
  if (parsed->pack.title.isEmpty()) {
    parsed->pack.title = parsed->pack.slug;
  }
  parsed->pack.sourceUrl = src.originalUrl;
  parsed->pack.forgeType = src.forgeType;
  if (!effectiveRef.trimmed().isEmpty()) parsed->pack.gitRef = effectiveRef.trimmed();
  parsed->hasPackHeader = true;
  for (auto& sn : parsed->snippets) {
    sn.packSlug = parsed->pack.slug;
    sn.origin = SnippetOrigin::ImportedPack;
  }
  if (outDoc) *outDoc = std::move(*parsed);
  return true;
}

QStringList SnippetPackImporter::filterCandidatePackPaths(const QStringList& allPaths,
                                                          const QString& subDirectory) {
  const QString normSub = normalizeRelPath(subDirectory);
  const QString subPrefix = normSub.isEmpty() ? QString() : normSub + QLatin1Char('/');

  QStringList primary;
  QStringList fallback;
  QSet<QString> seen;

  for (const QString& raw : allPaths) {
    const QString rel = normalizeRelPath(raw);
    if (rel.isEmpty() || rel.startsWith(QStringLiteral(".git/")) ||
        rel.contains(QStringLiteral("/.git/"))) {
      continue;
    }
    if (!subPrefix.isEmpty() && rel != normSub && !rel.startsWith(subPrefix)) continue;
    if (seen.contains(rel)) continue;
    seen.insert(rel);

    const QString fileName = rel.section(QLatin1Char('/'), -1);
    if (isSnippetPackFileName(fileName)) {
      primary.append(rel);
    } else if (isFallbackSnippetsFileName(fileName)) {
      fallback.append(rel);
    }
  }

  std::sort(primary.begin(), primary.end());
  if (!primary.isEmpty()) return primary;
  std::sort(fallback.begin(), fallback.end());
  return fallback;
}

void SnippetPackImporter::disambiguatePackSlugs(QVector<DiscoveredSnippetPack>& packs) {
  QHash<QString, int> baseCounts;
  for (const auto& p : packs) {
    const QString base = SnippetRegistry::sanitizePackSlug(p.slug);
    baseCounts[base] += 1;
  }

  QSet<QString> usedSlugs;
  for (auto& p : packs) {
    const QString base = SnippetRegistry::sanitizePackSlug(p.slug);
    QString candidate = base;
    if (baseCounts.value(base, 0) > 1) {
      const QString relDir = QFileInfo(normalizeRelPath(p.relativePath)).path();
      if (!relDir.isEmpty() && relDir != QLatin1String(".")) {
        const QString dirTag = SnippetRegistry::sanitizePackSlug(
            relDir.section(QLatin1Char('/'), -1));
        if (!dirTag.isEmpty() && !base.startsWith(dirTag + QLatin1Char('_'))) {
          candidate = SnippetRegistry::sanitizePackSlug(
              QStringLiteral("%1_%2").arg(dirTag, base));
        }
      }
    }
    if (usedSlugs.contains(candidate)) {
      int suffix = 2;
      while (usedSlugs.contains(QStringLiteral("%1_%2").arg(candidate).arg(suffix))) {
        ++suffix;
      }
      candidate = QStringLiteral("%1_%2").arg(candidate).arg(suffix);
    }
    usedSlugs.insert(candidate);
    p.slug = candidate;
    if (p.valid) {
      p.document.pack.slug = candidate;
      for (auto& sn : p.document.snippets) sn.packSlug = candidate;
    }
  }
}

void SnippetPackImporter::annotateInstalledStatus(QVector<DiscoveredSnippetPack>& packs,
                                                  const QString& workspaceRoot) {
  const auto installed = SnippetRegistry::discoverInstalledPacks(workspaceRoot);
  for (auto& p : packs) {
    p.alreadyInstalled = false;
    p.installedVersion.clear();
    p.installedFilePath.clear();
    for (const auto& inst : installed) {
      const bool slugMatch =
          !p.slug.isEmpty() &&
          inst.pack.slug.compare(p.slug, Qt::CaseInsensitive) == 0;
      const bool pathMatch =
          !p.sourceRepoUrl.isEmpty() && !p.relativePath.isEmpty() &&
          inst.pack.sourceUrl == p.sourceRepoUrl &&
          inst.pack.relativePath == p.relativePath;
      if (slugMatch || pathMatch) {
        p.alreadyInstalled = true;
        p.installedVersion = inst.pack.version;
        p.installedFilePath = inst.pack.filePath;
        break;
      }
    }
  }
}

QVector<DiscoveredSnippetPack> SnippetPackImporter::scanDirectoryForDiscoveredPacks(
    const QString& rootDir,
    const QString& subDirectory,
    const ResolvedSnippetSource& src,
    const QString& effectiveRef,
    const QString& workspaceRoot) {
  QVector<DiscoveredSnippetPack> discovered;
  const QString startDir =
      subDirectory.trimmed().isEmpty() ? rootDir : QDir(rootDir).filePath(subDirectory.trimmed());
  const QFileInfo startFi(startDir);
  if (!startFi.exists()) return discovered;

  const QDir baseDir(rootDir);
  auto processFile = [&](const QFileInfo& fi) {
    if (!fi.isFile() || fi.isSymLink()) return;
    const QString relPath =
        startFi.isFile() ? fi.fileName() : normalizeRelPath(baseDir.relativeFilePath(fi.absoluteFilePath()));

    DiscoveredSnippetPack entry;
    entry.relativePath = relPath;
    entry.rawUrl = fi.absoluteFilePath();
    entry.sourceRepoUrl = src.originalUrl;
    entry.branch = effectiveRef;
    entry.forgeType = src.forgeType;

    const QString extracted = SnippetRegistry::extractSlugFromFileName(fi.fileName());
    ResolvedSnippetSource fileSrc = src;
    if (!extracted.isEmpty() && extracted != QLatin1String("snippets")) {
      fileSrc.suggestedSlug = extracted;
    }

    QFile f(fi.absoluteFilePath());
    if (!f.open(QIODevice::ReadOnly)) {
      entry.slug = SnippetRegistry::sanitizePackSlug(fileSrc.suggestedSlug);
      entry.valid = false;
      entry.selected = false;
      entry.errorMessage = QStringLiteral("Cannot open file: %1").arg(relPath);
      discovered.append(std::move(entry));
      return;
    }

    SnippetPackDocument doc;
    QString err;
    if (validatePackToml(QString::fromUtf8(f.readAll()), fileSrc, effectiveRef, &doc, &err)) {
      if (isFallbackSnippetsFileName(fi.fileName()) && doc.pack.slug == QLatin1String("snippets")) {
        doc.pack.slug = SnippetRegistry::sanitizePackSlug(src.suggestedSlug);
      }
      doc.pack.relativePath = relPath;
      entry.slug = doc.pack.slug;
      entry.document = std::move(doc);
      entry.valid = true;
      entry.selected = true;
    } else {
      entry.slug = SnippetRegistry::sanitizePackSlug(fileSrc.suggestedSlug);
      entry.valid = false;
      entry.selected = false;
      entry.errorMessage = err;
    }
    discovered.append(std::move(entry));
  };

  if (startFi.isFile()) {
    processFile(startFi);
    disambiguatePackSlugs(discovered);
    annotateInstalledStatus(discovered, workspaceRoot);
    return discovered;
  }

  QStringList allRelPaths;
  QHash<QString, QFileInfo> relToInfo;
  QDirIterator it(startDir,
                  {QStringLiteral("snippets-*.toml"), QStringLiteral("snippets.toml")},
                  QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
  while (it.hasNext()) {
    const QString p = it.next();
    if (p.contains(QStringLiteral("/.git/"))) continue;
    const QFileInfo fi(p);
    const QString rel = normalizeRelPath(baseDir.relativeFilePath(fi.absoluteFilePath()));
    allRelPaths.append(rel);
    relToInfo.insert(rel, fi);
  }

  const QStringList selectedPaths = filterCandidatePackPaths(allRelPaths, subDirectory);
  for (const QString& rel : selectedPaths) {
    if (relToInfo.contains(rel)) processFile(relToInfo.value(rel));
  }

  disambiguatePackSlugs(discovered);
  annotateInstalledStatus(discovered, workspaceRoot);
  return discovered;
}

QVector<SnippetPackDocument> SnippetPackImporter::scanDirectoryForPacks(
    const QString& rootDir,
    const QString& subDirectory,
    const ResolvedSnippetSource& src,
    const QString& effectiveRef,
    QStringList* warningsOut) {
  QVector<SnippetPackDocument> packs;
  auto discovered = scanDirectoryForDiscoveredPacks(rootDir, subDirectory, src, effectiveRef);
  for (auto& d : discovered) {
    if (d.valid) {
      packs.append(std::move(d.document));
    } else if (warningsOut) {
      warningsOut->append(QStringLiteral("%1: %2").arg(d.relativePath, d.errorMessage));
    }
  }
  return packs;
}

bool SnippetPackImporter::installPackAtomically(SnippetPackDocument doc,
                                                bool workspaceScope,
                                                const QString& slugOverride,
                                                const QString& workspaceRootOverride,
                                                QString* installedPathOut,
                                                QString* errorOut) {
  if (doc.snippets.isEmpty()) {
    if (errorOut) *errorOut = QStringLiteral("Cannot install an empty snippet pack.");
    return false;
  }
  const QString targetPacksDir =
      workspaceScope ? SnippetRegistry::workspaceSnippetsPacksDir(workspaceRootOverride)
                     : SnippetRegistry::globalSnippetsPacksDir();
  if (targetPacksDir.isEmpty()) {
    if (errorOut) {
      *errorOut = QStringLiteral("No active workspace is open for workspace-scoped pack install.");
    }
    return false;
  }

  const QString finalSlug = SnippetRegistry::sanitizePackSlug(
      slugOverride.trimmed().isEmpty() ? doc.pack.slug : slugOverride.trimmed());
  doc.pack.slug = finalSlug;
  doc.pack.installedAt = utcTimestampIso();
  doc.pack.isWorkspaceScoped = workspaceScope;
  doc.hasPackHeader = true;

  const QString destPath =
      QDir(targetPacksDir).filePath(QStringLiteral("snippets-%1.toml").arg(finalSlug));
  doc.pack.filePath = destPath;
  for (auto& sn : doc.snippets) {
    sn.packSlug = finalSlug;
    sn.sourceFilePath = destPath;
    sn.origin = SnippetOrigin::ImportedPack;
  }

  if (!SnippetRegistry::saveTomlFileAtomically(destPath, doc, errorOut)) return false;
  if (installedPathOut) *installedPathOut = destPath;
  SnippetRegistry::instance().reloadAndWatch(workspaceRootOverride);
  return true;
}

BatchInstallResult SnippetPackImporter::installSelectedPacksAtomically(
    const QVector<DiscoveredSnippetPack>& packs,
    bool workspaceScope,
    const QString& workspaceRootOverride) {
  BatchInstallResult res;
  for (const auto& discovered : packs) {
    if (!discovered.valid || !discovered.selected) continue;
    SnippetPackDocument doc = discovered.document;
    const QString finalSlug = SnippetRegistry::sanitizePackSlug(
        discovered.slug.trimmed().isEmpty() ? doc.pack.slug : discovered.slug);
    doc.pack.slug = finalSlug;
    if (!discovered.sourceRepoUrl.trimmed().isEmpty()) {
      doc.pack.sourceUrl = discovered.sourceRepoUrl.trimmed();
    }
    if (!discovered.relativePath.trimmed().isEmpty()) {
      doc.pack.relativePath = discovered.relativePath.trimmed();
    }
    if (!discovered.branch.trimmed().isEmpty()) {
      doc.pack.gitRef = discovered.branch.trimmed();
    }
    if (!discovered.forgeType.trimmed().isEmpty()) {
      doc.pack.forgeType = discovered.forgeType.trimmed();
    }

    QString installedPath;
    QString err;
    if (installPackAtomically(std::move(doc), workspaceScope, finalSlug, workspaceRootOverride,
                              &installedPath, &err)) {
      ++res.installedCount;
      res.installedPaths.append(installedPath);
    } else {
      ++res.failedCount;
      res.errors.append(QStringLiteral("%1: %2").arg(finalSlug, err));
    }
  }
  return res;
}

bool SnippetPackImporter::mergePackIntoSnippetsToml(const SnippetPackDocument& doc,
                                                    bool workspaceScope,
                                                    const QString& workspaceRootOverride,
                                                    QString* targetPathOut,
                                                    QString* errorOut) {
  if (doc.snippets.isEmpty()) {
    if (errorOut) *errorOut = QStringLiteral("No snippets to merge.");
    return false;
  }
  const QString targetPath =
      workspaceScope ? SnippetRegistry::workspaceSnippetsTomlPath(workspaceRootOverride)
                     : SnippetRegistry::globalSnippetsTomlPath();
  if (targetPath.isEmpty()) {
    if (errorOut) {
      *errorOut = QStringLiteral("No active workspace is open for workspace snippets.toml.");
    }
    return false;
  }
  if (!workspaceScope) (void)SnippetRegistry::ensureGlobalSnippetsSeeded(targetPath);

  SnippetPackDocument targetDoc;
  if (QFileInfo::exists(targetPath)) {
    if (auto existing = SnippetRegistry::loadTomlFile(
            targetPath, workspaceScope ? SnippetOrigin::Workspace : SnippetOrigin::Global,
            errorOut)) {
      targetDoc = std::move(*existing);
    } else {
      return false;
    }
  } else {
    targetDoc.hasPackHeader = true;
    targetDoc.pack.slug = QStringLiteral("workspace");
    targetDoc.pack.title = QStringLiteral("Workspace Snippets");
    targetDoc.pack.version = QStringLiteral("1.0.0");
  }

  for (SnippetTemplate incoming : doc.snippets) {
    incoming.origin = workspaceScope ? SnippetOrigin::Workspace : SnippetOrigin::Global;
    incoming.sourceFilePath = targetPath;
    bool replaced = false;
    for (auto& existing : targetDoc.snippets) {
      if (existing.prefix == incoming.prefix && existing.language == incoming.language) {
        existing = incoming;
        replaced = true;
        break;
      }
    }
    if (!replaced) targetDoc.snippets.append(std::move(incoming));
  }

  if (!SnippetRegistry::saveTomlFileAtomically(targetPath, targetDoc, errorOut)) return false;
  if (targetPathOut) *targetPathOut = targetPath;
  SnippetRegistry::instance().reloadAndWatch(workspaceRootOverride);
  return true;
}

bool SnippetPackImporter::removeInstalledPack(const QString& packFilePath, QString* errorOut) {
  if (packFilePath.trimmed().isEmpty() || !QFileInfo::exists(packFilePath)) {
    if (errorOut) *errorOut = QStringLiteral("Snippet pack file not found: %1").arg(packFilePath);
    return false;
  }
  if (!QFile::remove(packFilePath)) {
    if (errorOut) *errorOut = QStringLiteral("Failed to delete pack file: %1").arg(packFilePath);
    return false;
  }
  SnippetRegistry::instance().reloadAndWatch();
  return true;
}

}  // namespace gridlock::core::editor
