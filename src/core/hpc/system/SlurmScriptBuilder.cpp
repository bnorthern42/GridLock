/**
 * @file SlurmScriptBuilder.cpp
 * @brief Implementation of pure Slurm script, state predicate, and compute-node endpoint helpers.
 */

#include "SlurmScriptBuilder.hpp"

#include "../../managers/ConfigManager.hpp"

#include <QDir>
#include <QProcess>
#include <QRegularExpression>
#include <algorithm>

namespace gridlock::core {

QString SlurmScriptBuilder::escapeShellArg(const QString& raw) {
  QString out;
  out.reserve(raw.size() + 8);
  for (qsizetype i = 0; i < raw.size(); ++i) {
    const char16_t ch = raw.at(i).unicode();
    if (ch == u'\\' || ch == u'"' || ch == u'$' || ch == u'`') {
      out.append(QLatin1Char('\\'));
    }
    out.append(QChar(ch));
  }
  return QStringLiteral("\"%1\"").arg(out);
}

int SlurmScriptBuilder::parseJobIdFromSbatchStdout(const QString& stdoutText) {
  const QString trimmed = stdoutText.trimmed();
  static const QRegularExpression parsableRx(QStringLiteral("^(\\d+)(?:;.*)?$"),
                                             QRegularExpression::MultilineOption);
  if (const auto m = parsableRx.match(trimmed); m.hasMatch()) return m.captured(1).toInt();
  static const QRegularExpression bannerRx(QStringLiteral("Submitted batch job\\s+(\\d+)"));
  if (const auto m = bannerRx.match(trimmed); m.hasMatch()) return m.captured(1).toInt();
  return -1;
}

bool SlurmScriptBuilder::isPendingSlurmState(const QString& state) {
  return state == QLatin1String("PENDING") || state == QLatin1String("PD") ||
         state == QLatin1String("CONFIGURING") || state == QLatin1String("CF") ||
         state == QLatin1String("RESV_DEL_HOLD") || state == QLatin1String("REQUEUE_HOLD") ||
         state == QLatin1String("REQUEUED") || state == QLatin1String("STAGE_OUT");
}

bool SlurmScriptBuilder::isRunningSlurmState(const QString& state) {
  return state == QLatin1String("RUNNING") || state == QLatin1String("R");
}

bool SlurmScriptBuilder::isTerminalFailureSlurmState(const QString& state) {
  return state == QLatin1String("FAILED") || state == QLatin1String("F") ||
         state == QLatin1String("CANCELLED") || state == QLatin1String("CA") ||
         state == QLatin1String("TIMEOUT") || state == QLatin1String("TO") ||
         state == QLatin1String("NODE_FAIL") || state == QLatin1String("NF") ||
         state == QLatin1String("OUT_OF_MEMORY") || state == QLatin1String("OOM") ||
         state == QLatin1String("BOOT_FAIL") || state == QLatin1String("BF") ||
         state == QLatin1String("PREEMPTED") || state == QLatin1String("PR") ||
         state == QLatin1String("DEADLINE") || state == QLatin1String("DL") ||
         state == QLatin1String("COMPLETED") || state == QLatin1String("CD") ||
         state == QLatin1String("COMPLETING") || state == QLatin1String("CG");
}

int SlurmScriptBuilder::inferTotalRanksFromScript(const QString& scriptText,
                                                  int fallbackNodes,
                                                  int fallbackTasksPerNode) {
  int nodes = (std::max)(1, fallbackNodes);
  int explicitNodes = -1;
  int explicitNtasks = -1;
  int explicitTasksPerNode = -1;

  static const QRegularExpression rxLong(QStringLiteral("^\\s*#SBATCH\\s+--([a-zA-Z0-9_-]+)(?:=|\\s+)(\\S+)"));
  static const QRegularExpression rxShort(QStringLiteral("^\\s*#SBATCH\\s+-([Nn])\\s*=?(?:\\s*)(\\d+)"));
  for (const QString& raw : scriptText.split(QLatin1Char('\n'))) {
    const QString ln = raw.trimmed();
    if (const auto m = rxLong.match(ln); m.hasMatch()) {
      const QString key = m.captured(1).toLower();
      const int v = m.captured(2).toInt();
      if (v > 0) {
        if (key == QLatin1String("nodes")) explicitNodes = v;
        else if (key == QLatin1String("ntasks")) explicitNtasks = v;
        else if (key == QLatin1String("ntasks-per-node")) explicitTasksPerNode = v;
      }
      continue;
    }
    if (const auto m = rxShort.match(ln); m.hasMatch()) {
      const QString f = m.captured(1);
      const int v = m.captured(2).toInt();
      if (v > 0) {
        if (f == QLatin1String("N")) explicitNodes = v;
        else if (f == QLatin1String("n")) explicitNtasks = v;
      }
    }
  }
  if (explicitNodes > 0) nodes = explicitNodes;
  if (explicitNtasks > 0) return explicitNtasks;
  if (explicitTasksPerNode > 0) return nodes * explicitTasksPerNode;
  return nodes * (std::max)(1, fallbackTasksPerNode);
}

QStringList SlurmScriptBuilder::buildComputeRankEndpoints(const QStringList& hostnames,
                                                          int totalRanks,
                                                          int basePort) {
  const int ranks = (std::max)(1, totalRanks);
  const QStringList hosts = hostnames.isEmpty() ? QStringList{QStringLiteral("localhost")} : hostnames;
  const int hostCount = hosts.size();
  const int ranksPerNode = (std::max)(1, (ranks + hostCount - 1) / hostCount);
  QStringList out;
  out.reserve(ranks);
  for (int r = 0; r < ranks; ++r) {
    const int nodeIdx = (std::min)(hostCount - 1, r / ranksPerNode);
    out.append(QStringLiteral("%1:%2").arg(hosts[nodeIdx].trimmed()).arg(basePort + r));
  }
  return out;
}

QByteArray SlurmScriptBuilder::gdbserverWrapperScriptBody() {
  return QByteArrayLiteral(
      "#!/bin/sh\n"
      "RANK=\"${OMPI_COMM_WORLD_RANK:-${PMIX_RANK:-${PMI_RANK:-${MV2_COMM_WORLD_RANK:-${SLURM_PROCID:-0}}}}}\"\n"
      "BASE_PORT=\"${GRIDLOCK_GDBSERVER_BASE_PORT:-2345}\"\n"
      "PORT=$((BASE_PORT + RANK))\n"
      "exec gdbserver --multi \"0.0.0.0:${PORT}\" \"$@\"\n");
}

QString SlurmScriptBuilder::buildStagedBatchScript(const QString& rawScript,
                                                   const SlurmSettings& defaults,
                                                   const QString& wrapperPath,
                                                   const QString& targetBinary,
                                                   const QString& targetArgs,
                                                   const QString& stagingDir,
                                                   int basePort) {
  auto sanitizeSbatchToken = [](const QString& raw, const QString& fallback) -> QString {
    QString out;
    out.reserve(raw.size());
    for (const QChar ch : raw.trimmed()) {
      const char16_t u = ch.unicode();
      if ((u >= u'a' && u <= u'z') || (u >= u'A' && u <= u'Z') || (u >= u'0' && u <= u'9') ||
          u == u'_' || u == u'-' || u == u'.' || u == u'/' || u == u':') {
        out.append(ch);
      }
    }
    return (out.isEmpty() || out.startsWith(QLatin1Char('-'))) ? fallback : out;
  };
  QString base = rawScript;
  if (base.trimmed().isEmpty()) {
    base = QStringLiteral("#!/bin/bash\n#SBATCH --job-name=%1\n#SBATCH --partition=%2\n#SBATCH --nodes=%3\n#SBATCH --ntasks-per-node=%4\n%5 \"{FILE}\"\n")
               .arg(sanitizeSbatchToken(defaults.jobName, QStringLiteral("gridlock_debug")),
                    sanitizeSbatchToken(defaults.partition, QStringLiteral("batch")))
               .arg((std::max)(1, defaults.nodes))
               .arg((std::max)(1, defaults.tasksPerNode))
               .arg(sanitizeSbatchToken(defaults.mpiLauncher, QStringLiteral("srun")));
  }

  QString wrappedCmd = escapeShellArg(wrapperPath);
  if (!targetBinary.trimmed().isEmpty()) wrappedCmd += QLatin1Char(' ') + escapeShellArg(targetBinary.trimmed());
  if (!targetArgs.trimmed().isEmpty()) {
    for (const QString& argTok : QProcess::splitCommand(targetArgs.trimmed())) {
      if (!argTok.isEmpty()) wrappedCmd += QLatin1Char(' ') + escapeShellArg(argTok);
    }
  }

  bool replacedPlaceholder = false;
  for (const QString& tok : {QStringLiteral("\"{FILE}\""), QStringLiteral("\"%%FILE%%\""),
                             QStringLiteral("'{FILE}'"), QStringLiteral("'%%FILE%%'"),
                             QStringLiteral("{FILE}"), QStringLiteral("%%FILE%%")}) {
    if (base.contains(tok)) {
      base.replace(tok, wrappedCmd);
      replacedPlaceholder = true;
    }
  }

  QStringList lines = base.split(QLatin1Char('\n'));
  if (lines.isEmpty() || !lines.first().trimmed().startsWith(QStringLiteral("#!"))) {
    lines.prepend(QStringLiteral("#!/bin/bash"));
  }
  int lastHeaderIdx = 0;
  for (int i = 1; i < lines.size(); ++i) {
    const QString t = lines[i].trimmed();
    if (t.startsWith(QStringLiteral("#SBATCH")) || t.isEmpty() || t.startsWith(QLatin1Char('#'))) {
      if (t.startsWith(QStringLiteral("#SBATCH"))) lastHeaderIdx = i;
    } else {
      break;
    }
  }

  const QString escapedStagingDir = escapeShellArg(QDir::cleanPath(stagingDir));
  const QString envPrelude = QStringLiteral(
      "export GRIDLOCK_GDBSERVER_BASE_PORT=%1\n"
      "if [ -n \"${SLURM_JOB_ID:-}\" ] && [ -n \"${SLURM_NODELIST:-}\" ]; then printf '%s\\n' \"$SLURM_NODELIST\" > %2\"/gridlock_nodelist_${SLURM_JOB_ID}.txt\"; fi")
                                 .arg(basePort)
                                 .arg(escapedStagingDir);
  lines.insert(lastHeaderIdx + 1, envPrelude);

  if (!replacedPlaceholder && !targetBinary.trimmed().isEmpty()) {
    static const QRegularExpression launchRx(QStringLiteral("^(\\s*(?:srun(?:\\s+--mpi=\\S+)?|mpirun|mpiexec)\\b)(.*)$"));
    bool wrappedExisting = false;
    for (int i = lastHeaderIdx + 2; i < lines.size(); ++i) {
      if (const auto m = launchRx.match(lines[i]); m.hasMatch()) {
        lines[i] = QStringLiteral("%1 %2").arg(m.captured(1), wrappedCmd);
        wrappedExisting = true;
        break;
      }
    }
    if (!wrappedExisting) lines.append(QStringLiteral("srun %1").arg(wrappedCmd));
  }
  return lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

}  // namespace gridlock::core
