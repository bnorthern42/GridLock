/**
 * @file test_debugger_lifetimes.cpp
 * @brief Headless regression tests for debugger, coordinator, analyzer, plugin breakpoint,
 *        and VariableTreeModel lifetime fixes (`D-006`, `D-008`, `D-011`, `D-016`, `D-017`, `D-020`, `D-021`).
 */

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <elf.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <memory>

#include "core/binary/ElfBinaryInspector.hpp"
#include "core/execution_control/EventPointRegistry.hpp"
#include "core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "core/hpc/analysis/MpiCollectiveAnalyzer.hpp"
#include "core/hpc/analysis/MpiQueueAnalyzer.hpp"
#include "core/hpc/dap/DapCoordinator.hpp"
#include "core/hpc/dwarf/DwarfStructLayoutAnalyzer.hpp"
#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/hpc/system/LocalSlurmBackend.hpp"
#include "core/hpc/system/SlurmScriptBuilder.hpp"
#include "core/managers/BreakpointManager.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/models/VariableTreeModel.hpp"
#include "core/plugins/PluginHostBridge.hpp"

namespace {

bool createDummyShmSegment(const QString& posixSegmentName) {
  const QByteArray raw = posixSegmentName.toUtf8();
  const int fd = ::shm_open(raw.constData(), O_CREAT | O_RDWR, 0600);
  if (fd < 0) return false;
  const bool ok = (::ftruncate(fd, 64) == 0);
  ::close(fd);
  return ok;
}

bool shmSegmentExists(const QString& posixSegmentName) {
  const QString base = posixSegmentName.startsWith(QLatin1Char('/')) ? posixSegmentName.mid(1) : posixSegmentName;
  return QFile::exists(QStringLiteral("/dev/shm/") + base);
}

}  // namespace

class TestDebuggerLifetimes : public QObject {
  Q_OBJECT

 private slots:
  void testMpiQueueAnalyzerBorrowedVsOwnedShmAndElfReset() {
    const QString borrowedPrefix = QStringLiteral("/gridlock_test_borrowed_%1").arg(::getpid());
    const QString borrowedSeg = borrowedPrefix + QStringLiteral("_r0");
    auto cleanupBorrowed = qScopeGuard([&]() { ::shm_unlink(borrowedSeg.toUtf8().constData()); });
    QVERIFY(createDummyShmSegment(borrowedSeg));
    QVERIFY(shmSegmentExists(borrowedSeg));

    {
      gridlock::core::MpiQueueAnalyzer analyzer;
      analyzer.setSharedMemoryPrefix(borrowedPrefix);
      QVERIFY(!analyzer.ownsSharedMemoryPrefix());

      auto inspector = std::make_unique<gridlock::core::ElfBinaryInspector>();
      analyzer.setElfInspector(inspector.get());
      QCOMPARE(analyzer.elfInspector(), inspector.get());
      analyzer.setElfInspector(nullptr);
      QCOMPARE(analyzer.elfInspector(), nullptr);
      inspector.reset();

      analyzer.clear();
      QVERIFY2(shmSegmentExists(borrowedSeg),
               "clear() must not unlink a borrowed SHM prefix");
      analyzer.setSharedMemoryPrefix(borrowedPrefix);
    }
    QVERIFY2(shmSegmentExists(borrowedSeg),
             "~MpiQueueAnalyzer() must not unlink a borrowed SHM prefix");

    // Owned SHM session created by beginSharedMemorySession() MUST be unlinked on clear() / destruction.
    QString ownedSeg;
    {
      gridlock::core::MpiQueueAnalyzer analyzer;
      const QString ownedPrefix = analyzer.beginSharedMemorySession();
      QVERIFY(analyzer.ownsSharedMemoryPrefix());
      ownedSeg = ownedPrefix + QStringLiteral("_r0");
      QVERIFY(createDummyShmSegment(ownedSeg));
      QVERIFY(shmSegmentExists(ownedSeg));
      analyzer.clear();
      QVERIFY2(!shmSegmentExists(ownedSeg), "clear() must unlink an owned SHM session");
    }
    ::shm_unlink(ownedSeg.toUtf8().constData());
  }

  void testVariableTreeModelUnregistersDescendantsOnVisualizerOverride() {
    gridlock::GdbRankCoordinator coord;
    gridlock::VariableTreeModel model(&coord);
    model.loadLocals(0);

    // Populate top-level composite varobj and nested child varobj.
    model.onVariableObjectCreated(0, QStringLiteral("var_1_mesh"), QStringLiteral("mesh"),
                                  QStringLiteral("MeshStruct"), QStringLiteral("{...}"), 1);
    QVariantList children;
    children.append(QVariantMap{
        {QStringLiteral("name"), QStringLiteral("var_1_mesh.cells")},
        {QStringLiteral("exp"), QStringLiteral("cells")},
        {QStringLiteral("type"), QStringLiteral("CellBlock")},
        {QStringLiteral("value"), QStringLiteral("{...}")},
        {QStringLiteral("numchild"), 1},
    });
    model.onVariableObjectChildrenListed(0, QStringLiteral("var_1_mesh"), children);
    QCOMPARE(model.rowCount(), 1);
    const QModelIndex rootIdx = model.index(0, 0);
    QCOMPARE(model.rowCount(rootIdx), 1);

    // Install visualizer that replaces `mesh`'s children -> destroys `var_1_mesh.cells` VariableNode!
    model.setTypeVisualizerResolver(
        [](int, const QString& name, const QString&, const QString&, const QString&, uint64_t) {
          gridlock::VariableTreeModel::CustomVariableVisualization vis;
          if (name == QLatin1String("mesh")) {
            vis.matched = true;
            vis.summary = QStringLiteral("Mesh(custom)");
            vis.children.push_back({QStringLiteral("summary_len"), QStringLiteral("42"), QStringLiteral("int")});
          }
          return vis;
        });
    QCOMPARE(model.data(model.index(0, 1)).toString(), QStringLiteral("Mesh(custom)"));

    // Late GDB response targeting the pruned child varobj `var_1_mesh.cells` must safely no-op (no UAF!).
    QVariantList lateGrandchildren;
    lateGrandchildren.append(QVariantMap{
        {QStringLiteral("name"), QStringLiteral("var_1_mesh.cells.count")},
        {QStringLiteral("exp"), QStringLiteral("count")},
        {QStringLiteral("type"), QStringLiteral("int")},
        {QStringLiteral("value"), QStringLiteral("99")},
        {QStringLiteral("numchild"), 0},
    });
    model.onVariableObjectChildrenListed(0, QStringLiteral("var_1_mesh.cells"), lateGrandchildren);
    QCOMPARE(model.rowCount(model.index(0, 0)), 1);

    // Clearing visualizer reverts override cleanly and also prunes synthetic children safely.
    model.setTypeVisualizerResolver({});
    QCOMPARE(model.rowCount(model.index(0, 0)), 0);
  }

  void testPluginUnloadRemovesPluginOwnedBreakpoints() {
    auto& epReg = gridlock::core::execution::EventPointRegistry::instance();
    auto& bpMgr = gridlock::core::BreakpointManager::instance();
    epReg.clear();
    bpMgr.clearSymbolicBreakpoints();

    gridlock::GdbRankCoordinator coord;
    gridlock::core::plugins::PluginHostBridge bridge(&coord);
    gridlock::core::plugins::PluginBindingContext ctx;
    ctx.bridge = &bridge;
    ctx.numericPluginId = 42u;
    ctx.pluginId = QStringLiteral("org.gridlock.test.bp_owner");
    gridlock_host_api_t api = bridge.makeHostApi(&ctx);
    ctx.boundApi = &api;

    int32_t srcBpId = 0;
    int32_t symBpId = 0;
    QCOMPARE(api.dbg->set_breakpoint(api.host_ctx, "/tmp/solver_unload_test.cpp", 88, "i > 5", &srcBpId),
             GRIDLOCK_OK);
    QCOMPARE(api.dbg->set_breakpoint(api.host_ctx, "my_unload_symbol", 0, nullptr, &symBpId),
             GRIDLOCK_OK);
    QVERIFY(srcBpId > 0 && symBpId > 0);

    gridlock::core::execution::EventPointFilter srcFilter;
    srcFilter.type = gridlock::core::execution::EventPointType::SourceBreakpoint;
    auto hasSourceBp = [&]() {
      for (const auto& ep : epReg.query(srcFilter)) {
        if (ep.file == QLatin1String("/tmp/solver_unload_test.cpp") && ep.line == 88) return true;
      }
      return false;
    };
    auto hasSymBp = [&]() {
      for (const auto& s : bpMgr.symbolicBreakpoints()) {
        if (s.symbol == QLatin1String("my_unload_symbol")) return true;
      }
      return false;
    };
    QVERIFY(hasSourceBp());
    QVERIFY(hasSymBp());

    // Unloading the owning plugin must remove both plugin-owned breakpoints.
    bridge.notifyPluginUnloading(ctx.numericPluginId, ctx.pluginId);
    QVERIFY2(!hasSourceBp(), "Plugin unload must remove plugin-owned source breakpoints");
    QVERIFY2(!hasSymBp(), "Plugin unload must remove plugin-owned symbolic breakpoints");

    // Verify clearAll() also removes remaining plugin-owned breakpoints.
    int32_t srcBpId2 = 0;
    QCOMPARE(api.dbg->set_breakpoint(api.host_ctx, "/tmp/solver_unload_test.cpp", 88, nullptr, &srcBpId2),
             GRIDLOCK_OK);
    QVERIFY(hasSourceBp());
    bridge.debuggerRegistry()->clearAll();
    QVERIFY2(!hasSourceBp(), "clearAll() must remove all plugin-owned breakpoints");

    epReg.clear();
    bpMgr.clearSymbolicBreakpoints();
  }

  void testAnalyzersSurviveCoordinatorDestructionViaQPointer() {
    auto coord = std::make_unique<gridlock::GdbRankCoordinator>();
    gridlock::core::MpiCollectiveAnalyzer collectiveAnalyzer(coord.get());
    gridlock::core::DeadlockAnalyzer deadlockAnalyzer(coord.get());

    // Destroy coordinator BEFORE analyzers; QPointer must null itself cleanly.
    coord.reset();

    // Invoking methods that previously dereferenced raw coordinator pointers must be safe.
    gridlock::RankState stopped;
    stopped.currentState = gridlock::RankExecutionState::Stopped;
    collectiveAnalyzer.updateRankExecutionState(0, stopped);
    QString guardMsg;
    QVERIFY(!collectiveAnalyzer.shouldGuardSingleRankContinue(0, false, &guardMsg));
    collectiveAnalyzer.setCoordinator(nullptr);

    deadlockAnalyzer.updateRankBacktrace(0, {});
    deadlockAnalyzer.reset();
    QVERIFY(deadlockAnalyzer.lastDiagnosticAlert().isEmpty());
  }

  void testSlurmBackendTeardownDisconnectsChildProcesses() {
    int statusEmissions = 0;
    {
      gridlock::core::LocalSlurmBackend backend;
      QObject::connect(&backend, &gridlock::core::LocalSlurmBackend::statusMessage, this,
                       [&](const QString&, bool) { ++statusEmissions; });
      auto* childProc = new QProcess(&backend);
      QObject::connect(childProc, &QProcess::errorOccurred, &backend,
                       [&](QProcess::ProcessError) { emit backend.statusMessage(QStringLiteral("late"), true); });
      childProc->start(QStringLiteral("/bin/sleep"), {QStringLiteral("30")});
      QVERIFY(childProc->waitForStarted(2000));
    }
    QCOMPARE(statusEmissions, 0);
  }

  void testDapNormalExitClearsStateAndProcessEventDeduplicatesPids() {
    class TestableDapCoordinator final : public ::DapCoordinator {
     public:
      using ::DapCoordinator::handleMessage;
      void setProcessCountForTest(int count) { m_processCount = count; }
      int mappedPidCount() const { return m_rankToPid.size(); }
      ::SessionState currentState() const { return m_state; }
    };

    TestableDapCoordinator dap;
    dap.setProcessCountForTest(2);
    dap.handleMessage(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("event")},
        {QStringLiteral("event"), QStringLiteral("output")},
        {QStringLiteral("body"), QJsonObject{{QStringLiteral("category"), QStringLiteral("console")},
                                             {QStringLiteral("output"), QStringLiteral("Submitted batch job 98765\n")}}},
    });
    const QJsonObject procEvt{
        {QStringLiteral("type"), QStringLiteral("event")},
        {QStringLiteral("event"), QStringLiteral("process")},
        {QStringLiteral("body"), QJsonObject{{QStringLiteral("systemProcessId"), 4242}}},
    };
    dap.handleMessage(procEvt);
    dap.handleMessage(procEvt);  // Duplicate PID must be ignored.
    QCOMPARE(dap.mappedPidCount(), 1);
    QCOMPARE(dap.pidForRank(0), static_cast<qint64>(4242));

    // Normal exit must reset session state cleanly.
    dap.handleMessage(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("event")},
        {QStringLiteral("event"), QStringLiteral("exited")},
        {QStringLiteral("body"), QJsonObject{{QStringLiteral("exitCode"), 0}}},
    });
    QCOMPARE(dap.mappedPidCount(), 0);
    QCOMPARE(dap.currentState(), ::SessionState::Disconnected);
    QCOMPARE(dap.processCount(), 0);
  }

  void testSlurmBackendRejectsOptionInjectionTokens() {
    using gridlock::core::LocalSlurmBackend;
    QVERIFY(!LocalSlurmBackend::isSafeSshOrSlurmToken(QString()));
    QVERIFY(!LocalSlurmBackend::isSafeSshOrSlurmToken(QStringLiteral("-oProxyCommand=id")));
    QVERIFY(!LocalSlurmBackend::isSafeSshOrSlurmToken(QStringLiteral("--evil")));
    QVERIFY(!LocalSlurmBackend::isSafeSshOrSlurmToken(QStringLiteral("user -oFoo@host")));
    QVERIFY(!LocalSlurmBackend::isSafeSshOrSlurmToken(QStringLiteral("host\nline")));
    QVERIFY(LocalSlurmBackend::isSafeSshOrSlurmToken(QStringLiteral("alice@login.hpc.edu")));
    QVERIFY(LocalSlurmBackend::isSafeSshOrSlurmToken(QStringLiteral("node[01-04]")));
    QVERIFY(LocalSlurmBackend::isSafeSshOrSlurmToken(QStringLiteral("10.0.0.1:2345")));
  }

  void testElfParserSkipsShtNullAndResetsInlineDwarfReader() {
    auto buildMinimalElfWithShtNull = [](uint64_t nullOffset, uint64_t nullSize) -> QByteArray {
      QByteArray buf(static_cast<int>(sizeof(Elf64_Ehdr) + sizeof(Elf64_Shdr)), '\0');
      Elf64_Ehdr eh{};
      eh.e_ident[EI_MAG0] = ELFMAG0; eh.e_ident[EI_MAG1] = ELFMAG1;
      eh.e_ident[EI_MAG2] = ELFMAG2; eh.e_ident[EI_MAG3] = ELFMAG3;
      eh.e_ident[EI_CLASS] = ELFCLASS64; eh.e_ident[EI_DATA] = ELFDATA2LSB;
      eh.e_ehsize = sizeof(Elf64_Ehdr);
      eh.e_shentsize = sizeof(Elf64_Shdr);
      eh.e_shoff = sizeof(Elf64_Ehdr);
      eh.e_shnum = 1;
      eh.e_shstrndx = SHN_UNDEF;
      Elf64_Shdr sh{};
      sh.sh_type = SHT_NULL;
      sh.sh_addr = 0x1000;
      sh.sh_offset = nullOffset;
      sh.sh_size = nullSize;
      std::memcpy(buf.data(), &eh, sizeof(eh));
      std::memcpy(buf.data() + sizeof(eh), &sh, sizeof(sh));
      return buf;
    };

    gridlock::core::ElfBinaryInspector insp;
    const QByteArray crafted = buildMinimalElfWithShtNull(UINT64_MAX, 64ULL);
    QVERIFY(insp.loadFromData(crafted, QStringLiteral("/tmp/crafted.elf")));
    QVERIFY(insp.sections().isEmpty());
    QVERIFY(insp.readVirtualMemory(0x1000ULL, 8).isEmpty());
    QVERIFY(!insp.writeVirtualMemory(0x1000ULL, QByteArray(4, '\x90')));

    // Reloading a second binary must succeed and reset cached inline DWARF reader state cleanly.
    const QByteArray second = buildMinimalElfWithShtNull(0ULL, 0ULL);
    QVERIFY(insp.loadFromData(second, QStringLiteral("/tmp/second.elf")));
    QVERIFY(insp.inlineChainAtAddress(0x1000ULL).isEmpty());
  }

  void testDwarfStructLayoutBoolBitfieldNonZeroOffset() {
    using gridlock::core::hpc::DwarfStructLayoutAnalyzer;
    using gridlock::core::hpc::StructFieldLayout;
    StructFieldLayout bf;
    bf.name = QStringLiteral("active");
    bf.typeName = QStringLiteral("bool");
    bf.byteOffset = 0;
    bf.byteSize = 1;
    bf.isBitfield = true;
    bf.bitWidth = 1;
    bf.bitOffset = 3;

    const QByteArray rawFalse(1, static_cast<char>(0x04));  // bit 2 set, bit 3 clear
    const QByteArray rawTrue(1, static_cast<char>(0x08));   // bit 3 set
    QCOMPARE(DwarfStructLayoutAnalyzer::decodeFieldValue(bf, rawFalse, 0), QStringLiteral("false"));
    QCOMPARE(DwarfStructLayoutAnalyzer::decodeFieldValue(bf, rawTrue, 0), QStringLiteral("true"));

    bf.bitOffset = 8;  // Out of bounds for 1-byte storage unit.
    QCOMPARE(DwarfStructLayoutAnalyzer::decodeFieldValue(bf, rawTrue, 0), QStringLiteral("<out of range>"));
  }

  void testSlurmScriptBuilderEscapesStagingDirArgsAndHeaders() {
    using gridlock::core::SlurmScriptBuilder;
    gridlock::core::SlurmSettings defs;
    defs.jobName = QStringLiteral("job1\n#SBATCH --account=evil;id");
    defs.partition = QStringLiteral("gpu;touch /tmp/pwn");
    defs.mpiLauncher = QStringLiteral("srun;whoami");
    defs.nodes = 2;
    defs.tasksPerNode = 4;

    const QString script = SlurmScriptBuilder::buildStagedBatchScript(
        QString(), defs, QStringLiteral("/tmp/wrap.sh"), QStringLiteral("/tmp/a.out"),
        QStringLiteral("--iter=10; touch /tmp/pwn"), QStringLiteral("/tmp/stage $(id) 'q'"), 2345);
    QVERIFY(!script.contains(QStringLiteral("#SBATCH --account=evil")));
    QVERIFY(!script.contains(QStringLiteral("gpu;touch")));
    QVERIFY(!script.contains(QStringLiteral("srun;whoami")));
    QVERIFY(script.contains(QStringLiteral("\"--iter=10;\"")));
    QVERIFY(script.contains(QStringLiteral("\"/tmp/stage \\$(id) 'q'\"")));
  }

  void testMpiLdLibraryPathAndSlurmDestructorCancel() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString fakeOmpiLib = tmpDir.filePath(QStringLiteral("ompi_lib"));
    const QString missingLib = tmpDir.filePath(QStringLiteral("missing_ompi"));
    QVERIFY(QDir().mkpath(fakeOmpiLib));
    const QStringList candidates = {missingLib, fakeOmpiLib};

    // 1. Preserve Spack / MPICH / Intel MPI environments and custom mpirun paths untouched.
    QProcessEnvironment spackEnv;
    spackEnv.insert(QStringLiteral("LD_LIBRARY_PATH"), QStringLiteral("/opt/spack/mpich/lib:/usr/local/lib"));
    QCOMPARE(gridlock::GdbRankCoordinator::resolveMpiLdLibraryPath(
                 spackEnv, QStringLiteral("/usr/lib64/openmpi/bin/mpirun"), candidates),
             QStringLiteral("/opt/spack/mpich/lib:/usr/local/lib"));
    QProcessEnvironment intelEnv;
    intelEnv.insert(QStringLiteral("I_MPI_ROOT"), QStringLiteral("/opt/intel/oneapi/mpi/latest"));
    intelEnv.insert(QStringLiteral("LD_LIBRARY_PATH"), QStringLiteral("/custom/app/lib"));
    QCOMPARE(gridlock::GdbRankCoordinator::resolveMpiLdLibraryPath(
                 intelEnv, QStringLiteral("/usr/lib64/openmpi/bin/mpirun"), candidates),
             QStringLiteral("/custom/app/lib"));
    QProcessEnvironment customBinEnv;
    customBinEnv.insert(QStringLiteral("LD_LIBRARY_PATH"), QStringLiteral("/custom/lib"));
    QCOMPARE(gridlock::GdbRankCoordinator::resolveMpiLdLibraryPath(
                 customBinEnv, QStringLiteral("/opt/mpich/bin/mpiexec"), candidates),
             QStringLiteral("/custom/lib"));

    // 2. Append (never prepend) only existing system OpenMPI dirs when system OpenMPI is active.
    QCOMPARE(gridlock::GdbRankCoordinator::resolveMpiLdLibraryPath(
                 customBinEnv, QStringLiteral("/usr/lib64/openmpi/bin/mpirun"), candidates),
             QStringLiteral("/custom/lib:") + fakeOmpiLib);
    QCOMPARE(gridlock::GdbRankCoordinator::resolveMpiLdLibraryPath(
                 QProcessEnvironment(), QStringLiteral("/usr/lib/openmpi/bin/mpiexec"), candidates),
             fakeOmpiLib);

    // 3. LocalSlurmBackend destructor cancels an active job via detached scancel if cancelActiveJob() was not called.
    const QString scancelLog = tmpDir.filePath(QStringLiteral("dtor_scancel.log"));
    auto mkShim = [&](const QString& name, const QString& body) {
      QFile f(tmpDir.filePath(name));
      const bool ok = f.open(QIODevice::WriteOnly | QIODevice::Text) && f.write(body.toUtf8()) >= 0;
      f.close();
      return ok && QFile::setPermissions(tmpDir.filePath(name),
                                         QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    };
    QVERIFY(mkShim(QStringLiteral("sbatch"), QStringLiteral("#!/bin/sh\necho \"99412\"\n")));
    QVERIFY(mkShim(QStringLiteral("squeue"), QStringLiteral("#!/bin/sh\necho \"PENDING\"\n")));
    QVERIFY(mkShim(QStringLiteral("scancel"), QStringLiteral("#!/bin/sh\necho \"$1\" > \"%1\"\n").arg(scancelLog)));

    const auto prevSlurm = gridlock::core::ConfigManager::instance().slurmSettings();
    auto testSlurm = prevSlurm;
    testSlurm.sbatchPath = tmpDir.filePath(QStringLiteral("sbatch"));
    testSlurm.squeuePath = tmpDir.filePath(QStringLiteral("squeue"));
    gridlock::core::ConfigManager::instance().saveSlurmSettings(testSlurm);
    {
      gridlock::core::LocalSlurmBackend backend;
      backend.setStagingDirectory(tmpDir.path());
      backend.setPollInterval(std::chrono::milliseconds(60000));
      backend.submitDebugJob(QStringLiteral("#!/bin/bash\n#SBATCH --nodes=1\n#SBATCH --ntasks=1\n{BINARY}\n"),
                             QStringLiteral("/bin/true"));
      QTRY_COMPARE_WITH_TIMEOUT(backend.activeJobId(), 99412, 3000);
    }
    gridlock::core::ConfigManager::instance().saveSlurmSettings(prevSlurm);
    QTRY_VERIFY_WITH_TIMEOUT(([&]() {
      QFile lf(scancelLog);
      return lf.open(QIODevice::ReadOnly | QIODevice::Text) &&
             QString::fromUtf8(lf.readAll()).trimmed() == QStringLiteral("99412");
    })(), 3000);
  }
};

QTEST_GUILESS_MAIN(TestDebuggerLifetimes)
#include "test_debugger_lifetimes.moc"
