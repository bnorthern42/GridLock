/**
 * @file EventPointSerializer.cpp
 * @brief Lossless TOML and JSON preset/session serialization for `EventPointRegistry`.
 */

#include "EventPointRegistry.hpp"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>

#include <toml++/toml.h>

#include <sstream>

namespace gridlock::core::execution {

namespace {

constexpr int kSupportedSchemaVersion = 1;

[[nodiscard]] bool validateIntRange(qint64 v, qint64 lo, qint64 hi, const char* field, QString* outError) {
  if (v < lo || v > hi) {
    if (outError) {
      *outError = QStringLiteral("Invalid value %1 for '%2' (expected %3..%4).")
                      .arg(v).arg(QLatin1String(field)).arg(lo).arg(hi);
    }
    return false;
  }
  return true;
}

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
    if (!a.luaArgs.isEmpty()) {
      QJsonArray luaArgsArr;
      for (const auto& arg : a.luaArgs) {
        QJsonObject ao;
        ao[QStringLiteral("name")] = arg.name;
        ao[QStringLiteral("expression")] = arg.expression;
        luaArgsArr.append(ao);
      }
      o[QStringLiteral("lua_args")] = luaArgsArr;
    }
  }
  return o;
}

[[nodiscard]] bool deserializeActionJson(const QJsonObject& o, EventAction* out, QString* outError) {
  EventAction a;
  const qint64 kindVal = o.value(QStringLiteral("kind")).toInteger(0);
  if (!validateIntRange(kindVal, 0, static_cast<qint64>(EventActionKind::NotifyUser), "action.kind", outError)) {
    return false;
  }
  a.kind = static_cast<EventActionKind>(kindVal);
  a.payload = o.value(QStringLiteral("payload")).toString();
  for (const auto& v : o.value(QStringLiteral("commands")).toArray()) {
    a.commands.append(v.toString());
  }
  const qint64 targetId = o.value(QStringLiteral("target_id")).toInteger(0);
  const qint64 capBytes = o.value(QStringLiteral("capture_bytes")).toInteger(256);
  const qint64 suspVal = o.value(QStringLiteral("suspend_scope")).toInteger(0);
  if (!validateIntRange(targetId, 0, INT64_MAX, "action.target_id", outError) ||
      !validateIntRange(capBytes, 0, INT64_MAX, "action.capture_bytes", outError) ||
      !validateIntRange(suspVal, 0, static_cast<qint64>(SuspendScope::CurrentThread), "action.suspend_scope", outError)) {
    return false;
  }
  a.targetEventPointId = static_cast<uint64_t>(targetId);
  a.captureByteCount = static_cast<uint64_t>(capBytes);
  a.suspendScope = static_cast<SuspendScope>(suspVal);
  if (o.contains(QStringLiteral("lua_mode"))) {
    const qint64 lmVal = o.value(QStringLiteral("lua_mode")).toInteger(0);
    if (!validateIntRange(lmVal, 0, static_cast<qint64>(LuaExecutionMode::InlineSnippet), "action.lua_mode", outError)) {
      return false;
    }
    a.luaMode = static_cast<LuaExecutionMode>(lmVal);
  } else if (a.kind == EventActionKind::ExecuteLua && !a.payload.isEmpty()) {
    a.luaMode = LuaExecutionMode::InlineSnippet;
  }
  a.luaScriptPath = o.value(QStringLiteral("lua_script_path")).toString();
  if (o.contains(QStringLiteral("lua_args")) && o.value(QStringLiteral("lua_args")).isArray()) {
    for (const auto& lv : o.value(QStringLiteral("lua_args")).toArray()) {
      if (lv.isObject()) {
        const QJsonObject lo = lv.toObject();
        LuaArgSpec spec;
        spec.name = lo.value(QStringLiteral("name")).toString().trimmed();
        spec.expression = lo.value(QStringLiteral("expression")).toString().trimmed();
        if (!spec.expression.isEmpty()) a.luaArgs.append(std::move(spec));
      } else if (lv.isString()) {
        const auto parsed = LuaArgSpec::parseArgList(lv.toString());
        for (const auto& spec : parsed) a.luaArgs.append(spec);
      }
    }
  }
  *out = std::move(a);
  return true;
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

[[nodiscard]] bool deserializeSpecJson(const QJsonObject& o, EventPointSpec* out, QString* outError) {
  EventPointSpec s;
  const qint64 idVal = o.value(QStringLiteral("id")).toInteger(0);
  const qint64 lineVal = o.value(QStringLiteral("line")).toInteger(0);
  const qint64 endLineVal = o.value(QStringLiteral("end_line")).toInteger(0);
  const qint64 watchVal = o.value(QStringLiteral("watch_access")).toInteger(0);
  const qint64 catchVal = o.value(QStringLiteral("catch_kind")).toInteger(0);
  const qint64 mpiVal = o.value(QStringLiteral("mpi_kind")).toInteger(0);
  const qint64 scopeVal = o.value(QStringLiteral("scope_kind")).toInteger(0);
  const qint64 hitPolVal = o.value(QStringLiteral("hit_policy")).toInteger(0);
  const qint64 hitThrVal = o.value(QStringLiteral("hit_threshold")).toInteger(1);
  const qint64 suspVal = o.value(QStringLiteral("suspend_scope")).toInteger(0);
  const qint64 depVal = o.value(QStringLiteral("depends_on_id")).toInteger(0);

  if (!validateIntRange(idVal, 0, INT64_MAX, "id", outError) ||
      !validateIntRange(lineVal, 0, INT32_MAX, "line", outError) ||
      !validateIntRange(endLineVal, 0, INT32_MAX, "end_line", outError) ||
      !validateIntRange(watchVal, 0, static_cast<qint64>(IBackendCoordinator::WatchpointAccessMode::ReadWrite), "watch_access", outError) ||
      !validateIntRange(catchVal, 0, static_cast<qint64>(CatchpointEventKind::UnloadLib), "catch_kind", outError) ||
      !validateIntRange(mpiVal, 0, static_cast<qint64>(MpiEventKind::OpenMpLockContention), "mpi_kind", outError) ||
      !validateIntRange(scopeVal, 0, static_cast<qint64>(TriggerScopeKind::CurrentThread), "scope_kind", outError) ||
      !validateIntRange(hitPolVal, 0, static_cast<qint64>(HitPolicyKind::Once), "hit_policy", outError) ||
      !validateIntRange(hitThrVal, 0, UINT32_MAX, "hit_threshold", outError) ||
      !validateIntRange(suspVal, 0, static_cast<qint64>(SuspendScope::CurrentThread), "suspend_scope", outError) ||
      !validateIntRange(depVal, 0, INT64_MAX, "depends_on_id", outError)) {
    return false;
  }

  const QString typeStr = o.value(QStringLiteral("type")).toString();
  bool okType = true;
  s.type = typeStr.trimmed().isEmpty() ? EventPointType::SourceBreakpoint
                                       : eventPointTypeFromString(typeStr, &okType);
  if (!okType) {
    if (outError) *outError = QStringLiteral("Unknown event point type '%1'.").arg(typeStr);
    return false;
  }

  s.id = static_cast<uint64_t>(idVal);
  s.displayCode = o.value(QStringLiteral("display_code")).toString();
  s.groupName = o.value(QStringLiteral("group")).toString();
  s.target = o.value(QStringLiteral("target")).toString();
  s.file = o.value(QStringLiteral("file")).toString();
  s.line = static_cast<int>(lineVal);
  s.symbol = o.value(QStringLiteral("symbol")).toString();
  s.pending = o.value(QStringLiteral("pending")).toBool(true);
  s.watchExpression = o.value(QStringLiteral("watch_expr")).toString();
  s.watchAccess = static_cast<IBackendCoordinator::WatchpointAccessMode>(watchVal);
  s.catchKind = static_cast<CatchpointEventKind>(catchVal);
  s.catchFilter = o.value(QStringLiteral("catch_filter")).toString();
  s.mpiKind = static_cast<MpiEventKind>(mpiVal);
  s.mpiSymbolFilter = o.value(QStringLiteral("mpi_filter")).toString();
  s.endTarget = o.value(QStringLiteral("end_target")).toString();
  s.endFile = o.value(QStringLiteral("end_file")).toString();
  s.endLine = static_cast<int>(endLineVal);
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
  s.scope.kind = static_cast<TriggerScopeKind>(scopeVal);
  s.scope.rangeStart = (std::max)(0, o.value(QStringLiteral("range_start")).toInt(0));
  s.scope.rangeEnd = (std::max)(0, o.value(QStringLiteral("range_end")).toInt(0));
  for (const auto& rv : o.value(QStringLiteral("ranks")).toArray()) {
    const int r = rv.toInt(-1);
    if (r >= 0) s.scope.ranks.append(r);
  }
  s.scope.targetRank = (std::max)(0, o.value(QStringLiteral("target_rank")).toInt(0));
  s.scope.targetThreadId = (std::max)(1, o.value(QStringLiteral("target_thread")).toInt(1));
  s.hitPolicy.kind = static_cast<HitPolicyKind>(hitPolVal);
  s.hitPolicy.threshold = static_cast<uint32_t>(hitThrVal);
  s.suspendScope = static_cast<SuspendScope>(suspVal);
  s.dependsOnId = static_cast<uint64_t>(depVal);
  for (const auto& av : o.value(QStringLiteral("actions")).toArray()) {
    if (!av.isObject()) {
      if (outError) *outError = QStringLiteral("Invalid non-object entry in 'actions'.");
      return false;
    }
    EventAction act;
    if (!deserializeActionJson(av.toObject(), &act, outError)) return false;
    s.actions.append(std::move(act));
  }
  *out = std::move(s);
  return true;
}

void remapImportedReferences(QVector<EventPointSpec>& items,
                             const QVector<uint64_t>& importedNewIds,
                             const QHash<uint64_t, uint64_t>& oldToNewId) {
  if (oldToNewId.isEmpty() || importedNewIds.isEmpty()) return;
  for (auto& item : items) {
    if (!importedNewIds.contains(item.id)) continue;
    if (item.dependsOnId > 0 && oldToNewId.contains(item.dependsOnId)) {
      item.dependsOnId = oldToNewId.value(item.dependsOnId);
    }
    for (auto& act : item.actions) {
      if (act.targetEventPointId > 0 && oldToNewId.contains(act.targetEventPointId)) {
        act.targetEventPointId = oldToNewId.value(act.targetEventPointId);
      }
    }
  }
}

}  // namespace

void EventPointRegistry::commitImportedEventPoints(QVector<EventPointSpec>& staged, bool replaceExisting) {
  if (replaceExisting) {
    const QVector<EventPointSpec> removed = m_items;
    m_items.clear();
    m_nextId = 1;
    for (uint32_t& seq : m_nextSeqByType) seq = 1;
    for (const auto& oldSpec : removed) {
      emit eventPointSpecRemoved(oldSpec);
      emit eventPointRemoved(oldSpec.id);
    }
  } else {
    QHash<uint64_t, uint64_t> oldToNewId;
    QVector<uint64_t> assignedIds;
    assignedIds.reserve(staged.size());
    uint64_t nextAssigned = m_nextId;
    for (auto& spec : staged) {
      const uint64_t oldId = spec.id;
      while (contains(nextAssigned)) ++nextAssigned;
      const uint64_t newId = nextAssigned++;
      spec.id = newId;
      spec.displayCode.clear();
      if (oldId > 0) oldToNewId.insert(oldId, newId);
      assignedIds.append(newId);
    }
    remapImportedReferences(staged, assignedIds, oldToNewId);
  }
  for (auto& spec : staged) {
    (void)addEventPoint(std::move(spec));
  }
  emit registryChanged();
}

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
  QJsonParseError perr = {};
  const QJsonDocument doc = QJsonDocument::fromJson(jsonBytes, &perr);
  if (perr.error != QJsonParseError::NoError || !doc.isObject()) return false;
  const QJsonObject root = doc.object();
  if (root.contains(QStringLiteral("schema_version"))) {
    const qint64 sv = root.value(QStringLiteral("schema_version")).toInteger(-1);
    if (sv != kSupportedSchemaVersion) return false;
  }
  const QJsonValue arrVal = root.value(QStringLiteral("event_points"));
  if (!arrVal.isArray()) return false;

  QVector<EventPointSpec> staged;
  for (const auto& v : arrVal.toArray()) {
    if (!v.isObject()) return false;
    EventPointSpec spec;
    if (!deserializeSpecJson(v.toObject(), &spec, nullptr)) return false;
    if (spec.type != EventPointType::Timepoint) continue;
    staged.append(std::move(spec));
  }

  if (replaceExistingTimepoints) {
    QVector<EventPointSpec> removed;
    for (int i = m_items.size() - 1; i >= 0; --i) {
      if (m_items[i].type == EventPointType::Timepoint) {
        removed.append(m_items[i]);
        m_items.removeAt(i);
      }
    }
    for (const auto& oldSpec : removed) {
      for (auto& item : m_items) {
        if (item.dependsOnId == oldSpec.id) item.dependsOnId = 0;
      }
      emit eventPointSpecRemoved(oldSpec);
      emit eventPointRemoved(oldSpec.id);
    }
  }
  for (auto& spec : staged) {
    spec.id = 0;
    (void)addEventPoint(std::move(spec));
  }
  if (replaceExistingTimepoints || !staged.isEmpty()) emit registryChanged();
  return true;
}

bool EventPointRegistry::importFromJson(const QByteArray& jsonBytes,
                                        bool replaceExisting,
                                        QString* outError) {
  QJsonParseError perr = {};
  const QJsonDocument doc = QJsonDocument::fromJson(jsonBytes, &perr);
  if (perr.error != QJsonParseError::NoError || !doc.isObject()) {
    if (outError) *outError = perr.errorString();
    return false;
  }
  const QJsonObject root = doc.object();
  if (root.contains(QStringLiteral("schema_version"))) {
    const QJsonValue svVal = root.value(QStringLiteral("schema_version"));
    if (!svVal.isDouble() || svVal.toInteger(-1) != kSupportedSchemaVersion) {
      if (outError) *outError = QStringLiteral("Unsupported or invalid schema_version.");
      return false;
    }
  }
  const QJsonValue arrVal = root.value(QStringLiteral("event_points"));
  if (!arrVal.isArray()) {
    if (outError) *outError = QStringLiteral("Missing 'event_points' array.");
    return false;
  }

  QVector<EventPointSpec> staged;
  const QJsonArray arr = arrVal.toArray();
  staged.reserve(arr.size());
  for (const auto& v : arr) {
    if (!v.isObject()) {
      if (outError) *outError = QStringLiteral("Invalid non-object entry in 'event_points'.");
      return false;
    }
    EventPointSpec spec;
    if (!deserializeSpecJson(v.toObject(), &spec, outError)) return false;
    staged.append(std::move(spec));
  }

  commitImportedEventPoints(staged, replaceExisting);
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
        if (!a.luaArgs.isEmpty()) {
          toml::array luaArgsArr;
          for (const auto& arg : a.luaArgs) {
            toml::table argTbl;
            argTbl.insert("name", arg.name.toStdString());
            argTbl.insert("expression", arg.expression.toStdString());
            luaArgsArr.push_back(std::move(argTbl));
          }
          at.insert("lua_args", std::move(luaArgsArr));
        }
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
    if (const auto* svNode = root.get("schema_version")) {
      const auto svOpt = svNode->value<int64_t>();
      if (!svOpt || *svOpt != kSupportedSchemaVersion) {
        if (outError) *outError = QStringLiteral("Unsupported or invalid schema_version.");
        return false;
      }
    }
    const auto* ptsNode = root.get("event_points");
    if (!ptsNode || !ptsNode->is_array()) {
      if (outError) *outError = QStringLiteral("Missing 'event_points' array.");
      return false;
    }

    QVector<EventPointSpec> staged;
    if (const auto* pts = ptsNode->as_array()) {
      for (const auto& elem : *pts) {
        const auto* t = elem.as_table();
        if (!t) {
          if (outError) *outError = QStringLiteral("Invalid non-table entry in 'event_points'.");
          return false;
        }
        const int64_t idVal = (*t)["id"].value_or(int64_t{0});
        const int64_t lineVal = (*t)["line"].value_or(int64_t{0});
        const int64_t endLineVal = (*t)["end_line"].value_or(int64_t{0});
        const int64_t watchVal = (*t)["watch_access"].value_or(int64_t{0});
        const int64_t catchVal = (*t)["catch_kind"].value_or(int64_t{0});
        const int64_t mpiVal = (*t)["mpi_kind"].value_or(int64_t{0});
        const int64_t scopeVal = (*t)["scope_kind"].value_or(int64_t{0});
        const int64_t hitPolVal = (*t)["hit_policy"].value_or(int64_t{0});
        const int64_t hitThrVal = (*t)["hit_threshold"].value_or(int64_t{1});
        const int64_t suspVal = (*t)["suspend_scope"].value_or(int64_t{0});
        const int64_t depVal = (*t)["depends_on_id"].value_or(int64_t{0});

        if (!validateIntRange(idVal, 0, INT64_MAX, "id", outError) ||
            !validateIntRange(lineVal, 0, INT32_MAX, "line", outError) ||
            !validateIntRange(endLineVal, 0, INT32_MAX, "end_line", outError) ||
            !validateIntRange(watchVal, 0, static_cast<qint64>(IBackendCoordinator::WatchpointAccessMode::ReadWrite), "watch_access", outError) ||
            !validateIntRange(catchVal, 0, static_cast<qint64>(CatchpointEventKind::UnloadLib), "catch_kind", outError) ||
            !validateIntRange(mpiVal, 0, static_cast<qint64>(MpiEventKind::OpenMpLockContention), "mpi_kind", outError) ||
            !validateIntRange(scopeVal, 0, static_cast<qint64>(TriggerScopeKind::CurrentThread), "scope_kind", outError) ||
            !validateIntRange(hitPolVal, 0, static_cast<qint64>(HitPolicyKind::Once), "hit_policy", outError) ||
            !validateIntRange(hitThrVal, 0, UINT32_MAX, "hit_threshold", outError) ||
            !validateIntRange(suspVal, 0, static_cast<qint64>(SuspendScope::CurrentThread), "suspend_scope", outError) ||
            !validateIntRange(depVal, 0, INT64_MAX, "depends_on_id", outError)) {
          return false;
        }

        const QString typeStr =
            QString::fromStdString((*t)["type"].value_or(std::string{"source_breakpoint"}));
        bool okType = true;
        const EventPointType epType = eventPointTypeFromString(typeStr, &okType);
        if (!okType) {
          if (outError) *outError = QStringLiteral("Unknown event point type '%1'.").arg(typeStr);
          return false;
        }

        EventPointSpec s;
        s.id = static_cast<uint64_t>(idVal);
        s.displayCode = QString::fromStdString((*t)["display_code"].value_or(std::string{}));
        s.type = epType;
        s.groupName = QString::fromStdString((*t)["group"].value_or(std::string{}));
        s.target = QString::fromStdString((*t)["target"].value_or(std::string{}));
        s.file = QString::fromStdString((*t)["file"].value_or(std::string{}));
        s.line = static_cast<int>(lineVal);
        s.symbol = QString::fromStdString((*t)["symbol"].value_or(std::string{}));
        s.pending = (*t)["pending"].value_or(true);
        s.watchExpression = QString::fromStdString((*t)["watch_expr"].value_or(std::string{}));
        s.watchAccess = static_cast<IBackendCoordinator::WatchpointAccessMode>(watchVal);
        s.catchKind = static_cast<CatchpointEventKind>(catchVal);
        s.catchFilter = QString::fromStdString((*t)["catch_filter"].value_or(std::string{}));
        s.mpiKind = static_cast<MpiEventKind>(mpiVal);
        s.mpiSymbolFilter = QString::fromStdString((*t)["mpi_filter"].value_or(std::string{}));
        s.endTarget = QString::fromStdString((*t)["end_target"].value_or(std::string{}));
        s.endFile = QString::fromStdString((*t)["end_file"].value_or(std::string{}));
        s.endLine = static_cast<int>(endLineVal);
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
        s.scope.kind = static_cast<TriggerScopeKind>(scopeVal);
        s.scope.rangeStart = (std::max)(0, static_cast<int>((*t)["range_start"].value_or(int64_t{0})));
        s.scope.rangeEnd = (std::max)(0, static_cast<int>((*t)["range_end"].value_or(int64_t{0})));
        if (const auto* rks = (*t)["ranks"].as_array()) {
          for (const auto& rv : *rks) {
            if (auto iv = rv.value<int64_t>(); iv && *iv >= 0) s.scope.ranks.append(static_cast<int>(*iv));
          }
        }
        s.scope.targetRank = (std::max)(0, static_cast<int>((*t)["target_rank"].value_or(int64_t{0})));
        s.scope.targetThreadId = (std::max)(1, static_cast<int>((*t)["target_thread"].value_or(int64_t{1})));
        s.hitPolicy.kind = static_cast<HitPolicyKind>(hitPolVal);
        s.hitPolicy.threshold = static_cast<uint32_t>(hitThrVal);
        s.suspendScope = static_cast<SuspendScope>(suspVal);
        s.dependsOnId = static_cast<uint64_t>(depVal);
        if (const auto* acts = (*t)["actions"].as_array()) {
          for (const auto& av : *acts) {
            const auto* at = av.as_table();
            if (!at) {
              if (outError) *outError = QStringLiteral("Invalid non-table entry in 'actions'.");
              return false;
            }
            const int64_t aKind = (*at)["kind"].value_or(int64_t{0});
            const int64_t aTarget = (*at)["target_id"].value_or(int64_t{0});
            const int64_t aBytes = (*at)["capture_bytes"].value_or(int64_t{256});
            const int64_t aSusp = (*at)["suspend_scope"].value_or(int64_t{0});
            if (!validateIntRange(aKind, 0, static_cast<qint64>(EventActionKind::NotifyUser), "action.kind", outError) ||
                !validateIntRange(aTarget, 0, INT64_MAX, "action.target_id", outError) ||
                !validateIntRange(aBytes, 0, INT64_MAX, "action.capture_bytes", outError) ||
                !validateIntRange(aSusp, 0, static_cast<qint64>(SuspendScope::CurrentThread), "action.suspend_scope", outError)) {
              return false;
            }
            EventAction a;
            a.kind = static_cast<EventActionKind>(aKind);
            a.payload = QString::fromStdString((*at)["payload"].value_or(std::string{}));
            if (const auto* cmds = (*at)["commands"].as_array()) {
              for (const auto& cv : *cmds) {
                if (auto sv = cv.value<std::string>()) a.commands.append(QString::fromStdString(*sv));
              }
            }
            a.targetEventPointId = static_cast<uint64_t>(aTarget);
            a.captureByteCount = static_cast<uint64_t>(aBytes);
            a.suspendScope = static_cast<SuspendScope>(aSusp);
            if (auto lm = (*at)["lua_mode"].value<int64_t>()) {
              if (!validateIntRange(*lm, 0, static_cast<qint64>(LuaExecutionMode::InlineSnippet), "action.lua_mode", outError)) {
                return false;
              }
              a.luaMode = static_cast<LuaExecutionMode>(*lm);
            } else if (a.kind == EventActionKind::ExecuteLua && !a.payload.isEmpty()) {
              a.luaMode = LuaExecutionMode::InlineSnippet;
            }
            a.luaScriptPath =
                QString::fromStdString((*at)["lua_script_path"].value_or(std::string{}));
            if (const auto* luaArgsNode = (*at)["lua_args"].as_array()) {
              for (const auto& lv : *luaArgsNode) {
                if (const auto* lt = lv.as_table()) {
                  LuaArgSpec spec;
                  spec.name = QString::fromStdString((*lt)["name"].value_or(std::string{})).trimmed();
                  spec.expression =
                      QString::fromStdString((*lt)["expression"].value_or(std::string{})).trimmed();
                  if (!spec.expression.isEmpty()) a.luaArgs.append(std::move(spec));
                } else if (auto sv = lv.value<std::string>()) {
                  const auto parsed = LuaArgSpec::parseArgList(QString::fromStdString(*sv));
                  for (const auto& spec : parsed) a.luaArgs.append(spec);
                }
              }
            }
            s.actions.append(std::move(a));
          }
        }
        staged.append(std::move(s));
      }
    }

    commitImportedEventPoints(staged, replaceExisting);
    return true;
  } catch (const std::exception& ex) {
    if (outError) *outError = QString::fromUtf8(ex.what());
    return false;
  }
}

}  // namespace gridlock::core::execution
