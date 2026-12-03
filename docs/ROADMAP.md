# GridLock Engineering Roadmap

GridLock is currently at **`v0.12.0`**. For the complete history of shipped releases and capabilities, see [CHANGELOG.md](https://github.com/bnorthern42/GridLock/blob/master/CHANGELOG.md) and the user guides in `docs/`. For active quality-gate tracking, see [docs/Stability-Audit.md](https://github.com/bnorthern42/GridLock/blob/master/docs/Stability-Audit.md).

> [!IMPORTANT]
> **Scope Boundary:** GridLock focuses on local workstation MPI debugging, remote `gdbserver` / `qemu-user` target attachment (`remote.toml`), and opt-in Slurm batch submission (`sbatch` / `squeue` / `scontrol` with per-rank `gdbserver --multi` auto-attach, experimental on production clusters).

---

## Current Focus (Post-`v0.12.0` Cycle)

Following the `v0.12.0` feature, UI polish, stability, and performance milestone, near-term development prioritizes reliability and community feedback over broad feature expansion:

* **Continued Stability & Reliability:** Deepening multi-rank concurrency hardening, extended ASan/UBSan and TSan stress-soak verification, and debugger protocol resilience across GDB/MI3, LLDB-DAP, OpenMPI, MPICH, and Slurm environments.
* **UI/UX & Accessibility Polish:** Resolving visual contrast, layout responsiveness, keyboard focus traversal, and workstation ergonomics across all 19 dark and light themes.
* **Selective, Incremental Additions:** Evaluating and landing high-value improvements only after stability and architecture audits confirm they integrate cleanly without regressing core reliability or ABI stability.

---

## Exploration & Future Candidates (Unscheduled)

> [!NOTE]
> **Not Promised for Any Specific Version:** The ideas below are unscheduled engineering candidates, not release commitments. Every item is evaluated through feasibility checks, architectural audits, and brainstorming before being scheduled, and many domain-specific inspectors may ship as out-of-tree native plugins using GridLock's versioned C99 Plugin ABI (`v1.0`).

### Deep Register, Memory & Post-Mortem Inspection

* **Dynamic All-Register Discovery & SIMD Vector Lanes:** Dynamic register discovery across x86-64, AArch64, and RISC-V; expandable FPU/SSE/AVX/NEON vector lanes (`f32`, `f64`, `i32`, `i64`, `hex`) with per-lane step diffing, AVX-512 mask toggles, decoded `RFLAGS`/`MXCSR` status bitfields, typed `x/FMT` memory views, and address watchpoint shortcuts.
* **Cross-Rank IEEE-754 Anomaly & Poison-Pattern Scanner** *(core or native plugin candidate)*: Concurrent sweep across stopped ranks reporting per-rank `Min | Mean | Max | L2 Norm`, quiet/signaling `NaN`, `+-Inf`, subnormals, allocator poison patterns (`0xdeadbeef`, `0xcdcdcdcd`), and hardware FP trap toggles.
* **Watch Format Specifiers & Array-of-Structs (AoS) Columnar Views** *(core or native plugin candidate)*: Inline suffixes (`ptr, [N]`, `,x`, `,b`) and strided AoS tabular projections derived from DWARF member offsets.
* **Annotated Stack Frame & Pointer-Telescoping Inspector** *(core or native plugin candidate)*: Aligned 8-byte stack slot table highlighting saved `RIP`/`RBP`, stack canaries, DWARF stack locals, and multi-hop pointer telescoping (`stack -> heap -> .rodata`).
* **Core Dump Post-Mortem Inspection:** Loading ELF executables paired with single or multi-rank core dump files (`core-file`, `core.*` globs) and `coredumpctl` crash listings with ELF `PT_NOTE` (`NT_GNU_BUILD_ID` / `NT_FILE`) matching.

### Large-Scale HPC Runtime Introspection

* **MPI Message Queue & Unmatched Request Inspector (`MPIR` / `mqs_`):** Adapter for `mpi_interface.h` (`libompi_dbg_msgq.so` / `libtvmpich.so`) exposing **Posted Receives**, **Pending Sends**, **Unexpected Messages**, and a 2D Rank-by-Rank communication matrix.

### Sessions, Automation, Languages & Workstation Ergonomics

* **Task-Focused Workspace Presets & Cross-View Cohesion:** Curated layout presets verified across 1080p, 1440p, 4K, and tiling Wayland compositors, plus unified keyboard focus traversal and synchronized selection across docked and floating windows.
* **Odin, Zig, & Rust Container Support (Experimental / Community-Driven):** Breakpoints, stepping, stack unwinding, and scalar inspection work today via standard DWARF output (`odin build . -debug`, `zig build -Doptimize=Debug -fllvm`, `cargo build` / `rsmpi`). Richer fat-pointer/container unpacking (`[]T`, `[dynamic]T`, `std.ArrayList`, `Vec<T>`, slices) and language-specific pretty-printers remain community-driven candidates (and can also be built as native C ABI plugins).

---

## Exploratory & Optional Candidates (Under Evaluation)

> [!NOTE]
> **May or May Not Be Implemented:** Items in this section are exploratory possibilities, not scheduled commitments. Each candidate is evaluated strictly against cluster portability (zero mandatory external dependencies, graceful degradation when host CLI tools are absent), ongoing maintenance cost, and GridLock's core focus as a lightweight C/C++/Fortran HPC debugger rather than a full-featured IDE.

* **Version Control Scope (Status-Bar Indicator in Core; Full Clients Out of Core Scope):** GridLock ships a lightweight, non-blocking status-bar VCS branch indicator (`WorkspaceGitBranchProbe`, toggleable in **Preferences -> Behavior** with an optional custom VCS CLI executable path, supporting Git, Jujutsu `jj`, Mercurial `hg`, Perforce `p4`, Subversion `svn`, Sapling `sl`, Fossil, Pijul, Plastic SCM, and Darcs, and hidden cleanly outside repositories). Full VCS client workflows (staging, diff trees, commit history graphs, merge/rebase tools) are intentionally out of core scope—better handled by dedicated VCS clients or implemented externally via GridLock's frozen C99 `v1.0` plugin ABI (`include/gridlock/plugin_api.h`).
* **Workspace Test Explorer (`CTest` / `Meson Test`) (Optional):** Passive discovery via `ctest --show-only=json-v1` and `meson introspect --tests` with pass/fail/duration output and 1-click handoff of a failing test target into the debugger (gracefully omitted when `ctest` or `meson` is unavailable).
* **Optional Linux `perf` CPU Hotspot Sampling Tab (Build- & Runtime-Optional):** Opt-in `-Dperf_profiler` sampling tab (`perf record` / `perf report --stdio` parsing with source-line jump) that self-gates cleanly when `perf` is absent or `kernel.perf_event_paranoid` restricts user sampling on shared HPC nodes.
