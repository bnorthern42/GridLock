/**
 * @file BuildSystemRegistry.cpp
 * @brief Composition root registering all 9 built-in providers and implementing nearest-manifest
 *        distance + deterministic precedence resolution.
 */

#include "BuildSystemRegistry.hpp"

#include "EcosystemBuildProviders.hpp"
#include "GenericScriptBuildProvider.hpp"
#include "NativeBuildProviders.hpp"
#include "CargoBuildProvider.hpp"
#include "OdinBuildProvider.hpp"
#include "ZigBuildProvider.hpp"

#include <QDir>
#include <QSet>

#include <algorithm>

namespace gridlock::core {

namespace {

QString canonicalOverrideId(const QString& raw) {
  const QString low = raw.trimmed().toLower();
  if (low.isEmpty() || low == QLatin1String("auto") || low == QLatin1String("native")) return {};
  if (low == QLatin1String("rust_standalone") || low == QLatin1String("rust")) return QStringLiteral("cargo");
  if (low == QLatin1String("zig_build") || low == QLatin1String("zig_standalone")) return QStringLiteral("zig");
  if (low == QLatin1String("singlefilempi") || low == QLatin1String("single_file")) {
    return QStringLiteral("single_file_mpi");
  }
  if (low == QLatin1String("generic")) {
    return QStringLiteral("generic_script");
  }
  return low;
}

void appendUnique(QStringList& out, QSet<QString>& seen, const QString& item, bool caseInsensitive = false) {
  const QString trimmed = item.trimmed();
  if (trimmed.isEmpty()) return;
  const QString key = caseInsensitive ? trimmed.toLower() : trimmed;
  if (seen.contains(key)) return;
  seen.insert(key);
  out.append(trimmed);
}

}  // namespace

BuildSystemRegistry::BuildSystemRegistry() {
  std::lock_guard<std::mutex> lock(m_mutex);
  registerBuiltInsLocked();
}

BuildSystemRegistry& BuildSystemRegistry::instance() {
  static BuildSystemRegistry s_instance;
  return s_instance;
}

void BuildSystemRegistry::registerBuiltInsLocked() {
  m_providers.clear();
  m_providers.append(std::make_shared<MesonBuildProvider>());
  m_providers.append(std::make_shared<BazelBuildProvider>());
  m_providers.append(std::make_shared<CMakeBuildProvider>());
  m_providers.append(std::make_shared<XmakeBuildProvider>());
  m_providers.append(std::make_shared<FpmBuildProvider>());
  m_providers.append(std::make_shared<AutotoolsBuildProvider>());
  m_providers.append(std::make_shared<MakeBuildProvider>());
  m_providers.append(std::make_shared<CargoBuildProvider>());
  m_providers.append(std::make_shared<OdinBuildProvider>());
  m_providers.append(std::make_shared<ZigBuildProvider>());
  m_providers.append(std::make_shared<NinjaBuildProvider>());
  m_providers.append(std::make_shared<SpackBuildProvider>());
  m_providers.append(std::make_shared<SingleFileMpiBuildProvider>());
  m_providers.append(std::make_shared<GenericScriptBuildProvider>());
  std::stable_sort(m_providers.begin(), m_providers.end(),
                   [](const std::shared_ptr<IBuildSystemProvider>& a,
                      const std::shared_ptr<IBuildSystemProvider>& b) {
                     return a->precedence() < b->precedence();
                   });
}

bool BuildSystemRegistry::registerProvider(std::shared_ptr<IBuildSystemProvider> provider) {
  if (!provider) return false;
  const QString key = provider->id().trimmed().toLower();
  if (key.isEmpty()) return false;
  std::lock_guard<std::mutex> lock(m_mutex);
  for (auto& existing : m_providers) {
    if (existing && existing->id().compare(key, Qt::CaseInsensitive) == 0) {
      existing = std::move(provider);
      std::stable_sort(m_providers.begin(), m_providers.end(),
                       [](const std::shared_ptr<IBuildSystemProvider>& a,
                          const std::shared_ptr<IBuildSystemProvider>& b) {
                         return a->precedence() < b->precedence();
                       });
      return true;
    }
  }
  m_providers.append(std::move(provider));
  std::stable_sort(m_providers.begin(), m_providers.end(),
                   [](const std::shared_ptr<IBuildSystemProvider>& a,
                      const std::shared_ptr<IBuildSystemProvider>& b) {
                     return a->precedence() < b->precedence();
                   });
  return true;
}

bool BuildSystemRegistry::unregisterProvider(const QString& id) {
  const QString key = id.trimmed().toLower();
  if (key.isEmpty()) return false;
  std::lock_guard<std::mutex> lock(m_mutex);
  const auto oldSize = m_providers.size();
  m_providers.erase(
      std::remove_if(m_providers.begin(), m_providers.end(),
                     [&](const std::shared_ptr<IBuildSystemProvider>& p) {
                       return !p || p->id().compare(key, Qt::CaseInsensitive) == 0;
                     }),
      m_providers.end());
  return m_providers.size() != oldSize;
}

std::shared_ptr<IBuildSystemProvider> BuildSystemRegistry::providerById(const QString& id) const {
  const QString key = canonicalOverrideId(id);
  if (key.isEmpty()) return nullptr;
  std::lock_guard<std::mutex> lock(m_mutex);
  for (const auto& p : m_providers) {
    if (p && p->id().compare(key, Qt::CaseInsensitive) == 0) return p;
  }
  return nullptr;
}

std::shared_ptr<IBuildSystemProvider> BuildSystemRegistry::providerForToolKind(BuildToolKind kind) const {
  if (kind == BuildToolKind::Custom) return nullptr;
  std::lock_guard<std::mutex> lock(m_mutex);
  for (const auto& p : m_providers) {
    if (p && p->legacyToolKind() == kind) return p;
  }
  return nullptr;
}

QVector<std::shared_ptr<IBuildSystemProvider>> BuildSystemRegistry::providers() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_providers;
}

QStringList BuildSystemRegistry::allManifestMarkers() const {
  const auto list = providers();
  QStringList out;
  QSet<QString> seen;
  for (const auto& p : list) {
    if (!p) continue;
    for (const QString& m : p->manifestMarkers()) appendUnique(out, seen, m);
  }
  return out;
}

QStringList BuildSystemRegistry::allIgnoredBuildDirs() const {
  const auto list = providers();
  QStringList out;
  QSet<QString> seen;
  for (const auto& p : list) {
    if (!p) continue;
    for (const QString& d : p->ignoredBuildDirs()) appendUnique(out, seen, d, true);
  }
  return out;
}

QStringList BuildSystemRegistry::allIgnoredBuildDirPrefixes() const {
  const auto list = providers();
  QStringList out;
  QSet<QString> seen;
  for (const auto& p : list) {
    if (!p) continue;
    for (const QString& pref : p->ignoredBuildDirPrefixes()) appendUnique(out, seen, pref, true);
  }
  return out;
}

bool BuildSystemRegistry::isIgnoredBuildDirName(QStringView dirName) const {
  const QString trimmed = dirName.trimmed().toString();
  if (trimmed.isEmpty()) return false;
  const QString low = trimmed.toLower();
  const auto list = providers();
  for (const auto& p : list) {
    if (!p) continue;
    for (const QString& d : p->ignoredBuildDirs()) {
      if (low == d.toLower()) return true;
    }
    for (const QString& pref : p->ignoredBuildDirPrefixes()) {
      if (!pref.isEmpty() && low.startsWith(pref.toLower())) return true;
    }
  }
  return false;
}

QStringList BuildSystemRegistry::allOutputBinaryDirs() const {
  const auto list = providers();
  QStringList out;
  QSet<QString> seen;
  for (const auto& p : list) {
    if (!p) continue;
    for (const QString& d : p->outputBinaryDirs()) appendUnique(out, seen, d);
  }
  return out;
}

QStringList BuildSystemRegistry::allCompileCommandsDirs(const QString& customBuildDir) const {
  const auto list = providers();
  QStringList out;
  QSet<QString> seen;
  if (!customBuildDir.trimmed().isEmpty()) {
    appendUnique(out, seen, QDir::cleanPath(customBuildDir.trimmed()));
  }
  for (const auto& p : list) {
    if (!p) continue;
    for (const QString& d : p->compileCommandsDirs()) {
      if (d != QLatin1String(".")) appendUnique(out, seen, d);
    }
  }
  // Root directory `.` is always checked last so explicit build directories win first.
  appendUnique(out, seen, QStringLiteral("."));
  return out;
}

BuildDetectionMatch BuildSystemRegistry::detectBest(const QString& targetPath,
                                                    const QString& workspaceRoot,
                                                    const QString& overrideId) const {
  return detectBest(ProjectFileSnapshot::fromDisk(targetPath, workspaceRoot), overrideId);
}

BuildDetectionMatch BuildSystemRegistry::detectBest(const ProjectFileSnapshot& snapshot,
                                                    const QString& overrideId) const {
  const auto list = providers();
  const QStringList chain = snapshot.ancestorChain(snapshot.targetPath(), snapshot.workspaceRoot());
  const QString leafDir = chain.isEmpty() ? snapshot.leafDirectory(snapshot.targetPath()) : chain.first();

  // 1. Honor explicit user override if registered.
  const QString canonOv = canonicalOverrideId(overrideId);
  if (!canonOv.isEmpty()) {
    if (auto p = providerById(canonOv)) {
      for (int dist = 0; dist < chain.size(); ++dist) {
        BuildDetectionMatch m = p->detect(chain.at(dist), snapshot);
        if (m.matched && !m.isFallback) {
          m.distanceFromTarget = dist;
          return m;
        }
      }
      BuildDetectionMatch m;
      m.matched = true;
      m.providerId = p->id();
      m.displayName = p->displayName();
      m.toolKind = p->legacyToolKind();
      const QString resolved = p->resolveRoot(snapshot.targetPath(), snapshot);
      m.projectRoot = !resolved.isEmpty() ? resolved : leafDir;
      m.manifestPath = snapshot.targetPath();
      m.distanceFromTarget = 0;
      m.precedence = p->precedence();
      return m;
    }
  }

  // 2. Nearest owning manifest wins first; global precedence breaks ties strictly at the same directory distance.
  for (int dist = 0; dist < chain.size(); ++dist) {
    const QString& dir = chain.at(dist);
    BuildDetectionMatch bestAtDist;
    for (const auto& p : list) {
      if (!p || !p->isProjectBuildSystem()) continue;
      BuildDetectionMatch cand = p->detect(dir, snapshot);
      if (!cand.matched || cand.isFallback) continue;
      cand.distanceFromTarget = dist;
      if (!bestAtDist.matched || cand.precedence < bestAtDist.precedence) {
        bestAtDist = std::move(cand);
      }
    }
    if (bestAtDist.matched) {
      return bestAtDist;
    }
  }

  // 3. If workspaceRoot was itself a nested subdirectory of a Meson project (with no closer manifest),
  //    allow walking upward to the enclosing Meson `project(` root.
  if (!leafDir.isEmpty()) {
    if (const QString outerMeson = MesonBuildProvider::findMesonProjectRoot(leafDir, snapshot);
        !outerMeson.isEmpty()) {
      if (auto mp = providerById(QStringLiteral("meson"))) {
        BuildDetectionMatch m = mp->detect(outerMeson, snapshot);
        if (m.matched) {
          m.distanceFromTarget = static_cast<int>(chain.size());
          return m;
        }
      }
    }
  }

  // 4. Fallback providers (standalone .rs / .odin / .zig, or SingleFileMPI strictly for C/C++/Fortran/ASM).
  if (!leafDir.isEmpty()) {
    BuildDetectionMatch bestFallback;
    for (const auto& p : list) {
      if (!p) continue;
      BuildDetectionMatch cand = p->detect(leafDir, snapshot);
      if (!cand.matched) continue;
      cand.distanceFromTarget = (std::numeric_limits<int>::max)();
      if (!bestFallback.matched || cand.precedence < bestFallback.precedence) {
        bestFallback = std::move(cand);
      }
    }
    if (bestFallback.matched) {
      return bestFallback;
    }
  }

  return {};
}

QVector<BuildDetectionMatch> BuildSystemRegistry::detectAll(const QString& targetPath,
                                                            const QString& workspaceRoot) const {
  return detectAll(ProjectFileSnapshot::fromDisk(targetPath, workspaceRoot));
}

QVector<BuildDetectionMatch> BuildSystemRegistry::detectAll(const ProjectFileSnapshot& snapshot) const {
  const auto list = providers();
  const QStringList chain = snapshot.ancestorChain(snapshot.targetPath(), snapshot.workspaceRoot());
  const QString leafDir = chain.isEmpty() ? snapshot.leafDirectory(snapshot.targetPath()) : chain.first();

  QVector<BuildDetectionMatch> matches;
  QSet<QString> matchedIds;

  // 1. Collect nearest non-fallback match per project build-system provider.
  for (int dist = 0; dist < chain.size(); ++dist) {
    const QString& dir = chain.at(dist);
    for (const auto& p : list) {
      if (!p || !p->isProjectBuildSystem()) continue;
      const QString key = p->id().trimmed().toLower();
      if (matchedIds.contains(key)) continue;
      BuildDetectionMatch cand = p->detect(dir, snapshot);
      if (!cand.matched || cand.isFallback) continue;
      cand.distanceFromTarget = dist;
      matchedIds.insert(key);
      matches.append(std::move(cand));
    }
  }

  // 2. Include enclosing outer Meson project() root if Meson did not already match in-chain.
  if (!matchedIds.contains(QStringLiteral("meson")) && !leafDir.isEmpty()) {
    if (const QString outerMeson = MesonBuildProvider::findMesonProjectRoot(leafDir, snapshot);
        !outerMeson.isEmpty()) {
      if (auto mp = providerById(QStringLiteral("meson"))) {
        BuildDetectionMatch m = mp->detect(outerMeson, snapshot);
        if (m.matched) {
          m.distanceFromTarget = static_cast<int>(chain.size());
          matchedIds.insert(QStringLiteral("meson"));
          matches.append(std::move(m));
        }
      }
    }
  }

  // 3. Only include fallback providers when no manifest-backed project provider matched.
  if (matches.isEmpty() && !leafDir.isEmpty()) {
    for (const auto& p : list) {
      if (!p) continue;
      const QString key = p->id().trimmed().toLower();
      if (matchedIds.contains(key)) continue;
      BuildDetectionMatch cand = p->detect(leafDir, snapshot);
      if (!cand.matched) continue;
      cand.distanceFromTarget = (std::numeric_limits<int>::max)();
      matchedIds.insert(key);
      matches.append(std::move(cand));
    }
  }

  std::stable_sort(matches.begin(), matches.end(),
                   [](const BuildDetectionMatch& a, const BuildDetectionMatch& b) {
                     if (a.distanceFromTarget != b.distanceFromTarget) {
                       return a.distanceFromTarget < b.distanceFromTarget;
                     }
                     return a.precedence < b.precedence;
                   });
  return matches;
}

QString BuildSystemRegistry::resolveNearestRoot(const QString& startPath,
                                                const QString& workspaceRoot,
                                                const QString& overrideId) const {
  return resolveNearestRoot(ProjectFileSnapshot::fromDisk(startPath, workspaceRoot), overrideId);
}

QString BuildSystemRegistry::resolveNearestRoot(const ProjectFileSnapshot& snapshot,
                                                const QString& overrideId) const {
  const BuildDetectionMatch match = detectBest(snapshot, overrideId);
  if (match.matched && !match.projectRoot.isEmpty()) {
    return match.projectRoot;
  }
  if (!snapshot.workspaceRoot().isEmpty()) return snapshot.workspaceRoot();
  return snapshot.leafDirectory(snapshot.targetPath());
}

}  // namespace gridlock::core
