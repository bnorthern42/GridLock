# Quickstart and Workflows

Need to install GridLock first? Go straight to [Installing and Building](Installation-and-Building). Want a guided first breakpoint on a bundled program? Start with [First 5 Minutes (Tutorials Walkthrough)](Tutorials-Walkthrough#first-5-minutes-how-to-load-break-and-step-a-program-in-gridlock).

This guide covers the core workflows in GridLock: launching local MPI programs (with side-by-side Source + Assembly in `DEBUG` perspective, `Code Diagnostics` Quick Fixes, `Snippets`, and Git Blame), attaching to live `/proc` jobs, connecting to remote `gdbserver` / `qemu-user` targets, importing `#SBATCH` scripts, and prototyping in the Plugin Playground.
1. Launching a local multi-rank MPI program or standalone ELF64 binary.
2. Attaching to a running Linux process or live `mpirun` / SLURM MPI job (`Ctrl+Alt+P`).
3. Connecting to `qemu-user -g` cross-architecture stubs and `gdbserver` instances (`target remote` / `extended-remote`).
4. Importing `#SBATCH` cluster scripts and configuring MPI hostfiles and SSH settings.
5. Prototyping Lua/C99 extensions in the opt-in Plugin Playground (`-Dplugin_playground=true`).

---

## 1. Launching a Local MPI Program

### Quick Launch From the Main Toolbar

1. **Choose a Target (Target dropdown on the main toolbar)**:
   * Select any of the 17 bundled C, C++, Fortran, x86-64 Assembly, and ARM64 Assembly showcase targets (`inspection_demo` through `armv8_asm_demo`), pick a discovered workspace target after **File -> Open Workspace...**, or choose **Open ELF / Binary...** to load any C/C++/Fortran/Assembly source file (`.c`, `.cpp`, `.f90`, `.s`, `.S`, `.asm`) or ELF64 executable (`Help -> Interactive Tutorials...` offers 8 guided lessons).
2. **Configure Per-Target Launch Options (`Config` Popover)**:
   * Click **`Config`** next to the target dropdown to set CLI `--args` (saved per target and per workspace so arguments never leak across unrelated binaries), custom working directory, and **`Stop at main()`**.
3. **Set the Rank Count (`np:`)**:
   * Set the spinbox (`1..256`, default `8`). When `np == 1`, multi-rank controls collapse automatically; when `np >= 2`, the **Server Rack** panel displays `IDLE` rank cards immediately.
4. **Select a Debugger Engine (Optional)**:
   * Open **Edit -> Preferences** (`Ctrl+,`) -> **Debugger** -> **Debugger Engine** to pick `GNU GDB (gdb)` (default), `LLVM LLDB-DAP (lldb-dap)`, `NVIDIA CUDA-GDB (cuda-gdb)`, or `AMD ROCm GDB (rocgdb)`.
5. **Set Breakpoints (Optional)**:
   * Left-click any line in the source editor gutter to toggle an all-ranks breakpoint, or right-click a line in the gutter to set a rank-filtered condition, hit ignore count, or non-suspending logpoint.
6. **Start Execution (`▶ Run` or `Alt+R`)**:
   * If a standalone `.cpp`, `.c`, `.f90`, or `.s`/`.S`/`.asm` source file is selected and its binary is missing or older than the source, GridLock compiles it automatically (`mpicxx -g -O0`, `mpicc -g -O0`, `mpifort -g -O0 -fopenmp`, or `gcc -g -no-pie` with automatic `-nostartfiles` for `_start`-only assembly), enforces `+x` permissions, and blocks stale-binary launches if compilation fails.
   * GridLock spawns a single MPMD `mpirun` job wired to one GDB/MI3 session per rank. If `mpirun`/`mpiexec` is not installed on the host, it falls back to launching Rank 0 directly under `gdb`.
   * OpenMP thread counts are auto-tuned to `OMP_NUM_THREADS = max(1, cores / rankCount)` with `OMP_WAIT_POLICY=PASSIVE` unless overridden in your environment or `MPI Args`.
7. **Step, Scope Ranks, Inspect, and Reverse**:
   * Click any card in **Server Rack** (`RANK 0 .. RANK N-1`) to focus that rank across **Variables**, **Registers**, **Call Stack**, **Source Editor**, **Disassembly**, **Memory**, **Array & Field Plotter** (`Ctrl+Alt+G`, with multi-rank 1D line overlays and **CSV / PNG / Gnuplot** export), and **Pointer Graph**, and toggle execution scope between **`All Ranks`** and **`Rank k`**.
   * Use **`▶ Cont`** (`F5`), **`Over`** (`F10`), **`Into`** (`F11` split button with `Step Instruction`), **`Out`** (`Shift+F11`), **`⏸ Pause`** / **`Pause All Ranks`** (`F6`), and **`■ Stop`**.
   * To step backward in GDB sessions, toggle **`● REC`** on the toolbar (enables `record full` with `scheduler-locking on` and a 200,000-instruction ring buffer), then step or continue backward.

> [!TIP]
> Click any rank card in **Server Rack** (`RANK 0 .. RANK N-1`) to refocus all panels simultaneously, or toggle **`All Ranks`** vs. **`Rank k`** execution scope when stepping a single divergent process past a barrier.

### Creating, Opening, or Configuring a Workspace Project

* **`File -> New Project...` (`Ctrl+Shift+N`):** Guided 3-step wizard (**1. Project Type**, **2. Language & Runtime**, **3. Location & Create**) with searchable project categories, a unified **HPC / Parallel Application** entry (supporting MPI, OpenMP, Pthreads, and Hybrid MPI + OpenMP across C++, C, and Fortran), selectable language standards, standalone templates for **C / C++**, **Fortran (FPM)**, **Assembly** (x86-64 and ARM64), **Rust (Cargo)**, **Odin**, **Zig**, **Import Existing Source Tree**, **Existing Binary / Slurm Target**, and custom TOML/Lua templates. Build-system options adapt automatically to your chosen language (CMake, Meson, Bazel, Ninja, Xmake, FPM, Autotools, Make, Single-File, Cargo, Odin, Zig, or Generic Script). Step 3 includes a **Run Environment** selector (**Local Host**, **Docker Container** with any pasted image plus optional `Dockerfile` / `docker-compose.yml`, **Podman Container** with optional `Containerfile` / `compose.yaml`, **LXD / LXC Container**, or **QEMU Virtual Machine** with `remote.toml` and `scripts/run-qemu.sh`) that automatically saves a matching Run/Debug launch target, alongside an optional `spack.yaml` environment generator and a collapsed **Advanced Options** drawer for MPI launcher details, Slurm scripts, and file previews.
* **Opening a Project by Folder or Main Build File:** Use **File -> Open Workspace...** to pick a directory, or **File -> Open Project (Build File)...** to select a project manifest (`CMakeLists.txt`, `meson.build`, `MODULE.bazel`, `Makefile`, `build.ninja`, `fpm.toml`, `xmake.lua`, `Cargo.toml`, `ols.json`, `build.zig`, `spack.yaml`, `.gridlock/workspace.toml`, or plugin-registered build files). GridLock resolves the owning project root automatically and opens the selected build file in the editor.
* **This Window vs. New Window:** When you open a different project while a workspace is already open, GridLock asks whether to open it in **This Window** or a **New Window** (with a **Do not ask again** checkbox that saves your choice under **Edit -> Preferences -> Behavior -> Open project in**). Opening a project that is already active in another open GridLock window focuses that existing window automatically.
* **Workspace Trust (Restricted Mode):** Newly opened or newly created folders start in Restricted Mode so untrusted repositories cannot run automatic builds, tool probes, language servers, format-on-save, workspace environment variables/MPI flags (including **Run without Debugger** via `Ctrl+F5`), project-local `.gdbinit`/`.lldbinit` files, or workspace plugins until you explicitly approve the folder via the trust banner or **File -> Project & Config -> Trust Workspace...** (or revoke trust later via **Manage Workspace Trust...**).
* **Unified `Run / Debug Configurations` Hub (`Run -> Launch Configurations...`):** Centralizes build, parallel runtime, and execution-target settings in one tabbed dialog (**General**, **Build**, contextual **Parallel Runtime** and **Execution Target**, and **Instrumentation & Before Launch**):
  * **Parallel Templates:** Add **MPI Application**, **OpenMP Application**, **Hybrid MPI + OpenMP**, or **Pthreads / Multi-Threaded** profiles from the searchable **`+ Template`** picker, choose a **Build System**, inspect live command and environment previews, see hybrid thread oversubscription hints, undo accidental profile deletions, and reset a profile to template defaults at any time.
  * **Execution Targets:** Run and debug on **Local Host**, **Docker / Podman Container**, **LXD / LXC Container**, or **Remote Target (SSH / `gdbserver`)** with non-blocking runtime availability probes and optional deployment steps.
* **`File -> Project & Config -> Project Settings...`:** Edits `Target Binary`, per-target `Program Arguments`, `Working Directory`, `MPI Ranks (-np)` (capped at `256` ranks on a single host), and extra `MPI Args` for the current workspace. You can also open global `config.toml` or workspace config directly from **File -> Project & Config** with safe autoreload on save.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/new_project_dialog-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/new_project_dialog-light.png">
  <img alt="New Project Dialog" src="screenshots/new_project_dialog-dark.png">
</picture>

### Save and Restore Named Session Snapshots (`File -> Session Snapshots`)

When switching between multiple bug scenarios on the same repository (for example, investigating a rank-3 halo drift separately from an exit barrier hang), save named session profiles under `.gridlock/sessions/<name>.toml`:

1. Set up your breakpoints (including condition expressions, hit ignore counts, target rank filters, enabled/disabled state, and non-suspending logpoint templates), watched variables in **Watch**, pinned roots in **Pointer Graph**, target binary, working directory, rank count, and target environment variables.
2. Choose **File -> Session Snapshots -> Save Named Snapshot...**, enter a snapshot name (letters, digits, `.`, `_`, or `-`, such as `halo_drift_r3`), and press **OK**.
3. To switch profiles later, open **File -> Session Snapshots** and click any saved profile name to restore all breakpoints, watches, graph roots, rank count, and target launch configuration together, or pass `--session <name>` on the command line at startup.

### Launch Options From the Command Line

Pass target paths, rank counts, and named session snapshots directly from your terminal:

```bash
# Restore a named workspace snapshot at 16 ranks and pass inferior flags cleanly
gridlock --session halo_drift_r3 --ranks 16 ./build/solver -- --steps 200 --cfl 0.45
```

> [!NOTE]
> **CLI Flags vs. Active Session Limits:** Interactive `--ranks` / `-np` accepts `1..4096` during argument parsing, but the toolbar spin box, analyzers, and PMPI shared-memory buffer clamp the effective single-host limit to **`256`**. Headless `--batch` and `--mcp-stdio` modes reject values outside `1..256` immediately at parse time. `--attach <pid>`, `--remote <host:port>`, and `--core <file>` launch directly into their corresponding local attach, remote `gdbserver`, and core-dump inspection workflows on startup.

See [CLI and Automation Reference](CLI-and-Automation) for the complete authoritative flag table.

---

## 2. Attaching to a Running Process or Live MPI Job (`Ctrl+Alt+P`)

Open **`File -> Attach to Process...`** (or press **`Ctrl+Alt+P`**) and stay on the first tab: **`Local Processes (/proc)`**.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/attach_process-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/attach_process-light.png">
  <img alt="Attach to Running Process Dialog showing MPI Job grouping and ptrace_scope banner" src="screenshots/attach_process-dark.png">
</picture>

### How `/proc` MPI Job Grouping Works

GridLock scans `/proc/<pid>` (filtering to your user ID by default when **`My Processes Only`** is checked) and groups sibling ranks using MPI and scheduler environment variables:

* **World Rank**: `OMPI_COMM_WORLD_RANK`, `PMI_RANK`, `PMIX_RANK`, `SLURM_PROCID`, `MV2_COMM_WORLD_RANK`.
* **World Size**: `OMPI_COMM_WORLD_SIZE`, `PMI_SIZE`, `SLURM_NTASKS`, `MV2_COMM_WORLD_SIZE`.
* **Job Grouping Tag**: `OMPI_MCA_ess_base_jobid`, `PMIX_NAMESPACE`, `PMI_JOBID`, `SLURM_STEP_ID`, `SLURM_JOB_ID`, or parent launcher `ppid_<PPID>`.

All sibling ranks belonging to the same job appear under an expandable **`MPI Job (N ranks)`** header sorted by world rank (`Rank 0/N .. Rank N-1/N`). Non-MPI processes appear below, sorted newest-PID-first.

### Step-by-Step Local Attach

1. Start your target in an external terminal (for example, `mpirun -np 4 ./wave_solver` or a hung MPI job).
2. Press **`Ctrl+Alt+P`** in GridLock.
3. Check the top of the dialog for the **`kernel.yama.ptrace_scope`** banner:
   * On many Linux distributions, `/proc/sys/kernel/yama/ptrace_scope` defaults to `1` (or higher), which restricts attaching to non-child processes (`EPERM`). See [Linux Yama LSM documentation](https://docs.kernel.org/admin-guide/LSM/Yama.html) for policy semantics.
   * **Preferred approach:** Launch the target directly from GridLock (`F5` / **Run**) so it starts as a child of the debugger without modifying host security policy.
   * **Attaching to an existing job:** Do not change host-wide `ptrace` sysctls or add `CAP_SYS_PTRACE` to a shared `/usr/bin/gdb` binary as routine troubleshooting. On shared workstations or HPC clusters, ask your system or cluster administrator which attach method is permitted by site policy.

> [!WARNING]
> When `kernel.yama.ptrace_scope` is `1` (or `2`), `process_vm_readv` direct memory reads and `gdb -p <pid>` attaches to external processes fail with `EPERM`. Prefer launching targets under GridLock when possible, and escalate external attach requirements to your cluster administrator.
4. Filter the list using the **`Filter:`** box (matches PID, rank label, binary name, command line, or MPI job tag) and click **`Refresh`** if you started the process after opening the dialog.
5. Select what to attach:
   * **Entire MPI Job**: Click the top-level **`MPI Job (N ranks)`** row to select all child rank PIDs in world-rank order.
   * **Subset or Single Process**: `Ctrl+Click` / `Shift+Click` specific rank rows or select any standalone PID row.
6. Click **`Attach to Selected`** (or double-click the row):
   * GridLock resolves each executable's symbols, attaches one GDB instance per selected rank, syncs active breakpoints, and populates the **Server Rack** panel.
   * When you later click **`■ Stop`** or **`✕ Terminate Session`**, attached sessions detach cleanly (`-target-detach`) so external processes keep running instead of being killed.

---

## 3. Debugging `qemu-user` and `gdbserver` Targets (`target remote`)

Open **`File -> Attach to Process...`** (`Ctrl+Alt+P`) and switch to Tab 2: **`Remote Target (gdbserver / QEMU)`**.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/attach_remote-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/attach_remote-light.png">
  <img alt="Attach to Remote Target Dialog showing multi-rank localhost port range and gdb-multiarch" src="screenshots/attach_remote-dark.png">
</picture>

### Endpoint Syntax

The **`Endpoint(s):`** field accepts three forms (ports must satisfy `1 <= start <= end <= 65535`, up to `1025` ports per range):

* **Single Endpoint**: `localhost:1234`, `:1234` (normalizes to `localhost:1234`), or `192.168.122.50:2222` -> attaches as `Rank 0`.
* **Contiguous Port Range**: `localhost:1234..1237` or `localhost:1234-1237` -> expands into 4 endpoints assigned to `Rank 0 .. Rank 3`.
* **Comma-Separated Endpoints**: `node0:1234, node1:1234, node2:1234, node3:1234` -> assigns each `host:port` to `Rank 0 .. Rank N-1` in order.

### Step-by-Step Remote Connection

1. **Start the Remote Stub(s)**:
   * **QEMU User-Mode Cross-Architecture Stub (`AArch64` / `RISC-V`)**:
     ```bash
     qemu-aarch64 -g 1234 ./build-arm64/solver
     # or for RISC-V:
     qemu-riscv64 -g 1234 ./build-rv64/solver
     ```
   * **Single `gdbserver` (Local, Container, or QEMU System VM)**:
     ```bash
     gdbserver :1234 ./solver --mesh wing.msh
     ```
   * **Multi-Rank `mpirun` + Per-Rank `gdbserver` Port Range (`1234..1237`)**:
     ```bash
     mpirun -np 4 bash -c 'gdbserver :$((1234 + OMPI_COMM_WORLD_RANK)) ./wave_solver'
     ```
2. **Configure Tab 2 in the Attach Dialog**:
   * **`Endpoint(s):`**: Enter `localhost:1234` (single target) or `localhost:1234..1237` (4-rank job). Verify the green validation line reads `Resolved N remote rank endpoint(s): ...`.
   * **`Local Symbol Binary (ELF):`**: Click **`Browse...`** and select the unstripped ELF binary on your workstation so GridLock loads DWARF symbols and disassembly locally before connecting.
   * **`GDB Binary:`**: Pick `gdb` (native x86_64), `gdb-multiarch` (recommended for cross-architecture QEMU targets), `aarch64-linux-gnu-gdb`, `riscv64-linux-gnu-gdb`, or type a custom path.
   * **`Protocol Mode:`**:
     * `remote (qemu-user -g / gdbserver)`: Sends `-target-select remote <host:port>`. Required for `qemu-user -g` stubs and standard single-process `gdbserver`.
     * `extended-remote (gdbserver --multi)`: Sends `-target-select extended-remote <host:port>` for persistent `gdbserver --multi` listeners.
3. Click **`Connect Remote Target`** to attach all resolved ranks and inspect disassembly, registers, stack frames, and memory.
4. **Reusable `remote.toml` Presets**: Import or export [`examples/remote.toml`](../examples/remote.toml) presets inside **`Attach -> Remote Target`** to save explicit `host:port` endpoints, local symbol binaries, and source path substitutions for QEMU virtual machines, bare-metal `gdbserver --multi` targets, and SSH-tunneled sessions.

### Deterministic MPI Wildcard Record & Replay (Single-Host `<= 256` Ranks)

To reproduce intermittent `MPI_ANY_SOURCE` / `MPI_ANY_TAG` / `MPI_Waitany` / `MPI_Waitsome` races locally:

1. Open **Run -> Launch Configurations...** and set **`Wildcard Replay`** to **`Record Wildcards`** (this automatically enables the `libgridlock_pmpi.so` sidecar), or switch the **`Replay`** dropdown in **`MPI Diagnostics`** to **`Replay: Record`**.
2. Run the job once to capture `.gridlock/mpi_replay_rank_<r>.bin` traces.
3. Switch **`Wildcard Replay`** to **`Deterministic Replay`** (`Replay: Enforce`) and re-run under the debugger to replay the exact message arrival and completion order. See [MPI-3/4 One-Sided RMA Audits & Deterministic Wildcard Replay](MPI-RMA-and-Deterministic-Replay).

---

## 4. Importing `#SBATCH` Scripts and Cluster Configuration (Experimental / Untested)

> [!WARNING]
> **Slurm Support is Experimental:** Slurm job-step attachment and batch launch integration have not yet been validated on production Slurm clusters and may break depending on site `srun` / `pmix` / `ptrace` configurations. Local `mpirun` / `mpiexec` and direct SSH rank launches are the primary tested workflows.

Open **`Edit -> Preferences`** (`Ctrl+,`) to configure MPI hostfiles, environment variables, SSH credentials, and SLURM batch scripts.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/preferences_slurm_autodetect-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/preferences_slurm_autodetect-light.png">
  <img alt="Preferences Dialog showing 16-directive SLURM batch script auto-detection" src="screenshots/preferences_slurm_autodetect-dark.png">
</picture>

### `HPC / Cluster` Page (Local & Multi-Node `mpirun`)

* **`MPI Hosts File`**: Passed as `--hostfile <path>` by `GdbRankCoordinator` when launching `mpirun`.
* **`MPI Env Vars`**: One `KEY=VALUE` per line, injected into the spawned MPI process environment.
* **`Strict Node Affinity`**: Appends `--map-by node` to `mpirun`.

### `HPC Integration` Page (16-Directive `#SBATCH` Parser & SSH Fields)

1. Click **`Load & Auto-Detect .sbatch Script...`** (or paste an existing batch script into the **`Script Template`** editor).
2. `PreferencesDialog::parseSlurmBatchScript` extracts `module load` statements, the launcher (`srun`, `srun --mpi=pmix`, `mpirun`, `mpiexec`), and 16 SLURM flags (`--job-name`/`-J`, `--account`/`-A`, `--partition`/`-p`, `--qos`/`-q`, `--time`/`-t`, `--mem`/`--mem-per-cpu`, `--nodes`/`-N`, `--ntasks-per-node`/`--ntasks`/`-n`, `--cpus-per-task`, `--constraint`/`-C`, `--gres=gpu:...`/`--gpus`, `--output`/`-o`, `--mail-type`, `--mail-user`).
3. Edit any form field and click **`Sync Fields -> Script Preview`** to regenerate a clean `#SBATCH` script using `{FILE}` as the binary placeholder.

> [!NOTE]
> **Slurm Auto-Discovery vs. `remote.toml`**: Standard Slurm submissions via **`File -> Submit Slurm Job...`** launch directly through `sbatch` / `srun` and automatically discover compute-node rank endpoints via `squeue` and `scontrol` without needing `remote.toml`. Only if site-specific compute-node firewalls, SSH tunnel restrictions, or custom `srun` / `pmix` policies block direct attachment do you need to launch `gdbserver --multi` inside an allocation and attach manually through **`Attach -> Remote Target`** with a [`remote.toml`](../examples/remote.toml) preset (e.g., over `ssh -L 1234:compute01:1234 login.cluster.edu`).

---

## 5. Live Plugin & 2D Canvas Prototyping (`--config-dir` & `PLAYGROUND`)

Prototype Lua (`gl.*`) and C99 (`v2.0` ABI) extensions without modifying your personal `~/.config/gridlock`:

1. Configure and build GridLock with `-Dlua=auto -Dplugin_playground=true`:
   ```bash
   meson setup builddir -Dlua=auto -Dplugin_playground=true
   ninja -C builddir
   ./builddir/gridlock --config-dir /tmp/gl-sandbox
   ```
2. Open the **`PLAYGROUND`** tab in the left sidebar (`FILES | SYMBOLS | STRINGS | PLAYGROUND`) and pick a starter template or **`Blank Scratchpad (Lua)`** / **`Blank Plugin (C99)`**.
3. Press **`Ctrl+Alt+Shift+R`** (or click **`Run / Reload`**) to execute immediately, open floating 2D canvas popups, and inspect live debugger data. (`Ctrl+Shift+R` opens the **Refactor...** quick menu.)
4. Press **`Ctrl+S`** (or **`Save File...`**) to export your script to disk, or click **`Unload`** to tear down all playground panels, timers, and keymaps cleanly. See the [Plugin API Hub](Plugin-API-Hub) for full C99, C++23, and Lua references.
