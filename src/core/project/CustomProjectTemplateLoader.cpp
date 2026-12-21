/**
 * @file CustomProjectTemplateLoader.cpp
 * @brief Implementation of global TOML and optional sandboxed Lua custom project template loading.
 */

#include "CustomProjectTemplateLoader.hpp"

#include "../managers/ConfigManager.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>

#include <toml++/toml.h>

#if defined(GRIDLOCK_HAS_LUA) && GRIDLOCK_HAS_LUA
extern "C" {
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}
#endif

namespace gridlock::core {

namespace {

QString tomlString(const toml::table& tbl, std::string_view key, const QString& fallback = {}) {
  if (const auto* node = tbl.get(key)) {
    if (const auto s = node->value<std::string>()) {
      return QString::fromUtf8(s->data(), static_cast<qsizetype>(s->size()));
    }
  }
  return fallback;
}

bool tomlBool(const toml::table& tbl, std::string_view key, bool fallback = false) {
  if (const auto* node = tbl.get(key)) {
    if (const auto b = node->value<bool>()) return *b;
  }
  return fallback;
}

bool parseTomlTemplateFile(const QString& filePath,
                           CustomProjectTemplate* outTmpl,
                           QString* errorOut) {
  QFile f(filePath);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
    if (errorOut) *errorOut = QStringLiteral("Unable to read template file '%1'.").arg(filePath);
    return false;
  }
  const QByteArray raw = f.readAll();
  f.close();

  toml::table root;
  try {
    root = toml::parse(std::string_view(raw.constData(), static_cast<size_t>(raw.size())));
  } catch (const toml::parse_error& err) {
    if (errorOut) {
      *errorOut = QStringLiteral("Malformed TOML in '%1': %2")
                      .arg(QFileInfo(filePath).fileName(), QString::fromUtf8(err.description().data(),
                                                                             static_cast<qsizetype>(err.description().size())));
    }
    return false;
  }

  CustomProjectTemplate tmpl;
  tmpl.id = tomlString(root, "id").trimmed();
  tmpl.name = tomlString(root, "name").trimmed();
  tmpl.description = tomlString(root, "description").trimmed();
  tmpl.category = tomlString(root, "category", QStringLiteral("Custom")).trimmed();
  if (tmpl.category.isEmpty()) tmpl.category = QStringLiteral("Custom");
  tmpl.language = tomlString(root, "language").trimmed();
  tmpl.entryFile = tomlString(root, "entry_file").trimmed();
  tmpl.defaultBinary = tomlString(root, "target_binary").trimmed();
  tmpl.format = CustomTemplateFormat::Toml;
  tmpl.sourceFilePath = QFileInfo(filePath).absoluteFilePath();

  if (tmpl.id.isEmpty() || tmpl.name.isEmpty()) {
    if (errorOut) {
      *errorOut = QStringLiteral("Template '%1' must define non-empty 'id' and 'name' fields.")
                      .arg(QFileInfo(filePath).fileName());
    }
    return false;
  }

  const auto* filesNode = root.get("files");
  if (!filesNode) {
    if (errorOut) {
      *errorOut = QStringLiteral("Template '%1' is missing a 'files' section.")
                      .arg(QFileInfo(filePath).fileName());
    }
    return false;
  }

  if (const auto* arr = filesNode->as_array()) {
    for (const auto& elem : *arr) {
      const auto* ft = elem.as_table();
      if (!ft) continue;
      CustomTemplateFileEntry entry;
      entry.relativePath = tomlString(*ft, "path").trimmed();
      entry.content = tomlString(*ft, "content");
      entry.sourcePath = tomlString(*ft, "source").trimmed();
      entry.executable = tomlBool(*ft, "executable", false);
      QString pathErr;
      if (!CustomProjectTemplateLoader::validateSafeRelativeOutputPath(entry.relativePath, &pathErr)) {
        if (errorOut) {
          *errorOut = QStringLiteral("Invalid file path in '%1': %2")
                          .arg(QFileInfo(filePath).fileName(), pathErr);
        }
        return false;
      }
      if (!entry.sourcePath.isEmpty()) {
        QString srcErr;
        if (!CustomProjectTemplateLoader::validateSafeRelativeOutputPath(entry.sourcePath, &srcErr)) {
          if (errorOut) {
            *errorOut = QStringLiteral("Invalid source path in '%1': %2")
                            .arg(QFileInfo(filePath).fileName(), srcErr);
          }
          return false;
        }
      }
      tmpl.staticFiles.append(entry);
    }
  } else if (const auto* mapTbl = filesNode->as_table()) {
    for (const auto& [k, v] : *mapTbl) {
      const QString relPath = QString::fromUtf8(k.str().data(), static_cast<qsizetype>(k.str().size())).trimmed();
      QString pathErr;
      if (!CustomProjectTemplateLoader::validateSafeRelativeOutputPath(relPath, &pathErr)) {
        if (errorOut) {
          *errorOut = QStringLiteral("Invalid file path in '%1': %2")
                          .arg(QFileInfo(filePath).fileName(), pathErr);
        }
        return false;
      }
      if (const auto contentVal = v.value<std::string>()) {
        CustomTemplateFileEntry entry;
        entry.relativePath = relPath;
        entry.content = QString::fromUtf8(contentVal->data(), static_cast<qsizetype>(contentVal->size()));
        tmpl.staticFiles.append(entry);
      }
    }
  } else {
    if (errorOut) {
      *errorOut = QStringLiteral("Template '%1' 'files' must be a table or array of tables.")
                      .arg(QFileInfo(filePath).fileName());
    }
    return false;
  }

  if (tmpl.staticFiles.isEmpty()) {
    if (errorOut) {
      *errorOut = QStringLiteral("Template '%1' defines zero files.").arg(QFileInfo(filePath).fileName());
    }
    return false;
  }

  if (tmpl.entryFile.isEmpty()) {
    tmpl.entryFile = tmpl.staticFiles.first().relativePath;
  }
  if (outTmpl) *outTmpl = std::move(tmpl);
  return true;
}

#if defined(GRIDLOCK_HAS_LUA) && GRIDLOCK_HAS_LUA

void openSandboxedTemplateLibs(lua_State* L) {
  lua_pushcfunction(L, luaopen_base);
  lua_pushstring(L, "");
  lua_call(L, 1, 0);
  lua_pushcfunction(L, luaopen_string);
  lua_pushstring(L, LUA_STRLIBNAME);
  lua_call(L, 1, 0);
  lua_pushcfunction(L, luaopen_table);
  lua_pushstring(L, LUA_TABLIBNAME);
  lua_call(L, 1, 0);
  lua_pushcfunction(L, luaopen_math);
  lua_pushstring(L, LUA_MATHLIBNAME);
  lua_call(L, 1, 0);

  // Strip unsafe globals so template scripts remain pure data generators.
  for (const char* banned : {"dofile", "loadfile", "load", "loadstring", "require", "os", "io", "package", "debug"}) {
    lua_pushnil(L);
    lua_setglobal(L, banned);
  }
}

int luaRegisterTemplateFn(lua_State* L) {
  luaL_checktype(L, 1, LUA_TTABLE);
  lua_pushvalue(L, 1);
  lua_setfield(L, LUA_REGISTRYINDEX, "_gridlock_registered_template");
  return 0;
}

void installGlTemplatesShim(lua_State* L) {
  lua_newtable(L);  // gl
  lua_newtable(L);  // gl.templates
  lua_pushcfunction(L, luaRegisterTemplateFn);
  lua_setfield(L, -2, "register");
  lua_setfield(L, -2, "templates");
  lua_setglobal(L, "gl");
}

QString luaFieldString(lua_State* L, int tblIdx, const char* field, const QString& fallback = {}) {
  lua_getfield(L, tblIdx, field);
  QString out = fallback;
  if (lua_isstring(L, -1)) {
    size_t len = 0;
    const char* s = lua_tolstring(L, -1, &len);
    out = QString::fromUtf8(s, static_cast<qsizetype>(len));
  }
  lua_pop(L, 1);
  return out;
}

bool extractLuaFilesTable(lua_State* L,
                          int tblIdx,
                          const QString& fileName,
                          QList<CustomTemplateFileEntry>* outFiles,
                          QString* errorOut) {
  const int absIdx = (tblIdx < 0) ? (lua_gettop(L) + tblIdx + 1) : tblIdx;
  lua_pushnil(L);
  while (lua_next(L, absIdx) != 0) {
    CustomTemplateFileEntry entry;
    if (lua_type(L, -2) == LUA_TSTRING && lua_type(L, -1) == LUA_TSTRING) {
      size_t klen = 0, vlen = 0;
      const char* k = lua_tolstring(L, -2, &klen);
      const char* v = lua_tolstring(L, -1, &vlen);
      entry.relativePath = QString::fromUtf8(k, static_cast<qsizetype>(klen)).trimmed();
      entry.content = QString::fromUtf8(v, static_cast<qsizetype>(vlen));
    } else if (lua_type(L, -1) == LUA_TTABLE) {
      entry.relativePath = luaFieldString(L, -1, "path").trimmed();
      entry.content = luaFieldString(L, -1, "content");
      lua_getfield(L, -1, "executable");
      entry.executable = lua_toboolean(L, -1) != 0;
      lua_pop(L, 1);
    } else {
      lua_pop(L, 1);
      continue;
    }
    QString pathErr;
    if (!CustomProjectTemplateLoader::validateSafeRelativeOutputPath(entry.relativePath, &pathErr)) {
      lua_pop(L, 2);
      if (errorOut) *errorOut = QStringLiteral("Invalid Lua template path in '%1': %2").arg(fileName, pathErr);
      return false;
    }
    outFiles->append(entry);
    lua_pop(L, 1);
  }
  return true;
}

bool executeLuaTemplateScript(const QString& filePath,
                              const CustomTemplateRenderContext* renderCtx,
                              CustomProjectTemplate* outTmpl,
                              QList<CustomTemplateFileEntry>* outGeneratedFiles,
                              QString* errorOut) {
  QFile f(filePath);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
    if (errorOut) *errorOut = QStringLiteral("Unable to read Lua template '%1'.").arg(filePath);
    return false;
  }
  const QByteArray script = f.readAll();
  f.close();

  lua_State* L = luaL_newstate();
  if (!L) {
    if (errorOut) *errorOut = QStringLiteral("Failed to allocate Lua state.");
    return false;
  }
  struct LuaGuard {
    lua_State* state;
    ~LuaGuard() { if (state) lua_close(state); }
  } guard{L};

  openSandboxedTemplateLibs(L);
  installGlTemplatesShim(L);

  const QString fileName = QFileInfo(filePath).fileName();
  const QByteArray chunkName = QStringLiteral("@%1").arg(fileName).toUtf8();
  if (luaL_loadbuffer(L, script.constData(), static_cast<size_t>(script.size()), chunkName.constData()) != 0) {
    if (errorOut) {
      *errorOut = QStringLiteral("Lua syntax error in '%1': %2")
                      .arg(fileName, QString::fromUtf8(lua_tostring(L, -1)));
    }
    return false;
  }
  if (lua_pcall(L, 0, 1, 0) != 0) {
    if (errorOut) {
      *errorOut = QStringLiteral("Lua runtime error in '%1': %2")
                      .arg(fileName, QString::fromUtf8(lua_tostring(L, -1)));
    }
    return false;
  }

  if (!lua_istable(L, -1)) {
    lua_pop(L, 1);
    lua_getfield(L, LUA_REGISTRYINDEX, "_gridlock_registered_template");
  }
  if (!lua_istable(L, -1)) {
    if (errorOut) {
      *errorOut = QStringLiteral("Lua template '%1' must return a table or call gl.templates.register(tbl).")
                      .arg(fileName);
    }
    return false;
  }

  const int tblIdx = lua_gettop(L);
  CustomProjectTemplate tmpl;
  tmpl.id = luaFieldString(L, tblIdx, "id").trimmed();
  tmpl.name = luaFieldString(L, tblIdx, "name").trimmed();
  tmpl.description = luaFieldString(L, tblIdx, "description").trimmed();
  tmpl.category = luaFieldString(L, tblIdx, "category", QStringLiteral("Custom")).trimmed();
  if (tmpl.category.isEmpty()) tmpl.category = QStringLiteral("Custom");
  tmpl.language = luaFieldString(L, tblIdx, "language").trimmed();
  tmpl.entryFile = luaFieldString(L, tblIdx, "entry_file").trimmed();
  tmpl.defaultBinary = luaFieldString(L, tblIdx, "target_binary").trimmed();
  tmpl.format = CustomTemplateFormat::Lua;
  tmpl.sourceFilePath = QFileInfo(filePath).absoluteFilePath();

  if (tmpl.id.isEmpty() || tmpl.name.isEmpty()) {
    if (errorOut) {
      *errorOut = QStringLiteral("Lua template '%1' must define non-empty 'id' and 'name'.").arg(fileName);
    }
    return false;
  }

  lua_getfield(L, tblIdx, "generate");
  const bool hasGen = lua_isfunction(L, -1);
  tmpl.hasLuaGenerator = hasGen;

  if (renderCtx && hasGen) {
    lua_newtable(L);
    const QByteArray pName = renderCtx->projectName.toUtf8();
    const QByteArray tId = renderCtx->targetId.toUtf8();
    const QByteArray pDir = renderCtx->projectDir.toUtf8();
    const QByteArray eFile = renderCtx->entryFile.toUtf8();
    lua_pushlstring(L, pName.constData(), static_cast<size_t>(pName.size()));
    lua_setfield(L, -2, "project_name");
    lua_pushlstring(L, tId.constData(), static_cast<size_t>(tId.size()));
    lua_setfield(L, -2, "target_id");
    lua_pushlstring(L, pDir.constData(), static_cast<size_t>(pDir.size()));
    lua_setfield(L, -2, "project_dir");
    lua_pushlstring(L, eFile.constData(), static_cast<size_t>(eFile.size()));
    lua_setfield(L, -2, "entry_file");
    if (lua_pcall(L, 1, 1, 0) != 0) {
      if (errorOut) {
        *errorOut = QStringLiteral("Lua generate() error in '%1': %2")
                        .arg(fileName, QString::fromUtf8(lua_tostring(L, -1)));
      }
      return false;
    }
    if (!lua_istable(L, -1)) {
      if (errorOut) {
        *errorOut = QStringLiteral("Lua generate() in '%1' must return a file table.").arg(fileName);
      }
      return false;
    }
    if (outGeneratedFiles && !extractLuaFilesTable(L, -1, fileName, outGeneratedFiles, errorOut)) {
      return false;
    }
    lua_pop(L, 1);
  } else {
    lua_pop(L, 1);
    lua_getfield(L, tblIdx, "files");
    if (lua_istable(L, -1)) {
      if (!extractLuaFilesTable(L, -1, fileName, &tmpl.staticFiles, errorOut)) {
        return false;
      }
      if (outGeneratedFiles) *outGeneratedFiles = tmpl.staticFiles;
    } else if (!hasGen) {
      if (errorOut) {
        *errorOut = QStringLiteral("Lua template '%1' must define either 'files' or 'generate(ctx)'.").arg(fileName);
      }
      return false;
    }
    lua_pop(L, 1);
  }

  if (tmpl.entryFile.isEmpty() && !tmpl.staticFiles.isEmpty()) {
    tmpl.entryFile = tmpl.staticFiles.first().relativePath;
  }
  if (outTmpl) *outTmpl = std::move(tmpl);
  return true;
}

#endif  // GRIDLOCK_HAS_LUA

}  // namespace

QString CustomProjectTemplateLoader::globalTemplatesDirectory() {
  return QDir(ConfigManager::configDirectory()).filePath(QStringLiteral("templates"));
}

bool CustomProjectTemplateLoader::isReservedBuiltInId(const QString& rawId) {
  const QString k = rawId.trimmed().toLower();
  return k == QLatin1String("mpi_cpp") || k == QLatin1String("mpi_c") ||
         k == QLatin1String("mpi_openmp_cpp") || k == QLatin1String("mpi_fortran") ||
         k == QLatin1String("asm_x86_64") || k == QLatin1String("asm_arm64") ||
         k == QLatin1String("import_existing") || k == QLatin1String("existing_binary_slurm") ||
         k == QLatin1String("custom");
}

bool CustomProjectTemplateLoader::validateSafeRelativeOutputPath(const QString& rawRelativePath,
                                                                 QString* errorOut) {
  const QString trimmed = rawRelativePath.trimmed();
  if (trimmed.isEmpty()) {
    if (errorOut) *errorOut = QStringLiteral("Output path must not be empty.");
    return false;
  }
  if (trimmed.contains(QChar(0))) {
    if (errorOut) *errorOut = QStringLiteral("Output path contains NUL byte.");
    return false;
  }
  const QString norm = QString(trimmed).replace(QLatin1Char('\\'), QLatin1Char('/'));
  if (norm.startsWith(QLatin1Char('/')) || QDir::isAbsolutePath(norm) ||
      (norm.size() >= 2 && norm.at(1) == QLatin1Char(':'))) {
    if (errorOut) *errorOut = QStringLiteral("Absolute output paths are not allowed: '%1'.").arg(trimmed);
    return false;
  }
  const QStringList segs = norm.split(QLatin1Char('/'), Qt::SkipEmptyParts);
  if (segs.isEmpty()) {
    if (errorOut) *errorOut = QStringLiteral("Output path must resolve to a file.");
    return false;
  }
  for (const QString& seg : segs) {
    if (seg == QLatin1String("..") || seg == QLatin1String(".")) {
      if (errorOut) *errorOut = QStringLiteral("Path traversal segment rejected in '%1'.").arg(trimmed);
      return false;
    }
  }
  return true;
}

QString CustomProjectTemplateLoader::substitutePlaceholders(const QString& input,
                                                            const CustomTemplateRenderContext& ctx) {
  QString out = input;
  out.replace(QStringLiteral("{{project_name}}"), ctx.projectName);
  out.replace(QStringLiteral("{{target_id}}"), ctx.targetId);
  out.replace(QStringLiteral("{{project_dir}}"), ctx.projectDir);
  out.replace(QStringLiteral("{{entry_file}}"), ctx.entryFile);
  return out;
}

CustomTemplateLoadReport CustomProjectTemplateLoader::loadTemplatesFromDirectory(
    const QString& templatesDir) {
  CustomTemplateLoadReport report;
  const QString dirPath = templatesDir.trimmed().isEmpty() ? globalTemplatesDirectory() : templatesDir.trimmed();
  const QDir dir(dirPath);
  if (!dir.exists()) return report;

  const QFileInfoList files = dir.entryInfoList(
      {QStringLiteral("*.toml"), QStringLiteral("*.lua")}, QDir::Files | QDir::Readable, QDir::Name);
  QSet<QString> seenIds;

  for (const QFileInfo& fi : files) {
    const QString ext = fi.suffix().toLower();
    CustomProjectTemplate parsed;
    QString err;
    bool ok = false;
    if (ext == QLatin1String("toml")) {
      ok = parseTomlTemplateFile(fi.absoluteFilePath(), &parsed, &err);
    } else if (ext == QLatin1String("lua")) {
#if defined(GRIDLOCK_HAS_LUA) && GRIDLOCK_HAS_LUA
      ok = executeLuaTemplateScript(fi.absoluteFilePath(), nullptr, &parsed, nullptr, &err);
#else
      report.warnings.append(
          QStringLiteral("Skipped Lua template '%1': Lua scripting is disabled in this build.")
              .arg(fi.fileName()));
      continue;
#endif
    }
    if (!ok) {
      if (!err.isEmpty()) report.warnings.append(err);
      continue;
    }
    const QString normId = parsed.id.toLower();
    if (isReservedBuiltInId(normId)) {
      report.warnings.append(
          QStringLiteral("Skipped custom template '%1': id '%2' collides with a built-in template.")
              .arg(fi.fileName(), parsed.id));
      continue;
    }
    if (seenIds.contains(normId)) {
      report.warnings.append(
          QStringLiteral("Skipped duplicate custom template '%1': id '%2' was already registered.")
              .arg(fi.fileName(), parsed.id));
      continue;
    }
    seenIds.insert(normId);
    report.templates.append(std::move(parsed));
  }
  return report;
}

bool CustomProjectTemplateLoader::findTemplateById(const QString& id,
                                                   CustomProjectTemplate* outTemplate,
                                                   const QString& templatesDir,
                                                   QString* warningOut) {
  const QString target = id.trimmed().toLower();
  if (target.isEmpty()) return false;
  const auto report = loadTemplatesFromDirectory(templatesDir);
  if (warningOut && !report.warnings.isEmpty()) {
    *warningOut = report.warnings.join(QLatin1Char('\n'));
  }
  for (const auto& t : report.templates) {
    if (t.id.toLower() == target) {
      if (outTemplate) *outTemplate = t;
      return true;
    }
  }
  return false;
}

bool CustomProjectTemplateLoader::renderTemplateFiles(const CustomProjectTemplate& tmpl,
                                                      const CustomTemplateRenderContext& ctx,
                                                      QList<ScaffoldedFilePreview>* outFiles,
                                                      QString* errorOut) {
  if (!outFiles) return false;
  outFiles->clear();

  QList<CustomTemplateFileEntry> entries = tmpl.staticFiles;
  if (tmpl.format == CustomTemplateFormat::Lua && tmpl.hasLuaGenerator) {
#if defined(GRIDLOCK_HAS_LUA) && GRIDLOCK_HAS_LUA
    entries.clear();
    if (!executeLuaTemplateScript(tmpl.sourceFilePath, &ctx, nullptr, &entries, errorOut)) {
      return false;
    }
#else
    if (errorOut) *errorOut = QStringLiteral("Lua template execution is disabled in this build.");
    return false;
#endif
  }

  const QDir templateBaseDir(QFileInfo(tmpl.sourceFilePath).absolutePath());
  const QString canonicalBase = QFileInfo(templateBaseDir.absolutePath()).canonicalFilePath();

  for (const auto& entry : entries) {
    const QString renderedRel = substitutePlaceholders(entry.relativePath, ctx).trimmed();
    QString pathErr;
    if (!validateSafeRelativeOutputPath(renderedRel, &pathErr)) {
      if (errorOut) *errorOut = pathErr;
      return false;
    }

    QString rawContent = entry.content;
    if (!entry.sourcePath.isEmpty()) {
      QString srcErr;
      if (!validateSafeRelativeOutputPath(entry.sourcePath, &srcErr)) {
        if (errorOut) *errorOut = srcErr;
        return false;
      }
      const QFileInfo srcFi(templateBaseDir.filePath(entry.sourcePath));
      const QString canonSrc = srcFi.canonicalFilePath();
      if (!srcFi.exists() || !srcFi.isFile() ||
          (!canonicalBase.isEmpty() && !canonSrc.startsWith(canonicalBase + QLatin1Char('/')))) {
        if (errorOut) {
          *errorOut = QStringLiteral("Template source file '%1' is missing or escapes the templates directory.")
                          .arg(entry.sourcePath);
        }
        return false;
      }
      QFile sf(canonSrc);
      if (!sf.open(QIODevice::ReadOnly | QIODevice::Text)) {
        if (errorOut) *errorOut = QStringLiteral("Failed to read template source '%1'.").arg(entry.sourcePath);
        return false;
      }
      rawContent = QString::fromUtf8(sf.readAll());
      sf.close();
    }

    const QString renderedContent = substitutePlaceholders(rawContent, ctx);
    outFiles->append({renderedRel, renderedContent, entry.executable});
  }

  if (outFiles->isEmpty()) {
    if (errorOut) *errorOut = QStringLiteral("Custom template '%1' produced no files.").arg(tmpl.name);
    return false;
  }
  return true;
}

}  // namespace gridlock::core
