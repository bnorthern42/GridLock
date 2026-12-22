/**
 * @file SnippetRegistryToml.cpp
 * @brief TOML parsing, serialization, pack slug sanitization, seeding, and atomic file mutations for `SnippetRegistry`.
 */

#include "SnippetRegistry.hpp"

#include <toml++/toml.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTextStream>

#include <exception>
#include <sstream>

namespace gridlock::core::editor {

namespace detail {
QString normalizeSnippetLanguageKey(const QString& raw);
void bumpSnippetCacheEpoch();
}  // namespace detail

namespace {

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

QString humanizeSlug(const QString& slug) {
  if (slug.isEmpty()) return QStringLiteral("Custom Snippet Pack");
  QString s = slug;
  s.replace(QLatin1Char('_'), QLatin1Char(' '));
  s.replace(QLatin1Char('-'), QLatin1Char(' '));
  return s.trimmed();
}

}  // namespace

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
    doc.pack.language = detail::normalizeSnippetLanguageKey(tomlStr(*packTbl, "language"));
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
    tpl.language = rawLang.trimmed().isEmpty() ? QStringLiteral("all")
                                               : detail::normalizeSnippetLanguageKey(rawLang);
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
    const QString lang = sn.language.trimmed().isEmpty()
                             ? QStringLiteral("all")
                             : detail::normalizeSnippetLanguageKey(sn.language);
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
  detail::bumpSnippetCacheEpoch();
  return true;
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

}  // namespace gridlock::core::editor
