/**
 * @file test_asm_refactor_engine.cpp
 * @brief Comprehensive unit and live host-assembler tests for GridLock's AST/CFG-backed
 *        Assembly refactoring engine (NASM, GAS x86-64 AT&T/Intel, AArch64, ARM32).
 */

#include "core/refactor/RefactorRegistry.hpp"
#include "core/refactor/RefactorService.hpp"
#include "core/refactor/RefactorValidator.hpp"
#include "core/refactor/asm/AsmCfgLiveness.hpp"
#include "core/refactor/asm/AsmDialectProfile.hpp"
#include "core/refactor/asm/AsmIsaTables.hpp"
#include "core/refactor/asm/AsmParser.hpp"
#include "core/refactor/asm/AsmRefactorEngine.hpp"
#include "core/refactor/asm/AsmTokens.hpp"
#include "core/refactor/languages/AsmRefactorActions.hpp"
#include "core/refactor/languages/AsmRefactorProvider.hpp"
#include "core/refactor/languages/BuiltinRefactorProviders.hpp"

#include <QtTest>

#include <string>
#include <string_view>
#include <unordered_map>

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
    qWarning("Unexpected PatchSet apply error: %s", qPrintable(applied.error().message));
    return {};
  }
  return *applied;
}

bool hasWarningContaining(const PatchSet& patch, std::string_view sub) {
  const QString needle = QString::fromUtf8(sub.data(), static_cast<qsizetype>(sub.size()));
  for (const QString& w : patch.warnings) {
    if (w.contains(needle, Qt::CaseInsensitive)) return true;
  }
  return false;
}

}  // namespace

class TestAsmRefactorEngine final : public QObject {
  Q_OBJECT

 private slots:
  void testLexerAndParserAllDialectsAndOpaqueGuards() {
    // 1. NASM: `;` inside string literal, `.local` parent ownership, `%%macro`, `%define` vs `%assign`.
    const std::string nasm =
        "%define MAX_N 16\n"
        "%assign CNT 1\n"
        "%macro SAVE_ALL 1\n"
        "%%skip:\n"
        "    mov rax, %1\n"
        "%endmacro\n"
        "section .data\n"
        "msg db \"a;b\", 0\n"
        "section .text\n"
        "global func_a\n"
        "func_a:\n"
        ".loop:\n"
        "    dec rcx ; trailing comment\n"
        "    jne .loop\n"
        "    ret\n"
        "func_b:\n"
        ".loop:\n"
        "    jmp func_a.loop\n";
    const AsmProgram nasmProg = parseAsm(nasm, AsmDialect::X86NasmMasm, false);
    QVERIFY(nasmProg.statements.size() > 5);
    QCOMPARE(nasmProg.source, nasm);
    QVERIFY(!nasmProg.stream.hasUnterminatedConstruct);

    bool sawMsgStr = false;
    for (const AsmDataDef& d : nasmProg.dataDefs) {
      if (d.labelName == "msg" && d.isString) {
        sawMsgStr = true;
        QVERIFY(!d.items.empty());
        QCOMPARE(d.items.front().text, std::string("\"a;b\""));
      }
    }
    QVERIFY(sawMsgStr);

    int localLoops = 0;
    bool sawFuncALocal = false;
    bool sawFuncBLocal = false;
    bool sawMacroLocal = false;
    for (const AsmLabelDef& lbl : nasmProg.labels) {
      if (lbl.kind == AsmLabelKind::NasmLocal && lbl.name == ".loop") {
        ++localLoops;
        if (lbl.parentLabelName == "func_a") sawFuncALocal = true;
        if (lbl.parentLabelName == "func_b") sawFuncBLocal = true;
      }
      if (lbl.kind == AsmLabelKind::NasmMacroLocal && lbl.name == "%%skip") {
        sawMacroLocal = true;
      }
    }
    QCOMPARE(localLoops, 2);
    QVERIFY(sawFuncALocal);
    QVERIFY(sawFuncBLocal);
    QVERIFY(sawMacroLocal);

    bool sawDefineImmutable = false;
    bool sawAssignMutable = false;
    for (const AsmDirective& dir : nasmProg.directives) {
      if (dir.symbolName == "MAX_N" && !dir.isMutableEquate) sawDefineImmutable = true;
      if (dir.symbolName == "CNT" && dir.isMutableEquate) sawAssignMutable = true;
    }
    QVERIFY(sawDefineImmutable);
    QVERIFY(sawAssignMutable);

    // 2. GAS x86-64: AT&T vs `.intel_syntax noprefix` mode switch inside one file + `;` separator.
    const std::string gasSwitch =
        ".text\n"
        "f:\n"
        "    movq $1, %rax; addq $2, %rax # att comment\n"
        ".intel_syntax noprefix\n"
        "    mov rbx, 3\n"
        ".att_syntax prefix\n"
        "    retq\n";
    const AsmProgram gasProg = parseAsm(gasSwitch, AsmDialect::X86Gas, false);
    QVERIFY(gasProg.instructions.size() >= 4);
    QCOMPARE(gasProg.instructions[0].syntaxMode, AsmSyntaxMode::GasAtt);
    QCOMPARE(gasProg.instructions[1].syntaxMode, AsmSyntaxMode::GasAtt);
    QCOMPARE(gasProg.instructions[2].syntaxMode, AsmSyntaxMode::GasIntelNoprefix);
    QCOMPARE(gasProg.instructions[3].syntaxMode, AsmSyntaxMode::GasAtt);

    // 3. GAS AArch64: `//`, `/* */`, `#imm`, `:lo12:sym`, pre/post-indexed `[x0, #16]!`.
    const std::string a64 =
        ".text\n"
        "entry:\n"
        "    /* block comment */\n"
        "    adrp x0, sym // page\n"
        "    add x0, x0, :lo12:sym\n"
        "    stp x29, x30, [sp, #-16]!\n"
        "    ldr x1, [x0], #16\n"
        "    ret\n";
    const AsmProgram a64Prog = parseAsm(a64, AsmDialect::AArch64Gas, false);
    QCOMPARE(a64Prog.instructions.size(), static_cast<std::size_t>(5));
    QCOMPARE(a64Prog.instructions[1].operands.size(), static_cast<std::size_t>(3));
    QCOMPARE(a64Prog.instructions[1].operands[2].relocPrefix, std::string(":lo12:"));
    QCOMPARE(a64Prog.instructions[1].operands[2].symbolName, std::string("sym"));
    QVERIFY(a64Prog.instructions[2].operands[2].hasPreIndexWriteback);
    QVERIFY(a64Prog.instructions[3].operands[1].hasPostIndexWriteback);

    // 4. GAS ARM32: `@` comments vs `\@` inside `.macro`, `{r4-r7, lr}` register ranges.
    const std::string arm32 =
        ".syntax unified\n"
        ".macro M1\n"
        ".Lm_\\@:\n"
        "    nop\n"
        ".endm\n"
        ".text\n"
        "fn:\n"
        "    push {r4-r7, lr} @ save regs\n"
        "    pop {r4-r7, pc}\n";
    const AsmProgram armProg = parseAsm(arm32, AsmDialect::Arm32Gas, false);
    QVERIFY(!armProg.macros.empty());
    QVERIFY(armProg.macros.front().hasDynamicPaste);
    bool sawExpandedRegList = false;
    for (const AsmInstruction& ins : armProg.instructions) {
      if (ins.mnemonic == "push" && !ins.operands.empty() &&
          ins.operands.front().kind == AsmOperandKind::RegList) {
        const auto& regs = ins.operands.front().regListRegs;
        sawExpandedRegList = (regs.size() == 5 && regs[0] == "r4" && regs[3] == "r7" && regs[4] == "lr");
      }
    }
    QVERIFY(sawExpandedRegList);

    // 5. `.S` C-preprocessor directives marked Opaque; unclosed constructs terminate cleanly at EOF.
    const std::string preproc =
        "#ifdef USE_FAST\n"
        "#define SCALE 4\n"
        "    movq $SCALE, %rax\n"
        "#endif\n";
    const AsmProgram ppProg = parseAsm(preproc, AsmDialect::X86Gas, true);
    QVERIFY(ppProg.stream.opaqueLineCount >= 3);

    const std::string malformed =
        ".macro BROKEN a\n"
        "    movq $1, %rax\n"
        "    /* unterminated comment\n"
        "    .asciz \"unterminated\n";
    const AsmProgram malProg = parseAsm(malformed, AsmDialect::X86Gas, false);
    QVERIFY(malProg.stream.hasUnterminatedConstruct);
    QVERIFY(!malProg.macros.empty());
    QVERIFY(!malProg.macros.front().isClosed);
  }

  void testIsaAliasesAndCfgFlagLiveness() {
    // 1. Register alias equivalence classes.
    const auto rax = lookupRegister("rax", AsmDialect::X86NasmMasm);
    const auto eax = lookupRegister("eax", AsmDialect::X86NasmMasm);
    const auto ax = lookupRegister("ax", AsmDialect::X86NasmMasm);
    const auto al = lookupRegister("al", AsmDialect::X86NasmMasm);
    const auto ah = lookupRegister("ah", AsmDialect::X86NasmMasm);
    QVERIFY(rax.has_value() && eax.has_value() && ax.has_value() && al.has_value() && ah.has_value());
    QCOMPARE(rax->canonId, eax->canonId);
    QCOMPARE(rax->canonId, ax->canonId);
    QCOMPARE(rax->canonId, al->canonId);
    QCOMPARE(rax->canonId, ah->canonId);

    const auto x0 = lookupRegister("x0", AsmDialect::AArch64Gas);
    const auto w0 = lookupRegister("w0", AsmDialect::AArch64Gas);
    const auto fp = lookupRegister("fp", AsmDialect::AArch64Gas);
    const auto x29 = lookupRegister("x29", AsmDialect::AArch64Gas);
    QVERIFY(x0.has_value() && w0.has_value() && fp.has_value() && x29.has_value());
    QCOMPARE(x0->canonId, w0->canonId);
    QCOMPARE(fp->canonId, x29->canonId);

    // 2. `syscall` clobbers rax, rcx, r11 and marks fixed registers.
    const std::string sysSrc =
        "section .text\n"
        "sys_fn:\n"
        "    mov eax, 1\n"
        "    syscall\n"
        "    ret\n";
    const AsmProgram sysProg = parseAsm(sysSrc, AsmDialect::X86NasmMasm, false);
    QVERIFY(sysProg.instructions.size() >= 2);
    const InstrEffect sysEff = analyzeInstructionEffect(sysProg.instructions[1], AsmDialect::X86NasmMasm);
    const auto rcx = lookupRegister("rcx", AsmDialect::X86NasmMasm);
    const auto r11 = lookupRegister("r11", AsmDialect::X86NasmMasm);
    QVERIFY(sysEff.writeRegs.test(rax->canonId));
    QVERIFY(sysEff.writeRegs.test(rcx->canonId));
    QVERIFY(sysEff.writeRegs.test(r11->canonId));
    QVERIFY(sysEff.fixedRegs.test(rcx->canonId));

    // 3. Flag liveness catches `cmp` -> `je` dependency across range boundary.
    const std::string flagSrc =
        "section .text\n"
        "check:\n"
        "    cmp rdi, rsi\n"
        "    je .eq\n"
        "    mov rax, 0\n"
        "    ret\n"
        ".eq:\n"
        "    mov rax, 1\n"
        "    ret\n";
    const AsmProgram flagProg = parseAsm(flagSrc, AsmDialect::X86NasmMasm, false);
    QVERIFY(!flagProg.routines.empty());
    const AsmRoutineCfg cfg = buildRoutineCfg(flagProg, 0);
    QVERIFY(cfg.converged);
    // Line 2 is `cmp rdi, rsi`; flags are live-out after line 2 because line 3 is `je .eq`!
    const AsmRangeLiveness cmpRange = analyzeRange(flagProg, cfg, 2, 2);
    QVERIFY(cmpRange.flagsLiveOut);
    // Line 3 (`je .eq`) has flags live-in!
    const AsmRangeLiveness jeRange = analyzeRange(flagProg, cfg, 3, 3);
    QVERIFY(jeRange.flagsLiveIn);
  }

  void testGlobalNasmLocalAndNumericRenames() {
    const DocumentId docId = DocumentId::fromPath(QStringLiteral("/tmp/rename.s"));
    const DocumentRevision rev = DocumentRevision::fromVersion(1);

    // 1. Global rename updates `.global`, `.type`, `.size`, `:lo12:sym`, `sym@PLT`.
    const std::string a64Global =
        ".text\n"
        ".global helper_fn\n"
        ".type helper_fn, %function\n"
        "helper_fn:\n"
        "    adrp x0, helper_fn\n"
        "    add x0, x0, :lo12:helper_fn\n"
        "    bl helper_fn@PLT\n"
        "    ret\n"
        ".size helper_fn, .-helper_fn\n";
    const auto gPlan = planAsmRenameSymbolOrLabel(
        a64Global, docId, rev, AsmDialect::AArch64Gas, false,
        spanOf(a64Global, "helper_fn", a64Global.find("helper_fn:")), "compute_step");
    QVERIFY2(gPlan.has_value(), qPrintable(gPlan.has_value() ? QString() : gPlan.error().message));
    const std::string gOut = applyOrFail(gPlan, a64Global, docId, rev);
    QVERIFY(gOut.find(".global compute_step\n") != std::string::npos);
    QVERIFY(gOut.find(".type compute_step, %function\n") != std::string::npos);
    QVERIFY(gOut.find(":lo12:compute_step\n") != std::string::npos);
    QVERIFY(gOut.find("bl compute_step@PLT\n") != std::string::npos);
    QVERIFY(gOut.find(".size compute_step, .-compute_step\n") != std::string::npos);

    // 2. NASM `.loop:` rename leaves second function's `.loop:` untouched AND updates `func_a.loop`!
    const std::string nasm =
        "section .text\n"
        "func_a:\n"
        ".loop:\n"
        "    dec rcx ; .loop comment\n"
        "    jne .loop\n"
        "    ret\n"
        "func_b:\n"
        ".loop:\n"
        "    dec rdx\n"
        "    jne .loop\n"
        "    jmp func_a.loop\n"
        "section .data\n"
        "msg db \".loop\", 0\n";
    const DocumentId nasmId = DocumentId::fromPath(QStringLiteral("/tmp/k.nasm"));
    const auto nPlan = planAsmRenameSymbolOrLabel(
        nasm, nasmId, rev, AsmDialect::X86NasmMasm, false,
        spanOf(nasm, ".loop", nasm.find("func_a:")), ".retry");
    QVERIFY2(nPlan.has_value(), qPrintable(nPlan.has_value() ? QString() : nPlan.error().message));
    const std::string nOut = applyOrFail(nPlan, nasm, nasmId, rev);
    QVERIFY(nOut.find("func_a:\n.retry:\n    dec rcx ; .loop comment\n    jne .retry\n") != std::string::npos);
    QVERIFY(nOut.find("func_b:\n.loop:\n    dec rdx\n    jne .loop\n") != std::string::npos);
    QVERIFY(nOut.find("jmp func_a.retry\n") != std::string::npos);
    QVERIFY(nOut.find("msg db \".loop\", 0\n") != std::string::npos);

    // 3. GAS numeric label `1:`/`1f`/`1b` renumbering skips unrelated scopes and refuses across Opaque.
    const std::string gasNum =
        ".text\n"
        "fn_a:\n"
        "    testq %rdi, %rdi\n"
        "    jz 1f\n"
        "1:\n"
        "    decq %rdi\n"
        "    jnz 1b\n"
        "    retq\n"
        "fn_b:\n"
        "    jmp 1f\n"
        "1:\n"
        "    retq\n";
    const auto numPlan = planAsmRenameSymbolOrLabel(
        gasNum, docId, rev, AsmDialect::X86Gas, false,
        spanOf(gasNum, "1:", gasNum.find("fn_a:")), "2");
    QVERIFY2(numPlan.has_value(), qPrintable(numPlan.has_value() ? QString() : numPlan.error().message));
    const std::string numOut = applyOrFail(numPlan, gasNum, docId, rev);
    QVERIFY(numOut.find("jz 2f\n2:\n    decq %rdi\n    jnz 2b\n") != std::string::npos);
    QVERIFY(numOut.find("fn_b:\n    jmp 1f\n1:\n") != std::string::npos);

    const std::string gasNumOpaque =
        ".text\n"
        "fn_o:\n"
        "    jz 1f\n"
        "#ifdef EXTRA\n"
        "1:\n"
        "#endif\n"
        "1:\n"
        "    retq\n";
    const auto numOpaquePlan = planAsmRenameSymbolOrLabel(
        gasNumOpaque, docId, rev, AsmDialect::X86Gas, true,
        spanOf(gasNumOpaque, "1:", gasNumOpaque.find("#endif")), "3");
    QVERIFY(!numOpaquePlan.has_value());

    // 4. NASM `%%macro` local label rename scoped strictly to enclosing `%macro`.
    const std::string nasmMac =
        "%macro M_A 0\n"
        "%%skip:\n"
        "    jmp %%skip\n"
        "%endmacro\n"
        "%macro M_B 0\n"
        "%%skip:\n"
        "    jmp %%skip\n"
        "%endmacro\n";
    const auto macPlan = planAsmRenameSymbolOrLabel(
        nasmMac, nasmId, rev, AsmDialect::X86NasmMasm, false,
        spanOf(nasmMac, "%%skip", nasmMac.find("M_A")), "%%done");
    QVERIFY2(macPlan.has_value(), qPrintable(macPlan.has_value() ? QString() : macPlan.error().message));
    const std::string macOut = applyOrFail(macPlan, nasmMac, nasmId, rev);
    QVERIFY(macOut.find("%macro M_A 0\n%%done:\n    jmp %%done\n%endmacro\n") != std::string::npos);
    QVERIFY(macOut.find("%macro M_B 0\n%%skip:\n    jmp %%skip\n%endmacro\n") != std::string::npos);

    // 5. Cross-file global symbol rename sets `requiresPreview = true` and updates sibling file atomically.
    const std::string fileA = ".text\n.global shared_kern\nshared_kern:\n    retq\n";
    const std::string fileB = ".text\n.extern shared_kern\ncaller:\n    call shared_kern\n    retq\n";
    const DocumentId idA = DocumentId::fromPath(QStringLiteral("/tmp/a.s"));
    SiblingFilesMap siblings;
    siblings["/tmp/b.s"] = {fileB, rev};
    const auto crossPlan = planAsmRenameSymbolOrLabel(
        fileA, idA, rev, AsmDialect::X86Gas, false, spanOf(fileA, "shared_kern:"), "fast_kern", &siblings);
    QVERIFY2(crossPlan.has_value(), qPrintable(crossPlan.has_value() ? QString() : crossPlan.error().message));
    QVERIFY(crossPlan->requiresPreview);
    QCOMPARE(crossPlan->fileEdits.size(), static_cast<std::size_t>(2));
    std::unordered_map<std::string, std::pair<std::string, DocumentRevision>> vfs;
    vfs["/tmp/a.s"] = {fileA, rev};
    vfs["/tmp/b.s"] = {fileB, rev};
    QVERIFY(crossPlan->applyTransactional(vfs).has_value());
    QVERIFY(vfs["/tmp/a.s"].first.find("fast_kern:") != std::string::npos);
    QVERIFY(vfs["/tmp/b.s"].first.find("call fast_kern") != std::string::npos);
  }

  void testEquatesDataRodataOrganizeAndMoveRoutine() {
    const DocumentId docId = DocumentId::fromPath(QStringLiteral("/tmp/data.s"));
    const DocumentId nasmId = DocumentId::fromPath(QStringLiteral("/tmp/data.nasm"));
    const DocumentRevision rev = DocumentRevision::fromVersion(1);

    // 1. Extract & Inline Equate (refuse inline after `.set` / `%assign` redefinition).
    const std::string eqSrc =
        ".text\n"
        ".equ STEP, 16\n"
        "fn:\n"
        "    addq $STEP, %rax\n"
        "    retq\n";
    const auto inlOk = planAsmInlineEquate(
        eqSrc, docId, rev, AsmDialect::X86Gas, false, spanOf(eqSrc, "STEP", eqSrc.find("addq")));
    QVERIFY2(inlOk.has_value(), qPrintable(inlOk.has_value() ? QString() : inlOk.error().message));
    const std::string inlOut = applyOrFail(inlOk, eqSrc, docId, rev);
    QVERIFY(inlOut.find("addq $16, %rax") != std::string::npos);

    const std::string setRedef =
        ".text\n"
        ".set STEP, 16\n"
        "fn:\n"
        "    addq $STEP, %rax\n"
        ".set STEP, 32\n"
        "    addq $STEP, %rax\n";
    QVERIFY(!planAsmInlineEquate(setRedef, docId, rev, AsmDialect::X86Gas, false,
                                 spanOf(setRedef, "STEP", setRedef.find("addq"))).has_value());

    const std::string nasmAssign =
        "%assign VAL 4\n"
        "%assign VAL 8\n"
        "section .text\n"
        "f:\n"
        "    mov rax, VAL\n";
    QVERIFY(!planAsmInlineEquate(nasmAssign, nasmId, rev, AsmDialect::X86NasmMasm, false,
                                 spanOf(nasmAssign, "VAL", nasmAssign.find("mov"))).has_value());

    // 2. Convert Data Directive Width + overflow refusal + layout warning.
    const std::string dataSrc =
        "section .data\n"
        "vals dd 10, 20\n"
        "big dq 500000\n";
    const auto widenPlan = planAsmConvertDataWidth(
        dataSrc, nasmId, rev, AsmDialect::X86NasmMasm, false,
        spanOf(dataSrc, "dd"), "dq");
    QVERIFY2(widenPlan.has_value(), qPrintable(widenPlan.has_value() ? QString() : widenPlan.error().message));
    QVERIFY(widenPlan->requiresPreview);
    QVERIFY(hasWarningContaining(*widenPlan, "layout"));
    const std::string widenOut = applyOrFail(widenPlan, dataSrc, nasmId, rev);
    QVERIFY(widenOut.find("vals dq 10, 20") != std::string::npos);
    // Narrowing `500000` into `db` must refuse overflow cleanly!
    QVERIFY(!planAsmConvertDataWidth(dataSrc, nasmId, rev, AsmDialect::X86NasmMasm, false,
                                     spanOf(dataSrc, "dq"), "db").has_value());

    // 3. Extract Data / String Literal to `.rodata` (preserves section switch back to `.text`).
    const std::string inlineData =
        ".text\n"
        "fn:\n"
        "    .asciz \"hello\"\n"
        "    retq\n";
    const auto roPlan = planAsmExtractToRodata(
        inlineData, docId, rev, AsmDialect::X86Gas, false,
        spanOf(inlineData, ".asciz \"hello\""), "str_hello");
    QVERIFY2(roPlan.has_value(), qPrintable(roPlan.has_value() ? QString() : roPlan.error().message));
    const std::string roOut = applyOrFail(roPlan, inlineData, docId, rev);
    QVERIFY(roOut.find(".section .rodata") != std::string::npos || roOut.find(".rodata") != std::string::npos);
    QVERIFY(roOut.find("str_hello:\n") != std::string::npos);
    QVERIFY(roOut.find(".text\n") != std::string::npos);

    // 4. Organize Header Directives without touching instruction sections.
    const std::string orgSrc =
        "global z_fn\n"
        "extern printf\n"
        "%include \"b.inc\"\n"
        "global a_fn\n"
        "%include \"a.inc\"\n"
        "extern malloc\n"
        "section .text\n"
        "a_fn:\n"
        "    ret\n";
    const auto orgPlan = planAsmOrganizeDirectives(orgSrc, nasmId, rev, AsmDialect::X86NasmMasm, false);
    QVERIFY2(orgPlan.has_value(), qPrintable(orgPlan.has_value() ? QString() : orgPlan.error().message));
    const std::string orgOut = applyOrFail(orgPlan, orgSrc, nasmId, rev);
    const std::size_t incPos = orgOut.find("%include \"a.inc\"");
    const std::size_t extPos = orgOut.find("extern malloc");
    const std::size_t glbPos = orgOut.find("global a_fn");
    QVERIFY(incPos != std::string::npos && extPos != std::string::npos && glbPos != std::string::npos);
    QVERIFY(incPos < extPos && extPos < glbPos);

    // 5. Move Routine to Sibling File adds `global`/`extern`, refuses PC-relative `end - start`.
    const std::string moveSrc =
        "section .text\n"
        "global main_fn\n"
        "main_fn:\n"
        "    call helper_fn\n"
        "    ret\n"
        "helper_fn:\n"
        ".done:\n"
        "    mov rax, 42\n"
        "    ret\n";
    const auto mvPlan = planAsmMoveRoutineToFile(
        moveSrc, nasmId, rev, AsmDialect::X86NasmMasm, false,
        spanOf(moveSrc, "helper_fn:"), QStringLiteral("helpers"));
    QVERIFY2(mvPlan.has_value(), qPrintable(mvPlan.has_value() ? QString() : mvPlan.error().message));
    QVERIFY(mvPlan->requiresPreview);
    QCOMPARE(mvPlan->fileEdits.size(), static_cast<std::size_t>(2));
    const std::string mvCaller = applyOrFail(mvPlan, moveSrc, nasmId, rev);
    QVERIFY(mvCaller.find("extern helper_fn") != std::string::npos);
    QVERIFY(mvCaller.find("helper_fn:") == std::string::npos);
    const QByteArray targetContent = mvPlan->fileEdits[1].initialContentUtf8;
    QVERIFY(targetContent.contains("global helper_fn"));
    QVERIFY(targetContent.contains("helper_fn:"));

    const std::string pcRelMove =
        "section .text\n"
        "start_fn:\n"
        "    mov rax, end_fn - start_fn\n"
        "    ret\n"
        "end_fn:\n"
        "    ret\n";
    QVERIFY(!planAsmMoveRoutineToFile(
                 pcRelMove, nasmId, rev, AsmDialect::X86NasmMasm, false,
                 spanOf(pcRelMove, "start_fn:"), QStringLiteral("other")).has_value());
  }

  void testSubroutineExtractInlineInvertBranchAndRegRename() {
    const DocumentId nasmId = DocumentId::fromPath(QStringLiteral("/tmp/ctl.nasm"));
    const DocumentId a64Id = DocumentId::fromPath(QStringLiteral("/tmp/ctl_a64.s"));
    const DocumentId armId = DocumentId::fromPath(QStringLiteral("/tmp/ctl_arm.s"));
    const DocumentRevision rev = DocumentRevision::fromVersion(1);

    // 1. Extract Subroutine: live-in/live-out/clobbered + red-zone/alignment/rsp-offset warnings!
    const std::string extSrc =
        "section .text\n"
        "global leaf_calc\n"
        "leaf_calc:\n"
        "    mov rax, [rsp + 8]\n"
        "    add rax, rdi\n"
        "    mov rcx, rax\n"
        "    add rax, rcx\n"
        "    ret\n";
    const auto extPlan = planAsmExtractSubroutine(
        extSrc, nasmId, rev, AsmDialect::X86NasmMasm, false,
        spanOf(extSrc, "    mov rax, [rsp + 8]\n    add rax, rdi\n    mov rcx, rax\n"),
        "calc_step");
    QVERIFY2(extPlan.has_value(), qPrintable(extPlan.has_value() ? QString() : extPlan.error().message));
    QVERIFY(extPlan->requiresPreview);
    QVERIFY(hasWarningContaining(*extPlan, "red zone"));
    QVERIFY(hasWarningContaining(*extPlan, "rsp"));
    const std::string extOut = applyOrFail(extPlan, extSrc, nasmId, rev);
    QVERIFY(extOut.find("call calc_step") != std::string::npos);
    QVERIFY(extOut.find("calc_step:") != std::string::npos);
    QVERIFY(extOut.find("live-in:") != std::string::npos);
    QVERIFY(extOut.find("live-out:") != std::string::npos);
    QVERIFY(extOut.find("clobbered:") != std::string::npos);

    // Refuse multi-exit selection cleanly!
    const std::string multiExit =
        "section .text\n"
        "f:\n"
        "    cmp rdi, 0\n"
        "    je .out1\n"
        "    cmp rdi, 1\n"
        "    je .out2\n"
        ".out1:\n"
        "    ret\n"
        ".out2:\n"
        "    ret\n";
    QVERIFY(!planAsmExtractSubroutine(
                 multiExit, nasmId, rev, AsmDialect::X86NasmMasm, false,
                 spanOf(multiExit, "    cmp rdi, 0\n    je .out1\n    cmp rdi, 1\n    je .out2\n"),
                 "bad_sub").has_value());

    // 2. Inline Subroutine renames colliding `.local` labels cleanly!
    const std::string inlSubSrc =
        "section .text\n"
        "caller:\n"
        ".done:\n"
        "    call callee\n"
        "    ret\n"
        "callee:\n"
        "    test rdi, rdi\n"
        "    jz .done\n"
        "    inc rdi\n"
        ".done:\n"
        "    ret\n";
    const auto inlSubPlan = planAsmInlineSubroutine(
        inlSubSrc, nasmId, rev, AsmDialect::X86NasmMasm, false,
        spanOf(inlSubSrc, "call callee"));
    QVERIFY2(inlSubPlan.has_value(), qPrintable(inlSubPlan.has_value() ? QString() : inlSubPlan.error().message));
    const std::string inlSubOut = applyOrFail(inlSubPlan, inlSubSrc, nasmId, rev);
    QVERIFY(inlSubOut.find("call callee") == std::string::npos);
    QVERIFY(inlSubOut.find(".done_inlined") != std::string::npos);

    // 3. Invert Branch across x86 (`je`<->`jne` + if-else swap), AArch64 (`cbz`<->`cbnz`, `b.eq`<->`b.ne`), ARM32 (`beq`<->`bne`).
    const std::string x86IfElse =
        "section .text\n"
        "f:\n"
        "    cmp rdi, 0\n"
        "    je .else_br\n"
        "    mov rax, 1\n"
        "    jmp .end_br\n"
        ".else_br:\n"
        "    mov rax, 2\n"
        ".end_br:\n"
        "    ret\n";
    const auto invX86 = planAsmInvertBranch(
        x86IfElse, nasmId, rev, AsmDialect::X86NasmMasm, false, spanOf(x86IfElse, "je .else_br"));
    QVERIFY2(invX86.has_value(), qPrintable(invX86.has_value() ? QString() : invX86.error().message));
    const std::string invX86Out = applyOrFail(invX86, x86IfElse, nasmId, rev);
    QVERIFY(invX86Out.find("jne .else_br") != std::string::npos);
    QVERIFY(invX86Out.find("mov rax, 2") < invX86Out.find("mov rax, 1"));

    const std::string a64Br =
        ".text\n"
        "f:\n"
        "    cbz x0, .Lskip\n"
        "    add x0, x0, #1\n"
        ".Lskip:\n"
        "    b.eq .Lend\n"
        "    mov x0, #0\n"
        ".Lend:\n"
        "    ret\n";
    const auto invCbz = planAsmInvertBranch(a64Br, a64Id, rev, AsmDialect::AArch64Gas, false, spanOf(a64Br, "cbz"));
    QVERIFY(invCbz.has_value());
    QVERIFY(applyOrFail(invCbz, a64Br, a64Id, rev).find("cbnz x0, .Lskip") != std::string::npos);
    const auto invBeq = planAsmInvertBranch(a64Br, a64Id, rev, AsmDialect::AArch64Gas, false, spanOf(a64Br, "b.eq"));
    QVERIFY(invBeq.has_value());
    QVERIFY(applyOrFail(invBeq, a64Br, a64Id, rev).find("b.ne .Lend") != std::string::npos);

    const std::string armBr =
        ".syntax unified\n"
        ".text\n"
        "f:\n"
        "    cmp r0, #0\n"
        "    beq .Lend\n"
        "    mov r0, #1\n"
        ".Lend:\n"
        "    bx lr\n";
    const auto invArm = planAsmInvertBranch(armBr, armId, rev, AsmDialect::Arm32Gas, false, spanOf(armBr, "beq"));
    QVERIFY(invArm.has_value());
    QVERIFY(applyOrFail(invArm, armBr, armId, rev).find("bne .Lend") != std::string::npos);

    // 4. Local Register Rename: `r8`->`r9` + sub-regs `r8d`/`r8b`; refuse live collision; refuse `syscall`-clobbered `rcx`!
    const std::string regOk =
        "section .text\n"
        "f:\n"
        "    mov r8, rdi\n"
        "    add r8d, 1\n"
        "    mov r8b, al\n"
        "    mov rax, r8\n"
        "    ret\n";
    const auto rrOk = planAsmRenameRegister(
        regOk, nasmId, rev, AsmDialect::X86NasmMasm, false, spanOf(regOk, "r8"), "r9");
    QVERIFY2(rrOk.has_value(), qPrintable(rrOk.has_value() ? QString() : rrOk.error().message));
    const std::string rrOut = applyOrFail(rrOk, regOk, nasmId, rev);
    QVERIFY(rrOut.find("mov r9, rdi") != std::string::npos);
    QVERIFY(rrOut.find("add r9d, 1") != std::string::npos);
    QVERIFY(rrOut.find("mov r9b, al") != std::string::npos);
    QVERIFY(rrOut.find("mov rax, r9") != std::string::npos);

    // Colliding live `r9` must be hard-refused!
    const std::string regCollide =
        "section .text\n"
        "f:\n"
        "    mov r9, rsi\n"
        "    mov r8, rdi\n"
        "    add r8, 1\n"
        "    add rax, r9\n"
        "    add rax, r8\n"
        "    ret\n";
    QVERIFY(!planAsmRenameRegister(
                 regCollide, nasmId, rev, AsmDialect::X86NasmMasm, false,
                 spanOf(regCollide, "r8"), "r9").has_value());

    // `syscall`-clobbered `rcx` must be hard-refused!
    const std::string regSyscall =
        "section .text\n"
        "f:\n"
        "    mov rcx, rdi\n"
        "    mov rax, 1\n"
        "    syscall\n"
        "    ret\n";
    QVERIFY(!planAsmRenameRegister(
                 regSyscall, nasmId, rev, AsmDialect::X86NasmMasm, false,
                 spanOf(regSyscall, "rcx"), "r10").has_value());
  }

  void testPrologueEpilogueStackAliasMacroAttIntelAndFormat() {
    const DocumentId nasmId = DocumentId::fromPath(QStringLiteral("/tmp/abi.nasm"));
    const DocumentId gasId = DocumentId::fromPath(QStringLiteral("/tmp/abi.s"));
    const DocumentId a64Id = DocumentId::fromPath(QStringLiteral("/tmp/abi_a64.s"));
    const DocumentId armId = DocumentId::fromPath(QStringLiteral("/tmp/abi_arm.s"));
    const DocumentRevision rev = DocumentRevision::fromVersion(1);

    // 1. Prologue/Epilogue: SysV AMD64 (`push`/`pop`), AAPCS64 (`stp`/`ldp` w/ `x29, x30`), AAPCS32 (`push {..., lr}`).
    const std::string x86Fn =
        "section .text\n"
        "work:\n"
        "    mov rbx, rdi\n"
        "    mov r12, rsi\n"
        "    call helper\n"
        "    lea rax, [rbx + r12]\n"
        "    ret\n";
    const auto pX86 = planAsmGeneratePrologueEpilogue(
        x86Fn, nasmId, rev, AsmDialect::X86NasmMasm, false, spanOf(x86Fn, "work:"));
    QVERIFY2(pX86.has_value(), qPrintable(pX86.has_value() ? QString() : pX86.error().message));
    const std::string pX86Out = applyOrFail(pX86, x86Fn, nasmId, rev);
    QVERIFY(pX86Out.find("push rbx") != std::string::npos);
    QVERIFY(pX86Out.find("push r12") != std::string::npos);
    QVERIFY(pX86Out.find("pop r12") != std::string::npos);
    QVERIFY(pX86Out.find("pop rbx") != std::string::npos);

    const std::string a64Fn =
        ".text\n"
        "work:\n"
        "    mov x19, x0\n"
        "    mov x20, x1\n"
        "    bl helper\n"
        "    add x0, x19, x20\n"
        "    ret\n";
    const auto pA64 = planAsmGeneratePrologueEpilogue(
        a64Fn, a64Id, rev, AsmDialect::AArch64Gas, false, spanOf(a64Fn, "work:"));
    QVERIFY2(pA64.has_value(), qPrintable(pA64.has_value() ? QString() : pA64.error().message));
    const std::string pA64Out = applyOrFail(pA64, a64Fn, a64Id, rev);
    QVERIFY(pA64Out.find("stp x29, x30, [sp, #-") != std::string::npos);
    QVERIFY(pA64Out.find("stp x19, x20") != std::string::npos);
    QVERIFY(pA64Out.find("ldp x29, x30") != std::string::npos);

    const std::string armFn =
        ".syntax unified\n"
        ".text\n"
        "work:\n"
        "    mov r4, r0\n"
        "    mov r5, r1\n"
        "    bl helper\n"
        "    add r0, r4, r5\n"
        "    bx lr\n";
    const auto pArm = planAsmGeneratePrologueEpilogue(
        armFn, armId, rev, AsmDialect::Arm32Gas, false, spanOf(armFn, "work:"));
    QVERIFY2(pArm.has_value(), qPrintable(pArm.has_value() ? QString() : pArm.error().message));
    const std::string pArmOut = applyOrFail(pArm, armFn, armId, rev);
    QVERIFY(pArmOut.find("push {r4, r5, lr}") != std::string::npos);
    QVERIFY(pArmOut.find("pop {r4, r5, pc}") != std::string::npos);

    // 2. Stack-Frame Slot Alias.
    const std::string slotSrc =
        "section .text\n"
        "f:\n"
        "    mov [rbp - 16], rdi\n"
        "    add rax, [rbp - 16]\n"
        "    ret\n";
    const auto slotPlan = planAsmExtractStackSlotAlias(
        slotSrc, nasmId, rev, AsmDialect::X86NasmMasm, false,
        spanOf(slotSrc, "[rbp - 16]"), "SLOT_ACC");
    QVERIFY2(slotPlan.has_value(), qPrintable(slotPlan.has_value() ? QString() : slotPlan.error().message));
    const std::string slotOut = applyOrFail(slotPlan, slotSrc, nasmId, rev);
    QVERIFY(slotOut.find("SLOT_ACC equ 16") != std::string::npos);
    QVERIFY(slotOut.find("[rbp - SLOT_ACC]") != std::string::npos);

    // 3. Extract Macro & Inline Simple Macro.
    const std::string macroSrc =
        "section .text\n"
        "f:\n"
        "    test rdi, rdi\n"
        "    jz .z\n"
        "    inc rdi\n"
        ".z:\n"
        "    ret\n";
    const auto mPlan = planAsmExtractMacro(
        macroSrc, nasmId, rev, AsmDialect::X86NasmMasm, false,
        spanOf(macroSrc, "    test rdi, rdi\n    jz .z\n    inc rdi\n.z:\n"), "INC_NONZERO");
    QVERIFY2(mPlan.has_value(), qPrintable(mPlan.has_value() ? QString() : mPlan.error().message));
    const std::string mOut = applyOrFail(mPlan, macroSrc, nasmId, rev);
    QVERIFY(mOut.find("%macro INC_NONZERO") != std::string::npos);
    QVERIFY(mOut.find("%%z:") != std::string::npos);
    QVERIFY(mOut.find("%endmacro") != std::string::npos);

    const std::string inlMacroSrc =
        ".macro ADD2 dst, src\n"
        "    addq \\src, \\dst\n"
        "    addq \\src, \\dst\n"
        ".endm\n"
        ".text\n"
        "f:\n"
        "    ADD2 %rax, %rdi\n"
        "    retq\n";
    const auto imPlan = planAsmInlineMacro(
        inlMacroSrc, gasId, rev, AsmDialect::X86Gas, false, spanOf(inlMacroSrc, "ADD2 %rax, %rdi"));
    QVERIFY2(imPlan.has_value(), qPrintable(imPlan.has_value() ? QString() : imPlan.error().message));
    const std::string imOut = applyOrFail(imPlan, inlMacroSrc, gasId, rev);
    QVERIFY(imOut.find("addq %rdi, %rax") != std::string::npos);

    // Inline macro refuses conditional `.if` / `.irp` control flow cleanly.
    const std::string condMacroSrc =
        ".macro BAD_M a\n"
        ".if \\a\n"
        "    nop\n"
        ".endif\n"
        ".endm\n"
        ".text\n"
        "f:\n"
        "    BAD_M 1\n"
        "    retq\n";
    QVERIFY(!planAsmInlineMacro(condMacroSrc, gasId, rev, AsmDialect::X86Gas, false,
                                spanOf(condMacroSrc, "BAD_M 1")).has_value());

    // 4. AT&T <-> Intel round-trip (operands, memory scale/disp, size hints, `cmpq` order, `retq`).
    const std::string attSrc =
        ".text\n"
        ".globl dot_step\n"
        "dot_step:\n"
        "    movq 8(%rdi,%rsi,4), %rax\n"
        "    addq $16, %rsp\n"
        "    cmpq %rsi, %rdi\n"
        "    retq\n";
    const auto toIntel = planAsmConvertAttIntel(
        attSrc, gasId, rev, AsmDialect::X86Gas, false, SyntaxSpan{}, true);
    QVERIFY2(toIntel.has_value(), qPrintable(toIntel.has_value() ? QString() : toIntel.error().message));
    QVERIFY(toIntel->requiresPreview);
    const std::string intelOut = applyOrFail(toIntel, attSrc, gasId, rev);
    QVERIFY2(intelOut.find(".intel_syntax noprefix") != std::string::npos, intelOut.c_str());
    QVERIFY2(intelOut.find("mov rax, qword ptr [rdi + rsi*4 + 8]") != std::string::npos, intelOut.c_str());
    QVERIFY2(intelOut.find("add rsp, 16") != std::string::npos, intelOut.c_str());
    QVERIFY2(intelOut.find("cmp rdi, rsi") != std::string::npos, intelOut.c_str());
    QVERIFY2(intelOut.find("ret\n") != std::string::npos, intelOut.c_str());

    const auto backAtt = planAsmConvertAttIntel(
        intelOut, gasId, rev, AsmDialect::X86Gas, false, SyntaxSpan{}, false);
    QVERIFY2(backAtt.has_value(), qPrintable(backAtt.has_value() ? QString() : backAtt.error().message));
    const std::string attRoundTrip = applyOrFail(backAtt, intelOut, gasId, rev);
    QVERIFY2(attRoundTrip.find("movq 8(%rdi,%rsi,4), %rax") != std::string::npos, attRoundTrip.c_str());
    QVERIFY2(attRoundTrip.find("addq $16, %rsp") != std::string::npos, attRoundTrip.c_str());
    QVERIFY2(attRoundTrip.find("cmpq %rsi, %rdi") != std::string::npos, attRoundTrip.c_str());
    QVERIFY2(attRoundTrip.find("retq\n") != std::string::npos, attRoundTrip.c_str());

    // 5. Column formatter keeps `#` `.S` directives at col 0 and preserves strings.
    const std::string uglyPp =
        "#ifdef USE_FAST\n"
        "#define VAL 4\n"
        "entry:\n"
        "  movq $VAL, %rax # load val\n"
        "  .asciz \"keep  spaces ; # here\"\n"
        "#endif\n";
    const auto fmtPlan = planAsmFormatAlign(uglyPp, gasId, rev, AsmDialect::X86Gas, true);
    QVERIFY2(fmtPlan.has_value(), qPrintable(fmtPlan.has_value() ? QString() : fmtPlan.error().message));
    const std::string fmtOut = applyOrFail(fmtPlan, uglyPp, gasId, rev);
    QVERIFY(fmtOut.find("#ifdef USE_FAST\n") == 0);
    QVERIFY(fmtOut.find("\n#define VAL 4\n") != std::string::npos);
    QVERIFY(fmtOut.find("\n#endif\n") != std::string::npos);
    QVERIFY(fmtOut.find("\"keep  spaces ; # here\"") != std::string::npos);

    // 6. Ambiguous mixed `.s` dialect refuses cleanly through provider with zero edits.
    RefactorRegistry reg;
    registerBuiltinRefactorProviders(reg);
    RefactorService svc(reg);
    const QByteArray mixed = QByteArrayLiteral("  movq %rax, %rbx\n  stp x29, x30, [sp, #-16]!\n");
    LanguageContext unkLang;
    unkLang.languageId = QStringLiteral("asm");
    const RefactorContext ambCtx{
        .document = DocumentSnapshot::fromUtf8(DocumentId::fromPath(QStringLiteral("/tmp/mixed.s")),
                                               rev, mixed, unkLang),
        .language = unkLang,
        .selection = ByteRange{ByteOffset{2}, ByteOffset{6}},
        .readOnly = false,
    };
    QCOMPARE(svc.checkAvailability(ambCtx, kAsmRenameLabelActionId).state, AvailabilityState::Ambiguous);
    QCOMPARE(svc.checkAvailability(ambCtx, kAsmExtractSubroutineActionId).state, AvailabilityState::Ambiguous);
    QCOMPARE(svc.checkAvailability(ambCtx, kAsmConvertAttIntelActionId).state, AvailabilityState::Ambiguous);

    // 7. Extract Subroutine across live flags (`cmp` before `je`) emits explicit flags warning!
    const std::string liveFlagsSrc =
        "section .text\n"
        "flag_fn:\n"
        "    cmp rdi, rsi\n"
        "    je .done\n"
        "    mov rax, 1\n"
        ".done:\n"
        "    ret\n";
    const auto lfPlan = planAsmExtractSubroutine(
        liveFlagsSrc, nasmId, rev, AsmDialect::X86NasmMasm, false,
        spanOf(liveFlagsSrc, "    cmp rdi, rsi\n"), "do_cmp");
    QVERIFY2(lfPlan.has_value(), qPrintable(lfPlan.has_value() ? QString() : lfPlan.error().message));
    QVERIFY(hasWarningContaining(*lfPlan, "flags"));
  }

  void testAsmDialectProfileDispatchAndSingleSourceProgram() {
    QVERIFY(IAsmDialectProfile::forDialect(AsmDialect::Unknown) == nullptr);
    QVERIFY(!AsmRefactorProvider::commentPrefixForDialect(AsmDialect::Unknown).has_value());

    const IAsmDialectProfile* nasm = IAsmDialectProfile::forDialect(AsmDialect::X86NasmMasm);
    const IAsmDialectProfile* gasX86 = IAsmDialectProfile::forDialect(AsmDialect::X86Gas);
    const IAsmDialectProfile* a64 = IAsmDialectProfile::forDialect(AsmDialect::AArch64Gas);
    const IAsmDialectProfile* arm32 = IAsmDialectProfile::forDialect(AsmDialect::Arm32Gas);
    QVERIFY(nasm != nullptr && gasX86 != nullptr && a64 != nullptr && arm32 != nullptr);

    QCOMPARE(nasm->commentPrefix(), std::string_view(";"));
    QVERIFY(!nasm->supportsBlockComments());
    QCOMPARE(nasm->formatEquate("SZ", "64"), std::string("SZ equ 64"));
    QCOMPARE(nasm->defaultSyntaxMode(), AsmSyntaxMode::IntelNasm);

    QCOMPARE(gasX86->commentPrefix(), std::string_view("#"));
    QVERIFY(gasX86->supportsBlockComments());
    QVERIFY(gasX86->supportsAttIntelConversion());
    QCOMPARE(gasX86->formatEquate("SZ", "64"), std::string(".equ SZ, 64"));

    QCOMPARE(a64->commentPrefix(), std::string_view("//"));
    QVERIFY(a64->supportsDotConditionBranch());
    QVERIFY(a64->supportsPostIndexMemWriteback());
    QCOMPARE(a64->invertBranchMnemonic("b.eq"), std::optional<std::string>("b.ne"));

    QCOMPARE(arm32->commentPrefix(), std::string_view("@"));
    QVERIFY(arm32->lexerOptions().supportsArmLiteralPool);
    QCOMPARE(arm32->formatRetInstruction(AsmSyntaxMode::GasArm32), std::string("    bx lr"));

    // Verify single-source AsmProgram owns source text cleanly without shadow AstArena.
    const std::string src = "section .text\nfn_ok:\n    ret\n";
    const AsmProgram prog = parseAsm(src, AsmDialect::X86NasmMasm, false);
    QCOMPARE(prog.source, src);
    QVERIFY(!prog.labels.empty());
    QCOMPARE(prog.textOf(prog.labels[0].nameSpan), std::string_view("fn_ok"));
  }
};

QTEST_MAIN(TestAsmRefactorEngine)
#include "test_asm_refactor_engine.moc"
