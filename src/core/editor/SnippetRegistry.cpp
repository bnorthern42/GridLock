/**
 * @file SnippetRegistry.cpp
 * @brief Built-in snippet catalog, legacy JSON loading, layered resolution, duplicate detection, and filesystem watching for `SnippetRegistry`.
 */

#include "SnippetRegistry.hpp"

#include "../managers/ConfigManager.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

namespace gridlock::core::editor {

namespace {

uint64_t g_snippetCacheEpoch = 1;

QStringList& extraSnippetPathsStorage() {
  static QStringList paths;
  return paths;
}

void parseJsonSnippetFile(const QString& fullPath,
                          const QString& normLang,
                          QVector<SnippetTemplate>& out) {
  const QString stem = QFileInfo(fullPath).completeBaseName().trimmed().toLower();
  if (!normLang.isEmpty() && stem != normLang && stem != QLatin1String("all")) return;
  QFile f(fullPath);
  if (!f.open(QIODevice::ReadOnly)) return;
  const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
  if (!doc.isObject()) return;
  const QJsonObject root = doc.object();
  for (auto it = root.constBegin(); it != root.constEnd(); ++it) {
    if (!it.value().isObject()) continue;
    const QJsonObject obj = it.value().toObject();
    const QString prefix = obj.value(QStringLiteral("prefix")).toString().trimmed();
    if (prefix.isEmpty()) continue;
    QString body;
    const QJsonValue bodyVal = obj.value(QStringLiteral("body"));
    if (bodyVal.isString()) {
      body = bodyVal.toString();
    } else if (bodyVal.isArray()) {
      QStringList lines;
      for (const QJsonValue& lv : bodyVal.toArray()) lines.append(lv.toString());
      body = lines.join(QLatin1Char('\n'));
    }
    if (body.isEmpty()) continue;
    QString itemLang = obj.value(QStringLiteral("language")).toString(normLang.isEmpty() ? stem : normLang).trimmed().toLower();
    if (itemLang == QLatin1String("c++") || itemLang == QLatin1String("cxx") || itemLang == QLatin1String("c")) itemLang = QStringLiteral("cpp");
    else if (itemLang == QLatin1String("f90") || itemLang == QLatin1String("f95")) itemLang = QStringLiteral("fortran");
    out.append(SnippetTemplate{
        .prefix = prefix,
        .label = it.key(),
        .description = obj.value(QStringLiteral("description")).toString(),
        .body = body,
        .language = itemLang.isEmpty() ? QStringLiteral("all") : itemLang,
        .version = QStringLiteral("1.0.0"),
        .packSlug = QStringLiteral("legacy_json"),
        .chord = obj.value(QStringLiteral("chord")).toString().trimmed(),
        .sourceFilePath = fullPath,
        .origin = SnippetOrigin::LegacyJson,
        .enabled = obj.value(QStringLiteral("enabled")).toBool(true),
    });
  }
}

QString normalizeLangKey(const QString& raw) {
  const QString low = raw.trimmed().toLower();
  if (low == QLatin1String("c") || low == QLatin1String("c++") || low == QLatin1String("cxx") ||
      low == QLatin1String("cpp")) {
    return QStringLiteral("cpp");
  }
  if (low == QLatin1String("f90") || low == QLatin1String("f95") ||
      low == QLatin1String("fortran")) {
    return QStringLiteral("fortran");
  }
  if (low == QLatin1String("lua")) return QStringLiteral("lua");
  if (low == QLatin1String("md") || low == QLatin1String("markdown") ||
      low == QLatin1String("mdx") || low == QLatin1String("mkd")) {
    return QStringLiteral("markdown");
  }
  if (low == QLatin1String("all") || low == QLatin1String("*") || low == QLatin1String("global")) {
    return QStringLiteral("all");
  }
  return low;
}

QString mergeKeyForSnippet(const SnippetTemplate& tpl) {
  const QString lang = tpl.language.trimmed().isEmpty() ? QStringLiteral("all")
                                                        : normalizeLangKey(tpl.language);
  return lang + QLatin1Char(':') + tpl.prefix.trimmed();
}

}  // namespace

namespace detail {

QString normalizeSnippetLanguageKey(const QString& raw) { return normalizeLangKey(raw); }

void bumpSnippetCacheEpoch() { ++g_snippetCacheEpoch; }

}  // namespace detail

SnippetRegistry& SnippetRegistry::instance() {
  static SnippetRegistry s_instance;
  return s_instance;
}

SnippetRegistry::SnippetRegistry(QObject* parent)
    : QObject(parent), m_watcher(new QFileSystemWatcher(this)) {
  connect(m_watcher, &QFileSystemWatcher::fileChanged, this, [this](const QString&) {
    ++g_snippetCacheEpoch;
    rebuildWatchList(m_watchedWorkspaceRoot);
    emit snippetsChanged();
  });
  connect(m_watcher, &QFileSystemWatcher::directoryChanged, this, [this](const QString&) {
    ++g_snippetCacheEpoch;
    rebuildWatchList(m_watchedWorkspaceRoot);
    emit snippetsChanged();
  });
}

QString SnippetRegistry::globalSnippetsTomlPath() {
  return QDir(ConfigManager::configDirectory()).filePath(QStringLiteral("snippets.toml"));
}

QString SnippetRegistry::globalSnippetsPacksDir() {
  return QDir(ConfigManager::configDirectory()).filePath(QStringLiteral("snippets.d"));
}

QString SnippetRegistry::workspaceSnippetsTomlPath(const QString& workspaceRoot) {
  const QString ws = workspaceRoot.trimmed().isEmpty()
                         ? ConfigManager::instance().workspacePath().trimmed()
                         : workspaceRoot.trimmed();
  if (ws.isEmpty()) return {};
  return QDir(ws).filePath(QStringLiteral(".gridlock/snippets.toml"));
}

QString SnippetRegistry::workspaceSnippetsPacksDir(const QString& workspaceRoot) {
  const QString ws = workspaceRoot.trimmed().isEmpty()
                         ? ConfigManager::instance().workspacePath().trimmed()
                         : workspaceRoot.trimmed();
  if (ws.isEmpty()) return {};
  return QDir(ws).filePath(QStringLiteral(".gridlock/snippets.d"));
}

QString SnippetRegistry::languageKeyForFile(const QString& filePath) {
  const QString ext = QFileInfo(filePath).suffix().toLower();
  if (ext == QLatin1String("f90") || ext == QLatin1String("f95") ||
      ext == QLatin1String("f03") || ext == QLatin1String("f08") ||
      ext == QLatin1String("f") || ext == QLatin1String("for")) {
    return QStringLiteral("fortran");
  }
  if (ext == QLatin1String("lua")) return QStringLiteral("lua");
  if (ext == QLatin1String("md") || ext == QLatin1String("markdown") ||
      ext == QLatin1String("mdx") || ext == QLatin1String("mkd")) {
    return QStringLiteral("markdown");
  }
  if (ext == QLatin1String("c") || ext == QLatin1String("cc") ||
      ext == QLatin1String("cpp") || ext == QLatin1String("cxx") ||
      ext == QLatin1String("h") || ext == QLatin1String("hh") ||
      ext == QLatin1String("hpp") || ext == QLatin1String("hxx") ||
      ext == QLatin1String("cu") || ext == QLatin1String("hip")) {
    return QStringLiteral("cpp");
  }
  return {};
}

QVector<SnippetTemplate> SnippetRegistry::builtInSnippets(const QString& language) {
  const QString norm = normalizeLangKey(language);
  QVector<SnippetTemplate> out;

  auto mk = [](QString pfx, QString lbl, QString desc, QString body, QString lang) {
    SnippetTemplate t;
    t.prefix = std::move(pfx);
    t.label = std::move(lbl);
    t.description = std::move(desc);
    t.body = std::move(body);
    t.language = std::move(lang);
    t.version = QStringLiteral("1.0.0");
    t.packSlug = QStringLiteral("builtin");
    t.origin = SnippetOrigin::BuiltIn;
    t.enabled = true;
    return t;
  };

  if (norm.isEmpty() || norm == QLatin1String("cpp")) {
    out.append({
        mk(QStringLiteral("forr"), QStringLiteral("Range-Based For Loop"),
           QStringLiteral("C++ range-based for loop"),
           QStringLiteral("for (const auto& ${1:item} : ${2:container}) {\n  $0\n}"),
           QStringLiteral("cpp")),
        mk(QStringLiteral("fori"), QStringLiteral("Indexed For Loop"),
           QStringLiteral("Indexed size_t for loop"),
           QStringLiteral("for (size_t ${1:i} = 0; $1 < ${2:n}; ++$1) {\n  $0\n}"),
           QStringLiteral("cpp")),
        mk(QStringLiteral("struct"), QStringLiteral("Struct Declaration"),
           QStringLiteral("C++ struct declaration"),
           QStringLiteral("struct ${1:Name} {\n  $0\n};"), QStringLiteral("cpp")),
        mk(QStringLiteral("class"), QStringLiteral("Class Declaration"),
           QStringLiteral("C++ class declaration"),
           QStringLiteral("class ${1:Name} {\n public:\n  ${1:Name}() = default;\n  $0\n};"),
           QStringLiteral("cpp")),
        mk(QStringLiteral("ns"), QStringLiteral("Namespace Block"),
           QStringLiteral("C++ namespace block"),
           QStringLiteral("namespace ${1:name} {\n$0\n}  // namespace $1"),
           QStringLiteral("cpp")),
        mk(QStringLiteral("guard"), QStringLiteral("Header Guard (#pragma once)"),
           QStringLiteral("Header include guard"), QStringLiteral("#pragma once\n\n$0"),
           QStringLiteral("cpp")),
        mk(QStringLiteral("dox"), QStringLiteral("Doxygen Block"),
           QStringLiteral("Doxygen brief/param/return block"),
           QStringLiteral("/**\n * @brief ${1:Summary}\n * @param ${2:arg} ${3:Description}\n * @return ${4:Result}\n */$0"),
           QStringLiteral("cpp")),
        mk(QStringLiteral("omp_par"), QStringLiteral("OpenMP Parallel For"),
           QStringLiteral("OpenMP parallel for loop"),
           QStringLiteral("#pragma omp parallel for schedule(${1|static,dynamic,guided|})\nfor (int ${2:i} = 0; $2 < ${3:n}; ++$2) {\n  $0\n}"),
           QStringLiteral("cpp")),
        mk(QStringLiteral("mpi_init"), QStringLiteral("MPI Boilerplate"),
           QStringLiteral("MPI_Init / rank / size / MPI_Finalize scaffold"),
           QStringLiteral("MPI_Init(&argc, &argv);\nint ${1:rank} = 0, ${2:size} = 1;\nMPI_Comm_rank(MPI_COMM_WORLD, &$1);\nMPI_Comm_size(MPI_COMM_WORLD, &$2);\n$0\nMPI_Finalize();"),
           QStringLiteral("cpp")),
    });
  }
  if (norm.isEmpty() || norm == QLatin1String("fortran")) {
    out.append({
        mk(QStringLiteral("sub"), QStringLiteral("Fortran Subroutine"),
           QStringLiteral("Fortran subroutine"),
           QStringLiteral("subroutine ${1:name}(${2:args})\n  implicit none\n  $0\nend subroutine $1"),
           QStringLiteral("fortran")),
        mk(QStringLiteral("func"), QStringLiteral("Fortran Function"),
           QStringLiteral("Fortran function"),
           QStringLiteral("function ${1:name}(${2:args}) result(${3:res})\n  implicit none\n  ${4:real} :: $3\n  $0\nend function $1"),
           QStringLiteral("fortran")),
        mk(QStringLiteral("mod"), QStringLiteral("Fortran Module"),
           QStringLiteral("Fortran module"),
           QStringLiteral("module ${1:mod_name}\n  implicit none\ncontains\n  $0\nend module $1"),
           QStringLiteral("fortran")),
        mk(QStringLiteral("do_loop"), QStringLiteral("Fortran Do Loop"),
           QStringLiteral("Fortran counted do loop"),
           QStringLiteral("do ${1:i} = ${2:1}, ${3:n}\n  $0\nend do"),
           QStringLiteral("fortran")),
        mk(QStringLiteral("omp_do"), QStringLiteral("Fortran OpenMP Parallel Do"),
           QStringLiteral("Fortran OpenMP parallel do loop"),
           QStringLiteral("!$omp parallel do schedule(${1|static,dynamic,guided|})\ndo ${2:i} = ${3:1}, ${4:n}\n  $0\nend do\n!$omp end parallel do"),
           QStringLiteral("fortran")),
    });
  }
  if (norm.isEmpty() || norm == QLatin1String("lua")) {
    out.append({
        mk(QStringLiteral("bp_cb"), QStringLiteral("Breakpoint Action Callback"),
           QStringLiteral("GridLock Lua breakpoint action callback"),
           QStringLiteral("function ${1:on_hit}(ctx)\n  gl.log.info(\"hit rank=\" .. tostring(ctx.rank))\n  $0\nend"),
           QStringLiteral("lua")),
    });
  }
  return out;
}

QVector<SnippetTemplate> SnippetRegistry::loadUserSnippets(const QString& language,
                                                           const QString& directoryPath) {
  QVector<SnippetTemplate> out;
  const QString dirPath =
      directoryPath.isEmpty()
          ? QDir(ConfigManager::configDirectory()).filePath(QStringLiteral("snippets"))
          : directoryPath;
  const QDir dir(dirPath);
  if (!dir.exists()) return out;

  const QString normLang = normalizeLangKey(language);
  const QStringList files = dir.entryList({QStringLiteral("*.json")}, QDir::Files);
  for (const QString& fileName : files) {
    parseJsonSnippetFile(dir.filePath(fileName), normLang, out);
  }
  return out;
}

bool SnippetRegistry::registerExtraSnippetPath(const QString& fileOrDirPath) {
  const QString trimmed = fileOrDirPath.trimmed();
  if (trimmed.isEmpty()) return false;
  const QFileInfo fi(trimmed);
  if (!fi.exists()) return false;
  const QString abs = fi.absoluteFilePath();
  auto& paths = extraSnippetPathsStorage();
  if (!paths.contains(abs)) {
    paths.append(abs);
    ++g_snippetCacheEpoch;
  }
  return true;
}

void SnippetRegistry::clearExtraSnippetPaths() {
  extraSnippetPathsStorage().clear();
  ++g_snippetCacheEpoch;
}

QStringList SnippetRegistry::extraSnippetPaths() { return extraSnippetPathsStorage(); }

QVector<SnippetPackDocument> SnippetRegistry::discoverInstalledPacks(const QString& workspaceRoot) {
  QVector<SnippetPackDocument> packs;
  auto scanDir = [&](const QString& dirPath, bool isWs) {
    if (dirPath.isEmpty()) return;
    const QDir dir(dirPath);
    if (!dir.exists()) return;
    const QStringList files =
        dir.entryList({QStringLiteral("snippets-*.toml"), QStringLiteral("*.toml")},
                      QDir::Files, QDir::Name);
    QStringList seen;
    for (const QString& fn : files) {
      const QString abs = dir.filePath(fn);
      if (seen.contains(abs)) continue;
      seen.append(abs);
      if (auto parsed = loadTomlFile(abs, SnippetOrigin::ImportedPack)) {
        parsed->pack.isWorkspaceScoped = isWs;
        packs.append(std::move(*parsed));
      }
    }
  };

  scanDir(globalSnippetsPacksDir(), false);
  for (const QString& extra : extraSnippetPathsStorage()) {
    const QFileInfo fi(extra);
    if (!fi.exists()) continue;
    if (fi.isDir()) {
      scanDir(fi.absoluteFilePath(), false);
    } else if (fi.suffix().compare(QStringLiteral("toml"), Qt::CaseInsensitive) == 0) {
      if (auto parsed = loadTomlFile(fi.absoluteFilePath(), SnippetOrigin::ImportedPack)) {
        parsed->pack.isWorkspaceScoped = false;
        packs.append(std::move(*parsed));
      }
    }
  }
  const QString wsDir = workspaceSnippetsPacksDir(workspaceRoot);
  if (!wsDir.isEmpty()) scanDir(wsDir, true);
  return packs;
}

QVector<SnippetTemplate> SnippetRegistry::allResolvedSnippets(const QString& workspaceRoot,
                                                              bool includeDisabled,
                                                              const QString& legacyJsonDir) {
  (void)ensureGlobalSnippetsSeeded();

  QVector<SnippetTemplate> ordered;
  QHash<QString, qsizetype> indexByKey;
  auto upsertLayer = [&](const QVector<SnippetTemplate>& layer) {
    for (const auto& item : layer) {
      if (item.prefix.trimmed().isEmpty() || item.body.isEmpty()) continue;
      const QString key = mergeKeyForSnippet(item);
      if (const auto it = indexByKey.constFind(key); it != indexByKey.constEnd()) {
        ordered[*it] = item;
      } else {
        indexByKey.insert(key, ordered.size());
        ordered.append(item);
      }
    }
  };

  // Precedence: Workspace > Global > Imported Packs > Legacy JSON > Built-In
  upsertLayer(builtInSnippets());
  upsertLayer(loadUserSnippets(QString(), legacyJsonDir));
  for (const QString& extra : extraSnippetPathsStorage()) {
    const QFileInfo fi(extra);
    if (fi.isDir()) {
      upsertLayer(loadUserSnippets(QString(), fi.absoluteFilePath()));
    } else if (fi.isFile() && fi.suffix().compare(QStringLiteral("json"), Qt::CaseInsensitive) == 0) {
      QVector<SnippetTemplate> extraJson;
      parseJsonSnippetFile(fi.absoluteFilePath(), QString(), extraJson);
      upsertLayer(extraJson);
    }
  }

  for (const auto& packDoc : discoverInstalledPacks(workspaceRoot)) {
    upsertLayer(packDoc.snippets);
  }

  if (const auto globalDoc = loadTomlFile(globalSnippetsTomlPath(), SnippetOrigin::Global)) {
    upsertLayer(globalDoc->snippets);
  }

  const QString wsToml = workspaceSnippetsTomlPath(workspaceRoot);
  if (!wsToml.isEmpty() && QFileInfo::exists(wsToml)) {
    if (const auto wsDoc = loadTomlFile(wsToml, SnippetOrigin::Workspace)) {
      upsertLayer(wsDoc->snippets);
    }
  }

  if (includeDisabled) return ordered;

  QVector<SnippetTemplate> active;
  active.reserve(ordered.size());
  for (const auto& sn : ordered) {
    if (sn.enabled) active.append(sn);
  }
  return active;
}

void SnippetRegistry::annotateDuplicateTriggers(QVector<SnippetTemplate>& snippets) {
  for (auto& sn : snippets) sn.hasDuplicateTrigger = false;
  for (qsizetype i = 0; i < snippets.size(); ++i) {
    if (!snippets[i].enabled) continue;
    const QString langA = normalizeLangKey(snippets[i].language);
    const QString pfxA = snippets[i].prefix.trimmed();
    if (pfxA.isEmpty()) continue;
    for (qsizetype j = i + 1; j < snippets.size(); ++j) {
      if (!snippets[j].enabled) continue;
      if (snippets[j].prefix.trimmed() != pfxA) continue;
      const QString langB = normalizeLangKey(snippets[j].language);
      if (langA == langB || langA == QLatin1String("all") || langB == QLatin1String("all")) {
        snippets[i].hasDuplicateTrigger = true;
        snippets[j].hasDuplicateTrigger = true;
      }
    }
  }
}

QVector<SnippetTemplate> SnippetRegistry::allEditableSnippets(const QString& workspaceRoot,
                                                              const QString& legacyJsonDir) {
  (void)ensureGlobalSnippetsSeeded();

  QVector<SnippetTemplate> all;
  const auto globalDoc = loadTomlFile(globalSnippetsTomlPath(), SnippetOrigin::Global);
  QHash<QString, bool> presentInGlobal;
  if (globalDoc.has_value()) {
    for (const auto& sn : globalDoc->snippets) {
      presentInGlobal.insert(mergeKeyForSnippet(sn), true);
    }
  }

  for (const auto& bi : builtInSnippets()) {
    if (!presentInGlobal.contains(mergeKeyForSnippet(bi))) {
      all.append(bi);
    }
  }
  all.append(loadUserSnippets(QString(), legacyJsonDir));
  for (const auto& packDoc : discoverInstalledPacks(workspaceRoot)) {
    all.append(packDoc.snippets);
  }
  if (globalDoc.has_value()) {
    all.append(globalDoc->snippets);
  }
  const QString wsToml = workspaceSnippetsTomlPath(workspaceRoot);
  if (!wsToml.isEmpty() && QFileInfo::exists(wsToml)) {
    if (const auto wsDoc = loadTomlFile(wsToml, SnippetOrigin::Workspace)) {
      all.append(wsDoc->snippets);
    }
  }

  annotateDuplicateTriggers(all);
  return all;
}

QString SnippetRegistry::suggestUniqueTrigger(const QString& basePrefix,
                                              const QString& language,
                                              const QVector<SnippetTemplate>& existing) {
  QString stem = basePrefix.trimmed();
  if (stem.isEmpty()) stem = QStringLiteral("snip");
  static const QRegularExpression trailingNumRe(QStringLiteral("_(\\d+)$"));
  const QRegularExpressionMatch m = trailingNumRe.match(stem);
  int counter = 2;
  if (m.hasMatch()) {
    counter = m.captured(1).toInt() + 1;
    stem.chop(m.captured(0).size());
  }

  const QString normLang = normalizeLangKey(language);
  auto collides = [&](const QString& candidate) {
    for (const auto& sn : existing) {
      if (sn.prefix.trimmed() != candidate) continue;
      const QString sl = normalizeLangKey(sn.language);
      if (sl == normLang || sl == QLatin1String("all") || normLang == QLatin1String("all")) {
        return true;
      }
    }
    return false;
  };

  QString candidate = QStringLiteral("%1_%2").arg(stem).arg(counter);
  while (collides(candidate)) {
    ++counter;
    candidate = QStringLiteral("%1_%2").arg(stem).arg(counter);
  }
  return candidate;
}

QVector<SnippetTemplate> SnippetRegistry::matchingSnippetsForFile(const QString& filePath,
                                                                  const QString& prefix,
                                                                  const QString& userSnippetsDir,
                                                                  const QString& workspaceRoot) {
  const QString lang = languageKeyForFile(filePath);
  if (lang.isEmpty()) return {};

  const QVector<SnippetTemplate> resolved =
      allResolvedSnippets(workspaceRoot, /*includeDisabled=*/false, userSnippetsDir);

  QVector<SnippetTemplate> langFiltered;
  for (const auto& tpl : resolved) {
    const QString tl = normalizeLangKey(tpl.language);
    if (tl == lang || tl == QLatin1String("all")) {
      langFiltered.append(tpl);
    }
  }

  if (prefix.trimmed().isEmpty()) return langFiltered;
  const QString q = prefix.trimmed();
  QVector<SnippetTemplate> matched;
  for (const auto& tpl : langFiltered) {
    if (tpl.prefix.startsWith(q, Qt::CaseInsensitive) ||
        tpl.prefix.contains(q, Qt::CaseInsensitive)) {
      matched.append(tpl);
    }
  }
  return matched;
}

void SnippetRegistry::reloadAndWatch(const QString& workspaceRoot) {
  ++g_snippetCacheEpoch;
  m_watchedWorkspaceRoot = workspaceRoot.trimmed().isEmpty()
                               ? ConfigManager::instance().workspacePath().trimmed()
                               : workspaceRoot.trimmed();
  rebuildWatchList(m_watchedWorkspaceRoot);
  emit snippetsChanged();
}

void SnippetRegistry::rebuildWatchList(const QString& workspaceRoot) {
  if (!m_watcher) return;
  const QStringList oldFiles = m_watcher->files();
  if (!oldFiles.isEmpty()) m_watcher->removePaths(oldFiles);
  const QStringList oldDirs = m_watcher->directories();
  if (!oldDirs.isEmpty()) m_watcher->removePaths(oldDirs);

  QStringList watchPaths;
  auto addIfExists = [&](const QString& p) {
    if (!p.isEmpty() && QFileInfo::exists(p) && !watchPaths.contains(p)) {
      watchPaths.append(p);
    }
  };

  addIfExists(ConfigManager::configDirectory());
  addIfExists(globalSnippetsTomlPath());
  addIfExists(globalSnippetsPacksDir());
  for (const auto& pack : discoverInstalledPacks(workspaceRoot)) {
    addIfExists(pack.pack.filePath);
  }
  for (const QString& extra : extraSnippetPathsStorage()) {
    addIfExists(extra);
  }
  const QString wsToml = workspaceSnippetsTomlPath(workspaceRoot);
  if (!wsToml.isEmpty()) {
    addIfExists(QFileInfo(wsToml).absolutePath());
    addIfExists(wsToml);
  }
  const QString wsPacks = workspaceSnippetsPacksDir(workspaceRoot);
  if (!wsPacks.isEmpty()) addIfExists(wsPacks);

  if (!watchPaths.isEmpty()) m_watcher->addPaths(watchPaths);
}

}  // namespace gridlock::core::editor
