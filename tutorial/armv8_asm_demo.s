// GridLock Interactive Tutorial: ARM64 (AArch64) AAPCS64 Assembly, NEON & FPCR
// ---------------------------------------------------------------------------
// Demonstrates:
//   1. Single-file `.s` compilation with `-g` on native `aarch64` Linux.
//   2. Automatic Disassembly + Registers & SIMD (x0-x30, sp, pc, nzcv/pstate,
//      v0-v31 NEON lanes, fpcr/fpsr) + Memory View ($sp) layout focus.
//   3. Control-flow instructions (`bl`, `b`, `b.ge`, `cbz`, `tbz`, `ret`)
//      decoded by Capstone (`CS_ARCH_ARM64`) into 2D CFG basic blocks.
//
// Guided Bug Hunt:
//   `sample_vec` holds four 64-bit integers {10, 20, 30, 40} (sum = 100).
//   `weighted_accumulate(sample_vec, 4, 2, 5)` should compute:
//       (10 + 20 + 30 + 40) * 2 + 5 = 205
//   Step instruction-by-instruction into `weighted_accumulate` and watch `x8`,
//   `x10`, `x0`, and `[sp, #0]`..`[sp, #24]` to spot why `accumulator` ends up
//   as 185 (0xb9) instead of 205 (0xcd).
// ---------------------------------------------------------------------------

.section .rodata
    .globl msg_banner
    .type msg_banner, %object
msg_banner:
    .asciz "[AArch64 ASM Demo] weighted_sum=%ld (expected=%ld) | status=%s\n"
    .size msg_banner, . - msg_banner

    .globl msg_ok
    .type msg_ok, %object
msg_ok:
    .asciz "OK"
    .size msg_ok, . - msg_ok

    .globl msg_mismatch
    .type msg_mismatch, %object
msg_mismatch:
    .asciz "MISMATCH (off-by-one index in weighted_accumulate)"
    .size msg_mismatch, . - msg_mismatch

.section .data
    .align 4
    .globl sample_vec
    .type sample_vec, %object
sample_vec:
    .quad 10, 20, 30, 40
    .size sample_vec, . - sample_vec

    .align 3
    .globl sample_count
    .type sample_count, %object
sample_count:
    .quad 4
    .size sample_count, 8

    .align 3
    .globl scale_factor
    .type scale_factor, %object
scale_factor:
    .quad 2
    .size scale_factor, 8

    .align 3
    .globl bias_offset
    .type bias_offset, %object
bias_offset:
    .quad 5
    .size bias_offset, 8

    .align 3
    .globl expected_sum
    .type expected_sum, %object
expected_sum:
    .quad 205
    .size expected_sum, 8

.section .bss
    .align 3
    .globl accumulator
    .type accumulator, %object
accumulator:
    .skip 8
    .size accumulator, 8

.section .text
    .extern printf

// ---------------------------------------------------------------------------
// int64_t weighted_accumulate(const int64_t* x0_vec,
//                             uint64_t       x1_count,
//                             int64_t        x2_scale,
//                             int64_t        x3_bias)
//
// Stack frame layout after `sub sp, sp, #32`:
//   [sp, #0x00] = running partial sum
//   [sp, #0x08] = loop index `i`
//   [sp, #0x10] = saved scale_factor (`x2`)
//   [sp, #0x18] = saved bias_offset  (`x3`)
// ---------------------------------------------------------------------------
    .align 2
    .globl weighted_accumulate
    .type weighted_accumulate, %function
weighted_accumulate:
    stp x29, x30, [sp, #-48]!
    mov x29, sp

    // Load first two 64-bit lanes into NEON v0.2d for Register View inspection
    ld1 {v0.2d}, [x0]
    addp d1, v0.2d

    // Initialize local stack slots visible in Variables -> Stack and MemView ($sp)
    mov x9, #0
    str x9, [sp, #16]
    str x2, [sp, #32]
    str x3, [sp, #40]

    // Early guard using cbz (exercises AArch64 conditional branch CFG edge)
    cbz x1, .Lloop_done

    // INTENTIONAL BUG: index starts at 1 instead of 0, skipping sample_vec[0] (10).
    // Fix by changing `mov x8, #1` to `mov x8, #0`.
    mov x8, #1
    str x8, [sp, #24]

.Lloop_check:
    cmp x8, x1
    b.ge .Lloop_done

.Lloop_body:
    ldr x10, [x0, x8, lsl #3]
    add x9, x9, x10
    str x9, [sp, #16]
    add x8, x8, #1
    str x8, [sp, #24]
    b .Lloop_check

.Lloop_done:
    ldr x2, [sp, #32]
    ldr x3, [sp, #40]
    madd x0, x9, x2, x3
    str x0, [sp, #16]

    ldp x29, x30, [sp], #48
    ret
    .size weighted_accumulate, . - weighted_accumulate

// ---------------------------------------------------------------------------
// int main(void)
// ---------------------------------------------------------------------------
    .align 2
    .globl main
    .type main, %function
main:
    stp x29, x30, [sp, #-16]!
    mov x29, sp

    adrp x0, sample_vec
    add x0, x0, :lo12:sample_vec
    adrp x4, sample_count
    ldr x1, [x4, :lo12:sample_count]
    adrp x4, scale_factor
    ldr x2, [x4, :lo12:scale_factor]
    adrp x4, bias_offset
    ldr x3, [x4, :lo12:bias_offset]
    bl weighted_accumulate

    // Persist return value into ELF .bss symbol `accumulator`
    adrp x4, accumulator
    str x0, [x4, :lo12:accumulator]

    // Compare computed accumulator against expected_sum (CFG diamond)
    adrp x4, expected_sum
    ldr x2, [x4, :lo12:expected_sum]
    cmp x0, x2
    b.eq .Lstatus_ok

.Lstatus_mismatch:
    adrp x3, msg_mismatch
    add x3, x3, :lo12:msg_mismatch
    b .Lprint_summary

.Lstatus_ok:
    adrp x3, msg_ok
    add x3, x3, :lo12:msg_ok

.Lprint_summary:
    adrp x4, accumulator
    ldr x1, [x4, :lo12:accumulator]
    adrp x4, expected_sum
    ldr x2, [x4, :lo12:expected_sum]
    adrp x0, msg_banner
    add x0, x0, :lo12:msg_banner
    bl printf

    mov w0, #0
    ldp x29, x30, [sp], #16
    ret
    .size main, . - main

.section .note.GNU-stack,"",%progbits
