/**
 * @file AsmSyntaxRules.cpp
 * @brief Theme-aware x86/x86-64 (Intel & AT&T) and ARMv8/AArch64 assembly syntax highlighting.
 */

#include "AsmSyntaxRules.hpp"

#include <QRegularExpression>

namespace gridlock::ui {

namespace {

constexpr auto kCi = QRegularExpression::CaseInsensitiveOption;

bool isPreprocessorHashLine(const QString& text, int hashIdx) {
    for (int i = 0; i < hashIdx; ++i) {
        if (!text.at(i).isSpace()) return false;
    }
    static const QRegularExpression kPpRe(
        QStringLiteral("^#\\s*(?:include|define|undef|ifdef|ifndef|if|elif|else|endif|pragma|error|warning)\\b"));
    return kPpRe.match(text.mid(hashIdx)).hasMatch();
}

bool isArmImmediateHash(const QString& text, int hashIdx) {
    if (hashIdx + 1 >= text.length()) return false;
    const QChar next = text.at(hashIdx + 1);
    if (next.isDigit()) return true;
    if ((next == QLatin1Char('-') || next == QLatin1Char('+')) && hashIdx + 2 < text.length()) {
        return text.at(hashIdx + 2).isDigit();
    }
    return false;
}

}  // namespace

QVector<SyntaxHighlightRule> buildAsmSyntaxRules(const SyntaxTokenPalette& pal) {
    QVector<SyntaxHighlightRule> rules;
    rules.reserve(16);

    // 1. x86/x86-64 (Intel & AT&T) + ARMv8/AArch64 mnemonics.
    rules.append({QRegularExpression(
        QStringLiteral(
            "\\b(?:"
            // x86 / x86-64 core + AT&T size suffixes + SIMD/AVX
            "mov[bwlq]?|movz[bw][wlq]?|movs[bw][wlq]?|movzx|movsx|movsxd|movabs|"
            "v?mov(?:aps|apd|ups|upd|ss|sd|dqa|dqu|d|q)|"
            "lea[wlq]?|xchg[bwlq]?|cmpxchg[bwlq]?|xadd[bwlq]?|"
            "add[bwlq]?|adc[bwlq]?|sub[bwlq]?|sbb[bwlq]?|inc[bwlq]?|dec[bwlq]?|neg[bwlq]?|"
            "mul[bwlq]?|imul[bwlq]?|div[bwlq]?|idiv[bwlq]?|"
            "and[bwlq]?|or[bwlq]?|xor[bwlq]?|not[bwlq]?|"
            "shl[bwlq]?|shr[bwlq]?|sal[bwlq]?|sar[bwlq]?|rol[bwlq]?|ror[bwlq]?|"
            "cmp[bwlq]?|test[bwlq]?|bt[bwlq]?|bts[bwlq]?|btr[bwlq]?|btc[bwlq]?|"
            "jmp|je|jne|jz|jnz|jg|jge|jl|jle|ja|jae|jb|jbe|js|jns|jo|jno|jp|jnp|"
            "cmov(?:e|ne|z|nz|g|ge|l|le|a|ae|b|be|s|ns|o|no)|"
            "set(?:e|ne|z|nz|g|ge|l|le|a|ae|b|be)|"
            "call[q]?|ret[q]?|leave[q]?|enter|push[wlq]?|pop[wlq]?|pushf[q]?|popf[q]?|"
            "nop|int|syscall|sysret|sysenter|sysexit|cpuid|rdtsc|pause|hlt|ud2|endbr64|endbr32|"
            "v?(?:add|sub|mul|div|fma|fmadd|fmsub)(?:ps|pd|ss|sd)|v?pxor|v?pand|v?por|v?padd[bwdq]|"
            // ARMv8 / AArch64 core, branch, system, FP/NEON
            "movz|movk|movn|mvn|"
            "ldr[bhw]?|ldrs[bhw]|ldur|ldp|ldnp|ldxr|ldaxr|ldar|"
            "str[bhw]?|stur|stp|stnp|stxr|stlxr|stlr|"
            "adr|adrp|adds|subs|madd|msub|smull|umull|udiv|sdiv|"
            "orr|orn|eor|eon|bic|bics|ands|tst|lsl|lsr|asr|ror|ubfx|sbfx|bfi|bfxil|rev|rev16|rev32|clz|rbit|"
            "cmn|csel|csinc|csinv|csneg|cset|csetm|"
            "b\\.(?:eq|ne|cs|hs|cc|lo|mi|pl|vs|vc|hi|ls|ge|lt|gt|le|al)|"
            "b|bl|br|blr|cbz|cbnz|tbz|tbnz|svc|hvc|smc|brk|eret|"
            "mrs|msr|dsb|dmb|isb|wfe|wfi|sev|yield|prfm|"
            "fmov|fadd|fsub|fmul|fdiv|fmadd|fmsub|fcmp|fcvt|fsqrt|fabs|fneg|"
            "ld1|ld2|ld3|ld4|st1|st2|st3|st4|dup|ins|umov|smov|ext|tbl|zip1|zip2|uzp1|uzp2"
            ")\\b"),
        kCi),
        pal.keyword});

    // 2. Registers: AT&T %-prefixed, x86/x86-64 bare, and ARMv8/AArch64 GP/SIMD/system registers.
    rules.append({QRegularExpression(
        QStringLiteral(
            "(?:%[a-z][a-z0-9_]*\\b)|"
            "\\b(?:"
            // x86 / x86-64 GP, IP, flags, segments, x87, MMX, XMM/YMM/ZMM, opmask
            "r(?:ax|bx|cx|dx|si|di|bp|sp|ip|flags)|"
            "e(?:ax|bx|cx|dx|si|di|bp|sp|ip|flags)|"
            "[abcd][hlx]|si|di|bp|sp|sil|dil|bpl|spl|"
            "r(?:1[0-5]|[89])[dwb]?|"
            "[xyz]mm(?:3[01]|[12]?[0-9])|mm[0-7]|st[0-7]|k[0-7]|[cdefgs]s|cr[0-8]|dr[0-7]|"
            // ARMv8 / AArch64 GP, zero/SP/LR/FP/PC, SIMD/FP, system regs
            "[xwvqdsbh](?:3[01]|[12]?[0-9])|"
            "wsp|xzr|wzr|pc|fp|lr|nzcv|daif|fpcr|fpsr|tpidr_el[0-3]|tpidrro_el0|sp_el[0-3]|"
            "elr_el[1-3]|spsr_el[1-3]|vbar_el[1-3]|sctlr_el[1-3]|cntvct_el0|cntfrq_el0"
            ")\\b"),
        kCi),
        pal.type});

    // 3. GAS dot-directives, NASM directives, and C preprocessor lines (.S files).
    rules.append({QRegularExpression(
        QStringLiteral(
            "(?:^\\s*#\\s*(?:include|define|undef|ifdef|ifndef|if|elif|else|endif|pragma|error|warning)\\b[^\\r\\n]*)|"
            "(?:(?<![A-Za-z0-9_])\\.(?:text|data|bss|rodata|section|global|globl|local|weak|extern|"
            "type|size|align|p2align|balign|byte|2byte|4byte|8byte|short|word|hword|long|int|quad|xword|"
            "octa|float|double|ascii|asciz|string|zero|space|skip|fill|comm|lcomm|equ|set|macro|endm|"
            "rept|endr|if|ifdef|ifndef|else|endif|include|incbin|intel_syntax|att_syntax|arch|cpu|fpu|"
            "file|loc|ident|cfi_[a-z0-9_]+)\\b)|"
            "\\b(?:section|segment|global|extern|bits|org|equ|times|db|dw|dd|dq|dt|resb|resw|resd|resq|incbin)\\b"),
        kCi),
        pal.directive});

    // 4. Immediates and numeric literals: AT&T $imm, ARM #imm, 0x..., 0b..., NASM ...h, decimal.
    rules.append({QRegularExpression(
        QStringLiteral(
            "(?:[$#][+-]?(?:0[xX][0-9A-Fa-f_]+|0[bB][01_]+|\\d[0-9_]*))|"
            "(?:\\b0[xX][0-9A-Fa-f_]+\\b)|"
            "(?:\\b0[bB][01_]+\\b)|"
            "(?:\\b[0-9][0-9A-Fa-f_]*[hH]\\b)|"
            "(?:\\b\\d+\\b)")),
        pal.number});

    // 5. Labels (global, local .Lfoo:, numeric 1:) placed after numbers so numeric labels keep label color.
    rules.append({QRegularExpression(QStringLiteral("^\\s*(?:\\.[A-Za-z_][A-Za-z0-9_.$]*|[A-Za-z_][A-Za-z0-9_.$]*|\\d+):")),
                  pal.key});

    // 6. Quoted string and character literals.
    rules.append({QRegularExpression(QStringLiteral("\"(?:\\\\.|[^\"\\\\])*\"")), pal.string});
    rules.append({QRegularExpression(QStringLiteral("'(?:\\\\.|[^'\\\\])*'")), pal.string});

    return rules;
}

int highlightAsmSyntaxBlock(const QString& text,
                            int prevSubState,
                            const QVector<SyntaxHighlightRule>& rules,
                            const SyntaxTokenPalette& pal,
                            const SyntaxFormatFn& setFormat) {
    // Pass 1: apply lexical token rules before masking comments.
    for (const SyntaxHighlightRule& rule : rules) {
        auto it = rule.pattern.globalMatch(text);
        while (it.hasNext()) {
            const auto m = it.next();
            setFormat(m.capturedStart(), m.capturedLength(), rule.format);
        }
    }

    // Pass 2: stateful multi-line /* ... */ and quote/ARM-immediate/preprocessor-aware //, ;, # comments.
    bool inBlockComment = (prevSubState == 1);
    bool inDouble = false;
    bool inSingle = false;
    int blockStart = inBlockComment ? 0 : -1;
    const int n = text.length();

    for (int i = 0; i < n; ++i) {
        const QChar ch = text.at(i);
        const QChar next = (i + 1 < n) ? text.at(i + 1) : QChar();

        if (inBlockComment) {
            if (ch == QLatin1Char('*') && next == QLatin1Char('/')) {
                setFormat(blockStart, (i + 2) - blockStart, pal.comment);
                inBlockComment = false;
                blockStart = -1;
                ++i;
            }
            continue;
        }

        if (inDouble) {
            if (ch == QLatin1Char('\\')) ++i;
            else if (ch == QLatin1Char('"')) inDouble = false;
            continue;
        }
        if (inSingle) {
            if (ch == QLatin1Char('\\')) ++i;
            else if (ch == QLatin1Char('\'')) inSingle = false;
            continue;
        }

        if (ch == QLatin1Char('"')) { inDouble = true; continue; }
        if (ch == QLatin1Char('\'')) { inSingle = true; continue; }

        if (ch == QLatin1Char('/') && next == QLatin1Char('*')) {
            inBlockComment = true;
            blockStart = i;
            ++i;
            continue;
        }
        if ((ch == QLatin1Char('/') && next == QLatin1Char('/')) || ch == QLatin1Char(';')) {
            setFormat(i, n - i, pal.comment);
            return 0;
        }
        if (ch == QLatin1Char('#')) {
            if (!isPreprocessorHashLine(text, i) && !isArmImmediateHash(text, i)) {
                setFormat(i, n - i, pal.comment);
                return 0;
            }
        }
    }

    if (inBlockComment && blockStart >= 0) {
        setFormat(blockStart, n - blockStart, pal.comment);
        return 1;
    }
    return 0;
}

}  // namespace gridlock::ui
