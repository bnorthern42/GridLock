# Registers and SIMD Vector Inspection

GridLock's **Register View** (`RegisterView`) dynamically discovers the full hardware register set reported by the active debugger target across **x86 (`x86_64` / `i386`)**, **ARM (`AArch64` / `ARM`)**, and **RISC-V**, rendering collapsible architectural categories (auto-expanded to match the binary's ELF `e_machine` / register set on assembly and stripped stops), expandable SIMD vector lanes with per-lane step diffing, interactive AVX-512 opmask toggles (`k0`–`k7`), decoded status bitfields (`RFLAGS`/`EFLAGS`, `MXCSR`, `NZCV`/`CPSR`, `FPCR`, `fcsr`), typed `x/FMT` memory jumps, and one-click hardware address watchpoints. For full calling-convention, register-aliasing, and instruction references, see the [x86-64 Assembly Reference](reference/asm-x86_64.md) and [ARMv8-A (AArch64) Assembly Reference](reference/asm-armv8.md).

---

## Dynamic Multi-Architecture Register Discovery

Instead of relying on static hardcoded register tables, GridLock queries GDB/MI `-data-list-register-names`, `-data-list-register-values`, and `-data-list-changed-registers` on attach, stop, and architecture transitions, automatically detecting the ISA and grouping every discovered register into collapsible categories:

| Category | x86 (`x86_64` / `i386`) | ARM (`AArch64` / `ARM`) | RISC-V |
| :--- | :--- | :--- | :--- |
| **General Purpose** | `rax`–`r15` / `eax`–`edi` | `x0`–`x28` / `r0`–`r12` | `x0`–`x31` (`a0`–`a7`, `t0`–`t6`, `s0`–`s11`) |
| **Pointer & Frame** | `rip`/`eip`, `rsp`/`esp`, `rbp`/`ebp` | `pc`, `sp`, `x29` (`fp`), `x30` (`lr`) / `r13`–`r15` | `pc`, `sp`, `ra`, `gp`, `tp`, `fp` |
| **Status & Control** | `rflags`/`eflags`, `mxcsr`, `cs`–`gs`, `fs_base`/`gs_base` | `cpsr`/`nzcv`, `fpcr`, `fpsr` | `fcsr` |
| **FPU** | `st0`–`st7` | `s0`–`s31`, `d0`–`d31` | `f0`–`f31` (`fa*`, `ft*`, `fs*`) |
| **SIMD / Vector** | `xmm0`–`xmm31`, `ymm0`–`ymm31`, `zmm0`–`zmm31` | `v0`–`v31`, `q0`–`q31` | `v0`–`v31` |
| **Mask Registers** | `k0`–`k7` (AVX-512 opmasks) | — | — |

The Register View provides both the **Grouped & SIMD** tree tab and a **Flat Table** tab, plus a live search bar (`#registerSearchEdit`) matching register names, decoded lane values, and flag mnemonics. When debugging `.s`/`.S`/`.asm` assembly files or stripped executables with no DWARF locals, core GPRs and flags also appear alongside ELF `.symtab` data symbols and top-of-stack words under **`[Registers & ELF Symbols]`** inside the **Variables** dock.

---

## Expandable SIMD Vector Lanes & Per-Lane Step Diffing

Expanding any vector register (`XMM` 128-bit, `YMM` 256-bit, `ZMM` 512-bit, AArch64 `V`/`Q`, or RISC-V `V`) displays individual typed lanes decoded directly from raw little-endian bytes:

* **Lane Format Selector (`SIMD:` toolbar dropdown):** Switch live between **`f32`** (single-precision float), **`f64`** (double-precision float), **`i32`** (signed 32-bit integer), **`i64`** (signed 64-bit integer), and **`hex`** (64-bit hexadecimal words).
* **Per-Lane Step Diff Highlighting:** GridLock caches each rank's previous-stop lane values per `(rank, register, format)` and highlights only the individual lanes that changed on the latest step or continue in an accent delta color, leaving unchanged lanes calm and scannable.

---

## Interactive AVX-512 Opmask Toggles (`k0`–`k7`)

When running on x86-64 AVX-512 targets where `k0`–`k7` opmask registers are discovered:

1. **Select Active Mask (`Mask:` dropdown):** Choose `k1`–`k7` (or `k0`) in the Register View toolbar to overlay mask state across all `ZMM` vector lanes—lanes with mask bit `1` highlight as **`[ACTIVE]`**, while lanes with mask bit `0` dim as **`[MASKED]`**.
2. **Click-to-Toggle Mask Bits:** Expand any `k0`–`k7` register under **Mask Registers** and click individual `bit 0`–`bit 15` rows to flip the bit live and dispatch the register edit (`registerEditRequested`) to the active MPI rank.

---

## Decoded Status Register Bitfields

Expanding status and floating-point control registers displays individual named bitfields with active/inactive styling:

* **x86-64 `RFLAGS` / `EFLAGS`:** `CF [0]`, `PF [2]`, `AF [4]`, `ZF [6]`, `SF [7]`, `TF [8]`, `IF [9]`, `DF [10]`, `OF [11]`.
* **x86-64 `MXCSR`:** Exception flags (`IE [0]`–`PE [5]`), `DAZ [6]`, exception masks (`IM [7]`–`PM [12]`), rounding mode `RC [14:13]` (`RN`, `RD`, `RU`, `RZ`), and `FTZ [15]`.
* **AArch64 `NZCV` / `CPSR` & `FPCR`:** `N [31]`, `Z [30]`, `C [29]`, `V [28]`, plus `RMode [23:22]`, `FZ [24]`, `DN [25]`, and `AHP [26]`.
* **RISC-V `fcsr`:** Accrued flags (`NX [0]`, `UF [1]`, `OF [2]`, `DZ [3]`, `NV [4]`) and rounding mode `FRM [7:5]` (`RNE`, `RTZ`, `RDN`, `RUP`, `RMM`).

---

## Typed `x/FMT` Memory Jumps & Hardware Watchpoint Shortcuts

Right-click any pointer-sized scalar register or 64-bit SIMD vector lane (`i64`, `f64`, `hex`) to access:

* **Open in Memory View (`x/FMT`):**
  * `x/16gx` — 64-bit hexadecimal words (128 bytes)
  * `x/16wx` — 32-bit hexadecimal / integer words (64 bytes)
  * `x/16fx` — 32-bit IEEE-754 floats (64 bytes)
  * `x/8gf` — 64-bit IEEE-754 doubles (64 bytes)
  * `x/32bx` — Raw bytes (32 bytes)
  * `x/16i` — Seeks **Disassembly View** to inspect machine instructions at that address
* **Set Hardware Watchpoint at Address:** One-click creation of a **Write** (`-break-watch`), **Read** (`-break-watch -r`), or **Read/Write** (`-break-watch -a`) hardware watchpoint at `*(uint64_t*)0x<addr>` registered in the **Execution Control Center** and dispatched immediately to the focused rank.

---

## Related Guides

* [Memory, Reverse Engineering, and Profiling](Memory-Reverse-Engineering-and-Profiling)
* [Struct Layout, Cache-Line Inspector & Typed Memory Overlays](Struct-Layout-and-Cache-Line-Inspector)
* [User Manual: UI and Debugging](User-Manual-UI-and-Debugging)
