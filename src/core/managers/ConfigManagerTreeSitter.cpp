/**
 * @file ConfigManagerTreeSitter.cpp
 * @brief Persistence, normalization, and effective-policy resolution for `[treesitter]` in `config.toml`.
 */

#include "ConfigManager.hpp"
#include "ConfigTomlState.hpp"

#include <QFileInfo>

#include <algorithm>
#include <string>

namespace gridlock::core {

using detail::ensureChildTable;

namespace {

TreeSitterLanguageConfig makeDefaultLanguage(const QString& id) {
  TreeSitterLanguageConfig cfg;
  cfg.id = id;
  return cfg;
}

TreeSitterLanguageConfig makeBuiltIn(const char* id, std::initializer_list<const char*> exts) {
  TreeSitterLanguageConfig cfg;
  cfg.id = QString::fromLatin1(id);
  cfg.enabled = true;
  cfg.highlight = true;
  for (const char* e : exts) cfg.extensions.append(QString::fromLatin1(e));
  return cfg;
}

QString extractExtensionLower(const QString& filePath) {
  const QString trimmed = filePath.trimmed();
  if (trimmed.isEmpty()) return {};
  const int slash = (std::max)(trimmed.lastIndexOf(QLatin1Char('/')), trimmed.lastIndexOf(QLatin1Char('\\')));
  const QString base = (slash >= 0) ? trimmed.mid(slash + 1) : trimmed;
  const int dot = base.lastIndexOf(QLatin1Char('.'));
  if (dot < 0) return {};
  return base.mid(dot).toLower();
}

}  // namespace

QVector<TreeSitterLanguageConfig> TreeSitterConfig::builtInLanguages() {
  return {
      makeBuiltIn("c", {".c"}),
      makeBuiltIn("cpp", {".cpp", ".cxx", ".cc", ".c++", ".hpp", ".hxx", ".hh", ".h", ".cu", ".cuh"}),
      makeBuiltIn("fortran", {".f", ".for", ".f77", ".f90", ".f95", ".f03", ".f08"}),
      makeBuiltIn("lua", {".lua"}),
      makeBuiltIn("assembly", {".s", ".asm", ".inc"}),
      makeBuiltIn("nasm", {".nasm"}),
      makeBuiltIn("markdown", {".md", ".markdown", ".mdx", ".mkd"}),
      makeBuiltIn("odin", {".odin"}),
      makeBuiltIn("zig", {".zig", ".zon"}),
      makeBuiltIn("rust", {".rs"}),
  };
}

QString TreeSitterConfig::normalizeLanguageId(const QString& raw) {
  return raw.trimmed().toLower();
}

QStringList TreeSitterConfig::normalizeExtensions(const QStringList& raw) {
  QStringList out;
  for (const QString& entry : raw) {
    QString ext = entry.trimmed().toLower();
    if (ext.isEmpty()) continue;
    if (!ext.startsWith(QLatin1Char('.'))) ext.prepend(QLatin1Char('.'));
    if (ext.size() <= 1) continue;
    if (!out.contains(ext)) out.append(ext);
  }
  return out;
}

QString TreeSitterConfig::normalizeOnMissingGrammar(const QString& raw) {
  const QString low = raw.trimmed().toLower();
  return (low == QLatin1String("plain")) ? QStringLiteral("plain") : QStringLiteral("fallback");
}

std::optional<TreeSitterLanguageConfig> TreeSitterConfig::builtInLanguage(const QString& langId) {
  const QString norm = normalizeLanguageId(langId);
  for (const auto& lang : builtInLanguages()) {
    if (lang.id == norm) return lang;
  }
  return std::nullopt;
}

bool TreeSitterConfig::matchesBuiltInDefault(const TreeSitterLanguageConfig& candidate) {
  const auto def = builtInLanguage(candidate.id);
  if (!def.has_value()) return false;
  return candidate.enabled == def->enabled &&
         candidate.highlight == def->highlight &&
         !candidate.injections.has_value() &&
         !candidate.folds.has_value() &&
         !candidate.indents.has_value() &&
         normalizeExtensions(candidate.extensions) == def->extensions &&
         candidate.grammarPath.trimmed().isEmpty() &&
         candidate.queryDir.trimmed().isEmpty();
}

TreeSitterLanguageConfig TreeSitterConfig::effectiveLanguageConfig(const QString& langId) const {
  const QString norm = normalizeLanguageId(langId);
  TreeSitterLanguageConfig base = builtInLanguage(norm).value_or(makeDefaultLanguage(norm));
  if (const auto it = languageOverrides.constFind(norm); it != languageOverrides.constEnd()) {
    const TreeSitterLanguageConfig& ov = it.value();
    base.enabled = ov.enabled;
    base.highlight = ov.highlight;
    base.injections = ov.injections;
    base.folds = ov.folds;
    base.indents = ov.indents;
    if (!ov.extensions.isEmpty()) base.extensions = normalizeExtensions(ov.extensions);
    base.grammarPath = ov.grammarPath.trimmed();
    base.queryDir = ov.queryDir.trimmed();
  }
  return base;
}

bool TreeSitterConfig::effectiveParsingEnabled(const QString& langId) const {
  return enabled && effectiveLanguageConfig(langId).enabled;
}

bool TreeSitterConfig::effectiveHighlightEnabled(const QString& langId) const {
  const auto lang = effectiveLanguageConfig(langId);
  return enabled && highlight && lang.enabled && lang.highlight;
}

bool TreeSitterConfig::effectiveInjectionsEnabled(const QString& langId) const {
  const auto lang = effectiveLanguageConfig(langId);
  return enabled && lang.enabled && lang.injections.value_or(injections);
}

bool TreeSitterConfig::effectiveFoldsEnabled(const QString& langId) const {
  const auto lang = effectiveLanguageConfig(langId);
  return enabled && lang.enabled && lang.folds.value_or(folds);
}

bool TreeSitterConfig::effectiveIndentsEnabled(const QString& langId) const {
  const auto lang = effectiveLanguageConfig(langId);
  return enabled && lang.enabled && lang.indents.value_or(indents);
}

bool TreeSitterConfig::exceedsMaxFileSize(size_t byteLength) const noexcept {
  if (maxFileSizeKb <= 0) return false;
  return byteLength > static_cast<size_t>(maxFileSizeKb) * 1024u;
}

TreeSitterHighlightMode TreeSitterConfig::resolveHighlightMode(const QString& langId,
                                                               size_t byteLength,
                                                               bool grammarAvailable) const {
  const auto lang = effectiveLanguageConfig(langId);
  if (!highlight || !lang.highlight) {
    return TreeSitterHighlightMode::Plain;
  }
  if (!enabled || !lang.enabled || exceedsMaxFileSize(byteLength) || !grammarAvailable) {
    return (normalizeOnMissingGrammar(onMissingGrammar) == QLatin1String("plain"))
               ? TreeSitterHighlightMode::Plain
               : TreeSitterHighlightMode::LexicalFallback;
  }
  return TreeSitterHighlightMode::TreeSitter;
}

QString TreeSitterConfig::languageIdForPath(const QString& filePath) const {
  const QString ext = extractExtensionLower(filePath);
  if (ext.isEmpty()) return {};
  for (auto it = languageOverrides.constBegin(); it != languageOverrides.constEnd(); ++it) {
    const QStringList exts = normalizeExtensions(it.value().extensions);
    if (exts.contains(ext)) return it.key();
  }
  for (const auto& def : builtInLanguages()) {
    if (languageOverrides.contains(def.id) && !languageOverrides.value(def.id).extensions.isEmpty()) {
      continue;
    }
    if (def.extensions.contains(ext)) return def.id;
  }
  return {};
}

TreeSitterConfig ConfigManager::treeSitterConfig() const {
  TreeSitterConfig cfg;
  if (!m_tomlState) return cfg;
  const auto* tsTbl = m_tomlState->config["treesitter"].as_table();
  if (!tsTbl) return cfg;

  cfg.enabled = (*tsTbl)["enabled"].value_or(cfg.enabled);
  cfg.highlight = (*tsTbl)["highlight"].value_or(cfg.highlight);
  cfg.injections = (*tsTbl)["injections"].value_or(cfg.injections);
  cfg.folds = (*tsTbl)["folds"].value_or(cfg.folds);
  cfg.indents = (*tsTbl)["indents"].value_or(cfg.indents);
  cfg.maxFileSizeKb = std::clamp(
      static_cast<int>((*tsTbl)["max_file_size_kb"].value_or(int64_t{cfg.maxFileSizeKb})), 1, 1024 * 1024);
  if (auto sv = (*tsTbl)["on_missing_grammar"].value<std::string>()) {
    cfg.onMissingGrammar = TreeSitterConfig::normalizeOnMissingGrammar(QString::fromStdString(*sv));
  }
  cfg.preferLspSemantic = (*tsTbl)["prefer_lsp_semantic"].value_or(cfg.preferLspSemantic);

  if (const auto* dirsArr = (*tsTbl)["grammar_dirs"].as_array()) {
    for (const auto& elem : *dirsArr) {
      if (auto sv = elem.value<std::string>()) {
        const QString p = QString::fromStdString(*sv).trimmed();
        if (!p.isEmpty() && !cfg.grammarDirs.contains(p)) cfg.grammarDirs.append(p);
      }
    }
  }

  if (const auto* langsTbl = (*tsTbl)["languages"].as_table()) {
    for (const auto& [k, v] : *langsTbl) {
      const auto* lTbl = v.as_table();
      if (!lTbl) continue;
      const QString id = TreeSitterConfig::normalizeLanguageId(QString::fromStdString(std::string(k.str())));
      if (id.isEmpty()) continue;
      TreeSitterLanguageConfig lc = TreeSitterConfig::builtInLanguage(id).value_or(makeDefaultLanguage(id));
      lc.id = id;
      lc.enabled = (*lTbl)["enabled"].value_or(lc.enabled);
      lc.highlight = (*lTbl)["highlight"].value_or(lc.highlight);
      if (auto bv = (*lTbl)["injections"].value<bool>()) lc.injections = *bv;
      if (auto bv = (*lTbl)["folds"].value<bool>()) lc.folds = *bv;
      if (auto bv = (*lTbl)["indents"].value<bool>()) lc.indents = *bv;
      if (const auto* extArr = (*lTbl)["extensions"].as_array()) {
        QStringList rawExts;
        for (const auto& e : *extArr) {
          if (auto sv = e.value<std::string>()) rawExts.append(QString::fromStdString(*sv));
        }
        lc.extensions = TreeSitterConfig::normalizeExtensions(rawExts);
      }
      if (auto sv = (*lTbl)["grammar_path"].value<std::string>()) {
        lc.grammarPath = QString::fromStdString(*sv).trimmed();
      }
      if (auto sv = (*lTbl)["query_dir"].value<std::string>()) {
        lc.queryDir = QString::fromStdString(*sv).trimmed();
      }
      cfg.languageOverrides.insert(id, std::move(lc));
    }
  }
  return cfg;
}

void ConfigManager::saveTreeSitterConfig(const TreeSitterConfig& rawCfg) {
  if (!m_tomlState) return;
  if (m_globalConfigPath.isEmpty()) loadConfig();

  TreeSitterConfig cfg = rawCfg;
  cfg.maxFileSizeKb = std::clamp(cfg.maxFileSizeKb, 1, 1024 * 1024);
  cfg.onMissingGrammar = TreeSitterConfig::normalizeOnMissingGrammar(cfg.onMissingGrammar);

  auto& tsTbl = ensureChildTable(m_tomlState->config, "treesitter");
  tsTbl.insert_or_assign("enabled", cfg.enabled);
  tsTbl.insert_or_assign("highlight", cfg.highlight);
  tsTbl.insert_or_assign("injections", cfg.injections);
  tsTbl.insert_or_assign("folds", cfg.folds);
  tsTbl.insert_or_assign("indents", cfg.indents);
  tsTbl.insert_or_assign("max_file_size_kb", static_cast<int64_t>(cfg.maxFileSizeKb));
  tsTbl.insert_or_assign("on_missing_grammar", cfg.onMissingGrammar.toStdString());
  tsTbl.insert_or_assign("prefer_lsp_semantic", cfg.preferLspSemantic);

  toml::array dirsArr;
  QStringList cleanDirs;
  for (const QString& d : cfg.grammarDirs) {
    const QString t = d.trimmed();
    if (!t.isEmpty() && !cleanDirs.contains(t)) {
      cleanDirs.append(t);
      dirsArr.push_back(t.toStdString());
    }
  }
  cfg.grammarDirs = cleanDirs;
  tsTbl.insert_or_assign("grammar_dirs", std::move(dirsArr));

  toml::table langsTbl;
  QMap<QString, TreeSitterLanguageConfig> prunedOverrides;
  for (auto it = cfg.languageOverrides.constBegin(); it != cfg.languageOverrides.constEnd(); ++it) {
    const QString id = TreeSitterConfig::normalizeLanguageId(it.key());
    if (id.isEmpty()) continue;
    TreeSitterLanguageConfig lc = it.value();
    lc.id = id;
    lc.extensions = TreeSitterConfig::normalizeExtensions(lc.extensions);
    if (lc.extensions.isEmpty()) {
      if (const auto def = TreeSitterConfig::builtInLanguage(id); def.has_value()) {
        lc.extensions = def->extensions;
      }
    }
    lc.grammarPath = lc.grammarPath.trimmed();
    lc.queryDir = lc.queryDir.trimmed();
    if (TreeSitterConfig::matchesBuiltInDefault(lc)) {
      continue;
    }
    prunedOverrides.insert(id, lc);

    toml::table lTbl;
    lTbl.insert_or_assign("enabled", lc.enabled);
    lTbl.insert_or_assign("highlight", lc.highlight);
    if (lc.injections.has_value()) lTbl.insert_or_assign("injections", *lc.injections);
    if (lc.folds.has_value()) lTbl.insert_or_assign("folds", *lc.folds);
    if (lc.indents.has_value()) lTbl.insert_or_assign("indents", *lc.indents);
    if (!lc.extensions.isEmpty()) {
      toml::array extArr;
      for (const QString& ext : lc.extensions) extArr.push_back(ext.toStdString());
      lTbl.insert_or_assign("extensions", std::move(extArr));
    }
    if (!lc.grammarPath.isEmpty()) lTbl.insert_or_assign("grammar_path", lc.grammarPath.toStdString());
    if (!lc.queryDir.isEmpty()) lTbl.insert_or_assign("query_dir", lc.queryDir.toStdString());
    langsTbl.insert_or_assign(id.toStdString(), std::move(lTbl));
  }
  cfg.languageOverrides = std::move(prunedOverrides);

  if (langsTbl.empty()) {
    tsTbl.erase("languages");
  } else {
    tsTbl.insert_or_assign("languages", std::move(langsTbl));
  }

  saveGlobalConfig();

  m_treeSitterConfigListeners.erase(
      std::remove_if(m_treeSitterConfigListeners.begin(), m_treeSitterConfigListeners.end(),
                     [](const auto& entry) { return entry.first.isNull(); }),
      m_treeSitterConfigListeners.end());
  const auto snap = m_treeSitterConfigListeners;
  for (const auto& [ctx, cb] : snap) {
    if (ctx && cb) cb(cfg);
  }
}

void ConfigManager::registerTreeSitterConfigListener(
    QObject* context, std::function<void(const TreeSitterConfig&)> callback) {
  if (!context || !callback) return;
  m_treeSitterConfigListeners.erase(
      std::remove_if(m_treeSitterConfigListeners.begin(), m_treeSitterConfigListeners.end(),
                     [](const auto& entry) { return entry.first.isNull(); }),
      m_treeSitterConfigListeners.end());
  m_treeSitterConfigListeners.emplace_back(QPointer<QObject>(context), std::move(callback));
}

}  // namespace gridlock::core
