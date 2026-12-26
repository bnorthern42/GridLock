/**
 * @file ProjectFileSnapshot.cpp
 * @brief Implementation of real-disk and virtual-tree `ProjectFileSnapshot` plus default
 *        `IBuildSystemProvider` virtual hooks.
 */

#include "IBuildSystemProvider.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>

namespace gridlock::core {

namespace {

QString cleanDiskPath(const QString& raw) {
  const QString trimmed = raw.trimmed();
  if (trimmed.isEmpty()) return {};
  const QFileInfo fi(trimmed);
  if (fi.exists() && !fi.canonicalFilePath().isEmpty()) {
    return QDir::cleanPath(fi.canonicalFilePath());
  }
  const QFileInfo parentFi(fi.absolutePath());
  if (parentFi.exists() && !parentFi.canonicalFilePath().isEmpty() && !fi.fileName().isEmpty()) {
    return QDir::cleanPath(QDir(parentFi.canonicalFilePath()).filePath(fi.fileName()));
  }
  return QDir::cleanPath(fi.absoluteFilePath());
}

QString cleanVirtualPath(const QString& raw, const QString& root) {
  QString trimmed = raw.trimmed();
  if (trimmed.isEmpty()) return {};
  trimmed.replace(QLatin1Char('\\'), QLatin1Char('/'));
  if (!trimmed.startsWith(QLatin1Char('/')) && !root.isEmpty()) {
    trimmed = root + QLatin1Char('/') + trimmed;
  }
  return QDir::cleanPath(trimmed);
}

QString parentVirtualDir(const QString& path) {
  const QString clean = QDir::cleanPath(path);
  const int slash = clean.lastIndexOf(QLatin1Char('/'));
  if (slash < 0) return {};
  if (slash == 0) return QStringLiteral("/");
  return clean.left(slash);
}

}  // namespace

ProjectFileSnapshot ProjectFileSnapshot::fromDisk(const QString& targetPath,
                                                  const QString& workspaceRoot) {
  ProjectFileSnapshot snap;
  snap.m_isVirtual = false;
  snap.m_workspaceRoot = workspaceRoot.trimmed().isEmpty() ? QString() : cleanDiskPath(workspaceRoot);
  snap.m_targetPath = targetPath.trimmed().isEmpty()
                          ? (!snap.m_workspaceRoot.isEmpty() ? snap.m_workspaceRoot : cleanDiskPath(QDir::currentPath()))
                          : cleanDiskPath(targetPath);
  return snap;
}

ProjectFileSnapshot ProjectFileSnapshot::fromVirtualFiles(
    const QString& workspaceRoot,
    const QString& targetPath,
    const QStringList& relativeFiles,
    const QHash<QString, QString>& contents) {
  ProjectFileSnapshot snap;
  snap.m_isVirtual = true;
  snap.m_workspaceRoot = cleanVirtualPath(workspaceRoot.trimmed().isEmpty() ? QStringLiteral("/ws") : workspaceRoot,
                                          QString());
  snap.m_dirs.insert(snap.m_workspaceRoot);
  {
    QString cur = snap.m_workspaceRoot;
    while (!cur.isEmpty() && cur != QLatin1String("/")) {
      snap.m_dirs.insert(cur);
      const QString up = parentVirtualDir(cur);
      if (up.isEmpty() || up == cur) break;
      cur = up;
    }
    snap.m_dirs.insert(QStringLiteral("/"));
  }

  for (const QString& raw : relativeFiles) {
    const QString norm = cleanVirtualPath(raw, snap.m_workspaceRoot);
    if (norm.isEmpty()) continue;
    snap.m_files.insert(norm);
    QString dir = parentVirtualDir(norm);
    while (!dir.isEmpty()) {
      if (snap.m_dirs.contains(dir)) break;
      snap.m_dirs.insert(dir);
      if (dir == QLatin1String("/")) break;
      const QString up = parentVirtualDir(dir);
      if (up.isEmpty() || up == dir) break;
      dir = up;
    }
  }

  for (auto it = contents.constBegin(); it != contents.constEnd(); ++it) {
    const QString norm = cleanVirtualPath(it.key(), snap.m_workspaceRoot);
    if (!norm.isEmpty()) {
      snap.m_fileContents.insert(norm, it.value());
      if (!snap.m_files.contains(norm)) {
        snap.m_files.insert(norm);
        QString dir = parentVirtualDir(norm);
        while (!dir.isEmpty()) {
          if (snap.m_dirs.contains(dir)) break;
          snap.m_dirs.insert(dir);
          if (dir == QLatin1String("/")) break;
          const QString up = parentVirtualDir(dir);
          if (up.isEmpty() || up == dir) break;
          dir = up;
        }
      }
    }
  }

  snap.m_targetPath = targetPath.trimmed().isEmpty()
                          ? snap.m_workspaceRoot
                          : cleanVirtualPath(targetPath, snap.m_workspaceRoot);
  return snap;
}

QString ProjectFileSnapshot::normalizePath(const QString& path) const {
  if (m_isVirtual) return cleanVirtualPath(path, m_workspaceRoot);
  return cleanDiskPath(path);
}

bool ProjectFileSnapshot::exists(const QString& path) const {
  const QString norm = normalizePath(path);
  if (norm.isEmpty()) return false;
  if (m_isVirtual) return m_files.contains(norm) || m_dirs.contains(norm);
  return QFileInfo::exists(norm);
}

bool ProjectFileSnapshot::isFile(const QString& path) const {
  const QString norm = normalizePath(path);
  if (norm.isEmpty()) return false;
  if (m_isVirtual) return m_files.contains(norm);
  const QFileInfo fi(norm);
  return fi.exists() && fi.isFile();
}

bool ProjectFileSnapshot::isDir(const QString& path) const {
  const QString norm = normalizePath(path);
  if (norm.isEmpty()) return false;
  if (m_isVirtual) return m_dirs.contains(norm);
  const QFileInfo fi(norm);
  return fi.exists() && fi.isDir();
}

bool ProjectFileSnapshot::dirHasFile(const QString& dirPath, const QString& fileName) const {
  const QString normDir = normalizePath(dirPath);
  if (normDir.isEmpty() || fileName.trimmed().isEmpty()) return false;
  const QString candidate = QDir::cleanPath(normDir + QLatin1Char('/') + fileName);
  return isFile(candidate);
}

bool ProjectFileSnapshot::dirHasExtension(const QString& dirPath, const QString& extLower) const {
  const QString normDir = normalizePath(dirPath);
  const QString cleanExt = extLower.trimmed().toLower();
  if (normDir.isEmpty() || cleanExt.isEmpty()) return false;
  const QString suffix = QLatin1Char('.') + cleanExt;
  if (m_isVirtual) {
    const QString prefix = normDir.endsWith(QLatin1Char('/')) ? normDir : (normDir + QLatin1Char('/'));
    for (const QString& f : m_files) {
      if (!f.startsWith(prefix)) continue;
      const QString rel = f.mid(prefix.size());
      if (!rel.contains(QLatin1Char('/')) && rel.endsWith(suffix, Qt::CaseInsensitive)) {
        return true;
      }
    }
    return false;
  }
  const QDir d(normDir);
  if (!d.exists()) return false;
  return !d.entryList({QStringLiteral("*.") + cleanExt}, QDir::Files | QDir::NoDotAndDotDot).isEmpty();
}

QString ProjectFileSnapshot::readHeadText(const QString& filePath, qsizetype maxBytes) const {
  const QString norm = normalizePath(filePath);
  if (norm.isEmpty()) return {};
  if (m_isVirtual) {
    return m_fileContents.value(norm).left(maxBytes);
  }
  QFile f(norm);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return {};
  return QString::fromUtf8(f.read(maxBytes));
}

QString ProjectFileSnapshot::leafDirectory(const QString& path) const {
  const QString norm = normalizePath(path);
  if (norm.isEmpty()) return {};
  if (isDir(norm)) return norm;
  if (isFile(norm)) return parentVirtualDir(norm);
  // Path does not exist yet: infer directory vs file from suffix or parent existence.
  const QFileInfo fi(norm);
  if (!fi.suffix().isEmpty()) return parentVirtualDir(norm);
  return norm;
}

QStringList ProjectFileSnapshot::ancestorChain(const QString& startPath,
                                               const QString& boundRoot) const {
  const QString leaf = leafDirectory(startPath);
  const QString bound = boundRoot.trimmed().isEmpty() ? m_workspaceRoot : normalizePath(boundRoot);
  QStringList chain;
  if (leaf.isEmpty()) {
    if (!bound.isEmpty()) chain.append(bound);
    return chain;
  }
  if (bound.isEmpty()) {
    QString cur = leaf;
    for (int depth = 0; depth < 64; ++depth) {
      chain.append(cur);
      if (cur == QLatin1String("/")) break;
      const QString up = parentVirtualDir(cur);
      if (up.isEmpty() || up == cur) break;
      cur = up;
    }
    return chain;
  }
  const bool insideBound =
      (leaf == bound || leaf.startsWith(bound + QLatin1Char('/')) || bound == QLatin1String("/"));
  if (insideBound) {
    QString cur = leaf;
    for (int depth = 0; depth < 64; ++depth) {
      chain.append(cur);
      if (cur == bound) break;
      const QString up = parentVirtualDir(cur);
      if (up.isEmpty() || up == cur) break;
      cur = up;
    }
  } else {
    chain.append(leaf);
    if (!bound.isEmpty() && bound != leaf) chain.append(bound);
  }
  return chain;
}

QString IBuildSystemProvider::resolveRoot(const QString& startPath,
                                          const ProjectFileSnapshot& snapshot) const {
  const QStringList chain = snapshot.ancestorChain(startPath, snapshot.workspaceRoot());
  for (const QString& dir : chain) {
    const BuildDetectionMatch m = detect(dir, snapshot);
    if (m.matched && !m.projectRoot.isEmpty()) {
      return m.projectRoot;
    }
  }
  return {};
}

QString IBuildSystemProvider::resolveBuildDirectory(const QString& projectRoot,
                                                    const QString& configuredBuildDir) const {
  const QString trimmed = configuredBuildDir.trimmed();
  if (!trimmed.isEmpty()) {
    return QDir::cleanPath(QDir::isAbsolutePath(trimmed) ? trimmed : QDir(projectRoot).filePath(trimmed));
  }
  return QDir::cleanPath(projectRoot);
}

std::shared_ptr<process::ProcessHandle> IBuildSystemProvider::probeToolsAsync(
    process::IProcessRunner& runner,
    const BuildContext& ctx,
    std::function<void(ToolProbeResult)> onDone) const {
  Q_UNUSED(runner);
  Q_UNUSED(ctx);
  if (onDone) {
    ToolProbeResult res;
    res.ok = true;
    res.available = true;
    res.providerId = id();
    res.toolName = displayName();
    onDone(std::move(res));
  }
  return std::make_shared<process::ProcessHandle>();
}

}  // namespace gridlock::core
