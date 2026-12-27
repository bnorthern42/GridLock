/**
 * @file ConfigManagerWorkspace.cpp
 * @brief Per-workspace `.gridlock/` TOML persistence, breakpoints, project settings, and recent sessions.
 *
 * Implements source-line and conditional/logpoint breakpoint persistence,
 * `.gridlock/settings.toml` and `.gridlock/workspace.toml` project/watch state,
 * workspace-scoped theme/debugger-engine/disassembly/telemetry overrides, and
 * recent workspace/session MRU list management.
 */

#include "ConfigManager.hpp"
#include "ConfigTomlState.hpp"
#include "../utils/GridlockLog.hpp"
#include "../utils/SafeFileLoader.hpp"

#include <exception>
#include <fstream>
#include <string>

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QSettings>
#include <algorithm>

namespace gridlock::core {

namespace detail {

bool loadTomlForUpdate(const QString& filePath, toml::table& outTbl) {
  if (!QFileInfo::exists(filePath)) return true;
  utils::SafeFileLoadOptions opts;
  opts.maxBytes = 4LL * 1024 * 1024;
  opts.allowBinary = false;
  opts.allowInvalidUtf8 = false;
  const auto loaded = utils::SafeFileLoader::inspectAndRead(filePath, opts);
  if (!loaded.isOk()) {
    qWarning() << "[ConfigManager] Unreadable workspace TOML:" << filePath << loaded.errorMessage;
    return false;
  }
  if (loaded.rawBytes.trimmed().isEmpty()) {
    outTbl = toml::table();
    return true;
  }
  try {
    outTbl = toml::parse(std::string_view(loaded.rawBytes.constData(),
                                          static_cast<size_t>(loaded.rawBytes.size())));
    return true;
  } catch (const std::exception& err) {
    qWarning() << "[ConfigManager] Corrupt workspace TOML:" << filePath << err.what();
    const QString bakPath = filePath + QStringLiteral(".bak");
    if (!QFileInfo::exists(bakPath)) {
      QFile::copy(filePath, bakPath);
    }
    return false;
  }
}

bool writeTomlAtomically(const QString& filePath, const toml::table& tbl) {
  std::ostringstream oss;
  oss << tbl << "\n";
  const QByteArray payload = QByteArray::fromStdString(oss.str());
  QSaveFile sf(filePath);
  const bool ok = sf.open(QIODevice::WriteOnly | QIODevice::Text) &&
                  sf.write(payload) == payload.size() &&
                  sf.commit();
  if (ok) {
    ConfigManager::recordInternalConfigWrite(filePath, payload);
  }
  return ok;
}

}  // namespace detail

using detail::loadTomlForUpdate;
using detail::writeTomlAtomically;

/**
 * @brief Loads source breakpoints for @p targetExecutable from `.gridlock/workspace.toml`.
 *
 * Normalizes relative file keys against `m_workspacePath` so GDB always receives
 * canonical absolute file paths.
 */
QHash<QString, QSet<int>> ConfigManager::breakpoints(QString targetExecutable) const {
  QHash<QString, QSet<int>> breakpoints;
  if (m_workspacePath.isEmpty()) {
    QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
    const QString groupKey = QStringLiteral("bp_lines/%1").arg(targetExecutable.isEmpty() ? QStringLiteral("default") : targetExecutable);
    const int n = s.beginReadArray(groupKey);
    for (int i = 0; i < n; ++i) {
      s.setArrayIndex(i);
      const QString file = s.value("file").toString();
      const int line = s.value("line").toInt();
      if (!file.isEmpty() && line > 0) breakpoints[QFileInfo(file).absoluteFilePath()].insert(line);
    }
    s.endArray();
    for (const auto& bc : breakpointConfigs(targetExecutable)) {
      if (!bc.file.isEmpty() && bc.line > 0) breakpoints[QFileInfo(bc.file).absoluteFilePath()].insert(bc.line);
    }
    return breakpoints;
  }

  if (targetExecutable.isEmpty()) {
    targetExecutable = QString::fromStdString(loadProjectSettings().targetBinary);
  }

  const QString workspaceFile = QDir(m_workspacePath).filePath(".gridlock/workspace.toml");
  toml::table tbl;
  try {
    tbl = toml::parse_file(workspaceFile.toStdString());
  } catch (...) {
    return breakpoints;
  }

  if (auto* bps = tbl["breakpoints"].as_table()) {
    auto* targetBps = bps->get(targetExecutable.toStdString());
    if ((!targetBps || (targetBps->as_table() && targetBps->as_table()->empty())) && !targetExecutable.isEmpty()) {
      targetBps = bps->get("");
    }
    if (targetBps) {
      if (const auto* targetTbl = targetBps->as_table()) {
        for (const auto& [file, lines] : *targetTbl) {
          if (const auto* linesArr = lines.as_array()) {
            QString path = QString::fromStdString(std::string(file.str()));
            if (QFileInfo(path).isRelative()) path = QDir(m_workspacePath).filePath(path);
            QSet<int> lineSet;
            for (const auto& elem : *linesArr) {
              if (const auto* val = elem.as_integer()) lineSet.insert(val->get());
            }
            if (!lineSet.isEmpty()) breakpoints[QFileInfo(path).absoluteFilePath()] = lineSet;
          }
        }
      }
    }
  }
  for (const auto& bc : breakpointConfigs(targetExecutable)) {
    if (!bc.file.isEmpty() && bc.line > 0) breakpoints[QFileInfo(bc.file).absoluteFilePath()].insert(bc.line);
  }
  return breakpoints;
}

/** @brief Saves source breakpoints for @p targetExecutable to `.gridlock/workspace.toml`. */
void ConfigManager::saveBreakpoints(const QHash<QString, QSet<int>>& breakpoints, QString targetExecutable) {
  if (m_workspacePath.isEmpty()) {
    QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
    const QString groupKey = QStringLiteral("bp_lines/%1").arg(targetExecutable.isEmpty() ? QStringLiteral("default") : targetExecutable);
    s.remove(groupKey);
    s.beginWriteArray(groupKey);
    int idx = 0;
    for (auto it = breakpoints.constBegin(); it != breakpoints.constEnd(); ++it) {
      const QString absPath = QFileInfo(it.key()).absoluteFilePath();
      for (int line : *it) {
        if (line <= 0) continue;
        s.setArrayIndex(idx++);
        s.setValue("file", absPath);
        s.setValue("line", line);
      }
    }
    s.endArray();
    return;
  }

  if (targetExecutable.isEmpty()) {
    targetExecutable = QString::fromStdString(loadProjectSettings().targetBinary);
  }

  QDir dir(m_workspacePath);
  QDir().mkpath(dir.filePath(QStringLiteral(".gridlock")));
  const QString workspaceFile = dir.filePath(".gridlock/workspace.toml");

  toml::table tbl;
  if (!loadTomlForUpdate(workspaceFile, tbl)) return;

  toml::table allBpsTable;
  if (auto* existingBps = tbl["breakpoints"].as_table()) allBpsTable = *existingBps;

  // Store canonical absolute source paths to prevent GDB `No source file named...` errors.
  toml::table targetBpsTable;
  QHash<QString, QSet<int>> normalizedBps;
  for (auto it = breakpoints.constBegin(); it != breakpoints.constEnd(); ++it) {
    QList<int> sortedLines(it->cbegin(), it->cend());
    std::sort(sortedLines.begin(), sortedLines.end());
    toml::array linesArr;
    for (int line : sortedLines) {
      if (line > 0) linesArr.push_back(line);
    }
    const QFileInfo fi(it.key());
    const QString absPath = fi.absoluteFilePath();
    const QString canonPath = fi.canonicalFilePath().isEmpty() ? absPath : fi.canonicalFilePath();
    targetBpsTable.insert(absPath.toStdString(), linesArr);
    normalizedBps[absPath].unite(*it);
    if (canonPath != absPath) normalizedBps[canonPath].unite(*it);
  }

  allBpsTable.insert_or_assign(targetExecutable.toStdString(), targetBpsTable);
  tbl.insert_or_assign("breakpoints", allBpsTable);

  // Prune removed (file, line) entries from workspace breakpoint_configs so deleted breakpoints never linger.
  if (auto* existingCfgTbl = tbl["breakpoint_configs"].as_table()) {
    const std::string tKey = targetExecutable.toStdString();
    if (auto* arrNode = existingCfgTbl->get(tKey); arrNode && arrNode->is_array()) {
      toml::array kept;
      for (const auto& elem : *arrNode->as_array()) {
        if (const auto* row = elem.as_table()) {
          const QFileInfo fi(QString::fromStdString(row->get("file") && row->get("file")->is_string()
                                                        ? std::string(row->get("file")->as_string()->get())
                                                        : std::string()));
          const QString f = fi.absoluteFilePath();
          const QString cf = fi.canonicalFilePath().isEmpty() ? f : fi.canonicalFilePath();
          const QString sym =
              (row->get("symbol") && row->get("symbol")->is_string())
                  ? QString::fromStdString(std::string(row->get("symbol")->as_string()->get())).trimmed()
                  : QString();
          const int ln = (row->get("line") && row->get("line")->is_integer()) ? static_cast<int>(row->get("line")->as_integer()->get()) : 0;
          if (!sym.isEmpty() || normalizedBps.value(f).contains(ln) || normalizedBps.value(cf).contains(ln)) kept.push_back(*row);
        }
      }
      toml::table updatedCfgTbl = *existingCfgTbl;
      updatedCfgTbl.insert_or_assign(tKey, kept);
      tbl.insert_or_assign("breakpoint_configs", updatedCfgTbl);
    }
  }

  (void)writeTomlAtomically(workspaceFile, tbl);
}

/** @brief Loads extended breakpoint metadata (condition, rankFilter, ignoreCount, logMessage, enabled) from `.gridlock/workspace.toml` (or INI when no workspace is set). */
QList<BreakpointConfig> ConfigManager::breakpointConfigs(const QString& targetExecutable) const {
  if (!m_workspacePath.isEmpty()) {
    QString targetKey = targetExecutable;
    if (targetKey.isEmpty()) targetKey = QString::fromStdString(loadProjectSettings().targetBinary);
    const QString workspaceFile = QDir(m_workspacePath).filePath(QStringLiteral(".gridlock/workspace.toml"));
    toml::table tbl;
    try {
      tbl = toml::parse_file(workspaceFile.toStdString());
    } catch (...) {
      return {};
    }
    QList<BreakpointConfig> out;
    if (const auto* cfgTbl = tbl["breakpoint_configs"].as_table()) {
      const toml::node* arrNode = cfgTbl->get(targetKey.toStdString());
      if ((!arrNode || (arrNode->is_array() && arrNode->as_array()->empty())) && !targetKey.isEmpty()) {
        arrNode = cfgTbl->get("");
      }
      if (arrNode && arrNode->is_array()) {
        for (const auto& elem : *arrNode->as_array()) {
          const auto* row = elem.as_table();
          if (!row) continue;
          QString path = (row->get("file") && row->get("file")->is_string())
                             ? QString::fromStdString(std::string(row->get("file")->as_string()->get()))
                             : QString();
          QString symbol = (row->get("symbol") && row->get("symbol")->is_string())
                               ? QString::fromStdString(std::string(row->get("symbol")->as_string()->get())).trimmed()
                               : QString();
          if (path.isEmpty() && symbol.isEmpty()) continue;
          if (!path.isEmpty() && QFileInfo(path).isRelative()) path = QDir(m_workspacePath).filePath(path);
          BreakpointConfig bc;
          bc.file = path.isEmpty() ? QString() : QFileInfo(path).absoluteFilePath();
          bc.line = (row->get("line") && row->get("line")->is_integer()) ? static_cast<int>(row->get("line")->as_integer()->get()) : 0;
          bc.rankFilter = (row->get("rank") && row->get("rank")->is_integer()) ? static_cast<int>(row->get("rank")->as_integer()->get()) : -1;
          bc.condition = (row->get("cond") && row->get("cond")->is_string()) ? QString::fromStdString(std::string(row->get("cond")->as_string()->get())) : QString();
          bc.ignoreCount = (row->get("ignore") && row->get("ignore")->is_integer()) ? (std::max)(0, static_cast<int>(row->get("ignore")->as_integer()->get())) : 0;
          bc.logMessage = (row->get("log") && row->get("log")->is_string()) ? QString::fromStdString(std::string(row->get("log")->as_string()->get())) : QString();
          bc.enabled = (row->get("enabled") && row->get("enabled")->is_boolean()) ? row->get("enabled")->as_boolean()->get() : true;
          bc.symbol = symbol;
          bc.pending = (row->get("pending") && row->get("pending")->is_boolean()) ? row->get("pending")->as_boolean()->get() : true;
          bc.logTemplate = bc.logMessage;
          bc.isLogpoint = (row->get("is_logpoint") && row->get("is_logpoint")->is_boolean())
                              ? row->get("is_logpoint")->as_boolean()->get()
                              : !bc.logMessage.isEmpty();
          bc.autoContinue = (row->get("auto_continue") && row->get("auto_continue")->is_boolean())
                                ? row->get("auto_continue")->as_boolean()->get()
                                : bc.isLogpoint;
          if ((!bc.file.isEmpty() && bc.line > 0) || !bc.symbol.isEmpty()) out.append(std::move(bc));
        }
      }
    }
    return out;
  }

  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  const int n = s.beginReadArray(QStringLiteral("bp_meta/%1").arg(targetExecutable.isEmpty() ? QStringLiteral("default") : targetExecutable));
  QList<BreakpointConfig> out;
  for (int i = 0; i < n; ++i) {
    s.setArrayIndex(i);
    const QString logMsg = s.value("log").toString();
    const bool isLp = s.value("is_logpoint", !logMsg.isEmpty()).toBool();
    const bool autoCont = s.value("auto_continue", isLp).toBool();
    out.append({s.value("file").toString(), s.value("line").toInt(), s.value("rank", -1).toInt(),
                s.value("cond").toString(), s.value("ignore", 0).toInt(), logMsg,
                s.value("enabled", true).toBool(), s.value("symbol").toString(),
                s.value("pending", true).toBool(), isLp, logMsg, autoCont});
  }
  s.endArray();
  return out;
}

/** @brief Persists extended breakpoint metadata (condition, rankFilter, ignoreCount, logMessage, enabled, symbol, pending) to `.gridlock/workspace.toml` (or INI when no workspace is set). */
void ConfigManager::saveBreakpointConfigs(const QList<BreakpointConfig>& configs, const QString& targetExecutable) {
  if (!m_workspacePath.isEmpty()) {
    QString targetKey = targetExecutable;
    if (targetKey.isEmpty()) targetKey = QString::fromStdString(loadProjectSettings().targetBinary);
    QDir dir(m_workspacePath);
    QDir().mkpath(dir.filePath(QStringLiteral(".gridlock")));
    const QString workspaceFile = dir.filePath(QStringLiteral(".gridlock/workspace.toml"));
    toml::table tbl;
    if (!loadTomlForUpdate(workspaceFile, tbl)) return;

    toml::table allCfgTbl;
    if (const auto* existing = tbl["breakpoint_configs"].as_table()) allCfgTbl = *existing;
    toml::array cfgArr;
    for (const auto& c : configs) {
      const bool hasFileLine = (!c.file.trimmed().isEmpty() && c.line > 0);
      const QString cleanSym = c.symbol.trimmed();
      if (!hasFileLine && cleanSym.isEmpty()) continue;
      toml::table row;
      row.insert("file", hasFileLine ? QFileInfo(c.file).absoluteFilePath().toStdString() : std::string());
      row.insert("line", hasFileLine ? c.line : 0);
      row.insert("rank", c.rankFilter);
      row.insert("cond", c.condition.toStdString());
      row.insert("ignore", (std::max)(0, c.ignoreCount));
      const QString effectiveLog = !c.logTemplate.isEmpty() ? c.logTemplate : c.logMessage;
      row.insert("log", effectiveLog.toStdString());
      row.insert("enabled", c.enabled);
      if (c.isLogpoint || !effectiveLog.isEmpty()) {
        row.insert("is_logpoint", true);
        row.insert("auto_continue", c.autoContinue);
      }
      if (!cleanSym.isEmpty()) {
        row.insert("symbol", cleanSym.toStdString());
        row.insert("pending", c.pending);
      }
      cfgArr.push_back(std::move(row));
    }
    allCfgTbl.insert_or_assign(targetKey.toStdString(), std::move(cfgArr));
    tbl.insert_or_assign("breakpoint_configs", std::move(allCfgTbl));
    (void)writeTomlAtomically(workspaceFile, tbl);
    return;
  }

  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  const QString groupKey = QStringLiteral("bp_meta/%1").arg(targetExecutable.isEmpty() ? QStringLiteral("default") : targetExecutable);
  s.remove(groupKey);
  s.beginWriteArray(groupKey);
  for (int i = 0; i < configs.size(); ++i) {
    s.setArrayIndex(i);
    s.setValue("file", configs[i].file);
    s.setValue("line", configs[i].line);
    s.setValue("rank", configs[i].rankFilter);
    s.setValue("cond", configs[i].condition);
    s.setValue("ignore", (std::max)(0, configs[i].ignoreCount));
    const QString effectiveLog = !configs[i].logTemplate.isEmpty() ? configs[i].logTemplate : configs[i].logMessage;
    s.setValue("log", effectiveLog);
    s.setValue("enabled", configs[i].enabled);
    s.setValue("is_logpoint", configs[i].isLogpoint || !effectiveLog.isEmpty());
    s.setValue("auto_continue", configs[i].autoContinue);
    s.setValue("symbol", configs[i].symbol.trimmed());
    s.setValue("pending", configs[i].pending);
  }
  s.endArray();
}

namespace {
/** @brief Normalizes a target executable path to a canonical or clean absolute key for per-target argument storage. */
QString normalizeTargetArgsKey(const QString& rawPath) {
  const QString trimmed = rawPath.trimmed();
  if (trimmed.isEmpty()) return QString();
  const QFileInfo fi(trimmed);
  const QString canon = fi.canonicalFilePath();
  return !canon.isEmpty() ? canon : QDir::cleanPath(fi.absoluteFilePath());
}
}  // namespace

/** @brief Returns CLI arguments strictly scoped to @p targetBinaryPath (workspace TOML or in-memory map; never global QSettings). */
QString ConfigManager::programArgs(const QString& targetBinaryPath) const {
  const QString key = normalizeTargetArgsKey(targetBinaryPath);
  if (key.isEmpty()) return QString();
  if (!m_workspacePath.isEmpty()) {
    const QString settingsFile = QDir(m_workspacePath).filePath(".gridlock/settings.toml");
    toml::table tbl;
    try { tbl = toml::parse_file(settingsFile.toStdString()); } catch (...) {}
    if (auto* proj = tbl["project"].as_table()) {
      if (auto* targetArgsTbl = (*proj)["target_args"].as_table()) {
        if (auto* node = targetArgsTbl->get(key.toStdString()); node && node->is_string())
          return QString::fromStdString(node->as_string()->get());
        if (auto* rawNode = targetArgsTbl->get(targetBinaryPath.trimmed().toStdString()); rawNode && rawNode->is_string())
          return QString::fromStdString(rawNode->as_string()->get());
      }
      const QString savedBinKey = normalizeTargetArgsKey(QString::fromStdString((*proj)["targetBinary"].value_or("")));
      const QString wsKey = normalizeTargetArgsKey(m_workspacePath);
      const bool keyInWs = !wsKey.isEmpty() && (key == wsKey || key.startsWith(wsKey + QLatin1Char('/')));
      if ((!savedBinKey.isEmpty() && savedBinKey == key) || (savedBinKey.isEmpty() && keyInWs)) {
        const std::string fallback = (*proj)["targetArguments"].value_or((*proj)["programArguments"].value_or(""));
        if (!fallback.empty()) return QString::fromStdString(fallback);
      }
    }
  }
  return m_targetProgramArgs.value(key);
}

/** @brief Persists CLI arguments strictly for @p targetBinaryPath in `.gridlock/settings.toml` and in-memory target map. */
void ConfigManager::setProgramArgs(const QString& targetBinaryPath, const QString& args) const {
  const QString key = normalizeTargetArgsKey(targetBinaryPath);
  if (key.isEmpty()) return;
  const QString trimmedArgs = args.trimmed();
  if (trimmedArgs.isEmpty()) m_targetProgramArgs.remove(key);
  else m_targetProgramArgs.insert(key, trimmedArgs);
  if (m_workspacePath.isEmpty()) return;
  QDir dir(m_workspacePath);
  QDir().mkpath(dir.filePath(QStringLiteral(".gridlock")));
  const QString settingsFile = dir.filePath(".gridlock/settings.toml");
  toml::table tbl;
  if (!loadTomlForUpdate(settingsFile, tbl)) return;
  toml::table projTbl;
  if (auto* existing = tbl["project"].as_table()) projTbl = *existing;
  toml::table targetArgsTbl;
  if (auto* existingArgs = projTbl["target_args"].as_table()) targetArgsTbl = *existingArgs;
  if (trimmedArgs.isEmpty()) targetArgsTbl.erase(key.toStdString());
  else targetArgsTbl.insert_or_assign(key.toStdString(), trimmedArgs.toStdString());
  projTbl.insert_or_assign("target_args", targetArgsTbl);
  const QString savedBinKey = normalizeTargetArgsKey(QString::fromStdString(projTbl["targetBinary"].value_or("")));
  if (!savedBinKey.isEmpty() && savedBinKey == key) {
    projTbl.insert_or_assign("programArguments", trimmedArgs.toStdString());
    projTbl.insert_or_assign("targetArguments", trimmedArgs.toStdString());
  }
  tbl.insert_or_assign("project", projTbl);
  (void)writeTomlAtomically(settingsFile, tbl);
}

/** @brief Loads target binary settings from `.gridlock/settings.toml` and watches from `workspace.toml`. */
ProjectSettings ConfigManager::loadProjectSettings() const {
  const DebuggerSettings ds = debuggerSettings();
  ProjectSettings ps;
  ps.mpiRanks = ds.defaultRanks;
  ps.mpiArgs = ds.mpiArgs;
  if (m_workspacePath.isEmpty()) {
    QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
    ps.projectName = s.value("project/projectName", "").toString();
    ps.targetBinary = s.value("project/targetBinary", "").toString().toStdString();
    ps.targetArguments = programArgs(QString::fromStdString(ps.targetBinary));
    ps.programArguments = ps.targetArguments.toStdString();
    ps.workingDirectory = s.value("project/workingDirectory", "").toString().toStdString();
    ps.mpiRanks = (std::max)(1, s.value("project/mpiRanks", ds.defaultRanks).toInt());
    ps.mpiArgs = s.value("project/mpiArgs", ds.mpiArgs).toString();
    ps.enablePmpiQueueSidecar = s.value("project/enablePmpiQueueSidecar", false).toBool();
    ps.enablePthreadTracing = s.value("project/enablePthreadTracing", false).toBool();
    ps.mpiReplayMode = s.value("project/mpiReplayMode", QStringLiteral("off")).toString();
    return ps;
  }
  const QString settingsFile = QDir(m_workspacePath).filePath(".gridlock/settings.toml");
  toml::table tbl;
  try { tbl = toml::parse_file(settingsFile.toStdString()); } catch (...) {}
  if (auto* proj = tbl["project"].as_table()) {
    ps.projectName = QString::fromStdString((*proj)["projectName"].value_or(""));
    ps.targetBinary = (*proj)["targetBinary"].value_or("");
    const QString binKey = normalizeTargetArgsKey(QString::fromStdString(ps.targetBinary));
    QString scopedArgs;
    if (!binKey.isEmpty()) {
      if (auto* targetArgsTbl = (*proj)["target_args"].as_table()) {
        if (auto* node = targetArgsTbl->get(binKey.toStdString()); node && node->is_string())
          scopedArgs = QString::fromStdString(node->as_string()->get());
      }
    }
    if (scopedArgs.isEmpty()) {
      const std::string fallback = (*proj)["targetArguments"].value_or((*proj)["programArguments"].value_or(""));
      scopedArgs = QString::fromStdString(fallback);
    }
    ps.targetArguments = scopedArgs;
    ps.programArguments = scopedArgs.toStdString();
    ps.environmentVariables = (*proj)["environmentVariables"].value_or("");
    ps.workingDirectory = (*proj)["workingDirectory"].value_or("");
    ps.customGdbPath = (*proj)["customGdbPath"].value_or("gdb");
    ps.mpiRanks = (std::max)(1, (*proj)["mpiRanks"].value_or(ds.defaultRanks));
    if (proj->contains("mpiArgs")) ps.mpiArgs = QString::fromStdString((*proj)["mpiArgs"].value_or(""));
    ps.enablePmpiQueueSidecar = (*proj)["enablePmpiQueueSidecar"].value_or(false);
    ps.enablePthreadTracing = (*proj)["enablePthreadTracing"].value_or(false);
    ps.mpiReplayMode = QString::fromStdString((*proj)["mpiReplayMode"].value_or("off"));
    if (proj->contains("build_profile")) ps.buildProfile = QString::fromStdString((*proj)["build_profile"].value_or("Debug"));
    if (proj->contains("build_directory")) ps.buildDirectory = QString::fromStdString((*proj)["build_directory"].value_or(""));
  }
  const QString workspaceFile = QDir(m_workspacePath).filePath(".gridlock/workspace.toml");
  toml::table wTbl;
  try { wTbl = toml::parse_file(workspaceFile.toStdString()); } catch (...) {}
  if (const auto* proj = wTbl["workspace"].as_table()) {
    if (const auto* watches = (*proj)["watchExpressions"].as_array()) {
      for (const auto& elem : *watches) {
        if (const auto* str = elem.as_string()) ps.watchExpressions.push_back(str->get());
      }
    }
  }
  return ps;
}

/** @brief Persists project target settings to `.gridlock/settings.toml` and watches to `workspace.toml`. */
void ConfigManager::saveProjectSettings(const ProjectSettings& ps) const {
  const QString effArgs = (!ps.targetArguments.isEmpty() ? ps.targetArguments : QString::fromStdString(ps.programArguments)).trimmed();
  const QString binKey = normalizeTargetArgsKey(QString::fromStdString(ps.targetBinary));
  if (!binKey.isEmpty()) {
    if (effArgs.isEmpty()) m_targetProgramArgs.remove(binKey);
    else m_targetProgramArgs.insert(binKey, effArgs);
  }
  QSettings s(debuggerSettingsPath(), QSettings::IniFormat);
  if (!ps.projectName.trimmed().isEmpty()) s.setValue("project/projectName", ps.projectName.trimmed());
  s.setValue("project/targetBinary", QString::fromStdString(ps.targetBinary));
  s.remove("project/targetArguments");  // Never persist program arguments globally across targets/workspaces.
  s.setValue("project/workingDirectory", QString::fromStdString(ps.workingDirectory));
  s.setValue("project/mpiRanks", ps.mpiRanks > 0 ? ps.mpiRanks : defaultRanks());
  s.setValue("project/mpiArgs", ps.mpiArgs);
  s.setValue("project/enablePmpiQueueSidecar", ps.enablePmpiQueueSidecar);
  s.setValue("project/enablePthreadTracing", ps.enablePthreadTracing);
  s.setValue("project/mpiReplayMode", ps.mpiReplayMode);
  if (m_workspacePath.isEmpty()) { s.sync(); return; }
  QDir dir(m_workspacePath);
  QDir().mkpath(dir.filePath(QStringLiteral(".gridlock")));
  const QString settingsFile = dir.filePath(".gridlock/settings.toml");
  toml::table tbl;
  if (!loadTomlForUpdate(settingsFile, tbl)) return;
  toml::table projTbl;
  if (auto* existing = tbl["project"].as_table()) projTbl = *existing;
  toml::table targetArgsTbl;
  if (auto* existingArgs = projTbl["target_args"].as_table()) targetArgsTbl = *existingArgs;
  if (!binKey.isEmpty()) {
    if (effArgs.isEmpty()) targetArgsTbl.erase(binKey.toStdString());
    else targetArgsTbl.insert_or_assign(binKey.toStdString(), effArgs.toStdString());
  }
  if (!ps.projectName.trimmed().isEmpty()) {
    projTbl.insert_or_assign("projectName", ps.projectName.trimmed().toStdString());
  }
  projTbl.insert_or_assign("targetBinary", ps.targetBinary.empty() ? "" : ps.targetBinary);
  projTbl.insert_or_assign("programArguments", effArgs.toStdString());
  projTbl.insert_or_assign("targetArguments", effArgs.toStdString());
  projTbl.insert_or_assign("target_args", targetArgsTbl);
  projTbl.insert_or_assign("environmentVariables", ps.environmentVariables.empty() ? "" : ps.environmentVariables);
  projTbl.insert_or_assign("workingDirectory", ps.workingDirectory.empty() ? "" : ps.workingDirectory);
  projTbl.insert_or_assign("enablePmpiQueueSidecar", ps.enablePmpiQueueSidecar);
  projTbl.insert_or_assign("enablePthreadTracing", ps.enablePthreadTracing);
  projTbl.insert_or_assign("mpiReplayMode", ps.mpiReplayMode.toStdString());
  projTbl.insert_or_assign("customGdbPath", ps.customGdbPath.empty() ? "gdb" : ps.customGdbPath);
  projTbl.insert_or_assign("mpiRanks", ps.mpiRanks > 0 ? ps.mpiRanks : defaultRanks());
  projTbl.insert_or_assign("mpiArgs", ps.mpiArgs.toStdString());
  projTbl.insert_or_assign("build_profile", (ps.buildProfile.trimmed().isEmpty() ? QStringLiteral("Debug") : ps.buildProfile.trimmed()).toStdString());
  projTbl.insert_or_assign("build_directory", ps.buildDirectory.trimmed().toStdString());
  tbl.insert_or_assign("project", projTbl);
  (void)writeTomlAtomically(settingsFile, tbl);

  const QString workspaceFile = dir.filePath(".gridlock/workspace.toml");
  toml::table wTbl;
  if (!loadTomlForUpdate(workspaceFile, wTbl)) return;
  toml::table wProjTbl;
  if (auto* existing = wTbl["workspace"].as_table()) wProjTbl = *existing;
  toml::array watches;
  for (const auto& w : ps.watchExpressions) {
    if (!w.empty()) watches.push_back(w);
  }
  wProjTbl.insert_or_assign("watchExpressions", watches);
  wTbl.insert_or_assign("workspace", wProjTbl);
  (void)writeTomlAtomically(workspaceFile, wTbl);
}

}  // namespace gridlock::core
