/**
 * @file LaunchConfigManager.cpp
 * @brief Implementation of named `[[launch_config]]` TOML persistence and legacy ProjectSettings migration.
 */

#include "LaunchConfigManager.hpp"

#include <algorithm>
#include <sstream>

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>

#include <toml++/toml.hpp>
#include "ConfigManager.hpp"
#include "../execution/ExecutionTargetRegistry.hpp"
#include "../execution/ExecutionTargetSecurity.hpp"

namespace gridlock::core {
namespace {

QString settingsFilePathForWorkspace(const QString& workspacePath) {
  return QDir(workspacePath).filePath(QStringLiteral(".gridlock/settings.toml"));
}

bool loadTomlTablePreserveUnknown(const QString& filePath, toml::table& outTbl) {
  if (!QFileInfo::exists(filePath)) return true;
  try {
    outTbl = toml::parse_file(filePath.toStdString());
    return true;
  } catch (...) {
    return false;
  }
}

bool writeTomlAtomically(const QString& filePath, const toml::table& tbl) {
  std::ostringstream oss;
  oss << tbl << "\n";
  const QByteArray payload = QByteArray::fromStdString(oss.str());
  QSaveFile sf(filePath);
  return sf.open(QIODevice::WriteOnly | QIODevice::Text) &&
         sf.write(payload) == payload.size() &&
         sf.commit();
}

QString sanitizeConfigId(const QString& rawId, const QString& fallbackName, int index) {
  QString base = rawId.trimmed().isEmpty() ? fallbackName.trimmed() : rawId.trimmed();
  base.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_-]+")), QStringLiteral("_"));
  base.remove(QRegularExpression(QStringLiteral("^_+|_+$")));
  if (base.isEmpty()) base = QStringLiteral("config_%1").arg(index + 1);
  return base.toLower();
}

QString unquoteEnvValue(QString val) {
  val = val.trimmed();
  if (val.size() >= 2) {
    const char16_t first = val.front().unicode();
    const char16_t last = val.back().unicode();
    if ((first == u'"' && last == u'"') ||
        (first == u'\'' && last == u'\'')) {
      val = val.mid(1, val.size() - 2);
      if (first == u'"') {
        val.replace(QStringLiteral("\\\""), QStringLiteral("\""));
        val.replace(QStringLiteral("\\\\"), QStringLiteral("\\"));
      }
    }
  }
  return val;
}

}  // namespace

QString LaunchConfiguration::serializedEnvironment() const {
  return LaunchConfigManager::serializeEnvironmentMap(environmentMap);
}

LaunchConfigManager& LaunchConfigManager::instance() {
  static LaunchConfigManager s_instance;
  return s_instance;
}

QHash<QString, QString> LaunchConfigManager::parseEnvironmentLines(const QString& raw) {
  QHash<QString, QString> out;
  const QStringList lines = raw.split(QRegularExpression(QStringLiteral("[\\r\\n]+")), Qt::SkipEmptyParts);
  for (const QString& rawLine : lines) {
    const QString line = rawLine.trimmed();
    if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) continue;
    const int eqIdx = static_cast<int>(line.indexOf(QLatin1Char('=')));
    if (eqIdx <= 0) continue;
    const QString key = line.left(eqIdx).trimmed();
    if (key.isEmpty()) continue;
    const QString val = unquoteEnvValue(line.mid(eqIdx + 1));
    out.insert(key, val);
  }
  return out;
}

QString LaunchConfigManager::serializeEnvironmentMap(const QHash<QString, QString>& envMap) {
  QStringList lines;
  lines.reserve(envMap.size());
  QStringList keys = envMap.keys();
  std::sort(keys.begin(), keys.end());
  for (const QString& rawKey : keys) {
    const QString key = rawKey.trimmed();
    if (key.isEmpty()) continue;
    lines.append(QStringLiteral("%1=%2").arg(key, envMap.value(rawKey)));
  }
  return lines.join(QLatin1Char('\n'));
}

QProcessEnvironment LaunchConfigManager::buildEffectiveProcessEnvironment(
    const QProcessEnvironment& baseEnv,
    const QString& rawWorkspaceEnv,
    bool workspaceTrusted,
    bool* outBlockedUntrustedEnv) {
  if (outBlockedUntrustedEnv) *outBlockedUntrustedEnv = false;
  QProcessEnvironment effective = baseEnv;
  const QHash<QString, QString> wsEnv = parseEnvironmentLines(rawWorkspaceEnv);
  if (wsEnv.isEmpty()) return effective;
  if (!workspaceTrusted) {
    if (outBlockedUntrustedEnv) *outBlockedUntrustedEnv = true;
    return effective;
  }
  for (auto it = wsEnv.constBegin(); it != wsEnv.constEnd(); ++it) {
    effective.insert(it.key(), it.value());
  }
  return effective;
}

QVector<LaunchBeforeStep> LaunchConfigManager::defaultBeforeLaunchStepsForProvider(
    const QString& providerId) {
  const QString id = providerId.trimmed().toLower();
  if (id == QLatin1String("attach_remote")) return {};
  return {LaunchBeforeStep{QStringLiteral("build"), QStringLiteral("Build"), QString(), true}};
}

QList<LaunchConfiguration> LaunchConfigManager::loadForWorkspace(const QString& workspacePath) const {
  QList<LaunchConfiguration> out;
  const QString wsClean = workspacePath.trimmed();
  if (!wsClean.isEmpty()) {
    const QString settingsFile = settingsFilePathForWorkspace(wsClean);
    toml::table tbl;
    if (loadTomlTablePreserveUnknown(settingsFile, tbl)) {
      if (auto* arr = tbl["launch_config"].as_array()) {
        int idx = 0;
        for (const auto& elem : *arr) {
          const auto* entry = elem.as_table();
          if (!entry) continue;
          LaunchConfiguration cfg;
          cfg.name = QString::fromStdString((*entry)["name"].value_or(""));
          cfg.id = sanitizeConfigId(QString::fromStdString((*entry)["id"].value_or("")), cfg.name, idx);
          if (cfg.name.trimmed().isEmpty()) cfg.name = cfg.id;
          cfg.providerId = QString::fromStdString((*entry)["providerId"].value_or("")).trimmed().toLower();
          if (cfg.providerId.isEmpty()) cfg.providerId = QStringLiteral("native");
          cfg.targetBinary = QString::fromStdString((*entry)["targetBinary"].value_or(""));
          cfg.buildTarget = QString::fromStdString((*entry)["buildTarget"].value_or(""));
          cfg.extraBuildArgs = QString::fromStdString((*entry)["extraBuildArgs"].value_or(""));
          cfg.programArgs = QString::fromStdString((*entry)["programArgs"].value_or(""));
          cfg.workingDirectory = QString::fromStdString((*entry)["workingDirectory"].value_or(""));
          cfg.mpiRanks = (std::max)(1, (*entry)["mpiRanks"].value_or(1));
          cfg.mpiArgs = QString::fromStdString((*entry)["mpiArgs"].value_or(""));
          cfg.enablePmpiQueueSidecar = (*entry)["enablePmpiQueueSidecar"].value_or(false);
          cfg.enablePthreadTracing = (*entry)["enablePthreadTracing"].value_or(false);
          cfg.mpiReplayMode = QString::fromStdString((*entry)["mpiReplayMode"].value_or("off"));
          cfg.buildProfile = QString::fromStdString((*entry)["buildProfile"].value_or("Debug"));
          if (cfg.buildProfile.trimmed().isEmpty()) cfg.buildProfile = QStringLiteral("Debug");
          if (const auto* envTbl = (*entry)["env"].as_table()) {
            for (const auto& [k, v] : *envTbl) {
              if (v.is_string()) {
                cfg.environmentMap.insert(QString::fromStdString(std::string(k.str())),
                                          QString::fromStdString(v.as_string()->get()));
              }
            }
          } else if (auto envStr = (*entry)["environmentVariables"].value<std::string>()) {
            cfg.environmentMap = parseEnvironmentLines(QString::fromStdString(*envStr));
          }
          if (const auto* optTbl = (*entry)["provider_options"].as_table()) {
            for (const auto& [k, v] : *optTbl) {
              if (v.is_string()) {
                cfg.providerOptions.insert(QString::fromStdString(std::string(k.str())),
                                           QString::fromStdString(v.as_string()->get()));
              }
            }
          }
          cfg.executionTarget.targetId =
              QString::fromStdString((*entry)["execution_target"].value_or("local")).trimmed().toLower();
          if (cfg.executionTarget.targetId.isEmpty()) {
            cfg.executionTarget.targetId = QStringLiteral("local");
          }
          if (const auto* etTbl = (*entry)["execution_target_options"].as_table()) {
            QHash<QString, QString> etOpts;
            for (const auto& [k, v] : *etTbl) {
              const QString key = QString::fromStdString(std::string(k.str()));
              if (execution::isForbiddenCredentialKey(key)) continue;
              if (v.is_string()) {
                etOpts.insert(key, QString::fromStdString(v.as_string()->get()));
              }
            }
            if (auto* prov = execution::ExecutionTargetRegistry::instance().providerById(
                    cfg.executionTarget.targetId)) {
              prov->deserialize(etOpts, cfg.executionTarget);
            } else {
              cfg.executionTarget.customOptions = std::move(etOpts);
            }
          }
          {
            QHash<QString, QString> parallelMap;
            if (const auto* parTbl = (*entry)["parallel"].as_table()) {
              for (const auto& [k, v] : *parTbl) {
                if (v.is_string()) {
                  parallelMap.insert(QString::fromStdString(std::string(k.str())),
                                     QString::fromStdString(v.as_string()->get()));
                }
              }
            }
            cfg.parallel = LaunchConfigParallel::deserializeFromFlatMap(parallelMap, cfg.providerId);
          }
          if (const auto* stepsArr = (*entry)["before_launch"].as_array()) {
            for (const auto& stepNode : *stepsArr) {
              const auto* stepTbl = stepNode.as_table();
              if (!stepTbl) continue;
              LaunchBeforeStep st;
              st.kind = QString::fromStdString((*stepTbl)["kind"].value_or("build")).trimmed().toLower();
              if (st.kind.isEmpty()) st.kind = QStringLiteral("build");
              st.label = QString::fromStdString((*stepTbl)["label"].value_or("")).trimmed();
              if (st.label.isEmpty()) st.label = st.kind;
              st.argument = QString::fromStdString((*stepTbl)["argument"].value_or("")).trimmed();
              st.enabled = (*stepTbl)["enabled"].value_or(true);
              cfg.beforeLaunchSteps.append(std::move(st));
            }
          } else {
            cfg.beforeLaunchSteps = defaultBeforeLaunchStepsForProvider(cfg.providerId);
          }
          out.append(std::move(cfg));
          ++idx;
        }
      }
    }
  }

  if (out.isEmpty()) {
    const auto ps = ConfigManager::instance().loadProjectSettings();
    LaunchConfiguration defCfg;
    defCfg.id = QStringLiteral("default");
    defCfg.name = ps.projectName.trimmed().isEmpty()
                      ? QStringLiteral("Default Target")
                      : ps.projectName.trimmed();
    defCfg.providerId = QStringLiteral("native");
    defCfg.targetBinary = QString::fromStdString(ps.targetBinary).trimmed();
    defCfg.programArgs = !ps.targetArguments.isEmpty()
                             ? ps.targetArguments
                             : QString::fromStdString(ps.programArguments);
    defCfg.workingDirectory = QString::fromStdString(ps.workingDirectory).trimmed();
    if (defCfg.workingDirectory.isEmpty()) defCfg.workingDirectory = wsClean;
    defCfg.environmentMap = parseEnvironmentLines(QString::fromStdString(ps.environmentVariables));
    defCfg.beforeLaunchSteps = defaultBeforeLaunchStepsForProvider(defCfg.providerId);
    defCfg.mpiRanks = (std::max)(1, ps.mpiRanks);
    defCfg.mpiArgs = ps.mpiArgs;
    defCfg.enablePmpiQueueSidecar = ps.enablePmpiQueueSidecar;
    defCfg.enablePthreadTracing = ps.enablePthreadTracing;
    defCfg.mpiReplayMode = ps.mpiReplayMode;
    defCfg.buildProfile = ps.buildProfile.trimmed().isEmpty() ? QStringLiteral("Debug") : ps.buildProfile.trimmed();
    out.append(std::move(defCfg));
  }
  return out;
}

bool LaunchConfigManager::saveForWorkspace(const QString& workspacePath,
                                           const QList<LaunchConfiguration>& configs,
                                           const QString& activeId) const {
  const QString wsClean = workspacePath.trimmed();
  if (wsClean.isEmpty() || configs.isEmpty()) return false;

  QDir dir(wsClean);
  QDir().mkpath(dir.filePath(QStringLiteral(".gridlock")));
  const QString settingsFile = settingsFilePathForWorkspace(wsClean);

  toml::table tbl;
  if (!loadTomlTablePreserveUnknown(settingsFile, tbl)) return false;

  toml::array cfgArr;
  QList<LaunchConfiguration> normalized;
  normalized.reserve(configs.size());
  for (int i = 0; i < configs.size(); ++i) {
    LaunchConfiguration cfg = configs.at(i);
    cfg.name = cfg.name.trimmed().isEmpty() ? QStringLiteral("Config %1").arg(i + 1) : cfg.name.trimmed();
    cfg.id = sanitizeConfigId(cfg.id, cfg.name, i);
    cfg.providerId = cfg.providerId.trimmed().toLower();
    if (cfg.providerId.isEmpty()) cfg.providerId = QStringLiteral("native");
    cfg.mpiRanks = (std::max)(1, cfg.mpiRanks);
    if (cfg.buildProfile.trimmed().isEmpty()) cfg.buildProfile = QStringLiteral("Debug");

    toml::table entry;
    entry.insert("id", cfg.id.toStdString());
    entry.insert("name", cfg.name.toStdString());
    entry.insert("providerId", cfg.providerId.toStdString());
    entry.insert("targetBinary", cfg.targetBinary.trimmed().toStdString());
    if (!cfg.buildTarget.trimmed().isEmpty()) {
      entry.insert("buildTarget", cfg.buildTarget.trimmed().toStdString());
    }
    if (!cfg.extraBuildArgs.trimmed().isEmpty()) {
      entry.insert("extraBuildArgs", cfg.extraBuildArgs.trimmed().toStdString());
    }
    entry.insert("programArgs", cfg.programArgs.trimmed().toStdString());
    entry.insert("workingDirectory", cfg.workingDirectory.trimmed().toStdString());
    entry.insert("mpiRanks", cfg.mpiRanks);
    entry.insert("mpiArgs", cfg.mpiArgs.trimmed().toStdString());
    entry.insert("enablePmpiQueueSidecar", cfg.enablePmpiQueueSidecar);
    entry.insert("enablePthreadTracing", cfg.enablePthreadTracing);
    entry.insert("mpiReplayMode", cfg.mpiReplayMode.trimmed().toStdString());
    entry.insert("buildProfile", cfg.buildProfile.trimmed().toStdString());

    toml::table envTbl;
    QStringList envKeys = cfg.environmentMap.keys();
    std::sort(envKeys.begin(), envKeys.end());
    for (const QString& rawKey : envKeys) {
      const QString key = rawKey.trimmed();
      if (!key.isEmpty()) envTbl.insert(key.toStdString(), cfg.environmentMap.value(rawKey).toStdString());
    }
    entry.insert("env", std::move(envTbl));

    if (!cfg.providerOptions.isEmpty()) {
      toml::table optTbl;
      QStringList optKeys = cfg.providerOptions.keys();
      std::sort(optKeys.begin(), optKeys.end());
      for (const QString& rawKey : optKeys) {
        const QString key = rawKey.trimmed();
        if (!key.isEmpty()) {
          optTbl.insert(key.toStdString(), cfg.providerOptions.value(rawKey).toStdString());
        }
      }
      entry.insert("provider_options", std::move(optTbl));
    }

    const QString execTargetId = cfg.executionTarget.targetId.trimmed().isEmpty()
                                     ? QStringLiteral("local")
                                     : cfg.executionTarget.targetId.trimmed().toLower();
    entry.insert("execution_target", execTargetId.toStdString());
    QHash<QString, QString> etOpts;
    if (auto* prov = execution::ExecutionTargetRegistry::instance().providerById(execTargetId)) {
      etOpts = prov->serialize(cfg.executionTarget);
    } else {
      etOpts = cfg.executionTarget.customOptions;
    }
    if (!etOpts.isEmpty()) {
      toml::table etTbl;
      QStringList etKeys = etOpts.keys();
      std::sort(etKeys.begin(), etKeys.end());
      for (const QString& rawKey : etKeys) {
        const QString key = rawKey.trimmed();
        if (!key.isEmpty() && !execution::isForbiddenCredentialKey(key)) {
          etTbl.insert(key.toStdString(), etOpts.value(rawKey).toStdString());
        }
      }
      if (!etTbl.empty()) entry.insert("execution_target_options", std::move(etTbl));
    }

    const QHash<QString, QString> parMap = LaunchConfigParallel::serializeToFlatMap(cfg.parallel);
    if (!parMap.isEmpty()) {
      toml::table parTbl;
      QStringList parKeys = parMap.keys();
      std::sort(parKeys.begin(), parKeys.end());
      for (const QString& rawKey : parKeys) {
        const QString key = rawKey.trimmed();
        if (!key.isEmpty()) {
          parTbl.insert(key.toStdString(), parMap.value(rawKey).toStdString());
        }
      }
      if (!parTbl.empty()) entry.insert("parallel", std::move(parTbl));
    }

    toml::array stepsArr;
    for (const auto& step : cfg.beforeLaunchSteps) {
      toml::table stepTbl;
      const QString kind = step.kind.trimmed().isEmpty() ? QStringLiteral("build") : step.kind.trimmed().toLower();
      const QString label = step.label.trimmed().isEmpty() ? kind : step.label.trimmed();
      stepTbl.insert("kind", kind.toStdString());
      stepTbl.insert("label", label.toStdString());
      stepTbl.insert("argument", step.argument.trimmed().toStdString());
      stepTbl.insert("enabled", step.enabled);
      stepsArr.push_back(std::move(stepTbl));
    }
    entry.insert("before_launch", std::move(stepsArr));

    cfgArr.push_back(std::move(entry));
    normalized.append(std::move(cfg));
  }
  tbl.insert_or_assign("launch_config", std::move(cfgArr));

  QString resolvedActive = activeId.trimmed();
  bool activeFound = false;
  for (const auto& c : normalized) {
    if (c.id == resolvedActive) {
      activeFound = true;
      break;
    }
  }
  if (!activeFound) resolvedActive = normalized.first().id;

  toml::table projTbl;
  if (auto* existing = tbl["project"].as_table()) projTbl = *existing;
  projTbl.insert_or_assign("activeLaunchConfigId", resolvedActive.toStdString());
  tbl.insert_or_assign("project", std::move(projTbl));

  if (!writeTomlAtomically(settingsFile, tbl)) return false;

  for (const auto& c : normalized) {
    if (c.id == resolvedActive) {
      syncProjectSettingsFromConfig(wsClean, c);
      break;
    }
  }
  return true;
}

QString LaunchConfigManager::activeConfigId(const QString& workspacePath) const {
  const QString wsClean = workspacePath.trimmed();
  if (wsClean.isEmpty()) return QStringLiteral("default");
  toml::table tbl;
  if (loadTomlTablePreserveUnknown(settingsFilePathForWorkspace(wsClean), tbl)) {
    if (const auto* proj = tbl["project"].as_table()) {
      const QString id = QString::fromStdString((*proj)["activeLaunchConfigId"].value_or("")).trimmed();
      if (!id.isEmpty()) return id;
    }
  }
  const auto all = loadForWorkspace(wsClean);
  return all.isEmpty() ? QStringLiteral("default") : all.first().id;
}

bool LaunchConfigManager::setActiveConfigId(const QString& workspacePath, const QString& configId) const {
  const QString wsClean = workspacePath.trimmed();
  if (wsClean.isEmpty() || configId.trimmed().isEmpty()) return false;
  const QList<LaunchConfiguration> all = loadForWorkspace(wsClean);
  for (const auto& c : all) {
    if (c.id == configId.trimmed()) {
      return saveForWorkspace(wsClean, all, c.id);
    }
  }
  return false;
}

LaunchConfiguration LaunchConfigManager::activeConfig(const QString& workspacePath) const {
  const QList<LaunchConfiguration> all = loadForWorkspace(workspacePath);
  if (all.isEmpty()) return {};
  const QString id = activeConfigId(workspacePath);
  for (const auto& c : all) {
    if (c.id == id) return c;
  }
  return all.first();
}

void LaunchConfigManager::syncProjectSettingsFromConfig(const QString& workspacePath,
                                                        const LaunchConfiguration& cfg) const {
  auto& cm = ConfigManager::instance();
  const QString prevWs = cm.workspacePath();
  const bool switchedWs = !workspacePath.isEmpty() && prevWs != workspacePath;
  struct RestoreWorkspaceGuard {
    ConfigManager& cfgMgr;
    QString previous;
    bool active;
    ~RestoreWorkspaceGuard() {
      if (active) cfgMgr.setWorkspace(previous);
    }
  } restoreGuard{cm, prevWs, switchedWs};
  if (switchedWs) {
    cm.setWorkspace(workspacePath);
  }
  auto ps = cm.loadProjectSettings();
  ps.targetBinary = cfg.targetBinary.trimmed().toStdString();
  ps.targetArguments = cfg.programArgs.trimmed();
  ps.programArguments = ps.targetArguments.toStdString();
  ps.workingDirectory = cfg.workingDirectory.trimmed().toStdString();
  const QHash<QString, QString> mergedEnv = LaunchConfigParallel::buildMergedEnvironment(cfg, true);
  ps.environmentVariables = serializeEnvironmentMap(mergedEnv).toStdString();
  ps.mpiRanks = (std::max)(1, cfg.mpiRanks);
  const QStringList effMpiFlags = LaunchConfigParallel::buildEffectiveMpiFlags(cfg, true);
  ps.mpiArgs = effMpiFlags.isEmpty() ? cfg.mpiArgs.trimmed() : effMpiFlags.join(QLatin1Char(' '));
  ps.enablePmpiQueueSidecar = cfg.enablePmpiQueueSidecar;
  ps.enablePthreadTracing = cfg.enablePthreadTracing;
  ps.mpiReplayMode = cfg.mpiReplayMode.trimmed().isEmpty() ? QStringLiteral("off") : cfg.mpiReplayMode.trimmed();
  if (!cfg.buildProfile.trimmed().isEmpty()) {
    ps.buildProfile = cfg.buildProfile.trimmed();
  }
  cm.saveProjectSettings(ps);
  if (!cfg.targetBinary.trimmed().isEmpty()) {
    cm.setProgramArgs(cfg.targetBinary, ps.targetArguments);
  }
  auto ds = cm.debuggerSettings();
  ds.defaultRanks = ps.mpiRanks;
  ds.mpiArgs = ps.mpiArgs;
  cm.saveDebuggerSettings(ds);
}

}  // namespace gridlock::core
