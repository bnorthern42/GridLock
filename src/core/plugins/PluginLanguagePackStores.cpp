/**
 * @file PluginLanguagePackStores.cpp
 * @brief Thread-safe QtCore-only bridge stores for ABI v2.2 plugin language metadata
 *        and compiler/tool diagnostic parsers.
 */

#include "PluginLanguagePackStores.hpp"

#include <QFileInfo>

#include <algorithm>

namespace gridlock::core::plugins {

namespace {

QString normalizeExtNoDot(const QString& raw) {
  QString ext = raw.trimmed().toLower();
  while (ext.startsWith(QLatin1Char('.'))) ext.remove(0, 1);
  return ext;
}

QString extractBaseName(const QString& filePathOrName) {
  const QString trimmed = filePathOrName.trimmed();
  if (trimmed.isEmpty()) return {};
  const QString base = QFileInfo(trimmed).fileName();
  return base.isEmpty() ? trimmed : base;
}

}  // namespace

PluginLanguageMetadataStore& PluginLanguageMetadataStore::instance() {
  static PluginLanguageMetadataStore s_instance;
  return s_instance;
}

bool PluginLanguageMetadataStore::registerMetadata(PluginLanguageMetadataSpec spec) {
  spec.languageId = spec.languageId.trimmed().toLower();
  spec.displayName = spec.displayName.trimmed();
  if (spec.languageId.isEmpty() || spec.displayName.isEmpty()) return false;

  QStringList normExts;
  for (const QString& raw : spec.extensions) {
    const QString e = normalizeExtNoDot(raw);
    if (!e.isEmpty() && !normExts.contains(e)) normExts.append(e);
  }
  spec.extensions = std::move(normExts);

  QStringList normExact;
  for (const QString& raw : spec.exactFileNames) {
    const QString t = raw.trimmed();
    if (!t.isEmpty() && !normExact.contains(t)) normExact.append(t);
  }
  spec.exactFileNames = std::move(normExact);
  if (spec.extensions.isEmpty() && spec.exactFileNames.isEmpty()) return false;

  std::lock_guard<std::mutex> lock(m_mutex);
  for (auto& existing : m_entries) {
    if (existing.languageId == spec.languageId) {
      existing = std::move(spec);
      m_generation.fetch_add(1u, std::memory_order_acq_rel);
      return true;
    }
  }
  m_entries.push_back(std::move(spec));
  m_generation.fetch_add(1u, std::memory_order_acq_rel);
  return true;
}

bool PluginLanguageMetadataStore::unregisterMetadata(const QString& languageId) {
  const QString key = languageId.trimmed().toLower();
  if (key.isEmpty()) return false;
  std::lock_guard<std::mutex> lock(m_mutex);
  const auto oldSize = m_entries.size();
  m_entries.erase(
      std::remove_if(m_entries.begin(), m_entries.end(),
                     [&](const PluginLanguageMetadataSpec& e) { return e.languageId == key; }),
      m_entries.end());
  if (m_entries.size() != oldSize) {
    m_generation.fetch_add(1u, std::memory_order_acq_rel);
    return true;
  }
  return false;
}

void PluginLanguageMetadataStore::clear() {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (!m_entries.empty()) {
    m_entries.clear();
    m_generation.fetch_add(1u, std::memory_order_acq_rel);
  }
}

std::optional<PluginLanguageMetadataSpec> PluginLanguageMetadataStore::findByLanguageId(
    const QString& languageId) const {
  const QString key = languageId.trimmed().toLower();
  if (key.isEmpty()) return std::nullopt;
  std::lock_guard<std::mutex> lock(m_mutex);
  for (const auto& entry : m_entries) {
    if (entry.languageId == key) return entry;
  }
  return std::nullopt;
}

std::optional<PluginLanguageMetadataSpec> PluginLanguageMetadataStore::findForFile(
    const QString& filePathOrName) const {
  const QString base = extractBaseName(filePathOrName);
  if (base.isEmpty()) return std::nullopt;
  const QString baseLower = base.toLower();

  std::lock_guard<std::mutex> lock(m_mutex);
  if (m_entries.empty()) return std::nullopt;

  // 1. Exact filename match (case-sensitive preferred, then case-insensitive).
  const PluginLanguageMetadataSpec* ciExact = nullptr;
  for (const auto& entry : m_entries) {
    for (const QString& name : entry.exactFileNames) {
      if (name == base) return entry;
      if (!ciExact && name.compare(base, Qt::CaseInsensitive) == 0) ciExact = &entry;
    }
  }
  if (ciExact) return *ciExact;

  // 2. Longest case-insensitive extension match (supports compound suffixes like `.sub.toy`).
  const PluginLanguageMetadataSpec* best = nullptr;
  qsizetype bestLen = -1;
  for (const auto& entry : m_entries) {
    for (const QString& ext : entry.extensions) {
      const QString suffix = QLatin1Char('.') + ext;
      if (baseLower.size() > suffix.size() && baseLower.endsWith(suffix)) {
        if (suffix.size() > bestLen) {
          bestLen = suffix.size();
          best = &entry;
        }
      }
    }
  }
  return best ? std::optional<PluginLanguageMetadataSpec>(*best) : std::nullopt;
}

std::vector<PluginLanguageMetadataSpec> PluginLanguageMetadataStore::allMetadata() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_entries;
}

QStringList PluginLanguageMetadataStore::allExtensions() const {
  QStringList out;
  std::lock_guard<std::mutex> lock(m_mutex);
  for (const auto& entry : m_entries) {
    for (const QString& ext : entry.extensions) {
      if (!out.contains(ext)) out.append(ext);
    }
  }
  return out;
}

QStringList PluginLanguageMetadataStore::allExactFileNames() const {
  QStringList out;
  std::lock_guard<std::mutex> lock(m_mutex);
  for (const auto& entry : m_entries) {
    for (const QString& name : entry.exactFileNames) {
      if (!out.contains(name)) out.append(name);
    }
  }
  return out;
}

size_t PluginLanguageMetadataStore::count() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_entries.size();
}

PluginDiagnosticParserStore& PluginDiagnosticParserStore::instance() {
  static PluginDiagnosticParserStore s_instance;
  return s_instance;
}

bool PluginDiagnosticParserStore::registerParser(PluginDiagnosticParserSpec spec) {
  spec.parserId = spec.parserId.trimmed().toLower();
  if (spec.parserId.isEmpty() || !spec.parseLine) return false;

  std::unique_lock<std::shared_mutex> lock(m_mutex);
  bool replaced = false;
  for (auto& existing : m_entries) {
    if (existing.parserId == spec.parserId) {
      existing = std::move(spec);
      replaced = true;
      break;
    }
  }
  if (!replaced) {
    m_entries.push_back(std::move(spec));
  }
  std::stable_sort(m_entries.begin(), m_entries.end(),
                   [](const PluginDiagnosticParserSpec& a, const PluginDiagnosticParserSpec& b) {
                     if (a.priority != b.priority) return a.priority > b.priority;
                     return a.parserId < b.parserId;
                   });
  return true;
}

bool PluginDiagnosticParserStore::unregisterParser(const QString& parserId) {
  const QString key = parserId.trimmed().toLower();
  if (key.isEmpty()) return false;
  std::unique_lock<std::shared_mutex> lock(m_mutex);
  const auto oldSize = m_entries.size();
  m_entries.erase(
      std::remove_if(m_entries.begin(), m_entries.end(),
                     [&](const PluginDiagnosticParserSpec& e) { return e.parserId == key; }),
      m_entries.end());
  return m_entries.size() != oldSize;
}

void PluginDiagnosticParserStore::clear() {
  std::unique_lock<std::shared_mutex> lock(m_mutex);
  m_entries.clear();
}

bool PluginDiagnosticParserStore::hasParser(const QString& parserId) const {
  const QString key = parserId.trimmed().toLower();
  if (key.isEmpty()) return false;
  std::shared_lock<std::shared_mutex> lock(m_mutex);
  for (const auto& entry : m_entries) {
    if (entry.parserId == key) return true;
  }
  return false;
}

size_t PluginDiagnosticParserStore::parserCount() const {
  std::shared_lock<std::shared_mutex> lock(m_mutex);
  return m_entries.size();
}

bool PluginDiagnosticParserStore::parseLine(const QString& line,
                                            const QString& workingDir,
                                            QVector<PluginParsedDiagnostic>& outDiags) const {
  std::shared_lock<std::shared_mutex> lock(m_mutex);
  if (m_entries.empty()) return false;
  for (const auto& entry : m_entries) {
    if (!entry.parseLine) continue;
    QVector<PluginParsedDiagnostic> candidate;
    if (entry.parseLine(line, workingDir, candidate)) {
      outDiags = std::move(candidate);
      return true;
    }
  }
  return false;
}

}  // namespace gridlock::core::plugins
