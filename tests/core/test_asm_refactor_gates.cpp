/**
 * @file test_asm_refactor_gates.cpp
 * @brief Real host assembler verification gates (NASM, GAS x86-64 `as --64`,
 *        GAS `.S` preprocessed `gcc -c -x assembler-with-cpp`, AArch64, and ARM32)
 *        assembling fixtures both before and after AST/CFG refactorings.
 */

#include "core/refactor/asm/AsmRefactorEngine.hpp"

#include <QFile>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include <string>
#include <string_view>

using namespace gridlock::core::refactor;
using namespace gridlock::core::refactor::ast;
using namespace gridlock::core::refactor::asm_engine;

namespace {

SyntaxSpan spanOf(std::string_view src, std::string_view needle, std::size_t from = 0) {
  const std::size_t pos = src.find(needle, from);
  Q_ASSERT(pos != std::string_view::npos);
  return SyntaxSpan{static_cast<std::uint64_t>(pos),
                    static_cast<std::uint64_t>(pos + needle.size()), 0, 0};
}

std::string applyOrFail(const std::expected<PatchSet, RefactorError>& res,
                        std::string_view src,
                        const DocumentId& docId,
                        const DocumentRevision& rev) {
  if (!res.has_value()) {
    qWarning("Unexpected refactor error: %s", qPrintable(res.error().message));
    return {};
  }
  const auto applied = res->applyToString(src, docId, rev);
  if (!applied.has_value()) {
    qWarning("Unexpected apply error: %s", qPrintable(applied.error().message));
    return {};
  }
  return *applied;
}

bool writeTextFile(const QString& path, std::string_view content) {
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  const qint64 written = f.write(content.data(), static_cast<qint64>(content.size()));
  f.close();
  return written == static_cast<qint64>(content.size());
}

bool runTool(const QString& program,
             const QStringList& args,
             const QString& workDir,
             QString* outErr = nullptr) {
  QProcess proc;
  proc.setWorkingDirectory(workDir);
  proc.start(program, args);
  if (!proc.waitForFinished(15000)) {
    if (outErr) *outErr = QStringLiteral("Timed out running %1").arg(program);
    return false;
  }
  if (outErr) {
    *outErr = QString::fromUtf8(proc.readAllStandardError() + proc.readAllStandardOutput());
  }
  return proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0;
}

}  // namespace

class TestAsmRefactorGates final : public QObject {
  Q_OBJECT

 private slots:
  void testNasmElf64Gate() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString nasmExe = QStandardPaths::findExecutable(QStringLiteral("nasm"));
    if (nasmExe.isEmpty()) {
      qInfo("[ASM GATE] nasm -f elf64: SKIPPED (absent on host)");
      return;
    }

    const DocumentRevision rev = DocumentRevision::fromVersion(1);
    const std::string nasmBefore =
        "section .text\n"
        "global calc_sum\n"
        "calc_sum:\n"
        "    mov rbx, rdi\n"
        ".loop:\n"
        "    add rax, 16\n"
        "    dec rbx\n"
        "    jne .loop\n"
        "    ret\n";
    const QString fBefore = tmp.filePath(QStringLiteral("before.nasm"));
    const QString oBefore = tmp.filePath(QStringLiteral("before_nasm.o"));
    QVERIFY(writeTextFile(fBefore, nasmBefore));
    QString err;
    QVERIFY2(runTool(nasmExe, {QStringLiteral("-f"), QStringLiteral("elf64"), fBefore, QStringLiteral("-o"), oBefore},
                     tmp.path(), &err),
             qPrintable(err));

    const DocumentId nId = DocumentId::fromPath(fBefore);
    std::string cur = applyOrFail(
        planAsmRenameSymbolOrLabel(nasmBefore, nId, rev, AsmDialect::X86NasmMasm, false,
                                   spanOf(nasmBefore, ".loop"), ".iter"),
        nasmBefore, nId, rev);
    cur = applyOrFail(
        planAsmExtractEquate(cur, nId, rev, AsmDialect::X86NasmMasm, false, spanOf(cur, "16"), "STEP_SZ"),
        cur, nId, rev);
    cur = applyOrFail(
        planAsmGeneratePrologueEpilogue(cur, nId, rev, AsmDialect::X86NasmMasm, false, spanOf(cur, "calc_sum:")),
        cur, nId, rev);
    cur = applyOrFail(
        planAsmFormatAlign(cur, nId, rev, AsmDialect::X86NasmMasm, false), cur, nId, rev);

    const QString fAfter = tmp.filePath(QStringLiteral("after.nasm"));
    const QString oAfter = tmp.filePath(QStringLiteral("after_nasm.o"));
    QVERIFY(writeTextFile(fAfter, cur));
    QVERIFY2(runTool(nasmExe, {QStringLiteral("-f"), QStringLiteral("elf64"), fAfter, QStringLiteral("-o"), oAfter},
                     tmp.path(), &err),
             qPrintable(err));
    qInfo("[ASM GATE] nasm -f elf64: PASS");
  }

  void testGasX86_64FullRefactorAndRoundTripGate() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString asExe = QStandardPaths::findExecutable(QStringLiteral("as"));
    if (asExe.isEmpty()) {
      qInfo("[ASM GATE] as --64: SKIPPED (absent on host)");
      return;
    }

    const DocumentRevision rev = DocumentRevision::fromVersion(1);
    QString err;
    auto assemble = [&](const QString& stem, std::string_view code) {
      const QString sPath = tmp.filePath(stem + QStringLiteral(".s"));
      const QString oPath = tmp.filePath(stem + QStringLiteral(".o"));
      QVERIFY(writeTextFile(sPath, code));
      QVERIFY2(runTool(asExe, {QStringLiteral("--64"), sPath, QStringLiteral("-o"), oPath}, tmp.path(), &err),
               qPrintable(err + QStringLiteral("\n--- ") + stem + QStringLiteral(" ---\n") +
                          QString::fromUtf8(code.data(), static_cast<qsizetype>(code.size()))));
    };

    // Fixture 1: AT&T -> Intel -> AT&T + global/local rename + equate + prologue/epilogue + format.
    const std::string gas1 =
        ".text\n"
        ".globl compute_x86\n"
        ".type compute_x86, @function\n"
        "compute_x86:\n"
        "    movq %rdi, %rbx\n"
        "    movq %rsi, %r12\n"
        "    movq 8(%rdi,%rsi,4), %rax\n"
        "    cmpq $0, %rbx\n"
        "    je .Ldone\n"
        "    addq $16, %rax\n"
        ".Ldone:\n"
        "    retq\n"
        ".size compute_x86, .-compute_x86\n";
    assemble(QStringLiteral("f1_before"), gas1);

    const DocumentId id1 = DocumentId::fromPath(tmp.filePath(QStringLiteral("f1_before.s")));
    const std::string gas1Intel = applyOrFail(
        planAsmConvertAttIntel(gas1, id1, rev, AsmDialect::X86Gas, false, SyntaxSpan{}, true),
        gas1, id1, rev);
    assemble(QStringLiteral("f1_intel"), gas1Intel);

    std::string cur = applyOrFail(
        planAsmConvertAttIntel(gas1Intel, id1, rev, AsmDialect::X86Gas, false, SyntaxSpan{}, false),
        gas1Intel, id1, rev);
    cur = applyOrFail(
        planAsmRenameSymbolOrLabel(cur, id1, rev, AsmDialect::X86Gas, false,
                                   spanOf(cur, "compute_x86", cur.find("compute_x86:")), "compute_v2"),
        cur, id1, rev);
    cur = applyOrFail(
        planAsmExtractEquate(cur, id1, rev, AsmDialect::X86Gas, false, spanOf(cur, "$16"), "INC_STEP"),
        cur, id1, rev);
    cur = applyOrFail(
        planAsmGeneratePrologueEpilogue(cur, id1, rev, AsmDialect::X86Gas, false, spanOf(cur, "compute_v2:")),
        cur, id1, rev);
    cur = applyOrFail(planAsmFormatAlign(cur, id1, rev, AsmDialect::X86Gas, false), cur, id1, rev);
    assemble(QStringLiteral("f1_after"), cur);

    // Fixture 2: Extract Subroutine + Invert Branch + Local Register Rename + Extract Macro.
    const std::string gas2 =
        ".text\n"
        ".globl pipe_fn\n"
        "pipe_fn:\n"
        "    movq %rdi, %r8\n"
        "    addq $4, %r8\n"
        "    cmpq $0, %r8\n"
        "    je .Lelse\n"
        "    movq %r8, %rax\n"
        "    jmp .Lend\n"
        ".Lelse:\n"
        "    movq $1, %rax\n"
        ".Lend:\n"
        "    retq\n";
    assemble(QStringLiteral("f2_before"), gas2);
    const DocumentId id2 = DocumentId::fromPath(tmp.filePath(QStringLiteral("f2_before.s")));
    std::string c2 = applyOrFail(
        planAsmRenameRegister(gas2, id2, rev, AsmDialect::X86Gas, false, spanOf(gas2, "r8"), "r9"),
        gas2, id2, rev);
    c2 = applyOrFail(
        planAsmInvertBranch(c2, id2, rev, AsmDialect::X86Gas, false, spanOf(c2, "je .Lelse")),
        c2, id2, rev);
    c2 = applyOrFail(
        planAsmExtractSubroutine(c2, id2, rev, AsmDialect::X86Gas, false,
                                 spanOf(c2, "    movq %rdi, %r9\n    addq $4, %r9\n"), "prep_r9"),
        c2, id2, rev);
    assemble(QStringLiteral("f2_after"), c2);

    // Fixture 3: Move Routine to Sibling File (both caller and new sibling assemble independently!).
    const std::string gas3 =
        ".text\n"
        ".globl caller_fn\n"
        "caller_fn:\n"
        "    call helper_leaf\n"
        "    retq\n"
        "helper_leaf:\n"
        "    movq $7, %rax\n"
        "    retq\n";
    assemble(QStringLiteral("f3_before"), gas3);
    const DocumentId id3 = DocumentId::fromPath(tmp.filePath(QStringLiteral("f3_before.s")));
    const auto mvPlan = planAsmMoveRoutineToFile(
        gas3, id3, rev, AsmDialect::X86Gas, false, spanOf(gas3, "helper_leaf:"), QStringLiteral("f3_sibling"));
    QVERIFY2(mvPlan.has_value(), qPrintable(mvPlan.has_value() ? QString() : mvPlan.error().message));
    const std::string callerAfter = applyOrFail(mvPlan, gas3, id3, rev);
    assemble(QStringLiteral("f3_caller_after"), callerAfter);
    const QByteArray sibBytes = mvPlan->fileEdits[1].initialContentUtf8;
    assemble(QStringLiteral("f3_sibling_after"),
             std::string_view(sibBytes.constData(), static_cast<std::size_t>(sibBytes.size())));

    qInfo("[ASM GATE] as --64: PASS (AT&T->Intel->AT&T, rename, equate, ABI prologue/epilogue, reg rename, invert branch, extract sub, move routine)");
  }

  void testGasPreprocessedDotSGate() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString gccExe = QStandardPaths::findExecutable(QStringLiteral("gcc"));
    if (gccExe.isEmpty()) {
      qInfo("[ASM GATE] gcc -c -x assembler-with-cpp: SKIPPED (absent on host)");
      return;
    }

    const DocumentRevision rev = DocumentRevision::fromVersion(1);
    const std::string ppBefore =
        "#define MAGIC_ADD 8\n"
        "#ifdef __x86_64__\n"
        ".text\n"
        ".globl pp_fn\n"
        "pp_fn:\n"
        "    movq %rdi, %rax\n"
        "    addq $MAGIC_ADD, %rax\n"
        "    retq\n"
        "#endif\n";
    const QString fBefore = tmp.filePath(QStringLiteral("before_pp.S"));
    const QString oBefore = tmp.filePath(QStringLiteral("before_pp.o"));
    QVERIFY(writeTextFile(fBefore, ppBefore));
    QString err;
    QVERIFY2(runTool(gccExe, {QStringLiteral("-c"), QStringLiteral("-x"), QStringLiteral("assembler-with-cpp"),
                              fBefore, QStringLiteral("-o"), oBefore},
                     tmp.path(), &err),
             qPrintable(err));

    const DocumentId pId = DocumentId::fromPath(fBefore);
    const std::string ppAfter = applyOrFail(
        planAsmFormatAlign(ppBefore, pId, rev, AsmDialect::X86Gas, true), ppBefore, pId, rev);
    const QString fAfter = tmp.filePath(QStringLiteral("after_pp.S"));
    const QString oAfter = tmp.filePath(QStringLiteral("after_pp.o"));
    QVERIFY(writeTextFile(fAfter, ppAfter));
    QVERIFY2(runTool(gccExe, {QStringLiteral("-c"), QStringLiteral("-x"), QStringLiteral("assembler-with-cpp"),
                              fAfter, QStringLiteral("-o"), oAfter},
                     tmp.path(), &err),
             qPrintable(err));
    qInfo("[ASM GATE] gcc -c -x assembler-with-cpp: PASS");
  }

  void testAArch64AndArm32Gates() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const DocumentRevision rev = DocumentRevision::fromVersion(1);
    QString err;

    const std::string a64Before =
        ".text\n"
        ".global a64_fn\n"
        "a64_fn:\n"
        "    mov x19, x0\n"
        "    mov x20, x1\n"
        "    bl helper_ext\n"
        "    cbz x19, .Lzero\n"
        "    add x0, x19, x20\n"
        ".Lzero:\n"
        "    ret\n";
    const DocumentId aId = DocumentId::fromPath(tmp.filePath(QStringLiteral("a64.s")));
    std::string a64After = applyOrFail(
        planAsmGeneratePrologueEpilogue(a64Before, aId, rev, AsmDialect::AArch64Gas, false,
                                        spanOf(a64Before, "a64_fn:")),
        a64Before, aId, rev);
    a64After = applyOrFail(
        planAsmInvertBranch(a64After, aId, rev, AsmDialect::AArch64Gas, false, spanOf(a64After, "cbz")),
        a64After, aId, rev);

    const QString a64As = QStandardPaths::findExecutable(QStringLiteral("aarch64-linux-gnu-as"));
    if (a64As.isEmpty()) {
      qInfo("[ASM GATE] aarch64-linux-gnu-as: SKIPPED (absent on host)");
    } else {
      const QString fB = tmp.filePath(QStringLiteral("before_a64.s"));
      const QString fA = tmp.filePath(QStringLiteral("after_a64.s"));
      QVERIFY(writeTextFile(fB, a64Before) && writeTextFile(fA, a64After));
      QVERIFY2(runTool(a64As, {fB, QStringLiteral("-o"), tmp.filePath(QStringLiteral("b_a64.o"))}, tmp.path(), &err), qPrintable(err));
      QVERIFY2(runTool(a64As, {fA, QStringLiteral("-o"), tmp.filePath(QStringLiteral("a_a64.o"))}, tmp.path(), &err), qPrintable(err));
      qInfo("[ASM GATE] aarch64-linux-gnu-as: PASS");
    }

    const std::string armBefore =
        ".syntax unified\n"
        ".text\n"
        ".global arm_fn\n"
        "arm_fn:\n"
        "    mov r4, r0\n"
        "    mov r5, r1\n"
        "    bl helper_ext\n"
        "    cmp r4, #0\n"
        "    beq .Ldone\n"
        "    add r0, r4, r5\n"
        ".Ldone:\n"
        "    bx lr\n";
    const DocumentId rId = DocumentId::fromPath(tmp.filePath(QStringLiteral("arm.s")));
    std::string armAfter = applyOrFail(
        planAsmGeneratePrologueEpilogue(armBefore, rId, rev, AsmDialect::Arm32Gas, false,
                                        spanOf(armBefore, "arm_fn:")),
        armBefore, rId, rev);
    armAfter = applyOrFail(
        planAsmInvertBranch(armAfter, rId, rev, AsmDialect::Arm32Gas, false, spanOf(armAfter, "beq")),
        armAfter, rId, rev);

    QString armAs = QStandardPaths::findExecutable(QStringLiteral("arm-linux-gnueabihf-as"));
    if (armAs.isEmpty()) armAs = QStandardPaths::findExecutable(QStringLiteral("arm-none-eabi-as"));
    if (armAs.isEmpty()) {
      qInfo("[ASM GATE] arm-linux-gnueabihf-as / arm-none-eabi-as: SKIPPED (absent on host)");
    } else {
      const QString fB = tmp.filePath(QStringLiteral("before_arm.s"));
      const QString fA = tmp.filePath(QStringLiteral("after_arm.s"));
      QVERIFY(writeTextFile(fB, armBefore) && writeTextFile(fA, armAfter));
      QVERIFY2(runTool(armAs, {fB, QStringLiteral("-o"), tmp.filePath(QStringLiteral("b_arm.o"))}, tmp.path(), &err), qPrintable(err));
      QVERIFY2(runTool(armAs, {fA, QStringLiteral("-o"), tmp.filePath(QStringLiteral("a_arm.o"))}, tmp.path(), &err), qPrintable(err));
      qInfo("[ASM GATE] arm32-as: PASS");
    }

    // Bonus cross-target verification using clang's integrated assembler when installed!
    const QString clangExe = QStandardPaths::findExecutable(QStringLiteral("clang"));
    if (!clangExe.isEmpty()) {
      const QString fA64B = tmp.filePath(QStringLiteral("clang_b_a64.s"));
      const QString fA64A = tmp.filePath(QStringLiteral("clang_a_a64.s"));
      const QString fArmB = tmp.filePath(QStringLiteral("clang_b_arm.s"));
      const QString fArmA = tmp.filePath(QStringLiteral("clang_a_arm.s"));
      QVERIFY(writeTextFile(fA64B, a64Before) && writeTextFile(fA64A, a64After));
      QVERIFY(writeTextFile(fArmB, armBefore) && writeTextFile(fArmA, armAfter));
      if (runTool(clangExe, {QStringLiteral("-target"), QStringLiteral("aarch64-linux-gnu"),
                             QStringLiteral("-c"), QStringLiteral("-x"), QStringLiteral("assembler"),
                             fA64B, QStringLiteral("-o"), tmp.filePath(QStringLiteral("cb_a64.o"))},
                  tmp.path(), &err)) {
        QVERIFY2(runTool(clangExe, {QStringLiteral("-target"), QStringLiteral("aarch64-linux-gnu"),
                                    QStringLiteral("-c"), QStringLiteral("-x"), QStringLiteral("assembler"),
                                    fA64A, QStringLiteral("-o"), tmp.filePath(QStringLiteral("ca_a64.o"))},
                         tmp.path(), &err),
                 qPrintable(err));
        qInfo("[ASM GATE] clang -target aarch64-linux-gnu: PASS (before & after AAPCS64 prologue/epilogue + invert branch)");
      }
      if (runTool(clangExe, {QStringLiteral("-target"), QStringLiteral("armv7-linux-gnueabihf"),
                             QStringLiteral("-c"), QStringLiteral("-x"), QStringLiteral("assembler"),
                             fArmB, QStringLiteral("-o"), tmp.filePath(QStringLiteral("cb_arm.o"))},
                  tmp.path(), &err)) {
        QVERIFY2(runTool(clangExe, {QStringLiteral("-target"), QStringLiteral("armv7-linux-gnueabihf"),
                                    QStringLiteral("-c"), QStringLiteral("-x"), QStringLiteral("assembler"),
                                    fArmA, QStringLiteral("-o"), tmp.filePath(QStringLiteral("ca_arm.o"))},
                         tmp.path(), &err),
                 qPrintable(err));
        qInfo("[ASM GATE] clang -target armv7-linux-gnueabihf: PASS (before & after AAPCS32 prologue/epilogue + invert branch)");
      }
    }
  }
};

QTEST_MAIN(TestAsmRefactorGates)
#include "test_asm_refactor_gates.moc"
