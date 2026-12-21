# Remote Target (`remote.toml`) Guide & Tutorials

GridLock connects to single-process and multi-rank remote targets over GDB's Remote Serial Protocol (`-target-select remote` and `-target-select extended-remote`) using versioned **`remote.toml`** preset files (`RemoteTargetConfig`, JSON Schema: [`docs/remote.schema.json`](https://github.com/bnorthern42/GridLock/blob/master/docs/remote.schema.json), sample file: [`examples/remote.toml`](../examples/remote.toml)).

You can load or save a `remote.toml` file from **`File -> Attach to Process...`** (`Ctrl+Alt+P`) -> **`Remote Target (gdbserver / QEMU)`** via **`Import remote.toml...`** / **`Export remote.toml...`**, or connect directly to a single stub from the CLI with:

```bash
gridlock --remote localhost:1234 ./build-arm64/solver
```

For global `config.toml` and workspace `.gridlock/*.toml` files, see the [TOML Configuration Reference](TOML-Configuration-Reference).

---

## 1. Complete `remote.toml` Schema & Validation Rules

`docs/remote.schema.json` provides an editor-validation aid for `remote.toml`. Actual runtime validation is enforced by `RemoteTargetConfig::loadRemoteTomlPreset()`, which differs in a few places: for example, the JSON schema accepts a 2-character string such as `"xx"` for `endpoints` and rejects an empty `gdb_binary = ""`, whereas the parser requires a `:` (`host:port`) in every endpoint segment and defaults an empty `gdb_binary` to `"gdb"`.

### Top-Level Keys

| Key | Type | Required | Default | Validation / Notes |
| :--- | :--- | :---: | :--- | :--- |
| `version` | `integer` | Optional *(recommended)* | `1` | Must equal `1` if present; any other integer or type fails validation. |
| `[target]` | `table` | **Yes** | - | Connection endpoints, local symbols, GDB binary, and protocol mode. |
| `[paths]` | `table` | No | - | Optional DWARF source path substitution rules (`substitute`). |

### `[target]` Table

| Key | Type | Required | Default | Description & Validation Rules |
| :--- | :--- | :---: | :--- | :--- |
| `name` | `string` | No | `""` | Human-readable preset label displayed in the Attach dialog's validation status line. |
| `endpoints` | `string` or `array<string>` | **Yes** | - | Remote GDB stub endpoint(s). Accepts a single `host:port`, an inclusive port range (`host:start..end` or `host:start-end`), a comma-separated string, or a non-empty TOML array of `host:port` / range strings. Each expanded endpoint receives sequential zero-based `mpiRank` `0 .. N-1`. |
| `symbol_binary` | `string` | No | `""` | Path on the **local host** to the unstripped ELF binary containing DWARF debug symbols. Leave empty (`""`) for bare-metal or QEMU system stubs where symbols are loaded later or inspected in disassembly. |
| `gdb_binary` | `string` | No | `"gdb"` | Host GDB executable name or absolute path (for example `"gdb"`, `"gdb-multiarch"`, `"aarch64-linux-gnu-gdb"`, `"riscv64-unknown-elf-gdb"`). |
| `protocol_mode` | `string` | No | `"remote"` | GDB/MI `-target-select` mode: `"remote"` (standard attach/detach stub such as QEMU/OpenOCD/single-run `gdbserver`) or `"extended-remote"` (persistent `gdbserver --multi` supporting restart/re-attach). |
| `auto_connect` | `boolean` | No | `false` | Optional flag persisted in `remote.toml` indicating whether automated workflows may connect immediately after import. |

### Endpoint Expansion Rules (`RemoteTargetConfig::expandRemoteEndpoints`)

* **Host defaulting:** Leading `:1234` expands the host to `localhost`. Hostnames must not contain whitespace.
* **Port bounds:** Every port must satisfy `1 <= start <= end <= 65535`.
* **Range cap:** Each individual `host:start..end` (or `host:start-end`) segment expands at most `1025` ports (`end - start <= 1024`).
* **Multi-node ordering:** Endpoints expand strictly left-to-right into `Rank 0`, `Rank 1`, ..., `Rank N-1`, matching MPI world-rank numbering when per-rank `gdbserver` ports are assigned sequentially.

### `[paths]` Table

| Key | Type | Required | Default | Description & Validation Rules |
| :--- | :--- | :---: | :--- | :--- |
| `substitute` | `array<inline table>` | No | `[]` | Array of `{ from = "<remote_prefix>", to = "<local_prefix>" }` tables. Both `from` and `to` must be non-empty single-line strings. GridLock sends `-gdb-set substitute-path "<from>" "<to>"` to every connected rank and applies the same mapping when opening files in `SourceCodeView`. |

> [!TIP]
> If you also set persistent workspace path rules in **Edit -> Preferences -> Debugger -> Source Path Mappings**, those live in `.gridlock/workspace.toml` under `[debugger.source_map]` and apply across both local and remote sessions.

---

## 2. Ready-to-Copy `remote.toml` Templates

### Template A: Single-Host Linux Workstation (`gdbserver`)

```toml
version = 1

[target]
name = "Compute Workstation (Single Rank)"
endpoints = "localhost:2345"
symbol_binary = "/home/dev/projects/solver/build/solver"
gdb_binary = "gdb"
protocol_mode = "extended-remote"
auto_connect = false

[paths]
substitute = [
  { from = "/scratch/dev/solver", to = "/home/dev/projects/solver" }
]
```

### Template B: Multi-Node Slurm MPI Cluster (2 Nodes × 4 Ranks)

```toml
version = 1

[target]
name = "Slurm 8-Rank MPI (node01 + node02)"
endpoints = [
  "node01:2345..2348",
  "node02:2349..2352"
]
symbol_binary = "/home/dev/projects/wave_solver/builddir/wave_solver"
gdb_binary = "gdb"
protocol_mode = "extended-remote"
auto_connect = false

[paths]
substitute = [
  { from = "/lustre/projects/wave_solver", to = "/home/dev/projects/wave_solver" },
  { from = "/opt/spack/stage/wave_solver", to = "/home/dev/projects/wave_solver" }
]
```

### Template C: QEMU / OpenOCD / Spike Bare-Metal & RISC-V Stub

```toml
version = 1

[target]
name = "RISC-V 64 QEMU / OpenOCD Bare-Metal"
endpoints = "localhost:3333"
symbol_binary = "/home/dev/firmware/build/kernel.elf"
gdb_binary = "gdb-multiarch"
protocol_mode = "remote"
auto_connect = false

[paths]
substitute = [
  { from = "/workspace/firmware", to = "/home/dev/firmware" }
]
```

---

## 3. Step-by-Step `remote.toml` Tutorials

### Tutorial 1 - Remote Linux Workstation / Compute Node (`ssh` + `gdbserver`)

**Goal:** Debug a binary running on a remote Linux host `compute01.lab.internal` from your local GridLock workstation with full local source editing and breakpoint resolution.

#### Step 1: Set Up Passwordless SSH Key Auth
```bash
ssh-keygen -t ed25519 -C "gridlock-remote"
ssh-copy-id dev@compute01.lab.internal
ssh dev@compute01.lab.internal "which gdbserver"
```

#### Step 2: Compile With `-g -O0` and Keep a Local Symbol Copy
These remote labs assume you already have your own external solver source and target compiler toolchain (for example, `main.cpp`, `wave_solver`, `solver.c`, or `firmware.elf`). Build on the remote host (or cross-compile locally) with debug symbols enabled, creating build output directories first, and copy the unstripped ELF locally so GDB resolves DWARF types and line tables without streaming megabytes of debug sections over TCP:

```bash
# On compute01.lab.internal (remote path: /scratch/dev/solver)
mkdir -p /scratch/dev/solver/build
g++ -g -O0 /scratch/dev/solver/main.cpp -o /scratch/dev/solver/build/solver

# On your local workstation (local path: /home/dev/solver)
mkdir -p /home/dev/solver/build
scp dev@compute01.lab.internal:/scratch/dev/solver/build/solver /home/dev/solver/build/solver
```

#### Step 3: Start `gdbserver` Over an SSH Local Port Forward

> [!WARNING]
> **`gdbserver` has no built-in authentication or encryption**, and per the [GNU `gdbserver` manual](https://sourceware.org/gdb/current/onlinedocs/gdb.html/Server.html), it may ignore the host part of a `host:port` argument and listen on all interfaces. Before launching `gdbserver`, confirm host firewall rules or network isolation restrict reachability to trusted hosts, and verify the actual listening socket (for example, `ss -lntp`). **SSH local port forwarding (`-L`) alone does not close or restrict the remote listening port.**

Start `gdbserver --multi` on the remote host (only when port reachability is restricted by firewall or isolated network) and tunnel local port `2345` over SSH:

```bash
ssh -L 2345:127.0.0.1:2345 dev@compute01.lab.internal \
  "gdbserver --multi 127.0.0.1:2345 /scratch/dev/solver/build/solver --steps 100"
```

*(To attach to an already-running PID instead, use `gdbserver --attach 127.0.0.1:2345 <PID>` and set `protocol_mode = "remote"`.)*

#### Step 4: Write `remote.toml` With Source Path Mapping
Save `remote.toml` inside your local workspace:

```toml
version = 1

[target]
name = "compute01 gdbserver (tunneled)"
endpoints = "localhost:2345"
symbol_binary = "/home/dev/solver/build/solver"
gdb_binary = "gdb"
protocol_mode = "extended-remote"
auto_connect = false

[paths]
substitute = [
  { from = "/scratch/dev/solver", to = "/home/dev/solver" }
]
```

#### Step 5: Import, Connect & Verify Local Source Resolution
1. Open your local `/home/dev/solver` folder in GridLock (**File -> Open Workspace...**).
2. Press **`Ctrl+Alt+P`** (**File -> Attach to Process...**) and switch to **`Remote Target (gdbserver / QEMU)`**.
3. Click **`Import remote.toml...`** and select your `remote.toml`. Confirm the validation banner shows `1 endpoint (localhost:2345)` and `1 path substitution`.
4. Click **`Connect to Remote Target`**.
5. Set a breakpoint in your local `main.cpp` and press **`F5`** (`Continue`). Verify the editor highlights the local `.cpp` line (instead of falling back to `[ASM STEP]` disassembly) and **`Variables`** populates live local values.

---

### Tutorial 2 - Multi-Rank MPI Debugging on a Slurm Cluster (`sbatch` / `srun` + `scontrol`)

**Goal:** Debug an 8-rank MPI job across 2 Slurm compute nodes (`--nodes=2 --ntasks-per-node=4`), resolving node hostnames with `scontrol` and connecting GridLock to all 8 per-rank `gdbserver` ports (`basePort + rank`).

GridLock supports two complementary Slurm workflows:
1. **Managed Slurm Submission (`Preferences -> HPC Integration` + `LocalSlurmBackend`):** Enable **Show `Submit Slurm Job...` in File menu** (`Preferences -> HPC / Cluster`), configure your SSH login host, partition, account, nodes, tasks per node, modules, Spack root, and `Base gdbserver Port` (default `2345`), and GridLock automatically stages a per-rank `gdbserver --multi` wrapper, submits via `sbatch --parsable`, polls `squeue`, expands allocated nodes via `scontrol show hostnames`, opens an SSH multi-port tunnel, and attaches all ranks automatically.
2. **Manual / Existing Allocation + `remote.toml` Preset (shown below):** Ideal when your cluster uses custom launchers, interactive `salloc` sessions, or pre-existing job scripts.

#### Step 1: Launch Ranks Under Per-Rank `gdbserver` Inside Slurm

> [!WARNING]
> **`gdbserver` provides zero built-in authentication or encryption** and may bind on all interfaces (`0.0.0.0:${PORT}` below, matching GridLock's generated Slurm wrapper). Run this only inside an isolated cluster compute network or behind strict host firewalling that blocks untrusted clients. Confirm the active listener and firewall policy before starting; SSH `-L` forwarding does not close the compute-node port.

Create a Slurm job script `debug_mpi.sbatch`:

```bash
#!/bin/bash
#SBATCH --job-name=gridlock_mpi_dbg
#SBATCH --partition=compute
#SBATCH --account=proj_cfd
#SBATCH --nodes=2
#SBATCH --ntasks-per-node=4
#SBATCH --cpus-per-task=2
#SBATCH --time=01:00:00
#SBATCH --output=gridlock_%j.log

module purge
module load gcc/13 openmpi/5 gdb

# Optional Spack environment activation:
# source /opt/spack/share/spack/setup-env.sh
# spack env activate my_solver_env

# Precondition: build /lustre/proj/wave_solver/build/wave_solver with -g -O0 first.
export BASE_PORT=2345
srun --export=ALL,BASE_PORT bash -c '
  RANK=${SLURM_PROCID:-0}
  PORT=$((BASE_PORT + RANK))
  echo "Rank ${RANK} listening on $(hostname):${PORT}"
  exec gdbserver --multi "0.0.0.0:${PORT}" /lustre/proj/wave_solver/build/wave_solver --steps 200
'
```

Submit the job and wait until `squeue` shows `R` (`RUNNING`):

```bash
JOB_ID=$(sbatch --parsable debug_mpi.sbatch)
squeue -j "$JOB_ID"
```

#### Step 2: Resolve Compute Node Hostnames via `scontrol`
Once running, expand the Slurm nodelist into ordered hostnames:

```bash
scontrol show hostnames "$(squeue -j "$JOB_ID" -h -o '%N')"
# Example output:
# compute-n01
# compute-n02
```

With `--ntasks-per-node=4` and `BASE_PORT=2345`:
* Ranks `0..3` live on `compute-n01:2345..2348`.
* Ranks `4..7` live on `compute-n02:2349..2352`.

#### Step 3: Write `slurm_remote.toml` and Attach All 8 Ranks
If your workstation can reach compute nodes directly (or over VPN):

```toml
version = 1

[target]
name = "Slurm Job 8-Rank MPI"
endpoints = [
  "compute-n01:2345..2348",
  "compute-n02:2349..2352"
]
symbol_binary = "/home/dev/projects/wave_solver/build/wave_solver"
gdb_binary = "gdb"
protocol_mode = "extended-remote"
auto_connect = false

[paths]
substitute = [
  { from = "/lustre/proj/wave_solver", to = "/home/dev/projects/wave_solver" }
]
```

*(If compute nodes are firewalled behind a login node, forward the 8 ports to `localhost:2345..2352` as shown in Tutorial 3 and set `endpoints = "localhost:2345..2352"`.)*

Open **`Ctrl+Alt+P` -> `Remote Target` -> `Import remote.toml...`**, select `slurm_remote.toml`, and click **`Connect to Remote Target`**. All 8 ranks appear in **Server Rack** (`RANK 0`..`RANK 7`), synchronized with **Variables**, **Differential Variable Grid**, **Collective Alignment**, and **Memory Diff**.

---

### Tutorial 3 - Multi-Hop Bastion / Login-Node Tunneling (`ProxyJump` & `ControlMaster`)

**Goal:** Debug MPI ranks running on private compute nodes (`compute-n01`, `compute-n02`) behind a bastion and cluster login node (`bastion.uni.edu` -> `login.hpc.uni.edu`) without triggering repeated Duo/MFA prompts.

#### Step 1: Configure `~/.ssh/config` With `ProxyJump` and `ControlMaster`
Create a multiplexed SSH control socket directory and add host entries to `~/.ssh/config`:

```bash
mkdir -p ~/.ssh/cm && chmod 700 ~/.ssh/cm
```

```sshconfig
Host hpc-bastion
    HostName bastion.uni.edu
    User bnorthern
    IdentityFile ~/.ssh/id_ed25519
    ControlMaster auto
    ControlPath ~/.ssh/cm/%r@%h:%p
    ControlPersist 4h
    ServerAliveInterval 30
    ServerAliveCountMax 3

Host hpc-login
    HostName login.hpc.uni.edu
    User bnorthern
    ProxyJump hpc-bastion
    IdentityFile ~/.ssh/id_ed25519
    ControlMaster auto
    ControlPath ~/.ssh/cm/%r@%h:%p
    ControlPersist 4h
    ServerAliveInterval 30
    ServerAliveCountMax 3
```

#### Step 2: Authenticate Once, Then Open Multi-Rank Local Port Forwards
Authenticate once (handling any MFA prompt on the master control connection):

```bash
ssh -MNf hpc-login
```

Now forward every rank's remote `compute-nXX:port` to `127.0.0.1:<port>` over the existing multiplexed socket (zero extra MFA prompts):

```bash
ssh -N -f \
  -L 127.0.0.1:2345:compute-n01:2345 \
  -L 127.0.0.1:2346:compute-n01:2346 \
  -L 127.0.0.1:2347:compute-n01:2347 \
  -L 127.0.0.1:2348:compute-n01:2348 \
  -L 127.0.0.1:2349:compute-n02:2349 \
  -L 127.0.0.1:2350:compute-n02:2350 \
  -L 127.0.0.1:2351:compute-n02:2351 \
  -L 127.0.0.1:2352:compute-n02:2352 \
  hpc-login
```

#### Step 3: Point `remote.toml` at the Local Tunneled Range
```toml
version = 1

[target]
name = "Bastion-Tunneled 8-Rank Slurm Job"
endpoints = "localhost:2345..2352"
symbol_binary = "/home/dev/projects/wave_solver/build/wave_solver"
gdb_binary = "gdb"
protocol_mode = "extended-remote"
auto_connect = false

[paths]
substitute = [
  { from = "/lustre/proj/wave_solver", to = "/home/dev/projects/wave_solver" }
]
```

When finished, cleanly close the master SSH socket with `ssh -O exit hpc-login`.

---

### Tutorial 4 - QEMU / OpenOCD / Spike Bare-Metal & RISC-V Remote Debugging

**Goal:** Debug cross-architecture user-space binaries (`qemu-aarch64 -g 1234`), bare-metal QEMU/Spike RISC-V kernels (`localhost:1234`), or JTAG/SWD microcontrollers exposed by OpenOCD (`localhost:3333`).

#### Option A: Cross-Architecture `qemu-user` (`AArch64` or `RISC-V 64`)
1. Cross-compile your external `solver.c` with debug symbols (`-g -O0`), creating the output directory first:
   ```bash
   mkdir -p build-arm64
   aarch64-linux-gnu-gcc -g -O0 -static solver.c -o build-arm64/solver
   ```
2. Start the QEMU gdbstub paused at entry:
   ```bash
   qemu-aarch64 -g 1234 ./build-arm64/solver
   ```
3. Create `qemu_arm64.toml`:
   ```toml
   version = 1

   [target]
   name = "QEMU AArch64 User Stub"
   endpoints = "localhost:1234"
   symbol_binary = "/home/dev/projects/solver/build-arm64/solver"
   gdb_binary = "gdb-multiarch"
   protocol_mode = "remote"
   auto_connect = false
   ```
4. Import `qemu_arm64.toml` in **`Ctrl+Alt+P` -> `Remote Target`** and click **`Connect to Remote Target`**. GridLock automatically expands the **AArch64** register group (`x0`–`x30`, `sp`, `pc`, `cpsr`/`nzcv`, `v0`–`v31`) in **`Registers`** and populates `[Registers & ELF Symbols]` in **`Variables`** on stripped or assembly frames.

#### Option B: OpenOCD Hardware Probe / Spike RISC-V Simulator
1. Start OpenOCD (default GDB port `3333`) or Spike (`spike --rbb-port=9824` + OpenOCD):
   ```bash
   openocd -f interface/stlink.cfg -f target/stm32f4x.cfg
   ```
2. Create `openocd_remote.toml`:
   ```toml
   version = 1

   [target]
   name = "OpenOCD JTAG/SWD Target"
   endpoints = "localhost:3333"
   symbol_binary = "/home/dev/firmware/build/firmware.elf"
   gdb_binary = "gdb-multiarch"
   protocol_mode = "remote"
   auto_connect = false

   [paths]
   substitute = [
     { from = "/build/firmware", to = "/home/dev/firmware" }
   ]
   ```
3. **Hardware Trigger Limits:** Bare-metal JTAG/SWD and RISC-V debug modules typically expose only **2–6 hardware breakpoints** and **1–4 hardware watchpoints** (and flash memory cannot be patched with software `ebreak`/`bkpt` traps). Keep active breakpoint/watchpoint counts within your MCU's FPB/DWT/Trigger limit in **Execution Control Center** (`Ctrl+Shift+B`), disable unused breakpoints instead of deleting them, and use **`GDB Console`** (`monitor reset halt`) when resetting bare-metal state.

---

## 4. Troubleshooting `remote.toml`

| Symptom | Root Cause | Fix |
| :--- | :--- | :--- |
| **GridLock shows `[ASM STEP]` / disassembly instead of `.cpp`/`.s` source** | The DWARF `DW_AT_comp_dir` path compiled on the remote cluster does not match your local filesystem path. | Check the remote compile directory (`readelf --debug-dump=info <symbol_binary> \| grep -m3 DW_AT_comp_dir`) and add `{ from = "<remote_dir>", to = "<local_dir>" }` under `[paths] substitute` in `remote.toml` (or in `Preferences -> Debugger -> Source Path Mappings`). |
| **`Connection refused` or attach timeout on compute nodes** | Compute-node firewall blocks inbound TCP ports from login/workstation subnets, or `gdbserver` is not reachable on the expected interface. | Confirm network/firewall policy restricts access to trusted debug hosts, check the actual listening socket (`ss -lntp`), and use SSH `-L` port forwarding (Tutorial 3) over port `22`. Note that SSH forwarding alone does not close the remote port, and `gdbserver` has no built-in security (and may ignore the host portion of a bind argument). Also check `Attach Retry Timeout` (`2..120 s`, default `15 s`) under `Preferences -> HPC / Cluster`. |
| **`ptrace: Operation not permitted` (`EPERM`) when attaching to remote PIDs** | Remote Linux host enforces `/proc/sys/kernel/yama/ptrace_scope = 1` (or `2`). | Launch the process directly under `gdbserver` instead of `--attach` (preferred). Do not change host-wide `ptrace` sysctls or add capabilities to shared `gdb` binaries; ask your cluster administrator for permitted attach policy. See [Linux Yama LSM documentation](https://docs.kernel.org/admin-guide/LSM/Yama.html). |
| **`Architecture rejected target-supplied description` or garbled registers** | Local `gdb_binary` was compiled only for host `x86_64` while the remote target is `AArch64`, `ARM`, or `RISC-V`. | Set `gdb_binary = "gdb-multiarch"` (Debian/Ubuntu) or the target cross-GDB (`aarch64-linux-gnu-gdb`, `riscv64-unknown-elf-gdb`) in `[target]`. |
| **Restarting the target disconnects the stub** | `protocol_mode = "remote"` terminates `gdbserver` once the inferior exits. | Launch `gdbserver --multi` on the remote host and set `protocol_mode = "extended-remote"` in `remote.toml`. |
| **Validation fails with `Invalid target.endpoints`** | Missing `:port`, whitespace in hostname, port outside `1..65535`, inverted range (`end < start`), or range exceeding `1025` ports. | Use valid `host:port`, `host:start..end`, or string-array entries (for example `endpoints = ["node01:2345..2348", "node02:2349..2352"]`). |

---

## 5. Related Guides

* [TOML Configuration Reference](TOML-Configuration-Reference) - Complete schema for `config.toml`, `.gridlock/settings.toml`, `.gridlock/workspace.toml`, session snapshots, EventPoint TOML presets, and `plugins.toml`.
* [Quickstart and Workflows](Quickstart-and-Workflows) - Local `/proc` MPI attach, Slurm `#SBATCH` import, and CLI launch flags.
* [Configuration and Customization](Configuration-and-Customization) - `Preferences -> HPC Integration` SSH/Slurm/Spack settings and source path mappings.
* [Registers and SIMD Vector Inspection](Registers-and-SIMD-Inspection) - Multi-architecture `x86_64`, `i386`, `AArch64`, `ARM`, and `RISC-V` register groups.
