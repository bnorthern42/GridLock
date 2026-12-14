/**
 * @file BatchReportExporter.cpp
 * @brief Implementation of SARIF v2.1.0, JUnit XML, and JSON batch report serialization.
 */

#include "BatchReportExporter.hpp"

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QXmlStreamWriter>

#include <algorithm>
#include <cstdio>

namespace gridlock::cli {

namespace {

QString sarifLevelForSeverity(BatchSeverity sev) {
  switch (sev) {
    case BatchSeverity::Info: return QStringLiteral("note");
    case BatchSeverity::Warning: return QStringLiteral("warning");
    case BatchSeverity::Error:
    case BatchSeverity::Critical: return QStringLiteral("error");
  }
  return QStringLiteral("error");
}

QJsonObject findingToJsonObject(const BatchFinding& f) {
  QJsonObject obj;
  obj[QStringLiteral("rule_id")] = f.ruleId;
  obj[QStringLiteral("rule_name")] = f.ruleName;
  obj[QStringLiteral("category")] = BatchReportExporter::checkKindKey(f.category);
  obj[QStringLiteral("severity")] = BatchReportExporter::severityName(f.severity);
  obj[QStringLiteral("failure")] = f.failure;
  obj[QStringLiteral("message")] = f.message;
  if (!f.detail.isEmpty()) obj[QStringLiteral("detail")] = f.detail;
  if (!f.file.isEmpty()) obj[QStringLiteral("file")] = f.file;
  if (f.line > 0) obj[QStringLiteral("line")] = f.line;
  if (!f.function.isEmpty()) obj[QStringLiteral("function")] = f.function;
  if (f.rank >= 0) obj[QStringLiteral("rank")] = f.rank;
  QJsonArray ranksArr;
  for (int r : f.involvedRanks) ranksArr.append(r);
  obj[QStringLiteral("involved_ranks")] = ranksArr;
  return obj;
}

QJsonObject pipelineEventToJsonObject(const BatchPipelineEventSummary& ev) {
  QJsonObject obj;
  obj[QStringLiteral("display_code")] = ev.displayCode;
  obj[QStringLiteral("type")] = ev.type;
  obj[QStringLiteral("target")] = ev.target;
  obj[QStringLiteral("hit_count")] = static_cast<qint64>(ev.hitCount);
  QJsonArray ranksArr;
  for (int r : ev.triggeredRanks) ranksArr.append(r);
  obj[QStringLiteral("triggered_ranks")] = ranksArr;
  QJsonArray actionsArr;
  for (const QString& a : ev.executedActions) actionsArr.append(a);
  obj[QStringLiteral("executed_actions")] = actionsArr;
  QJsonArray logsArr;
  for (const QString& l : ev.logs) logsArr.append(l);
  obj[QStringLiteral("logs")] = logsArr;
  return obj;
}

QString formatFindingLocationAndRanks(const BatchFinding& f) {
  QStringList parts;
  if (!f.message.isEmpty()) parts.append(f.message);
  if (!f.file.isEmpty()) {
    parts.append(f.line > 0 ? QStringLiteral("Location: %1:%2").arg(f.file).arg(f.line)
                            : QStringLiteral("Location: %1").arg(f.file));
  }
  if (!f.function.isEmpty()) parts.append(QStringLiteral("Function: %1").arg(f.function));
  if (f.rank >= 0) parts.append(QStringLiteral("Rank: %1").arg(f.rank));
  if (!f.involvedRanks.isEmpty()) {
    QStringList rs;
    rs.reserve(f.involvedRanks.size());
    for (int r : f.involvedRanks) rs.append(QString::number(r));
    parts.append(QStringLiteral("Involved ranks: [%1]").arg(rs.join(QStringLiteral(", "))));
  }
  if (!f.detail.isEmpty()) parts.append(f.detail);
  return parts.join(QLatin1Char('\n'));
}

QString checkKeyForFinding(const BatchFinding& f) {
  switch (f.category) {
    case BatchCheckKind::Deadlock: return QStringLiteral("deadlock");
    case BatchCheckKind::Mpi: return QStringLiteral("mpi");
    case BatchCheckKind::OpenMp: return QStringLiteral("openmp");
    case BatchCheckKind::FloatingPoint: return QStringLiteral("fp");
    case BatchCheckKind::Leaks: return QStringLiteral("leaks");
    case BatchCheckKind::Pipeline: return QStringLiteral("pipeline");
    case BatchCheckKind::TargetCrash:
    case BatchCheckKind::Timeout: return QStringLiteral("execution");
  }
  return QStringLiteral("execution");
}

QString sanitizeXml10Text(const QString& input) {
  QString out;
  out.reserve(input.size());
  for (const QChar ch : input) {
    const char16_t u = ch.unicode();
    if (u == 0x09 || u == 0x0A || u == 0x0D || (u >= 0x20 && u <= 0xD7FF) ||
        (u >= 0xE000 && u <= 0xFFFD)) {
      out.append(ch);
    }
  }
  return out;
}

}  // namespace

std::optional<BatchReportFormat> BatchReportExporter::parseFormat(QStringView text) noexcept {
  const QStringView trimmed = text.trimmed();
  if (trimmed.compare(u"json", Qt::CaseInsensitive) == 0) return BatchReportFormat::Json;
  if (trimmed.compare(u"sarif", Qt::CaseInsensitive) == 0) return BatchReportFormat::Sarif;
  if (trimmed.compare(u"junit", Qt::CaseInsensitive) == 0 ||
      trimmed.compare(u"junit-xml", Qt::CaseInsensitive) == 0) {
    return BatchReportFormat::Junit;
  }
  return std::nullopt;
}

QString BatchReportExporter::formatName(BatchReportFormat format) {
  switch (format) {
    case BatchReportFormat::Json: return QStringLiteral("json");
    case BatchReportFormat::Sarif: return QStringLiteral("sarif");
    case BatchReportFormat::Junit: return QStringLiteral("junit");
  }
  return QStringLiteral("json");
}

QString BatchReportExporter::checkKindKey(BatchCheckKind kind) {
  switch (kind) {
    case BatchCheckKind::Pipeline: return QStringLiteral("pipeline");
    case BatchCheckKind::Deadlock: return QStringLiteral("deadlock");
    case BatchCheckKind::Mpi: return QStringLiteral("mpi");
    case BatchCheckKind::OpenMp: return QStringLiteral("openmp");
    case BatchCheckKind::FloatingPoint: return QStringLiteral("fp");
    case BatchCheckKind::Leaks: return QStringLiteral("leaks");
    case BatchCheckKind::TargetCrash: return QStringLiteral("crash");
    case BatchCheckKind::Timeout: return QStringLiteral("timeout");
  }
  return QStringLiteral("unknown");
}

QString BatchReportExporter::severityName(BatchSeverity severity) {
  switch (severity) {
    case BatchSeverity::Info: return QStringLiteral("info");
    case BatchSeverity::Warning: return QStringLiteral("warning");
    case BatchSeverity::Error: return QStringLiteral("error");
    case BatchSeverity::Critical: return QStringLiteral("critical");
  }
  return QStringLiteral("error");
}

QByteArray BatchReportExporter::toJson(const BatchReport& report) {
  QJsonObject root;
  root[QStringLiteral("schema_version")] = QStringLiteral("1.0");
  root[QStringLiteral("tool")] = report.toolName;
  root[QStringLiteral("version")] = report.toolVersion;
  root[QStringLiteral("target")] = report.targetPath;
  QJsonArray argsArr;
  for (const QString& a : report.targetArgs) argsArr.append(a);
  root[QStringLiteral("args")] = argsArr;
  root[QStringLiteral("ranks")] = report.requestedRanks;
  root[QStringLiteral("timeout_seconds")] = report.timeoutSeconds;
  QJsonArray checksArr;
  for (const QString& c : report.enabledChecks) checksArr.append(c);
  root[QStringLiteral("checks")] = checksArr;
  if (!report.pipelinePath.isEmpty()) {
    root[QStringLiteral("pipeline")] = report.pipelinePath;
  }
  const QDateTime startUtc = report.startedAtUtc.isValid()
                                 ? report.startedAtUtc.toUTC()
                                 : QDateTime::currentDateTimeUtc();
  root[QStringLiteral("started_at_utc")] = startUtc.toString(Qt::ISODateWithMs);
  root[QStringLiteral("duration_ms")] = static_cast<qint64>(report.durationMs);
  root[QStringLiteral("launch_succeeded")] = report.launchSucceeded;
  root[QStringLiteral("timed_out")] = report.timedOut;
  root[QStringLiteral("target_exited_cleanly")] = report.targetExitedCleanly;
  root[QStringLiteral("exit_code")] = report.exitCode;
  root[QStringLiteral("status")] = report.summaryStatus;

  QJsonObject statusObj;
  for (auto it = report.checkStatuses.constBegin(); it != report.checkStatuses.constEnd(); ++it) {
    statusObj[it.key()] = it.value();
  }
  root[QStringLiteral("check_statuses")] = statusObj;

  int criticalCount = 0;
  int errorCount = 0;
  int warningCount = 0;
  int infoCount = 0;
  QJsonArray findingsArr;
  for (const auto& f : report.findings) {
    switch (f.severity) {
      case BatchSeverity::Critical: ++criticalCount; break;
      case BatchSeverity::Error: ++errorCount; break;
      case BatchSeverity::Warning: ++warningCount; break;
      case BatchSeverity::Info: ++infoCount; break;
    }
    findingsArr.append(findingToJsonObject(f));
  }
  uint64_t totalPipelineHits = 0;
  QJsonArray pipelineArr;
  for (const auto& ev : report.pipelineEvents) {
    totalPipelineHits += ev.hitCount;
    pipelineArr.append(pipelineEventToJsonObject(ev));
  }

  QJsonObject summary;
  summary[QStringLiteral("total_findings")] = report.findings.size();
  summary[QStringLiteral("critical")] = criticalCount;
  summary[QStringLiteral("errors")] = errorCount;
  summary[QStringLiteral("warnings")] = warningCount;
  summary[QStringLiteral("info")] = infoCount;
  summary[QStringLiteral("pipeline_events")] = report.pipelineEvents.size();
  summary[QStringLiteral("pipeline_hits")] = static_cast<qint64>(totalPipelineHits);
  root[QStringLiteral("summary")] = summary;
  root[QStringLiteral("findings")] = findingsArr;
  root[QStringLiteral("pipeline_events")] = pipelineArr;
  if (!report.stdoutText.isEmpty()) root[QStringLiteral("stdout")] = report.stdoutText;
  if (!report.stderrText.isEmpty()) root[QStringLiteral("stderr")] = report.stderrText;

  return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

QByteArray BatchReportExporter::toSarif(const BatchReport& report) {
  QJsonObject root;
  root[QStringLiteral("$schema")] = QStringLiteral(
      "https://raw.githubusercontent.com/oasis-tcs/sarif-spec/master/Schemata/sarif-schema-2.1.0.json");
  root[QStringLiteral("version")] = QStringLiteral("2.1.0");

  QHash<QString, int> ruleIndexById;
  QJsonArray rulesArr;
  QJsonArray resultsArr;

  for (const auto& f : report.findings) {
    const QString rId = f.ruleId.isEmpty() ? QStringLiteral("GL-BATCH-000") : f.ruleId;
    int ruleIdx = ruleIndexById.value(rId, -1);
    if (ruleIdx < 0) {
      ruleIdx = rulesArr.size();
      ruleIndexById.insert(rId, ruleIdx);
      QJsonObject ruleObj;
      ruleObj[QStringLiteral("id")] = rId;
      ruleObj[QStringLiteral("name")] = f.ruleName.isEmpty() ? rId : f.ruleName;
      QJsonObject shortDesc;
      shortDesc[QStringLiteral("text")] = f.message;
      ruleObj[QStringLiteral("shortDescription")] = shortDesc;
      QJsonObject defCfg;
      defCfg[QStringLiteral("level")] = sarifLevelForSeverity(f.severity);
      ruleObj[QStringLiteral("defaultConfiguration")] = defCfg;
      rulesArr.append(ruleObj);
    }

    QJsonObject resObj;
    resObj[QStringLiteral("ruleId")] = rId;
    resObj[QStringLiteral("ruleIndex")] = ruleIdx;
    resObj[QStringLiteral("level")] = sarifLevelForSeverity(f.severity);
    QJsonObject msgObj;
    msgObj[QStringLiteral("text")] = f.detail.isEmpty() ? f.message : QStringLiteral("%1 — %2").arg(f.message, f.detail);
    resObj[QStringLiteral("message")] = msgObj;

    if (!f.file.isEmpty() || !f.function.isEmpty()) {
      QJsonObject locObj;
      if (!f.file.isEmpty()) {
        QJsonObject artLoc;
        artLoc[QStringLiteral("uri")] = f.file;
        QJsonObject region;
        region[QStringLiteral("startLine")] = (std::max)(1, f.line);
        QJsonObject physLoc;
        physLoc[QStringLiteral("artifactLocation")] = artLoc;
        physLoc[QStringLiteral("region")] = region;
        locObj[QStringLiteral("physicalLocation")] = physLoc;
      }
      if (!f.function.isEmpty()) {
        QJsonArray logicalArr;
        QJsonObject logEntry;
        logEntry[QStringLiteral("fullyQualifiedName")] = f.function;
        logicalArr.append(logEntry);
        locObj[QStringLiteral("logicalLocations")] = logicalArr;
      }
      QJsonArray locsArr;
      locsArr.append(locObj);
      resObj[QStringLiteral("locations")] = locsArr;
    }

    QJsonObject resProps;
    resProps[QStringLiteral("category")] = checkKindKey(f.category);
    resProps[QStringLiteral("failure")] = f.failure;
    if (f.rank >= 0) resProps[QStringLiteral("rank")] = f.rank;
    if (!f.involvedRanks.isEmpty()) {
      QJsonArray rArr;
      for (int r : f.involvedRanks) rArr.append(r);
      resProps[QStringLiteral("involvedRanks")] = rArr;
    }
    resObj[QStringLiteral("properties")] = resProps;
    resultsArr.append(resObj);
  }

  QJsonObject driverObj;
  driverObj[QStringLiteral("name")] = report.toolName;
  driverObj[QStringLiteral("version")] = report.toolVersion;
  driverObj[QStringLiteral("semanticVersion")] = report.toolVersion;
  driverObj[QStringLiteral("informationUri")] = QStringLiteral("https://github.com/bnorthern42/GridLock");
  driverObj[QStringLiteral("rules")] = rulesArr;

  QJsonObject toolObj;
  toolObj[QStringLiteral("driver")] = driverObj;

  const QDateTime startUtc = report.startedAtUtc.isValid()
                                 ? report.startedAtUtc.toUTC()
                                 : QDateTime::currentDateTimeUtc();
  const QDateTime endUtc = startUtc.addMSecs((std::max)(qint64(0), report.durationMs));
  QJsonObject invObj;
  invObj[QStringLiteral("executionSuccessful")] = report.launchSucceeded;
  invObj[QStringLiteral("exitCode")] = report.exitCode;
  invObj[QStringLiteral("startTimeUtc")] = startUtc.toString(Qt::ISODateWithMs);
  invObj[QStringLiteral("endTimeUtc")] = endUtc.toString(Qt::ISODateWithMs);
  QJsonArray invocationsArr;
  invocationsArr.append(invObj);

  QJsonObject runProps;
  runProps[QStringLiteral("target")] = report.targetPath;
  runProps[QStringLiteral("ranks")] = report.requestedRanks;
  runProps[QStringLiteral("timeoutSeconds")] = report.timeoutSeconds;
  runProps[QStringLiteral("durationMs")] = static_cast<qint64>(report.durationMs);
  runProps[QStringLiteral("timedOut")] = report.timedOut;
  runProps[QStringLiteral("status")] = report.summaryStatus;
  QJsonArray checksArr;
  for (const QString& c : report.enabledChecks) checksArr.append(c);
  runProps[QStringLiteral("checks")] = checksArr;
  if (!report.pipelinePath.isEmpty()) runProps[QStringLiteral("pipeline")] = report.pipelinePath;
  if (!report.pipelineEvents.isEmpty()) {
    QJsonArray pArr;
    for (const auto& ev : report.pipelineEvents) pArr.append(pipelineEventToJsonObject(ev));
    runProps[QStringLiteral("pipelineEvents")] = pArr;
  }

  QJsonObject runObj;
  runObj[QStringLiteral("tool")] = toolObj;
  runObj[QStringLiteral("invocations")] = invocationsArr;
  runObj[QStringLiteral("results")] = resultsArr;
  runObj[QStringLiteral("properties")] = runProps;

  QJsonArray runsArr;
  runsArr.append(runObj);
  root[QStringLiteral("runs")] = runsArr;
  return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

QByteArray BatchReportExporter::toJunitXml(const BatchReport& report) {
  QStringList caseNames;
  caseNames.append(QStringLiteral("execution"));
  if (!report.pipelinePath.isEmpty() || !report.pipelineEvents.isEmpty()) {
    caseNames.append(QStringLiteral("pipeline"));
  }
  for (const QString& chk : report.enabledChecks) {
    if (!caseNames.contains(chk)) caseNames.append(chk);
  }

  QHash<QString, QVector<BatchFinding>> findingsByCase;
  for (const auto& f : report.findings) {
    const QString key = checkKeyForFinding(f);
    if (!caseNames.contains(key)) caseNames.append(key);
    findingsByCase[key].append(f);
  }

  bool anyOtherFailure = false;
  for (const auto& f : report.findings) {
    if (f.failure) {
      anyOtherFailure = true;
      break;
    }
  }
  int failureCases = 0;
  int errorCases = 0;
  for (const QString& cName : std::as_const(caseNames)) {
    const auto list = findingsByCase.value(cName);
    bool hasFailure = false;
    bool hasError = false;
    for (const auto& f : list) {
      if (!f.failure) continue;
      if (f.category == BatchCheckKind::TargetCrash || f.category == BatchCheckKind::Timeout ||
          !report.launchSucceeded) {
        hasError = true;
      } else {
        hasFailure = true;
      }
    }
    if (cName == QLatin1String("execution") && !hasError && !hasFailure && !anyOtherFailure &&
        (report.timedOut || !report.launchSucceeded || !report.targetExitedCleanly) &&
        report.exitCode != 0) {
      hasError = true;
    }
    if (hasError) ++errorCases;
    else if (hasFailure) ++failureCases;
  }

  const QString totalTimeSec = QString::number(static_cast<double>(report.durationMs) / 1000.0, 'f', 3);
  const QString targetBase = QFileInfo(report.targetPath).fileName();
  const QString suiteName = targetBase.isEmpty()
                                ? QStringLiteral("GridLock.batch")
                                : QStringLiteral("GridLock.%1").arg(targetBase);

  QByteArray xmlOut;
  QXmlStreamWriter w(&xmlOut);
  w.setAutoFormatting(true);
  w.writeStartDocument();

  w.writeStartElement(QStringLiteral("testsuites"));
  w.writeAttribute(QStringLiteral("name"), QStringLiteral("GridLock Batch Verification"));
  w.writeAttribute(QStringLiteral("tests"), QString::number(caseNames.size()));
  w.writeAttribute(QStringLiteral("failures"), QString::number(failureCases));
  w.writeAttribute(QStringLiteral("errors"), QString::number(errorCases));
  w.writeAttribute(QStringLiteral("time"), totalTimeSec);

  w.writeStartElement(QStringLiteral("testsuite"));
  w.writeAttribute(QStringLiteral("name"), suiteName);
  w.writeAttribute(QStringLiteral("tests"), QString::number(caseNames.size()));
  w.writeAttribute(QStringLiteral("failures"), QString::number(failureCases));
  w.writeAttribute(QStringLiteral("errors"), QString::number(errorCases));
  w.writeAttribute(QStringLiteral("time"), totalTimeSec);
  const QDateTime startUtc = report.startedAtUtc.isValid()
                                 ? report.startedAtUtc.toUTC()
                                 : QDateTime::currentDateTimeUtc();
  w.writeAttribute(QStringLiteral("timestamp"), startUtc.toString(Qt::ISODate));

  w.writeStartElement(QStringLiteral("properties"));
  auto writeProp = [&w](const QString& k, const QString& v) {
    w.writeEmptyElement(QStringLiteral("property"));
    w.writeAttribute(QStringLiteral("name"), k);
    w.writeAttribute(QStringLiteral("value"), v);
  };
  writeProp(QStringLiteral("target"), report.targetPath);
  writeProp(QStringLiteral("ranks"), QString::number(report.requestedRanks));
  writeProp(QStringLiteral("timeout_seconds"), QString::number(report.timeoutSeconds));
  writeProp(QStringLiteral("checks"), report.enabledChecks.join(QLatin1Char(',')));
  if (!report.pipelinePath.isEmpty()) writeProp(QStringLiteral("pipeline"), report.pipelinePath);
  writeProp(QStringLiteral("exit_code"), QString::number(report.exitCode));
  w.writeEndElement();  // properties

  for (const QString& cName : std::as_const(caseNames)) {
    w.writeStartElement(QStringLiteral("testcase"));
    w.writeAttribute(QStringLiteral("classname"), suiteName);
    w.writeAttribute(QStringLiteral("name"), cName);
    w.writeAttribute(QStringLiteral("time"), totalTimeSec);

    const auto list = findingsByCase.value(cName);
    QVector<BatchFinding> failing;
    for (const auto& f : list) {
      if (f.failure) failing.append(f);
    }

    if (!failing.isEmpty()) {
      const BatchFinding& lead = failing.first();
      const bool isErr = lead.category == BatchCheckKind::TargetCrash ||
                         lead.category == BatchCheckKind::Timeout || !report.launchSucceeded;
      w.writeStartElement(isErr ? QStringLiteral("error") : QStringLiteral("failure"));
      w.writeAttribute(QStringLiteral("message"), lead.message);
      w.writeAttribute(QStringLiteral("type"), lead.ruleId.isEmpty() ? cName : lead.ruleId);
      QStringList blocks;
      blocks.reserve(failing.size());
      for (const auto& f : std::as_const(failing)) blocks.append(formatFindingLocationAndRanks(f));
      w.writeCharacters(blocks.join(QStringLiteral("\n\n")));
      w.writeEndElement();
    } else if (cName == QLatin1String("execution") && !anyOtherFailure && report.exitCode != 0 &&
               (report.timedOut || !report.launchSucceeded || !report.targetExitedCleanly)) {
      w.writeStartElement(QStringLiteral("error"));
      w.writeAttribute(QStringLiteral("message"),
                       report.timedOut ? QStringLiteral("Batch execution timed out")
                                       : QStringLiteral("Target execution failed"));
      w.writeAttribute(QStringLiteral("type"), QStringLiteral("GL-EXEC-ERR"));
      w.writeCharacters(QStringLiteral("Exit code: %1, status: %2").arg(report.exitCode).arg(report.summaryStatus));
      w.writeEndElement();
    } else if (report.checkStatuses.value(cName) == QLatin1String("skipped")) {
      w.writeEmptyElement(QStringLiteral("skipped"));
      w.writeAttribute(QStringLiteral("message"), QStringLiteral("Check skipped"));
    }

    w.writeEndElement();  // testcase
  }

  if (!report.stdoutText.isEmpty()) {
    w.writeTextElement(QStringLiteral("system-out"), sanitizeXml10Text(report.stdoutText));
  }
  if (!report.stderrText.isEmpty()) {
    w.writeTextElement(QStringLiteral("system-err"), sanitizeXml10Text(report.stderrText));
  }

  w.writeEndElement();  // testsuite
  w.writeEndElement();  // testsuites
  w.writeEndDocument();
  if (w.hasError()) {
    return {};
  }
  return xmlOut;
}

QByteArray BatchReportExporter::render(const BatchReport& report, BatchReportFormat format) {
  switch (format) {
    case BatchReportFormat::Json: return toJson(report);
    case BatchReportFormat::Sarif: return toSarif(report);
    case BatchReportFormat::Junit: return toJunitXml(report);
  }
  return toJson(report);
}

bool BatchReportExporter::writeToFileOrStdout(const BatchReport& report,
                                              BatchReportFormat format,
                                              const QString& outputPath,
                                              QString* outError) {
  const QByteArray payload = render(report, format);
  if (payload.isEmpty()) {
    if (outError) *outError = QStringLiteral("Failed to serialize batch report payload.");
    return false;
  }
  const QString trimmed = outputPath.trimmed();
  if (trimmed.isEmpty() || trimmed == QLatin1String("-")) {
    const size_t written = std::fwrite(payload.constData(), 1, static_cast<size_t>(payload.size()), stdout);
    const bool nlOk = payload.endsWith('\n') || (std::fputc('\n', stdout) != EOF);
    const bool flushOk = (std::fflush(stdout) == 0);
    if (written != static_cast<size_t>(payload.size()) || !nlOk || !flushOk || std::ferror(stdout) != 0) {
      if (outError) *outError = QStringLiteral("Failed to write or flush full batch report to stdout.");
      return false;
    }
    return true;
  }

  const QFileInfo fi(trimmed);
  const QString parentDir = fi.absolutePath();
  if (!parentDir.isEmpty() && !QDir().mkpath(parentDir)) {
    if (outError) *outError = QStringLiteral("Unable to create report output directory '%1'.").arg(parentDir);
    return false;
  }
  QSaveFile sf(fi.absoluteFilePath());
  if (!sf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (outError) *outError = QStringLiteral("Cannot open output file '%1': %2").arg(fi.absoluteFilePath(), sf.errorString());
    return false;
  }
  if (sf.write(payload) != payload.size() || !sf.commit()) {
    if (outError) *outError = QStringLiteral("Failed to write output file '%1': %2").arg(fi.absoluteFilePath(), sf.errorString());
    return false;
  }
  return true;
}

}  // namespace gridlock::cli
