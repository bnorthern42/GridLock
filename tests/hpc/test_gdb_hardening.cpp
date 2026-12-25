/**
 * @file test_gdb_hardening.cpp
 * @brief Regression tests for GDB/MI token routing, RankProcess re-entrancy, breakpoint/catchpoint deduplication,
 *        MI quoting/validation, single-pass unescaping, cross-thread language sync, and varobj cancellation.
 */

#include "test_coordinator.hpp"

#include <algorithm>

#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>

#include "../../src/core/hpc/gdb/GdbMiParser.hpp"

using namespace gridlock;

namespace {

void stopMockRank(GdbRankCoordinator& coord, int rank, const QString& file = QStringLiteral("/tmp/app.cpp"), int line = 10) {
  coord.processGdbOutput(
      rank,
      QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401000\",func=\"main\",fullname=\"%1\",line=\"%2\",args=[]}\n")
          .arg(file)
          .arg(line));
}

}  // namespace

void TestGdbCoordinator::testExactMiTokenRoutingAndEvalIsolation() {
  GdbRankCoordinator coordA;
  GdbRankCoordinator coordB;
  coordA.initializeMockSession(1);
  coordB.initializeMockSession(1);
  stopMockRank(coordA, 0);
  stopMockRank(coordB, 0);

  QSignalSpy addrSpy(&coordA, &IBackendCoordinator::tokenizedAddressEvaluated);
  QSignalSpy hoverSpy(&coordA, &GdbRankCoordinator::hoverEvaluationComplete);
  QSignalSpy evalSpyA(&coordA, &IBackendCoordinator::expressionEvaluated);
  QSignalSpy evalSpyB(&coordB, &IBackendCoordinator::expressionEvaluated);

  // Tokens 10001 and 10150 must route strictly to tokenizedAddressEvaluated, never hover (100) or eval (101).
  coordA.processGdbOutput(0, QStringLiteral("10001^done,value=\"0x7fff1000 <arr>\"\n"));
  coordA.processGdbOutput(0, QStringLiteral("10150^done,value=\"0x7fff2000\"\n"));
  QCOMPARE(addrSpy.count(), 2);
  QCOMPARE(addrSpy.at(0).at(1).toInt(), 10001);
  QCOMPARE(addrSpy.at(0).at(2).toString(), QStringLiteral("0x7fff1000"));
  QCOMPARE(addrSpy.at(1).at(1).toInt(), 10150);
  QCOMPARE(addrSpy.at(1).at(2).toString(), QStringLiteral("0x7fff2000"));
  QCOMPARE(hoverSpy.count(), 0);
  QCOMPARE(evalSpyA.count(), 0);

  // Exact hover token 100 routes only to hoverEvaluationComplete.
  coordA.evaluateHoverVariable(0, QStringLiteral("my_var"), QPoint(12, 34));
  coordA.processGdbOutput(0, QStringLiteral("100^done,value=\"42\"\n"));
  QCOMPARE(hoverSpy.count(), 1);
  QCOMPARE(hoverSpy.at(0).at(0).toString(), QStringLiteral("my_var"));
  QCOMPARE(hoverSpy.at(0).at(1).toString(), QStringLiteral("42"));
  QCOMPARE(evalSpyA.count(), 0);

  // Per-instance evaluation token maps remain isolated between two coordinators and reset on stopAll().
  QStringList cmdsA, cmdsB;
  connect(&coordA, &GdbRankCoordinator::commandSentToGdb, [&](int, const QString& c) { cmdsA.append(c.trimmed()); });
  connect(&coordB, &GdbRankCoordinator::commandSentToGdb, [&](int, const QString& c) { cmdsB.append(c.trimmed()); });
  coordA.evaluateExpression(0, QStringLiteral("alpha"));
  coordB.evaluateExpression(0, QStringLiteral("beta"));
  QVERIFY(!cmdsA.isEmpty() && !cmdsB.isEmpty());
  static const QRegularExpression tokRe(QStringLiteral("^(\\d+)-data-evaluate-expression"));
  const auto mA = tokRe.match(cmdsA.last());
  const auto mB = tokRe.match(cmdsB.last());
  QVERIFY(mA.hasMatch() && mB.hasMatch());
  const int tokA = mA.captured(1).toInt();
  const int tokB = mB.captured(1).toInt();
  QCOMPARE(tokA, tokB);  // Each coordinator has its own independent m_evalSeq starting at 101001.

  coordA.processGdbOutput(0, QStringLiteral("%1^done,value=\"11\"\n").arg(tokA));
  coordB.processGdbOutput(0, QStringLiteral("%1^done,value=\"22\"\n").arg(tokB));
  QCOMPARE(evalSpyA.count(), 1);
  QCOMPARE(evalSpyA.at(0).at(1).toString(), QStringLiteral("alpha"));
  QCOMPARE(evalSpyB.count(), 1);
  QCOMPARE(evalSpyB.at(0).at(1).toString(), QStringLiteral("beta"));

  // Verify stopAll() clears stale eval token mappings cleanly.
  coordA.evaluateExpression(0, QStringLiteral("stale_expr"));
  coordA.stopAll();
  coordA.initializeMockSession(1);
  stopMockRank(coordA, 0);
  evalSpyA.clear();
  coordA.processGdbOutput(0, QStringLiteral("%1^done,value=\"99\"\n").arg(tokA + 1));
  QCOMPARE(evalSpyA.count(), 1);
  QCOMPARE(evalSpyA.at(0).at(1).toString(), QString());
}

void TestGdbCoordinator::testReEntrantStopAllDuringProcessGdbOutput() {
  GdbRankCoordinator coord;
  coord.initializeMockSession(2);

  bool toreDown = false;
  QStringList postTeardownCmds;
  connect(&coord, &GdbRankCoordinator::commandSentToGdb, [&](int, const QString& c) {
    if (toreDown) postTeardownCmds.append(c.trimmed());
  });
  connect(&coord, &GdbRankCoordinator::rankStateChanged, [&](int, const RankState&) {
    if (!toreDown) {
      toreDown = true;
      coord.terminateAllSessions();
    }
  });

  // Multi-line MI batch whose first line triggers rankStateChanged -> terminateAllSessions().
  // Subsequent lines in the same batch must bail cleanly without dereferencing freed RankProcess objects.
  coord.processGdbOutput(
      0,
      QStringLiteral(
          "*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401000\",func=\"main\",fullname=\"/tmp/a.cpp\",line=\"5\",args=[]}\n"
          "201^done,variables=[{name=\"x\",type=\"int\",value=\"1\"}]\n"
          "200^done,asm_insns=[{address=\"0x401000\",inst=\"nop\"}]\n"
          "^done,register-values=[{number=\"0\",value=\"0x1\"}]\n"));
  QVERIFY(toreDown);
  QVERIFY(postTeardownCmds.isEmpty());
}

void TestGdbCoordinator::testSyntheticSigintDrainsPendingWritesWhileStopped() {
  GdbRankCoordinator coord;
  coord.initializeMockSession(1);
  stopMockRank(coord, 0);
  coord.processGdbOutput(0, QStringLiteral("*running,thread-id=\"all\"\n"));

  QStringList sent;
  connect(&coord, &GdbRankCoordinator::commandSentToGdb, [&](int r, const QString& c) {
    if (r == 0) sent.append(c.trimmed());
  });

  // Queue a memory write and a checkpoint restore refresh while running.
  coord.writeMemory(0, 0x1000, QByteArray::fromHex("deadbeef"));
  QVERIFY(sent.contains(QStringLiteral("-exec-interrupt")));
  sent.clear();

  // Synthetic SIGINT stop must set currentState="stopped" BEFORE draining pendingAfterStopCmds,
  // then auto-continue once drained.
  coord.processGdbOutput(
      0,
      QStringLiteral("*stopped,reason=\"signal-received\",signal-name=\"SIGINT\",frame={addr=\"0x401000\",func=\"loop\",fullname=\"/tmp/a.cpp\",line=\"9\",args=[]}\n"));

  const int writeIdx = sent.indexOf(QStringLiteral("-data-write-memory-bytes 0x1000 \"deadbeef\""));
  const int contIdx = sent.indexOf(QStringLiteral("-exec-continue"));
  QVERIFY2(writeIdx >= 0, qPrintable(sent.join(QLatin1Char('\n'))));
  QVERIFY2(contIdx > writeIdx, qPrintable(sent.join(QLatin1Char('\n'))));
}

void TestGdbCoordinator::testBreakpointConditionUpdateAndDuplicateDelete() {
  GdbRankCoordinator coord;
  coord.initializeMockSession(2);
  stopMockRank(coord, 0);
  stopMockRank(coord, 1);

  QMap<int, QStringList> sent;
  connect(&coord, &GdbRankCoordinator::commandSentToGdb, [&](int r, const QString& c) {
    sent[r].append(c.trimmed());
  });

  // Install initial breakpoint and simulate two duplicate GDB IDs on rank 0 and one on rank 1.
  coord.setBreakpoint(QStringLiteral("/tmp/sim.cpp"), 42, QString(), -1);
  coord.processGdbOutput(0, QStringLiteral("^done,bkpt={number=\"1\",type=\"breakpoint\",disp=\"keep\",enabled=\"y\",fullname=\"/tmp/sim.cpp\",line=\"42\"}\n"));
  coord.processGdbOutput(0, QStringLiteral("=breakpoint-created,bkpt={number=\"2\",type=\"breakpoint\",disp=\"keep\",enabled=\"y\",fullname=\"/tmp/sim.cpp\",line=\"42\"}\n"));
  coord.processGdbOutput(1, QStringLiteral("^done,bkpt={number=\"1\",type=\"breakpoint\",disp=\"keep\",enabled=\"y\",fullname=\"/tmp/sim.cpp\",line=\"42\"}\n"));

  sent.clear();
  // Updating condition must delete existing GDB breakpoint IDs before inserting the replacement.
  coord.setBreakpoint(QStringLiteral("/tmp/sim.cpp"), 42, QStringLiteral("iter > 5"), -1);
  const int del1Idx = sent[0].indexOf(QStringLiteral("-break-delete 1"));
  const int del2Idx = sent[0].indexOf(QStringLiteral("-break-delete 2"));
  const int insIdx = sent[0].indexOf(QStringLiteral("-break-insert -c \"iter > 5\" \"/tmp/sim.cpp:42\""));
  QVERIFY(del1Idx >= 0 && del2Idx >= 0 && insIdx > del1Idx && insIdx > del2Idx);
  QVERIFY(sent[1].contains(QStringLiteral("-break-delete 1")));
  QVERIFY(sent[1].contains(QStringLiteral("-break-insert -c \"iter > 5\" \"/tmp/sim.cpp:42\"")));

  // broadcastBreakpoint(..., false) must delete ALL matching IDs on a rank, not just the first one.
  coord.processGdbOutput(0, QStringLiteral("^done,bkpt={number=\"3\",type=\"breakpoint\",disp=\"keep\",enabled=\"y\",fullname=\"/tmp/sim.cpp\",line=\"42\"}\n"));
  coord.processGdbOutput(0, QStringLiteral("=breakpoint-created,bkpt={number=\"4\",type=\"breakpoint\",disp=\"keep\",enabled=\"y\",fullname=\"/tmp/sim.cpp\",line=\"42\"}\n"));
  sent.clear();
  coord.broadcastBreakpoint(QStringLiteral("/tmp/sim.cpp"), 42, false);
  QVERIFY(sent[0].contains(QStringLiteral("-break-delete 3")));
  QVERIFY(sent[0].contains(QStringLiteral("-break-delete 4")));
}

void TestGdbCoordinator::testMultiRankTemporaryBreakpointAndCrossRankIsolation() {
  GdbRankCoordinator coord;
  coord.initializeMockSession(2);
  stopMockRank(coord, 0);
  stopMockRank(coord, 1);

  QSignalSpy tempHitSpy(&coord, &IBackendCoordinator::temporaryBreakpointHit);
  coord.insertTemporaryBreakpoint(QStringLiteral("/tmp/t.cpp"), 20, QString(), -1);
  coord.processGdbOutput(0, QStringLiteral("^done,bkpt={number=\"10\",type=\"breakpoint\",disp=\"del\",enabled=\"y\",fullname=\"/tmp/t.cpp\",line=\"20\"}\n"));
  coord.processGdbOutput(1, QStringLiteral("^done,bkpt={number=\"10\",type=\"breakpoint\",disp=\"del\",enabled=\"y\",fullname=\"/tmp/t.cpp\",line=\"20\"}\n"));

  // Rank 0 hits and deletes its temporary breakpoint; rank 1 must still emit temporaryBreakpointHit afterwards.
  coord.processGdbOutput(0, QStringLiteral("=breakpoint-deleted,id=\"10\"\n"));
  QCOMPARE(tempHitSpy.count(), 1);
  QCOMPARE(tempHitSpy.at(0).at(0).toInt(), 0);
  QCOMPARE(tempHitSpy.at(0).at(2).toInt(), 20);

  coord.processGdbOutput(1, QStringLiteral("=breakpoint-deleted,id=\"10\"\n"));
  QCOMPARE(tempHitSpy.count(), 2);
  QCOMPARE(tempHitSpy.at(1).at(0).toInt(), 1);
  QCOMPARE(tempHitSpy.at(1).at(2).toInt(), 20);

  // Rank-scoped temporary breakpoint on rank 0 must NOT fire when rank 1 deletes a normal breakpoint at the same line.
  tempHitSpy.clear();
  coord.insertTemporaryBreakpoint(QStringLiteral("/tmp/t.cpp"), 30, QString(), 0);
  coord.processGdbOutput(0, QStringLiteral("^done,bkpt={number=\"11\",type=\"breakpoint\",disp=\"del\",enabled=\"y\",fullname=\"/tmp/t.cpp\",line=\"30\"}\n"));
  coord.processGdbOutput(1, QStringLiteral("^done,bkpt={number=\"12\",type=\"breakpoint\",disp=\"keep\",enabled=\"y\",fullname=\"/tmp/t.cpp\",line=\"30\"}\n"));
  coord.processGdbOutput(1, QStringLiteral("=breakpoint-deleted,id=\"12\"\n"));
  QCOMPARE(tempHitSpy.count(), 0);
  coord.processGdbOutput(0, QStringLiteral("=breakpoint-deleted,id=\"11\"\n"));
  QCOMPARE(tempHitSpy.count(), 1);
  QCOMPARE(tempHitSpy.at(0).at(0).toInt(), 0);
}

void TestGdbCoordinator::testCancelledInFlightSyscallCatchpointOrdering() {
  GdbRankCoordinator coord;
  coord.initializeMockSession(1);
  stopMockRank(coord, 0);

  QStringList sent;
  connect(&coord, &GdbRankCoordinator::commandSentToGdb, [&](int r, const QString& c) {
    if (r == 0) sent.append(c.trimmed());
  });

  CatchpointSpec cp1;
  cp1.kind = CatchpointSpec::Kind::Syscall;
  cp1.filter = QStringLiteral("read");
  CatchpointSpec cp2;
  cp2.kind = CatchpointSpec::Kind::Syscall;
  cp2.filter = QStringLiteral("write");

  coord.insertCatchpoint(cp1);
  coord.insertCatchpoint(cp2);
  QCOMPARE(sent.size(), 2);
  static const QRegularExpression tokRe(QStringLiteral("^(\\d+)-interpreter-exec"));
  const int tok1 = tokRe.match(sent.at(0)).captured(1).toInt();
  const int tok2 = tokRe.match(sent.at(1)).captured(1).toInt();
  QVERIFY(tok1 > 0 && tok2 > tok1);

  const auto beforeCancel = coord.activeCatchpoints();
  QCOMPARE(beforeCancel.size(), 2);
  const int handle1NegId = beforeCancel.at(0).gdbId;

  // Cancel cp1 while both syscall catchpoints are still in flight.
  sent.clear();
  coord.removeCatchpoint(handle1NegId);
  QCOMPARE(coord.activeCatchpoints().size(), 1);

  // GDB emits =breakpoint-created followed by tok1^done for cancelled cp1.
  // ID 21 must be deleted immediately and must NOT be misbound to cp2.
  coord.processGdbOutput(0, QStringLiteral("=breakpoint-created,bkpt={number=\"21\",type=\"catchpoint\",disp=\"keep\",enabled=\"y\"}\n"));
  coord.processGdbOutput(0, QStringLiteral("%1^done\n").arg(tok1));
  QVERIFY(sent.contains(QStringLiteral("-break-delete 21")));
  QCOMPARE(coord.catchpointGdbIdForRank(21, 0), -1);

  // Now GDB emits =breakpoint-created followed by tok2^done for surviving cp2.
  coord.processGdbOutput(0, QStringLiteral("=breakpoint-created,bkpt={number=\"22\",type=\"catchpoint\",disp=\"keep\",enabled=\"y\"}\n"));
  coord.processGdbOutput(0, QStringLiteral("%1^done\n").arg(tok2));
  QCOMPARE(coord.catchpointGdbIdForRank(22, 0), 22);
  QCOMPARE(coord.activeCatchpoints().first().gdbId, 22);
}

void TestGdbCoordinator::testSinglePassMiUnescapePreservesEscapedBackslash() {
  // Single-pass unescaping must turn `\\n` into literal `\n` (backslash + 'n'), NOT backslash + newline.
  QCOMPARE(mi::unescapeMiString(QStringLiteral("a\\\\nb\\\\tc\\\\\\\"d")),
           QStringLiteral("a\\nb\\tc\\\"d"));
  QCOMPARE(mi::unescapeMiString(QStringLiteral("line1\\nline2\\t\\\"q\\\"")),
           QStringLiteral("line1\nline2\t\"q\""));
}

void TestGdbCoordinator::testMiArgumentQuotingAndInjectionRejection() {
  GdbRankCoordinator coord;
  coord.initializeMockSession(1);
  stopMockRank(coord, 0, QStringLiteral("/tmp/my path/app.cpp"), 12);

  QStringList sent;
  connect(&coord, &GdbRankCoordinator::commandSentToGdb, [&](int r, const QString& c) {
    if (r == 0) sent.append(c.trimmed());
  });

  // Valid arguments must be quoted cleanly.
  coord.readMemory(0, QStringLiteral("&(vec)"), 40);
  QVERIFY(sent.contains(QStringLiteral("-data-read-memory-bytes \"&(vec)\" 40")));

  sent.clear();
  coord.registerWatchVariable(QStringLiteral("my_struct.field"));
  QVERIFY(sent.contains(QStringLiteral("300000-var-create - * \"my_struct.field\"")));

  sent.clear();
  coord.insertTemporaryBreakpoint(QStringLiteral("/tmp/my path/app.cpp"), 15, QStringLiteral("a == 1"), 0);
  QVERIFY(sent.contains(QStringLiteral("-break-insert -t -c \"a == 1\" \"/tmp/my path/app.cpp:15\"")));

  sent.clear();
  coord.requestDisassemblyFallback(0);
  QVERIFY(sent.contains(QStringLiteral("200-data-disassemble -f \"/tmp/my path/app.cpp\" -l 12 -n 30 -- 0")));

  sent.clear();
  coord.createVariableObject(0, QStringLiteral("var_1_arr"), QStringLiteral("arr"));
  QVERIFY(sent.contains(QStringLiteral("-var-create var_1_arr * \"arr\"")));

  sent.clear();
  coord.evaluateTokenizedAddress(0, 10042, QStringLiteral("arr"));
  QVERIFY(sent.contains(QStringLiteral("10042-data-evaluate-expression \"&(arr)\"")));

  // Newline, CR, NUL, and shell metacharacter injections must be rejected without emitting any MI commands.
  sent.clear();
  coord.readMemory(0, QStringLiteral("0x1000\n-exec-continue"), 16);
  coord.readMemory(0, QStringLiteral("0x1000; shell id"), 16);
  coord.registerWatchVariable(QStringLiteral("x\n-exec-continue"));
  coord.requestPluginTypeQuery(0, QStringLiteral("x\r\n-exec-continue"));
  coord.insertTemporaryBreakpoint(QStringLiteral("/tmp/a.cpp\n-exec-continue"), 5);
  coord.createVariableObject(0, QStringLiteral("bad;var"), QStringLiteral("x"));
  coord.createVariableObject(0, QStringLiteral("var_1_x"), QStringLiteral("x\n-exec-continue"));
  coord.evaluateTokenizedAddress(0, 10043, QStringLiteral("x; rm -rf /"));
  QVERIFY2(sent.isEmpty(), qPrintable(sent.join(QLatin1Char('\n'))));
}

void TestGdbCoordinator::testCrossThreadLanguageSyncStopAllCleanupAndVarChildCancel() {
  GdbRankCoordinator coord;
  coord.initializeMockSession(1);
  stopMockRank(coord, 0, QStringLiteral("/tmp/main.cpp"), 10);
  QCOMPARE(coord.activeLanguageForRank(0), SourceLanguage::Cpp);

  QStringList sent;
  connect(&coord, &GdbRankCoordinator::commandSentToGdb, [&](int r, const QString& c) {
    if (r == 0) sent.append(c.trimmed());
  });

  // 1. Cross-thread selectStackFrame must defer 215-gdb-show language until 202^done updates currentFile and SourceLanguage.
  coord.selectStackFrame(0, 2, 0);
  QVERIFY(sent.contains(QStringLiteral("202-stack-list-frames 0 63")));
  QVERIFY(!sent.contains(QStringLiteral("215-gdb-show language")));

  sent.clear();
  coord.processGdbOutput(
      0,
      QStringLiteral("202^done,stack=[frame={level=\"0\",addr=\"0x402000\",func=\"solver_step_\",fullname=\"/tmp/kernel.f90\",line=\"33\"}]\n"));
  QCOMPARE(coord.activeLanguageForRank(0), SourceLanguage::Fortran);
  QVERIFY(sent.contains(QStringLiteral("215-gdb-show language")));

  // 2. *running cancels in-flight requestVariableChildren queries and defers -var-delete until next *stopped.
  QSignalSpy varChildSpy(&coord, &IBackendCoordinator::variableChildrenUpdated);
  sent.clear();
  coord.requestVariableChildren(0, QStringLiteral("mesh"));
  QCOMPARE(sent.size(), 1);
  static const QRegularExpression varCreateTokRe(QStringLiteral("^(\\d+)-var-create"));
  const int vcTok = varCreateTokRe.match(sent.first()).captured(1).toInt();
  QVERIFY(vcTok >= 4000);

  // Deliver -var-create success so rootVarObj="var9" is allocated, then immediately transition to *running.
  sent.clear();
  coord.processGdbOutput(0, QStringLiteral("%1^done,name=\"var9\",numchild=\"2\",value=\"{...}\",type=\"Mesh\"\n").arg(vcTok));
  QVERIFY(sent.size() == 1 && sent.first().contains(QStringLiteral("-var-list-children")));
  const int vlTok = sent.first().section(QLatin1Char('-'), 0, 0).toInt();

  sent.clear();
  coord.processGdbOutput(0, QStringLiteral("*running,thread-id=\"all\"\n"));
  QCOMPARE(varChildSpy.count(), 1);
  QVERIFY(varChildSpy.at(0).at(2).toList().isEmpty());
  QVERIFY(sent.isEmpty());  // Must NOT write -var-delete while rank is running.

  // Late -var-list-children reply arriving while running must be ignored without sending follow-up commands.
  coord.processGdbOutput(0, QStringLiteral("%1^done,numchild=\"1\",children=[child={name=\"var9.public\",exp=\"public\",numchild=\"1\"}]\n").arg(vlTok));
  QVERIFY(sent.isEmpty());

  // Next *stopped drains the deferred -var-delete "var9".
  stopMockRank(coord, 0, QStringLiteral("/tmp/kernel.f90"), 34);
  QVERIFY(sent.contains(QStringLiteral("-var-delete \"var9\"")));

  // 3. Parse legacy and GDB 16+ `info checkpoints` formats; empty 213^done clears stale checkpoints.
  QSignalSpy cpSpy(&coord, &IBackendCoordinator::checkpointsReady);
  coord.createCheckpoint(0, QStringLiteral("pre-step"));
  coord.processGdbOutput(0, QStringLiteral("~\"checkpoint 1: fork returned pid 1234.\\n\"\n212^done\n"));

  // Legacy GDB format (no Active column, optional leading '*').
  coord.requestCheckpoints(0);
  coord.processGdbOutput(
      0, QStringLiteral("~\"*  0 process 1230 at 0x401000, file main.cpp, line 5\\n\"\n"
                        "~\"   1 process 1234 at 0x401000, file main.cpp, line 10\\n\"\n"
                        "213^done\n"));
  const auto legacyCps = coord.checkpointsForRank(0);
  QCOMPARE(legacyCps.size(), 2);
  QCOMPARE(legacyCps[0].id, 0);
  QCOMPARE(legacyCps[0].forkPid, qint64(1230));
  QCOMPARE(legacyCps[0].location, QStringLiteral("0x401000, file main.cpp, line 5"));
  QVERIFY(legacyCps[0].active);
  QCOMPARE(legacyCps[1].id, 1);
  QCOMPARE(legacyCps[1].forkPid, qint64(1234));
  QCOMPARE(legacyCps[1].location, QStringLiteral("0x401000, file main.cpp, line 10"));
  QCOMPARE(legacyCps[1].note, QStringLiteral("pre-step"));
  QVERIFY(!legacyCps[1].active);

  // GDB 16+ format (header row, optional leading '-' or '*', and `y`/`n` Active column).
  coord.requestCheckpoints(0);
  coord.processGdbOutput(
      0, QStringLiteral("~\"Id Active Target Id       Frame\\n\"\n"
                        "~\"-  0 y      process 1635808 at 0x000000000040050c, file .../main.c, line 33\\n\"\n"
                        "~\"   1 n      process 1635867 at 0x000000000040050c, file .../main.c, line 33\\n\"\n"
                        "213^done\n"));
  const auto gdb16Cps = coord.checkpointsForRank(0);
  QCOMPARE(gdb16Cps.size(), 2);
  QCOMPARE(gdb16Cps[0].id, 0);
  QCOMPARE(gdb16Cps[0].forkPid, qint64(1635808));
  QCOMPARE(gdb16Cps[0].location, QStringLiteral("0x000000000040050c, file .../main.c, line 33"));
  QVERIFY(gdb16Cps[0].active);
  QCOMPARE(gdb16Cps[1].id, 1);
  QCOMPARE(gdb16Cps[1].forkPid, qint64(1635867));
  QCOMPARE(gdb16Cps[1].location, QStringLiteral("0x000000000040050c, file .../main.c, line 33"));
  QCOMPARE(gdb16Cps[1].note, QStringLiteral("pre-step"));
  QVERIFY(!gdb16Cps[1].active);

  // GDB 18+ format after `restart 1` (`0 n` inactive, `*  1 y` active).
  coord.requestCheckpoints(0);
  coord.processGdbOutput(
      0, QStringLiteral("~\"  Id Active Target Id       Frame\\n\"\n"
                        "~\"   0 n      process 1635808 at 0x00007ffff7d91681, <__libc_start_call_main>\\n\"\n"
                        "~\"*  1 y      process 1635867 at 0x000000000040050c, file .../main.c, line 33\\n\"\n"
                        "213^done\n"));
  const auto gdb18Cps = coord.checkpointsForRank(0);
  QCOMPARE(gdb18Cps.size(), 2);
  QCOMPARE(gdb18Cps[0].id, 0);
  QVERIFY(!gdb18Cps[0].active);
  QCOMPARE(gdb18Cps[1].id, 1);
  QVERIFY(gdb18Cps[1].active);
  QCOMPARE(gdb18Cps[1].note, QStringLiteral("pre-step"));

  coord.requestCheckpoints(0);
  coord.processGdbOutput(0, QStringLiteral("213^done\n"));
  QVERIFY(coord.checkpointsForRank(0).isEmpty());
  QVERIFY(cpSpy.count() >= 4);

  // Start a pending completion capture, then call stopAll() and verify no stale consoleCompletionsReady leaks.
  QSignalSpy compSpy(&coord, &IBackendCoordinator::consoleCompletionsReady);
  coord.requestConsoleCompletions(QStringLiteral("print "));
  coord.stopAll();
  coord.initializeMockSession(1);
  stopMockRank(coord, 0);
  coord.processGdbOutput(0, QStringLiteral("~\"unsolicited stream line\\n\"\n"));
  QCOMPARE(compSpy.count(), 0);
}

void TestGdbCoordinator::testProcessAttachComparatorCatchpointIdsAndStepBroadcast() {
  // 1. Strict weak ordering on mixed ranked (>= 0) and unranked (-1) ProcessEntry objects.
  QList<ProcessEntry> entries;
  auto mk = [](pid_t pid, int rank) {
    ProcessEntry e;
    e.pid = pid;
    e.mpiRank = rank;
    return e;
  };
  entries << mk(500, -1) << mk(100, 2) << mk(300, -1) << mk(200, 0) << mk(150, 1) << mk(120, 1) << mk(400, -2);
  for (int i = 0; i < entries.size(); ++i) {
    QVERIFY(!compareProcessEntriesForAttach(entries[i], entries[i]));  // Irreflexivity
    for (int j = 0; j < entries.size(); ++j) {
      if (compareProcessEntriesForAttach(entries[i], entries[j])) {
        QVERIFY(!compareProcessEntriesForAttach(entries[j], entries[i]));  // Asymmetry
        for (int k = 0; k < entries.size(); ++k) {
          if (compareProcessEntriesForAttach(entries[j], entries[k])) {
            QVERIFY(compareProcessEntriesForAttach(entries[i], entries[k]));  // Transitivity
          }
        }
      }
    }
  }
  std::sort(entries.begin(), entries.end(), compareProcessEntriesForAttach);
  QCOMPARE(entries[0].mpiRank, 0);
  QCOMPARE(entries[1].mpiRank, 1);
  QCOMPARE(entries[1].pid, static_cast<pid_t>(120));
  QCOMPARE(entries[2].mpiRank, 1);
  QCOMPARE(entries[2].pid, static_cast<pid_t>(150));
  QCOMPARE(entries[3].mpiRank, 2);
  QVERIFY(entries[4].mpiRank < 0 && entries[5].mpiRank < 0 && entries[6].mpiRank < 0);

  // 2. Catchpoint ID matching distinguishes negative -handleId from positive GDB breakpoint IDs.
  GdbRankCoordinator coord;
  coord.initializeMockSession(2);
  stopMockRank(coord, 0);
  stopMockRank(coord, 1);

  QList<QPair<int, QString>> sent;
  connect(&coord, &GdbRankCoordinator::commandSentToGdb, [&](int r, const QString& cmd) {
    sent.append({r, cmd.trimmed()});
  });

  CatchpointSpec cp1;
  cp1.kind = CatchpointSpec::Kind::CppThrow;
  CatchpointSpec cp2;
  cp2.kind = CatchpointSpec::Kind::CppCatch;
  coord.insertCatchpoint(cp1);  // handleId = 1
  coord.insertCatchpoint(cp2);  // handleId = 2
  QCOMPARE(coord.activeCatchpoints().size(), 2);

  // Extract MI tokens issued on rank 0 for cp1 and cp2, and bind cp1 -> GDB #5, cp2 -> GDB #1.
  QList<int> rank0Tokens;
  for (const auto& [r, cmd] : sent) {
    if (r == 0 && cmd.contains(QLatin1String("-catch-"))) {
      rank0Tokens.append(cmd.section(QLatin1Char('-'), 0, 0).toInt());
    }
  }
  QCOMPARE(rank0Tokens.size(), 2);
  coord.processGdbOutput(0, QStringLiteral("%1^done,bkpt={number=\"5\"}\n").arg(rank0Tokens[0]));
  coord.processGdbOutput(0, QStringLiteral("%1^done,bkpt={number=\"1\"}\n").arg(rank0Tokens[1]));

  // Positive ID 1 must resolve to cp2 (gdbId == 1), NOT cp1 (handleId == 1).
  QCOMPARE(coord.catchpointGdbIdForRank(1, 0), 1);
  QCOMPARE(coord.catchpointGdbIdForRank(-1, 0), 5);
  QCOMPARE(coord.catchpointGdbIdForRank(5, 0), 5);

  sent.clear();
  coord.removeCatchpoint(1);  // Must delete GDB #1 (cp2) and keep cp1 (GDB #5).
  QCOMPARE(coord.activeCatchpoints().size(), 1);
  QCOMPARE(coord.activeCatchpoints()[0].gdbId, 5);
  bool deletedBkpt1 = false;
  bool deletedBkpt5 = false;
  for (const auto& [r, cmd] : sent) {
    if (r == 0 && cmd == QLatin1String("-break-delete 1")) deletedBkpt1 = true;
    if (r == 0 && cmd == QLatin1String("-break-delete 5")) deletedBkpt5 = true;
  }
  QVERIFY(deletedBkpt1);
  QVERIFY(!deletedBkpt5);

  // 3. stepInstruction(-1) broadcasts -exec-step-instruction to every stopped rank.
  sent.clear();
  coord.stepInstruction(-1);
  int rank0Steps = 0, rank1Steps = 0;
  for (const auto& [r, cmd] : sent) {
    if (cmd == QLatin1String("-exec-step-instruction")) {
      if (r == 0) ++rank0Steps;
      if (r == 1) ++rank1Steps;
    }
  }
  QCOMPARE(rank0Steps, 1);
  QCOMPARE(rank1Steps, 1);

  // 4. Launch environment parsing preserves spaces, '=', and empty values and lets project env override HPC env.
  const auto mergedEnv = GdbRankCoordinator::mergeUserLaunchEnvironment(
      QStringLiteral("FOO=from_hpc\nHPC_ONLY=hello hpc\n# comment\n"),
      QStringLiteral("FOO=bar baz\nEQ=a=b\nEMPTY=\n\nBADLINE\r\n"));
  QCOMPARE(mergedEnv.value(QStringLiteral("FOO")), QStringLiteral("bar baz"));
  QCOMPARE(mergedEnv.value(QStringLiteral("EQ")), QStringLiteral("a=b"));
  QVERIFY(mergedEnv.contains(QStringLiteral("EMPTY")));
  QCOMPARE(mergedEnv.value(QStringLiteral("EMPTY")), QString());
  QCOMPARE(mergedEnv.value(QStringLiteral("HPC_ONLY")), QStringLiteral("hello hpc"));
  QVERIFY(!mergedEnv.contains(QStringLiteral("BADLINE")));

  const QStringList gdbEnvCmds = GdbRankCoordinator::buildGdbSetEnvironmentCommands(mergedEnv);
  QCOMPARE(gdbEnvCmds, (QStringList{
                           QStringLiteral("-gdb-set environment EMPTY=\n"),
                           QStringLiteral("-gdb-set environment EQ=a=b\n"),
                           QStringLiteral("-gdb-set environment FOO=bar baz\n"),
                           QStringLiteral("-gdb-set environment HPC_ONLY=hello hpc\n"),
                       }));

  // 5. Scheduler locking mode validation, persistence, and broadcast to all ranks.
  QString lockErr;
  QVERIFY(!coord.setSchedulerLockingMode(QStringLiteral("bogus"), &lockErr));
  QVERIFY(lockErr.contains(QStringLiteral("Invalid scheduler-locking mode")));

  for (const QString& mode : {QStringLiteral("step"), QStringLiteral("replay"),
                              QStringLiteral("on"), QStringLiteral("off")}) {
    sent.clear();
    lockErr.clear();
    QVERIFY2(coord.setSchedulerLockingMode(mode, &lockErr), qPrintable(lockErr));
    QCOMPARE(coord.schedulerLockingMode(), mode);
    int r0 = 0;
    int r1 = 0;
    const QString expectedCmd = QStringLiteral("-gdb-set scheduler-locking %1").arg(mode);
    for (const auto& [r, cmd] : sent) {
      if (cmd == expectedCmd) {
        if (r == 0) ++r0;
        if (r == 1) ++r1;
      }
    }
    QCOMPARE(r0, 1);
    QCOMPARE(r1, 1);
  }

  // 6. Core dump loading rejects empty, missing, and directory paths with explicit diagnostics.
  QString coreErr;
  QVERIFY(!coord.loadCoreDump(QString(), QString(), &coreErr));
  QVERIFY(coreErr.contains(QStringLiteral("does not exist or is not readable")));

  QTemporaryDir coreTmp;
  QVERIFY(coreTmp.isValid());
  coreErr.clear();
  QVERIFY(!coord.loadCoreDump(coreTmp.filePath(QStringLiteral("missing.core")), QString(), &coreErr));
  QVERIFY(coreErr.contains(QStringLiteral("does not exist or is not readable")));

  coreErr.clear();
  QVERIFY(!coord.loadCoreDump(coreTmp.path(), QString(), &coreErr));
  QVERIFY(coreErr.contains(QStringLiteral("does not exist or is not readable")));
}
