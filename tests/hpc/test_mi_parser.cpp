/**
 * @file test_mi_parser.cpp
 * @brief Unit tests for GDB/MI output record formatting in GdbConsoleWidget.
 *
 * Verifies stream record filtering (~ console, @ target, & log), result/async
 * record suppression, escaped string unescaping, and raw stream tracing modes.
 */

#include <QElapsedTimer>
#include <QFile>
#include <QObject>
#include <QString>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "../../src/core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "../../src/core/hpc/gdb/GdbMiParser.hpp"
#include "../../src/core/hpc/gdb/GdbMiTranscriptRecorder.hpp"
#include "../../src/core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../src/core/hpc/system/HpcIpcCleaner.hpp"
#include "../../src/core/hpc/gdb/LanguageExpressionHelper.hpp"
#include "../../src/ui/widgets/console/GdbConsoleWidget.hpp"
#include "../../src/ui/dialogs/debugger/SignalCatchpointDialog.hpp"
#include "../../src/ui/dialogs/plotter/ArrayPlotDialog.hpp"
#include "../../src/ui/views/disassembly/DisassemblyView.hpp"
#include "../../src/ui/views/mpi/ServerRackView.hpp"
#include "../../src/ui/widgets/mpi/DifferentialGrid.hpp"
#include "../../src/ui/widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../../src/ui/widgets/mpi/MpiNetworkLogWidget.hpp"

using namespace gridlock::ui;

/**
 * @class TestMiParser
 * @brief Test suite validating GdbConsoleWidget MI log formatting and filtering rules.
 */
class TestMiParser : public QObject {
    Q_OBJECT

private slots:
    /**
     * @brief Verifies formatting of valid stream records (~ console, @ target, & log).
     */
    void testValidStreamRecords() {
        // ~ console record
        QString result1 = GdbConsoleWidget::formatLogEntry(0, "~\"hello\\n\"", false, false);
        QCOMPARE(result1, QString("hello"));

        // @ target record
        QString result2 = GdbConsoleWidget::formatLogEntry(0, "@\"target info\\t\"", false, false);
        QCOMPARE(result2, QString("target info"));

        // & log record
        QString result3 = GdbConsoleWidget::formatLogEntry(0, "&\"log data\"", false, false);
        QCOMPARE(result3, QString("log data"));
    }

    /**
     * @brief Verifies suppression of raw result and async notifications in clean log mode.
     */
    void testInvalidRecordsSuppressed() {
        // ^ result record
        QString result1 = GdbConsoleWidget::formatLogEntry(0, "^done,value=\"0\"", false, false);
        QVERIFY(result1.isEmpty());

        // * async record
        QString result2 = GdbConsoleWidget::formatLogEntry(0, "*stopped,reason=\"exited\"", false, false);
        QVERIFY(result2.isEmpty());

        // = async record
        QString result3 = GdbConsoleWidget::formatLogEntry(0, "=thread-exited", false, false);
        QVERIFY(result3.isEmpty());

        // + async record
        QString result4 = GdbConsoleWidget::formatLogEntry(0, "+download", false, false);
        QVERIFY(result4.isEmpty());

        // Input strings should be suppressed if not showing raw
        QString result5 = GdbConsoleWidget::formatLogEntry(0, "-exec-continue", true, false);
        QVERIFY(result5.isEmpty());
    }

    /**
     * @brief Verifies unescaping of nested quotes, commas, and edge-case log strings.
     */
    void testMaxValueSizeEdgeCase() {
        // Embedded quotes and commas in an error log
        QString errStr = "&\"warning: value requires 140000 bytes, which is more than max-value-size\\n\"";
        QString result = GdbConsoleWidget::formatLogEntry(0, errStr, false, false);
        QCOMPARE(result, QString("warning: value requires 140000 bytes, which is more than max-value-size"));

        // Another variant of error parsing with escaped quotes
        QString complexStr = "~\"value=\\\"embedded\\\", more data\\n\"";
        QString result2 = GdbConsoleWidget::formatLogEntry(0, complexStr, false, false);
        QCOMPARE(result2, QString("value=\"embedded\", more data"));
    }

    /**
     * @brief Verifies prefix tagging when raw input and output logging is enabled.
     */
    void testShowRawToggle() {
        QString inputRaw = GdbConsoleWidget::formatLogEntry(1, "-exec-continue", true, true);
        QCOMPARE(inputRaw, QString("[GDB IN Rank 1]: -exec-continue"));

        QString outputRaw = GdbConsoleWidget::formatLogEntry(2, "^done", false, true);
        QCOMPARE(outputRaw, QString("[GDB OUT Rank 2]: ^done"));
    }

    /**
     * @brief Verifies Fortran vs C/C++ language detection, 1-based slicing, GDB type/bounds parsing,
     *        and column-major vs row-major linear indexing.
     */
    void testFortranLanguageSlicingAndColumnMajorHelpers() {
        using namespace gridlock;

        // 1. Language detection from -gdb-show language and filename fallback.
        QCOMPARE(detectSourceLanguageFromGdbShow(QStringLiteral("fortran")), SourceLanguage::Fortran);
        QCOMPARE(detectSourceLanguageFromGdbShow(QStringLiteral("c++")), SourceLanguage::Cpp);
        QCOMPARE(detectSourceLanguageFromGdbShow(QStringLiteral("c")), SourceLanguage::C);
        QCOMPARE(detectSourceLanguageFromGdbShow(QStringLiteral("auto"), QStringLiteral("/work/heat_solver.f90")),
                 SourceLanguage::Fortran);
        QCOMPARE(detectSourceLanguageFromGdbShow(QStringLiteral("auto"), QStringLiteral("/work/kernel.F90")),
                 SourceLanguage::Fortran);
        QCOMPARE(detectSourceLanguageFromGdbShow(QStringLiteral("auto"), QStringLiteral("/work/mesh.cpp")),
                 SourceLanguage::Cpp);
        QCOMPARE(detectSourceLanguageFromGdbShow(QStringLiteral("The current source language is \"auto; currently fortran\".")),
                 SourceLanguage::Fortran);

        // 2. Fortran 1-based slice expression generation vs C/C++ 0-based slicing.
        QCOMPARE(formatArraySliceExpression(QStringLiteral("vec"), 0, 16, SourceLanguage::Fortran),
                 QStringLiteral("vec(1:16)"));
        QCOMPARE(formatArraySliceExpression(QStringLiteral("vec"), 0, 8, SourceLanguage::Fortran, 2),
                 QStringLiteral("vec(1:15:2)"));
        QCOMPARE(format2DArraySliceExpression(QStringLiteral("mat"), 1, 4, 0, 4, SourceLanguage::Fortran),
                 QStringLiteral("mat(2:5, 1:4)"));
        QCOMPARE(formatArraySliceExpression(QStringLiteral("vec"), 0, 16, SourceLanguage::Cpp),
                 QStringLiteral("vec[0]@16"));
        QCOMPARE(formatArraySliceExpression(QStringLiteral("vec"), 0, 8, SourceLanguage::C, 2),
                 QStringLiteral("vec[0:16:2]"));
        QCOMPARE(formatArrayBaseAddressExpression(QStringLiteral("field"), SourceLanguage::Fortran),
                 QStringLiteral("&(field)"));
        QCOMPARE(formatArrayBaseAddressExpression(QStringLiteral("field"), SourceLanguage::Cpp),
                 QStringLiteral("&(field)[0]"));

        // 3. Fortran GDB type & bounds parsing (default 1-based and explicit lower bounds).
        const auto t1 = parseFortranArrayType(QStringLiteral("real(kind=8) (3,4)"));
        QVERIFY(t1.isFortranArray);
        QCOMPARE(t1.elementType, QStringLiteral("real(kind=8)"));
        QCOMPARE(t1.dims.size(), 2);
        QCOMPARE(t1.dims[0].lowerBound, 1);
        QCOMPARE(t1.dims[0].upperBound, 3);
        QCOMPARE(t1.dims[1].lowerBound, 1);
        QCOMPARE(t1.dims[1].upperBound, 4);
        QCOMPARE(t1.totalElements(), uint64_t{12});

        const auto t2 = parseFortranArrayType(QStringLiteral("integer(kind=4) (0:2, 1:4)"));
        QVERIFY(t2.isFortranArray);
        QCOMPARE(t2.elementType, QStringLiteral("integer(kind=4)"));
        QCOMPARE(t2.dims.size(), 2);
        QCOMPARE(t2.dims[0].lowerBound, 0);
        QCOMPARE(t2.dims[0].upperBound, 2);
        QCOMPARE(t2.dims[0].extent(), 3);
        QCOMPARE(t2.dims[1].lowerBound, 1);
        QCOMPARE(t2.dims[1].upperBound, 4);
        QCOMPARE(t2.dims[1].extent(), 4);
        QCOMPARE(t2.totalElements(), uint64_t{12});

        // 4. Column-major vs row-major N-D element lookup.
        // 3x4 matrix at (row=2, col=1): Fortran col-major = 2 + 1*3 = 5; C row-major = 2*4 + 1 = 9.
        QCOMPARE(computeColumnMajorLinearIndex({2, 1}, {3, 4}), uint64_t{5});
        QCOMPARE(computeRowMajorLinearIndex({2, 1}, {3, 4}), uint64_t{9});
        // 3D (2, 3, 4) at (1, 2, 1): Fortran = 1 + 2*2 + 1*(2*3) = 11; C = 1*(3*4) + 2*4 + 1 = 21.
        QCOMPARE(computeColumnMajorLinearIndex({1, 2, 1}, {2, 3, 4}), uint64_t{11});
        QCOMPARE(computeRowMajorLinearIndex({1, 2, 1}, {2, 3, 4}), uint64_t{21});

        // 5. Fortran 1D and 2D slice suffix parsing.
        QString base;
        int off = 0, cnt = 0, str = 1, rows = 0, cols = 0;
        QVERIFY(parseFortranSliceSuffix(QStringLiteral("arr(2:9:2)"), &base, &off, &cnt, &str, &rows, &cols));
        QCOMPARE(base, QStringLiteral("arr"));
        QCOMPARE(off, 1);
        QCOMPARE(cnt, 4);
        QCOMPARE(str, 2);

        QVERIFY(parseFortranSliceSuffix(QStringLiteral("mat(2:5, 1:4)"), &base, &off, &cnt, &str, &rows, &cols));
        QCOMPARE(base, QStringLiteral("mat"));
        QCOMPARE(rows, 4);
        QCOMPARE(cols, 4);
    }

    /**
     * @brief Verifies balanced-brace / quote-aware GDB/MI3 tuple scanning across nested pretty-printed
     *        locals, multi-arg *stopped frames, and malformed/truncated inputs.
     */
    void testBalancedMiTupleAndFrameScanner() {
        using namespace gridlock::mi;

        // 1. Nested pretty-printed std::vector, std::map, brace-quoted strings, and Fortran derived types.
        const QString varsLine = QStringLiteral(
            "201^done,variables=["
            "{name=\"vec\",type=\"std::vector<int>\",value=\"std::vector of length 3, capacity 4 = {10, 20, 30}\"},"
            "{name=\"m\",type=\"std::map<int, Point>\",value=\"std::map with 2 elements = {[1] = {x = 2}, [3] = {x = 4}}\"},"
            "{name=\"msg\",type=\"const char *\",value=\"\\\"hello {world}\\\"\"},"
            "{name=\"grid\",type=\"Type grid_t\",value=\"( nx = 4, ny = 6, origin = ( 0.0, 0.0 ) )\"}"
            "]");
        bool hasList = false;
        const QString body = extractMiListBody(varsLine, QStringLiteral("variables=["), &hasList);
        QVERIFY(hasList);
        const QVector<QString> tuples = extractTopLevelMiTuples(body);
        QCOMPARE(tuples.size(), 4);

        const auto f0 = parseMiTupleFields(tuples[0]);
        QCOMPARE(f0.value(QStringLiteral("name")), QStringLiteral("vec"));
        QCOMPARE(f0.value(QStringLiteral("type")), QStringLiteral("std::vector<int>"));
        QCOMPARE(f0.value(QStringLiteral("value")), QStringLiteral("std::vector of length 3, capacity 4 = {10, 20, 30}"));

        const auto f1 = parseMiTupleFields(tuples[1]);
        QCOMPARE(f1.value(QStringLiteral("name")), QStringLiteral("m"));
        QCOMPARE(f1.value(QStringLiteral("value")), QStringLiteral("std::map with 2 elements = {[1] = {x = 2}, [3] = {x = 4}}"));

        const auto f2 = parseMiTupleFields(tuples[2]);
        QCOMPARE(f2.value(QStringLiteral("name")), QStringLiteral("msg"));
        QCOMPARE(f2.value(QStringLiteral("value")), QStringLiteral("\"hello {world}\""));

        const auto f3 = parseMiTupleFields(tuples[3]);
        QCOMPARE(f3.value(QStringLiteral("name")), QStringLiteral("grid"));
        QCOMPARE(f3.value(QStringLiteral("value")), QStringLiteral("( nx = 4, ny = 6, origin = ( 0.0, 0.0 ) )"));

        // 2. *stopped frame with nested args=[{...}] BEFORE func, file, fullname, line, addr.
        const QString stopLine = QStringLiteral(
            "*stopped,reason=\"breakpoint-hit\",frame={"
            "args=[{name=\"v\",value=\"{1, 2, 3}\"},{name=\"tag\",value=\"\\\"a}b\\\"\"}],"
            "addr=\"0x401234\",func=\"jacobi_step\",file=\"solver.f90\",fullname=\"/work/solver.f90\",line=\"42\"},thread-id=\"1\"");
        bool hasFrame = false;
        const QString frameBody = extractMiTupleBody(stopLine, QStringLiteral("frame={"), &hasFrame);
        QVERIFY(hasFrame);
        const auto ff = parseMiTupleFields(frameBody);
        QCOMPARE(ff.value(QStringLiteral("addr")), QStringLiteral("0x401234"));
        QCOMPARE(ff.value(QStringLiteral("func")), QStringLiteral("jacobi_step"));
        QCOMPARE(ff.value(QStringLiteral("fullname")), QStringLiteral("/work/solver.f90"));
        QCOMPARE(ff.value(QStringLiteral("line")), QStringLiteral("42"));
        QVERIFY(!ff.contains(QStringLiteral("name")));  // Inner args fields must never leak to top-level frame fields.

        // 3. Malformed/truncated brace and quote inputs terminate safely in linear time.
        bool okTrunc = true;
        QVERIFY(extractMiListBody(QStringLiteral("201^done,variables=[{name=\"a\",value=\"{1, 2"), QStringLiteral("variables=["), &okTrunc).isEmpty());
        QVERIFY(!okTrunc);
        const QVector<QString> partialTuples = extractTopLevelMiTuples(QStringLiteral("{name=\"ok\",value=\"7\"},{name=\"bad\",value=\"unclosed {brace"));
        QCOMPARE(partialTuples.size(), 1);
        QCOMPARE(parseMiTupleFields(partialTuples[0]).value(QStringLiteral("name")), QStringLiteral("ok"));
        const auto unterminatedFields = parseMiTupleFields(QStringLiteral("name=\"x\",value=\"dangling\\"));
        QCOMPARE(unterminatedFields.value(QStringLiteral("name")), QStringLiteral("x"));
        QVERIFY(!unterminatedFields.contains(QStringLiteral("value")));
    }

    void testGdbMiTranscriptRecorderAndSanitizer() {
        using gridlock::core::GdbMiTranscriptRecorder;
        GdbMiTranscriptRecorder::SanitizeContext ctx;
        ctx.homeDir = QStringLiteral("/home/alice");
        ctx.userName = QStringLiteral("alice");
        ctx.hostName = QStringLiteral("hpc-node04");

        // 1. Deterministic redaction preserves valid GDB/MI syntax, types, addresses, and error codes.
        const QString rawStop = QStringLiteral(
            "*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401234\",func=\"solve\","
            "fullname=\"/home/alice/mpi_app/solver.f90\",line=\"42\"},host=\"alice@hpc-node04\"");
        const QString sanStop = GdbMiTranscriptRecorder::sanitizeLine(rawStop, ctx);
        QVERIFY(!sanStop.contains(QStringLiteral("alice")));
        QVERIFY(!sanStop.contains(QStringLiteral("hpc-node04")));
        QVERIFY(sanStop.contains(QStringLiteral("/home/<USER>/mpi_app/solver.f90")));
        QVERIFY(sanStop.contains(QStringLiteral("<USER>@<HOST>")));
        bool hasFrame = false;
        const auto frameFields = gridlock::mi::parseMiTupleFields(
            gridlock::mi::extractMiTupleBody(sanStop, QStringLiteral("frame={"), &hasFrame));
        QVERIFY(hasFrame);
        QCOMPARE(frameFields.value(QStringLiteral("addr")), QStringLiteral("0x401234"));
        QCOMPARE(frameFields.value(QStringLiteral("fullname")), QStringLiteral("/home/<USER>/mpi_app/solver.f90"));
        QCOMPARE(frameFields.value(QStringLiteral("line")), QStringLiteral("42"));

        // Environment variable values in -gdb-set environment and console set environment are redacted.
        QCOMPARE(GdbMiTranscriptRecorder::sanitizeLine(
                     QStringLiteral("42-gdb-set environment SECRET_TOKEN=ghp_supersecret123"), ctx),
                 QStringLiteral("42-gdb-set environment SECRET_TOKEN=<REDACTED>"));
        QCOMPARE(GdbMiTranscriptRecorder::sanitizeLine(
                     QStringLiteral("-gdb-set environment API_KEY my_private_key"), ctx),
                 QStringLiteral("-gdb-set environment API_KEY <REDACTED>"));
        QVERIFY(GdbMiTranscriptRecorder::sanitizeLine(
                    QStringLiteral("-interpreter-exec console \"set environment DB_PASS=hunter2\""), ctx)
                    .contains(QStringLiteral("set environment DB_PASS=<REDACTED>")));
        QVERIFY(GdbMiTranscriptRecorder::sanitizeLine(QStringLiteral("/work/bob/proj/a.cpp"), ctx)
                    .contains(QStringLiteral("/work/<USER>/proj/a.cpp")));

        // 2. Ring-buffer line-count and byte-size eviction keeps only the newest entries.
        GdbMiTranscriptRecorder rec(3u, 4096u);
        rec.setMpiLauncherMode(QStringLiteral("mpi:mpirun (ranks=2)"));
        rec.record(0, false, QStringLiteral("~\"GNU gdb (GDB) 15.2\\n\""));
        rec.record(0, true, QStringLiteral("-gdb-set environment TOKEN=abc123"));
        rec.record(0, false, rawStop);
        rec.record(1, true, QStringLiteral("-stack-list-variables --all-values"));
        QCOMPARE(rec.entryCount(), size_t{3u});

        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        const QString outPath = tmpDir.filePath(QStringLiteral("trace.mi.log"));
        QString err;
        QVERIFY2(rec.exportToFile(outPath, &err, ctx), qPrintable(err));
        QFile f(outPath);
        QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
        const QString exported = QString::fromUtf8(f.readAll());
        QVERIFY(exported.contains(QStringLiteral("# GridLock Sanitized GDB/MI Session Trace")));
        QVERIFY(exported.contains(QStringLiteral("# GDB Version: GNU gdb (GDB) 15.2")));
        QVERIFY(exported.contains(QStringLiteral("# MPI Launcher Mode: mpi:mpirun (ranks=2)")));
        QVERIFY(exported.contains(QStringLiteral("[rank 0] -> -gdb-set environment TOKEN=<REDACTED>")));
        QVERIFY(exported.contains(QStringLiteral("[rank 1] -> -stack-list-variables --all-values")));
        QVERIFY(!exported.contains(QStringLiteral("alice")));
        QVERIFY(!exported.contains(QStringLiteral("hpc-node04")));
        QVERIFY(!exported.contains(QStringLiteral("abc123")));

        // Byte-size cap eviction works independently of line count.
        rec.setMaxLimits(100u, 180u);
        for (int i = 0; i < 10; ++i) {
            rec.record(0, false, QStringLiteral("^done,seq=\"%1\",pad=\"0123456789abcdef\"").arg(i));
        }
        QVERIFY(rec.totalBytes() <= 180u && rec.entryCount() >= 1u && rec.entryCount() < 10u);
    }

    void testHpcFifoSweepHostfileGuardAndPsm3ShmCleanup() {
        using gridlock::core::HpcIpcCleaner;

        // 1. Dead-PID gridlock_mi_* directories are swept while live-PID (getpid()) directories remain untouched.
        QTemporaryDir fifoSandbox;
        QVERIFY(fifoSandbox.isValid());
        const pid_t selfPid = ::getpid();
        // Pick an unused dead PID verified with kill(pid, 0) == -1 && errno == ESRCH.
        pid_t deadPid = 4194300;
        while (deadPid > 100000 && (::kill(deadPid, 0) == 0 || errno != ESRCH)) {
            --deadPid;
        }
        QVERIFY(::kill(deadPid, 0) == -1 && errno == ESRCH);

        const QString deadDir = fifoSandbox.filePath(QStringLiteral("gridlock_mi_%1_1").arg(deadPid));
        const QString liveDir = fifoSandbox.filePath(QStringLiteral("gridlock_mi_%1_2").arg(selfPid));
        const QString unrelatedDir = fifoSandbox.filePath(QStringLiteral("other_tmp_dir"));
        QVERIFY(QDir().mkpath(deadDir) && QDir().mkpath(liveDir) && QDir().mkpath(unrelatedDir));
        { QFile f(deadDir + QStringLiteral("/r0.in")); QVERIFY(f.open(QIODevice::WriteOnly)); f.write("stale"); }

        const auto sweep = HpcIpcCleaner::sweepStaleFifoDirectories(fifoSandbox.path(), selfPid);
        QCOMPARE(sweep.removedDirs, 1);
        QCOMPARE(sweep.preservedLiveDirs, 1);
        QVERIFY(!QDir(deadDir).exists());
        QVERIFY(QDir(liveDir).exists());
        QVERIFY(QDir(unrelatedDir).exists());

        // 2. Hostfile analyzer distinguishes local-only vs. multi-node hostfiles cleanly.
        const auto localOnly = HpcIpcCleaner::analyzeHostfileContent(
            QStringLiteral("# comment\nlocalhost slots=4\n127.0.0.1:2\n::1\nlogin01.cluster.local slots=2\n"),
            QStringLiteral("login01.cluster.local"));
        QVERIFY(!localOnly.hasRemoteHosts);
        QVERIFY(localOnly.remoteHosts.isEmpty());
        QCOMPARE(localOnly.localHosts.size(), 4);

        const auto multiNode = HpcIpcCleaner::analyzeHostfileContent(
            QStringLiteral("localhost slots=2\ncompute-node-02 slots=4 # remote rack\ncompute-node-03:4\n"),
            QStringLiteral("login01"));
        QVERIFY(multiNode.hasRemoteHosts);
        QCOMPARE(multiNode.remoteHosts, (QStringList{QStringLiteral("compute-node-02"), QStringLiteral("compute-node-03:4")}));
        QCOMPARE(HpcIpcCleaner::extractHostfileFromArgs({QStringLiteral("-f"), QStringLiteral("/tmp/hosts.txt")}),
                 QStringLiteral("/tmp/hosts.txt"));
        QCOMPARE(HpcIpcCleaner::extractHostfileFromArgs({QStringLiteral("--hostfile=/tmp/ompi.hosts")}),
                 QStringLiteral("/tmp/ompi.hosts"));

        QProcessEnvironment slurmEnv;
        slurmEnv.insert(QStringLiteral("SLURM_NNODES"), QStringLiteral("2"));
        QVERIFY(HpcIpcCleaner::isMultiNodeSlurmAllocation(slurmEnv));
        slurmEnv.insert(QStringLiteral("SLURM_NNODES"), QStringLiteral("1"));
        QVERIFY(!HpcIpcCleaner::isMultiNodeSlurmAllocation(slurmEnv));

        const QString warnMsg = HpcIpcCleaner::multiNodeFifoWarningMessage(multiNode.remoteHosts, false);
        QVERIFY(warnMsg.contains(QStringLiteral("compute-node-02")) &&
                warnMsg.contains(QStringLiteral("gdbserver --multi")) &&
                warnMsg.contains(QStringLiteral("LocalSlurmBackend")));

        // 3. Current-UID psm3_shm.* cleanup removes matching files, preserves unrelated files, and counts reclaimed bytes.
        QTemporaryDir shmSandbox;
        QVERIFY(shmSandbox.isValid());
        const QString psmA = shmSandbox.filePath(QStringLiteral("psm3_shm.12345.0"));
        const QString psmB = shmSandbox.filePath(QStringLiteral("psm3_shm.67890.1"));
        const QString keepFile = shmSandbox.filePath(QStringLiteral("other_app_shm.0"));
        { QFile f(psmA); QVERIFY(f.open(QIODevice::WriteOnly)); f.write(QByteArray(128, 'A')); }
        { QFile f(psmB); QVERIFY(f.open(QIODevice::WriteOnly)); f.write(QByteArray(256, 'B')); }
        { QFile f(keepFile); QVERIFY(f.open(QIODevice::WriteOnly)); f.write(QByteArray(64, 'K')); }

        // Mismatched UID skips without deleting.
        const uint otherUid = static_cast<uint>(::geteuid()) + 1u;
        const auto skippedRes = HpcIpcCleaner::cleanHpcFabricRemnants(shmSandbox.path(), otherUid);
        QCOMPARE(skippedRes.filesRemoved, 0);
        QCOMPARE(skippedRes.skippedOtherUser, 2);
        QVERIFY(QFile::exists(psmA) && QFile::exists(psmB));

        // Matching current UID removes both psm3_shm.* files and reports exact reclaimed bytes.
        const auto cleanedRes = HpcIpcCleaner::cleanHpcFabricRemnants(shmSandbox.path(), static_cast<uint>(::geteuid()));
        QCOMPARE(cleanedRes.filesRemoved, 2);
        QCOMPARE(cleanedRes.bytesReclaimed, qint64{384});
        QVERIFY(!QFile::exists(psmA) && !QFile::exists(psmB));
        QVERIFY(QFile::exists(keepFile));
    }

    /**
     * @brief Verifies hardened *stopped frame-filtering rules for stripped, OpenMP, Fortran/Odin/Zig,
     *        and solib-event records plus DisassemblyView fallback signaling.
     */
    void testStoppedFrameFilteringAndDisassemblyFallback() {
        using namespace gridlock::mi;

        // 1. breakpoint-hit in a stripped library frame (addr="0x4011a0", func="??", file="??") must pause in DisassemblyView.
        const auto strippedBp = evaluateStoppedMiRecord(QStringLiteral(
            "*stopped,reason=\"breakpoint-hit\",disp=\"keep\",bkptno=\"1\","
            "frame={addr=\"0x4011a0\",func=\"??\",args=[],file=\"??\"},thread-id=\"1\""));
        QVERIFY(strippedBp.hasFrameTuple);
        QCOMPARE(strippedBp.reason, QStringLiteral("breakpoint-hit"));
        QCOMPARE(strippedBp.addr, QStringLiteral("0x4011a0"));
        QVERIFY(strippedBp.hasPc);
        QCOMPARE(strippedBp.pc, uint64_t{0x4011a0});
        QCOMPARE(strippedBp.func, QStringLiteral("??"));
        QVERIFY(strippedBp.resolvedFile.isEmpty());
        QVERIFY(strippedBp.missingSourceFile);
        QVERIFY(!strippedBp.shouldAutoContinue);
        QVERIFY(strippedBp.requiresDisassemblyFallback);

        // 2. breakpoint-hit in an OpenMP outlined worker frame (main._omp_fn.0, GOMP_parallel, __kmpc_fork_call) must pause.
        const auto ompBp = evaluateStoppedMiRecord(QStringLiteral(
            "*stopped,reason=\"breakpoint-hit\",disp=\"keep\",bkptno=\"2\","
            "frame={addr=\"0x402080\",func=\"main._omp_fn.0\",args=[]},thread-id=\"3\""));
        QCOMPARE(ompBp.func, QStringLiteral("main._omp_fn.0"));
        QCOMPARE(ompBp.pc, uint64_t{0x402080});
        QVERIFY(!ompBp.shouldAutoContinue);
        QVERIFY(ompBp.requiresDisassemblyFallback);
        QVERIFY(isProtectedRuntimeOrOutlinedFunction(QStringLiteral("main._omp_fn.0")));
        QVERIFY(isProtectedRuntimeOrOutlinedFunction(QStringLiteral("solver._omp_fn")));
        QVERIFY(isProtectedRuntimeOrOutlinedFunction(QStringLiteral("GOMP_parallel")));
        QVERIFY(isProtectedRuntimeOrOutlinedFunction(QStringLiteral("__kmpc_fork_call")));

        // 3. end-stepping-range / signal-received / watchpoints / exceptions / function-finished in Fortran, Odin, and Zig frames.
        const auto fortranStep = evaluateStoppedMiRecord(QStringLiteral(
            "*stopped,reason=\"end-stepping-range\","
            "frame={addr=\"0x403100\",func=\"MAIN__\",args=[],file=\"??\"},thread-id=\"1\""));
        QCOMPARE(fortranStep.func, QStringLiteral("MAIN__"));
        QCOMPARE(fortranStep.pc, uint64_t{0x403100});
        QVERIFY(!fortranStep.shouldAutoContinue);
        QVERIFY(fortranStep.requiresDisassemblyFallback);

        const auto odinSig = evaluateStoppedMiRecord(QStringLiteral(
            "*stopped,reason=\"signal-received\",signal-name=\"SIGSEGV\","
            "frame={addr=\"0x404200\",func=\"main.main\",args=[]},thread-id=\"1\""));
        QCOMPARE(odinSig.func, QStringLiteral("main.main"));
        QCOMPARE(odinSig.pc, uint64_t{0x404200});
        QVERIFY(!odinSig.shouldAutoContinue);
        QVERIFY(odinSig.requiresDisassemblyFallback);

        const auto zigStep = evaluateStoppedMiRecord(QStringLiteral(
            "*stopped,reason=\"end-stepping-range\","
            "frame={addr=\"0x405300\",func=\"__zig_probe_stack\",args=[]},thread-id=\"1\""));
        QCOMPARE(zigStep.func, QStringLiteral("__zig_probe_stack"));
        QCOMPARE(zigStep.pc, uint64_t{0x405300});
        QVERIFY(!zigStep.shouldAutoContinue);
        QVERIFY(zigStep.requiresDisassemblyFallback);

        const QStringList alwaysPauseReasons = {
            QStringLiteral("breakpoint-hit"), QStringLiteral("watchpoint-trigger"),
            QStringLiteral("read-watchpoint-trigger"), QStringLiteral("access-watchpoint-trigger"),
            QStringLiteral("watchpoint-scope"), QStringLiteral("signal-received"),
            QStringLiteral("exception-received"), QStringLiteral("end-stepping-range"),
            QStringLiteral("function-finished"), QStringLiteral("location-reached"),
            QStringLiteral("exited"), QStringLiteral("exited-normally")
        };
        for (const QString& reason : alwaysPauseReasons) {
            QVERIFY2(isExplicitPauseStopReason(reason), qPrintable(reason));
            QVERIFY2(!shouldAutoContinueStop(reason, QString(), QStringLiteral("??")), qPrintable(reason));
            QVERIFY2(!shouldAutoContinueStop(reason, QStringLiteral("??"), QStringLiteral("??")), qPrintable(reason));
        }

        // 4. solib-event auto-continues on unmapped loader trampolines when configured, without stalling startup,
        //    but never auto-continues on protected OpenMP/Fortran/Odin/Zig frames, initial attach, or mapped source files.
        const auto solibSkip = evaluateStoppedMiRecord(QStringLiteral(
            "*stopped,reason=\"solib-event\",frame={addr=\"0x7ffff7fd1000\",func=\"_dl_debug_state\",file=\"??\"}"));
        QVERIFY(solibSkip.shouldAutoContinue);
        QVERIFY(!solibSkip.requiresDisassemblyFallback);

        const auto solibNoSkip = evaluateStoppedMiRecord(
            QStringLiteral("*stopped,reason=\"solib-event\",frame={addr=\"0x7ffff7fd1000\",func=\"_dl_debug_state\"}"),
            false, false);
        QVERIFY(!solibNoSkip.shouldAutoContinue);
        QVERIFY(solibNoSkip.requiresDisassemblyFallback);

        QVERIFY(!shouldAutoContinueStop(QStringLiteral("solib-event"), QString(), QStringLiteral("GOMP_parallel")));
        QVERIFY(!shouldAutoContinueStop(QStringLiteral("solib-event"), QString(), QStringLiteral("_gfortran_st_write")));
        QVERIFY(!shouldAutoContinueStop(QStringLiteral("solib-event"), QString(), QStringLiteral("runtime.default_context")));
        QVERIFY(!shouldAutoContinueStop(QStringLiteral("solib-event"), QString(), QStringLiteral("_dl_debug_state"), true));
        QVERIFY(!shouldAutoContinueStop(QStringLiteral("solib-event"), QStringLiteral("/usr/src/rtld.c"), QStringLiteral("_dl_debug_state")));
    }

    /**
     * @brief Verifies catchpoint input validation, MI quoting, and per-rank real GDB breakpoint ID mapping.
     */
    void testCatchpointSanitizationAndRealBreakpointIds() {
        using gridlock::GdbRankCoordinator;
        QString err;

        // 1. Reject empty syscall filters, non-alphanumeric syscall injection, invalid regex, and newlines.
        QVERIFY(GdbRankCoordinator::buildSanitizedCatchpointCommand({CatchpointSpec::Kind::Syscall, QString(), -1, true}, &err).isEmpty());
        QVERIFY(!err.isEmpty());
        QVERIFY(GdbRankCoordinator::buildSanitizedCatchpointCommand({CatchpointSpec::Kind::Syscall, QStringLiteral("   ,  "), -1, true}, &err).isEmpty());
        QVERIFY(GdbRankCoordinator::buildSanitizedCatchpointCommand({CatchpointSpec::Kind::Syscall, QStringLiteral("mmap; shell id"), -1, true}, &err).isEmpty());
        QVERIFY(GdbRankCoordinator::buildSanitizedCatchpointCommand({CatchpointSpec::Kind::Syscall, QStringLiteral("mmap\" -break-delete 1"), -1, true}, &err).isEmpty());
        QVERIFY(GdbRankCoordinator::buildSanitizedCatchpointCommand({CatchpointSpec::Kind::CppThrow, QStringLiteral("[unclosed_regex"), -1, true}, &err).isEmpty());
        QVERIFY(GdbRankCoordinator::buildSanitizedCatchpointCommand({CatchpointSpec::Kind::LoadLib, QStringLiteral("libmpi\n-break-delete 1"), -1, true}, &err).isEmpty());

        // 2. Quote and escape valid regexes safely so embedded quotes cannot break out of MI arguments.
        const QString quotedThrow = GdbRankCoordinator::buildSanitizedCatchpointCommand(
            {CatchpointSpec::Kind::CppThrow, QStringLiteral("My\"Err\\\\Type"), -1, true}, &err);
        QCOMPARE(quotedThrow, QStringLiteral("-catch-throw -r \"My\\\"Err\\\\\\\\Type\"\n"));
        const QString cleanSys = GdbRankCoordinator::buildSanitizedCatchpointCommand(
            {CatchpointSpec::Kind::Syscall, QStringLiteral("openat, mmap, openat"), -1, true}, &err);
        QCOMPARE(cleanSys, QStringLiteral("-interpreter-exec console \"catch syscall openat mmap\"\n"));

        // 3. Validate signal names against injection payloads.
        QVERIFY(GdbRankCoordinator::isValidSignalName(QStringLiteral("SIGFPE")));
        QVERIFY(GdbRankCoordinator::isValidSignalName(QStringLiteral("SIGRTMIN+1")));
        QVERIFY(!GdbRankCoordinator::isValidSignalName(QStringLiteral("SIGFPE\" -exec-continue")));
        QVERIFY(!GdbRankCoordinator::isValidSignalName(QString()));

        // 4. Real per-rank GDB breakpoint IDs (e.g., rank 0 -> #7, rank 1 -> #11) without colliding with user bkpt #1.
        GdbRankCoordinator coord;
        coord.initializeMockSession(2);
        for (int r = 0; r < 2; ++r) {
            coord.processGdbOutput(r, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401000\",func=\"main\",fullname=\"/tmp/main.cpp\",line=\"10\",args=[]}\n"));
        }
        QMap<int, QStringList> sentByRank;
        connect(&coord, &GdbRankCoordinator::commandSentToGdb, [&](int r, const QString& cmd) {
            sentByRank[r].append(cmd.trimmed());
        });

        // SignalCatchpointDialog blocks empty syscall / invalid regex before reaching coordinator.
        SignalCatchpointDialog dlg(&coord);
        sentByRank.clear();
        dlg.addSyscallCatchpoint();
        QVERIFY(!dlg.catchpointStatusText().isEmpty());
        QVERIFY(coord.activeCatchpoints().isEmpty());
        QVERIFY(sentByRank[0].isEmpty());

        // Insert a C++ catchpoint; capture per-rank real token numbers and feed distinct real GDB IDs (7 and 11).
        coord.insertCatchpoint({CatchpointSpec::Kind::CppThrow, QStringLiteral("std::bad_alloc"), -1, true});
        QCOMPARE(coord.activeCatchpoints().size(), 1);
        QVERIFY(coord.activeCatchpoints().first().gdbId < 0);  // Pending until GDB replies.

        const QString r0Cmd = sentByRank[0].last();
        const QString r1Cmd = sentByRank[1].last();
        const int tok0 = r0Cmd.section(QLatin1Char('-'), 0, 0).toInt();
        const int tok1 = r1Cmd.section(QLatin1Char('-'), 0, 0).toInt();
        QVERIFY(tok0 >= 600000 && tok1 >= 600000 && tok0 != tok1);

        coord.processGdbOutput(0, QStringLiteral("%1^done,bkpt={number=\"7\",type=\"catchpoint\",disp=\"keep\",enabled=\"y\",what=\"exception throw\"}\n").arg(tok0));
        coord.processGdbOutput(1, QStringLiteral("%1^done,bkpt={number=\"11\",type=\"catchpoint\",disp=\"keep\",enabled=\"y\",what=\"exception throw\"}\n").arg(tok1));
        QCOMPARE(coord.activeCatchpoints().first().gdbId, 7);
        QCOMPARE(coord.catchpointGdbIdForRank(7, 0), 7);
        QCOMPARE(coord.catchpointGdbIdForRank(7, 1), 11);

        // Removing catchpoint #7 deletes #7 on rank 0 and #11 on rank 1, NEVER #1.
        sentByRank.clear();
        coord.removeCatchpoint(7);
        QVERIFY(coord.activeCatchpoints().isEmpty());
        QVERIFY(sentByRank[0].contains(QStringLiteral("-break-delete 7")));
        QVERIFY(sentByRank[1].contains(QStringLiteral("-break-delete 11")));
        QVERIFY(!sentByRank[0].contains(QStringLiteral("-break-delete 1")));
        QVERIFY(!sentByRank[1].contains(QStringLiteral("-break-delete 1")));

        // Removing an unmapped pending catchpoint sends ZERO -break-delete commands (never deletes user bkpt #1).
        sentByRank.clear();
        coord.insertCatchpoint({CatchpointSpec::Kind::Syscall, QStringLiteral("openat"), -1, true});
        QCOMPARE(coord.activeCatchpoints().size(), 1);
        const int pendingId = coord.activeCatchpoints().first().gdbId;
        QVERIFY(pendingId < 0);
        sentByRank.clear();
        coord.removeCatchpoint(pendingId);
        QVERIFY(coord.activeCatchpoints().isEmpty());
        QVERIFY(sentByRank[0].isEmpty() && sentByRank[1].isEmpty());
    }

    /**
     * @brief Verifies 64-bit overflow-checked ArrayPlotDialog sizing and 32 MiB GdbRankCoordinator::readMemory() cap.
     */
    void testArrayPlot64BitOverflowAndReadMemoryCap() {
        using gridlock::GdbRankCoordinator;
        QString err;

        // 512 x 512 x 512 Complex128 = 2,147,483,648 bytes (previously overflowed signed 32-bit int to -2147483648).
        const qint64 over2GiB = ArrayPlotDialog::computeCheckedPlotReadBytes(
            512, 512, 512, 0, 1, ArrayPlotDialog::ElementType::Complex128, &err);
        QCOMPARE(over2GiB, qint64{-1});
        QVERIFY(err.contains(QStringLiteral("2048.0 MiB")) && err.contains(QStringLiteral("32 MiB")));

        // Extreme dimensions that would overflow even 64-bit multiplication are cleanly rejected.
        err.clear();
        const qint64 over64 = ArrayPlotDialog::computeCheckedPlotReadBytes(
            1000000, 1000000, 1000000, 0, 1, ArrayPlotDialog::ElementType::Complex128, &err);
        QCOMPARE(over64, qint64{-1});
        QVERIFY(!err.isEmpty());

        // Exact 32 MiB boundary succeeds; 32 MiB + 1 byte is rejected.
        QCOMPARE(ArrayPlotDialog::computeCheckedPlotReadBytes(
                     1, 1, 32 * 1024 * 1024, 0, 1, ArrayPlotDialog::ElementType::UInt8, &err),
                 ArrayPlotDialog::kMaxLivePlotBytes);
        QCOMPARE(ArrayPlotDialog::computeCheckedPlotReadBytes(
                     1, 1, 32 * 1024 * 1024 + 1, 0, 1, ArrayPlotDialog::ElementType::UInt8, &err),
                 qint64{-1});

        // End-to-end ArrayPlotDialog::refreshPlot() + GdbRankCoordinator::readMemory() guards.
        GdbRankCoordinator coord;
        coord.initializeMockSession(1);
        coord.processGdbOutput(0, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401000\",func=\"main\",fullname=\"/tmp/main.cpp\",line=\"10\",args=[]}\n"));
        QStringList memCmds;
        connect(&coord, &GdbRankCoordinator::commandSentToGdb, [&](int, const QString& cmd) {
            if (cmd.contains(QStringLiteral("-data-read-memory-bytes"))) memCmds.append(cmd.trimmed());
        });

        ArrayPlotDialog plotDlg(&coord);
        plotDlg.setExpression(QStringLiteral("tensor_buf"));
        plotDlg.setElementType(ArrayPlotDialog::ElementType::Complex128);
        plotDlg.setTensorDimensions(512, 512, 512);
        memCmds.clear();
        plotDlg.refreshPlot();
        QVERIFY(memCmds.isEmpty());
        QVERIFY(plotDlg.statusText().contains(QStringLiteral("32 MiB")));

        // Direct readMemory() guard blocks length <= 0 and length > 32 MiB, while allowing valid reads.
        coord.readMemory(0, QStringLiteral("0x1000"), 0);
        coord.readMemory(0, QStringLiteral("0x1000"), -128);
        coord.readMemory(0, QStringLiteral("0x1000"), GdbRankCoordinator::kMaxMiMemoryReadBytes + 1);
        QVERIFY(memCmds.isEmpty());

        coord.readMemory(0, QStringLiteral("0x1000"), 64);
        QCOMPARE(memCmds.size(), 1);
        QCOMPARE(memCmds.first(), QStringLiteral("-data-read-memory-bytes \"0x1000\" 64"));
    }

    /**
     * @brief Verifies 256-rank DeadlockAnalyzer cycle deduplication, bounded MpiNetworkLogWidget,
     *        O(R*W) DifferentialGrid consensus, and coalesced ServerRackView -> DisassemblyView CFG rebuilds.
     */
    void testHighRankDeadlockDeduplicationGridAndCfgCoalescing() {
        using gridlock::core::DeadlockAnalyzer;
        constexpr int kRanks = 256;

        // 1. 256-rank wait-for ring emits exactly 1 canonical waitCycleDetected (rotated to Rank 0 first).
        DeadlockAnalyzer analyzer(static_cast<::IBackendCoordinator*>(nullptr));
        QSignalSpy cycleSpy(&analyzer, &DeadlockAnalyzer::waitCycleDetected);
        QSignalSpy deadlockSpy(&analyzer, &DeadlockAnalyzer::deadlockDetected);
        QMap<int, int> ringEdges;
        for (int r = 0; r < kRanks; ++r) ringEdges.insert(r, (r + 1) % kRanks);

        const auto cycles = analyzer.analyzeWaitGraph(ringEdges);
        QCOMPARE(cycles.size(), 1);
        QCOMPARE(cycles.first().size(), kRanks);
        QCOMPARE(cycles.first().first(), 0);
        QCOMPARE(cycles.first().last(), kRanks - 1);
        QCOMPARE(cycleSpy.count(), 1);
        // Re-running analysis on the identical cycle must not emit duplicates.
        QCOMPARE(analyzer.analyzeWaitGraph(ringEdges).size(), 1);
        QCOMPARE(cycleSpy.count(), 1);

        // 2. Feeding 256 blocked MPI_Ssend backtraces emits O(R) alerts (<= 257, never 32,896) and <= 256 log rows.
        MpiDiagnosticsWidget diag;
        QObject::connect(&analyzer, &DeadlockAnalyzer::deadlockDetected,
                         &diag, &MpiDiagnosticsWidget::onDeadlockDetected);
        QElapsedTimer deadlockTimer;
        deadlockTimer.start();
        for (int r = 0; r < kRanks; ++r) {
            QVector<StackFrameEntry> frames;
            StackFrameEntry f;
            f.level = 0;
            f.function = QStringLiteral("MPI_Ssend");
            f.file = QStringLiteral("/tmp/ring.cpp");
            f.line = 42;
            frames.append(f);
            analyzer.updateRankBacktrace(r, frames);
        }
        QVERIFY2(deadlockSpy.count() <= kRanks + 2,
                 qPrintable(QStringLiteral("Expected O(R) deadlock emissions, got %1").arg(deadlockSpy.count())));
        QVERIFY(diag.networkLogWidget() != nullptr);
        QVERIFY2(diag.networkLogWidget()->logRowCount() <= kRanks,
                 qPrintable(QStringLiteral("Expected <= %1 unique log rows, got %2").arg(kRanks).arg(diag.networkLogWidget()->logRowCount())));
        QVERIFY2(deadlockTimer.elapsed() < 3000,
                 qPrintable(QStringLiteral("256-rank deadlock ingestion took %1 ms").arg(deadlockTimer.elapsed())));

        // 3. MpiNetworkLogWidget enforces 4096-row kMaxLogRows cap without quadratic slowdown.
        QCOMPARE(MpiNetworkLogWidget::kMaxLogRows, 4096); MpiNetworkLogWidget netLog(QStringLiteral("MPI Log"));
        for (int i = 0; i < MpiNetworkLogWidget::kMaxLogRows + 25; ++i) {
            netLog.insertStructuredRow(QStringLiteral("00:00.001"), QStringLiteral("Rank 0"), QStringLiteral("Rank 1"),
                                       QStringLiteral("MPI_Send"), QStringLiteral("Tag=0"), QStringLiteral("8 B"));
        }
        QCOMPARE(netLog.logRowCount(), 4096);

        // 4. O(R * W) DifferentialGrid consensus across 256 ranks x 8 watches completes rapidly and marks outliers.
        DifferentialGrid grid;
        QElapsedTimer gridTimer;
        gridTimer.start();
        for (int r = 0; r < kRanks; ++r) {
            QHash<QString, QString> vars;
            for (int w = 0; w < 8; ++w) {
                vars.insert(QStringLiteral("watch_%1").arg(w),
                            (r == 200 && w == 3) ? QStringLiteral("999.0") : QStringLiteral("1.0"));
            }
            grid.setVariableData(r, vars);
        }
        QVERIFY2(gridTimer.elapsed() < 3000,
                 qPrintable(QStringLiteral("256x8 DifferentialGrid update took %1 ms").arg(gridTimer.elapsed())));
        int colW3 = -1;
        for (int c = 1; c < grid.columnCount(); ++c) {
            if (grid.horizontalHeaderItem(c) && grid.horizontalHeaderItem(c)->text() == QStringLiteral("watch_3")) {
                colW3 = c;
                break;
            }
        }
        QVERIFY(colW3 >= 1);
        QCOMPARE(grid.item(201, colW3)->background().color(), QColor(255, 200, 200));
        QCOMPARE(grid.item(1, colW3)->background(), QBrush());

        // 5. ServerRackView -> DisassemblyView coalesces 256 rank PC updates into 1 CFG rebuild (not 256).
        ServerRackView rack;
        DisassemblyView disasm;
        disasm.setGraphMode(true);
        disasm.show();
        QSignalSpy rackUpdSpy(&rack, &ServerRackView::ranksUpdated);
        QObject::connect(&rack, &ServerRackView::ranksUpdated,
                         &disasm, &DisassemblyView::setRankAddresses);
        const int beforeCfgBuilds = disasm.cfgRebuildCount();
        for (int r = 0; r < kRanks; ++r) {
            gridlock::RankState st;
            st.rankId = r;
            st.currentState = QStringLiteral("stopped");
            st.registers[16] = QStringLiteral("0x00401157");
            rack.updateRankState(r, st);
        }
        QTRY_VERIFY_WITH_TIMEOUT(rackUpdSpy.count() >= 1, 500);
        QTRY_VERIFY_WITH_TIMEOUT(disasm.cfgRebuildCount() >= beforeCfgBuilds + 1, 500);
        QVERIFY2(rackUpdSpy.count() <= 2, qPrintable(QStringLiteral("Expected coalesced ranksUpdated, got %1").arg(rackUpdSpy.count())));
        QVERIFY2(disasm.cfgRebuildCount() - beforeCfgBuilds <= 2,
                 qPrintable(QStringLiteral("Expected coalesced CFG rebuilds, got %1").arg(disasm.cfgRebuildCount() - beforeCfgBuilds)));
    }

    /** @brief Replays golden sanitized GDB 14+, gfortran/OpenMP, and rocgdb AMDGPU MI fixtures from tests/hpc/fixtures/. */
    void testGoldenMiFixtureReplay() {
        const QString dir = QStringLiteral(GRIDLOCK_MI_FIXTURES_DIR);
        auto readFixture = [&](const QString& name) -> QString {
            QFile f(dir + QLatin1Char('/') + name);
            return f.open(QIODevice::ReadOnly | QIODevice::Text) ? QString::fromUtf8(f.readAll()) : QString();
        };
        // 1. GDB 14+ nested libstdc++ pretty-printer locals and multi-arg *stopped frame.
        {
            const QString mi = readFixture(QStringLiteral("gdb14_libstdcxx_locals.mi")); QVERIFY(!mi.isEmpty());
            gridlock::GdbRankCoordinator coord; coord.initializeMockSession(1, true);
            QSignalSpy localsSpy(&coord, &gridlock::GdbRankCoordinator::localsUpdated);
            coord.processGdbOutput(0, mi);
            QCOMPARE(coord.getPidForRank(0), qint64{5100});
            QCOMPARE(coord.getRankState(0).currentFunction, QStringLiteral("solveStep"));
            QCOMPARE(coord.getRankState(0).currentLine, 88);
            QCOMPARE(localsSpy.count(), 1);
            const QJsonArray locals = localsSpy.first().at(1).toJsonArray();
            QCOMPARE(locals.size(), 3);
            QCOMPARE(locals.at(0).toObject().value(QStringLiteral("name")).toString(), QStringLiteral("vec"));
            QVERIFY(locals.at(1).toObject().value(QStringLiteral("value")).toString().contains(QStringLiteral("alpha")));
        }
        // 2. gfortran/OpenMP golden stop transcript: solib-event skips, OpenMP and MAIN__ pause in Disassembly fallback.
        {
            const QStringList lines = readFixture(QStringLiteral("gfortran_ifx_openmp_stop.mi")).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
            QCOMPARE(lines.size(), 3);
            QVERIFY(gridlock::mi::evaluateStoppedMiRecord(lines[0]).shouldAutoContinue);
            const auto omp = gridlock::mi::evaluateStoppedMiRecord(lines[1]);
            const auto ftn = gridlock::mi::evaluateStoppedMiRecord(lines[2]);
            QVERIFY(!omp.shouldAutoContinue && omp.requiresDisassemblyFallback && omp.func == QStringLiteral("main._omp_fn.0"));
            QVERIFY(!ftn.shouldAutoContinue && ftn.requiresDisassemblyFallback && ftn.func == QStringLiteral("MAIN__"));
        }
        // 3. rocgdb AMDGPU gfx90a lane-id and register-names/values decoding.
        {
            const QString mi = readFixture(QStringLiteral("rocgdb_amdgpu_lanes.mi")); QVERIFY(!mi.isEmpty());
            gridlock::GdbRankCoordinator coord; coord.initializeMockSession(1, true);
            QSignalSpy regSpy(&coord, &IBackendCoordinator::registersUpdated);
            coord.processGdbOutput(0, mi);
            QCOMPARE(coord.activeArchitectureForRank(0), QStringLiteral("amdgcn:gfx90a"));
            QCOMPARE(coord.activeLaneForRank(0), 5);
            QCOMPARE(regSpy.count(), 1);
            QCOMPARE(regSpy.first().at(1).toJsonArray().size(), 3);
        }
    }
};

QTEST_MAIN(TestMiParser)
#include "test_mi_parser.moc"
