/**
 * @file PluginIdeBridgeStores.cpp
 * @brief Thread-safe QtCore-only bridge stores for ABI v2.2 plugin formatters and file-tree icons.
 */

#include "PluginIdeBridgeStores.hpp"

#include <QFileInfo>

#include <algorithm>

namespace gridlock::core::plugins {

namespace {

QString normalizeExtNoDot(const QString& raw) {
  QString ext = raw.trimmed().toLower();
  while (ext.startsWith(QLatin1Char('.'))) ext.remove(0, 1);
  return ext;
}

QString normalizeExtWithDot(const QString& raw) {
  QString ext = raw.trimmed();
  if (ext.isEmpty()) return {};
  if (!ext.startsWith(QLatin1Char('.'))) ext.prepend(QLatin1Char('.'));
  return ext.size() > 1 ? ext : QString();
}

}  // namespace

PluginFormatterStore& PluginFormatterStore::instance() {
  static PluginFormatterStore s_instance;
  return s_instance;
}

bool PluginFormatterStore::registerFormatter(PluginFormatterSpec spec) {
  spec.id = spec.id.trimmed();
  if (spec.id.isEmpty()) return false;
  QStringList normExts;
  for (const QString& raw : spec.extensions) {
    const QString e = normalizeExtNoDot(raw);
    if (!e.isEmpty() && !normExts.contains(e)) normExts.append(e);
  }
  spec.extensions = std::move(normExts);

  std::lock_guard<std::mutex> lock(m_mutex);
  for (auto& existing : m_entries) {
    if (existing.id == spec.id) {
      existing = std::move(spec);
      return true;
    }
  }
  m_entries.push_back(std::move(spec));
  return true;
}

bool PluginFormatterStore::unregisterFormatter(const QString& id) {
  const QString key = id.trimmed();
  if (key.isEmpty()) return false;
  std::lock_guard<std::mutex> lock(m_mutex);
  const auto oldSize = m_entries.size();
  m_entries.erase(
      std::remove_if(m_entries.begin(), m_entries.end(),
                     [&](const PluginFormatterSpec& e) { return e.id == key; }),
      m_entries.end());
  return m_entries.size() != oldSize;
}

void PluginFormatterStore::clear() {
  std::lock_guard<std::mutex> lock(m_mutex);
  m_entries.clear();
}

std::optional<PluginFormatterSpec> PluginFormatterStore::findById(const QString& id) const {
  const QString key = id.trimmed();
  if (key.isEmpty()) return std::nullopt;
  std::lock_guard<std::mutex> lock(m_mutex);
  for (const auto& entry : m_entries) {
    if (entry.id == key) return entry;
  }
  return std::nullopt;
}

std::optional<PluginFormatterSpec> PluginFormatterStore::findForFile(const QString& filePath) const {
  const QString ext = normalizeExtNoDot(QFileInfo(filePath.trimmed()).suffix());
  if (ext.isEmpty()) return std::nullopt;
  std::lock_guard<std::mutex> lock(m_mutex);
  const PluginFormatterSpec* best = nullptr;
  for (const auto& entry : m_entries) {
    if (!entry.extensions.contains(ext)) continue;
    if (!best || entry.priority >= best->priority) {
      best = &entry;
    }
  }
  return best ? std::optional<PluginFormatterSpec>(*best) : std::nullopt;
}

std::vector<PluginFormatterSpec> PluginFormatterStore::allFormatters() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_entries;
}

PluginFileIconStore& PluginFileIconStore::instance() {
  static PluginFileIconStore s_instance;
  return s_instance;
}

bool PluginFileIconStore::registerIcon(PluginFileIconSpec spec) {
  spec.id = spec.id.trimmed();
  if (spec.id.isEmpty()) return false;
  QStringList normExact;
  for (const QString& name : spec.exactFileNames) {
    const QString t = name.trimmed();
    if (!t.isEmpty() && !normExact.contains(t)) normExact.append(t);
  }
  spec.exactFileNames = std::move(normExact);

  QStringList normExts;
  for (const QString& raw : spec.extensions) {
    const QString e = normalizeExtWithDot(raw);
    if (!e.isEmpty() && !normExts.contains(e)) normExts.append(e);
  }
  spec.extensions = std::move(normExts);

  std::lock_guard<std::mutex> lock(m_mutex);
  for (auto& existing : m_entries) {
    if (existing.id == spec.id) {
      existing = std::move(spec);
      m_generation.fetch_add(1u, std::memory_order_acq_rel);
      return true;
    }
  }
  m_entries.push_back(std::move(spec));
  m_generation.fetch_add(1u, std::memory_order_acq_rel);
  return true;
}

bool PluginFileIconStore::unregisterIcon(const QString& id) {
  const QString key = id.trimmed();
  if (key.isEmpty()) return false;
  std::lock_guard<std::mutex> lock(m_mutex);
  const auto oldSize = m_entries.size();
  m_entries.erase(
      std::remove_if(m_entries.begin(), m_entries.end(),
                     [&](const PluginFileIconSpec& e) { return e.id == key; }),
      m_entries.end());
  if (m_entries.size() != oldSize) {
    m_generation.fetch_add(1u, std::memory_order_acq_rel);
    return true;
  }
  return false;
}

void PluginFileIconStore::clear() {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (!m_entries.empty()) {
    m_entries.clear();
    m_generation.fetch_add(1u, std::memory_order_acq_rel);
  }
}

std::optional<PluginFileIconSpec> PluginFileIconStore::findById(const QString& id) const {
  const QString key = id.trimmed();
  if (key.isEmpty()) return std::nullopt;
  std::lock_guard<std::mutex> lock(m_mutex);
  for (const auto& entry : m_entries) {
    if (entry.id == key) return entry;
  }
  return std::nullopt;
}

std::vector<PluginFileIconSpec> PluginFileIconStore::allIcons() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_entries;
}

}  // namespace gridlock::core::plugins
