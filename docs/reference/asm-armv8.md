# ARMv8-A (AArch64) Assembly Reference

Comprehensive architecture, calling-convention, load/store, NEON SIMD, and cross-debugging reference for **64-bit ARMv8-A / ARMv9-A (`AArch64` / `A64` ISA)** on Linux (Apple Silicon Linux, AWS Graviton, NVIDIA Grace, Ampere Altra, Fujitsu A64FX), covering fixed-width 32-bit A64 syntax, `x0–x30` / `w0–w30` / `PSTATE` / `v0–v31` registers, the **AAPCS64** ABI, paired `ldp`/`stp` and `adrp` addressing, core ALU/bitfield/branch/NEON instructions, and native or QEMU-remote AArch64 debugging in GridLock.

> **Companion Reference Manuals:** [Reference Index](README.md) · [GDB](gdb.md) · [x86-64 Assembly](asm-x86_64.md) · [C++ (C++17/20/23)](cpp.md) · [C (C11/17/23)](c.md) · [Fortran (90–2018)](fortran.md) · [MPI](mpi.md) · [OpenMP](openmp.md) · [POSIX Threads](pthreads.md)

---

## 1. A64 ISA Fundamentals & Syntax Rules

Unlike variable-length x86-64 (`1–15` bytes) or legacy 32-bit ARM (`A32`/`T32` Thumb), **A64 is a clean load/store RISC instruction set where every instruction is strictly 32 bits (`4` bytes) wide and 4-byte aligned**:

| Principle | A64 (`AArch64`) Syntax & Hardware Rule | Contrast with x86-64 |
| :--- | :--- | :--- |
| **Operand Order** | **`op dst, src1, src2[, shift/extend]`** — destination is **always leftmost** (except **`str` / `stp`**, where the value register(s) being stored come first and the `[mem]` target comes last: `str x0, [x1]`). | Single unified syntax across GNU `as`, Clang, and `objdump` (no AT&T vs. Intel split!). |
| **Load / Store Isolation** | Only explicit load/store instructions (`ldr`, `str`, `ldp`, `stp`, atomics) touch memory. All arithmetic/logical ops operate strictly on registers and immediates. | x86-64 allows `add rax, [rdi + r8*8]` directly in ALU ops. |
| **Immediates (`#imm`)** | Immediates (`#42`, `#0x1000`) must fit inside a 32-bit instruction word (12-bit unsigned shifted `#imm12` for `add`/`sub`; bitmask patterns for `and`/`orr`; `movz` + `movk` 16-bit chunks for arbitrary 64-bit constants). | x86-64 appends inline 32- or 64-bit immediate bytes after the opcode. |
| **Flag Updates Are Opt-In** | Plain `add`, `sub`, `and` **never modify condition flags**! Append **`s`** (`adds`, `subs`, `ands`) or use `cmp`/`cmn`/`tst` to update `PSTATE.NZCV`. | Most x86-64 ALU instructions clobber `RFLAGS` unconditionally. |
| **Return Address on Call** | `bl target` stores `PC + 4` in **`x30` (`lr`, Link Register)** without touching the stack! Non-leaf functions save `x29, x30` to the stack with `stp x29, x30, [sp, #-N]!`. | x86-64 `call` always pushes an 8-byte return address onto `[rsp]`. |

### Native & Cross-Compilation Commands (Linux)

```bash
# Native AArch64 Linux host
gcc -g -O0 kernel_a64.s -o kernel_a64

# Cross-compile & disassemble on an x86-64 Linux workstation
aarch64-linux-gnu-gcc -g -O0 -static kernel_a64.s -o kernel_a64
aarch64-linux-gnu-objdump -d -S kernel_a64

# Run under QEMU user-mode emulation with GDB stub waiting on localhost:1234
qemu-aarch64 -g 1234 ./kernel_a64
```

---

## 2. Architectural Registers (`x0–x30`, `sp`, `xzr`, `PSTATE`, NEON)

AArch64 provides **31 general-purpose 64-bit integer registers** (`x0`–`x30`), a dedicated stack pointer **`sp`** and hardwired zero register **`xzr`/`wzr`** (sharing encoding `31` by instruction context), a non-GPR program counter **`pc`**, **`PSTATE`** processor state flags (`NZCV`), and **32 128-bit SIMD & floating-point registers** (`v0`–`v31`).

### 64-Bit (`xN`) vs. 32-Bit (`wN`) Register Views

* **`x0`–`x30`**: Full 64-bit registers (`[63:0]`).
* **`w0`–`w30`**: Lower 32-bit views (`[31:0]`) of `x0`–`x30`. **Every write to `wN` automatically zero-extends bits `[63:32]` of `xN`** (there are no 16-bit or 8-bit GPR sub-register names in A64 — byte/halfword loads zero- or sign-extend into `wN`/`xN`).
* **Encoding `31` (`sp` vs. `xzr`/`wzr`):** In base-addressing and stack-pointer arithmetic (`add`/`sub` immediate/extended), register `31` refers to **`sp`** (`wsp`). In general ALU/logical/store value positions, register `31` is **`xzr`** (64-bit `0`) or **`wzr`** (32-bit `0`) — reads return `0` and writes discard the result (`cmp x0, x1` is literally encoded as `subs xzr, x0, x1`!).

### Complete AAPCS64 General-Purpose Register Table

| 64-bit | 32-bit | Alias | AAPCS64 Role & Calling-Convention Contract | Preserved Across `bl`? |
| :--- | :--- | :---: | :--- | :---: |
| `x0`–`x7` | `w0`–`w7` | — | **Integer / Pointer Arguments #1–#8**; **`x0` (`x0:x1`) = Return Value** (up to 16 B composite) | No (Caller-saved) |
| **`x8`** | `w8` | `XR` | **Indirect Result Location Register** (caller passes hidden buffer pointer here when returning structs $> 16\text{ B}$ by value — **NOT** an argument register!); **Linux `svc #0` syscall number!** | No (Caller-saved) |
| `x9`–`x15` | `w9`–`w15` | — | Caller-saved temporary / scratch registers | No (Caller-saved) |
| `x16`, `x17` | `w16`, `w17` | `IP0`, `IP1` | **Intra-Procedure-Call Scratch** — dynamic linker PLT stubs and long-branch veneers **may clobber `x16`/`x17` between a `bl` and the first instruction of the callee**! | No (Linker-corruptible) |
| `x18` | `w18` | `PR` | **Platform Register** (reserved on macOS/Windows/Android kernel; avoid in portable libraries; scratch on standard Linux user-space ABI) | Platform-reserved |
| `x19`–`x28` | `w19`–`w28` | — | **Callee-saved local variables** (save/restore in pairs with `stp`/`ldp`) | **Yes (Callee-saved)** |
| **`x29`** | `w29` | **`fp`** | **Frame Pointer** (must point to `{saved_x29, saved_x30}` frame-record chain for reliable backtraces) | **Yes (Callee-saved)** |
| **`x30`** | `w30` | **`lr`** | **Link Register** (`bl` / `blr` writes return address here; `ret` defaults to `ret x30` — clobbered by nested `bl`!) | Caller/Prologue saves |
| **`sp`** | `wsp` | — | **Stack Pointer** (**MUST be 16-byte aligned (`sp % 16 == 0`) at EVERY memory access via `sp`!**) | **Yes (Callee-saved)** |
| `xzr` | `wzr` | — | Hardwired Zero Register (`0`; writes discarded) | Constant `0` |
| `pc` | — | — | Program Counter (not directly addressable as a GPR operand; read via `adr`/`adrp`) | Implicit |
| `tpidr_el0` | — | — | User-space Thread-Local Storage base (`mrs x0, tpidr_el0`) | Thread-specific |

### `PSTATE` Condition Flags (`NZCV`)

> [!WARNING]
> **ARM Carry Flag Inversion on Subtraction (`cmp` / `subs`):** On ARM, `cmp a, b` computes `a + ~b + 1`. **`C = 1` means NO unsigned borrow occurred (`a >= b` unsigned)**, whereas **`C = 0` means unsigned borrow occurred (`a < b` unsigned)** — the **exact opposite** of x86-64's `CF`! Always rely on architectural condition suffixes (`hs`/`lo` for unsigned `>=`/`<`, `ge`/`lt` for signed `>=`/`<`).

| Flag | Bit in `NZCV` | Meaning After `subs` / `cmp a, b` |
| :---: | :---: | :--- |
| **`N`** | `31` | **Negative:** MSB of result is `1`. |
| **`Z`** | `30` | **Zero:** Result is `0` (`a == b`). |
| **`C`** | `29` | **Carry / NOT-Borrow:** Unsigned carry-out on `adds`, or **no borrow (`a >= b` unsigned)** on `subs`/`cmp`. |
| **`V`** | `28` | **oVerflow:** Signed two's-complement overflow occurred. |

### NEON SIMD & Floating-Point Registers (`v0–v31`)

Every 128-bit register `vN` can be addressed as a scalar FP value **or** as a packed SIMD vector of lanes:
* **Scalar views:** `bN` (8-bit), `hN` (16-bit FP16), `sN` (32-bit `float`), `dN` (64-bit `double`), `qN` (128-bit `long double` / quadword).
* **Packed vector arrangement specifiers:**

| 128-Bit Full (`Q`) | 64-Bit Half (`D`) | Lane Width & Element Types |
| :--- | :--- | :--- |
| `vN.16b` (`16` lanes) | `vN.8b` (`8` lanes) | `8`-bit integers (`int8_t` / `uint8_t`) |
| `vN.8h` (`8` lanes) | `vN.4h` (`4` lanes) | `16`-bit integers or IEEE-754 `fp16` / `bf16` |
| `vN.4s` (`4` lanes) | `vN.2s` (`2` lanes) | `32`-bit integers or single-precision `float` |
| `vN.2d` (`2` lanes) | — *(use scalar `dN`)* | `64`-bit integers or double-precision `double` |

* **AAPCS64 Preservation Trap on `v8`–`v15`:**
  * `v0`–`v7`: **FP / SIMD Arguments #1–#8** and return values (caller-saved).
  * **`v8`–`v15` (`d8`–`d15`):** **ONLY the lower 64 bits (`d8`–`d15`) are callee-saved!** The upper 64 bits (`v8.d[1]`–`v15.d[1]`) and all of **`v16`–`v31`** are **caller-saved**!

---

## 3. AAPCS64 Stack Frame Invariants & Linux `svc #0` Syscalls

### Hardware-Enforced 16-Byte `sp` Alignment

On AArch64 hardware (`SCTLR_EL1.SA0 = 1`), dereferencing `[sp, ...]` when **`sp % 16 != 0` immediately raises a synchronous `SIGBUS` (`SPAlignmentFault`) in hardware**!
* **Never adjust `sp` by 8 bytes** (`str x0, [sp, #-8]!` faults!). Always allocate/deallocate stack space in multiples of **16 bytes** (`#16`, `#32`, `#48`, `#64`, ...), pairing registers with **`stp` / `ldp`**.
* Linux AArch64 has **no red zone** (`0` bytes below `sp` are reserved; asynchronous signal delivery writes directly below `sp`).

### Canonical Function Prologue & Epilogue (`stp` / `ldp` Frame Record)

```asm
# Non-leaf function saving frame record (x29, x30) + two callee-saved regs (x19, x20) = 32 bytes (16B aligned!)
my_func:
    stp  x29, x30, [sp, #-32]!      // Pre-indexed: sp -= 32, then store fp @ [sp+0], lr @ [sp+8]
    mov  x29, sp                    // Establish frame pointer chain (fp = sp)
    stp  x19, x20, [sp, #16]        // Save callee-saved x19 @ [sp+16], x20 @ [sp+24]

    // ... function body (may freely call subroutines via `bl`, modifying x30) ...

    ldp  x19, x20, [sp, #16]        // Restore x19, x20
    ldp  x29, x30, [sp], #32        // Post-indexed: load fp & lr from [sp], then sp += 32
    ret                             // Branch to return address in x30 (lr)
```

### Linux AArch64 System Call ABI (`svc #0`)

* **Syscall Number:** **`x8`** (from `<asm/unistd.h>`: e.g., `read = 63`, `write = 64`, `exit = 93`, `exit_group = 94`, `mmap = 222`).
* **Arguments #1–#6:** **`x0, x1, x2, x3, x4, x5`**.
* **Instruction & Return:** `svc #0` returns result in **`x0`** (`-4095 .. -1` indicates `-errno`); preserves `x1`–`x30`.

### AAPCS64 Composite Structs, HFA Vectors & `x8` Indirect Return (`XR`)

AAPCS64 classifies C/C++ struct arguments and return values differently from x86-64 System V:

| Struct Shape | Argument Passing Rule | Return Value Rule |
| :--- | :--- | :--- |
| **Integer / Mixed Composite $\le 16\text{ B}$** (e.g., `struct Span { void *p; size_t n; }`) | Packed into `1` or `2` consecutive GPRs (`x0:x1`, `x2:x3`, ...) | Returned directly in **`x0`** (up to 8 B) or **`x0:x1`** (9..16 B). |
| **Homogeneous FP Aggregate (HFA, 1–4 same-type floats/doubles, up to `64 B`!)** (e.g., `struct Vec4d { double v[4]; }`) | Passed in `1–4` consecutive FP registers (**`d0`–`d3`** or **`s0`–`s3`**)! | Returned directly in **`d0`–`d3`** (or **`s0`–`s3`**) — no memory copy! |
| **Composite $> 16\text{ B}$ (non-HFA)** (e.g., `struct Box { int64_t a, b, c; }`) | Caller copies onto stack and passes **pointer** in the next `x0`–`x7` slot. | Caller passes output buffer address in **`x8` (`XR`)** — **does NOT shift `x0`–`x7` arguments!** |

```asm
// C++ prototype: struct Stats24 { int64_t min_v, max_v, sum_v; }; // 24 bytes (> 16 B)
// extern "C" Stats24 compute_stats3(int64_t a [x0], int64_t b [x1], int64_t c [x2]);
// Caller passes hidden 24-byte return buffer in x8 (XR), leaving a, b, c in x0, x1, x2!
    .globl compute_stats3
    .type compute_stats3, %function
compute_stats3:
    .cfi_startproc
    cmp  x0, x1
    csel x3, x0, x1, lt               // x3 = min(a, b)
    cmp  x3, x2
    csel x3, x3, x2, lt               // x3 = min(a, b, c)

    cmp  x0, x1
    csel x4, x0, x1, gt               // x4 = max(a, b)
    cmp  x4, x2
    csel x4, x4, x2, gt               // x4 = max(a, b, c)

    add  x5, x0, x1
    add  x5, x5, x2                   // x5 = a + b + c

    stp  x3, x4, [x8]                 // Write min_v @ [x8+0], max_v @ [x8+8]
    str  x5, [x8, #16]                // Write sum_v @ [x8+16]
    ret                               // Caller reads Stats24 from the buffer it placed in x8
    .cfi_endproc
```

### GAS AArch64 Directives & DWARF `.cfi_*` Unwind Reference

| Directive | Example | Purpose |
| :--- | :--- | :--- |
| `.arch armv8.2-a+sve` | `.arch armv8-a` | Enables target ISA extensions (`+lse`, `+fp16`, `+sve`, `+sve2`). |
| `.p2align 2` | `.p2align 2` (`4`-byte align) | Mandatory `4`-byte alignment for A64 code labels (`.p2align 3` for 8B `.double`/`.quad` data). |
| `.type sym, %function` / `.size` | `.type fn, %function` | Marks ELF symbol type (`%function` / `%object` use `%` rather than `@` because `@` starts comments on 32-bit ARM!). |
| `.cfi_startproc` / `.cfi_endproc` | After `stp x29, x30, [sp, #-32]!`: `.cfi_def_cfa_offset 32`, `.cfi_offset 29, -32`, `.cfi_offset 30, -24` | Emits `.eh_frame` DWARF unwind rules so GDB and GridLock unwind AArch64 call stacks accurately. |

### Pointer Authentication (PAC) & Branch Target Identification (BTI) in Disassembly

When disassembling modern Linux AArch64 system libraries (`glibc`, OpenMPI, Fedora/Ubuntu binaries built with `-mbranch-protection=standard`), function prologues and epilogues begin and end with hardware control-flow integrity instructions (encoded in the architectural `HINT` space so older ARMv8.0 CPUs execute them safely as `nop`s):

* **`bti c` / `bti j` / `bti jc`** *(ARMv8.5-A BTI)*: Marks valid indirect call (`blr`) and jump (`br`) landing pads (analogous to x86-64 CET `endbr64`).
* **`paciasp`** *(ARMv8.3-A PAC, prologue)*: Cryptographically signs `x30` (`lr`) using `sp` as a context modifier and stores the Pointer Authentication Code in the unused top virtual-address bits of `x30` before `stp x29, x30, [sp, #-N]!`.
* **`autiasp`** *(epilogue, or combined `retaa`)*: Verifies and strips the PAC signature from `x30` after `ldp x29, x30, [sp], #N` right before `ret` — tampering with `[sp + 8]` via a stack buffer overflow corrupts `x30` into a faulting address on `ret`!

---

## 4. Load/Store Addressing Modes & Core Instruction Reference

### A64 Addressing Modes & PC-Relative Global Access (`adrp` + `:lo12:`)

| Mode | Syntax Example | Effective Address & Side Effect |
| :--- | :--- | :--- |
| **Base + Unsigned Offset** | `ldr x0, [x1, #24]` | `Addr = x1 + 24` (`x1` unchanged; scaled up to `32760` bytes for 64-bit loads). |
| **Pre-Indexed (`!`)** | `stp x29, x30, [sp, #-32]!` | `sp = sp - 32` **first**, then accesses `[sp]` (push / prefix `++p`). |
| **Post-Indexed** | `ldr d0, [x1], #8` | Accesses `[x1]` **first**, then `x1 = x1 + 8` (pop / streaming loop `*p++`). |
| **Register + Scaled Index** | `ldr x0, [x1, x2, lsl #3]` | `Addr = x1 + (x2 << 3)` (`uint64_t arr[i]` where `x2` is 64-bit `size_t`). |
| **Sign-Extended 32-Bit Index** | `ldr x0, [x1, w2, sxtw #3]` | `Addr = x1 + (int64_t(w2) << 3)` (safe indexing with signed 32-bit C `int` `w2`!). |
| **PC-Relative $\pm 1\text{ MiB}$** | `adr x0, local_label` | Computes exact address within $\pm 1\text{ MiB}$ of `pc` in 1 instruction. |
| **PC-Relative $\pm 4\text{ GiB}$ Page** | `adrp x0, sym` + `add x0, x0, #:lo12:sym` *(or `ldr x1, [x0, #:lo12:sym]`)* | `adrp` loads 4 KiB page base of `sym`; `:lo12:` adds the 12-bit page offset (standard PIC/ELF64 global access). |

* **Width & Sign-Extension Loads:** `ldrb w0, [x1]` (zero-ext 8 $\to$ 32/64), `ldrsb x0, [x1]` (sign-ext 8 $\to$ 64), `ldrh`/`ldrsh`, `ldr w0, [x1]` (zero-ext 32 $\to$ 64), **`ldrsw x0, [x1]`** (sign-ext 32 $\to$ 64).
* **Hardware Atomics & Ordering:** Load-acquire / store-release (`ldar x0, [x1]` / `stlr x0, [x1]`), LL/SC exclusive pairs (`ldxr w0, [x1]` + `stxr w2, w0, [x1]` where `w2 == 0` on success), and ARMv8.1-A LSE single-instruction atomics (`ldadd`, `ldset`, `swp`, `cas` — enable with `-march=armv8.2-a` or `-moutline-atomics`).

### Arithmetic, Bitfields, Branches & Conditional Select

| Category | Key A64 Instructions | Notes & Idioms |
| :--- | :--- | :--- |
| **64-Bit Constants** | `movz x0, #0x1234, lsl #16` + `movk x0, #0x5678` | `movz` writes 16 bits and zeroes the rest; `movk` ("move keep") patches another 16-bit quarter without disturbing other bits. |
| **Integer ALU + Inline Barrel Shift** | `add x0, x1, x2, lsl #2` (`x1 + 4*x2`), `sub`/`subs`, `neg`, `mul`, **`madd x0, x1, x2, x3`** (`x3 + x1*x2`), `msub` (`x3 - x1*x2`), `smull x0, w1, w2` (32x32 $\to$ 64), `umulh`/`smulh` (high 64 of 64x64), `udiv`/`sdiv` | **Division by zero on A64 does NOT trap (`SIGFPE`)!** Hardware `udiv`/`sdiv` silently returns **`0`** — emit an explicit `cbz divisor, .Ldiv_zero` check if trapping is required! |
| **Bitwise & Bitfield** | `and`, `orr`, `eor`, `bic` (`a & ~b`), `orn`, `mvn` (`~b`), **`ubfx x0, x1, #lsb, #width`** (unsigned bitfield extract), **`sbfx`** (signed extract), **`bfi x0, x1, #lsb, #width`** (bitfield insert), `clz` (leading zeros), `rbit` (reverse bits) | `ubfx`/`bfi` replace multi-instruction shift-and-mask sequences in 1 cycle! |
| **Compare & Test** | `cmp x0, x1` (`x0 - x1`), `cmn x0, x1` (`x0 + x1`), `tst x0, #mask` (`x0 & mask`), `ccmp` (chained `&&`/`\|\|` compare without branches!) | Sets `PSTATE.NZCV` without modifying GPRs. |
| **Zero / Bit Branches** | **`cbz x0, lbl`** (`if (x0 == 0)`), **`cbnz x0, lbl`** (`if (x0 != 0)`), **`tbz x0, #bit, lbl`** (`if (!(x0 & (1<<bit)))`), **`tbnz`** | Test **and** branch in a single instruction **without reading or modifying `PSTATE.NZCV`**! |
| **Condition Suffixes (`b.cond` / `csel`)** | Equality: `eq` (`==`), `ne` (`!=`)<br>**Signed:** **`gt`** (`>`), **`ge`** (`>=`), **`lt`** (`<`), **`le`** (`<=`)<br>**Unsigned:** **`hi`** (`>`), **`hs`** (`>=`, `cs`), **`lo`** (`<`, `cc`), **`ls`** (`<=`) | `b.lt .Lloop` (signed `<`) vs. `b.lo .Lloop` (unsigned `<`). |
| **Branchless Select** | `csel x0, x1, x2, gt` (`x0 = gt ? x1 : x2`), `csinc` (`!cond` increments `x2`), `csneg`, **`cset w0, eq`** (`w0 = (Z == 1) ? 1 : 0`) | Works on all register widths and accepts `xzr`/`wzr` directly (`csel x0, x1, xzr, gt`). |
| **Scalar FP & Packed NEON** | Scalar: `fadd d0, d1, d2`, `fmul`, `fmadd d0, d1, d2, d3` (`d3 + d1*d2`), `fcmp d0, d1`<br>NEON: `ld1 {v0.2d}, [x0]`, `fmla v0.2d, v1.2d, v2.2d` (`v0 += v1 * v2`), `faddp d0, v0.2d` (pairwise horizontal sum!) | `dup v2.2d, v2.d[0]` (or `dup v2.2d, x0`) broadcasts a scalar across all vector lanes. |

---

## 5. Complete Runnable AArch64 AAPCS64 + NEON Assembly Example

```asm
// Build natively: gcc -g -O0 saxpy_dot_a64.s -o saxpy_dot_a64 && ./saxpy_dot_a64
// Or cross-build: aarch64-linux-gnu-gcc -g -O0 -static saxpy_dot_a64.s -o saxpy_dot_a64
    .arch armv8-a

    .section .rodata
fmt_msg:
    .asciz "dot_product = %.2f (expected 70.00)\n"
    .align 3
vec_a:
    .double 1.0, 2.0, 3.0, 4.0, 5.0
vec_b:
    .double 2.0, 3.0, 4.0, 5.0, 6.0   // 2 + 6 + 12 + 20 + 30 = 70.0

    .section .text
    .globl neon_dot_f64
    .type neon_dot_f64, %function
// double [d0] neon_dot_f64(const double *a [x0], const double *b [x1], size_t n [x2])
neon_dot_f64:
    movi v0.2d, #0                    // v0.2d = {0.0, 0.0} (2-lane f64 accumulator)
    lsr  x3, x2, #1                   // x3 = n / 2 (number of 2-double NEON pairs)
    cbz  x3, .Ltail

.Lvec_loop:
    ldr  q1, [x0], #16                // Load 2 doubles from a, post-increment x0 += 16
    ldr  q2, [x1], #16                // Load 2 doubles from b, post-increment x1 += 16
    fmla v0.2d, v1.2d, v2.2d          // v0.2d += v1.2d * v2.2d (fused multiply-add)
    subs x3, x3, #1
    b.ne .Lvec_loop

    faddp d0, v0.2d                   // Horizontal sum: d0 = v0.d[0] + v0.d[1]

.Ltail:
    tbz  x2, #0, .Ldone               // Test bit 0 of n: if even, skip scalar tail!
    ldr  d1, [x0]
    ldr  d2, [x1]
    fmadd d0, d1, d2, d0              // d0 = d0 + d1 * d2

.Ldone:
    ret                               // Return double result in d0 via x30 (lr)

    .globl main
    .type main, %function
main:
    stp  x29, x30, [sp, #-16]!        // Allocate 16-byte aligned frame record
    mov  x29, sp

    adrp x0, vec_a
    add  x0, x0, #:lo12:vec_a         // Arg 1 (x0): &vec_a[0]
    adrp x1, vec_b
    add  x1, x1, #:lo12:vec_b         // Arg 2 (x1): &vec_b[0]
    mov  x2, #5                       // Arg 3 (x2): n = 5 (tests 2 NEON pairs + 1 tail)
    bl   neon_dot_f64                 // Result returned in d0 (already Arg 1 FP reg for printf!)

    adrp x0, fmt_msg
    add  x0, x0, #:lo12:fmt_msg       // Arg 1 int (x0): format string; d0 holds double arg
    bl   printf

    mov  w0, #0                       // Return 0 (writes w0, zero-extending x0)
    ldp  x29, x30, [sp], #16          // Restore fp & lr and pop 16-byte frame
    ret

    .section .note.gnu.stack,"",%progbits
```

### Bare-Metal Linux AArch64 `_start` (`svc #0`, `-nostartfiles`)

```asm
// Build natively: gcc -g -nostartfiles hello_a64.s -o hello_a64
// Or cross-build: aarch64-linux-gnu-gcc -g -static -nostartfiles hello_a64.s -o hello_a64
    .arch armv8-a
    .section .rodata
msg:
    .ascii "Hello from Linux AArch64 svc #0!\n"
    msg_len = . - msg

    .section .text
    .globl _start
_start:
    mov  x0, #1                       // fd = STDOUT_FILENO (1)
    adrp x1, msg
    add  x1, x1, #:lo12:msg           // buf = &msg
    mov  x2, #msg_len                 // count = 33
    mov  x8, #64                      // __NR_write = 64 on AArch64 Linux
    svc  #0

    mov  x0, #0                       // status = 0
    mov  x8, #94                      // __NR_exit_group = 94
    svc  #0
    .section .note.gnu.stack,"",%progbits
```

---

## 6. Weakly Ordered Memory Model, Inline `asm` & SVE Vector Overview

### ARMv8 Weakly Ordered Memory vs. x86-64 TSO (Critical Porting Difference!)

x86-64 enforces **Total Store Order (TSO)**: ordinary loads are not reordered with other loads, and stores are not reordered with earlier loads or stores (only Store $\to$ Load reordering occurs). **ARMv8-A is weakly ordered**: hardware may freely reorder **independent Loads and Stores in any combination** across cores unless explicit ordering instructions are used!

| Synchronization Need | Prefer: Acquire / Release Instructions | Explicit Barrier Alternative |
| :--- | :--- | :--- |
| **Publish shared payload (`ready = 1`)** | **`stlr w1, [x0]`** (Store-Release: all prior reads/writes become visible before `stlr`) | `dmb ish` (Inner Shareable full fence) before plain `str` |
| **Consume published flag (`while (!ready)`)** | **`ldar w1, [x0]`** (Load-Acquire: no subsequent read/write executes before `ldar`) | Plain `ldr` followed by `dmb ishld` / `dmb ish` |
| **Spin-loop power/pipeline hint** | `sevl` + `.Lspin: wfe; ldaxr ...` (or `yield` inside spin wait) | Equivalent to x86-64 `pause` |
| **Self-modifying / JIT code flush** | Clean D-cache (`dc cvau`), `dsb ish`, invalidate I-cache (`ic ivau`), `dsb ish`, **`isb`** | x86-64 has coherent I-cache; **AArch64 I-cache is NOT coherent with D-cache!** |

### GCC / Clang Extended Inline `asm` Width Modifiers (`%w0` vs. `%x0`)

On AArch64, passing a 32-bit C `int` into `"r"(val)` defaults the placeholder `%0` to the 64-bit name **`xN`**, causing assembler type mismatches on 32-bit-only instructions or unintended 64-bit widths! Always use **`%w0`** for 32-bit (`wN`) and **`%x0`** for 64-bit (`xN`):

```cpp
#include <cstdint>

inline uint64_t read_cycle_counter_a64() noexcept {
    uint64_t cntvct = 0;
    asm volatile("isb\n\tmrs %x0, cntvct_el0" : "=r"(cntvct) :: "memory");
    return cntvct;
}

inline uint32_t bit_reverse_u32(uint32_t v) noexcept {
    uint32_t out = 0;
    asm("rbit %w0, %w1" : "=r"(out) : "r"(v)); // %w0 -> wN (32-bit), NOT xN!
    return out;
}
```

### HPC Scalable Vector Extension (SVE / SVE2) Quick Reference

Modern HPC ARM processors (**Fujitsu A64FX** 512-bit, **AWS Graviton3/4** 256-bit, **NVIDIA Grace** 128-bit SVE2) support **Vector-Length Agnostic (VLA)** SIMD via **`z0`–`z31`** (`128..2048` bits, overlapping `v0`–`v31` in their low 128 bits) and governing predicate registers **`p0`–`p15`**, eliminating separate scalar tail loops via **`whilelt`**:

```asm
// SVE Vector-Length Agnostic f64 dot product (-march=armv8.2-a+sve)
// double [d0] sve_dot_f64(const double *a [x0], const double *b [x1], size_t n [x2])
sve_dot_f64:
    mov     z0.d, #0                    // Zero all f64 lanes across hardware SVE width
    mov     x3, #0                      // x3 = element index i = 0
    whilelt p0.d, x3, x2                // Predicate active lanes where (i + lane) < n
    b.none  .Lsve_done

.Lsve_loop:
    ld1d    {z1.d}, p0/z, [x0, x3, lsl #3]
    ld1d    {z2.d}, p0/z, [x1, x3, lsl #3]
    fmla    z0.d, p0/m, z1.d, z2.d      // Predicated fused multiply-add on active lanes
    incd    x3                          // x3 += number of 64-bit lanes in hardware SVE vector!
    whilelt p0.d, x3, x2
    b.first .Lsve_loop

.Lsve_done:
    ptrue   p1.d
    faddv   d0, p1, z0.d                // Horizontal reduction across all SVE f64 lanes -> d0
    ret
```

### Common AArch64 Crash & x86-to-ARM Porting Bug Checklist

| Fault / Symptom | AArch64 Root Cause | Fix |
| :--- | :--- | :--- |
| **`SIGBUS` (`BUS_ADRALN` / `SPAlignmentFault`) on `ldr`/`str`/`stp`** | Adjusted `sp` by a non-multiple of 16 (e.g., `sub sp, sp, #8`) before accessing `[sp]` | Always adjust `sp` in multiples of **16 bytes** (`#16`, `#32`, ...). |
| **Infinite return loop or crash on `ret` in non-leaf function** | Function executed `bl helper` (overwriting `x30` `lr`) without saving `x29, x30` in prologue | Add `stp x29, x30, [sp, #-16]!` on entry and `ldp x29, x30, [sp], #16` before `ret`. |
| **Caller SIMD values corrupted after function call** | Saved only `d8` (`str d8, [sp]`) while modifying 128-bit `v8.2d`, or failed to save `d8–d15` | Remember `d8–d15` (low 64b) are callee-saved, while upper 64b `v8.d[1]–v15.d[1]` are caller-saved! |
| **Silent `0` instead of `SIGFPE` on integer divide by zero** | A64 `udiv`/`sdiv` architecturally returns `0` on zero divisor without trapping | Guard with `cbz x_divisor, .Lhandle_div_zero` when zero check is required. |
| **C/C++ `char` comparison `if (c == -1)` is never true on ARM!** | **Plain `char` is `unsigned char` (`0..255`) by default in AAPCS64** (whereas x86-64 SysV ABI makes plain `char` `signed`!) | Use `int` for `fgetc()`/`getopt()` return values (`EOF = -1`), and specify `int8_t` / `signed char` explicitly when signed bytes are intended! |
| **Intermittent multi-thread race on Graviton/Grace that never failed on x86** | Lock-free flag or ring buffer relied on x86 TSO implicit acquire/release ordering | Use C++23 `std::atomic` (`memory_order_acquire`/`release`) or A64 `ldar`/`stlr`. |

---

## 7. Debugging ARMv8-A (AArch64) Targets in GridLock

1. **Native AArch64 Linux & Static ELF64 Analysis:**
   * On AArch64 Linux hosts (or when opening any cross-compiled `EM_AARCH64` ELF64 binary on an x86-64 workstation via **`File -> Open ELF / Binary...`**), GridLock's `ElfBinaryInspector` and bundled **Capstone** multi-arch decoder (`-Dcapstone=auto`) disassemble A64 instructions natively, render 2D **Control Flow Graphs** (`b.cond` / `cbz` / `tbz` branch edges), and populate the **Pseudo-C Decompiler** and **Symbols / Strings** dock without requiring an active target machine.
2. **Cross-Architecture Remote Debugging on x86-64 via `qemu-aarch64` & `remote.toml`:**
   * Cross-compile with `aarch64-linux-gnu-gcc -g -O0 -static`, launch one or more QEMU GDB stubs (`qemu-aarch64 -g 1234 ./saxpy_dot_a64`), and attach from GridLock via **`Debug -> Attach to Process... -> Remote Target`** (using `gdb-multiarch` and `localSymbolBinary = "./saxpy_dot_a64"` in [`remote.toml`](../Remote-TOML-Guide.md)).
3. **AArch64 Register Groups, Decoded `NZCV`/`FPCR` & NEON Vector Lanes:**
   * On stop, GridLock automatically expands the **`AArch64`** register catalog (`x0`–`x30`, `sp`, `pc`, decoded **`CPSR`/`PSTATE` `N | Z | C | V`** and **`FPCR`/`FPSR`** bitfields) in the **Registers** dock, expands **`v0`–`v31`** NEON 128-bit registers into `f32`/`f64`/`i32`/`i64`/`hex` lanes with per-step `[Delta]` highlighting, syncs **Memory View** to **`$sp`**, and populates **`[Registers & ELF Symbols]`** (`x0..x30`, `.data`/`.rodata`/`.bss` ELF labels, and `[sp + 0x00]`..`[sp + 0x38]` stack words) in **Variables**.

---

## 8. Official Architecture & ABI Manuals

* [Arm Architecture Reference Manual for A-profile Architecture (Arm ARM)](https://developer.arm.com/documentation/ddi0487/latest/) — definitive specification of A64 instruction encodings, `PSTATE`, memory model, NEON, and SVE/SVE2.
* [Procedure Call Standard for the Arm 64-bit Architecture (AAPCS64 — `arm-software/abi-aa`)](https://github.com/arm-software/abi-aa/blob/main/aapcs64/aapcs64.rst) — official register roles, composite argument passing, `sp` alignment, and frame-record layout.
* [Arm A64 Instruction Set Architecture Interactive Reference](https://developer.arm.com/architectures/instruction-sets/intrinsics/) — official searchable A64 instruction and NEON/SVE intrinsics guide.
* [Learn the Architecture — A64 Instruction Set Architecture Guide (Arm Developer)](https://developer.arm.com/documentation/102374/latest/) — concise official engineering walkthrough from Arm.

---

## Video Tutorials & Walkthroughs

* [Assembly Language Programming with ARM – Full Tutorial for Beginners (freeCodeCamp.org)](https://www.youtube.com/watch?v=gfmRrPjnEw4) — full freeCodeCamp course covering ARM registers, addressing modes, branching, stack operations, and functions.
* [You Can Learn ARM Assembly Language in 15 Minutes (Low Level)](https://www.youtube.com/watch?v=FV6P5eRmMh8) — rapid hands-on walkthrough of building and running ARM assembly on Linux.
