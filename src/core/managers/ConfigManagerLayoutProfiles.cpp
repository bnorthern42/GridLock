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

bool matchesDefaultBuiltIn(const LayoutProfile& p, const QVector<LayoutProfile>& defaults) {
  for (const auto& d : defaults) {
    if (d.id != p.id) continue;
    return p.name == d.name && p.visibleDocks == d.visibleDocks;
  }
  return false;
}

void writeProfilesToTomlAndState(ConfigTomlState& state,
                                 const QString& activeId,
                                 const QVector<LayoutProfile>& profiles) {
  const QVector<LayoutProfile> defaults = defaultBuiltInProfiles();
  toml::array arr;
  toml::table winStates;
  for (const auto& p : profiles) {
    const QString trimmedState = p.windowStateBase64.trimmed();
    if (!p.id.isEmpty() && !trimmedState.isEmpty()) {
      winStates.insert_or_assign(p.id.toStdString(), trimmedState.toStdString());
    }
    if (p.isBuiltIn && matchesDefaultBuiltIn(p, defaults)) {
      continue;
    }
    toml::table item;
    item.insert_or_assign("id", p.id.toStdString());
    item.insert_or_assign("name", p.name.toStdString());
    if (!p.isBuiltIn) {
      item.insert_or_assign("is_built_in", false);
    }
    toml::array docks;
    for (const QString& d : p.visibleDocks) {
      const QString trimmed = d.trimmed();
      if (!trimmed.isEmpty()) docks.push_back(trimmed.toStdString());
    }
    item.insert_or_assign("visible_docks", std::move(docks));
    arr.push_back(std::move(item));
  }
  if (arr.empty()) {
    state.config.erase("layout_profiles");
  } else {
    toml::table rootTbl;
    rootTbl.insert_or_assign("profiles", std::move(arr));
    state.config.insert_or_assign("layout_profiles", std::move(rootTbl));
  }
  state.state.insert_or_assign("active_layout_profile", activeId.toStdString());
  if (winStates.empty()) {
    state.state.erase("layout_profile_states");
  } else {
    state.state.insert_or_assign("layout_profile_states", std::move(winStates));
  }
}

}  // namespace

QVector<LayoutProfile> ConfigManager::layoutProfiles() const {
  QVector<LayoutProfile> result;
  if (m_tomlState) {
    const auto* stStates = m_tomlState->state["layout_profile_states"].as_table();
    if (const auto* lpTbl = m_tomlState->config["layout_profiles"].as_table()) {
      if (const auto* arr = lpTbl->get_as<toml::array>("profiles")) {
        for (const auto& elem : *arr) {
          const auto* tbl = elem.as_table();
          if (!tbl) continue;
          LayoutProfile p;
          p.id = QString::fromStdString((*tbl)["id"].value_or(std::string()));
          p.name = QString::fromStdString((*tbl)["name"].value_or(std::string()));
          const bool knownBuiltIn = (p.id == QLatin1String("source") || p.id == QLatin1String("debug") ||
                                     p.id == QLatin1String("binary"));
          p.isBuiltIn = (*tbl)["is_built_in"].value_or(knownBuiltIn);
          if (stStates) {
            if (auto sv = (*stStates)[p.id.toStdString()].value<std::string>()) {
              p.windowStateBase64 = QString::fromStdString(*sv);
            }
          }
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

  // Seed any missing built-in defaults (Source, Debug, Binary) in canonical order,
  // attaching any persisted runtime window_state_base64 from state.toml.
  const QVector<LayoutProfile> defaults = defaultBuiltInProfiles();
  const auto* stStates = m_tomlState ? m_tomlState->state["layout_profile_states"].as_table() : nullptr;
  for (int i = defaults.size() - 1; i >= 0; --i) {
    LayoutProfile def = defaults.at(i);
    if (stStates) {
      if (auto sv = (*stStates)[def.id.toStdString()].value<std::string>()) {
        def.windowStateBase64 = QString::fromStdString(*sv);
      }
    }
    const bool present = std::any_of(result.cbegin(), result.cend(),
                                     [&](const LayoutProfile& p) { return p.id == def.id; });
    if (!present) {
      result.prepend(std::move(def));
    }
  }
  return result;
}

QString ConfigManager::activeLayoutProfileId() const {
  QString active = QStringLiteral("source");
  if (m_tomlState) {
    if (auto sv = m_tomlState->state["active_layout_profile"].value<std::string>(); sv && !sv->empty()) {
      active = QString::fromStdString(*sv);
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
  writeProfilesToTomlAndState(*m_tomlState, id, profiles);
  saveGlobalConfig();
  saveState();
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
  added.windowStateBase64 = windowStateBase64.trimmed();
  added.visibleDocks = visibleDocks;
  profiles.append(added);

  writeProfilesToTomlAndState(*m_tomlState, activeLayoutProfileId(), profiles);
  saveGlobalConfig();
  saveState();
  return added.id;
}

bool ConfigManager::updateLayoutProfileState(const QString& id,
                                             const QString& windowStateBase64,
                                             const QStringList& visibleDocks) {
  if (!m_tomlState) return false;
  if (m_globalConfigPath.isEmpty()) loadConfig();
  auto profiles = layoutProfiles();
  const QString trimmedState = windowStateBase64.trimmed();
  bool updated = false;
  for (auto& p : profiles) {
    if (p.id == id) {
      if (!trimmedState.isEmpty()) {
        p.windowStateBase64 = trimmedState;
      }
      p.visibleDocks = visibleDocks;
      updated = true;
      break;
    }
  }
  if (!updated) return false;
  writeProfilesToTomlAndState(*m_tomlState, activeLayoutProfileId(), profiles);
  saveGlobalConfig();
  saveState();
  return true;
}

bool ConfigManager::clearLayoutProfileWindowState(const QString& id) {
  if (!m_tomlState) return false;
  if (m_globalConfigPath.isEmpty()) loadConfig();
  auto profiles = layoutProfiles();
  bool updated = false;
  for (auto& p : profiles) {
    if (p.id == id) {
      p.windowStateBase64.clear();
      updated = true;
      break;
    }
  }
  if (!updated) return false;
  writeProfilesToTomlAndState(*m_tomlState, activeLayoutProfileId(), profiles);
  saveGlobalConfig();
  saveState();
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
  writeProfilesToTomlAndState(*m_tomlState, activeLayoutProfileId(), profiles);
  saveGlobalConfig();
  saveState();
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
  writeProfilesToTomlAndState(*m_tomlState, nextActive, profiles);
  saveGlobalConfig();
  saveState();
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
  writeProfilesToTomlAndState(*m_tomlState, activeLayoutProfileId(), profiles);
  saveGlobalConfig();
  saveState();
}

int ConfigManager::userGutterWidthPx() const {
  if (!m_tomlState) return 0;
  if (m_globalConfigPath.isEmpty()) const_cast<ConfigManager*>(this)->loadConfig();
  if (const auto* v = m_tomlState->state.get("user_gutter_width_px"); v && v->is_integer()) {
    const int raw = static_cast<int>(v->as_integer()->get());
    return (raw <= 0) ? 0 : std::clamp(raw, 60, 420);
  }
  return 0;
}

void ConfigManager::setUserGutterWidthPx(int widthPx) {
  if (!m_tomlState) return;
  if (m_globalConfigPath.isEmpty()) loadConfig();
  const int clamped = (widthPx <= 0) ? 0 : std::clamp(widthPx, 60, 420);
  m_tomlState->state.insert_or_assign("user_gutter_width_px", int64_t{clamped});
  saveState();
}

bool ConfigManager::relativeLineNumbersEnabled() const {
  if (!m_tomlState) return false;
  if (m_globalConfigPath.isEmpty()) const_cast<ConfigManager*>(this)->loadConfig();
  if (const auto* ed = m_tomlState->config["editor"].as_table()) {
    if (const auto* gut = (*ed)["gutter"].as_table(); gut && gut->get("relative_line_numbers") && gut->get("relative_line_numbers")->is_boolean()) {
      return gut->get("relative_line_numbers")->as_boolean()->get();
    }
  }
  return false;
}

void ConfigManager::setRelativeLineNumbersEnabled(bool enabled) {
  if (!m_tomlState) return;
  if (m_globalConfigPath.isEmpty()) loadConfig();
  auto& ed = detail::ensureChildTable(m_tomlState->config, "editor");
  detail::ensureChildTable(ed, "gutter").insert_or_assign("relative_line_numbers", enabled);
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
