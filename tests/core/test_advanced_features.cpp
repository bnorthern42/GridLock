/**
 * @file test_advanced_features.cpp
 * @brief Test implementation for deadlock analysis, FPE trapping, and variable highlights.
 *
 * Exercises MPI synchronization primitive interception, GDB signal trapping
 * command emission, conditional breakpoint syntax generation, and UI value diff styling.
 */

#include "test_advanced_features.hpp"
#include "../../src/core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "../../src/core/hpc/analysis/ParallelStackTrie.hpp"
#include "../../src/core/hpc/dwarf/DwarfStructLayoutAnalyzer.hpp"
#include "../../src/core/hpc/openmp/OmpdInspector.hpp"
#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/core/models/VariableTreeModel.hpp"

#define private public
#include "../../src/core/binary/ElfBinaryInspector.hpp"
#include "../../src/core/hpc/gdb/GdbRankCoordinator.hpp"
#undef private

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QtTest>

using namespace gridlock;
using namespace gridlock::core;

/**
 * @brief Tests DeadlockAnalyzer state monitoring and blocked MPI call detection.
 */
void TestAdvancedFeatures::testDeadlockAnalyzer() {
    // Construct mock coordinator with 1 mock process slot and live QProcess so emitted MI commands are observable.
    GdbRankCoordinator coord;
    coord.initializeMockSession(1);
    coord.m_processes[0]->process = std::make_unique<QProcess>();
    coord.m_processes[0]->process->start(QStringLiteral("/bin/cat"));
    QVERIFY(coord.m_processes[0]->process->waitForStarted(2000));
    coord.m_processes[0]->state.currentState = gridlock::RankExecutionState::Stopped;
    DeadlockAnalyzer analyzer(&coord);

    QSignalSpy spy(&analyzer, &DeadlockAnalyzer::deadlockDetected);
    QSignalSpy cmdSpy(&coord, &GdbRankCoordinator::commandSentToGdb);

    // Trigger stopped state: DeadlockAnalyzer must request tokenized 202-stack-list-frames (never untokenized -stack-list-frames 0 3).
    gridlock::RankState state;
    state.currentState = gridlock::RankExecutionState::Stopped;
    emit coord.rankStateChanged(0, state);

    bool sawTokenizedStackReq = false;
    bool sawUntokenizedStackReq = false;
    for (int i = 0; i < cmdSpy.count(); ++i) {
        const QString cmd = cmdSpy.at(i).at(1).toString();
        if (cmd.contains(QStringLiteral("202-stack-list-frames"))) sawTokenizedStackReq = true;
        if (cmd.startsWith(QStringLiteral("-stack-list-frames"))) sawUntokenizedStackReq = true;
    }
    QVERIFY(sawTokenizedStackReq);
    QVERIFY(!sawUntokenizedStackReq);

    // Untokenized ^done,stack=[...] must NOT be scraped by DeadlockAnalyzer (prevents concurrent stack collisions).
    coord.processGdbOutput(0, "^done,stack=[frame={level=\"0\",func=\"MPI_Barrier\",line=\"10\"}]\n");
    QCOMPARE(spy.count(), 0);

    // Tokenized 202^done,stack=[...] parsed by GdbMiParser -> stackTraceUpdated triggers DeadlockAnalyzer cleanly.
    coord.processGdbOutput(
        0, "202^done,stack=[frame={level=\"0\",addr=\"0x401100\",func=\"MPI_Barrier\",fullname=\"/tmp/a.cpp\",line=\"10\"}]\n");
    QCOMPARE(spy.count(), 1);
    QList<QVariant> args = spy.takeFirst();
    QCOMPARE(args.at(0).value<DeadlockInfo>().rankId, 0);
    QCOMPARE(args.at(0).value<DeadlockInfo>().blockedFunction, QString("MPI_Barrier"));

    // Repeat verification with PMPI_Wait blocking call via tokenized 202^done reply.
    coord.processGdbOutput(
        0, "202^done,stack=[frame={level=\"0\",addr=\"0x401120\",func=\"PMPI_Wait\",fullname=\"/tmp/a.cpp\",line=\"20\"}]\n");
    QCOMPARE(spy.count(), 1);
    args = spy.takeFirst();
    QCOMPARE(args.at(0).value<DeadlockInfo>().rankId, 0);
    QCOMPARE(args.at(0).value<DeadlockInfo>().blockedFunction, QString("PMPI_Wait"));

    // Verify live multi-rank collective divergence detection (Rank 0 in MPI_Bcast vs Rank 1 in MPI_Barrier).
    GdbRankCoordinator multiCoord; // Multi-rank coordinator test harness
    multiCoord.initializeMockSession(2);
    multiCoord.m_processes[0]->state.currentState = gridlock::RankExecutionState::Stopped; // Mark Rank 0 paused
    multiCoord.m_processes[1]->state.currentState = gridlock::RankExecutionState::Stopped; // Mark Rank 1 paused
    DeadlockAnalyzer multiAnalyzer(&multiCoord);
    QSignalSpy divSpy(&multiAnalyzer, &DeadlockAnalyzer::deadlockDetected);

    // Feed live 64-frame MI stack snapshots (token 202) for Rank 0 and Rank 1.
    multiCoord.processGdbOutput(
        0, "202^done,stack=[frame={level=\"0\",addr=\"0x401140\",func=\"MPI_Bcast\","
           "fullname=\"/tmp/coll.cpp\",line=\"14\"},frame={level=\"1\",addr=\"0x401200\","
           "func=\"main\",fullname=\"/tmp/coll.cpp\",line=\"30\"}]\n");
    multiCoord.processGdbOutput(
        1, "202^done,stack=[frame={level=\"0\",addr=\"0x401180\",func=\"MPI_Barrier\","
           "fullname=\"/tmp/coll.cpp\",line=\"18\"},frame={level=\"1\",addr=\"0x401210\","
           "func=\"main\",fullname=\"/tmp/coll.cpp\",line=\"32\"}]\n");

    // Assert collective divergence alert is emitted and diagnostic summary names both primitives.
    QVERIFY2(divSpy.count() >= 2, "DeadlockAnalyzer must emit alerts for diverging collective ranks");
    const QString divAlert = multiAnalyzer.property("lastDiagnosticAlert").toString(); // Read diagnostic summary
    QVERIFY2(divAlert.contains(QStringLiteral("MPI_Bcast")) &&
                 divAlert.contains(QStringLiteral("MPI_Barrier")),
             qPrintable(QStringLiteral("Expected collective divergence summary, got: %1").arg(divAlert)));

    // Feed cyclic synchronous point-to-point MPI_Ssend frames across both stopped ranks.
    divSpy.clear(); // Reset spy before testing point-to-point wait cycle
    multiCoord.processGdbOutput(
        0, "202^done,stack=[frame={level=\"0\",addr=\"0x401300\",func=\"MPI_Ssend\","
           "fullname=\"/tmp/ring.cpp\",line=\"21\"}]\n");
    multiCoord.processGdbOutput(
        1, "202^done,stack=[frame={level=\"0\",addr=\"0x401300\",func=\"MPI_Ssend\","
           "fullname=\"/tmp/ring.cpp\",line=\"21\"}]\n");
    const QString cycleAlert = multiAnalyzer.property("lastDiagnosticAlert").toString(); // Read cycle summary
    QVERIFY2(divSpy.count() >= 2 && cycleAlert.contains(QStringLiteral("MPI_Ssend")),
             qPrintable(QStringLiteral("Expected point-to-point wait cycle alert, got: %1").arg(cycleAlert)));
}

/**
 * @brief Tests floating-point exception (SIGFPE) signal trap broadcast to GDB.
 */
void TestAdvancedFeatures::testFpeTrapper() {
    // Enable FPE trapping in debugger settings.
    auto ds = core::ConfigManager::instance().debuggerSettings();
    ds.trapFpe = true;
    core::ConfigManager::instance().saveDebuggerSettings(ds);
    
    GdbRankCoordinator coord;
    coord.initializeMockSession(1, true);
    
    // Inject active QProcess instance so writeCmd emits commandSentToGdb signal.
    coord.m_processes[0]->process = std::make_unique<QProcess>();
    coord.m_processes[0]->process->start("sleep", QStringList() << "10");
    coord.m_processes[0]->process->waitForStarted();
    
    // Verify polymorphic IBackendCoordinator::setSignalDisposition("SIGFPE", StopAndPrint) routes cleanly to GDB.
    QSignalSpy spy(&coord, &GdbRankCoordinator::commandSentToGdb);
    coord.m_processes[0]->state.currentState = gridlock::RankExecutionState::Stopped;
    ::IBackendCoordinator* baseCoord = &coord;
    baseCoord->setSignalDisposition(QStringLiteral("SIGFPE"), SignalDispositionFlag::StopAndPrint);

    bool foundFpeHandle = false;
    for (int i = 0; i < spy.count(); ++i) {
        if (spy.at(i).at(1).toString().contains(QStringLiteral("handle SIGFPE stop print nopass"))) {
            foundFpeHandle = true;
            break;
        }
    }

    // Assert that SIGFPE stop disposition was configured through the polymorphic coordinator interface.
    QVERIFY(foundFpeHandle);
    QVERIFY(coord.m_signalDispositions.contains(QStringLiteral("SIGFPE")));
    QVERIFY(coord.m_signalDispositions.value(QStringLiteral("SIGFPE")).stop);
    QVERIFY(!coord.m_signalDispositions.value(QStringLiteral("SIGFPE")).pass);
    ds.trapFpe = false;
    core::ConfigManager::instance().saveDebuggerSettings(ds);
}

/**
 * @brief Tests conditional breakpoints, sanitized REPL command dispatch, and hardware watchpoints.
 */
void TestAdvancedFeatures::testConditionalBreakpoints() {
    GdbRankCoordinator coord;
    coord.initializeMockSession(1);
    
    // Inject active QProcess to monitor formatted MI command insertion.
    coord.m_processes[0]->process = std::make_unique<QProcess>();
    coord.m_processes[0]->process->start("sleep", QStringList() << "10");
    coord.m_processes[0]->process->waitForStarted();
    coord.m_processes[0]->state.currentState = gridlock::RankExecutionState::Stopped;
    
    QSignalSpy spy(&coord, &GdbRankCoordinator::commandSentToGdb);
    
    // Broadcast conditional breakpoint with predicate clause.
    coord.broadcastBreakpoint("main.cpp", 42, true, "i == 100 && rank == 0");
    
    bool foundCondBreak = false;
    for (int i = 0; i < spy.count(); ++i) {
        if (spy.at(i).at(1).toString().contains("-break-insert -c \"i == 100 && rank == 0\" \"main.cpp:42\"")) {
            foundCondBreak = true;
            break;
        }
    }
    
    // Assert that the -break-insert command included the exact condition.
    QVERIFY(foundCondBreak);

    // Verify sendDebuggerCommand wraps safe GDB commands in -interpreter-exec console and blocks injections.
    QVERIFY2(coord.metaObject()->indexOfSignal(
                 QMetaObject::normalizedSignature("debuggerConsoleOutput(int,QString,bool)")) >= 0,
             "IBackendCoordinator must expose debuggerConsoleOutput(int,QString,bool)");
    QSignalSpy consoleOutSpy(&coord, SIGNAL(debuggerConsoleOutput(int,QString,bool)));
    // Clear previous breakpoint commands before dispatching interactive CLI command.
    spy.clear();
    QVERIFY(QMetaObject::invokeMethod(&coord, "sendDebuggerCommand",
                                      Q_ARG(int, 0), Q_ARG(QString, QStringLiteral("info registers"))));
    // Track whether `-interpreter-exec console` wrapper was emitted to GDB stdin.
    bool wrappedConsoleCmd = false;
    for (int i = 0; i < spy.count(); ++i) {
        if (spy.at(i).at(1).toString().contains("-interpreter-exec console \"info registers\"")) {
            wrappedConsoleCmd = true;
        }
    }
    QVERIFY2(wrappedConsoleCmd, "sendDebuggerCommand must wrap CLI commands in -interpreter-exec console");

    // Verify shell-injection payloads are scrubbed/rejected before reaching GDB stdin.
    // Ensure zero MI traffic occurs when shell metacharacters (`;`, `|`, `` ` ``) are supplied.
    spy.clear();
    QVERIFY(QMetaObject::invokeMethod(&coord, "sendDebuggerCommand",
                                      Q_ARG(int, 0), Q_ARG(QString, QStringLiteral("print rank; rm -rf /"))));
    QCOMPARE(spy.count(), 0);
    // Confirm rejected shell-injection command reports `isError=true` on `debuggerConsoleOutput`.
    QVERIFY2(consoleOutSpy.count() >= 1 && consoleOutSpy.last().at(2).toBool() == true,
             "Rejected shell-injection command must emit debuggerConsoleOutput with isError=true");

    // Verify Hardware Data Watchpoint (-break-watch) creation and watchpoint-trigger stop parsing.
    QSignalSpy wpSpy(&coord, SIGNAL(watchpointHit(int,QString,QString,QString)));
    // Clear spy before arming hardware write watchpoint on `watchedCounter`.
    spy.clear();
    QVERIFY2(QMetaObject::invokeMethod(&coord, "setDataWatchpoint",
                                       Q_ARG(QString, QStringLiteral("watchedCounter")),
                                       Q_ARG(int, 0), Q_ARG(int, -1)),
             "Coordinator must expose invokable setDataWatchpoint");
    // Check that `-break-watch watchedCounter` MI command was dispatched to Rank 0.
    bool foundBreakWatch = false;
    for (int i = 0; i < spy.count(); ++i) {
        if (spy.at(i).at(1).toString().contains("-break-watch watchedCounter")) foundBreakWatch = true;
    }
    QVERIFY2(foundBreakWatch, "setDataWatchpoint(Write) must emit -break-watch watchedCounter");

    // Simulate GDB MI hardware watchpoint trigger stop packet and validate watchpointHit payload.
    // Verifies extraction of `wpt={exp="..."}` and `value={old="10",new="77"}` fields.
    coord.processGdbOutput(
        0, "*stopped,reason=\"watchpoint-trigger\",wpt={number=\"2\",exp=\"watchedCounter\"},"
           "value={old=\"10\",new=\"77\"},frame={addr=\"0x401234\",func=\"main\","
           "file=\"main.cpp\",fullname=\"/tmp/main.cpp\",line=\"25\"},thread-id=\"1\"\n");
    // Validate rank index, watched expression string, previous value, and updated value.
    QCOMPARE(wpSpy.count(), 1);
    QCOMPARE(wpSpy.first().at(0).toInt(), 0);
    QCOMPARE(wpSpy.first().at(1).toString(), QStringLiteral("watchedCounter"));
    QCOMPARE(wpSpy.first().at(2).toString(), QStringLiteral("10"));
    QCOMPARE(wpSpy.first().at(3).toString(), QStringLiteral("77"));
}

/**
 * @brief Tests background highlighting when variable values mutate between steps.
 */
void TestAdvancedFeatures::testValueChangeHighlighting() {
    GdbRankCoordinator coord;
    VariableTreeModel model(&coord, nullptr);
    
    // Initial JSON payload representing local variable value before step.
    QJsonArray initialVars;
    QJsonObject var1;
    var1["name"] = "my_var";
    var1["value"] = "10";
    var1["type"] = "int";
    initialVars.append(var1);
    
    model.onLocalsUpdated(0, 0, initialVars);
    
    // Query model index for variable value column (row 0, column 1).
    QModelIndex index = model.index(0, 1);
    QCOMPARE(model.data(index, Qt::DisplayRole).toString(), QString("10"));
    
    // Verify no change highlight exists on first load.
    QVariant bg = model.data(index, Qt::BackgroundRole);
    QVERIFY(bg.isNull() || !bg.isValid());
    
    // Trigger loadLocals to cache previous values for subsequent diffing.
    model.loadLocals(0);
    
    // Updated JSON payload with new value (10 -> 20).
    QJsonArray updatedVars;
    QJsonObject var1_updated;
    var1_updated["name"] = "my_var";
    var1_updated["value"] = "20";
    var1_updated["type"] = "int";
    updatedVars.append(var1_updated);
    
    model.onLocalsUpdated(0, 0, updatedVars);
    
    // Verify updated value in model.
    QModelIndex updatedIndex = model.index(0, 1);
    QCOMPARE(model.data(updatedIndex, Qt::DisplayRole).toString(), QString("20"));
    
    // Assert that model returned change highlight color (#f38ba8).
    QVariant newBg = model.data(updatedIndex, Qt::BackgroundRole);
    QVERIFY(newBg.isValid());
    QCOMPARE(newBg.value<QColor>().name(), QString("#f38ba8"));
}

void TestAdvancedFeatures::testPluginTypeQueryCoordinatorHelper() {
    GdbRankCoordinator coord;
    coord.initializeMockSession(1);
    coord.m_processes[0]->process = std::make_unique<QProcess>();
    coord.m_processes[0]->process->start(QStringLiteral("/bin/cat"));
    QVERIFY(coord.m_processes[0]->process->waitForStarted(2000));
    coord.m_processes[0]->state.currentState = gridlock::RankExecutionState::Stopped;

    QSignalSpy cmdSpy(&coord, &GdbRankCoordinator::commandSentToGdb);
    QSignalSpy typeSpy(&coord, &GdbRankCoordinator::pluginTypeReady);

    // 1. Successful tokenized type query parses complex type and automatically issues -var-delete cleanup.
    int tok = -1;
    QVERIFY(coord.requestPluginTypeQuery(0, QStringLiteral("field_vec"), &tok) == tok && tok > 0);
    QVERIFY(cmdSpy.count() == 1);
    const QString createCmd = cmdSpy.takeFirst().at(1).toString();
    const QString expectedVar = QStringLiteral("gl_plug_%1").arg(tok);
    QVERIFY(createCmd.contains(QStringLiteral("%1-var-create \"%2\" @ \"field_vec\"").arg(tok).arg(expectedVar)));

    coord.processGdbOutput(
        0, QStringLiteral("%1^done,name=\"%2\",numchild=\"1\",value=\"{...}\",type=\"std::vector<double, std::allocator<double> >\",thread-id=\"1\",has_more=\"0\"\n")
               .arg(tok).arg(expectedVar));
    QCOMPARE(typeSpy.count(), 1);
    const auto args = typeSpy.takeFirst();
    QCOMPARE(args.at(0).toInt(), 0);
    QCOMPARE(args.at(1).toInt(), tok);
    QCOMPARE(args.at(2).toBool(), true);
    QCOMPARE(args.at(3).toString(), QStringLiteral("std::vector<double, std::allocator<double> >"));

    // Verify automatic temporary varobj cleanup via -var-delete.
    QVERIFY(cmdSpy.count() == 1);
    QVERIFY(cmdSpy.takeFirst().at(1).toString().contains(QStringLiteral("-var-delete \"%1\"").arg(expectedVar)));

    // 2. Error response emits pluginTypeReady with ok=false and does not leak pending entries or issue -var-delete.
    int errTok = -1;
    QVERIFY(coord.requestPluginTypeQuery(0, QStringLiteral("missing_sym"), &errTok) == errTok && errTok > 0);
    cmdSpy.clear();
    coord.processGdbOutput(0, QStringLiteral("%1^error,msg=\"No symbol \\\"missing_sym\\\" in current context.\"\n").arg(errTok));
    QCOMPARE(typeSpy.count(), 1);
    const auto errArgs = typeSpy.takeFirst();
    QCOMPARE(errArgs.at(1).toInt(), errTok);
    QCOMPARE(errArgs.at(2).toBool(), false);
    QCOMPARE(cmdSpy.count(), 0);
}

void TestAdvancedFeatures::testElfEndbr64AndSubRspDecoding() {
    ElfBinaryInspector inspector;
    // Construct a minimal 64-bit ELF64 header + raw .text bytes? Instead, test via a small ELF64 file in QTemporaryDir.
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString elfPath = tmpDir.filePath(QStringLiteral("tiny_endbr64"));
    // Minimal ELF64 executable: 64-byte Ehdr + 56-byte Phdr + 64-byte Shdr (.text) + 9-byte code at offset 0xb8
    // Code: f3 0f 1e fa (endbr64), 48 83 ec 38 (sub rsp, 0x38), c3 (ret)
    QByteArray elf(0x100, '\0');
    auto writeU16 = [&](int off, quint16 v) { memcpy(elf.data() + off, &v, 2); };
    auto writeU32 = [&](int off, quint32 v) { memcpy(elf.data() + off, &v, 4); };
    auto writeU64 = [&](int off, quint64 v) { memcpy(elf.data() + off, &v, 8); };
    elf[0] = 0x7f; elf[1] = 'E'; elf[2] = 'L'; elf[3] = 'F';
    elf[4] = 2; elf[5] = 1; elf[6] = 1;
    writeU16(16, 2); writeU16(18, 62); writeU32(20, 1);
    writeU64(24, 0x401000ULL); writeU64(32, 64); writeU64(40, 120);
    writeU16(52, 64); writeU16(54, 56); writeU16(56, 1); writeU16(58, 64); writeU16(60, 1);
    // Phdr PT_LOAD at offset 64
    writeU32(64, 1); writeU32(68, 5);
    writeU64(72, 0); writeU64(80, 0x400000ULL); writeU64(88, 0x400000ULL);
    writeU64(96, 0x100); writeU64(104, 0x100); writeU64(112, 0x1000);
    // Shdr SHT_PROGBITS at offset 120
    writeU32(124, 1); writeU64(128, 6);
    writeU64(136, 0x401000ULL); writeU64(144, 0xc0); writeU64(152, 9);
    const unsigned char code[] = {0xf3, 0x0f, 0x1e, 0xfa, 0x48, 0x83, 0xec, 0x38, 0xc3};
    memcpy(elf.data() + 0xc0, code, sizeof(code));
    QFile f(elfPath);
    QVERIFY(f.open(QIODevice::WriteOnly));
    QCOMPARE(f.write(elf), elf.size());
    f.close();

    QVERIFY(inspector.loadFile(elfPath));
    // Force fallback decoder by marking m_patchedByteCount > 0 so objdump is bypassed.
    inspector.m_patchedByteCount = 9;
    const QString disasm = inspector.disassembleRange(0x401000ULL, 9);
    QVERIFY2(disasm.contains(QStringLiteral("endbr64")), qPrintable(disasm));
    QVERIFY2(disasm.contains(QStringLiteral("sub    rsp, 0x38")), qPrintable(disasm));
    QVERIFY2(disasm.contains(QStringLiteral("ret")), qPrintable(disasm));
}

void TestAdvancedFeatures::testDwarfStructLayoutAndCacheLines() {
    using namespace gridlock::core::hpc;

    // 1. Analyze struct with internal padding, cache-line straddle, and greedy packing savings.
    std::vector<StructFieldLayout> fields;
    StructFieldLayout f0; f0.name = QStringLiteral("active"); f0.typeName = QStringLiteral("uint8_t");
    f0.byteOffset = 0; f0.byteSize = 1; f0.alignment = 1;
    StructFieldLayout f1; f1.name = QStringLiteral("mass"); f1.typeName = QStringLiteral("double");
    f1.byteOffset = 8; f1.byteSize = 8; f1.alignment = 8;
    StructFieldLayout f2; f2.name = QStringLiteral("tag"); f2.typeName = QStringLiteral("uint16_t");
    f2.byteOffset = 16; f2.byteSize = 2; f2.alignment = 2;
    StructFieldLayout f3; f3.name = QStringLiteral("pad_vec"); f3.typeName = QStringLiteral("char[42]");
    f3.byteOffset = 18; f3.byteSize = 42; f3.alignment = 1;
    StructFieldLayout f4; f4.name = QStringLiteral("energy"); f4.typeName = QStringLiteral("double");
    f4.byteOffset = 60; f4.byteSize = 8; f4.alignment = 4;  // Straddles 64-byte boundary [60..67]
    StructFieldLayout f5; f5.name = QStringLiteral("flag2"); f5.typeName = QStringLiteral("uint8_t");
    f5.byteOffset = 68; f5.byteSize = 1; f5.alignment = 1;
    fields = {f0, f1, f2, f3, f4, f5};

    const auto report = DwarfStructLayoutAnalyzer::analyzeFromFields(QStringLiteral("HaloParticle"), fields, 72);
    QVERIFY(report.isValid());
    QCOMPARE(report.totalSize, static_cast<size_t>(72));
    QCOMPARE(report.naturalAlignment, static_cast<size_t>(8));
    QVERIFY(report.totalPaddingBytes >= 10U);  // 7-byte hole [1..7] + 3-byte tail [69..71]
    QVERIFY(report.wastedPercent > 10.0);
    QVERIFY(report.cacheLineCount >= 2U);
    bool hasStraddle = false;
    for (const auto& e : report.entries) {
        if (e.name == QStringLiteral("energy") && e.straddlesCacheLine) hasStraddle = true;
    }
    QVERIFY(hasStraddle);
    QVERIFY(report.hasFalseSharingRisk);
    QVERIFY2(report.packedSize < report.totalSize, "Greedy packing should shrink padded struct");
    QCOMPARE(report.bytesSaved, report.totalSize - report.packedSize);

    // 2. Parse realistic GDB `ptype /o` output with vptr, bitfields, and padding hole comments.
    const QString gdbOut = QStringLiteral(
        "/* offset      |    size */  type = struct Node {\n"
        "/*      0      |       8 */    int (**_vptr.Node)(void);\n"
        "/*      8      |       1 */    bool visited;\n"
        "/* XXX  3-byte hole      */\n"
        "/*     12: 0   |       4 */    unsigned int color : 3;\n"
        "/*     12: 3   |       4 */    unsigned int rank : 5;\n"
        "/*     16      |       8 */    double weight;\n"
        "                               /* total size (bytes):   24 */\n"
        "                             }\n");
    const auto parsed = DwarfStructLayoutAnalyzer::parseGdbPtypeOutput(QStringLiteral("Node"), gdbOut);
    QVERIFY(parsed.isValid());
    QCOMPARE(parsed.totalSize, static_cast<size_t>(24));
    std::vector<StructFieldLayout> nonHoles;
    for (const auto& e : parsed.entries) {
        if (!e.isPaddingHole) nonHoles.push_back(e);
    }
    QCOMPARE(nonHoles.size(), static_cast<size_t>(5));
    QVERIFY(nonHoles[0].isVptr);
    QVERIFY(nonHoles[2].isBitfield);
    QCOMPARE(nonHoles[2].bitOffset, 0);
    QCOMPARE(nonHoles[2].bitWidth, 3);
    QCOMPARE(nonHoles[3].bitOffset, 3);
    QCOMPARE(nonHoles[3].bitWidth, 5);
    QVERIFY(parsed.totalPaddingBytes >= 3U);

    // 3. Value decoding from raw little-endian bytes.
    QByteArray raw(24, '\0');
    raw[0] = static_cast<char>(42);
    const double dval = 3.5;
    std::memcpy(raw.data() + 8, &dval, sizeof(double));
    const uint32_t bfWord = (0x5U) | (0x12U << 3U);
    std::memcpy(raw.data() + 16, &bfWord, sizeof(uint32_t));
    QCOMPARE(DwarfStructLayoutAnalyzer::decodeFieldValue(f0, raw), QStringLiteral("42"));
    QCOMPARE(DwarfStructLayoutAnalyzer::decodeFieldValue(f1, raw), QStringLiteral("3.5"));
    StructFieldLayout bfField;
    bfField.name = QStringLiteral("rank"); bfField.typeName = QStringLiteral("unsigned int");
    bfField.byteOffset = 16; bfField.byteSize = 4; bfField.isBitfield = true;
    bfField.bitOffset = 3; bfField.bitWidth = 5;
    QCOMPARE(DwarfStructLayoutAnalyzer::decodeFieldValue(bfField, raw), QStringLiteral("18 (0x12)"));

    // 4. Typed cast expression parsing.
    QString typeName;
    uint64_t addr = 0;
    QVERIFY(DwarfStructLayoutAnalyzer::parseTypedCastExpression(QStringLiteral("(Particle*)0x00404000"), &typeName, &addr));
    QCOMPARE(typeName, QStringLiteral("Particle"));
    QCOMPARE(addr, 0x00404000ULL);

    QVERIFY(DwarfStructLayoutAnalyzer::parseTypedCastExpression(QStringLiteral("(const struct HaloCell *) 0x7fff1234"), &typeName, &addr));
    QCOMPARE(typeName, QStringLiteral("HaloCell"));
    QCOMPARE(addr, 0x7fff1234ULL);

    QVERIFY(!DwarfStructLayoutAnalyzer::parseTypedCastExpression(QStringLiteral("0x00404000"), &typeName, &addr));
}

void TestAdvancedFeatures::testParallelStackTrieAndRankSubGroups() {
    using namespace gridlock::core::hpc;

    auto mkFrame = [](int lvl, const QString& fn, const QString& file, int line, uint64_t addr) {
        StackFrameEntry f;
        f.level = lvl;
        f.function = fn;
        f.file = file;
        f.line = line;
        f.address = addr;
        return f;
    };

    ParallelStackTrie trie;
    // Ranks 0, 1, 2 at MPI_Barrier; Rank 3 straggler at halo_exchange (innermost at index 0, main at index 1).
    const QVector<StackFrameEntry> barrierStack = {
        mkFrame(0, QStringLiteral("MPI_Barrier"), QStringLiteral("/src/sim.cpp"), 120, 0x401200ULL),
        mkFrame(1, QStringLiteral("main"), QStringLiteral("/src/sim.cpp"), 42, 0x401000ULL)
    };
    const QVector<StackFrameEntry> stragglerStack = {
        mkFrame(0, QStringLiteral("halo_exchange"), QStringLiteral("/src/sim.cpp"), 88, 0x401100ULL),
        mkFrame(1, QStringLiteral("main"), QStringLiteral("/src/sim.cpp"), 42, 0x401000ULL)
    };

    trie.updateRankStack(0, barrierStack);
    trie.updateRankStack(1, barrierStack);
    trie.updateRankStack(2, barrierStack);
    trie.updateRankStack(3, stragglerStack);

    int totalRanks = 0;
    auto root = trie.buildMergedTree(&totalRanks);
    QCOMPARE(totalRanks, 4);
    QCOMPARE(root->children.size(), static_cast<size_t>(1));
    const auto mainNode = root->children[0];
    QCOMPARE(mainNode->function, QStringLiteral("main"));
    QCOMPARE(mainNode->ranks.size(), 4);
    QCOMPARE(mainNode->membershipRatio(totalRanks), 1.0);
    QVERIFY(!mainNode->isDiverged(totalRanks));
    QCOMPARE(mainNode->children.size(), static_cast<size_t>(2));
    // Sorted by descending rank count: MPI_Barrier [3/4] first, halo_exchange [1/4] second.
    QCOMPARE(mainNode->children[0]->function, QStringLiteral("MPI_Barrier"));
    QCOMPARE(mainNode->children[0]->ranks.size(), 3);
    QCOMPARE(mainNode->children[0]->formattedRankRanges(), QStringLiteral("0-2"));
    QVERIFY(mainNode->children[0]->isDiverged(totalRanks));
    QCOMPARE(mainNode->children[1]->function, QStringLiteral("halo_exchange"));
    QCOMPARE(mainNode->children[1]->ranks.size(), 1);
    QCOMPARE(mainNode->children[1]->formattedRankRanges(), QStringLiteral("3"));
    QCOMPARE(mainNode->children[1]->representativeRank, 3);

    // Grouping by FunctionOnly merges frames in the same function at different lines.
    const QVector<StackFrameEntry> altLineBarrier = {
        mkFrame(0, QStringLiteral("MPI_Barrier"), QStringLiteral("/src/sim.cpp"), 135, 0x401240ULL),
        mkFrame(1, QStringLiteral("main"), QStringLiteral("/src/sim.cpp"), 42, 0x401000ULL)
    };
    trie.updateRankStack(3, altLineBarrier);
    QCOMPARE(trie.buildMergedTree(&totalRanks)->children[0]->children.size(), static_cast<size_t>(2));
    trie.setGroupingMode(StackGroupingMode::FunctionOnly);
    QCOMPARE(trie.buildMergedTree(&totalRanks)->children[0]->children.size(), static_cast<size_t>(1));

    // Mid-session rank exit removes rank cleanly without crashes.
    trie.removeRank(3);
    trie.updateRankStack(2, {});
    QCOMPARE(trie.activeRankCount(), 2);
    auto afterExit = trie.buildMergedTree(&totalRanks);
    QCOMPARE(totalRanks, 2);
    QCOMPARE(afterExit->children[0]->formattedRankRanges(), QStringLiteral("0-1"));

    // Compact range formatting and subset parsing.
    const QSet<int> sampleRanks = {0, 2, 3, 4, 5, 7};
    QCOMPARE(ParallelStackTrie::formatRankRanges(sampleRanks), QStringLiteral("0, 2-5, 7"));
    QCOMPARE(ParallelStackTrie::parseRankSubset(QStringLiteral("0, 2-5, 7, 99, invalid"), 8), sampleRanks);

    // Dynamic Rank Sub-Group resolution across All, Root, Workers, Stopped, Diverged, Custom, and Exited.
    std::unordered_map<int, gridlock::RankState> states;
    for (int r = 0; r < 4; ++r) {
        gridlock::RankState st;
        st.rankId = r;
        st.currentState = (r == 3) ? gridlock::RankExecutionState::Exited : (r == 2 ? gridlock::RankExecutionState::Running : gridlock::RankExecutionState::Stopped);
        st.registers[16] = (r == 1) ? QStringLiteral("0x00401100") : QStringLiteral("0x00401200");
        states[r] = st;
    }
    QCOMPARE(RankSubGroupResolver::resolveRanks(RankSubGroupKind::AllRanks, 4, 0, states), (QSet<int>{0, 1, 2}));
    QCOMPARE(RankSubGroupResolver::resolveRanks(RankSubGroupKind::Root, 4, 0, states), (QSet<int>{0}));
    QCOMPARE(RankSubGroupResolver::resolveRanks(RankSubGroupKind::Workers, 4, 0, states), (QSet<int>{1, 2}));
    QCOMPARE(RankSubGroupResolver::resolveRanks(RankSubGroupKind::Stopped, 4, 0, states), (QSet<int>{0, 1}));
    QCOMPARE(RankSubGroupResolver::resolveRanks(RankSubGroupKind::Diverged, 4, 0, states), (QSet<int>{1}));
    QCOMPARE(RankSubGroupResolver::resolveRanks(RankSubGroupKind::Custom, 4, 0, states, QStringLiteral("0, 2, 3")), (QSet<int>{0, 2}));

    // Deterministic tie-breaking in Diverged majority selection (lexicographically smallest key wins ties).
    std::unordered_map<int, gridlock::RankState> tiedStates;
    for (int r = 0; r < 4; ++r) {
        gridlock::RankState st;
        st.rankId = r;
        st.currentState = gridlock::RankExecutionState::Stopped;
        st.registers[16] = (r < 2) ? QStringLiteral("0x00402000") : QStringLiteral("0x00401000");
        tiedStates[r] = st;
    }
    const QSet<int> firstTie = RankSubGroupResolver::resolveRanks(RankSubGroupKind::Diverged, 4, 0, tiedStates);
    QCOMPARE(firstTie, (QSet<int>{0, 1}));
    for (int trial = 0; trial < 8; ++trial) {
        QCOMPARE(RankSubGroupResolver::resolveRanks(RankSubGroupKind::Diverged, 4, 0, tiedStates), firstTie);
    }
}

void TestAdvancedFeatures::testOmpdInspectorAndRuntimeCollapsing() {
    using namespace gridlock::core::hpc;

    // 1. Clean graceful degradation when libompd.so is absent.
    OmpdInspector missingOmpd(QStringLiteral("/nonexistent/path/libompd.so"));
    QVERIFY(!missingOmpd.isOmpdLibraryAvailable());
    QVERIFY(missingOmpd.loadedLibraryPath().isEmpty());
    QVERIFY(missingOmpd.availabilitySummary().contains(QStringLiteral("fallback"), Qt::CaseInsensitive));

    // 2. OpenMP runtime frame classification preserves outlined user functions and hides runtime boilerplate.
    QVERIFY(OmpdInspector::isOpenMpRuntimeFrame(QStringLiteral("GOMP_parallel")));
    QVERIFY(OmpdInspector::isOpenMpRuntimeFrame(QStringLiteral("__kmp_fork_call")));
    QVERIFY(OmpdInspector::isOpenMpRuntimeFrame(QStringLiteral("__kmpc_barrier")));
    QVERIFY(OmpdInspector::isOpenMpRuntimeFrame(QStringLiteral("ompc_barrier")));
    QVERIFY(!OmpdInspector::isOpenMpRuntimeFrame(QStringLiteral("stencil_omp._omp_fn.0")));
    QVERIFY(!OmpdInspector::isOpenMpRuntimeFrame(QStringLiteral("main")));

    auto mkFrame = [](int lvl, const QString& fn, const QString& file, int line, uint64_t addr) {
        StackFrameEntry f;
        f.level = lvl; f.function = fn; f.file = file; f.line = line; f.address = addr;
        return f;
    };

    // 3. Contiguous runtime frame collapsing.
    const QVector<StackFrameEntry> raw = {
        mkFrame(0, QStringLiteral("gomp_team_barrier_wait_end"), QStringLiteral("bar.c"), 92, 0x7f0010ULL),
        mkFrame(1, QStringLiteral("GOMP_barrier"), QStringLiteral("barrier.c"), 41, 0x7f0020ULL),
        mkFrame(2, QStringLiteral("stencil_omp._omp_fn.0"), QStringLiteral("/src/stencil_omp.f90"), 51, 0x401200ULL),
        mkFrame(3, QStringLiteral("__kmp_fork_call"), QStringLiteral("kmp_runtime.cpp"), 210, 0x7f0100ULL),
        mkFrame(4, QStringLiteral("main"), QStringLiteral("/src/stencil_omp.f90"), 20, 0x401000ULL)
    };
    int collapsedCount = 0;
    const auto collapsed = OmpdInspector::collapseRuntimeFrames(raw, &collapsedCount);
    QCOMPARE(collapsedCount, 3);
    QCOMPARE(collapsed.size(), 4);
    QVERIFY(collapsed[0].function.contains(QStringLiteral("2 OpenMP runtime frames collapsed")));
    QCOMPARE(collapsed[1].function, QStringLiteral("stencil_omp._omp_fn.0"));
    QVERIFY(collapsed[2].function.contains(QStringLiteral("1 OpenMP runtime frame collapsed")));
    QCOMPARE(collapsed[3].function, QStringLiteral("main"));

    // 4. Barrier classification from unwound frames.
    QString barrierLabel;
    QCOMPARE(OmpdInspector::classifyBarrierFromFrames(raw, &barrierLabel), OmpBarrierState::ExplicitBarrier);
    QVERIFY(barrierLabel.contains(QStringLiteral("Explicit Barrier")));

    // 5. Fallback debugger-thread inspection with task creation backtrace linking.
    QVector<ThreadEntry> threads;
    ThreadEntry t1; t1.threadId = 1; t1.name = QStringLiteral("Thread 1 (LWP 1001)"); t1.isCurrent = true;
    ThreadEntry t2; t2.threadId = 2; t2.name = QStringLiteral("Thread 2 (LWP 1002)");
    threads = {t1, t2};

    QHash<int, QVector<StackFrameEntry>> stacks;
    stacks[1] = raw;
    stacks[2] = {
        mkFrame(0, QStringLiteral("compute_block._omp_task.0"), QStringLiteral("/src/tasks.cpp"), 70, 0x401400ULL),
        mkFrame(1, QStringLiteral("GOMP_task"), QStringLiteral("task.c"), 300, 0x7f0300ULL),
        mkFrame(2, QStringLiteral("stencil_omp._omp_fn.0"), QStringLiteral("/src/stencil_omp.f90"), 55, 0x401250ULL)
    };

    const auto fallbackSnap = missingOmpd.inspectFromDebuggerThreads(threads, stacks);
    QVERIFY(!fallbackSnap.ompdLibraryLoaded);
    QVERIFY(fallbackSnap.hasOpenmpRuntime);
    QCOMPARE(fallbackSnap.backendMode, QStringLiteral("gdb-fallback"));
    QCOMPARE(fallbackSnap.totalOmpThreads(), 2);
    QCOMPARE(fallbackSnap.totalBarrierWaiters(), 1);
    QCOMPARE(fallbackSnap.tasks.size(), 1);
    QCOMPARE(fallbackSnap.tasks[0].creationBacktrace.size(), 1);
    QCOMPARE(fallbackSnap.tasks[0].creationBacktrace[0].function, QStringLiteral("stencil_omp._omp_fn.0"));

    // 5b. Pure MPI / non-OpenMP binary with PMIx/libevent background pthreads must NOT synthesize OpenMP regions.
    QVector<ThreadEntry> mpiThreads;
    ThreadEntry mt1; mt1.threadId = 1; mt1.name = QStringLiteral("Thread 1 (LWP 4001)"); mt1.isCurrent = true;
    mt1.topFrameSummary = QStringLiteral("main at inspection_demo.cpp:14");
    ThreadEntry mt2; mt2.threadId = 2; mt2.name = QStringLiteral("Thread 2 (LWP 4002)");
    mt2.topFrameSummary = QStringLiteral("__syscall_cancel_arch");
    ThreadEntry mt3; mt3.threadId = 4; mt3.name = QStringLiteral("Thread 4 (LWP 4004)");
    mt3.topFrameSummary = QStringLiteral("__syscall_cancel_arch");
    mpiThreads = {mt1, mt2, mt3};

    QHash<int, QVector<StackFrameEntry>> mpiStacks;
    mpiStacks[1] = {mkFrame(0, QStringLiteral("main"), QStringLiteral("/src/inspection_demo.cpp"), 14, 0x400507ULL)};
    mpiStacks[2] = {mkFrame(0, QStringLiteral("__syscall_cancel_arch"), QString(), 0, 0x7ffff7a01000ULL),
                    mkFrame(1, QStringLiteral("epoll_wait"), QString(), 0, 0x7ffff7a02000ULL)};
    mpiStacks[4] = {mkFrame(0, QStringLiteral("__syscall_cancel_arch"), QString(), 0, 0x7ffff7a01000ULL)};

    const QStringList nonOmpLibs = {QStringLiteral("/usr/lib64/openmpi/lib/libmpi.so.40"),
                                    QStringLiteral("/usr/lib64/libpmix.so.2"),
                                    QStringLiteral("/usr/lib64/libevent_core-2.1.so.7")};
    QVERIFY(!OmpdInspector::hasOpenMpLibrary(nonOmpLibs));
    QVERIFY(OmpdInspector::hasOpenMpLibrary({QStringLiteral("/usr/lib64/libgomp.so.1")}));
    QVERIFY(OmpdInspector::hasOpenMpLibrary({QStringLiteral("/usr/lib/x86_64-linux-gnu/libomp.so.5")}));
    QVERIFY(OmpdInspector::hasOpenMpLibrary({QStringLiteral("/opt/intel/lib/libiomp5.so")}));

    const auto pureMpiSnap = missingOmpd.inspectFromDebuggerThreads(mpiThreads, mpiStacks, false, nonOmpLibs);
    QVERIFY(!pureMpiSnap.hasOpenmpRuntime);
    QVERIFY(pureMpiSnap.regions.isEmpty());
    QVERIFY(pureMpiSnap.tasks.isEmpty());
    QCOMPARE(pureMpiSnap.totalOmpThreads(), 0);
    QVERIFY(pureMpiSnap.statusMessage.contains(QStringLiteral("No OpenMP runtime"), Qt::CaseInsensitive));

    // 5c. Genuine OpenMP binary with libgomp.so.1 loaded synthesizes regions even if threads are paused outside runtime frames.
    const auto ompLibSnap = missingOmpd.inspectFromDebuggerThreads(
        mpiThreads, mpiStacks, false, {QStringLiteral("/usr/lib64/libgomp.so.1")});
    QVERIFY(ompLibSnap.hasOpenmpRuntime);
    QVERIFY(!ompLibSnap.regions.isEmpty());
    QCOMPARE(ompLibSnap.totalOmpThreads(), 3);

    // 6. Structured OMPD JSON snapshot parsing with nested task lineage.
    const QByteArray mockOmpdJson = R"({
      "api_version": 201811,
      "status": "libompd active",
      "regions": [{
        "id": 1, "name": "stencil_omp._omp_fn.0", "location": "stencil_omp.f90:42",
        "teams": [{
          "team_id": 10, "parallel_level": 1,
          "threads": [
            {"debugger_tid": 1, "os_tid": 2001, "omp_thread_num": 0, "is_master": true, "barrier": "explicit barrier", "function": "stencil_omp._omp_fn.0", "file": "stencil_omp.f90", "line": 58},
            {"debugger_tid": 2, "os_tid": 2002, "omp_thread_num": 1, "is_master": false, "barrier": "reduction wait", "function": "stencil_omp._omp_fn.0", "file": "stencil_omp.f90", "line": 59}
          ]
        }]
      }],
      "tasks": [{
        "task_id": 42, "parent_task_id": 7, "omp_thread_num": 1, "state": "suspended", "label": "omp task halo_tile",
        "creation_backtrace": [
          {"function": "spawn_halo_tasks", "file": "halo.cpp", "line": 94, "address": "0x402100"}
        ]
      }]
    })";
    const auto parsedSnap = OmpdInspector::parseStructuredOmpdJson(mockOmpdJson, true);
    QVERIFY(parsedSnap.ompdLibraryLoaded);
    QCOMPARE(parsedSnap.ompdApiVersion, 201811ULL);
    QCOMPARE(parsedSnap.totalOmpThreads(), 2);
    QCOMPARE(parsedSnap.totalBarrierWaiters(), 2);
    QCOMPARE(parsedSnap.tasks.size(), 1);
    QCOMPARE(parsedSnap.tasks[0].taskId, 42ULL);
    QCOMPARE(parsedSnap.tasks[0].parentTaskId, 7ULL);
    QCOMPARE(parsedSnap.tasks[0].creationBacktrace.size(), 1);
    QCOMPARE(parsedSnap.tasks[0].creationBacktrace[0].line, 94);
}

QTEST_MAIN(TestAdvancedFeatures)
