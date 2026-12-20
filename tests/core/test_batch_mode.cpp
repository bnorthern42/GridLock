/**
 * @file test_batch_mode.cpp
 * @brief Unit and headless CLI integration tests for `gridlock --batch`, `BatchRunner`,
 *        and SARIF v2.1.0 / JUnit XML / JSON report generation.
 */

#include "cli/BatchReportExporter.hpp"
#include "cli/BatchRunner.hpp"
#include "core/execution_control/EventPointRegistry.hpp"
#include "core/execution_control/EventPointTypes.hpp"
#include "core/managers/ConfigManager.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QScopeGuard>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QXmlStreamReader>
#include <QtTest/QtTest>

#ifndef _WIN32
#include <unistd.h>
#endif

namespace {

using gridlock::cli::BatchCheckKind;
using gridlock::cli::BatchFinding;
using gridlock::cli::BatchPipelineEventSummary;
using gridlock::cli::BatchReport;
using gridlock::cli::BatchReportExporter;
using gridlock::cli::BatchReportFormat;
using gridlock::cli::BatchRunner;
using gridlock::cli::BatchSeverity;
using gridlock::core::execution::EventAction;
using gridlock::core::execution::EventPointRegistry;
using gridlock::core::execution::EventPointSpec;
using gridlock::core::execution::EventPointType;

BatchReport makeSampleReport() {
  BatchReport rep;
  rep.toolVersion = QStringLiteral("0.16.0");
  rep.targetPath = QStringLiteral("/workspace/build/solver");
  rep.targetArgs = {QStringLiteral("--steps"), QStringLiteral("100")};
  rep.requestedRanks = 4;
  rep.timeoutSeconds = 15;
  rep.enabledChecks = {QStringLiteral("deadlock"), QStringLiteral("mpi"),
                       QStringLiteral("openmp"), QStringLiteral("fp"), QStringLiteral("leaks")};
  rep.pipelinePath = QStringLiteral("/workspace/eventpoints.toml");
  rep.startedAtUtc = QDateTime::fromString(QStringLiteral("2026-12-14T12:00:00.000Z"), Qt::ISODateWithMs);
  rep.durationMs = 412;
  rep.launchSucceeded = true;
  rep.timedOut = false;
  rep.targetExitedCleanly = false;
  rep.exitCode = 1;
  rep.summaryStatus = QStringLiteral("failed");
  rep.stdoutText = QStringLiteral("rank 0 ready\n");
  rep.stderrText = QStringLiteral("collective divergence warning\n");

  BatchFinding dlk;
  dlk.ruleId = QStringLiteral("GL-DLK-001");
  dlk.ruleName = QStringLiteral("MpiWaitCycleDeadlock");
  dlk.category = BatchCheckKind::Deadlock;
  dlk.severity = BatchSeverity::Critical;
  dlk.message = QStringLiteral("MPI point-to-point wait cycle detected");
  dlk.detail = QStringLiteral("R0 -> R1 -> R0 in MPI_Recv");
  dlk.file = QStringLiteral("/workspace/src/solver.cpp");
  dlk.line = 88;
  dlk.function = QStringLiteral("exchange_halos");
  dlk.rank = 0;
  dlk.involvedRanks = {0, 1};
  dlk.failure = true;
  rep.findings.append(dlk);

  BatchFinding fp;
  fp.ruleId = QStringLiteral("GL-FP-001");
  fp.ruleName = QStringLiteral("FloatingPointExceptionSigfpe");
  fp.category = BatchCheckKind::FloatingPoint;
  fp.severity = BatchSeverity::Error;
  fp.message = QStringLiteral("Rank 2 raised SIGFPE");
  fp.file = QStringLiteral("/workspace/src/solver.cpp");
  fp.line = 124;
  fp.function = QStringLiteral("normalize");
  fp.rank = 2;
  fp.involvedRanks = {2};
  fp.failure = true;
  rep.findings.append(fp);

  BatchPipelineEventSummary pev;
  pev.displayCode = QStringLiteral("TP-1");
  pev.type = QStringLiteral("tracepoint");
  pev.target = QStringLiteral("solver.cpp:42");
  pev.hitCount = 4;
  pev.triggeredRanks = {0, 1, 2, 3};
  pev.executedActions = {QStringLiteral("log"), QStringLiteral("capture_stack")};
  pev.logs = {QStringLiteral("step=0")};
  rep.pipelineEvents.append(pev);

  rep.checkStatuses.insert(QStringLiteral("deadlock"), QStringLiteral("failed"));
  rep.checkStatuses.insert(QStringLiteral("mpi"), QStringLiteral("passed"));
  rep.checkStatuses.insert(QStringLiteral("openmp"), QStringLiteral("passed"));
  rep.checkStatuses.insert(QStringLiteral("fp"), QStringLiteral("failed"));
  rep.checkStatuses.insert(QStringLiteral("leaks"), QStringLiteral("passed"));
  rep.checkStatuses.insert(QStringLiteral("pipeline"), QStringLiteral("passed"));
  return rep;
}

bool compileCpp(const QString& compiler, const QString& src, const QString& outBin, const QStringList& extraFlags = {}) {
  QProcess cc;
  QStringList args = {QStringLiteral("-g"), QStringLiteral("-O0")};
  args.append(extraFlags);
  args << src << QStringLiteral("-o") << outBin;
  cc.start(compiler, args);
  return cc.waitForFinished(15000) && cc.exitStatus() == QProcess::NormalExit && cc.exitCode() == 0 &&
         QFileInfo(outBin).isExecutable();
}

int runGridlockBatchCli(const QStringList& args, QByteArray* stdOut = nullptr, QByteArray* stdErr = nullptr) {
  QProcess proc;
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
  env.insert(QStringLiteral("OMPI_ALLOW_RUN_AS_ROOT"), QStringLiteral("1"));
  env.insert(QStringLiteral("OMPI_ALLOW_RUN_AS_ROOT_CONFIRM"), QStringLiteral("1"));
  proc.setProcessEnvironment(env);
  proc.start(QStringLiteral(GRIDLOCK_BIN_PATH), args);
  if (!proc.waitForFinished(25000)) {
    proc.kill();
    proc.waitForFinished(500);
    return -1;
  }
  if (stdOut) *stdOut = proc.readAllStandardOutput();
  if (stdErr) *stdErr = proc.readAllStandardError();
  return proc.exitCode();
}

}  // namespace

class TestBatchMode : public QObject {
  Q_OBJECT

 private slots:
  void testSarifJunitAndJsonSchemaSerialization() {
    const BatchReport rep = makeSampleReport();

    // 1. SARIF v2.1.0 schema verification
    const QByteArray sarifBytes = BatchReportExporter::toSarif(rep);
    QJsonParseError sarifErr{};
    const QJsonDocument sarifDoc = QJsonDocument::fromJson(sarifBytes, &sarifErr);
    QVERIFY2(sarifErr.error == QJsonParseError::NoError && sarifDoc.isObject(),
             qPrintable(sarifErr.errorString()));
    const QJsonObject sarifObj = sarifDoc.object();
    QCOMPARE(sarifObj.value(QStringLiteral("version")).toString(), QStringLiteral("2.1.0"));
    QVERIFY(sarifObj.value(QStringLiteral("$schema")).toString().contains(QStringLiteral("sarif-schema-2.1.0.json")));
    const QJsonArray runs = sarifObj.value(QStringLiteral("runs")).toArray();
    QCOMPARE(runs.size(), 1);
    const QJsonObject run0 = runs.at(0).toObject();
    const QJsonObject driver = run0.value(QStringLiteral("tool")).toObject().value(QStringLiteral("driver")).toObject();
    QCOMPARE(driver.value(QStringLiteral("name")).toString(), QStringLiteral("GridLock"));
    QCOMPARE(driver.value(QStringLiteral("rules")).toArray().size(), 2);
    const QJsonArray results = run0.value(QStringLiteral("results")).toArray();
    QCOMPARE(results.size(), 2);
    QCOMPARE(results.at(0).toObject().value(QStringLiteral("ruleId")).toString(), QStringLiteral("GL-DLK-001"));
    QCOMPARE(results.at(0).toObject().value(QStringLiteral("level")).toString(), QStringLiteral("error"));
    const QJsonObject loc0 = results.at(0).toObject().value(QStringLiteral("locations")).toArray().at(0).toObject();
    QCOMPARE(loc0.value(QStringLiteral("physicalLocation")).toObject()
                 .value(QStringLiteral("artifactLocation")).toObject()
                 .value(QStringLiteral("uri")).toString(),
             QStringLiteral("/workspace/src/solver.cpp"));
    QCOMPARE(loc0.value(QStringLiteral("physicalLocation")).toObject()
                 .value(QStringLiteral("region")).toObject()
                 .value(QStringLiteral("startLine")).toInt(),
             88);
    QCOMPARE(run0.value(QStringLiteral("invocations")).toArray().at(0).toObject()
                 .value(QStringLiteral("exitCode")).toInt(),
             1);

    // 2. JUnit XML schema verification
    const QByteArray junitBytes = BatchReportExporter::toJunitXml(rep);
    QXmlStreamReader xml(junitBytes);
    bool sawTestsuites = false;
    bool sawTestsuite = false;
    int testcaseCount = 0;
    int failureCount = 0;
    while (!xml.atEnd()) {
      xml.readNext();
      if (xml.isStartElement()) {
        if (xml.name() == QLatin1String("testsuites")) {
          sawTestsuites = true;
          QCOMPARE(xml.attributes().value(QStringLiteral("failures")).toString(), QStringLiteral("2"));
          QCOMPARE(xml.attributes().value(QStringLiteral("errors")).toString(), QStringLiteral("0"));
        } else if (xml.name() == QLatin1String("testsuite")) {
          sawTestsuite = true;
          QCOMPARE(xml.attributes().value(QStringLiteral("name")).toString(), QStringLiteral("GridLock.solver"));
        } else if (xml.name() == QLatin1String("testcase")) {
          ++testcaseCount;
        } else if (xml.name() == QLatin1String("failure")) {
          ++failureCount;
        }
      }
    }
    QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
    QVERIFY(sawTestsuites && sawTestsuite);
    QCOMPARE(testcaseCount, 7);
    QCOMPARE(failureCount, 2);

    // 3. JSON schema verification
    const QByteArray jsonBytes = BatchReportExporter::toJson(rep);
    QJsonParseError jsonErr{};
    const QJsonDocument jsonDoc = QJsonDocument::fromJson(jsonBytes, &jsonErr);
    QVERIFY2(jsonErr.error == QJsonParseError::NoError && jsonDoc.isObject(),
             qPrintable(jsonErr.errorString()));
    const QJsonObject jObj = jsonDoc.object();
    QCOMPARE(jObj.value(QStringLiteral("schema_version")).toString(), QStringLiteral("1.0"));
    QCOMPARE(jObj.value(QStringLiteral("exit_code")).toInt(), 1);
    QCOMPARE(jObj.value(QStringLiteral("status")).toString(), QStringLiteral("failed"));
    QCOMPARE(jObj.value(QStringLiteral("findings")).toArray().size(), 2);
    QCOMPARE(jObj.value(QStringLiteral("pipeline_events")).toArray().size(), 1);
  }

  void testSanitizerOutputInspectionAndExitCodeRules() {
    BatchReport rep;
    rep.launchSucceeded = true;
    rep.targetExitedCleanly = true;
    const QSet<QString> checks = {QStringLiteral("leaks"), QStringLiteral("fp")};
    BatchRunner::inspectOutputChunk(
        QStringLiteral("==123==ERROR: LeakSanitizer: detected memory leaks\nDirect leak of 64 byte(s)\n"),
        true, checks, &rep);
    QCOMPARE(rep.findings.size(), 1);
    QCOMPARE(rep.findings.first().ruleId, QStringLiteral("GL-MEM-001"));
    QCOMPARE(BatchRunner::computeExitCode(rep), 1);

    BatchReport timeoutRep;
    timeoutRep.launchSucceeded = true;
    timeoutRep.timedOut = true;
    QCOMPARE(BatchRunner::computeExitCode(timeoutRep), 2);

    BatchReport cleanRep;
    cleanRep.launchSucceeded = true;
    cleanRep.targetExitedCleanly = true;
    QCOMPARE(BatchRunner::computeExitCode(cleanRep), 0);
  }

  void testCliBatchCleanPipelineSarifAndFailureModes() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString cfgDir = tmpDir.filePath(QStringLiteral("cfg"));

    // 1. Clean binary + EventPoint TOML pipeline -> exit 0 + valid SARIF
    const QString cleanSrc = tmpDir.filePath(QStringLiteral("clean_pipe.cpp"));
    const QString cleanBin = tmpDir.filePath(QStringLiteral("clean_pipe"));
    {
      QFile f(cleanSrc);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write("#include <iostream>\n"
              "int compute(int x) {\n"
              "  int y = x * 2;\n"
              "  return y;\n"
              "}\n"
              "int main(int argc, char** argv) {\n"
              "  std::cout << \"val=\" << compute(argc) << \"\\n\";\n"
              "  return 0;\n"
              "}\n");
    }
    QVERIFY(compileCpp(QStringLiteral("g++"), cleanSrc, cleanBin));

    EventPointRegistry reg;
    EventPointSpec tp;
    tp.type = EventPointType::Tracepoint;
    tp.file = cleanSrc;
    tp.line = 3;
    tp.target = QStringLiteral("%1:3").arg(cleanSrc);
    tp.actions = {EventAction::logMessage(QStringLiteral("rank={rank} hit compute")),
                  EventAction::captureStack()};
    reg.addEventPoint(tp);
    const QString pipelinePath = tmpDir.filePath(QStringLiteral("eventpoints.toml"));
    {
      QFile pf(pipelinePath);
      QVERIFY(pf.open(QIODevice::WriteOnly | QIODevice::Text));
      pf.write(reg.exportToToml(QStringLiteral("BatchPipeline")).toUtf8());
    }

    const QString sarifOut = tmpDir.filePath(QStringLiteral("clean.sarif"));
    const int cleanRc = runGridlockBatchCli(
        {QStringLiteral("--config-dir"), cfgDir, QStringLiteral("--batch"),
         QStringLiteral("--target"), cleanBin, QStringLiteral("--args"), QStringLiteral("a b"),
         QStringLiteral("--ranks"), QStringLiteral("1"), QStringLiteral("--timeout"), QStringLiteral("10"),
         QStringLiteral("--pipeline"), pipelinePath, QStringLiteral("--checks"), QStringLiteral("deadlock,fp,leaks"),
         QStringLiteral("--format"), QStringLiteral("sarif"), QStringLiteral("--output"), sarifOut});
    QCOMPARE(cleanRc, 0);
    {
      QFile sf(sarifOut);
      QVERIFY(sf.open(QIODevice::ReadOnly));
      const QJsonDocument doc = QJsonDocument::fromJson(sf.readAll());
      QVERIFY(doc.isObject());
      const QJsonObject run0 = doc.object().value(QStringLiteral("runs")).toArray().at(0).toObject();
      QVERIFY(run0.value(QStringLiteral("results")).toArray().isEmpty());
      const QJsonArray pev = run0.value(QStringLiteral("properties")).toObject()
                                 .value(QStringLiteral("pipelineEvents")).toArray();
      QCOMPARE(pev.size(), 1);
      QVERIFY(pev.at(0).toObject().value(QStringLiteral("hit_count")).toInteger() >= 1);
    }

    // 2. Hang binary -> non-zero exit code (2) + JSON GL-TIMEOUT-001
    const QString hangSrc = tmpDir.filePath(QStringLiteral("hang.cpp"));
    const QString hangBin = tmpDir.filePath(QStringLiteral("hang"));
    {
      QFile f(hangSrc);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write("#include <unistd.h>\nint main() { while (true) usleep(10000); return 0; }\n");
    }
    QVERIFY(compileCpp(QStringLiteral("g++"), hangSrc, hangBin));

    QByteArray hangStdout;
    const int hangRc = runGridlockBatchCli(
        {QStringLiteral("--config-dir"), cfgDir, QStringLiteral("--batch"),
         QStringLiteral("--target"), hangBin, QStringLiteral("--ranks"), QStringLiteral("1"),
         QStringLiteral("--timeout"), QStringLiteral("1"), QStringLiteral("--checks"), QStringLiteral("deadlock"),
         QStringLiteral("--format"), QStringLiteral("json")},
        &hangStdout);
    QVERIFY(hangRc != 0);
    {
      const QJsonDocument doc = QJsonDocument::fromJson(hangStdout);
      QVERIFY(doc.isObject());
      QCOMPARE(doc.object().value(QStringLiteral("timed_out")).toBool(), true);
      QVERIFY(!doc.object().value(QStringLiteral("findings")).toArray().isEmpty());
    }

    // 3. SIGFPE binary -> non-zero exit code + JUnit XML GL-FP-001 failure
    const QString fpeSrc = tmpDir.filePath(QStringLiteral("fpe.cpp"));
    const QString fpeBin = tmpDir.filePath(QStringLiteral("fpe"));
    {
      QFile f(fpeSrc);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write("#include <csignal>\n"
              "#include <fenv.h>\n"
              "int main() {\n"
              "  const bool trapped = (feenableexcept(FE_DIVBYZERO) != -1);\n"
              "  volatile double a = 1.0, b = 0.0;\n"
              "  volatile double c = a / b;\n"
              "  if (!trapped || fetestexcept(FE_DIVBYZERO)) std::raise(SIGFPE);\n"
              "  return (c > 0.0) ? 0 : 1;\n"
              "}\n");
    }
    QVERIFY(compileCpp(QStringLiteral("g++"), fpeSrc, fpeBin, {QStringLiteral("-lm")}));

    const QString junitOut = tmpDir.filePath(QStringLiteral("fpe.xml"));
    const int fpeRc = runGridlockBatchCli(
        {QStringLiteral("--config-dir"), cfgDir, QStringLiteral("--batch"),
         QStringLiteral("--target"), fpeBin, QStringLiteral("--ranks"), QStringLiteral("1"),
         QStringLiteral("--timeout"), QStringLiteral("10"), QStringLiteral("--checks"), QStringLiteral("fp"),
         QStringLiteral("--format"), QStringLiteral("junit"), QStringLiteral("--output"), junitOut});
    QVERIFY(fpeRc != 0);
    {
      QFile jf(junitOut);
      QVERIFY(jf.open(QIODevice::ReadOnly));
      QXmlStreamReader xml(jf.readAll());
      bool sawFpFailure = false;
      while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement() && xml.name() == QLatin1String("failure") &&
            xml.attributes().value(QStringLiteral("type")) == QLatin1String("GL-FP-001")) {
          sawFpFailure = true;
        }
      }
      QVERIFY(!xml.hasError());
      QVERIFY(sawFpFailure);
    }

    // 4. Optional 2-rank MPI collective mismatch if mpicxx is available
    const QString mpicxx = QStandardPaths::findExecutable(QStringLiteral("mpicxx"));
    if (!mpicxx.isEmpty()) {
      const QString mpiSrc = tmpDir.filePath(QStringLiteral("mpi_mismatch.cpp"));
      const QString mpiBin = tmpDir.filePath(QStringLiteral("mpi_mismatch"));
      {
        QFile f(mpiSrc);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write("#include <mpi.h>\n"
                "int main(int argc, char** argv) {\n"
                "  MPI_Init(&argc, &argv);\n"
                "  int r = 0;\n"
                "  MPI_Comm_rank(MPI_COMM_WORLD, &r);\n"
                "  int v = r + 1, out = 0;\n"
                "  if (r == 0) MPI_Barrier(MPI_COMM_WORLD);\n"
                "  else MPI_Allreduce(&v, &out, 1, MPI_INT, MPI_SUM, MPI_COMM_WORLD);\n"
                "  MPI_Finalize();\n"
                "  return 0;\n"
                "}\n");
      }
      if (compileCpp(mpicxx, mpiSrc, mpiBin)) {
        const QString mpiJson = tmpDir.filePath(QStringLiteral("mpi.json"));
        const int mpiRc = runGridlockBatchCli(
            {QStringLiteral("--config-dir"), cfgDir, QStringLiteral("--batch"),
             QStringLiteral("--target"), mpiBin, QStringLiteral("--ranks"), QStringLiteral("2"),
             QStringLiteral("--timeout"), QStringLiteral("5"), QStringLiteral("--checks"), QStringLiteral("deadlock,mpi"),
             QStringLiteral("--format"), QStringLiteral("json"), QStringLiteral("--output"), mpiJson});
        QVERIFY(mpiRc != 0);
        QFile mf(mpiJson);
        QVERIFY(mf.open(QIODevice::ReadOnly));
        const QJsonDocument doc = QJsonDocument::fromJson(mf.readAll());
        QVERIFY(doc.isObject());
        const QJsonObject rootObj = doc.object();
        const QJsonObject statuses = rootObj.value(QStringLiteral("check_statuses")).toObject();
        const QString mpiStatus = statuses.value(QStringLiteral("mpi")).toString();
        const QString deadlockStatus = statuses.value(QStringLiteral("deadlock")).toString();
        const QJsonArray findings = rootObj.value(QStringLiteral("findings")).toArray();
        bool containerPtraceBlocked = false;
        if (rootObj.value(QStringLiteral("status")).toString() == QStringLiteral("failed") &&
            rootObj.value(QStringLiteral("exit_code")).toInt() != 0 && !findings.isEmpty()) {
          for (const auto& fv : findings) {
            const QJsonObject fo = fv.toObject();
            if (fo.value(QStringLiteral("rule_id")).toString() == QStringLiteral("GL-CRASH-001") &&
                fo.value(QStringLiteral("message")).toString().contains(
                    QStringLiteral("MPI launcher/GDB process terminated unexpectedly"))) {
              containerPtraceBlocked = true;
              break;
            }
          }
        }
        QVERIFY2(mpiStatus == QStringLiteral("failed") ||
                     deadlockStatus == QStringLiteral("failed") ||
                     containerPtraceBlocked,
                 qPrintable(QStringLiteral("Expected mpi/deadlock failure or container ptrace fallback; report:\n") +
                            QString::fromUtf8(doc.toJson(QJsonDocument::Compact))));
      }
    }
  }

  void testEmptyReportAndSpecialCharEscapingInJsonSarifAndJunitXml() {
    // 1. Format parser edge cases.
    QCOMPARE(BatchReportExporter::parseFormat(u"json"), BatchReportFormat::Json);
    QCOMPARE(BatchReportExporter::parseFormat(u"SARIF"), BatchReportFormat::Sarif);
    QCOMPARE(BatchReportExporter::parseFormat(u"junit-xml"), BatchReportFormat::Junit);
    QVERIFY(!BatchReportExporter::parseFormat(u"yaml").has_value());

    // 2. Empty default BatchReport produces valid parseable JSON, SARIF v2.1.0, and JUnit XML.
    BatchReport emptyRep;
    {
      QJsonParseError err{};
      const QJsonDocument jDoc = QJsonDocument::fromJson(BatchReportExporter::toJson(emptyRep), &err);
      QVERIFY2(err.error == QJsonParseError::NoError && jDoc.isObject(), qPrintable(err.errorString()));
      QVERIFY(jDoc.object().value(QStringLiteral("findings")).toArray().isEmpty());

      const QJsonDocument sDoc = QJsonDocument::fromJson(BatchReportExporter::toSarif(emptyRep), &err);
      QVERIFY2(err.error == QJsonParseError::NoError && sDoc.isObject(), qPrintable(err.errorString()));
      QCOMPARE(sDoc.object().value(QStringLiteral("version")).toString(), QStringLiteral("2.1.0"));
      QVERIFY(sDoc.object().value(QStringLiteral("runs")).toArray().at(0).toObject()
                  .value(QStringLiteral("results")).toArray().isEmpty());

      QXmlStreamReader xr(BatchReportExporter::toJunitXml(emptyRep));
      while (!xr.atEnd()) xr.readNext();
      QVERIFY2(!xr.hasError(), qPrintable(xr.errorString()));
    }

    // 3. Special characters (quotes, backslashes, XML/HTML tags, ampersands, newlines, XML-illegal ctrl chars).
    BatchReport escRep;
    escRep.toolVersion = QStringLiteral("0.17.5");
    escRep.targetPath = QStringLiteral("/tmp/dir \"quoted\"/<bin>&test\\app");
    escRep.targetArgs = {QStringLiteral("--msg=\"a&b<c>\"")};
    escRep.enabledChecks = {QStringLiteral("deadlock")};
    escRep.exitCode = 1;
    escRep.summaryStatus = QStringLiteral("failed");
    escRep.stdoutText = QStringLiteral("line1 <script>alert(\"x&y\")</script>\x01\x07\nline2\\path");
    escRep.stderrText = QStringLiteral("err: ]]> & <tag attr=\"v\">\x02");

    BatchFinding f;
    f.ruleId = QStringLiteral("GL-ESC-001");
    f.ruleName = QStringLiteral("EscapeTest");
    f.category = BatchCheckKind::Deadlock;
    f.severity = BatchSeverity::Error;
    f.message = QStringLiteral("Crash in <foo>&\"bar\"\\baz");
    f.detail = QStringLiteral("Detail line 1\n\"quoted\" & <script>alert(1)</script>");
    f.file = QStringLiteral("/src/a&b/\"file\".cpp");
    f.line = 17;
    f.function = QStringLiteral("ns::fn<int, double>(const char*)");
    f.rank = 0;
    f.involvedRanks = {0};
    f.failure = true;
    escRep.findings.append(f);

    QJsonParseError jsonErr{};
    const QJsonDocument jDoc = QJsonDocument::fromJson(BatchReportExporter::toJson(escRep), &jsonErr);
    QVERIFY2(jsonErr.error == QJsonParseError::NoError, qPrintable(jsonErr.errorString()));
    QCOMPARE(jDoc.object().value(QStringLiteral("findings")).toArray().at(0).toObject()
                 .value(QStringLiteral("message")).toString(),
             f.message);

    QJsonParseError sarifErr{};
    const QJsonDocument sDoc = QJsonDocument::fromJson(BatchReportExporter::toSarif(escRep), &sarifErr);
    QVERIFY2(sarifErr.error == QJsonParseError::NoError, qPrintable(sarifErr.errorString()));
    const QJsonObject res0 = sDoc.object().value(QStringLiteral("runs")).toArray().at(0).toObject()
                                 .value(QStringLiteral("results")).toArray().at(0).toObject();
    QVERIFY(res0.value(QStringLiteral("message")).toObject().value(QStringLiteral("text")).toString()
                .contains(QStringLiteral("<script>alert(1)</script>")));

    const QByteArray junitBytes = BatchReportExporter::toJunitXml(escRep);
    QVERIFY(!junitBytes.contains('\x01'));
    QVERIFY(!junitBytes.contains('\x07'));
    QVERIFY(!junitBytes.contains('\x02'));
    QVERIFY(junitBytes.contains("&lt;script&gt;"));
    QXmlStreamReader xml(junitBytes);
    bool sawFailureText = false;
    while (!xml.atEnd()) {
      xml.readNext();
      if (xml.isStartElement() && xml.name() == QLatin1String("failure")) {
        QCOMPARE(xml.attributes().value(QStringLiteral("message")).toString(), f.message);
        sawFailureText = xml.readElementText().contains(QStringLiteral("<script>alert(1)</script>"));
      }
    }
    QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
    QVERIFY(sawFailureText);

    // 4. Unwritable output path returns false with diagnostic error (non-root only).
#ifndef _WIN32
    if (::geteuid() != 0) {
      QTemporaryDir roDir;
      QVERIFY(roDir.isValid());
      QVERIFY(QFile::setPermissions(roDir.path(), QFileDevice::ReadOwner | QFileDevice::ExeOwner));
      const auto restoreDir = qScopeGuard([&]() {
        QFile::setPermissions(roDir.path(), QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
      });
      QString writeErr;
      QVERIFY(!BatchReportExporter::writeToFileOrStdout(
          escRep, BatchReportFormat::Json, roDir.filePath(QStringLiteral("out.json")), &writeErr));
      QVERIFY(!writeErr.isEmpty());
    }
#endif
  }

  void testBatchRunnerNonZeroExitSimulatedGdbCrashAndCancelCleanup() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString cfgDir = tmpDir.filePath(QStringLiteral("cfg"));
    QVERIFY(QDir().mkpath(cfgDir));

    // 1. Validation error paths in BatchRunner::run (invalid check, invalid rank count, missing binary).
    {
      BatchRunner runner;
      gridlock::cli::BatchRunConfig cfg;
      cfg.checks = {QStringLiteral("not_a_real_check")};
      const BatchReport r1 = runner.run(cfg);
      QVERIFY(!r1.launchSucceeded);
      QCOMPARE(r1.exitCode, 1);
      QCOMPARE(r1.findings.first().ruleId, QStringLiteral("GL-CFG-001"));

      cfg.checks = {QStringLiteral("deadlock")};
      cfg.ranks = 0;
      const BatchReport r2 = runner.run(cfg);
      QVERIFY(!r2.launchSucceeded);
      QCOMPARE(r2.findings.first().ruleId, QStringLiteral("GL-CFG-002"));

      cfg.ranks = 1;
      cfg.targetPath = tmpDir.filePath(QStringLiteral("nonexistent_bin"));
      const BatchReport r3 = runner.run(cfg);
      QVERIFY(!r3.launchSucceeded);
      QCOMPARE(r3.findings.first().ruleId, QStringLiteral("GL-CFG-003"));
    }

    // 2. Non-zero target exit code (exit 42) fails batch verification cleanly.
    const QString failSrc = tmpDir.filePath(QStringLiteral("nonzero_exit.cpp"));
    const QString failBin = tmpDir.filePath(QStringLiteral("nonzero_exit"));
    {
      QFile f(failSrc);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write("int main() { return 42; }\n");
    }
    QVERIFY(compileCpp(QStringLiteral("g++"), failSrc, failBin));

    QByteArray nzOut;
    const int nzRc = runGridlockBatchCli(
        {QStringLiteral("--config-dir"), cfgDir, QStringLiteral("--batch"),
         QStringLiteral("--target"), failBin, QStringLiteral("--ranks"), QStringLiteral("1"),
         QStringLiteral("--timeout"), QStringLiteral("10"), QStringLiteral("--checks"), QStringLiteral("deadlock"),
         QStringLiteral("--format"), QStringLiteral("json")},
        &nzOut);
    QVERIFY(nzRc != 0);
    {
      QJsonParseError err{};
      const QJsonDocument doc = QJsonDocument::fromJson(nzOut, &err);
      QVERIFY2(err.error == QJsonParseError::NoError && doc.isObject(), qPrintable(err.errorString()));
      QVERIFY(doc.object().value(QStringLiteral("exit_code")).toInt() != 0);
      QCOMPARE(doc.object().value(QStringLiteral("status")).toString(), QStringLiteral("failed"));
    }

    // 3. Simulated GDB crash mid-batch via crashing fake-gdb shim configured in isolated GRIDLOCK_TEST_CONFIG_DIR.
    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    const bool hadPrevCfg = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const auto prevDbgSettings = gridlock::core::ConfigManager::instance().debuggerSettings();
    const auto restoreCfg = qScopeGuard([&]() {
      gridlock::core::ConfigManager::instance().saveDebuggerSettings(prevDbgSettings);
      if (hadPrevCfg) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
      else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      gridlock::core::ConfigManager::s_configDirOverride().clear();
    });
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.toUtf8());
    gridlock::core::ConfigManager::s_configDirOverride().clear();

    const QString crashGdb = tmpDir.filePath(QStringLiteral("fake_crash_gdb.sh"));
    {
      QFile f(crashGdb);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate));
      f.write("#!/bin/sh\n"
              "echo '=thread-group-added,id=\"i1\"'\n"
              "echo '(gdb)'\n"
              "sleep 0.05\n"
              "kill -SEGV $$\n");
      f.close();
      QVERIFY(QFile::setPermissions(crashGdb, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    }
    auto dbg = gridlock::core::ConfigManager::instance().debuggerSettings();
    dbg.gdbPath = crashGdb;
    gridlock::core::ConfigManager::instance().saveDebuggerSettings(dbg);

    {
      BatchRunner runner;
      gridlock::cli::BatchRunConfig cfg;
      cfg.targetPath = failBin;
      cfg.ranks = 1;
      cfg.timeoutSeconds = 5;
      cfg.checks = {QStringLiteral("deadlock")};
      QElapsedTimer timer;
      timer.start();
      const BatchReport crashRep = runner.run(cfg);
      QVERIFY2(timer.elapsed() < 4500, qPrintable(QStringLiteral("GDB crash took %1ms").arg(timer.elapsed())));
      QVERIFY(crashRep.exitCode != 0);
      QVERIFY(!crashRep.findings.isEmpty());
    }

    // 4. Mid-run cancellation (requestCancel) aborts cleanly without waiting for full timeout.
    const QString hangGdb = tmpDir.filePath(QStringLiteral("fake_hang_gdb.sh"));
    {
      QFile f(hangGdb);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate));
      f.write("#!/bin/sh\n"
              "echo '(gdb)'\n"
              "exec sleep 15\n");
      f.close();
      QVERIFY(QFile::setPermissions(hangGdb, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    }
    dbg.gdbPath = hangGdb;
    gridlock::core::ConfigManager::instance().saveDebuggerSettings(dbg);

    {
      BatchRunner runner;
      gridlock::cli::BatchRunConfig cfg;
      cfg.targetPath = failBin;
      cfg.ranks = 1;
      cfg.timeoutSeconds = 10;
      cfg.checks = {QStringLiteral("deadlock")};
      QTimer::singleShot(250, &runner, &BatchRunner::requestCancel);
      QElapsedTimer timer;
      timer.start();
      const BatchReport cancelRep = runner.run(cfg);
      QVERIFY2(timer.elapsed() < 4000, qPrintable(QStringLiteral("Cancel took %1ms").arg(timer.elapsed())));
      QVERIFY(cancelRep.exitCode != 0);
    }
  }
};

QTEST_MAIN(TestBatchMode)
#include "test_batch_mode.moc"
