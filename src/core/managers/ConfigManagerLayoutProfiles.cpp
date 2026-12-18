#include "ConfigManager.hpp"
#include "ConfigTomlState.hpp"

#include <algorithm>

#include <QRegularExpression>

namespace gridlock::core {

namespace {

QVector<LayoutProfile> defaultBuiltInProfiles() {
  return {
      LayoutProfile{QStringLiteral("source"), QStringLiteral("Source"), true, QString(),
                    {QStringLiteral("Project / Files"), QStringLiteral("Symbols"),
                     QStringLiteral("Build Output"), QStringLiteral("Code Diagnostics"),
                     QStringLiteral("Find in Files"), QStringLiteral("Terminal")}},
      LayoutProfile{QStringLiteral("debug"), QStringLiteral("Debug"), true, QString(),
                    {QStringLiteral("Project / Files"), QStringLiteral("Variables"),
                     QStringLiteral("Watch"), QStringLiteral("Call Stack"),
                     QStringLiteral("Breakpoints"), QStringLiteral("Disassembly / CFG"),
                     QStringLiteral("Registers & SIMD"), QStringLiteral("Memory View"),
                     QStringLiteral("GDB / LLDB Console"), QStringLiteral("Evaluator")}},
      LayoutProfile{QStringLiteral("binary"), QStringLiteral("Binary"), true, QString(),
                    {QStringLiteral("Disassembly / CFG"), QStringLiteral("Registers & SIMD"),
                     QStringLiteral("Memory View"), QStringLiteral("GDB / LLDB Console"),
                     QStringLiteral("Symbols"), QStringLiteral("Breakpoints")}},
  };
}

QString slugifyProfileId(const QString& name, const QVector<LayoutProfile>& existing) {
  QString base = name.trimmed().toLower();
  base.replace(QRegularExpression(QStringLiteral(R"([^a-z0-9]+)")), QStringLiteral("_"));
  base.remove(QRegularExpression(QStringLiteral(R"(^_+|_+$)")));
  if (base.isEmpty()) base = QStringLiteral("profile");

  auto idTaken = [&](const QString& cand) {
    return std::any_of(existing.cbegin(), existing.cend(),
                       [&](const LayoutProfile& p) { return p.id == cand; });
  };
  if (!idTaken(base)) return base;
  for (int i = 2; i < 10000; ++i) {
    const QString cand = QStringLiteral("%1_%2").arg(base).arg(i);
    if (!idTaken(cand)) return cand;
  }
  return base + QStringLiteral("_custom");
}

void writeProfilesToToml(ConfigTomlState& state,
                         const QString& activeId,
                         const QVector<LayoutProfile>& profiles) {
  toml::table rootTbl;
  rootTbl.insert_or_assign("active", activeId.toStdString());
  toml::array arr;
  for (const auto& p : profiles) {
    toml::table item;
    item.insert_or_assign("id", p.id.toStdString());
    item.insert_or_assign("name", p.name.toStdString());
    item.insert_or_assign("is_built_in", p.isBuiltIn);
    item.insert_or_assign("window_state_base64", p.windowStateBase64.toStdString());
    toml::array docks;
    for (const QString& d : p.visibleDocks) {
      docks.push_back(d.toStdString());
    }
    item.insert_or_assign("visible_docks", std::move(docks));
    arr.push_back(std::move(item));
  }
  rootTbl.insert_or_assign("profiles", std::move(arr));
  state.config.insert_or_assign("layout_profiles", std::move(rootTbl));
}

}  // namespace

QVector<LayoutProfile> ConfigManager::layoutProfiles() const {
  QVector<LayoutProfile> result;
  if (m_tomlState) {
    if (const auto* lpTbl = m_tomlState->config["layout_profiles"].as_table()) {
      if (const auto* arr = lpTbl->get_as<toml::array>("profiles")) {
        for (const auto& elem : *arr) {
          const auto* tbl = elem.as_table();
          if (!tbl) continue;
          LayoutProfile p;
          p.id = QString::fromStdString((*tbl)["id"].value_or(std::string()));
          p.name = QString::fromStdString((*tbl)["name"].value_or(std::string()));
          p.isBuiltIn = (*tbl)["is_built_in"].value_or(false);
          p.windowStateBase64 =
              QString::fromStdString((*tbl)["window_state_base64"].value_or(std::string()));
          if (const auto* dArr = tbl->get_as<toml::array>("visible_docks")) {
            for (const auto& d : *dArr) {
              if (const auto* s = d.as_string()) {
                p.visibleDocks.append(QString::fromStdString(s->get()));
              }
            }
          }
          if (!p.id.isEmpty() && !p.name.isEmpty()) {
            result.append(std::move(p));
          }
        }
      }
    }
  }

  // Seed any missing built-in defaults (Source, Debug, Binary) in canonical order.
  const QVector<LayoutProfile> defaults = defaultBuiltInProfiles();
  for (int i = defaults.size() - 1; i >= 0; --i) {
    const auto& def = defaults.at(i);
    const bool present = std::any_of(result.cbegin(), result.cend(),
                                     [&](const LayoutProfile& p) { return p.id == def.id; });
    if (!present) {
      result.prepend(def);
    }
  }
  return result;
}

QString ConfigManager::activeLayoutProfileId() const {
  QString active = QStringLiteral("source");
  if (m_tomlState) {
    if (const auto* lpTbl = m_tomlState->config["layout_profiles"].as_table()) {
      const std::string s = (*lpTbl)["active"].value_or(std::string("source"));
      if (!s.empty()) active = QString::fromStdString(s);
    }
  }
  const auto profiles = layoutProfiles();
  const bool found = std::any_of(profiles.cbegin(), profiles.cend(),
                                 [&](const LayoutProfile& p) { return p.id == active; });
  return found ? active : QStringLiteral("source");
}

bool ConfigManager::setActiveLayoutProfile(const QString& id) {
  if (!m_tomlState) return false;
  if (m_globalConfigPath.isEmpty()) loadConfig();
  auto profiles = layoutProfiles();
  const bool found = std::any_of(profiles.cbegin(), profiles.cend(),
                                 [&](const LayoutProfile& p) { return p.id == id; });
  if (!found) return false;
  writeProfilesToToml(*m_tomlState, id, profiles);
  saveGlobalConfig();
  return true;
}

QString ConfigManager::addLayoutProfile(const QString& name,
                                        const QString& windowStateBase64,
                                        const QStringList& visibleDocks) {
  if (!m_tomlState) return {};
  const QString trimmed = name.trimmed();
  if (trimmed.isEmpty()) return {};
  if (m_globalConfigPath.isEmpty()) loadConfig();

  auto profiles = layoutProfiles();
  const bool dup = std::any_of(profiles.cbegin(), profiles.cend(), [&](const LayoutProfile& p) {
    return p.name.compare(trimmed, Qt::CaseInsensitive) == 0;
  });
  if (dup) return {};

  LayoutProfile added;
  added.id = slugifyProfileId(trimmed, profiles);
  added.name = trimmed;
  added.isBuiltIn = false;
  added.windowStateBase64 = windowStateBase64;
  added.visibleDocks = visibleDocks;
  profiles.append(added);

  writeProfilesToToml(*m_tomlState, activeLayoutProfileId(), profiles);
  saveGlobalConfig();
  return added.id;
}

bool ConfigManager::updateLayoutProfileState(const QString& id,
                                             const QString& windowStateBase64,
                                             const QStringList& visibleDocks) {
  if (!m_tomlState) return false;
  if (m_globalConfigPath.isEmpty()) loadConfig();
  auto profiles = layoutProfiles();
  bool updated = false;
  for (auto& p : profiles) {
    if (p.id == id) {
      p.windowStateBase64 = windowStateBase64;
      p.visibleDocks = visibleDocks;
      updated = true;
      break;
    }
  }
  if (!updated) return false;
  writeProfilesToToml(*m_tomlState, activeLayoutProfileId(), profiles);
  saveGlobalConfig();
  return true;
}

bool ConfigManager::renameLayoutProfile(const QString& id, const QString& newName) {
  if (!m_tomlState) return false;
  const QString trimmed = newName.trimmed();
  if (trimmed.isEmpty()) return false;
  if (m_globalConfigPath.isEmpty()) loadConfig();

  auto profiles = layoutProfiles();
  const bool dup = std::any_of(profiles.cbegin(), profiles.cend(), [&](const LayoutProfile& p) {
    return p.id != id && p.name.compare(trimmed, Qt::CaseInsensitive) == 0;
  });
  if (dup) return false;

  bool found = false;
  for (auto& p : profiles) {
    if (p.id == id) {
      p.name = trimmed;
      found = true;
      break;
    }
  }
  if (!found) return false;
  writeProfilesToToml(*m_tomlState, activeLayoutProfileId(), profiles);
  saveGlobalConfig();
  return true;
}

bool ConfigManager::deleteLayoutProfile(const QString& id) {
  if (!m_tomlState) return false;
  if (m_globalConfigPath.isEmpty()) loadConfig();
  auto profiles = layoutProfiles();
  if (profiles.size() <= 1) return false;

  auto it = std::find_if(profiles.begin(), profiles.end(),
                         [&](const LayoutProfile& p) { return p.id == id; });
  if (it == profiles.end() || it->isBuiltIn) return false;

  profiles.erase(it);
  QString nextActive = activeLayoutProfileId();
  if (nextActive == id) {
    nextActive = QStringLiteral("source");
  }
  writeProfilesToToml(*m_tomlState, nextActive, profiles);
  saveGlobalConfig();
  return true;
}

void ConfigManager::resetBuiltInLayoutProfiles() {
  if (!m_tomlState) return;
  if (m_globalConfigPath.isEmpty()) loadConfig();
  auto profiles = layoutProfiles();
  const auto defaults = defaultBuiltInProfiles();
  for (const auto& def : defaults) {
    auto it = std::find_if(profiles.begin(), profiles.end(),
                           [&](const LayoutProfile& p) { return p.id == def.id; });
    if (it != profiles.end()) {
      *it = def;
    } else {
      profiles.prepend(def);
    }
  }
  writeProfilesToToml(*m_tomlState, activeLayoutProfileId(), profiles);
  saveGlobalConfig();
}

int ConfigManager::userGutterWidthPx() const {
  if (!m_tomlState) return 0;
  if (m_globalConfigPath.isEmpty()) const_cast<ConfigManager*>(this)->loadConfig();
  if (const auto* ed = m_tomlState->config["editor"].as_table()) {
    if (const auto* v = ed->get("user_gutter_width_px"); v && v->is_integer()) {
      const int raw = static_cast<int>(v->as_integer()->get());
      if (raw <= 0) return 0;
      return std::clamp(raw, 60, 420);
    }
  }
  return 0;
}

void ConfigManager::setUserGutterWidthPx(int widthPx) {
  if (!m_tomlState) return;
  if (m_globalConfigPath.isEmpty()) loadConfig();
  const int clamped = (widthPx <= 0) ? 0 : std::clamp(widthPx, 60, 420);
  toml::table edTbl;
  if (const auto* ex = m_tomlState->config["editor"].as_table()) edTbl = *ex;
  edTbl.insert_or_assign("user_gutter_width_px", int64_t{clamped});
  m_tomlState->config.insert_or_assign("editor", edTbl);
  saveGlobalConfig();
}

bool ConfigManager::relativeLineNumbersEnabled() const {
  if (!m_tomlState) return false;
  if (m_globalConfigPath.isEmpty()) const_cast<ConfigManager*>(this)->loadConfig();
  if (const auto* ed = m_tomlState->config["editor"].as_table()) {
    if (const auto* v = ed->get("relative_line_numbers"); v && v->is_boolean()) {
      return v->as_boolean()->get();
    }
  }
  return false;
}

void ConfigManager::setRelativeLineNumbersEnabled(bool enabled) {
  if (!m_tomlState) return;
  if (m_globalConfigPath.isEmpty()) loadConfig();
  toml::table edTbl;
  if (const auto* ex = m_tomlState->config["editor"].as_table()) edTbl = *ex;
  edTbl.insert_or_assign("relative_line_numbers", enabled);
  m_tomlState->config.insert_or_assign("editor", edTbl);
  saveGlobalConfig();
  const auto snap = m_relativeLineNumbersListeners;
  for (const auto& [ctx, cb] : snap) {
    if (!ctx.isNull() && cb) cb(enabled);
  }
}

void ConfigManager::registerRelativeLineNumbersListener(QObject* context,
                                                        std::function<void(bool)> callback) {
  if (!context || !callback) return;
  m_relativeLineNumbersListeners.erase(
      std::remove_if(m_relativeLineNumbersListeners.begin(),
                     m_relativeLineNumbersListeners.end(),
                     [](const auto& entry) { return entry.first.isNull(); }),
      m_relativeLineNumbersListeners.end());
  m_relativeLineNumbersListeners.emplace_back(QPointer<QObject>(context), std::move(callback));
}

}  // namespace gridlock::core
