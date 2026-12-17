/// @file CaliperEnv.cpp
/// @brief Implementation of LLNL Caliper preset serialization and launch environment injection.

#include "CaliperEnv.hpp"

#include <QStandardPaths>
#include <QStringList>

namespace gridlock::core {

namespace {
bool hasExplicitOutputClause(const QString& spec) {
  return spec.contains(QStringLiteral("output="), Qt::CaseInsensitive) ||
         spec.contains(QStringLiteral(".cali"), Qt::CaseInsensitive);
}

QString normalizeLeadingPrefix(QString raw) {
  raw = raw.trimmed();
  if (raw.startsWith(QStringLiteral("CALI_CONFIG="), Qt::CaseInsensitive)) {
    raw = raw.mid(12).trimmed();
  }
  return raw;
}
}  // namespace

QString caliperPresetToString(CaliperPreset preset) {
  switch (preset) {
    case CaliperPreset::RuntimeReport:
      return QStringLiteral("runtime-report");
    case CaliperPreset::RuntimeProfile:
      return QStringLiteral("runtime-profile");
    case CaliperPreset::OpenMpReport:
      return QStringLiteral("openmp-report");
    case CaliperPreset::Custom:
      return QStringLiteral("custom");
    case CaliperPreset::Off:
    default:
      return QStringLiteral("off");
  }
}

CaliperPreset caliperPresetFromString(QStringView text) noexcept {
  const QString norm = text.toString().trimmed().toLower();
  if (norm == QLatin1String("runtime-report")) return CaliperPreset::RuntimeReport;
  if (norm == QLatin1String("runtime-profile")) return CaliperPreset::RuntimeProfile;
  if (norm == QLatin1String("openmp-report")) return CaliperPreset::OpenMpReport;
  if (norm == QLatin1String("custom")) return CaliperPreset::Custom;
  return CaliperPreset::Off;
}

QString buildCaliConfigValue(const CaliperConfig& cfg) {
  QString base;
  switch (cfg.preset) {
    case CaliperPreset::Off:
      return {};
    case CaliperPreset::RuntimeReport:
      base = QStringLiteral("runtime-report,profile.mpi");
      break;
    case CaliperPreset::RuntimeProfile:
      base = QStringLiteral("runtime-profile");
      break;
    case CaliperPreset::OpenMpReport:
      base = QStringLiteral("openmp-report,show_threads=true,show_regions=false");
      break;
    case CaliperPreset::Custom:
      base = normalizeLeadingPrefix(cfg.customConfig);
      break;
  }

  const QString outPath = cfg.outputFilePath.trimmed();
  if (!outPath.isEmpty()) {
    // Do not overwrite an explicit user-supplied .cali or output= path inside Custom.
    if (cfg.preset != CaliperPreset::Custom || !hasExplicitOutputClause(base)) {
      const QString spotClause = QStringLiteral("spot(output=%1)").arg(outPath);
      base = base.isEmpty() ? spotClause : (base + QLatin1Char(',') + spotClause);
    }
  }
  return base;
}

void applyCaliperEnv(QProcessEnvironment& env, const CaliperConfig& cfg) {
  if (cfg.preset == CaliperPreset::Off) {
    return;
  }
  const QString caliVal = buildCaliConfigValue(cfg);
  if (!caliVal.isEmpty()) {
    env.insert(QStringLiteral("CALI_CONFIG"), caliVal);
  }
  if (cfg.preset == CaliperPreset::OpenMpReport) {
    env.insert(QStringLiteral("CALI_USE_OMPT"), QStringLiteral("1"));
  }
}

bool isCaliQueryAvailable(const QString& searchPathOverride) {
  if (!searchPathOverride.trimmed().isEmpty()) {
    const QStringList dirs = searchPathOverride.split(QLatin1Char(':'), Qt::SkipEmptyParts);
    return !QStandardPaths::findExecutable(QStringLiteral("cali-query"), dirs).isEmpty();
  }
  return !QStandardPaths::findExecutable(QStringLiteral("cali-query")).isEmpty();
}

}  // namespace gridlock::core
