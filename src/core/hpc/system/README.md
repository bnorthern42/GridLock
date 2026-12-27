# System, Slurm, Remote Targets & Telemetry Utilities (`src/core/hpc/system/`)

Linux `/proc` process and MPI-rank discovery scanner, Slurm cluster backend and batch script builder, remote `gdbserver`/QEMU endpoint presets, LLNL Caliper launch environment injection, stale IPC cleanup, and constant-rate MTU telemetry shaping.

## Contents

- `ProcessScanner.hpp`, `ProcessScanner.cpp`:
  - Linux `/proc` process scanner (`ProcessEntry`), MPI rank-job grouper, and Yama LSM `kernel.yama.ptrace_scope` checker.
- `LocalSlurmBackend.hpp`, `LocalSlurmBackend.cpp`:
  - Concrete `HpcBackend` orchestrating `sbatch` submission, `squeue` polling, `scontrol` node expansion, optional SSH port forwarding, and `scancel` cleanup for multi-node `gdbserver --multi` debugging.
- `SlurmScriptBuilder.hpp`, `SlurmScriptBuilder.cpp`:
  - Pure `#SBATCH` directive parser, staged `gdbserver` wrapper and batch script generator, and per-rank Slurm compute-endpoint synthesizer.
- `RemoteTargetConfig.hpp`, `RemoteTargetConfig.cpp`:
  - Remote `gdbserver` / QEMU endpoint descriptors (`RemoteTargetSpec`, `RemoteTargetDialogState`), port-range expansion, and versioned `remote.toml` preset serialization.
- `CaliperEnv.hpp`, `CaliperEnv.cpp`:
  - Optional LLNL Caliper `CALI_CONFIG` preset builder (`CaliperPreset`, `CaliperConfig`) and launch environment injector.
- `HpcIpcCleaner.hpp`:
  - Header-only stale MPMD FIFO sweeper (`FifoSweepResult`), multi-node hostfile analyzer (`HostfileAnalysis`), and current-UID PSM3 shared-memory cleaner.
- `TelemetryObfuscator.hpp`, `TelemetryObfuscator.cpp`:
  - Constant-rate, MTU-padded telemetry packet shaper guarding SSH tunnels against traffic-size/timing analysis.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_hpc_core_suite //:slurm_and_remote_target_tests //:caliper_preset_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_hpc_core_suite|slurm_and_remote_target_tests|caliper_preset_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_hpc_core_suite slurm_and_remote_target_tests caliper_preset_tests --print-errorlogs`
