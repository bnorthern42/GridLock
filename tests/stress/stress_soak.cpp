/**
 * @file stress_soak.cpp
 * @brief Headless randomized multi-rank stress-soak chaos driver for GridLock.
 *
 * Exercises concurrent and interleaved lifecycles across GdbRankCoordinator,
 * DapCoordinator, ClangdLspClient, DeadlockAnalyzer, VariableTreeModel,
 * ArrayPlotDialog, SearchEverywhereEngine, ProcessScanner, LocalSlurmBackend,
 * and MainWindow under ASan/UBSan and TSan.
 */

#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <random>
#include <unistd.h>
#include <vector>

#include <QApplication>
#include <QByteArray>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFuture>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextStream>
#include <QtConcurrent/QtConcurrentRun>

#include "core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "core/hpc/dap/DapCoordinator.hpp"
#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/hpc/system/LocalSlurmBackend.hpp"
#include "core/hpc/system/ProcessScanner.hpp"
#include "core/lsp/ClangdLspClient.hpp"
#include "core/models/VariableTreeModel.hpp"
#include "core/utils/SearchEverywhereEngine.hpp"
#include "ui/dialogs/plotter/ArrayPlotDialog.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/widgets/mpi/DifferentialGrid.hpp"

namespace {

#if defined(__SANITIZE_THREAD__)
constexpr bool kRunningUnderTsan = true;
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
constexpr bool kRunningUnderTsan = true;
#else
constexpr bool kRunningUnderTsan = false;
#endif
#else
constexpr bool kRunningUnderTsan = false;
#endif

qint64 readVmHwmKiB() {
  QFile statusFile(QStringLiteral("/proc/self/status"));
  if (!statusFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
    return 0;
  }
  const QByteArray contents = statusFile.readAll();
  for (const QByteArray& line : contents.split('\n')) {
    if (line.startsWith("VmHWM:")) {
      const QList<QByteArray> parts = line.simplified().split(' ');
      if (parts.size() >= 2) {
        return parts[1].toLongLong();
      }
    }
  }
  return 0;
}

void pumpEventsForMs(int durationMs) {
  QElapsedTimer timer;
  timer.start();
  while (timer.elapsed() < durationMs) {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    usleep(2000);
  }
}

QByteArray encodeDapFrame(const QJsonObject& obj) {
  const QByteArray body = QJsonDocument(obj).toJson(QJsonDocument::Compact);
  return QByteArray("Content-Length: ") + QByteArray::number(body.size()) + "\r\n\r\n" + body;
}

void runHighRankProtocolAndUiBurst(std::mt19937_64& rng,
                                   int rankCount,
                                   const QString& sampleSourceFile,
                                   gridlock::ui::MainWindow* mainWin) {
  std::uniform_int_distribution<int> rankDist(0, std::max(0, rankCount - 1));
  std::uniform_int_distribution<int> actionDist(0, 9);
  std::uniform_int_distribution<int> lineDist(25, 115);

  auto coordinator = std::make_unique<gridlock::GdbRankCoordinator>();
  coordinator->initializeMockSession(rankCount, true);

  gridlock::core::DeadlockAnalyzer deadlockAnalyzer(coordinator.get());
  gridlock::VariableTreeModel varModel(coordinator.get());
  gridlock::ui::ArrayPlotDialog plotDialog(coordinator.get());
  plotDialog.setDimensions(8, 8);
  plotDialog.setElementType(gridlock::ui::ArrayPlotDialog::ElementType::Float64);
  plotDialog.setExpression(QStringLiteral("field[0:64:1]"));
  plotDialog.setOverlayRanksEnabled(true);
  plotDialog.setRankSubsetSpec(QStringLiteral("0..3"));

  const int burstSteps = 24 + static_cast<int>(rng() % 24);
  for (int step = 0; step < burstSteps; ++step) {
    const int r = rankDist(rng);
    const int op = actionDist(rng);
    const int line = lineDist(rng);

    switch (op) {
      case 0: {
        const QString cond = (step % 2 == 0) ? QStringLiteral("iter > %1").arg(step) : QString();
        coordinator->setBreakpoint(sampleSourceFile, line, cond, (step % 3 == 0) ? r : -1);
        coordinator->configureBreakpointOptions(
            sampleSourceFile, line, step % 4,
            (step % 3 == 1) ? QStringLiteral("rank=%1 iter={iter}").arg(r) : QString());
        coordinator->setBreakpointEnabled(sampleSourceFile, line, (step % 5) != 0);
        coordinator->setBreakpointCommands(
            sampleSourceFile, line, {QStringLiteral("silent"), QStringLiteral("print state.residual")});
        break;
      }
      case 1: {
        coordinator->continueAll();
        coordinator->processGdbOutput(r, QStringLiteral("*running,thread-id=\"all\"\n(gdb) \n"));
        break;
      }
      case 2: {
        coordinator->haltAll();
        const QString stopLine = QStringLiteral(
            "*stopped,reason=\"breakpoint-hit\",disp=\"keep\",bkptno=\"1\","
            "frame={addr=\"0x0000000000401230\",func=\"computeStencilStep\","
            "args=[],file=\"%1\",fullname=\"%1\",line=\"%2\"},thread-id=\"1\",stopped-threads=\"all\"\n(gdb) \n")
            .arg(sampleSourceFile)
            .arg(line);
        coordinator->processGdbOutput(r, stopLine);
        break;
      }
      case 3: {
        coordinator->stepOver(r + 1);
        coordinator->stepInto(((r + 1) % rankCount) + 1);
        coordinator->pauseRank((r + 2) % rankCount);
        break;
      }
      case 4: {
        const QString watchName = QStringLiteral("state.residual_%1").arg(step % 6);
        coordinator->registerWatchVariable(watchName);
        if (step % 2 == 1) {
          coordinator->unregisterWatchVariable(watchName);
        }
        break;
      }
      case 5: {
        varModel.loadLocals(r);
        const QString localsMi = QStringLiteral(
            "201^done,variables=[{name=\"state\",value=\"{iteration = %1, residual = 0.125}\"},"
            "{name=\"iter\",value=\"%1\"}]\n(gdb) \n").arg(step);
        coordinator->processGdbOutput(r, localsMi);
        varModel.handleGdbOutput(r, localsMi);
        varModel.onVariableObjectCreated(
            r, QStringLiteral("vo_state_%1").arg(step % 4), QStringLiteral("state"),
            QStringLiteral("SolverState"), QStringLiteral("{...}"), 3);
        if (varModel.rowCount() > 0) {
          const QModelIndex firstIdx = varModel.index(0, 0);
          if (varModel.canFetchMore(firstIdx)) {
            varModel.fetchMore(firstIdx);
          }
          QVariantMap childA;
          childA.insert(QStringLiteral("name"), QStringLiteral("vo_state_%1.iteration").arg(step % 4));
          childA.insert(QStringLiteral("exp"), QStringLiteral("iteration"));
          childA.insert(QStringLiteral("numchild"), 0);
          childA.insert(QStringLiteral("value"), QString::number(step));
          childA.insert(QStringLiteral("type"), QStringLiteral("int"));
          varModel.onVariableObjectChildrenListed(
              r, QStringLiteral("vo_state_%1").arg(step % 4), QVariantList{childA});
        }
        break;
      }
      case 6: {
        QByteArray rawDoubles(64 * static_cast<int>(sizeof(double)), Qt::Uninitialized);
        auto* ptr = reinterpret_cast<double*>(rawDoubles.data());
        for (int i = 0; i < 64; ++i) {
          ptr[i] = 0.05 * static_cast<double>(i + step + r);
        }
        plotDialog.setPlotMode(static_cast<gridlock::ui::ArrayPlotDialog::PlotMode>(step % 4));
        plotDialog.loadFromRawBytes(rawDoubles, gridlock::ui::ArrayPlotDialog::ElementType::Float64, 8, 8);
        plotDialog.appendScalarSample(0.01 * static_cast<double>(step + 1), r % 4);
        coordinator->readMemory(r, QStringLiteral("0x7ffee0001000"), 128);
        const QString memReply = QStringLiteral(
            "^done,memory=[{begin=\"0x00007ffee0001000\",offset=\"0x0000000000000000\","
            "end=\"0x00007ffee0001080\",contents=\"%1\"}]\n(gdb) \n")
            .arg(QString::fromLatin1(rawDoubles.left(128).toHex()));
        coordinator->processGdbOutput(r, memReply);
        break;
      }
      case 7: {
        QHash<int, int> ringEdges;
        for (int k = 0; k < rankCount; ++k) {
          ringEdges.insert(k, (k + 1) % rankCount);
        }
        deadlockAnalyzer.analyzeWaitGraph(ringEdges);

        StackFrameEntry mpiFrame;
        mpiFrame.level = 0;
        mpiFrame.function = (r % 2 == 0) ? QStringLiteral("PMPI_Barrier") : QStringLiteral("PMPI_Bcast");
        mpiFrame.file = sampleSourceFile;
        mpiFrame.line = line;
        StackFrameEntry userFrame;
        userFrame.level = 1;
        userFrame.function = QStringLiteral("main");
        userFrame.file = sampleSourceFile;
        userFrame.line = line + 4;
        deadlockAnalyzer.updateRankBacktrace(r, {mpiFrame, userFrame});
        break;
      }
      case 8: {
        if (mainWin != nullptr) {
          mainWin->updateDebugToolbarState();
          if (auto* grid = mainWin->differentialGrid()) {
            if (step % 4 == 0) {
              grid->resetWatchValues(std::min(rankCount, 32));
            }
          }
        }
        break;
      }
      default: {
        if (step % 7 == 0) {
          coordinator->clearBreakpoints();
          deadlockAnalyzer.reset();
          varModel.clear();
        }
        break;
      }
    }

    if (step % 6 == 0) {
      QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    }
  }

  // Abrupt mid-session teardown while events/signals may still be queued.
  coordinator->stopAll(true);
  plotDialog.setCoordinator(nullptr);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
}

void runLiveMpiGdbChaosRound(std::mt19937_64& rng,
                             int configuredRanks,
                             const QString& targetBinary,
                             const QString& targetSourceFile) {
  const QString gdbPath = QStandardPaths::findExecutable(QStringLiteral("gdb"));
  const QString mpirunPath = QStandardPaths::findExecutable(QStringLiteral("mpirun"));
  if (gdbPath.isEmpty() || mpirunPath.isEmpty() || !QFileInfo::exists(targetBinary)) {
    return;
  }

  // Cap live OS MPI+GDB process fan-out so single-node machines do not exhaust PTY/PID limits,
  // while passing --oversubscribe for OpenMPI multi-rank runs.
  const int liveRanks = std::clamp(configuredRanks, 2, 6);
  const int mode = static_cast<int>(rng() % 3);

  auto coordinator = std::make_unique<gridlock::GdbRankCoordinator>();
  gridlock::core::DeadlockAnalyzer deadlockAnalyzer(coordinator.get());

  const QString workDir = QFileInfo(targetBinary).absolutePath();
  if (mode == 0) {
    coordinator->setTargetExecutionContext(QStringLiteral("--iters 25 --sleep-us 2000"), workDir);
    if (QFileInfo::exists(targetSourceFile)) {
      coordinator->setBreakpoint(targetSourceFile, 45, QStringLiteral("state.iteration == 1"));
      coordinator->configureBreakpointOptions(
          targetSourceFile, 45, 0, QStringLiteral("soak rank hit iter={state.iteration}"));
    }
  } else if (mode == 1) {
    coordinator->setTargetExecutionContext(QStringLiteral("--deadlock"), workDir);
  } else {
    coordinator->setTargetExecutionContext(QStringLiteral("--diverge"), workDir);
  }

  coordinator->launchParallelSession(targetBinary, liveRanks, QStringLiteral("--oversubscribe"));
  pumpEventsForMs(80 + static_cast<int>(rng() % 90));

  coordinator->continueAll();
  pumpEventsForMs(40 + static_cast<int>(rng() % 60));

  coordinator->haltAll();
  pumpEventsForMs(40 + static_cast<int>(rng() % 50));

  for (int r = 0; r < liveRanks; ++r) {
    coordinator->requestStackAndThreads(r);
    coordinator->evaluateExpression(r, QStringLiteral("state.residual"));
  }
  coordinator->stepOver(1);
  pumpEventsForMs(30 + static_cast<int>(rng() % 40));

  // Immediate teardown while MI responses or child ranks are still transitioning.
  coordinator->stopAll(true);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
}

void runDapAndSystemBackendChaosRound(std::mt19937_64& rng, const QString& stagingRoot) {
  std::vector<double> localMatrix(32 * 32, 1.0);
  for (std::size_t i = 0; i < localMatrix.size(); ++i) {
    localMatrix[i] = static_cast<double>(i) * 0.25;
  }
  const QString matrixAddrHex =
      QStringLiteral("0x%1").arg(reinterpret_cast<quintptr>(localMatrix.data()), 0, 16);

  {
    auto dap = std::make_unique<DapCoordinator>();
    dap->setRequestTimeout(std::chrono::milliseconds(10));

    // Exercise timeout sweep + inbound DAP JSON-RPC framing + async NativeMemoryReader heatmap read.
    dap->sendRequest(QStringLiteral("threads"), QJsonObject{});
    dap->requestHeatmapRender(0, QStringLiteral("localMatrix"), 32, 32);

    // Feed framed responses including the evaluate response matching requestHeatmapRender's seq (2).
    const QJsonObject initEvt{
        {QStringLiteral("seq"), 1},
        {QStringLiteral("type"), QStringLiteral("event")},
        {QStringLiteral("event"), QStringLiteral("initialized")},
    };
    const QJsonObject evalResp{
        {QStringLiteral("seq"), 2},
        {QStringLiteral("type"), QStringLiteral("response")},
        {QStringLiteral("request_seq"), 2},
        {QStringLiteral("success"), true},
        {QStringLiteral("command"), QStringLiteral("evaluate")},
        {QStringLiteral("body"), QJsonObject{{QStringLiteral("result"), matrixAddrHex}}},
    };
    const QJsonObject stopEvt{
        {QStringLiteral("seq"), 3},
        {QStringLiteral("type"), QStringLiteral("event")},
        {QStringLiteral("event"), QStringLiteral("stopped")},
        {QStringLiteral("body"),
         QJsonObject{{QStringLiteral("reason"), QStringLiteral("breakpoint")},
                     {QStringLiteral("threadId"), 1},
                     {QStringLiteral("allThreadsStopped"), true}}},
    };

    const QByteArray wireStream =
        encodeDapFrame(initEvt) + encodeDapFrame(evalResp) + encodeDapFrame(stopEvt);
    // Split at a random boundary to exercise partial Content-Length framing.
    const int splitPos = std::clamp(static_cast<int>(rng() % std::max<qsizetype>(1, wireStream.size())),
                                    1, static_cast<int>(wireStream.size()) - 1);
    dap->processRawData(wireStream.left(splitPos));
    dap->processRawData(wireStream.mid(splitPos));

    if (rng() % 2 == 0) {
      pumpEventsForMs(15);
    }
    dap->sweepExpiredRequests();
    // Destroying DapCoordinator here tests QPointer-guarded QtConcurrent::run heatmap safety.
  }
  QCoreApplication::processEvents(QEventLoop::AllEvents, 10);

  // Exercise /proc scanner and Slurm staging/port utilities.
  const auto procs = gridlock::ProcessScanner::scanRunningProcesses(QStringLiteral("/proc"), true);
  (void)procs.size();

  const QString sbatchScript = QStringLiteral(
      "#!/bin/bash\n#SBATCH --nodes=2\n#SBATCH --ntasks-per-node=8\nsrun ./mpi_chaos_target\n");
  const int totalRanks = gridlock::core::LocalSlurmBackend::inferTotalRanksFromScript(sbatchScript, 1, 4);
  const QStringList endpoints = gridlock::core::LocalSlurmBackend::buildComputeRankEndpoints(
      {QStringLiteral("node01"), QStringLiteral("node02")}, totalRanks, 24000);
  (void)endpoints.size();
  const QVector<int> ports = gridlock::core::LocalSlurmBackend::allocateEphemeralLocalPorts(4);
  (void)ports.size();

  QDir stagingDir(stagingRoot);
  stagingDir.mkpath(QStringLiteral("job_%1").arg(rng() % 32));
  gridlock::core::LocalSlurmBackend::pruneOldStagingDirectories(stagingRoot, 6);
}

void runSearchEverywhereCancelChaosRound(std::mt19937_64& rng, const QString& workspaceRoot) {
  std::atomic<uint64_t> generation{1};
  const uint64_t genA = generation.load(std::memory_order_relaxed);

  QFuture<QVector<gridlock::core::utils::IndexedFile>> fileScanFuture =
      QtConcurrent::run([workspaceRoot, &generation, genA]() {
        return gridlock::core::utils::SearchEverywhereEngine::discoverPrioritizedFilesCancellable(
            workspaceRoot, &generation, genA);
      });

  const QStringList seedFiles = {
      QStringLiteral("src/core/hpc/gdb/GdbRankCoordinator.hpp"),
      QStringLiteral("src/core/hpc/dap/DapCoordinator.hpp"),
      QStringLiteral("src/core/lsp/ClangdLspClient.hpp"),
      QStringLiteral("src/ui/mainwindow/MainWindow.hpp"),
  };
  const uint64_t genB = generation.load(std::memory_order_relaxed);
  QFuture<QVector<gridlock::core::utils::TextSearchHit>> grepFuture =
      QtConcurrent::run([workspaceRoot, seedFiles, &generation, genB]() {
        return gridlock::core::utils::SearchEverywhereEngine::searchWorkspaceTextStateless(
            workspaceRoot, seedFiles, QStringLiteral("Coordinator"), 50, &generation, genB);
      });

  // Bump generation mid-flight to trigger atomic cancellation across worker threads.
  usleep(static_cast<useconds_t>(500 + (rng() % 2500)));
  generation.fetch_add(1, std::memory_order_release);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 5);

  fileScanFuture.waitForFinished();
  grepFuture.waitForFinished();
}

void runClangdCrashAndCancelChaosRound(std::mt19937_64& rng, const QString& tempWorkspaceDir) {
  const QString cppPath = tempWorkspaceDir + QStringLiteral("/soak_tu.cpp");
  const QString sourceText = QStringLiteral(
      "struct Particle { int id; double pos[3]; double mass; };\n"
      "int compute(Particle& p) {\n"
      "  p.id += 1;\n"
      "  return p.id;\n"
      "}\n");

  {
    QFile out(cppPath);
    if (out.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
      out.write(sourceText.toUtf8());
    }
  }

  gridlock::core::ClangdLspClient lsp;
  lsp.setCrashBackoffPolicy(3, 4000, 25, 500);

  const QString clangdBin = gridlock::core::ClangdLspClient::resolveClangdExecutable();
  if (!clangdBin.isEmpty()) {
    lsp.start(tempWorkspaceDir);
    pumpEventsForMs(40);
    lsp.syncDocument(cppPath, sourceText);

    for (int i = 0; i < 6; ++i) {
      const quint64 seq1 = lsp.requestVirtualCompletionAsync(cppPath, sourceText, 4, QStringLiteral("p."));
      const quint64 seq2 = lsp.requestDocumentCompletionAsync(cppPath, sourceText, 2, 4, QStringLiteral("."));
      if (seq1 > 0 && (rng() % 2 == 0)) {
        lsp.cancelCompletionSeq(seq1);
      }
      if (seq2 > 0 && (rng() % 3 == 0)) {
        lsp.cancelCompletionSeq(seq2);
      }
      QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }

    const qint64 pid = lsp.serverProcessId();
    if (pid > 0 && (rng() % 2 == 0)) {
      ::kill(static_cast<pid_t>(pid), SIGKILL);
      pumpEventsForMs(45);
      lsp.restart();
      pumpEventsForMs(30);
    }
    lsp.closeDocument(cppPath);
    lsp.shutdown();
  } else {
    // Offline deterministic JSON-RPC framing + scope completion fallback when clangd is absent.
    const QStringList items =
        gridlock::core::ClangdLspClient::analyzeInScopeCompletions(sourceText, 4, QStringLiteral("p."));
    (void)items.size();
    const QJsonObject diagMsg{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("method"), QStringLiteral("textDocument/publishDiagnostics")},
        {QStringLiteral("params"),
         QJsonObject{{QStringLiteral("uri"), QStringLiteral("file://") + cppPath},
                     {QStringLiteral("diagnostics"), QJsonArray{}}}},
    };
    lsp.processRawOutput(gridlock::core::ClangdLspClient::encodeLspMessage(diagMsg));
  }
}

}  // namespace

int main(int argc, char** argv) {
  if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
    qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen"));
  }

  QTemporaryDir isolatedConfigDir;
  if (isolatedConfigDir.isValid()) {
    const QByteArray cfgBytes = isolatedConfigDir.path().toUtf8();
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgBytes);
    qputenv("XDG_CONFIG_HOME", cfgBytes);
  }

  QApplication app(argc, argv);
  QCoreApplication::setApplicationName(QStringLiteral("gridlock_stress_soak"));

  QCommandLineParser parser;
  parser.setApplicationDescription(
      QStringLiteral("GridLock ASan/UBSan & TSan multi-rank randomized chaos soak driver"));
  parser.addHelpOption();

  QCommandLineOption durationOpt(
      QStringLiteral("duration"), QStringLiteral("Soak duration in seconds (default: 30)."),
      QStringLiteral("seconds"), QStringLiteral("30"));
  QCommandLineOption ranksOpt(
      QStringLiteral("ranks"), QStringLiteral("Simulated/target MPI rank count (default: 16)."),
      QStringLiteral("N"), QStringLiteral("16"));
  QCommandLineOption seedOpt(
      QStringLiteral("seed"), QStringLiteral("Deterministic 64-bit PRNG seed (default: 42)."),
      QStringLiteral("uint64"), QStringLiteral("42"));
  QCommandLineOption targetOpt(
      QStringLiteral("target"), QStringLiteral("Optional path to mpi_chaos_target binary."),
      QStringLiteral("path"), QString());

  parser.addOption(durationOpt);
  parser.addOption(ranksOpt);
  parser.addOption(seedOpt);
  parser.addOption(targetOpt);
  parser.process(app);

  const int durationSec = std::max(1, parser.value(durationOpt).toInt());
  const int rankCount = std::clamp(parser.value(ranksOpt).toInt(), 1, 256);
  bool seedOk = false;
  uint64_t seed = parser.value(seedOpt).toULongLong(&seedOk);
  if (!seedOk) {
    seed = 42ULL;
  }

  QString targetBinary = parser.value(targetOpt).trimmed();
  if (targetBinary.isEmpty()) {
    const QString siblingCandidate =
        QCoreApplication::applicationDirPath() + QStringLiteral("/mpi_chaos_target");
    if (QFileInfo::exists(siblingCandidate)) {
      targetBinary = siblingCandidate;
    }
  }

  const QString repoRoot = QDir::currentPath();
  const QString chaosSourceFile =
      QFileInfo(repoRoot + QStringLiteral("/tests/stress/mpi_chaos_target.cpp")).absoluteFilePath();

  QTemporaryDir scratchDir;
  const QString stagingRoot = scratchDir.path() + QStringLiteral("/slurm_staging");
  const QString lspDir = scratchDir.path() + QStringLiteral("/lsp_ws");
  QDir().mkpath(stagingRoot);
  QDir().mkpath(lspDir);

  std::fprintf(stdout,
               "[gridlock_stress_soak] start duration=%ds ranks=%d seed=%llu target=\"%s\"\n",
               durationSec, rankCount, static_cast<unsigned long long>(seed),
               targetBinary.toUtf8().constData());
  std::fflush(stdout);

  std::mt19937_64 rng(seed);
  auto mainWin = std::make_unique<gridlock::ui::MainWindow>();

  QElapsedTimer soakTimer;
  soakTimer.start();
  const qint64 deadlineMs = static_cast<qint64>(durationSec) * 1000LL;

  int iteration = 0;
  while (soakTimer.elapsed() < deadlineMs) {
    ++iteration;

    // Periodically recreate MainWindow under ASan/UBSan to stress full dock/plugin teardown;
    // under TSan, reset sessions in-place to avoid glibc PTHREAD_CREATE_DETACHED pthread_t reuse
    // inside uninstrumented QFileSystemModel (libQt6Gui/libQt6Core).
    if (iteration > 1 && (iteration % 6 == 0)) {
      mainWin->shutdownActiveSessionSync();
      if (!kRunningUnderTsan) {
        mainWin.reset();
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        mainWin = std::make_unique<gridlock::ui::MainWindow>();
      } else {
        mainWin->stopTargetWorkflow();
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
      }
    }

    runHighRankProtocolAndUiBurst(rng, rankCount, chaosSourceFile, mainWin.get());

    if (soakTimer.elapsed() < deadlineMs) {
      runDapAndSystemBackendChaosRound(rng, stagingRoot);
    }
    if (soakTimer.elapsed() < deadlineMs) {
      runSearchEverywhereCancelChaosRound(rng, repoRoot);
    }
    if (soakTimer.elapsed() < deadlineMs && (iteration % 2 == 1)) {
      runClangdCrashAndCancelChaosRound(rng, lspDir);
    }
    if (soakTimer.elapsed() < deadlineMs && !targetBinary.isEmpty() && (iteration % 2 == 1)) {
      runLiveMpiGdbChaosRound(rng, rankCount, targetBinary, chaosSourceFile);
    }

    const qint64 rssHwmKiB = readVmHwmKiB();
    std::fprintf(stdout,
                 "[gridlock_stress_soak] iter=%d elapsed=%lldms ranks=%d vm_hwm_kib=%lld seed=%llu\n",
                 iteration, static_cast<long long>(soakTimer.elapsed()), rankCount,
                 static_cast<long long>(rssHwmKiB), static_cast<unsigned long long>(seed));
    std::fflush(stdout);
  }

  if (mainWin) {
    mainWin->shutdownActiveSessionSync();
    mainWin.reset();
  }
  gridlock::core::ClangdLspClient::instance().shutdown();
  QCoreApplication::processEvents(QEventLoop::AllEvents, 20);

  std::fprintf(stdout,
               "[gridlock_stress_soak] PASS iterations=%d elapsed=%lldms vm_hwm_kib=%lld seed=%llu\n",
               iteration, static_cast<long long>(soakTimer.elapsed()),
               static_cast<long long>(readVmHwmKiB()), static_cast<unsigned long long>(seed));
  std::fflush(stdout);
  return 0;
}
