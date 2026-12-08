/**
 * @file EventPointSerializer.cpp
 * @brief Lossless TOML and JSON preset/session serialization for `EventPointRegistry`.
 */

#include "EventPointRegistry.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>

#include <toml++/toml.h>

#include <sstream>

namespace gridlock::core::execution {

namespace {

[[nodiscard]] QJsonObject serializeActionJson(const EventAction& a) {
  QJsonObject o;
  o[QStringLiteral("kind")] = static_cast<int>(a.kind);
  o[QStringLiteral("payload")] = a.payload;
  QJsonArray cmds;
  for (const QString& c : a.commands) cmds.append(c);
  o[QStringLiteral("commands")] = cmds;
  o[QStringLiteral("target_id")] = static_cast<qint64>(a.targetEventPointId);
  o[QStringLiteral("capture_bytes")] = static_cast<qint64>(a.captureByteCount);
  o[QStringLiteral("suspend_scope")] = static_cast<int>(a.suspendScope);
  if (a.kind == EventActionKind::ExecuteLua) {
    o[QStringLiteral("lua_mode")] = static_cast<int>(a.luaMode);
    o[QStringLiteral("lua_script_path")] = a.luaScriptPath;
  }
  return o;
}

[[nodiscard]] EventAction deserializeActionJson(const QJsonObject& o) {
  EventAction a;
  a.kind = static_cast<EventActionKind>(o.value(QStringLiteral("kind")).toInt(0));
  a.payload = o.value(QStringLiteral("payload")).toString();
  for (const auto& v : o.value(QStringLiteral("commands")).toArray()) {
    a.commands.append(v.toString());
  }
  a.targetEventPointId = static_cast<uint64_t>(o.value(QStringLiteral("target_id")).toInteger(0));
  a.captureByteCount = static_cast<uint64_t>(o.value(QStringLiteral("capture_bytes")).toInteger(256));
  a.suspendScope = static_cast<SuspendScope>(o.value(QStringLiteral("suspend_scope")).toInt(0));
  if (o.contains(QStringLiteral("lua_mode"))) {
    a.luaMode = static_cast<LuaExecutionMode>(o.value(QStringLiteral("lua_mode")).toInt(0));
  } else if (a.kind == EventActionKind::ExecuteLua && !a.payload.isEmpty()) {
    a.luaMode = LuaExecutionMode::InlineSnippet;
  }
  a.luaScriptPath = o.value(QStringLiteral("lua_script_path")).toString();
  return a;
}

[[nodiscard]] QJsonObject serializeSpecJson(const EventPointSpec& s) {
  QJsonObject o;
  o[QStringLiteral("id")] = static_cast<qint64>(s.id);
  o[QStringLiteral("display_code")] = s.displayCode;
  o[QStringLiteral("type")] = eventPointTypeToString(s.type);
  o[QStringLiteral("group")] = s.groupName;
  o[QStringLiteral("target")] = s.target;
  o[QStringLiteral("file")] = s.file;
  o[QStringLiteral("line")] = s.line;
  o[QStringLiteral("symbol")] = s.symbol;
  o[QStringLiteral("pending")] = s.pending;
  o[QStringLiteral("watch_expr")] = s.watchExpression;
  o[QStringLiteral("watch_access")] = static_cast<int>(s.watchAccess);
  o[QStringLiteral("catch_kind")] = static_cast<int>(s.catchKind);
  o[QStringLiteral("catch_filter")] = s.catchFilter;
  o[QStringLiteral("mpi_kind")] = static_cast<int>(s.mpiKind);
  o[QStringLiteral("mpi_filter")] = s.mpiSymbolFilter;
  o[QStringLiteral("end_target")] = s.endTarget;
  o[QStringLiteral("end_file")] = s.endFile;
  o[QStringLiteral("end_line")] = s.endLine;
  o[QStringLiteral("end_symbol")] = s.endSymbol;
  o[QStringLiteral("start_scope_spec")] = s.startScope.toDisplayString();
  o[QStringLiteral("end_scope_spec")] = s.endScope.toDisplayString();
  o[QStringLiteral("show_inline_lens")] = s.showInlineLens;
  o[QStringLiteral("enabled")] = s.enabled;
  o[QStringLiteral("condition")] = s.condition;
  o[QStringLiteral("scope_kind")] = static_cast<int>(s.scope.kind);
  o[QStringLiteral("range_start")] = s.scope.rangeStart;
  o[QStringLiteral("range_end")] = s.scope.rangeEnd;
  QJsonArray rks;
  for (int r : s.scope.ranks) rks.append(r);
  o[QStringLiteral("ranks")] = rks;
  o[QStringLiteral("target_rank")] = s.scope.targetRank;
  o[QStringLiteral("target_thread")] = s.scope.targetThreadId;
  o[QStringLiteral("hit_policy")] = static_cast<int>(s.hitPolicy.kind);
  o[QStringLiteral("hit_threshold")] = static_cast<qint64>(s.hitPolicy.threshold);
  o[QStringLiteral("suspend_scope")] = static_cast<int>(s.suspendScope);
  o[QStringLiteral("depends_on_id")] = static_cast<qint64>(s.dependsOnId);
  QJsonArray acts;
  for (const auto& act : s.actions) acts.append(serializeActionJson(act));
  o[QStringLiteral("actions")] = acts;
  return o;
}

[[nodiscard]] EventPointSpec deserializeSpecJson(const QJsonObject& o) {
  EventPointSpec s;
  s.id = static_cast<uint64_t>(o.value(QStringLiteral("id")).toInteger(0));
  s.displayCode = o.value(QStringLiteral("display_code")).toString();
  s.type = eventPointTypeFromString(o.value(QStringLiteral("type")).toString());
  s.groupName = o.value(QStringLiteral("group")).toString();
  s.target = o.value(QStringLiteral("target")).toString();
  s.file = o.value(QStringLiteral("file")).toString();
  s.line = o.value(QStringLiteral("line")).toInt(0);
  s.symbol = o.value(QStringLiteral("symbol")).toString();
  s.pending = o.value(QStringLiteral("pending")).toBool(true);
  s.watchExpression = o.value(QStringLiteral("watch_expr")).toString();
  s.watchAccess = static_cast<IBackendCoordinator::WatchpointAccessMode>(
      o.value(QStringLiteral("watch_access")).toInt(0));
  s.catchKind = static_cast<CatchpointEventKind>(o.value(QStringLiteral("catch_kind")).toInt(0));
  s.catchFilter = o.value(QStringLiteral("catch_filter")).toString();
  s.mpiKind = static_cast<MpiEventKind>(o.value(QStringLiteral("mpi_kind")).toInt(0));
  s.mpiSymbolFilter = o.value(QStringLiteral("mpi_filter")).toString();
  s.endTarget = o.value(QStringLiteral("end_target")).toString();
  s.endFile = o.value(QStringLiteral("end_file")).toString();
  s.endLine = o.value(QStringLiteral("end_line")).toInt(0);
  s.endSymbol = o.value(QStringLiteral("end_symbol")).toString();
  if (o.contains(QStringLiteral("start_scope_spec"))) {
    s.startScope = TriggerScope::parseSpec(o.value(QStringLiteral("start_scope_spec")).toString());
  }
  if (o.contains(QStringLiteral("end_scope_spec"))) {
    s.endScope = TriggerScope::parseSpec(o.value(QStringLiteral("end_scope_spec")).toString());
  }
  s.showInlineLens = o.value(QStringLiteral("show_inline_lens")).toBool(true);
  s.enabled = o.value(QStringLiteral("enabled")).toBool(true);
  s.condition = o.value(QStringLiteral("condition")).toString();
  s.scope.kind = static_cast<TriggerScopeKind>(o.value(QStringLiteral("scope_kind")).toInt(0));
  s.scope.rangeStart = o.value(QStringLiteral("range_start")).toInt(0);
  s.scope.rangeEnd = o.value(QStringLiteral("range_end")).toInt(0);
  for (const auto& rv : o.value(QStringLiteral("ranks")).toArray()) {
    s.scope.ranks.append(rv.toInt());
  }
  s.scope.targetRank = o.value(QStringLiteral("target_rank")).toInt(0);
  s.scope.targetThreadId = o.value(QStringLiteral("target_thread")).toInt(1);
  s.hitPolicy.kind = static_cast<HitPolicyKind>(o.value(QStringLiteral("hit_policy")).toInt(0));
  s.hitPolicy.threshold = static_cast<uint32_t>(o.value(QStringLiteral("hit_threshold")).toInteger(1));
  s.suspendScope = static_cast<SuspendScope>(o.value(QStringLiteral("suspend_scope")).toInt(0));
  s.dependsOnId = static_cast<uint64_t>(o.value(QStringLiteral("depends_on_id")).toInteger(0));
  for (const auto& av : o.value(QStringLiteral("actions")).toArray()) {
    if (av.isObject()) s.actions.append(deserializeActionJson(av.toObject()));
  }
  return s;
}

}  // namespace

QByteArray EventPointRegistry::exportToJson(const QString& presetName) const {
  QJsonObject root;
  root[QStringLiteral("schema_version")] = 1;
  root[QStringLiteral("preset_name")] = presetName;
  QJsonArray arr;
  for (const auto& item : m_items) {
    arr.append(serializeSpecJson(item));
  }
  root[QStringLiteral("event_points")] = arr;
  return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

QByteArray EventPointRegistry::exportTimepointsToJson() const {
  QJsonObject root;
  root[QStringLiteral("schema_version")] = 1;
  QJsonArray arr;
  for (const auto& item : m_items) {
    if (item.type == EventPointType::Timepoint) {
      arr.append(serializeSpecJson(item));
    }
  }
  root[QStringLiteral("event_points")] = arr;
  return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

bool EventPointRegistry::importTimepointsFromJson(const QByteArray& jsonBytes,
                                                  bool replaceExistingTimepoints) {
  if (jsonBytes.trimmed().isEmpty()) return false;
  QJsonParseError perr{};
  const QJsonDocument doc = QJsonDocument::fromJson(jsonBytes, &perr);
  if (perr.error != QJsonParseError::NoError || !doc.isObject()) return false;
  const QJsonArray arr = doc.object().value(QStringLiteral("event_points")).toArray();
  if (replaceExistingTimepoints) {
    for (int i = m_items.size() - 1; i >= 0; --i) {
      if (m_items[i].type == EventPointType::Timepoint) m_items.removeAt(i);
    }
  }
  bool loadedAny = false;
  for (const auto& v : arr) {
    if (!v.isObject()) continue;
    EventPointSpec spec = deserializeSpecJson(v.toObject());
    if (spec.type != EventPointType::Timepoint) continue;
    spec.id = 0;
    (void)addEventPoint(std::move(spec));
    loadedAny = true;
  }
  if (replaceExistingTimepoints || loadedAny) emit registryChanged();
  return true;
}

bool EventPointRegistry::importFromJson(const QByteArray& jsonBytes,
                                        bool replaceExisting,
                                        QString* outError) {
  QJsonParseError perr{};
  const QJsonDocument doc = QJsonDocument::fromJson(jsonBytes, &perr);
  if (perr.error != QJsonParseError::NoError || !doc.isObject()) {
    if (outError) *outError = perr.errorString();
    return false;
  }
  if (replaceExisting) {
    m_items.clear();
    m_nextId = 1;
    for (uint32_t& seq : m_nextSeqByType) seq = 1;
  }
  const QJsonArray arr = doc.object().value(QStringLiteral("event_points")).toArray();
  for (const auto& v : arr) {
    if (!v.isObject()) continue;
    EventPointSpec spec = deserializeSpecJson(v.toObject());
    if (!replaceExisting) spec.id = 0;
    (void)addEventPoint(std::move(spec));
  }
  emit registryChanged();
  return true;
}

QString EventPointRegistry::exportToToml(const QString& presetName) const {
  toml::table root;
  root.insert("schema_version", int64_t{1});
  root.insert("preset_name", presetName.toStdString());

  toml::array points;
  for (const auto& s : m_items) {
    toml::table t;
    t.insert("id", static_cast<int64_t>(s.id));
    t.insert("display_code", s.displayCode.toStdString());
    t.insert("type", eventPointTypeToString(s.type).toStdString());
    t.insert("group", s.groupName.toStdString());
    t.insert("target", s.target.toStdString());
    t.insert("file", s.file.toStdString());
    t.insert("line", int64_t{s.line});
    t.insert("symbol", s.symbol.toStdString());
    t.insert("pending", s.pending);
    t.insert("watch_expr", s.watchExpression.toStdString());
    t.insert("watch_access", static_cast<int64_t>(s.watchAccess));
    t.insert("catch_kind", static_cast<int64_t>(s.catchKind));
    t.insert("catch_filter", s.catchFilter.toStdString());
    t.insert("mpi_kind", static_cast<int64_t>(s.mpiKind));
    t.insert("mpi_filter", s.mpiSymbolFilter.toStdString());
    t.insert("end_target", s.endTarget.toStdString());
    t.insert("end_file", s.endFile.toStdString());
    t.insert("end_line", int64_t{s.endLine});
    t.insert("end_symbol", s.endSymbol.toStdString());
    t.insert("start_scope_spec", s.startScope.toDisplayString().toStdString());
    t.insert("end_scope_spec", s.endScope.toDisplayString().toStdString());
    t.insert("show_inline_lens", s.showInlineLens);
    t.insert("enabled", s.enabled);
    t.insert("condition", s.condition.toStdString());
    t.insert("scope_kind", static_cast<int64_t>(s.scope.kind));
    t.insert("range_start", int64_t{s.scope.rangeStart});
    t.insert("range_end", int64_t{s.scope.rangeEnd});
    toml::array rks;
    for (int r : s.scope.ranks) rks.push_back(int64_t{r});
    t.insert("ranks", std::move(rks));
    t.insert("target_rank", int64_t{s.scope.targetRank});
    t.insert("target_thread", int64_t{s.scope.targetThreadId});
    t.insert("hit_policy", static_cast<int64_t>(s.hitPolicy.kind));
    t.insert("hit_threshold", static_cast<int64_t>(s.hitPolicy.threshold));
    t.insert("suspend_scope", static_cast<int64_t>(s.suspendScope));
    t.insert("depends_on_id", static_cast<int64_t>(s.dependsOnId));

    toml::array acts;
    for (const auto& a : s.actions) {
      toml::table at;
      at.insert("kind", static_cast<int64_t>(a.kind));
      at.insert("payload", a.payload.toStdString());
      toml::array cmds;
      for (const QString& c : a.commands) cmds.push_back(c.toStdString());
      at.insert("commands", std::move(cmds));
      at.insert("target_id", static_cast<int64_t>(a.targetEventPointId));
      at.insert("capture_bytes", static_cast<int64_t>(a.captureByteCount));
      at.insert("suspend_scope", static_cast<int64_t>(a.suspendScope));
      if (a.kind == EventActionKind::ExecuteLua) {
        at.insert("lua_mode", static_cast<int64_t>(a.luaMode));
        at.insert("lua_script_path", a.luaScriptPath.toStdString());
      }
      acts.push_back(std::move(at));
    }
    t.insert("actions", std::move(acts));
    points.push_back(std::move(t));
  }
  root.insert("event_points", std::move(points));

  std::ostringstream oss;
  oss << root;
  return QString::fromStdString(oss.str());
}

bool EventPointRegistry::importFromToml(const QString& tomlText,
                                        bool replaceExisting,
                                        QString* outError) {
  try {
    const toml::table root = toml::parse(tomlText.toStdString());
    if (replaceExisting) {
      m_items.clear();
      m_nextId = 1;
      for (uint32_t& seq : m_nextSeqByType) seq = 1;
    }
    if (const auto* pts = root["event_points"].as_array()) {
      for (const auto& elem : *pts) {
        const auto* t = elem.as_table();
        if (!t) continue;
        EventPointSpec s;
        s.id = static_cast<uint64_t>((*t)["id"].value_or(int64_t{0}));
        s.displayCode = QString::fromStdString((*t)["display_code"].value_or(std::string{}));
        s.type = eventPointTypeFromString(
            QString::fromStdString((*t)["type"].value_or(std::string{"source_breakpoint"})));
        s.groupName = QString::fromStdString((*t)["group"].value_or(std::string{}));
        s.target = QString::fromStdString((*t)["target"].value_or(std::string{}));
        s.file = QString::fromStdString((*t)["file"].value_or(std::string{}));
        s.line = static_cast<int>((*t)["line"].value_or(int64_t{0}));
        s.symbol = QString::fromStdString((*t)["symbol"].value_or(std::string{}));
        s.pending = (*t)["pending"].value_or(true);
        s.watchExpression = QString::fromStdString((*t)["watch_expr"].value_or(std::string{}));
        s.watchAccess = static_cast<IBackendCoordinator::WatchpointAccessMode>(
            (*t)["watch_access"].value_or(int64_t{0}));
        s.catchKind = static_cast<CatchpointEventKind>((*t)["catch_kind"].value_or(int64_t{0}));
        s.catchFilter = QString::fromStdString((*t)["catch_filter"].value_or(std::string{}));
        s.mpiKind = static_cast<MpiEventKind>((*t)["mpi_kind"].value_or(int64_t{0}));
        s.mpiSymbolFilter = QString::fromStdString((*t)["mpi_filter"].value_or(std::string{}));
        s.endTarget = QString::fromStdString((*t)["end_target"].value_or(std::string{}));
        s.endFile = QString::fromStdString((*t)["end_file"].value_or(std::string{}));
        s.endLine = static_cast<int>((*t)["end_line"].value_or(int64_t{0}));
        s.endSymbol = QString::fromStdString((*t)["end_symbol"].value_or(std::string{}));
        if (auto ss = (*t)["start_scope_spec"].value<std::string>()) {
          s.startScope = TriggerScope::parseSpec(QString::fromStdString(*ss));
        }
        if (auto es = (*t)["end_scope_spec"].value<std::string>()) {
          s.endScope = TriggerScope::parseSpec(QString::fromStdString(*es));
        }
        s.showInlineLens = (*t)["show_inline_lens"].value_or(true);
        s.enabled = (*t)["enabled"].value_or(true);
        s.condition = QString::fromStdString((*t)["condition"].value_or(std::string{}));
        s.scope.kind = static_cast<TriggerScopeKind>((*t)["scope_kind"].value_or(int64_t{0}));
        s.scope.rangeStart = static_cast<int>((*t)["range_start"].value_or(int64_t{0}));
        s.scope.rangeEnd = static_cast<int>((*t)["range_end"].value_or(int64_t{0}));
        if (const auto* rks = (*t)["ranks"].as_array()) {
          for (const auto& rv : *rks) {
            if (auto iv = rv.value<int64_t>()) s.scope.ranks.append(static_cast<int>(*iv));
          }
        }
        s.scope.targetRank = static_cast<int>((*t)["target_rank"].value_or(int64_t{0}));
        s.scope.targetThreadId = static_cast<int>((*t)["target_thread"].value_or(int64_t{1}));
        s.hitPolicy.kind = static_cast<HitPolicyKind>((*t)["hit_policy"].value_or(int64_t{0}));
        s.hitPolicy.threshold = static_cast<uint32_t>((*t)["hit_threshold"].value_or(int64_t{1}));
        s.suspendScope = static_cast<SuspendScope>((*t)["suspend_scope"].value_or(int64_t{0}));
        s.dependsOnId = static_cast<uint64_t>((*t)["depends_on_id"].value_or(int64_t{0}));
        if (const auto* acts = (*t)["actions"].as_array()) {
          for (const auto& av : *acts) {
            const auto* at = av.as_table();
            if (!at) continue;
            EventAction a;
            a.kind = static_cast<EventActionKind>((*at)["kind"].value_or(int64_t{0}));
            a.payload = QString::fromStdString((*at)["payload"].value_or(std::string{}));
            if (const auto* cmds = (*at)["commands"].as_array()) {
              for (const auto& cv : *cmds) {
                if (auto sv = cv.value<std::string>()) a.commands.append(QString::fromStdString(*sv));
              }
            }
            a.targetEventPointId = static_cast<uint64_t>((*at)["target_id"].value_or(int64_t{0}));
            a.captureByteCount = static_cast<uint64_t>((*at)["capture_bytes"].value_or(int64_t{256}));
            a.suspendScope = static_cast<SuspendScope>((*at)["suspend_scope"].value_or(int64_t{0}));
            if (auto lm = (*at)["lua_mode"].value<int64_t>()) {
              a.luaMode = static_cast<LuaExecutionMode>(*lm);
            } else if (a.kind == EventActionKind::ExecuteLua && !a.payload.isEmpty()) {
              a.luaMode = LuaExecutionMode::InlineSnippet;
            }
            a.luaScriptPath =
                QString::fromStdString((*at)["lua_script_path"].value_or(std::string{}));
            s.actions.append(std::move(a));
          }
        }
        if (!replaceExisting) s.id = 0;
        (void)addEventPoint(std::move(s));
      }
    }
    emit registryChanged();
    return true;
  } catch (const std::exception& ex) {
    if (outError) *outError = QString::fromUtf8(ex.what());
    return false;
  }
}

}  // namespace gridlock::core::execution
