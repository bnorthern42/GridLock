/**
 * @file GitPowerOpsHistoryExtras.cpp
 * @brief Rerere, commit/history operations, blame ignore-revs, signatures, bundles, archives,
 *        submodules, and Git LFS status for GitPowerOpsService.
 */

#include "GitPowerOpsService.hpp"

#include <QDir>
#include <QFileInfo>

namespace gridlock::core::git {

// ---------------------------------------------------------------------------
// 5. Rerere
// ---------------------------------------------------------------------------

uint64_t GitPowerOpsService::rerereStatus(const QString& repoRoot) {
  return launchGit(repoRoot, QStringLiteral("rerere-status"),
                   {QStringLiteral("rerere"), QStringLiteral("status")},
                   [this](const GitOpResult& r) {
                     emit rerereOutputReady(r.requestId, QStringLiteral("status"), r.stdoutText, r);
                   });
}

uint64_t GitPowerOpsService::rerereDiff(const QString& repoRoot) {
  return launchGit(repoRoot, QStringLiteral("rerere-diff"),
                   {QStringLiteral("rerere"), QStringLiteral("diff")},
                   [this](const GitOpResult& r) {
                     emit rerereOutputReady(r.requestId, QStringLiteral("diff"), r.stdoutText, r);
                   });
}

uint64_t GitPowerOpsService::rerereGc(const QString& repoRoot) {
  return launchGit(repoRoot, QStringLiteral("rerere-gc"),
                   {QStringLiteral("rerere"), QStringLiteral("gc")},
                   [this](const GitOpResult& r) {
                     emit rerereOutputReady(r.requestId, QStringLiteral("gc"), r.stdoutText, r);
                   });
}

uint64_t GitPowerOpsService::rerereForget(const QString& repoRoot, const QString& pathspec) {
  const QString cleanPath = pathspec.trimmed();
  if (cleanPath.isEmpty()) {
    return failAsync(QStringLiteral("rerere-forget"), tr("Pathspec cannot be empty"),
                     [this](const GitOpResult& r) {
                       emit rerereOutputReady(r.requestId, QStringLiteral("forget"), QString(), r);
                     });
  }
  return launchGit(repoRoot, QStringLiteral("rerere-forget"),
                   {QStringLiteral("rerere"), QStringLiteral("forget"), QStringLiteral("--"), cleanPath},
                   [this](const GitOpResult& r) {
                     emit rerereOutputReady(r.requestId, QStringLiteral("forget"), r.stdoutText, r);
                   });
}

// ---------------------------------------------------------------------------
// 6. Commit & History Ops
// ---------------------------------------------------------------------------

uint64_t GitPowerOpsService::commitAmend(const QString& repoRoot,
                                         const QString& message,
                                         bool noEdit,
                                         bool noVerify) {
  QStringList args = {QStringLiteral("commit"), QStringLiteral("--amend")};
  if (noVerify) args << QStringLiteral("--no-verify");
  QByteArray payload;
  if (noEdit || message.isEmpty()) {
    args << QStringLiteral("--no-edit");
  } else {
    args << QStringLiteral("-F") << QStringLiteral("-");
    payload = message.toUtf8();
  }
  return launchGit(repoRoot, QStringLiteral("commit-amend"), args, {}, payload);
}

uint64_t GitPowerOpsService::commitFixup(const QString& repoRoot, const QString& targetCommit, bool noVerify) {
  if (!isSafeRevisionToken(targetCommit)) {
    return failAsync(QStringLiteral("commit-fixup"), tr("Invalid fixup target commit: %1").arg(targetCommit));
  }
  QStringList args = {QStringLiteral("commit"), QStringLiteral("--fixup=%1").arg(targetCommit.trimmed())};
  if (noVerify) args << QStringLiteral("--no-verify");
  return launchGit(repoRoot, QStringLiteral("commit-fixup"), args);
}

uint64_t GitPowerOpsService::rebaseAutosquash(const QString& repoRoot, const QString& upstream) {
  if (!isSafeRevisionToken(upstream)) {
    return failAsync(QStringLiteral("rebase-autosquash"), tr("Invalid upstream revision: %1").arg(upstream));
  }
  const QStringList args = {QStringLiteral("rebase"), QStringLiteral("-i"),
                            QStringLiteral("--autosquash"), upstream.trimmed()};
  const QMap<QString, QString> extraEnv = {
      {QStringLiteral("GIT_SEQUENCE_EDITOR"), QStringLiteral("true")},
      {QStringLiteral("GIT_EDITOR"), QStringLiteral("true")},
  };
  return launchGit(repoRoot, QStringLiteral("rebase-autosquash"), args, {}, {}, extraEnv);
}

uint64_t GitPowerOpsService::cherryPick(const QString& repoRoot, const QString& commit, bool noVerify) {
  if (!isSafeRevisionToken(commit)) {
    return failAsync(QStringLiteral("cherry-pick"), tr("Invalid commit for cherry-pick: %1").arg(commit));
  }
  QStringList args = {QStringLiteral("cherry-pick")};
  if (noVerify) args << QStringLiteral("--no-verify");
  args << commit.trimmed();
  return launchGit(repoRoot, QStringLiteral("cherry-pick"), args);
}

uint64_t GitPowerOpsService::revertCommit(const QString& repoRoot, const QString& commit, bool noVerify) {
  if (!isSafeRevisionToken(commit)) {
    return failAsync(QStringLiteral("revert"), tr("Invalid commit for revert: %1").arg(commit));
  }
  QStringList args = {QStringLiteral("revert"), QStringLiteral("--no-edit")};
  if (noVerify) args << QStringLiteral("--no-verify");
  args << commit.trimmed();
  return launchGit(repoRoot, QStringLiteral("revert"), args);
}

uint64_t GitPowerOpsService::rebaseOnto(const QString& repoRoot,
                                        const QString& newBase,
                                        const QString& upstream,
                                        const QString& branch) {
  if (!isSafeRevisionToken(newBase) || !isSafeRevisionToken(upstream)) {
    return failAsync(QStringLiteral("rebase-onto"), tr("Invalid newBase or upstream revision"));
  }
  QStringList args = {QStringLiteral("rebase"), QStringLiteral("--onto"),
                      newBase.trimmed(), upstream.trimmed()};
  if (!branch.trimmed().isEmpty()) {
    if (!isSafeRevisionToken(branch)) {
      return failAsync(QStringLiteral("rebase-onto"), tr("Invalid branch revision: %1").arg(branch));
    }
    args << branch.trimmed();
  }
  return launchGit(repoRoot, QStringLiteral("rebase-onto"), args);
}

// ---------------------------------------------------------------------------
// 7. Extras
// ---------------------------------------------------------------------------

uint64_t GitPowerOpsService::blameWithIgnoreRevs(const QString& repoRoot,
                                                 const QString& filePath,
                                                 const QString& ignoreRevsFile) {
  const QString cleanFile = filePath.trimmed();
  if (cleanFile.isEmpty()) {
    return failAsync(QStringLiteral("blame-ignore-revs"), tr("Target file path cannot be empty"));
  }
  QStringList args = {QStringLiteral("blame"), QStringLiteral("--porcelain")};
  const QString revsFile = ignoreRevsFile.trimmed().isEmpty()
                               ? detectBlameIgnoreRevsFile(repoRoot)
                               : ignoreRevsFile.trimmed();
  if (!revsFile.isEmpty() && QFileInfo::exists(revsFile)) {
    args << QStringLiteral("--ignore-revs-file=%1").arg(revsFile);
  }
  args << QStringLiteral("--") << cleanFile;
  return launchGit(repoRoot, QStringLiteral("blame-ignore-revs"), args);
}

uint64_t GitPowerOpsService::bundleCreate(const QString& repoRoot,
                                          const QString& outputFile,
                                          const QStringList& revListArgs) {
  const QString cleanOut = outputFile.trimmed();
  if (cleanOut.isEmpty() || cleanOut.startsWith(QLatin1Char('-'))) {
    return failAsync(QStringLiteral("bundle-create"), tr("Invalid bundle output path: %1").arg(outputFile));
  }
  QStringList args = {QStringLiteral("bundle"), QStringLiteral("create"), cleanOut};
  if (revListArgs.isEmpty()) {
    args << QStringLiteral("--all");
  } else {
    for (const QString& tok : revListArgs) {
      const QString t = tok.trimmed();
      if (t.isEmpty()) continue;
      if (t != QLatin1String("--all") && !isSafeRevisionToken(t)) {
        return failAsync(QStringLiteral("bundle-create"), tr("Invalid bundle rev-list token: %1").arg(tok));
      }
      args << t;
    }
  }
  return launchGit(repoRoot, QStringLiteral("bundle-create"), args);
}

uint64_t GitPowerOpsService::bundleVerify(const QString& repoRoot, const QString& bundleFile) {
  const QString cleanIn = bundleFile.trimmed();
  if (cleanIn.isEmpty() || cleanIn.startsWith(QLatin1Char('-'))) {
    return failAsync(QStringLiteral("bundle-verify"), tr("Invalid bundle path: %1").arg(bundleFile));
  }
  return launchGit(repoRoot, QStringLiteral("bundle-verify"),
                   {QStringLiteral("bundle"), QStringLiteral("verify"), cleanIn});
}

uint64_t GitPowerOpsService::archiveExport(const QString& repoRoot,
                                           const QString& treeIsh,
                                           const QString& outputFile,
                                           const QString& format) {
  const QString cleanOut = outputFile.trimmed();
  if (!isSafeRevisionToken(treeIsh) || cleanOut.isEmpty() || cleanOut.startsWith(QLatin1Char('-'))) {
    return failAsync(QStringLiteral("archive"), tr("Invalid tree-ish or archive output path"));
  }
  QStringList args = {QStringLiteral("archive")};
  if (!format.trimmed().isEmpty()) {
    const QString fmt = format.trimmed();
    if (fmt.startsWith(QLatin1Char('-'))) {
      return failAsync(QStringLiteral("archive"), tr("Invalid archive format: %1").arg(format));
    }
    args << QStringLiteral("--format=%1").arg(fmt);
  }
  args << QStringLiteral("--output=%1").arg(cleanOut) << treeIsh.trimmed();
  return launchGit(repoRoot, QStringLiteral("archive"), args);
}

uint64_t GitPowerOpsService::inspectCommitSignature(const QString& repoRoot, const QString& commit) {
  const QString cleanCommit = commit.trimmed().isEmpty() ? QStringLiteral("HEAD") : commit.trimmed();
  if (!isSafeRevisionToken(cleanCommit)) {
    return failAsync(QStringLiteral("signature"), tr("Invalid commit: %1").arg(commit),
                     [this](const GitOpResult& r) { emit signatureInspected(r.requestId, {}, r); });
  }
  const QStringList args = {QStringLiteral("log"), QStringLiteral("-1"),
                            QStringLiteral("--format=%H%x1f%G?%x1f%GS"), cleanCommit};
  return launchGit(repoRoot, QStringLiteral("signature"), args, [this](const GitOpResult& r) {
    emit signatureInspected(r.requestId, r.ok ? parseSignatureOutput(r.stdoutText) : GitSignatureInfo{}, r);
  });
}

uint64_t GitPowerOpsService::submoduleStatus(const QString& repoRoot) {
  return launchGit(repoRoot, QStringLiteral("submodule-status"),
                   {QStringLiteral("submodule"), QStringLiteral("status")},
                   [this](const GitOpResult& r) {
                     emit submodulesListed(
                         r.requestId, r.ok ? parseSubmoduleStatusOutput(r.stdoutText) : QVector<GitSubmoduleEntry>{}, r);
                   });
}

uint64_t GitPowerOpsService::lfsStatus(const QString& repoRoot) {
  return launchGit(repoRoot, QStringLiteral("lfs-status"),
                   {QStringLiteral("lfs"), QStringLiteral("version")},
                   [this, repoRoot](const GitOpResult& r) {
                     GitLfsStatus st;
                     st.available = r.ok && !r.stdoutText.trimmed().isEmpty();
                     st.version = r.stdoutText.trimmed();
                     if (st.available) {
                       const QFileInfo ga(QDir(repoRoot).filePath(QStringLiteral(".gitattributes")));
                       if (ga.exists()) {
                         QFile f(ga.absoluteFilePath());
                         if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
                           while (!f.atEnd()) {
                             const QString ln = QString::fromUtf8(f.readLine()).trimmed();
                             if (ln.contains(QStringLiteral("filter=lfs"))) {
                               const QString pat = ln.section(QLatin1Char(' '), 0, 0);
                               if (!pat.isEmpty()) st.trackedPatterns << pat;
                             }
                           }
                         }
                       }
                     }
                     emit lfsStatusReady(r.requestId, st, r);
                   });
}

}  // namespace gridlock::core::git
