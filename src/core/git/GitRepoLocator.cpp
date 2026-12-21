/**
 * @file GitRepoLocator.cpp
 * @brief Implementation of GitRepoLocator for unified Git repository detection and clone safety checks.
 */

#include "GitRepoLocator.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QObject>

namespace gridlock::core::git {

namespace {

QString canonicalOrAbsolute(const QFileInfo& fi) {
  const QString canon = fi.canonicalFilePath();
  return canon.isEmpty() ? QDir::cleanPath(fi.absoluteFilePath()) : canon;
}

QString resolveCommonGitDir(const QString& gitDir) {
  const QString commonDirFile = QDir(gitDir).filePath(QStringLiteral("commondir"));
  QFile f(commonDirFile);
  if (f.exists() && f.open(QIODevice::ReadOnly | QIODevice::Text)) {
    const QString raw = QString::fromUtf8(f.readLine()).trimmed();
    if (!raw.isEmpty()) {
      const QFileInfo target(QDir::isAbsolutePath(raw) ? raw : QDir(gitDir).filePath(raw));
      if (target.exists() && target.isDir()) {
        return canonicalOrAbsolute(target);
      }
    }
  }
  return gitDir;
}

QString resolveGitDirFromDotGit(const QDir& workTreeDir, const QFileInfo& dotGitInfo) {
  if (dotGitInfo.isDir()) {
    return canonicalOrAbsolute(dotGitInfo);
  }
  if (dotGitInfo.isFile()) {
    QFile f(dotGitInfo.absoluteFilePath());
    if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
      const QString firstLine = QString::fromUtf8(f.readLine()).trimmed();
      static const QString kPrefix = QStringLiteral("gitdir:");
      if (firstLine.startsWith(kPrefix, Qt::CaseInsensitive)) {
        const QString rawTarget = firstLine.mid(kPrefix.size()).trimmed();
        if (!rawTarget.isEmpty()) {
          const QFileInfo targetInfo(QDir::isAbsolutePath(rawTarget)
                                         ? rawTarget
                                         : workTreeDir.filePath(rawTarget));
          if (targetInfo.exists() && targetInfo.isDir()) {
            return canonicalOrAbsolute(targetInfo);
          }
        }
      }
    }
  }
  return {};
}

QString nearestExistingDirectory(const QString& path) {
  QFileInfo fi(path);
  QString current = QDir::cleanPath(fi.absoluteFilePath());
  for (int depth = 0; depth < 64 && !current.isEmpty(); ++depth) {
    QFileInfo curInfo(current);
    if (curInfo.exists()) {
      return curInfo.isDir() ? canonicalOrAbsolute(curInfo)
                             : canonicalOrAbsolute(QFileInfo(curInfo.absolutePath()));
    }
    const QString parent = QDir::cleanPath(curInfo.absolutePath());
    if (parent == current) break;
    current = parent;
  }
  return {};
}

}  // namespace

GitRepoInfo GitRepoLocator::locate(const QString& startPath) {
  GitRepoInfo info;
  const QString cleaned = startPath.trimmed();
  if (cleaned.isEmpty()) return info;

  const QFileInfo startInfo(cleaned);
  if (!startInfo.exists()) return info;

  QDir dir(startInfo.isDir() ? startInfo.absoluteFilePath() : startInfo.absolutePath());
  if (!dir.exists()) return info;

  for (int depth = 0; depth < 64; ++depth) {
    const QString dotGitPath = dir.filePath(QStringLiteral(".git"));
    const QFileInfo dotGitInfo(dotGitPath);
    if (dotGitInfo.exists()) {
      const QString resolvedGitDir = resolveGitDirFromDotGit(dir, dotGitInfo);
      if (!resolvedGitDir.isEmpty()) {
        info.valid = true;
        info.workTreeRoot = canonicalOrAbsolute(QFileInfo(dir.absolutePath()));
        info.gitDir = resolvedGitDir;
        info.commonGitDir = resolveCommonGitDir(resolvedGitDir);
        info.infoExcludePath = QDir(info.commonGitDir).filePath(QStringLiteral("info/exclude"));
        return info;
      }
    }
    if (!dir.cdUp()) break;
  }
  return info;
}

bool GitRepoLocator::isInsideRepository(const QString& path) {
  return locate(path).valid;
}

QString GitRepoLocator::findWorkTreeRoot(const QString& path) {
  return locate(path).workTreeRoot;
}

QString GitRepoLocator::resolveInfoExcludePath(const QString& path) {
  return locate(path).infoExcludePath;
}

CloneDestinationCheck GitRepoLocator::checkCloneDestination(const QString& destPath,
                                                            const QString& /*repoUrl*/) {
  CloneDestinationCheck res;
  const QString cleaned = destPath.trimmed();
  if (cleaned.isEmpty()) return res;

  const QFileInfo destInfo(cleaned);
  res.targetPath = QDir::cleanPath(destInfo.absoluteFilePath());

  // 1. Check whether destination or any existing ancestor is inside a Git repository.
  const QString probeDir = nearestExistingDirectory(res.targetPath);
  if (!probeDir.isEmpty()) {
    const GitRepoInfo enclosing = locate(probeDir);
    if (enclosing.valid) {
      res.hasConflict = true;
      res.insideExistingRepo = true;
      res.existingRepoRoot = enclosing.workTreeRoot;
    }
  }

  // 2. Check whether the destination itself already exists and is non-empty (or is a file).
  if (destInfo.exists()) {
    if (destInfo.isDir()) {
      const QDir dir(res.targetPath);
      const QStringList entries = dir.entryList(
          QDir::NoDotAndDotDot | QDir::AllEntries | QDir::Hidden | QDir::System);
      if (!entries.isEmpty()) {
        res.hasConflict = true;
        res.targetNonEmpty = true;
      }
      if (!res.insideExistingRepo && QFileInfo::exists(dir.filePath(QStringLiteral(".git")))) {
        res.hasConflict = true;
        res.insideExistingRepo = true;
        res.existingRepoRoot = canonicalOrAbsolute(destInfo);
      }
    } else {
      res.hasConflict = true;
      res.targetNonEmpty = true;
    }
  }

  if (res.insideExistingRepo && res.targetNonEmpty) {
    res.reason = QObject::tr(
        "The selected destination '%1' is non-empty and lies inside an existing Git repository (%2).")
                     .arg(res.targetPath, res.existingRepoRoot);
  } else if (res.insideExistingRepo) {
    res.reason = QObject::tr(
        "The selected destination '%1' is inside an existing Git repository (%2). "
        "Cloning here would create a nested repository.")
                     .arg(res.targetPath, res.existingRepoRoot);
  } else if (res.targetNonEmpty) {
    res.reason = QObject::tr(
        "The selected destination '%1' already exists and is not empty.")
                     .arg(res.targetPath);
  }
  return res;
}

}  // namespace gridlock::core::git
