# GridLock Interactive Tutorial: x86-64 System V ABI Assembly
# ---------------------------------------------------------------------------
# Demonstrates:
#   1. Single-file `.s` compilation with `-g -no-pie` (DWARF lines + ELF .symtab).
#   2. Automatic Disassembly + Registers + Memory View ($rsp) layout focus.
#   3. Live `[Registers & ELF Symbols]` inspection in the Variables dock:
#      - Core GPRs (`rdi`, `rsi`, `rdx`, `rcx`, `rax`, `r8`, `r10`, `rsp`, `rbp`, `rip`, `eflags`)
#      - Global `.data`/`.bss` ELF symbols (`msg_banner`, `sample_vec`, `accumulator`)
#      - Top-of-stack frame slots (`[rsp + 0x00]` .. `[rsp + 0x18]`)
#   4. Instruction-level stepping (`stepi`/`nexti`), 2D CFG basic blocks,
#      and Pseudo-C decompilation.
#
# Guided Bug Hunt:
#   `sample_vec` holds four 64-bit integers {10, 20, 30, 40} (sum = 100).
#   `weighted_accumulate(sample_vec, 4, 2, 5)` should compute:
#       (10 + 20 + 30 + 40) * 2 + 5 = 205
#   Step instruction-by-instruction into `weighted_accumulate` and watch `r8`,
#   `r10`, `rax`, and `[rsp + 0x00]`..`[rsp + 0x08]` to spot why `accumulator`
#   ends up as 185 (0xb9) instead of 205 (0xcd).
# ---------------------------------------------------------------------------

.intel_syntax noprefix

.section .rodata
    .globl msg_banner
    .type msg_banner, @object
msg_banner:
    .asciz "[x86-64 ASM Demo] weighted_sum=%ld (expected=%ld) | status=%s\n"
    .size msg_banner, . - msg_banner

    .globl msg_ok
    .type msg_ok, @object
msg_ok:
    .asciz "OK"
    .size msg_ok, . - msg_ok

    .globl msg_mismatch
    .type msg_mismatch, @object
msg_mismatch:
    .asciz "MISMATCH (off-by-one index in weighted_accumulate)"
    .size msg_mismatch, . - msg_mismatch

.section .data
    .align 8
    .globl sample_vec
    .type sample_vec, @object
sample_vec:
    .quad 10, 20, 30, 40
    .size sample_vec, . - sample_vec

    .align 8
    .globl sample_count
    .type sample_count, @object
sample_count:
    .quad 4
    .size sample_count, 8

    .align 8
    .globl scale_factor
    .type scale_factor, @object
scale_factor:
    .quad 2
    .size scale_factor, 8

    .align 8
    .globl bias_offset
    .type bias_offset, @object
bias_offset:
    .quad 5
    .size bias_offset, 8

    .align 8
    .globl expected_sum
    .type expected_sum, @object
expected_sum:
    .quad 205
    .size expected_sum, 8

.section .bss
    .align 8
    .globl accumulator
    .type accumulator, @object
accumulator:
    .skip 8
    .size accumulator, 8

.section .text
    .extern printf

# ---------------------------------------------------------------------------
# int64_t weighted_accumulate(const int64_t* rdi_vec,
#                             uint64_t       rsi_count,
#                             int64_t        rdx_scale,
#                             int64_t        rcx_bias)
#
# Stack frame layout after `sub rsp, 32`:
#   [rsp + 0x00] = running partial sum
#   [rsp + 0x08] = loop index `i`
#   [rsp + 0x10] = saved scale_factor (`rdx`)
#   [rsp + 0x18] = saved bias_offset  (`rcx`)
# ---------------------------------------------------------------------------
    .globl weighted_accumulate
    .type weighted_accumulate, @function
weighted_accumulate:
    push rbp
    mov rbp, rsp
    sub rsp, 32

    # Initialize local stack slots visible in Variables -> Stack and MemView ($rsp)
    xor rax, rax
    mov qword ptr [rsp + 0x00], rax
    mov qword ptr [rsp + 0x10], rdx
    mov qword ptr [rsp + 0x18], rcx

    # INTENTIONAL BUG: index starts at 1 instead of 0, skipping sample_vec[0] (10).
    # Fix by changing `mov r8, 1` to `xor r8, r8`.
    mov r8, 1
    mov qword ptr [rsp + 0x08], r8

.Lloop_check:
    cmp r8, rsi
    jge .Lloop_done

.Lloop_body:
    mov r10, qword ptr [rdi + r8 * 8]
    add rax, r10
    mov qword ptr [rsp + 0x00], rax
    inc r8
    mov qword ptr [rsp + 0x08], r8
    jmp .Lloop_check

.Lloop_done:
    mov rdx, qword ptr [rsp + 0x10]
    mov rcx, qword ptr [rsp + 0x18]
    imul rax, rdx
    add rax, rcx
    mov qword ptr [rsp + 0x00], rax

    add rsp, 32
    pop rbp
    ret
    .size weighted_accumulate, . - weighted_accumulate

# ---------------------------------------------------------------------------
# int main(void)
# Sets up System V AMD64 argument registers, calls `weighted_accumulate`,
# stores the result into `.bss` symbol `accumulator`, checks against
# `expected_sum`, and prints a summary via `printf`.
# ---------------------------------------------------------------------------
    .globl main
    .type main, @function
main:
    push rbp
    mov rbp, rsp

    # Load System V AMD64 arguments (rdi, rsi, rdx, rcx)
    lea rdi, [rip + sample_vec]
    mov rsi, qword ptr [rip + sample_count]
    mov rdx, qword ptr [rip + scale_factor]
    mov rcx, qword ptr [rip + bias_offset]
    call weighted_accumulate

    # Persist return value into ELF .bss symbol `accumulator`
    mov qword ptr [rip + accumulator], rax

    # Compare computed accumulator against expected_sum (creates a CFG diamond)
    mov rdx, qword ptr [rip + expected_sum]
    cmp rax, rdx
    je .Lstatus_ok

.Lstatus_mismatch:
    lea rcx, [rip + msg_mismatch]
    jmp .Lprint_summary

.Lstatus_ok:
    lea rcx, [rip + msg_ok]

.Lprint_summary:
    lea rdi, [rip + msg_banner]
    mov rsi, qword ptr [rip + accumulator]
    mov rdx, qword ptr [rip + expected_sum]
    xor eax, eax
    call printf

    xor eax, eax
    pop rbp
    ret
    .size main, . - main

.section .note.GNU-stack,"",@progbits
