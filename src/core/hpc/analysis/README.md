# HPC Analysis, Profilers & Mock Backends (`src/core/hpc/analysis/`)

MPI collective/P2P deadlock and message-queue analyzers, STAT-style parallel stack aggregation, Caliper report parsing/running, `/proc/<pid>/smaps` + `LD_PRELOAD` memory profiling, multi-architecture register/SIMD/ABI decoders, Fortran array descriptor resolution, and deterministic `MockHpcBackend`.

## Contents

### MPI Deadlock, Collective, Queue & Parallel Stack Analysis
- `DeadlockAnalyzer.hpp`, `DeadlockAnalyzer.cpp`:
  - Automatic MPI collective and point-to-point deadlock detector (`DeadlockInfo`) operating on stopped rank `StackFrameEntry` backtraces from `IBackendCoordinator`.
- `MpiCollectiveAnalyzer.hpp`, `MpiCollectiveAnalyzer.cpp`:
  - MPI/UCX/OFI progress-spin unwinder, `[MPI WAIT]` classifier (`RankCollectiveState`), Collective Alignment Matrix builder, and single-rank collective resume guard.
- `MpiQueueAnalyzer.hpp`, `MpiQueueAnalyzer.cpp`, `MpiCollectiveMatcher.cpp`:
  - Point-to-point MPI message queue and non-blocking `MPI_Request` lifecycle analyzer (`MpiQueueCategory`) ingesting POSIX SHM PMPI traces, MPIR queues, and collective matchers.
- `ParallelStackTrie.hpp`, `ParallelStackTrie.cpp`:
  - Thread-safe STAT-style prefix-trie parallel call-stack aggregator (`StackGroupingMode`, `RankSubGroupKind`) and dynamic MPI rank sub-group resolver.

### Memory Profiling & Caliper Reports
- `ProcSmapsCollector.hpp`, `ProcSmapsCollector.cpp`, `GridlockMemtrackSource.hpp`:
  - Headless `/proc/<pid>/smaps`, `/proc/<pid>/maps`, and `LD_PRELOAD` heap-tracker collector (`MemoryProfileEntry`, `addr2line` symbolication) paired with embedded standalone C99/GNU C heap caller-attribution interposer source (`GridlockMemtrackSource.hpp`).
- `CaliperQueryParser.hpp`, `CaliperQueryParser.cpp`, `CaliperQueryRunner.hpp`, `CaliperQueryRunner.cpp`:
  - LLNL `cali-query` JSON/tabular/tree report parser (`CaliperParsedReport`) and `IProcessRunner`-backed asynchronous runner (`CaliperQueryRunResult`) with `--` operand hardening.

### ABI, Register & Fortran Decoders + Mock Backend
- `RegisterCatalog.hpp`, `RegisterCatalog.cpp`:
  - Multi-architecture dynamic register discovery (`CpuArch`, `RegisterGroup`, `SimdLaneFormat` for `x86-64`, `i386`, `AArch64`, `ARM`, `RISC-V`), SIMD lane decoding, AVX-512 opmasks, and status bitfields.
- `SysVAmd64AbiDecoder.hpp`, `SysVAmd64AbiDecoder.cpp`:
  - System V AMD64 ABI entry-argument decoder (`AbiArgumentSlot`), pointer heuristics, and C++ register cast formatter for sourceless or stripped frames.
- `FortranArrayDescriptorResolver.hpp`, `FortranArrayDescriptorResolver.cpp`:
  - Decoder and column-major slice resolver (`FortranDescriptorAbi`, `FortranArrayDescriptor`) for `gfortran` (`GFC_DESCRIPTOR_TYPE`) and Intel `ifx`/`ifort` (`DopeVector`) descriptors.
- `MockHpcBackend.hpp`, `MockHpcBackend.cpp`:
  - Deterministic in-memory `HpcBackend` implementation emitting queued `QTimer::singleShot` responses for offline development and headless testing.

## Architecture

Arrows below show telemetry inputs flowing into analysis engines and out to workstation inspection docks.

```mermaid
flowchart LR
  Coord["IBackendCoordinator & PMPI SHM"] --> MPI["DeadlockAnalyzer / MpiCollectiveAnalyzer / MpiQueueAnalyzer / ParallelStackTrie"]
  Coord --> Low["RegisterCatalog / SysVAmd64AbiDecoder / FortranArrayDescriptorResolver"]
  Proc["/proc/smaps & LD_PRELOAD & .cali"] --> Prof["ProcSmapsCollector & CaliperQueryRunner/Parser"]
  MPI --> Views["ServerRackView / MpiDiagnostics / CallStack / ECC"]
  Low --> Views
  Prof --> Views
```

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_hpc_core_suite //:mpi_collective_analyzer_tests //:mpi_queue_analyzer_tests //:test_sysv_abi_decoder //:advanced_features_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_hpc_core_suite|advanced_features_tests|mpi_collective_analyzer_tests|mpi_queue_analyzer_tests|test_sysv_abi_decoder)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_hpc_core_suite advanced_features_tests mpi_collective_analyzer_tests mpi_queue_analyzer_tests test_sysv_abi_decoder --print-errorlogs`
