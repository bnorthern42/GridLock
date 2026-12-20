/**
 * @file SnippetRegistry.cpp
 * @brief Implementation of global, workspace-local, and imported pack `snippets.toml` registry.
 */

#include "SnippetRegistry.hpp"

#include "../managers/ConfigManager.hpp"

#include <toml++/toml.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTextStream>

#include <exception>
#include <sstream>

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

QString tomlStr(const toml::table& tbl, std::string_view key, const QString& fallback = {}) {
  if (const auto* node = tbl.get(key); node && node->is_string()) {
    return QString::fromStdString(node->as_string()->get());
  }
  return fallback;
}

QString escapeTomlBasicLine(const QString& s) {
  std::ostringstream oss;
  oss << toml::value<std::string>(s.toStdString());
  return QString::fromStdString(oss.str());
}

QString serializeMultilineBody(const QString& body) {
  if (!body.contains(QStringLiteral("'''")) && !body.contains(QLatin1Char('\r'))) {
    return QStringLiteral("'''\n%1'''").arg(body);
  }
  // Fallback to TOML multiline basic string `"""..."""` when literal `'''` appears inside body.
  QString escaped;
  escaped.reserve(body.size() + 16);
  int consecutiveQuotes = 0;
  for (const QChar ch : body) {
    if (ch == QLatin1Char('\\')) {
      escaped.append(QStringLiteral("\\\\"));
      consecutiveQuotes = 0;
    } else if (ch == QLatin1Char('\r')) {
      escaped.append(QStringLiteral("\\r"));
      consecutiveQuotes = 0;
    } else if (ch == QLatin1Char('"')) {
      ++consecutiveQuotes;
      if (consecutiveQuotes == 3) {
        escaped.append(QStringLiteral("\\\""));
        consecutiveQuotes = 0;
      } else {
        escaped.append(ch);
      }
    } else {
      escaped.append(ch);
      consecutiveQuotes = 0;
    }
  }
  if (escaped.endsWith(QLatin1Char('"'))) {
    escaped.chop(1);
    escaped.append(QStringLiteral("\\\""));
  }
  return QStringLiteral("\"\"\"\n%1\"\"\"").arg(escaped);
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

QString humanizeSlug(const QString& slug) {
  if (slug.isEmpty()) return QStringLiteral("Custom Snippet Pack");
  QString s = slug;
  s.replace(QLatin1Char('_'), QLatin1Char(' '));
  s.replace(QLatin1Char('-'), QLatin1Char(' '));
  return s.trimmed();
}

QString mergeKeyForSnippet(const SnippetTemplate& tpl) {
  const QString lang = tpl.language.trimmed().isEmpty() ? QStringLiteral("all")
                                                        : normalizeLangKey(tpl.language);
  return lang + QLatin1Char(':') + tpl.prefix.trimmed();
}

}  // namespace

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

QString SnippetRegistry::sanitizePackSlug(const QString& rawSlug) {
  QString s = rawSlug.trimmed().toLower();
  if (s.endsWith(QStringLiteral(".toml"))) s.chop(5);
  if (s.startsWith(QStringLiteral("snippets-"))) s = s.mid(9);
  else if (s.startsWith(QStringLiteral("snippets_"))) s = s.mid(9);
  s.replace(QRegularExpression(QStringLiteral("[^a-z0-9_.-]+")), QStringLiteral("_"));
  while (s.contains(QStringLiteral(".."))) s.replace(QStringLiteral(".."), QStringLiteral("_"));
  while (s.startsWith(QLatin1Char('_')) || s.startsWith(QLatin1Char('-')) ||
         s.startsWith(QLatin1Char('.'))) {
    s.remove(0, 1);
  }
  while (s.endsWith(QLatin1Char('_')) || s.endsWith(QLatin1Char('-')) ||
         s.endsWith(QLatin1Char('.'))) {
    s.chop(1);
  }
  return s.isEmpty() ? QStringLiteral("custom_pack") : s;
}

QString SnippetRegistry::extractSlugFromFileName(const QString& fileNameOrPath) {
  const QString fileName = QFileInfo(fileNameOrPath).fileName();
  QString stem = fileName;
  if (stem.endsWith(QStringLiteral(".toml"), Qt::CaseInsensitive)) stem.chop(5);
  if (stem.startsWith(QStringLiteral("snippets-"), Qt::CaseInsensitive)) {
    return sanitizePackSlug(stem.mid(9));
  }
  if (stem.compare(QStringLiteral("snippets"), Qt::CaseInsensitive) == 0) {
    return QStringLiteral("snippets");
  }
  return sanitizePackSlug(stem);
}

bool SnippetRegistry::ensureGlobalSnippetsSeeded(const QString& pathOverride, QString* errorOut) {
  const QString targetPath =
      pathOverride.trimmed().isEmpty() ? globalSnippetsTomlPath() : pathOverride.trimmed();
  if (QFileInfo::exists(targetPath)) return true;

  SnippetPackDocument seedDoc;
  seedDoc.hasPackHeader = true;
  seedDoc.pack.slug = QStringLiteral("global");
  seedDoc.pack.title = QStringLiteral("GridLock Starter Snippets");
  seedDoc.pack.description =
      QStringLiteral("Personal C/C++, Fortran, OpenMP, MPI, and Lua live templates");
  seedDoc.pack.version = QStringLiteral("1.0.0");
  seedDoc.snippets = builtInSnippets();
  for (auto& sn : seedDoc.snippets) {
    sn.origin = SnippetOrigin::Global;
    sn.sourceFilePath = targetPath;
  }
  return saveTomlFileAtomically(targetPath, seedDoc, errorOut);
}

std::optional<SnippetPackDocument> SnippetRegistry::parseTomlString(
    const QString& tomlContent,
    const QString& sourceFilePath,
    SnippetOrigin origin,
    QString* errorOut) {
  toml::table root;
  try {
    root = toml::parse(tomlContent.toStdString());
  } catch (const toml::parse_error& err) {
    if (errorOut) {
      *errorOut = QStringLiteral("TOML parse error: %1")
                      .arg(QString::fromUtf8(err.description().data(),
                                             static_cast<qsizetype>(err.description().size())));
    }
    return std::nullopt;
  } catch (const std::exception& ex) {
    if (errorOut) *errorOut = QString::fromUtf8(ex.what());
    return std::nullopt;
  }

  SnippetPackDocument doc;
  doc.pack.filePath = sourceFilePath;
  doc.pack.isWorkspaceScoped = (origin == SnippetOrigin::Workspace);
  const QString fallbackSlug =
      sourceFilePath.isEmpty() ? QString() : extractSlugFromFileName(sourceFilePath);

  if (const auto* packTbl = root["pack"].as_table()) {
    doc.hasPackHeader = true;
    const QString rawSlug = tomlStr(*packTbl, "slug", fallbackSlug).trimmed();
    doc.pack.slug = rawSlug.isEmpty() ? QString() : sanitizePackSlug(rawSlug);
    doc.pack.title = tomlStr(*packTbl, "title");
    doc.pack.description = tomlStr(*packTbl, "description");
    doc.pack.language = normalizeLangKey(tomlStr(*packTbl, "language"));
    doc.pack.author = tomlStr(*packTbl, "author");
    doc.pack.version = tomlStr(*packTbl, "version", QStringLiteral("1.0.0"));
    doc.pack.sourceUrl = tomlStr(
        *packTbl, "sourceUrl",
        tomlStr(*packTbl, "source_url",
                tomlStr(*packTbl, "sourceRepoUrl", tomlStr(*packTbl, "source_repo_url"))));
    doc.pack.relativePath = tomlStr(*packTbl, "relativePath", tomlStr(*packTbl, "relative_path"));
    doc.pack.forgeType = tomlStr(*packTbl, "forgeType", tomlStr(*packTbl, "forge_type"));
    doc.pack.gitRef =
        tomlStr(*packTbl, "gitRef", tomlStr(*packTbl, "git_ref", tomlStr(*packTbl, "branch")));
    doc.pack.installedAt = tomlStr(*packTbl, "installedAt", tomlStr(*packTbl, "installed_at"));
  } else if (!fallbackSlug.isEmpty()) {
    doc.pack.slug = fallbackSlug;
  }
  if (doc.pack.title.isEmpty() && !doc.pack.slug.isEmpty()) {
    doc.pack.title = humanizeSlug(doc.pack.slug);
  }

  const auto parseSnippetTable = [&](const toml::table& st) {
    SnippetTemplate tpl;
    tpl.prefix = tomlStr(st, "prefix").trimmed();
    tpl.body = tomlStr(st, "body");
    if (tpl.prefix.isEmpty() || tpl.body.isEmpty()) return;
    tpl.label = tomlStr(st, "name", tomlStr(st, "label")).trimmed();
    if (tpl.label.isEmpty()) tpl.label = tpl.prefix;
    tpl.description = tomlStr(st, "description").trimmed();
    const QString rawLang = tomlStr(st, "language", doc.pack.language);
    tpl.language = rawLang.trimmed().isEmpty() ? QStringLiteral("all") : normalizeLangKey(rawLang);
    tpl.version = tomlStr(st, "version", doc.pack.version.isEmpty() ? QStringLiteral("1.0.0")
                                                                    : doc.pack.version);
    if (const auto* en = st.get("enabled"); en && en->is_boolean()) {
      tpl.enabled = en->as_boolean()->get();
    } else {
      tpl.enabled = true;
    }
    tpl.packSlug = doc.pack.slug;
    tpl.chord = tomlStr(st, "chord").trimmed();
    tpl.sourceFilePath = sourceFilePath;
    tpl.entryIndexInFile = static_cast<int>(doc.snippets.size());
    tpl.origin = origin;
    doc.snippets.append(std::move(tpl));
  };

  if (const auto* arr = root["snippet"].as_array()) {
    for (const auto& elem : *arr) {
      if (const auto* st = elem.as_table()) parseSnippetTable(*st);
    }
  }
  if (const auto* arrPlural = root["snippets"].as_array()) {
    for (const auto& elem : *arrPlural) {
      if (const auto* st = elem.as_table()) parseSnippetTable(*st);
    }
  }
  return doc;
}

std::optional<SnippetPackDocument> SnippetRegistry::loadTomlFile(const QString& filePath,
                                                                 SnippetOrigin origin,
                                                                 QString* errorOut) {
  QFile f(filePath);
  if (!f.exists()) {
    if (errorOut) *errorOut = QStringLiteral("Snippet TOML file does not exist: %1").arg(filePath);
    return std::nullopt;
  }
  if (!f.open(QIODevice::ReadOnly)) {
    if (errorOut) *errorOut = QStringLiteral("Cannot open snippet TOML file: %1").arg(filePath);
    return std::nullopt;
  }
  return parseTomlString(QString::fromUtf8(f.readAll()), filePath, origin, errorOut);
}

QString SnippetRegistry::serializeTomlString(const SnippetPackDocument& doc) {
  QString out;
  QTextStream ts(&out);
  ts << "# GridLock Snippets Configuration (snippets.toml)\n";
  ts << "# Placeholders: $1, ${1:default}, ${2|optA,optB|}, $0 (final cursor), \\$ (literal $)\n\n";

  if (doc.hasPackHeader || !doc.pack.title.isEmpty() || !doc.pack.sourceUrl.isEmpty()) {
    ts << "[pack]\n";
    if (!doc.pack.slug.isEmpty()) ts << "slug = " << escapeTomlBasicLine(doc.pack.slug) << "\n";
    if (!doc.pack.title.isEmpty()) ts << "title = " << escapeTomlBasicLine(doc.pack.title) << "\n";
    if (!doc.pack.description.isEmpty()) {
      ts << "description = " << escapeTomlBasicLine(doc.pack.description) << "\n";
    }
    if (!doc.pack.language.isEmpty()) {
      ts << "language = " << escapeTomlBasicLine(doc.pack.language) << "\n";
    }
    if (!doc.pack.author.isEmpty()) {
      ts << "author = " << escapeTomlBasicLine(doc.pack.author) << "\n";
    }
    if (!doc.pack.version.isEmpty()) {
      ts << "version = " << escapeTomlBasicLine(doc.pack.version) << "\n";
    }
    if (!doc.pack.sourceUrl.isEmpty()) {
      ts << "sourceUrl = " << escapeTomlBasicLine(doc.pack.sourceUrl) << "\n";
    }
    if (!doc.pack.relativePath.isEmpty()) {
      ts << "relativePath = " << escapeTomlBasicLine(doc.pack.relativePath) << "\n";
    }
    if (!doc.pack.forgeType.isEmpty()) {
      ts << "forgeType = " << escapeTomlBasicLine(doc.pack.forgeType) << "\n";
    }
    if (!doc.pack.gitRef.isEmpty()) {
      ts << "gitRef = " << escapeTomlBasicLine(doc.pack.gitRef) << "\n";
    }
    if (!doc.pack.installedAt.isEmpty()) {
      ts << "installedAt = " << escapeTomlBasicLine(doc.pack.installedAt) << "\n";
    }
    ts << "\n";
  }

  for (qsizetype i = 0; i < doc.snippets.size(); ++i) {
    const SnippetTemplate& sn = doc.snippets[i];
    if (sn.prefix.trimmed().isEmpty() || sn.body.isEmpty()) continue;
    ts << "[[snippet]]\n";
    const QString name = sn.label.trimmed().isEmpty() ? sn.prefix.trimmed() : sn.label.trimmed();
    ts << "name = " << escapeTomlBasicLine(name) << "\n";
    ts << "prefix = " << escapeTomlBasicLine(sn.prefix.trimmed()) << "\n";
    const QString lang = sn.language.trimmed().isEmpty() ? QStringLiteral("all")
                                                         : normalizeLangKey(sn.language);
    ts << "language = " << escapeTomlBasicLine(lang) << "\n";
    ts << "version = "
       << escapeTomlBasicLine(sn.version.trimmed().isEmpty() ? QStringLiteral("1.0.0")
                                                             : sn.version.trimmed())
       << "\n";
    if (!sn.description.trimmed().isEmpty()) {
      ts << "description = " << escapeTomlBasicLine(sn.description.trimmed()) << "\n";
    }
    if (!sn.chord.trimmed().isEmpty()) {
      ts << "chord = " << escapeTomlBasicLine(sn.chord.trimmed()) << "\n";
    }
    ts << "enabled = " << (sn.enabled ? "true" : "false") << "\n";
    ts << "body = " << serializeMultilineBody(sn.body) << "\n";
    if (i + 1 < doc.snippets.size()) ts << "\n";
  }
  ts.flush();
  return out;
}

bool SnippetRegistry::saveTomlFileAtomically(const QString& filePath,
                                             const SnippetPackDocument& doc,
                                             QString* errorOut) {
  if (filePath.trimmed().isEmpty()) {
    if (errorOut) *errorOut = QStringLiteral("Empty target path for snippets TOML.");
    return false;
  }
  const QFileInfo fi(filePath);
  if (!QDir().mkpath(fi.absolutePath())) {
    if (errorOut) {
      *errorOut = QStringLiteral("Could not create parent directory: %1").arg(fi.absolutePath());
    }
    return false;
  }

  const QString serialized = serializeTomlString(doc);
  QSaveFile sf(filePath);
  if (!sf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (errorOut) *errorOut = sf.errorString();
    return false;
  }
  const QByteArray utf8 = serialized.toUtf8();
  if (sf.write(utf8) != utf8.size() || !sf.commit()) {
    if (errorOut) *errorOut = sf.errorString();
    return false;
  }
  ++g_snippetCacheEpoch;
  return true;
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

bool SnippetRegistry::updateSnippetInTomlFile(const QString& filePath,
                                              int entryIndexInFile,
                                              const SnippetTemplate& updated,
                                              QString* errorOut) {
  if (filePath.trimmed().isEmpty()) {
    if (errorOut) *errorOut = QStringLiteral("Target snippet TOML path is empty.");
    return false;
  }

  SnippetPackDocument doc;
  if (QFileInfo::exists(filePath)) {
    if (auto loaded = loadTomlFile(filePath, updated.origin, errorOut)) {
      doc = std::move(*loaded);
    } else {
      return false;
    }
  } else {
    doc.hasPackHeader = true;
    doc.pack.slug = extractSlugFromFileName(filePath);
  }

  SnippetTemplate clean = updated;
  clean.sourceFilePath = filePath;
  if (entryIndexInFile >= 0 && entryIndexInFile < doc.snippets.size()) {
    clean.entryIndexInFile = entryIndexInFile;
    doc.snippets[entryIndexInFile] = std::move(clean);
  } else {
    clean.entryIndexInFile = static_cast<int>(doc.snippets.size());
    doc.snippets.append(std::move(clean));
  }
  return saveTomlFileAtomically(filePath, doc, errorOut);
}

bool SnippetRegistry::deleteSnippetFromTomlFile(const QString& filePath,
                                                int entryIndexInFile,
                                                QString* errorOut) {
  if (filePath.trimmed().isEmpty() || !QFileInfo::exists(filePath)) {
    if (errorOut) *errorOut = QStringLiteral("Snippet TOML file does not exist: %1").arg(filePath);
    return false;
  }
  auto loaded = loadTomlFile(filePath, SnippetOrigin::Global, errorOut);
  if (!loaded.has_value()) return false;
  if (entryIndexInFile < 0 || entryIndexInFile >= loaded->snippets.size()) {
    if (errorOut) *errorOut = QStringLiteral("Invalid snippet index in %1.").arg(filePath);
    return false;
  }
  loaded->snippets.removeAt(entryIndexInFile);
  return saveTomlFileAtomically(filePath, *loaded, errorOut);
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
