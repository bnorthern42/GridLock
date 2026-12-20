/**
 * @file GitWorkflowRemotesTags.cpp
 * @brief Async Tag, Remote, Fetch/Pull/Push, and Inspection (shortlog, describe, range-diff, grep) methods.
 */

#include "GitWorkflowService.hpp"

namespace gridlock::core::git {

namespace {

constexpr QChar kFieldSep = QChar(0x1f);

bool hasUnsafeControlChars(const QString& s) {
  for (const QChar c : s) {
    if (c.unicode() < 0x20 || c.unicode() == 0x7f) return true;
  }
  return false;
}

}  // namespace

// --- 3. Tags & Remotes ---

uint64_t GitWorkflowService::listTags(const QString& repoRoot) {
  const QStringList args = {
      QStringLiteral("tag"),
      QStringLiteral("-l"),
      QStringLiteral("--sort=-creatordate"),
      QStringLiteral("--format=%(refname:short)%1%(objectname:short)%1%(creatordate:short)%1%(contents:subject)")
          .arg(kFieldSep),
  };
  return launchGit(repoRoot, QStringLiteral("tag-list"), args, [this](GitWorkflowOpResult& res) {
    const auto list = res.ok ? parseTagOutput(res.stdoutText) : QVector<GitTagEntry>{};
    emit tagsListed(res.requestId, list, res);
  });
}

uint64_t GitWorkflowService::createTag(const QString& repoRoot,
                                       const QString& tagName,
                                       const QString& targetRef,
                                       bool annotated,
                                       const QString& message,
                                       bool signedTag) {
  const QString cleanTag = tagName.trimmed();
  if (!isSafeRefName(cleanTag)) {
    return failAsync(QStringLiteral("tag-create"), tr("Invalid tag name: %1").arg(cleanTag));
  }
  QStringList args = {QStringLiteral("tag")};
  if (signedTag) {
    args << QStringLiteral("-s") << QStringLiteral("-m")
         << (message.trimmed().isEmpty() ? cleanTag : message);
  } else if (annotated) {
    args << QStringLiteral("-a") << QStringLiteral("-m")
         << (message.trimmed().isEmpty() ? cleanTag : message);
  }
  args << QStringLiteral("--") << cleanTag;
  if (!targetRef.trimmed().isEmpty()) {
    if (!isSafeRefName(targetRef)) {
      return failAsync(QStringLiteral("tag-create"), tr("Invalid tag target ref: %1").arg(targetRef));
    }
    args << targetRef.trimmed();
  }
  return launchGit(repoRoot, QStringLiteral("tag-create"), args);
}

uint64_t GitWorkflowService::deleteTag(const QString& repoRoot, const QString& tagName) {
  if (!isSafeRefName(tagName)) {
    return failAsync(QStringLiteral("tag-delete"), tr("Invalid tag name: %1").arg(tagName));
  }
  return launchGit(repoRoot, QStringLiteral("tag-delete"),
                   {QStringLiteral("tag"), QStringLiteral("-d"), QStringLiteral("--"), tagName.trimmed()});
}

uint64_t GitWorkflowService::pushTag(const QString& repoRoot,
                                     const QString& remote,
                                     const QString& tagName) {
  const QString rem = remote.trimmed().isEmpty() ? QStringLiteral("origin") : remote.trimmed();
  if (!isSafeRemoteName(rem) || !isSafeRefName(tagName)) {
    return failAsync(QStringLiteral("tag-push"), tr("Invalid remote or tag name."));
  }
  return launchGit(repoRoot, QStringLiteral("tag-push"),
                   {QStringLiteral("push"), QStringLiteral("--"), rem,
                    QStringLiteral("refs/tags/%1").arg(tagName.trimmed())});
}

uint64_t GitWorkflowService::listRemotes(const QString& repoRoot) {
  return launchGit(repoRoot, QStringLiteral("remote-list"),
                   {QStringLiteral("remote"), QStringLiteral("-v")},
                   [this](GitWorkflowOpResult& res) {
                     const auto list = res.ok ? parseRemoteOutput(res.stdoutText) : QVector<GitRemoteEntry>{};
                     emit remotesListed(res.requestId, list, res);
                   });
}

uint64_t GitWorkflowService::addRemote(const QString& repoRoot,
                                       const QString& name,
                                       const QString& url) {
  const QString cleanUrl = url.trimmed();
  if (!isSafeRemoteName(name) || cleanUrl.isEmpty() || cleanUrl.startsWith(QLatin1Char('-')) ||
      hasUnsafeControlChars(cleanUrl)) {
    return failAsync(QStringLiteral("remote-add"), tr("Invalid remote name or URL."));
  }
  return launchGit(repoRoot, QStringLiteral("remote-add"),
                   {QStringLiteral("remote"), QStringLiteral("add"), QStringLiteral("--"),
                    name.trimmed(), cleanUrl});
}

uint64_t GitWorkflowService::removeRemote(const QString& repoRoot, const QString& name) {
  if (!isSafeRemoteName(name)) {
    return failAsync(QStringLiteral("remote-remove"), tr("Invalid remote name: %1").arg(name));
  }
  return launchGit(repoRoot, QStringLiteral("remote-remove"),
                   {QStringLiteral("remote"), QStringLiteral("remove"), name.trimmed()});
}

uint64_t GitWorkflowService::renameRemote(const QString& repoRoot,
                                          const QString& oldName,
                                          const QString& newName) {
  if (!isSafeRemoteName(oldName) || !isSafeRemoteName(newName)) {
    return failAsync(QStringLiteral("remote-rename"), tr("Invalid remote name for rename."));
  }
  return launchGit(repoRoot, QStringLiteral("remote-rename"),
                   {QStringLiteral("remote"), QStringLiteral("rename"), oldName.trimmed(), newName.trimmed()});
}

uint64_t GitWorkflowService::setRemoteUrl(const QString& repoRoot,
                                          const QString& name,
                                          const QString& url) {
  const QString cleanUrl = url.trimmed();
  if (!isSafeRemoteName(name) || cleanUrl.isEmpty() || cleanUrl.startsWith(QLatin1Char('-')) ||
      hasUnsafeControlChars(cleanUrl)) {
    return failAsync(QStringLiteral("remote-set-url"), tr("Invalid remote name or URL."));
  }
  return launchGit(repoRoot, QStringLiteral("remote-set-url"),
                   {QStringLiteral("remote"), QStringLiteral("set-url"), name.trimmed(), cleanUrl});
}

uint64_t GitWorkflowService::pruneRemote(const QString& repoRoot, const QString& name) {
  const QString rem = name.trimmed().isEmpty() ? QStringLiteral("origin") : name.trimmed();
  if (!isSafeRemoteName(rem)) {
    return failAsync(QStringLiteral("remote-prune"), tr("Invalid remote name: %1").arg(rem));
  }
  return launchGit(repoRoot, QStringLiteral("remote-prune"),
                   {QStringLiteral("remote"), QStringLiteral("prune"), rem});
}

uint64_t GitWorkflowService::fetchRemote(const QString& repoRoot,
                                         const QString& remote,
                                         bool all,
                                         bool prune,
                                         bool tags) {
  QStringList args = {QStringLiteral("fetch")};
  if (all) args << QStringLiteral("--all");
  if (prune) args << QStringLiteral("--prune");
  if (tags) args << QStringLiteral("--tags");
  if (!all && !remote.trimmed().isEmpty()) {
    if (!isSafeRemoteName(remote)) {
      return failAsync(QStringLiteral("fetch"), tr("Invalid remote name: %1").arg(remote));
    }
    args << remote.trimmed();
  }
  return launchGit(repoRoot, QStringLiteral("fetch"), args);
}

uint64_t GitWorkflowService::pullRemote(const QString& repoRoot,
                                        const QString& remote,
                                        const QString& branch,
                                        bool ffOnly,
                                        bool rebase) {
  QStringList args = {QStringLiteral("pull")};
  if (ffOnly) args << QStringLiteral("--ff-only");
  if (rebase) args << QStringLiteral("--rebase");
  if (!remote.trimmed().isEmpty()) {
    if (!isSafeRemoteName(remote)) {
      return failAsync(QStringLiteral("pull"), tr("Invalid remote name: %1").arg(remote));
    }
    args << remote.trimmed();
    if (!branch.trimmed().isEmpty()) {
      if (!isSafeRefName(branch)) {
        return failAsync(QStringLiteral("pull"), tr("Invalid branch name: %1").arg(branch));
      }
      args << branch.trimmed();
    }
  }
  return launchGit(repoRoot, QStringLiteral("pull"), args);
}

uint64_t GitWorkflowService::pushRemote(const QString& repoRoot,
                                        const QString& remote,
                                        const QString& branch,
                                        bool setUpstream,
                                        bool forceWithLease,
                                        bool tags,
                                        bool deleteRemoteBranch) {
  QStringList args = {QStringLiteral("push")};
  if (setUpstream) args << QStringLiteral("--set-upstream");
  if (forceWithLease) args << QStringLiteral("--force-with-lease");
  if (tags) args << QStringLiteral("--tags");
  if (deleteRemoteBranch) args << QStringLiteral("--delete");
  const QString rem = remote.trimmed();
  if (!rem.isEmpty()) {
    if (!isSafeRemoteName(rem)) {
      return failAsync(QStringLiteral("push"), tr("Invalid remote name: %1").arg(rem));
    }
    args << rem;
    if (!branch.trimmed().isEmpty()) {
      if (!isSafeRefName(branch)) {
        return failAsync(QStringLiteral("push"), tr("Invalid branch name: %1").arg(branch));
      }
      args << branch.trimmed();
    }
  }
  return launchGit(repoRoot, QStringLiteral("push"), args);
}

// --- 4. Inspection ---

uint64_t GitWorkflowService::shortlogSummary(const QString& repoRoot, const QString& ref) {
  const QString cleanRef = ref.trimmed().isEmpty() ? QStringLiteral("HEAD") : ref.trimmed();
  if (!isSafeRefName(cleanRef)) {
    return failAsync(QStringLiteral("shortlog"), tr("Invalid ref: %1").arg(cleanRef),
                     [this](GitWorkflowOpResult& res) { emit shortlogReady(res.requestId, {}, res); });
  }
  return launchGit(repoRoot, QStringLiteral("shortlog"),
                   {QStringLiteral("shortlog"), QStringLiteral("-sn"), cleanRef},
                   [this](GitWorkflowOpResult& res) {
                     const auto entries = res.ok ? parseShortlogOutput(res.stdoutText)
                                                 : QVector<GitShortlogEntry>{};
                     emit shortlogReady(res.requestId, entries, res);
                   });
}

uint64_t GitWorkflowService::describeRef(const QString& repoRoot, const QString& ref) {
  const QString cleanRef = ref.trimmed().isEmpty() ? QStringLiteral("HEAD") : ref.trimmed();
  if (!isSafeRefName(cleanRef)) {
    return failAsync(QStringLiteral("describe"), tr("Invalid ref: %1").arg(cleanRef),
                     [this](GitWorkflowOpResult& res) { emit describeReady(res.requestId, QString(), res); });
  }
  return launchGit(repoRoot, QStringLiteral("describe"),
                   {QStringLiteral("describe"), QStringLiteral("--tags"), QStringLiteral("--always"), cleanRef},
                   [this](GitWorkflowOpResult& res) {
                     emit describeReady(res.requestId, res.ok ? res.stdoutText.trimmed() : QString(), res);
                   });
}

uint64_t GitWorkflowService::rangeDiff(const QString& repoRoot,
                                       const QString& rangeA,
                                       const QString& rangeB) {
  if (!isSafeRefName(rangeA) || !isSafeRefName(rangeB)) {
    return failAsync(QStringLiteral("range-diff"), tr("Invalid commit range for range-diff."),
                     [this](GitWorkflowOpResult& res) { emit rangeDiffReady(res.requestId, QString(), res); });
  }
  return launchGit(repoRoot, QStringLiteral("range-diff"),
                   {QStringLiteral("range-diff"), QStringLiteral("--no-color"),
                    rangeA.trimmed(), rangeB.trimmed()},
                   [this](GitWorkflowOpResult& res) {
                     emit rangeDiffReady(res.requestId, res.stdoutText, res);
                   });
}

uint64_t GitWorkflowService::grepSearch(const QString& repoRoot,
                                        const QString& pattern,
                                        const QString& ref,
                                        bool ignoreCase) {
  if (pattern.isEmpty()) {
    return failAsync(QStringLiteral("grep"), tr("Search pattern cannot be empty."),
                     [this](GitWorkflowOpResult& res) { emit grepResultsReady(res.requestId, {}, res); });
  }
  QStringList args = {QStringLiteral("grep"), QStringLiteral("-n"), QStringLiteral("-I"),
                      QStringLiteral("--no-color")};
  if (ignoreCase) args << QStringLiteral("-i");
  args << QStringLiteral("-e") << pattern;
  if (!ref.trimmed().isEmpty()) {
    if (!isSafeRefName(ref)) {
      return failAsync(QStringLiteral("grep"), tr("Invalid ref: %1").arg(ref),
                       [this](GitWorkflowOpResult& res) { emit grepResultsReady(res.requestId, {}, res); });
    }
    args << ref.trimmed();
  }
  return launchGit(repoRoot, QStringLiteral("grep"), args, [this](GitWorkflowOpResult& res) {
    // git grep exits 1 when zero matches found; treat clean empty match as ok.
    if (!res.ok && res.exitCode == 1 && res.stderrText.isEmpty()) {
      res.ok = true;
      res.errorMessage.clear();
    }
    const auto matches = res.ok ? parseGrepOutput(res.stdoutText) : QVector<GitGrepMatch>{};
    emit grepResultsReady(res.requestId, matches, res);
  });
}

}  // namespace gridlock::core::git
