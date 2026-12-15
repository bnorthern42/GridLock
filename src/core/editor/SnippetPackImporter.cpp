/**
 * @file SnippetPackImporter.cpp
 * @brief Implementation of multi-forge and custom Git snippet pack discovery, validation, and atomic install.
 */

#include "SnippetPackImporter.hpp"

#include "../managers/ConfigManager.hpp"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QTimeZone>
#include <QTimer>
#include <QUrl>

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

}  // namespace

SnippetPackImporter::SnippetPackImporter(QObject* parent)
    : QObject(parent), m_nam(new QNetworkAccessManager(this)) {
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
        out.valid = true;
        out.strategy = SnippetFetchStrategy::GitShallowClone;
        out.inferredBranch = branch;
        out.subDirectory = rest;
        out.fetchUrl = QStringLiteral("%1/%2.git").arg(origin, repoPath);
        out.suggestedSlug = SnippetRegistry::sanitizePackSlug(segs[glDashIdx - 1]);
        return out;
      }
    }
    if (segs.size() < 2) {
      out.error = QStringLiteral("GitLab URL must include <group>/<repo>.");
      return out;
    }
    QString repoPath = segs.join(QLatin1Char('/'));
    if (!repoPath.endsWith(QStringLiteral(".git"), Qt::CaseInsensitive)) {
      repoPath += QStringLiteral(".git");
    }
    out.valid = true;
    out.strategy = SnippetFetchStrategy::GitShallowClone;
    out.fetchUrl = QStringLiteral("%1/%2").arg(origin, repoPath);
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

QVector<SnippetPackDocument> SnippetPackImporter::scanDirectoryForPacks(
    const QString& rootDir,
    const QString& subDirectory,
    const ResolvedSnippetSource& src,
    const QString& effectiveRef,
    QStringList* warningsOut) {
  QVector<SnippetPackDocument> packs;
  const QString startDir =
      subDirectory.trimmed().isEmpty() ? rootDir : QDir(rootDir).filePath(subDirectory.trimmed());
  const QFileInfo startFi(startDir);
  if (!startFi.exists()) return packs;

  auto tryFile = [&](const QFileInfo& fi) {
    if (!fi.isFile() || fi.isSymLink()) return;
    QFile f(fi.absoluteFilePath());
    if (!f.open(QIODevice::ReadOnly)) return;
    ResolvedSnippetSource fileSrc = src;
    const QString extracted = SnippetRegistry::extractSlugFromFileName(fi.fileName());
    if (!extracted.isEmpty() && extracted != QLatin1String("snippets")) {
      fileSrc.suggestedSlug = extracted;
    }
    SnippetPackDocument doc;
    QString err;
    if (validatePackToml(QString::fromUtf8(f.readAll()), fileSrc, effectiveRef, &doc, &err)) {
      if (!fi.fileName().compare(QStringLiteral("snippets.toml"), Qt::CaseInsensitive) &&
          doc.pack.slug == QLatin1String("snippets")) {
        doc.pack.slug = SnippetRegistry::sanitizePackSlug(src.suggestedSlug);
      }
      packs.append(std::move(doc));
    } else if (warningsOut) {
      warningsOut->append(QStringLiteral("%1: %2").arg(fi.fileName(), err));
    }
  };

  if (startFi.isFile()) {
    tryFile(startFi);
    return packs;
  }

  QStringList visited;
  auto scanFolder = [&](const QString& dirPath) {
    const QDir d(dirPath);
    if (!d.exists()) return;
    const QFileInfoList entries =
        d.entryInfoList({QStringLiteral("snippets-*.toml"), QStringLiteral("snippets.toml")},
                        QDir::Files | QDir::NoSymLinks, QDir::Name);
    for (const QFileInfo& fi : entries) {
      const QString canon = fi.canonicalFilePath().isEmpty() ? fi.absoluteFilePath()
                                                             : fi.canonicalFilePath();
      if (visited.contains(canon)) continue;
      visited.append(canon);
      tryFile(fi);
    }
  };

  scanFolder(startDir);
  scanFolder(QDir(startDir).filePath(QStringLiteral(".gridlock")));
  scanFolder(QDir(startDir).filePath(QStringLiteral(".gridlock/snippets.d")));
  scanFolder(QDir(startDir).filePath(QStringLiteral("snippets")));
  scanFolder(QDir(startDir).filePath(QStringLiteral("snippets.d")));

  if (packs.isEmpty()) {
    QDirIterator it(startDir,
                    {QStringLiteral("snippets-*.toml"), QStringLiteral("snippets.toml")},
                    QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
    while (it.hasNext()) {
      const QString p = it.next();
      if (p.contains(QStringLiteral("/.git/"))) continue;
      const QFileInfo fi(p);
      const QString canon = fi.canonicalFilePath().isEmpty() ? fi.absoluteFilePath()
                                                             : fi.canonicalFilePath();
      if (visited.contains(canon)) continue;
      visited.append(canon);
      tryFile(fi);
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

void SnippetPackImporter::cancel() {
  m_running = false;
  if (m_activeReply) {
    m_activeReply->disconnect(this);
    m_activeReply->abort();
    m_activeReply->deleteLater();
    m_activeReply.clear();
  }
  if (m_gitProcess) {
    m_gitProcess->disconnect(this);
    if (m_gitProcess->state() != QProcess::NotRunning) {
      m_gitProcess->terminate();
      if (!m_gitProcess->waitForFinished(400)) m_gitProcess->kill();
    }
    m_gitProcess->deleteLater();
    m_gitProcess = nullptr;
  }
  m_tempDir.reset();
}

bool SnippetPackImporter::startFetchPreview(const QString& rawUrl, const QString& gitRef) {
  if (m_running) cancel();

  const ResolvedSnippetSource src = resolveSourceUrl(rawUrl, gitRef);
  if (!src.valid) {
    SnippetImportPreviewResult res;
    res.source = src;
    res.error = src.error;
    emit previewReady(res);
    return false;
  }

  const QString effectiveRef =
      gitRef.trimmed().isEmpty() ? src.inferredBranch : gitRef.trimmed();
  m_running = true;

  switch (src.strategy) {
    case SnippetFetchStrategy::LocalFilesystem: {
      emit statusMessage(tr("Scanning local path %1...").arg(src.fetchUrl));
      QStringList warns;
      SnippetImportPreviewResult res;
      res.source = src;
      res.effectiveRef = effectiveRef;
      res.packs = scanDirectoryForPacks(src.fetchUrl, src.subDirectory, src, effectiveRef, &warns);
      res.success = !res.packs.isEmpty();
      if (!res.success) {
        res.error = warns.isEmpty()
                        ? tr("No valid snippets-*.toml or snippets.toml files found at %1.")
                              .arg(src.fetchUrl)
                        : warns.join(QStringLiteral("; "));
      }
      QTimer::singleShot(0, this, [this, r = std::move(res)]() mutable {
        finishWithResult(std::move(r));
      });
      return true;
    }
    case SnippetFetchStrategy::DirectRawHttp:
      startHttpFetch(src, effectiveRef);
      return true;
    case SnippetFetchStrategy::GitHubGistApi:
      startGistFetch(src, effectiveRef);
      return true;
    case SnippetFetchStrategy::GitShallowClone:
      startGitShallowClone(src, src.fetchUrl, effectiveRef);
      return true;
  }
  return false;
}

void SnippetPackImporter::startHttpFetch(const ResolvedSnippetSource& src, const QString& ref) {
  emit statusMessage(tr("Downloading %1...").arg(src.fetchUrl));
  QNetworkRequest req{QUrl(src.fetchUrl)};
  req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("GridLock-SnippetImporter/0.17"));
  req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                   QNetworkRequest::NoLessSafeRedirectPolicy);
  req.setTransferTimeout(15000);

  QNetworkReply* reply = m_nam->get(req);
  m_activeReply = reply;
  connect(reply, &QNetworkReply::finished, this, [this, reply, src, ref]() {
    reply->deleteLater();
    if (m_activeReply == reply) m_activeReply.clear();

    SnippetImportPreviewResult res;
    res.source = src;
    res.effectiveRef = ref;
    if (reply->error() != QNetworkReply::NoError) {
      res.error = tr("HTTP fetch failed: %1").arg(reply->errorString());
      finishWithResult(std::move(res));
      return;
    }
    const QString payload = QString::fromUtf8(reply->readAll());
    SnippetPackDocument doc;
    QString valErr;
    if (!validatePackToml(payload, src, ref, &doc, &valErr)) {
      res.error = valErr;
      finishWithResult(std::move(res));
      return;
    }
    res.packs.append(std::move(doc));
    res.success = true;
    finishWithResult(std::move(res));
  });
}

void SnippetPackImporter::startGistFetch(const ResolvedSnippetSource& src, const QString& ref) {
  emit statusMessage(tr("Querying GitHub Gist %1...").arg(src.fetchUrl));
  QNetworkRequest req{QUrl(src.fetchUrl)};
  req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("GridLock-SnippetImporter/0.17"));
  req.setRawHeader("Accept", "application/vnd.github+json");
  req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                   QNetworkRequest::NoLessSafeRedirectPolicy);
  req.setTransferTimeout(15000);

  QNetworkReply* reply = m_nam->get(req);
  m_activeReply = reply;
  connect(reply, &QNetworkReply::finished, this, [this, reply, src, ref]() {
    reply->deleteLater();
    if (m_activeReply == reply) m_activeReply.clear();

    if (reply->error() != QNetworkReply::NoError) {
      if (!src.fallbackGitUrl.isEmpty()) {
        startGitShallowClone(src, src.fallbackGitUrl, ref);
        return;
      }
      SnippetImportPreviewResult res;
      res.source = src;
      res.error = tr("GitHub Gist request failed: %1").arg(reply->errorString());
      finishWithResult(std::move(res));
      return;
    }

    const QJsonDocument json = QJsonDocument::fromJson(reply->readAll());
    const QJsonObject filesObj = json.object().value(QStringLiteral("files")).toObject();
    SnippetImportPreviewResult res;
    res.source = src;
    res.effectiveRef = ref;
    QStringList errs;

    for (auto it = filesObj.constBegin(); it != filesObj.constEnd(); ++it) {
      const QString fileName = it.key();
      const QJsonObject fObj = it.value().toObject();
      const QString content = fObj.value(QStringLiteral("content")).toString();
      if (content.trimmed().isEmpty()) continue;
      if (filesObj.size() > 1 && !fileName.endsWith(QStringLiteral(".toml"), Qt::CaseInsensitive)) {
        continue;
      }
      ResolvedSnippetSource fileSrc = src;
      const QString fileSlug = SnippetRegistry::extractSlugFromFileName(fileName);
      if (!fileSlug.isEmpty() && fileSlug != QLatin1String("snippets")) {
        fileSrc.suggestedSlug = fileSlug;
      }
      SnippetPackDocument doc;
      QString err;
      if (validatePackToml(content, fileSrc, ref, &doc, &err)) {
        res.packs.append(std::move(doc));
      } else {
        errs.append(QStringLiteral("%1: %2").arg(fileName, err));
      }
    }

    res.success = !res.packs.isEmpty();
    if (!res.success) {
      res.error = errs.isEmpty() ? tr("No valid TOML snippet files found in Gist.")
                                 : errs.join(QStringLiteral("; "));
    }
    finishWithResult(std::move(res));
  });
}

void SnippetPackImporter::startGitShallowClone(const ResolvedSnippetSource& src,
                                               const QString& cloneUrl,
                                               const QString& ref) {
  m_tempDir = std::make_unique<QTemporaryDir>();
  if (!m_tempDir->isValid()) {
    SnippetImportPreviewResult res;
    res.source = src;
    res.error = tr("Could not create temporary staging directory for git clone.");
    finishWithResult(std::move(res));
    return;
  }

  const QString destDir = QDir(m_tempDir->path()).filePath(QStringLiteral("repo"));
  QStringList args{QStringLiteral("clone"), QStringLiteral("--depth"), QStringLiteral("1"),
                   QStringLiteral("--single-branch")};
  if (!ref.isEmpty()) {
    args << QStringLiteral("--branch") << ref;
  }
  args << QStringLiteral("--") << cloneUrl << destDir;

  emit statusMessage(tr("Cloning %1...").arg(cloneUrl));
  m_gitProcess = new QProcess(this);
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
  m_gitProcess->setProcessEnvironment(env);

  connect(m_gitProcess, &QProcess::finished, this,
          [this, src, ref, destDir](int exitCode, QProcess::ExitStatus status) {
            const QString errOut =
                m_gitProcess ? QString::fromUtf8(m_gitProcess->readAllStandardError()).trimmed()
                             : QString();
            if (m_gitProcess) {
              m_gitProcess->deleteLater();
              m_gitProcess = nullptr;
            }

            SnippetImportPreviewResult res;
            res.source = src;
            res.effectiveRef = ref;
            if (status != QProcess::NormalExit || exitCode != 0) {
              res.error = tr("git clone failed: %1")
                              .arg(errOut.isEmpty() ? QString::number(exitCode) : errOut);
              finishWithResult(std::move(res));
              return;
            }

            QStringList warns;
            res.packs = scanDirectoryForPacks(destDir, src.subDirectory, src, ref, &warns);
            res.success = !res.packs.isEmpty();
            if (!res.success) {
              res.error = warns.isEmpty()
                              ? tr("Repository cloned, but no valid snippets-*.toml or snippets.toml files were found.")
                              : warns.join(QStringLiteral("; "));
            }
            finishWithResult(std::move(res));
          });

  m_gitProcess->start(QStringLiteral("git"), args);
}

void SnippetPackImporter::finishWithResult(SnippetImportPreviewResult result) {
  m_running = false;
  m_tempDir.reset();
  emit previewReady(result);
}

}  // namespace gridlock::core::editor
