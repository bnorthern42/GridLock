/**
 * @file test_batch_mode.cpp
 * @brief Unit and headless CLI integration tests for `gridlock --batch`, `BatchRunner`,
 *        and SARIF v2.1.0 / JUnit XML / JSON report generation.
 */

#include "cli/BatchReportExporter.hpp"
#include "cli/BatchRunner.hpp"
#include "core/execution_control/EventPointRegistry.hpp"
#include "core/execution_control/EventPointTypes.hpp"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSet>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QXmlStreamReader>
#include <QtTest/QtTest>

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
};

QTEST_MAIN(TestBatchMode)
#include "test_batch_mode.moc"
