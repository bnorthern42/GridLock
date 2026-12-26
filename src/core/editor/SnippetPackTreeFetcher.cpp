/**
 * @file SnippetPackTreeFetcher.cpp
 * @brief Asynchronous multi-pack repository/Gist discovery for `SnippetPackImporter`:
 *        GitHub/GitLab/Codeberg/Gitea recursive tree API scanning, parallel raw TOML fetching,
 *        multi-file GitHub Gist discovery, and shallow `git clone --depth 1` fallback.
 */

#include "SnippetPackImporter.hpp"
#include "../git/GitCommandSafety.hpp"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>

#include <memory>

namespace gridlock::core::editor {

namespace {

QNetworkRequest makeForgeRequest(const QString& url, bool acceptGithubJson = false) {
  QNetworkRequest req{QUrl(url)};
  req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("GridLock-SnippetImporter/0.17"));
  if (acceptGithubJson) {
    req.setRawHeader("Accept", "application/vnd.github+json");
  }
  req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                   QNetworkRequest::NoLessSafeRedirectPolicy);
  req.setTransferTimeout(15000);
  return req;
}

QString buildRawFileUrl(const QString& tmpl, const QString& branch, const QString& relPath) {
  QString out = tmpl;
  const QString encodedBranch = QString::fromUtf8(QUrl::toPercentEncoding(branch, "/"));
  const QString encodedPath = QString::fromUtf8(QUrl::toPercentEncoding(relPath, "/"));
  out.replace(QStringLiteral("{branch}"), encodedBranch);
  out.replace(QStringLiteral("{path}"), encodedPath);
  return out;
}

DiscoveredSnippetPack parseDiscoveredEntry(const QString& relPath,
                                           const QString& rawUrl,
                                           const QString& payload,
                                           const ResolvedSnippetSource& src,
                                           const QString& effectiveRef) {
  DiscoveredSnippetPack entry;
  entry.relativePath = relPath;
  entry.rawUrl = rawUrl;
  entry.sourceRepoUrl = src.originalUrl;
  entry.branch = effectiveRef;
  entry.forgeType = src.forgeType;

  ResolvedSnippetSource fileSrc = src;
  const QString fileName = QFileInfo(relPath).fileName();
  const QString extracted = SnippetRegistry::extractSlugFromFileName(fileName);
  if (!extracted.isEmpty() && extracted != QLatin1String("snippets")) {
    fileSrc.suggestedSlug = extracted;
  }

  SnippetPackDocument doc;
  QString err;
  if (SnippetPackImporter::validatePackToml(payload, fileSrc, effectiveRef, &doc, &err)) {
    if (fileName.compare(QStringLiteral("snippets.toml"), Qt::CaseInsensitive) == 0 &&
        doc.pack.slug == QLatin1String("snippets")) {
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
  return entry;
}

}  // namespace

QStringList SnippetPackImporter::parseForgeTreeApiJson(const QByteArray& jsonPayload,
                                                       const QString& forgeType,
                                                       const QString& subDirectory) {
  const QJsonDocument doc = QJsonDocument::fromJson(jsonPayload);
  QStringList allBlobPaths;

  if (forgeType == QLatin1String("gitlab")) {
    if (!doc.isArray()) return {};
    const QJsonArray arr = doc.array();
    for (const QJsonValue& val : arr) {
      const QJsonObject obj = val.toObject();
      if (obj.value(QStringLiteral("type")).toString() != QLatin1String("blob")) continue;
      const QString p = obj.value(QStringLiteral("path")).toString();
      if (!p.isEmpty()) allBlobPaths.append(p);
    }
  } else {
    // GitHub (`git/trees/{branch}?recursive=1`) and Codeberg/Gitea/Forgejo (`git/trees/{branch}?recursive=1`)
    const QJsonArray tree = doc.object().value(QStringLiteral("tree")).toArray();
    for (const QJsonValue& val : tree) {
      const QJsonObject obj = val.toObject();
      const QString type = obj.value(QStringLiteral("type")).toString();
      if (!type.isEmpty() && type != QLatin1String("blob")) continue;
      const QString p = obj.value(QStringLiteral("path")).toString();
      if (!p.isEmpty()) allBlobPaths.append(p);
    }
  }

  return filterCandidatePackPaths(allBlobPaths, subDirectory);
}

void SnippetPackImporter::cancel() {
  ++m_fetchGeneration;
  m_running = false;
  for (const QPointer<QNetworkReply>& reply : m_activeReplies) {
    if (!reply) continue;
    reply->disconnect(this);
    reply->abort();
    reply->deleteLater();
  }
  m_activeReplies.clear();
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

bool SnippetPackImporter::startFetchPreview(const QString& rawUrl,
                                            const QString& gitRef,
                                            const QString& workspaceRoot) {
  if (m_running) cancel();

  m_activeWorkspaceRoot = workspaceRoot;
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
  ++m_fetchGeneration;
  m_running = true;

  switch (src.strategy) {
    case SnippetFetchStrategy::LocalFilesystem: {
      emit statusMessage(tr("Scanning local path %1...").arg(src.fetchUrl));
      auto discovered = scanDirectoryForDiscoveredPacks(src.fetchUrl, src.subDirectory, src,
                                                        effectiveRef, m_activeWorkspaceRoot);
      const QString emptyErr =
          tr("No valid snippets-*.toml or snippets.toml files found at %1.").arg(src.fetchUrl);
      const uint64_t gen = m_fetchGeneration;
      QTimer::singleShot(0, this,
                         [this, gen, src, effectiveRef, d = std::move(discovered),
                          emptyErr]() mutable {
                           if (gen != m_fetchGeneration) return;
                           finalizeDiscoveredPreview(src, effectiveRef, std::move(d), emptyErr);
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
      if (!src.repoApiTreeUrl.isEmpty() && !src.rawUrlTemplate.isEmpty()) {
        startForgeTreeApiFetch(src, effectiveRef);
      } else {
        startGitShallowClone(src, src.fetchUrl, effectiveRef);
      }
      return true;
  }
  return false;
}

void SnippetPackImporter::startHttpFetch(const ResolvedSnippetSource& src, const QString& ref) {
  emit statusMessage(tr("Downloading %1...").arg(src.fetchUrl));
  QNetworkReply* reply = m_nam->get(makeForgeRequest(src.fetchUrl));
  m_activeReplies.append(reply);
  const uint64_t gen = m_fetchGeneration;

  connect(reply, &QNetworkReply::finished, this, [this, reply, gen, src, ref]() {
    reply->deleteLater();
    m_activeReplies.removeAll(reply);
    if (gen != m_fetchGeneration) return;

    if (reply->error() != QNetworkReply::NoError) {
      SnippetImportPreviewResult res;
      res.source = src;
      res.effectiveRef = ref;
      res.error = tr("HTTP fetch failed: %1").arg(reply->errorString());
      finishWithResult(std::move(res));
      return;
    }
    const QString payload = QString::fromUtf8(reply->readAll());
    const QString relName =
        QFileInfo(QUrl(src.fetchUrl).path()).fileName().isEmpty()
            ? QStringLiteral("snippets-%1.toml").arg(src.suggestedSlug)
            : QFileInfo(QUrl(src.fetchUrl).path()).fileName();
    QVector<DiscoveredSnippetPack> discovered;
    discovered.append(parseDiscoveredEntry(relName, src.fetchUrl, payload, src, ref));
    finalizeDiscoveredPreview(src, ref, std::move(discovered),
                              tr("Failed to validate snippet pack."));
  });
}

void SnippetPackImporter::startGistFetch(const ResolvedSnippetSource& src, const QString& ref) {
  emit statusMessage(tr("Querying GitHub Gist %1...").arg(src.fetchUrl));
  QNetworkReply* reply = m_nam->get(makeForgeRequest(src.fetchUrl, true));
  m_activeReplies.append(reply);
  const uint64_t gen = m_fetchGeneration;

  connect(reply, &QNetworkReply::finished, this, [this, reply, gen, src, ref]() {
    reply->deleteLater();
    m_activeReplies.removeAll(reply);
    if (gen != m_fetchGeneration) return;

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

    // Prefer `snippets-*.toml` if present; otherwise accept any `*.toml` (or single file in a 1-file Gist).
    bool hasPrefixedToml = false;
    for (auto it = filesObj.constBegin(); it != filesObj.constEnd(); ++it) {
      const QString name = it.key();
      if (name.startsWith(QStringLiteral("snippets-"), Qt::CaseInsensitive) &&
          name.endsWith(QStringLiteral(".toml"), Qt::CaseInsensitive)) {
        hasPrefixedToml = true;
        break;
      }
    }

    QVector<DiscoveredSnippetPack> discovered;
    QStringList truncatedRelPaths;
    QStringList truncatedRawUrls;

    for (auto it = filesObj.constBegin(); it != filesObj.constEnd(); ++it) {
      const QString fileName = it.key();
      const QJsonObject fObj = it.value().toObject();
      if (hasPrefixedToml) {
        if (!fileName.startsWith(QStringLiteral("snippets-"), Qt::CaseInsensitive) ||
            !fileName.endsWith(QStringLiteral(".toml"), Qt::CaseInsensitive)) {
          continue;
        }
      } else if (filesObj.size() > 1 &&
                 !fileName.endsWith(QStringLiteral(".toml"), Qt::CaseInsensitive)) {
        continue;
      }

      const QString rawUrl = fObj.value(QStringLiteral("raw_url")).toString();
      const bool truncated = fObj.value(QStringLiteral("truncated")).toBool(false);
      const QString content = fObj.value(QStringLiteral("content")).toString();
      if ((truncated || content.trimmed().isEmpty()) && !rawUrl.isEmpty()) {
        truncatedRelPaths.append(fileName);
        truncatedRawUrls.append(rawUrl);
        continue;
      }
      if (content.trimmed().isEmpty()) continue;
      discovered.append(parseDiscoveredEntry(fileName, rawUrl.isEmpty() ? src.fetchUrl : rawUrl,
                                             content, src, ref));
    }

    if (truncatedRelPaths.isEmpty()) {
      finalizeDiscoveredPreview(src, ref, std::move(discovered),
                                tr("No valid TOML snippet files found in Gist."));
      return;
    }

    // Fetch any truncated Gist files in parallel and merge with inline results.
    auto sharedDiscovered =
        std::make_shared<QVector<DiscoveredSnippetPack>>(std::move(discovered));
    auto remaining = std::make_shared<int>(truncatedRelPaths.size());
    for (int i = 0; i < truncatedRelPaths.size(); ++i) {
      const QString relPath = truncatedRelPaths[i];
      const QString rawUrl = truncatedRawUrls[i];
      QNetworkReply* rawReply = m_nam->get(makeForgeRequest(rawUrl));
      m_activeReplies.append(rawReply);
      connect(rawReply, &QNetworkReply::finished, this,
              [this, rawReply, gen, src, ref, relPath, rawUrl, sharedDiscovered, remaining]() {
                rawReply->deleteLater();
                m_activeReplies.removeAll(rawReply);
                if (gen != m_fetchGeneration) return;

                if (rawReply->error() == QNetworkReply::NoError) {
                  sharedDiscovered->append(parseDiscoveredEntry(
                      relPath, rawUrl, QString::fromUtf8(rawReply->readAll()), src, ref));
                } else {
                  DiscoveredSnippetPack failed;
                  failed.relativePath = relPath;
                  failed.rawUrl = rawUrl;
                  failed.sourceRepoUrl = src.originalUrl;
                  failed.branch = ref;
                  failed.forgeType = src.forgeType;
                  failed.slug = SnippetRegistry::extractSlugFromFileName(relPath);
                  failed.valid = false;
                  failed.selected = false;
                  failed.errorMessage = rawReply->errorString();
                  sharedDiscovered->append(std::move(failed));
                }

                if (--(*remaining) == 0) {
                  finalizeDiscoveredPreview(src, ref, std::move(*sharedDiscovered),
                                            tr("No valid TOML snippet files found in Gist."));
                }
              });
    }
  });
}

void SnippetPackImporter::startForgeTreeApiFetch(const ResolvedSnippetSource& src,
                                                 const QString& ref) {
  if (!ref.trimmed().isEmpty()) {
    fetchForgeTreePaths(src, ref.trimmed());
    return;
  }

  emit statusMessage(tr("Resolving default branch via %1 API...").arg(src.forgeType.toUpper()));
  const bool isGh = (src.forgeType == QLatin1String("github"));
  QNetworkReply* reply = m_nam->get(makeForgeRequest(src.repoDefaultBranchApiUrl, isGh));
  m_activeReplies.append(reply);
  const uint64_t gen = m_fetchGeneration;

  connect(reply, &QNetworkReply::finished, this, [this, reply, gen, src]() {
    reply->deleteLater();
    m_activeReplies.removeAll(reply);
    if (gen != m_fetchGeneration) return;

    if (reply->error() != QNetworkReply::NoError) {
      // Fallback transparently to shallow git clone (handles rate limits or private SSH/HTTPS repos).
      startGitShallowClone(src, src.fetchUrl, QString());
      return;
    }
    const QJsonObject obj = QJsonDocument::fromJson(reply->readAll()).object();
    QString branch = obj.value(QStringLiteral("default_branch")).toString().trimmed();
    if (branch.isEmpty()) branch = QStringLiteral("main");
    fetchForgeTreePaths(src, branch);
  });
}

void SnippetPackImporter::fetchForgeTreePaths(const ResolvedSnippetSource& src,
                                              const QString& branch) {
  QString treeUrl = src.repoApiTreeUrl;
  treeUrl.replace(QStringLiteral("{branch}"),
                  QString::fromUtf8(QUrl::toPercentEncoding(branch)));
  emit statusMessage(tr("Scanning %1 repository tree (%2)...").arg(src.forgeType.toUpper(), branch));

  const bool isGh = (src.forgeType == QLatin1String("github"));
  QNetworkReply* reply = m_nam->get(makeForgeRequest(treeUrl, isGh));
  m_activeReplies.append(reply);
  const uint64_t gen = m_fetchGeneration;

  connect(reply, &QNetworkReply::finished, this, [this, reply, gen, src, branch]() {
    reply->deleteLater();
    m_activeReplies.removeAll(reply);
    if (gen != m_fetchGeneration) return;

    if (reply->error() != QNetworkReply::NoError) {
      startGitShallowClone(src, src.fetchUrl, branch);
      return;
    }

    const QStringList relPaths =
        parseForgeTreeApiJson(reply->readAll(), src.forgeType, src.subDirectory);
    if (relPaths.isEmpty()) {
      finalizeDiscoveredPreview(
          src, branch, {},
          tr("No snippets-*.toml or snippets.toml files found in repository (%1).").arg(branch));
      return;
    }

    QStringList rawUrls;
    rawUrls.reserve(relPaths.size());
    for (const QString& rel : relPaths) {
      rawUrls.append(buildRawFileUrl(src.rawUrlTemplate, branch, rel));
    }
    fetchRawFilesInParallel(src, branch, relPaths, rawUrls);
  });
}

void SnippetPackImporter::fetchRawFilesInParallel(const ResolvedSnippetSource& src,
                                                  const QString& branch,
                                                  const QStringList& relativePaths,
                                                  const QStringList& rawUrls) {
  emit statusMessage(
      tr("Downloading %1 discovered snippet pack(s)...").arg(relativePaths.size()));

  const uint64_t gen = m_fetchGeneration;
  auto results = std::make_shared<QVector<DiscoveredSnippetPack>>(relativePaths.size());
  auto remaining = std::make_shared<int>(relativePaths.size());

  for (int i = 0; i < relativePaths.size(); ++i) {
    const QString relPath = relativePaths[i];
    const QString rawUrl = rawUrls[i];
    QNetworkReply* reply = m_nam->get(makeForgeRequest(rawUrl));
    m_activeReplies.append(reply);

    connect(reply, &QNetworkReply::finished, this,
            [this, reply, gen, i, src, branch, relPath, rawUrl, results, remaining]() {
              reply->deleteLater();
              m_activeReplies.removeAll(reply);
              if (gen != m_fetchGeneration) return;

              if (reply->error() == QNetworkReply::NoError) {
                (*results)[i] = parseDiscoveredEntry(
                    relPath, rawUrl, QString::fromUtf8(reply->readAll()), src, branch);
              } else {
                DiscoveredSnippetPack failed;
                failed.relativePath = relPath;
                failed.rawUrl = rawUrl;
                failed.sourceRepoUrl = src.originalUrl;
                failed.branch = branch;
                failed.forgeType = src.forgeType;
                failed.slug = SnippetRegistry::extractSlugFromFileName(relPath);
                failed.valid = false;
                failed.selected = false;
                failed.errorMessage = tr("HTTP %1").arg(reply->errorString());
                (*results)[i] = std::move(failed);
              }

              if (--(*remaining) == 0) {
                finalizeDiscoveredPreview(
                    src, branch, std::move(*results),
                    tr("None of the discovered TOML files contained valid snippet packs."));
              }
            });
  }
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
  QStringList args = git::gitSafeClonePrefixArgs(false);
  args << QStringLiteral("clone") << QStringLiteral("--depth") << QStringLiteral("1")
       << QStringLiteral("--single-branch");
  if (!ref.isEmpty()) {
    if (!git::isValidGitRefOrSha(ref)) {
      SnippetImportPreviewResult res;
      res.source = src;
      res.effectiveRef = ref;
      res.error = tr("Invalid Git ref: %1").arg(ref);
      finishWithResult(std::move(res));
      return;
    }
    args << QStringLiteral("--branch") << ref;
  }
  args << QStringLiteral("--") << cloneUrl << destDir;

  emit statusMessage(tr("Cloning %1...").arg(cloneUrl));
  m_gitProcess = new QProcess(this);
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  git::applySafeGitEnvironment(env, true);
  m_gitProcess->setProcessEnvironment(env);

  const uint64_t gen = m_fetchGeneration;
  git::attachGitProcessTimeout(m_gitProcess, 30000, [this, gen, src, ref]() {
    m_gitProcess = nullptr;
    if (gen != m_fetchGeneration) return;
    SnippetImportPreviewResult res;
    res.source = src;
    res.effectiveRef = ref;
    res.error = tr("git clone timed out after 30 seconds.");
    finishWithResult(std::move(res));
  });
  connect(m_gitProcess, &QProcess::errorOccurred, this,
          [this, gen, src, ref](QProcess::ProcessError err) {
            if (err != QProcess::FailedToStart) return;
            const QString msg = m_gitProcess ? m_gitProcess->errorString() : QString();
            if (m_gitProcess) {
              git::terminateGitProcessSafely(m_gitProcess);
              m_gitProcess = nullptr;
            }
            if (gen != m_fetchGeneration) return;
            SnippetImportPreviewResult res;
            res.source = src;
            res.effectiveRef = ref;
            res.error = tr("Failed to start git clone: %1").arg(msg);
            finishWithResult(std::move(res));
          });
  connect(m_gitProcess, &QProcess::finished, this,
          [this, gen, src, ref, destDir](int exitCode, QProcess::ExitStatus status) {
            const QString errOut =
                m_gitProcess ? QString::fromUtf8(m_gitProcess->readAllStandardError()).trimmed()
                             : QString();
            if (m_gitProcess) {
              git::terminateGitProcessSafely(m_gitProcess);
              m_gitProcess = nullptr;
            }
            if (gen != m_fetchGeneration) return;

            if (status != QProcess::NormalExit || exitCode != 0) {
              SnippetImportPreviewResult res;
              res.source = src;
              res.effectiveRef = ref;
              res.error = tr("git clone failed: %1")
                              .arg(errOut.isEmpty() ? QString::number(exitCode) : errOut);
              finishWithResult(std::move(res));
              return;
            }

            auto discovered = scanDirectoryForDiscoveredPacks(
                destDir, src.subDirectory, src, ref, m_activeWorkspaceRoot);
            finalizeDiscoveredPreview(
                src, ref, std::move(discovered),
                tr("Repository cloned, but no valid snippets-*.toml or snippets.toml files were found."));
          });

  m_gitProcess->start(QStringLiteral("git"), args);
}

void SnippetPackImporter::finalizeDiscoveredPreview(ResolvedSnippetSource src,
                                                    const QString& effectiveRef,
                                                    QVector<DiscoveredSnippetPack> discovered,
                                                    const QString& emptyError) {
  disambiguatePackSlugs(discovered);
  annotateInstalledStatus(discovered, m_activeWorkspaceRoot);

  SnippetImportPreviewResult res;
  res.source = std::move(src);
  res.effectiveRef = effectiveRef;

  QStringList invalidErrors;
  for (const auto& d : discovered) {
    if (d.valid) {
      res.packs.append(d.document);
    } else if (!d.errorMessage.isEmpty()) {
      invalidErrors.append(QStringLiteral("%1: %2").arg(d.relativePath, d.errorMessage));
    }
  }
  res.discoveredPacks = std::move(discovered);
  res.success = !res.packs.isEmpty();
  if (!res.success) {
    res.error = invalidErrors.isEmpty() ? emptyError : invalidErrors.join(QStringLiteral("; "));
  }
  finishWithResult(std::move(res));
}

void SnippetPackImporter::finishWithResult(SnippetImportPreviewResult result) {
  m_running = false;
  m_tempDir.reset();
  emit previewReady(result);
}

}  // namespace gridlock::core::editor
