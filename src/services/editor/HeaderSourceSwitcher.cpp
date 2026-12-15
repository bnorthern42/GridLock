/**
 * @file HeaderSourceSwitcher.cpp
 * @brief Implementation of `HeaderSourceSwitcher`.
 */

#include "HeaderSourceSwitcher.hpp"

#include "../../core/lsp/ClangdLspClient.hpp"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QSet>

#include <algorithm>

namespace gridlock::services::editor {

namespace {

const QStringList& headerExtensions() {
  static const QStringList kExts = {
      QStringLiteral("hpp"), QStringLiteral("h"),   QStringLiteral("hh"),
      QStringLiteral("hxx"), QStringLiteral("inl"), QStringLiteral("tpp"),
      QStringLiteral("cuh"),
  };
  return kExts;
}

const QStringList& sourceExtensions() {
  static const QStringList kExts = {
      QStringLiteral("cpp"), QStringLiteral("c"),  QStringLiteral("cc"),
      QStringLiteral("cxx"), QStringLiteral("cu"), QStringLiteral("hip"),
  };
  return kExts;
}

[[nodiscard]] QStringList preferredTargetExtensions(const QString& suffixLower) {
  if (suffixLower == QLatin1String("h")) {
    return {QStringLiteral("c"), QStringLiteral("cpp"), QStringLiteral("cc"),
            QStringLiteral("cxx"), QStringLiteral("cu"), QStringLiteral("hip")};
  }
  if (suffixLower == QLatin1String("c")) {
    return {QStringLiteral("h"), QStringLiteral("hpp"), QStringLiteral("hh"),
            QStringLiteral("hxx"), QStringLiteral("inl"), QStringLiteral("tpp")};
  }
  if (suffixLower == QLatin1String("cu")) {
    return {QStringLiteral("cuh"), QStringLiteral("h"), QStringLiteral("hpp"),
            QStringLiteral("hh"), QStringLiteral("hxx")};
  }
  if (HeaderSourceSwitcher::isHeaderFile(QStringLiteral("x.") + suffixLower)) {
    return sourceExtensions();
  }
  if (HeaderSourceSwitcher::isSourceFile(QStringLiteral("x.") + suffixLower)) {
    return headerExtensions();
  }
  return {};
}

[[nodiscard]] QString canonicalIfExists(const QString& path) {
  if (path.isEmpty()) return {};
  const QFileInfo fi(path);
  if (!fi.exists() || !fi.isFile()) return {};
  const QString canon = fi.canonicalFilePath();
  return canon.isEmpty() ? QDir::cleanPath(fi.absoluteFilePath()) : canon;
}

[[nodiscard]] QString probeDirectoryForStem(const QString& dirPath,
                                            const QString& stem,
                                            const QStringList& exts) {
  if (dirPath.isEmpty() || stem.isEmpty()) return {};
  const QDir dir(dirPath);
  if (!dir.exists()) return {};
  for (const QString& ext : exts) {
    const QString cand = canonicalIfExists(dir.filePath(stem + QLatin1Char('.') + ext));
    if (!cand.isEmpty()) return cand;
  }
  return {};
}

}  // namespace

bool HeaderSourceSwitcher::isHeaderFile(const QString& filePath) {
  return headerExtensions().contains(QFileInfo(filePath).suffix().toLower());
}

bool HeaderSourceSwitcher::isSourceFile(const QString& filePath) {
  return sourceExtensions().contains(QFileInfo(filePath).suffix().toLower());
}

QString HeaderSourceSwitcher::resolveCompanion(const QString& filePath,
                                               const QString& workspaceRoot,
                                               const QStringList& openFilePaths,
                                               bool queryClangd) {
  if (filePath.isEmpty()) return {};
  const QFileInfo fi(filePath);
  const QString suffix = fi.suffix().toLower();
  const QString stem = fi.completeBaseName();
  const QStringList targetExts = preferredTargetExtensions(suffix);
  if (stem.isEmpty() || targetExts.isEmpty()) return {};

  const QString selfCanon = canonicalIfExists(filePath);

  // 1. Prefer clangd `textDocument/switchSourceHeader` when an active LSP session is running.
  if (queryClangd && core::ClangdLspClient::instance().isRunning()) {
    const QString lspTarget =
        core::ClangdLspClient::instance().switchSourceHeader(selfCanon.isEmpty() ? filePath : selfCanon);
    const QString verified = canonicalIfExists(lspTarget);
    if (!verified.isEmpty() && verified != selfCanon) {
      return verified;
    }
  }

  // 2. Prefer an already-open tab matching the stem and opposite extension family.
  if (!openFilePaths.isEmpty()) {
    const QString selfDir = fi.absolutePath();
    QString bestOpen;
    int bestRank = 1000;
    for (const QString& openPath : openFilePaths) {
      const QFileInfo ofi(openPath);
      if (ofi.completeBaseName().compare(stem, Qt::CaseInsensitive) != 0) continue;
      const int extIdx = static_cast<int>(targetExts.indexOf(ofi.suffix().toLower()));
      if (extIdx < 0) continue;
      const QString openCanon = canonicalIfExists(openPath);
      if (!openCanon.isEmpty() && openCanon == selfCanon) continue;
      const int rank = (ofi.absolutePath() == selfDir ? 0 : 100) + extIdx;
      if (rank < bestRank) {
        bestRank = rank;
        bestOpen = openCanon.isEmpty() ? QDir::cleanPath(ofi.absoluteFilePath()) : openCanon;
      }
    }
    if (!bestOpen.isEmpty()) return bestOpen;
  }

  // 3. Same directory match.
  if (const QString sameDir = probeDirectoryForStem(fi.absolutePath(), stem, targetExts);
      !sameDir.isEmpty() && sameDir != selfCanon) {
    return sameDir;
  }

  // 4. Sibling `include/` <-> `src/` mirror resolution.
  const QString absDir = QDir::cleanPath(fi.absolutePath());
  const QString rootClean =
      workspaceRoot.isEmpty() ? QString() : QDir::cleanPath(QFileInfo(workspaceRoot).absoluteFilePath());

  QStringList candidateDirs;
  const bool lookingForSource = isHeaderFile(filePath);
  if (lookingForSource) {
    if (absDir.contains(QStringLiteral("/include/"))) {
      QString mirrored = absDir;
      mirrored.replace(QStringLiteral("/include/"), QStringLiteral("/src/"));
      candidateDirs.append(mirrored);
    }
    if (absDir.endsWith(QStringLiteral("/include"))) {
      QString mirrored = absDir;
      mirrored.chop(8);
      candidateDirs.append(mirrored + QStringLiteral("/src"));
    }
    if (!rootClean.isEmpty()) {
      candidateDirs.append(rootClean + QStringLiteral("/src"));
    }
  } else {
    if (absDir.contains(QStringLiteral("/src/"))) {
      QString mirrored = absDir;
      mirrored.replace(QStringLiteral("/src/"), QStringLiteral("/include/"));
      candidateDirs.append(mirrored);
    }
    if (absDir.endsWith(QStringLiteral("/src"))) {
      QString mirrored = absDir;
      mirrored.chop(4);
      candidateDirs.append(mirrored + QStringLiteral("/include"));
    }
    if (!rootClean.isEmpty()) {
      candidateDirs.append(rootClean + QStringLiteral("/include"));
    }
  }

  for (const QString& dirPath : candidateDirs) {
    if (const QString hit = probeDirectoryForStem(dirPath, stem, targetExts);
        !hit.isEmpty() && hit != selfCanon) {
      return hit;
    }
  }

  // 5. Bounded recursive scan under mirrored `src/` or `include/` root (e.g. `include/gridlock/foo.h` <-> `src/core/foo.cpp`).
  QStringList scanRoots;
  if (!rootClean.isEmpty()) {
    scanRoots.append(rootClean + (lookingForSource ? QStringLiteral("/src") : QStringLiteral("/include")));
    scanRoots.append(rootClean + (lookingForSource ? QStringLiteral("/include") : QStringLiteral("/src")));
  } else if (absDir.contains(QStringLiteral("/include"))) {
    const int idx = absDir.indexOf(QStringLiteral("/include"));
    scanRoots.append(absDir.left(idx) + QStringLiteral("/src"));
  } else if (absDir.contains(QStringLiteral("/src"))) {
    const int idx = absDir.indexOf(QStringLiteral("/src"));
    scanRoots.append(absDir.left(idx) + QStringLiteral("/include"));
  }

  QSet<QString> visitedRoots;
  for (const QString& scanRoot : scanRoots) {
    const QString cleanRoot = QDir::cleanPath(scanRoot);
    if (visitedRoots.contains(cleanRoot) || !QDir(cleanRoot).exists()) continue;
    visitedRoots.insert(cleanRoot);

    QString bestMatch;
    int bestExtIdx = 1000;
    int scanned = 0;
    QDirIterator it(cleanRoot, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext() && scanned < 2000) {
      ++scanned;
      const QString candPath = it.next();
      const QFileInfo cfi(candPath);
      if (cfi.completeBaseName().compare(stem, Qt::CaseInsensitive) != 0) continue;
      const int extIdx = static_cast<int>(targetExts.indexOf(cfi.suffix().toLower()));
      if (extIdx < 0 || extIdx >= bestExtIdx) continue;
      const QString canon = canonicalIfExists(candPath);
      if (!canon.isEmpty() && canon != selfCanon) {
        bestExtIdx = extIdx;
        bestMatch = canon;
        if (bestExtIdx == 0) break;
      }
    }
    if (!bestMatch.isEmpty()) return bestMatch;
  }

  return {};
}

}  // namespace gridlock::services::editor
