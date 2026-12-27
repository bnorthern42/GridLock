/**
 * @file ProjectBuildFileResolver.cpp
 * @brief Dynamic QFileDialog build-file filter builder and safe project-root resolution
 *        backed by `BuildSystemRegistry`.
 */

#include "ProjectBuildFileResolver.hpp"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>

namespace gridlock::core {

namespace {

QString canonicalExistingDir(const QString& dirPath) {
  const QFileInfo fi(dirPath);
  if (!fi.exists() || !fi.isDir()) return {};
  return !fi.canonicalFilePath().isEmpty() ? QDir::cleanPath(fi.canonicalFilePath())
                                           : QDir::cleanPath(fi.absoluteFilePath());
}

bool markerMatchesFileName(const QString& marker, const QString& fileName) {
  const QString m = marker.trimmed();
  if (m.isEmpty() || fileName.isEmpty()) return false;
  if (!m.contains(QLatin1Char('*')) && !m.contains(QLatin1Char('?'))) {
    return fileName == m;
  }
  const QRegularExpression re(QRegularExpression::wildcardToRegularExpression(m));
  return re.match(fileName).hasMatch();
}

bool isFileConfinedToRoot(const QString& canonFile, const QString& canonRoot) {
  if (canonFile.isEmpty() || canonRoot.isEmpty()) return false;
  if (canonRoot == QLatin1String("/")) return canonFile.startsWith(QLatin1Char('/'));
  return canonFile.startsWith(canonRoot + QLatin1Char('/'));
}

bool isGridLockWorkspaceToml(const QFileInfo& fileInfo) {
  if (fileInfo.fileName().compare(QStringLiteral("workspace.toml"), Qt::CaseInsensitive) != 0) {
    return false;
  }
  return QDir(fileInfo.absolutePath()).dirName() == QLatin1String(".gridlock");
}

}  // namespace

QString ProjectBuildFileResolver::buildProjectFileNameFilter(const BuildSystemRegistry& registry) {
  QStringList allPatterns;
  QSet<QString> seenAll;
  QStringList perProviderFilters;

  const auto providers = registry.providers();
  for (const auto& p : providers) {
    if (!p) continue;
    const QStringList markers = p->manifestMarkers();
    if (markers.isEmpty()) continue;

    QStringList providerPatterns;
    QSet<QString> seenProvider;
    for (const QString& rawMarker : markers) {
      const QString m = rawMarker.trimmed();
      if (m.isEmpty()) continue;
      if (!seenProvider.contains(m)) {
        seenProvider.insert(m);
        providerPatterns.append(m);
      }
      if (!seenAll.contains(m)) {
        seenAll.insert(m);
        allPatterns.append(m);
      }
    }
    if (!providerPatterns.isEmpty()) {
      const QString label = p->displayName().trimmed().isEmpty() ? p->id() : p->displayName().trimmed();
      perProviderFilters.append(
          QStringLiteral("%1 (%2)").arg(label, providerPatterns.join(QLatin1Char(' '))));
    }
  }

  const QString wsMarker = QStringLiteral("workspace.toml");
  if (!seenAll.contains(wsMarker)) {
    seenAll.insert(wsMarker);
    allPatterns.append(wsMarker);
  }
  perProviderFilters.append(QStringLiteral("GridLock Workspace (%1)").arg(wsMarker));

  QStringList filters;
  if (!allPatterns.isEmpty()) {
    filters.append(
        QStringLiteral("All Supported Build Files (%1)").arg(allPatterns.join(QLatin1Char(' '))));
  }
  filters.append(perProviderFilters);
  filters.append(QStringLiteral("All Files (*)"));
  return filters.join(QStringLiteral(";;"));
}

bool ProjectBuildFileResolver::isKnownBuildFileName(const QString& filePath,
                                                    const BuildSystemRegistry& registry) {
  const QString trimmed = filePath.trimmed();
  if (trimmed.isEmpty()) return false;
  const QFileInfo fi(trimmed);
  if (isGridLockWorkspaceToml(fi)) return true;

  const QString fileName = fi.fileName();
  if (fileName.isEmpty()) return false;
  const auto providers = registry.providers();
  for (const auto& p : providers) {
    if (!p) continue;
    for (const QString& marker : p->manifestMarkers()) {
      if (markerMatchesFileName(marker, fileName)) return true;
    }
  }
  return false;
}

BuildFileProjectResolution ProjectBuildFileResolver::resolveProjectFromBuildFile(
    const QString& filePath, const BuildSystemRegistry& registry) {
  BuildFileProjectResolution res;
  const QString trimmed = filePath.trimmed();
  if (trimmed.isEmpty()) {
    res.errorMessage = QStringLiteral("No build file path was provided.");
    return res;
  }

  const QFileInfo rawFi(trimmed);
  if (rawFi.isSymLink() && !rawFi.exists()) {
    res.errorMessage = QStringLiteral("The selected build file is a broken symbolic link: %1").arg(trimmed);
    return res;
  }
  if (!rawFi.exists()) {
    res.errorMessage = QStringLiteral("The selected build file does not exist: %1").arg(trimmed);
    return res;
  }
  if (rawFi.isDir()) {
    res.errorMessage = QStringLiteral(
        "The selected path is a directory, not a build file. Use Open Workspace to open a folder.");
    return res;
  }
  if (!rawFi.isFile()) {
    res.errorMessage = QStringLiteral("The selected path is not a regular file: %1").arg(trimmed);
    return res;
  }

  const QString canonFile = !rawFi.canonicalFilePath().isEmpty()
                                ? QDir::cleanPath(rawFi.canonicalFilePath())
                                : QDir::cleanPath(rawFi.absoluteFilePath());
  const QFileInfo canonFi(canonFile);
  const QString fileDir = canonicalExistingDir(canonFi.absolutePath());
  if (fileDir.isEmpty()) {
    res.errorMessage = QStringLiteral("Unable to resolve parent directory for: %1").arg(canonFile);
    return res;
  }
  res.buildFilePath = canonFile;

  // 1. `.gridlock/workspace.toml` always resolves to the parent project directory, never `.gridlock/`.
  if (isGridLockWorkspaceToml(canonFi)) {
    QDir parentDir(fileDir);
    if (!parentDir.cdUp()) {
      res.errorMessage = QStringLiteral("Unable to resolve parent workspace directory for: %1").arg(canonFile);
      return res;
    }
    const QString canonParent = canonicalExistingDir(parentDir.absolutePath());
    if (canonParent.isEmpty() || (QDir(canonParent).isRoot() && !QDir(fileDir).isRoot())) {
      res.errorMessage = QStringLiteral("Refusing to resolve workspace root to filesystem root.");
      return res;
    }
    res.ok = true;
    res.projectRoot = canonParent;
    return res;
  }

  // 2. Match against registered providers in deterministic precedence order.
  const QString fileName = canonFi.fileName();
  const auto providers = registry.providers();
  for (const auto& p : providers) {
    if (!p) continue;
    bool matchedMarker = false;
    for (const QString& marker : p->manifestMarkers()) {
      if (markerMatchesFileName(marker, fileName)) {
        matchedMarker = true;
        break;
      }
    }
    if (!matchedMarker) continue;

    const ProjectFileSnapshot snap = ProjectFileSnapshot::fromDisk(canonFile);
    const QString candidateRoot = p->resolveRoot(canonFile, snap);
    const QString canonCand = canonicalExistingDir(candidateRoot);
    QString chosenRoot = fileDir;
    if (!canonCand.isEmpty() && isFileConfinedToRoot(canonFile, canonCand) &&
        (!QDir(canonCand).isRoot() || QDir(fileDir).isRoot())) {
      chosenRoot = canonCand;
    }
    res.ok = true;
    res.projectRoot = chosenRoot;
    res.matchedProviderId = p->id();
    return res;
  }

  // 3. Explicit selection of an unrecognized file via `All Files (*)` opens its containing folder.
  res.ok = true;
  res.projectRoot = fileDir;
  return res;
}

}  // namespace gridlock::core
