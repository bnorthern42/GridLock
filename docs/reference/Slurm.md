# Slurm Workload Manager Reference

Comprehensive HPC reference for the **Slurm Workload Manager** (Simple Linux Utility for Resource Management), covering cluster architecture and daemons, essential user commands, `#SBATCH` batch script templates for OpenMP, MPI, hybrid MPI+OpenMP, and job arrays, interactive `salloc`/`srun` workflows, MPI process-management interfaces (PMI-1, PMI-2, PMIx), and debugging Slurm jobs with GridLock.

> **Companion Reference Manuals:** [Reference Index](README.md) · [GDB](GDB.md) · [MPI](MPI.md) · [OpenMP](OpenMP.md) · [POSIX Threads](Pthreads.md) · [C++ (C++17/20/23)](CPP.md) · [C (C11/17/23)](C.md) · [Fortran (90-2018)](Fortran.md) · [x86-64 Assembly](ASM-x86_64.md) · [ARMv8-A Assembly](ASM-ARMv8.md)

---

## 1. Core Architecture & Concepts

Slurm is a centralized, fault-tolerant resource manager and job scheduler used on Linux HPC clusters. Understanding how its daemons and scheduling entities interact makes it much easier to diagnose pending jobs, node allocation failures, and MPI launch issues.

### System Daemons & Authentication

| Component | Runs On | Role |
| :--- | :--- | :--- |
| **`slurmctld`** | Management / controller node | Central scheduler and state manager. Tracks node health, partitions, pending/running queues, resource allocations, and dispatches job launch requests to compute nodes. |
| **`slurmd`** | Every compute node | Node-level execution daemon. Monitors local CPU/memory/GPU state, enforces cgroup limits, spawns job steps (`slurmstepd`), and forwards stdio/signals back to `srun` or log files. |
| **`slurmdbd`** | Accounting / database node | Optional accounting daemon fronting MariaDB/MySQL. Stores job history (`sacct`), fair-share usage (`sshare`), associations, QOS limits, and account billing records. |
| **MUNGE (`munged`)** | Controller, compute, and login nodes | Shared-key cryptographic credential service. Every `sbatch`, `srun`, `squeue`, and `scontrol` RPC is signed with a short-lived MUNGE credential proving the user's UID/GID across nodes without SSH passwords. |

### Scheduling Entities

| Entity | Definition | Practical Notes |
| :--- | :--- | :--- |
| **Partition** | Logical queue of compute nodes with shared limits (max walltime, max nodes, GPU type, priority, access control). | Selected via `-p <partition>`. Inspect defaults and limits with `sinfo`. |
| **Node** | Physical (or virtual) compute host managed by `slurmd` with sockets, cores, threads, RAM, and optional GRES (such as GPUs). | Nodes can be `idle`, `alloc`, `mix` (partially allocated), `drain`, or `down`. |
| **Allocation** | A reserved set of resources (nodes, CPUs, memory, GPUs) granted to a user for a bounded walltime (`-t`). | Created non-interactively by `sbatch` or interactively by `salloc`. |
| **Job** | A scheduled unit of work owning one allocation and identified by a numeric `SLURM_JOB_ID`. | Batch scripts execute on the first allocated node; parallel work runs as job steps. |
| **Job Step** | One parallel executable launch inside a job allocation, created by `srun` (numbered `<jobid>.0`, `<jobid>.1`, ...). | A single `sbatch` script can run multiple sequential or concurrent `srun` steps. |

---

## 2. Essential User Commands Cheat Sheet

### Cluster Inspection

| Command | Common Flags & Examples | Purpose |
| :--- | :--- | :--- |
| **`sinfo`** | `sinfo`, `sinfo -N -l`, `sinfo -o "%P %a %l %D %t %C %m %G"` | Display partition availability, walltime limits, node counts/states, CPU/memory totals, and GRES (GPUs). |
| **`scontrol`** | `scontrol show partition`, `scontrol show node <node>`, `scontrol show job <jobid>` | Inspect detailed configuration and live state of partitions, nodes, or jobs (including exact `Reason`, `WorkDir`, `StdOut`, and allocated `NodeList`). |

### Submitting & Running Jobs

| Command | Common Flags & Examples | Purpose |
| :--- | :--- | :--- |
| **`sbatch`** | `sbatch job.slurm`, `sbatch --dependency=afterok:<id> post.slurm`, `sbatch --test-only job.slurm` | Submit a batch script for asynchronous execution. `--test-only` validates syntax and estimates start time without queuing the job. |
| **`srun`** | `srun -n 8 ./app`, `srun --mpi=pmix ./mpi_app`, `srun --pty bash -i` | Launch a parallel job step inside an existing allocation, or request a direct allocation and run immediately. |
| **`salloc`** | `salloc -N 2 -n 8 -t 00:30:00 -p debug` | Request an interactive resource allocation and spawn a shell with `SLURM_*` variables set so subsequent `srun` commands execute on allocated compute nodes. |
| **`sattach`** | `sattach <jobid>.<stepid>` | Attach stdin, stdout, and stderr to a currently running job step (useful for inspecting live output or sending signals). |

### Monitoring, Accounting & Job Control

| Command | Common Flags & Examples | Purpose |
| :--- | :--- | :--- |
| **`squeue`** | `squeue --me`, `squeue -u $USER -t R,PD`, `squeue -j <jobid> --start` | Inspect queued (`PD`) and running (`R`) jobs. `--start` reports the scheduler's estimated start time for a pending job. |
| **`scancel`** | `scancel <jobid>`, `scancel -u $USER`, `scancel -n myjob`, `scancel --signal=USR1 <jobid>` | Cancel a job/step or deliver a specific POSIX signal to a running job. |
| **`sstat`** | `sstat -j <jobid>.0 --format=JobID,MaxRSS,AveCPU,NTasks` | Query live CPU, memory (`MaxRSS`), and I/O statistics for a **currently running** job step. |
| **`sacct`** | `sacct -j <jobid> --format=JobID,JobName,State,ExitCode,Elapsed,MaxRSS,AllocCPUS` | Query accounting records for **completed or running** jobs (requires `slurmdbd`). Essential for checking `OUT_OF_MEMORY`, `TIMEOUT`, and non-zero `ExitCode`. |
| **`sprio`** | `sprio -j <jobid>`, `sprio -l` | Inspect multifactor job priority components (age, fair-share, job size, partition, QOS) for pending jobs. |
| **`sshare`** | `sshare -u $USER -l` | Display fair-share allocations, normalized usage, and effective fair-share factor per account/user. |
| **`sbcast`** | `sbcast -f ./my_binary /tmp/my_binary` | Broadcast an executable or read-only data file directly to local storage on all nodes allocated to the current job to reduce shared-filesystem metadata load. |
| **`sview`** | `sview` | Optional GTK graphical client (when installed on the cluster) for browsing partitions, nodes, and job states. |
| **`swait`** | `swait <jobid>` | Block until a specified job completes (or wait in automation scripts without polling `squeue` in a tight loop). |

---

## 3. `#SBATCH` Directives & Batch Script Templates

`#SBATCH` lines must appear at the top of a batch script before the first executable shell command. Command-line flags passed to `sbatch` override `#SBATCH` directives inside the script.

### Common `#SBATCH` Directives

| Short / Long Flag | Example | Meaning |
| :--- | :--- | :--- |
| `-J` / `--job-name` | `#SBATCH --job-name=stencil_mpi` | Human-readable job name shown in `squeue` and `sacct`. |
| `-o` / `--output` | `#SBATCH --output=logs/%x-%j.out` | Stdout log path (`%x` = job name, `%j` = job ID, `%A_%a` = array job/task ID). Combine with `-e/--error` to separate stderr. |
| `-p` / `--partition` | `#SBATCH --partition=compute` | Target partition (queue). |
| `-A` / `--account` | `#SBATCH --account=hpc_course` | Charge / allocation account (often required on university and national clusters). |
| `-t` / `--time` | `#SBATCH --time=01:00:00` | Maximum walltime (`MM`, `MM:SS`, `HH:MM:SS`, or `D-HH:MM:SS`). Shorter accurate limits backfill faster. |
| `-N` / `--nodes` | `#SBATCH --nodes=2` | Number of compute nodes requested (`min-max` range also supported). |
| `-n` / `--ntasks` | `#SBATCH --ntasks=16` | Total number of parallel tasks (MPI ranks) across the job. |
| `--ntasks-per-node` | `#SBATCH --ntasks-per-node=8` | Exact number of tasks (MPI ranks) placed on each allocated node. |
| `-c` / `--cpus-per-task` | `#SBATCH --cpus-per-task=4` | Number of CPU cores per task (for OpenMP or Pthreads worker threads). |
| `--mem` | `#SBATCH --mem=16G` | Total memory per node (`M` or `G` suffix). Mutually exclusive with `--mem-per-cpu`. |
| `--mem-per-cpu` | `#SBATCH --mem-per-cpu=2G` | Memory allocated per requested CPU core. |
| `-G` / `--gpus` | `#SBATCH --gpus=1` | Total GPUs requested (clusters may also use `--gres=gpu:1` or `--gpus-per-node=1`). |
| `-C` / `--constraint` | `#SBATCH --constraint=avx512` | Restrict node selection to hardware features defined by the cluster administrator. |
| `--mail-user` | `#SBATCH --mail-user=user@example.edu` | Email address for job state notifications. |
| `--mail-type` | `#SBATCH --mail-type=BEGIN,END,FAIL` | Events triggering email (`NONE`, `BEGIN`, `END`, `FAIL`, `TIME_LIMIT_90`, `ALL`). |

### Key Slurm Environment Variables

| Variable | Value Inside Job / Step |
| :--- | :--- |
| `SLURM_JOB_ID` | Unique numeric ID of the current job. |
| `SLURM_NTASKS` | Total number of tasks allocated to the job or step. |
| `SLURM_CPUS_PER_TASK` | Value of `-c/--cpus-per-task` (use this to set `OMP_NUM_THREADS`). |
| `SLURM_SUBMIT_DIR` | Working directory from which `sbatch` was invoked. |
| `SLURM_NODELIST` | Compact list of allocated hostnames (expand with `scontrol show hostnames "$SLURM_NODELIST"`). |
| `SLURM_PROCID` / `SLURM_LOCALID` | Global task rank (0..N-1) and node-local task index inside an `srun` step. |
| `SLURM_ARRAY_JOB_ID` / `SLURM_ARRAY_TASK_ID` | Parent array job ID and current array element index. |

### Template 1: Single-Node OpenMP Job

```bash
#!/bin/bash
#SBATCH --job-name=omp_stencil
#SBATCH --output=%x-%j.out
#SBATCH --partition=compute
#SBATCH --account=my_account
#SBATCH --nodes=1
#SBATCH --ntasks=1
#SBATCH --cpus-per-task=8
#SBATCH --mem=8G
#SBATCH --time=00:30:00

set -euo pipefail

export OMP_NUM_THREADS="${SLURM_CPUS_PER_TASK}"
export OMP_PLACES=cores
export OMP_PROC_BIND=close

srun --cpu-bind=cores ./stencil_omp
```

### Template 2: Multi-Node MPI Job (`srun` with PMIx / PMI-2)

```bash
#!/bin/bash
#SBATCH --job-name=mpi_solver
#SBATCH --output=%x-%j.out
#SBATCH --partition=compute
#SBATCH --account=my_account
#SBATCH --nodes=2
#SBATCH --ntasks-per-node=4
#SBATCH --cpus-per-task=1
#SBATCH --mem-per-cpu=2G
#SBATCH --time=00:45:00

set -euo pipefail

# Inspect supported PMI plugins on your cluster with: srun --mpi=list
# Use --mpi=pmix (Open MPI 4/5+, MPICH 4+) or --mpi=pmi2 if PMIx is unavailable.
srun --mpi=pmix ./mpi_solver --steps 1000
```

### Template 3: Hybrid MPI + OpenMP Job (Explicit Thread Placement)

```bash
#!/bin/bash
#SBATCH --job-name=hybrid_mpi_omp
#SBATCH --output=%x-%j.out
#SBATCH --partition=compute
#SBATCH --account=my_account
#SBATCH --nodes=2
#SBATCH --ntasks-per-node=2
#SBATCH --cpus-per-task=4
#SBATCH --mem=16G
#SBATCH --time=01:00:00

set -euo pipefail

export OMP_NUM_THREADS="${SLURM_CPUS_PER_TASK}"
export OMP_PLACES=cores
export OMP_PROC_BIND=close

# --cpu-bind=verbose logs exact per-rank CPU affinity masks to stderr for verification
srun --mpi=pmix --cpus-per-task="${SLURM_CPUS_PER_TASK}" --cpu-bind=verbose,cores ./hybrid_solver
```

> [!TIP]
> In newer Slurm versions (22.05+), `srun` does **not** automatically inherit `--cpus-per-task` from `#SBATCH` unless you pass `--cpus-per-task="${SLURM_CPUS_PER_TASK}"` on the `srun` line or export `SRUN_CPUS_PER_TASK="${SLURM_CPUS_PER_TASK}"`.

### Template 4: Job Array (Parameter Sweep with Concurrency Cap)

Create the log output directory **before** calling `sbatch` (`mkdir -p logs`), because Slurm opens `--output` before the job script executes:

```bash
#!/bin/bash
#SBATCH --job-name=param_sweep
#SBATCH --output=logs/%x-%A_%a.out
#SBATCH --partition=compute
#SBATCH --account=my_account
#SBATCH --array=0-15%4
#SBATCH --ntasks=1
#SBATCH --cpus-per-task=2
#SBATCH --mem=4G
#SBATCH --time=00:20:00

set -euo pipefail

# Run 16 tasks (IDs 0..15) with at most 4 running concurrently (%4)
INPUT_FILE=$(printf "cases/case_%02d.cfg" "${SLURM_ARRAY_TASK_ID}")
srun ./sim_runner --config "${INPUT_FILE}"
```

---

## 4. Interactive Jobs & Debugging Workflows with GridLock

### Interactive Compute-Node Sessions (`salloc` + `srun`)

Never run heavy builds, MPI ranks, or multi-rank debugger sessions directly on a shared cluster login node. Instead, reserve a short interactive allocation on a debug/interactive partition:

```bash
# Reserve 2 nodes, 4 MPI ranks (2 per node), for 30 minutes
salloc --partition=debug --nodes=2 --ntasks-per-node=2 --cpus-per-task=1 --time=00:30:00

# Inside the allocation, launch ranks directly on the allocated compute nodes:
srun --mpi=pmix --label ./my_debug_binary

# Or open an interactive bash shell on the first allocated compute node:
srun --nodes=1 --ntasks=1 --pty bash -i

# Always release the allocation promptly when finished:
exit
```

### How Slurm Launches MPI Tasks

Clusters typically support three MPI launch mechanisms inside Slurm allocations. Check your cluster's supported PMI plugins with `srun --mpi=list`:

| Launch Method | Command Example | When to Use |
| :--- | :--- | :--- |
| **Direct `srun` + PMIx / PMI-2 / PMI-1** | `srun --mpi=pmix ./mpi_app` (or `--mpi=pmi2`) | **Preferred on modern Slurm clusters.** Slurm launches ranks directly via `slurmd`, tracks every rank under `sstat`/`sacct`, enforces cgroup CPU/memory binding, and scales cleanly. |
| **`mpirun` / `mpiexec` inside a Slurm allocation** | `mpirun -np "$SLURM_NTASKS" ./mpi_app` | Useful when your MPI library's launcher is compiled with Slurm integration (`--with-slurm`), or when attaching `mpirun`-driven tools such as GridLock's MPIR/PMIx rank discovery inside a single-node or allocated session. |
| **SSH-based launch** | `mpirun --hostfile hosts.txt ./mpi_app` | Fallback only when Slurm PMI integration is unavailable or when debugging ad-hoc Linux workstations outside Slurm. Avoid bypassing `slurmd` on managed clusters where SSH to compute nodes is restricted. |

### Using GridLock with Slurm & Local Docker Practice

* **Auto-Detect Slurm Batch Directives:** In GridLock, open **Edit -> Preferences -> HPC Integration** (or load a `.slurm` / `.sbatch` script) to parse `#SBATCH` directives (`--nodes`, `--ntasks`, `--cpus-per-task`, `--partition`) into your launch configuration automatically.
* **Diagnosing Parallel Stalls:** When a Slurm MPI or hybrid MPI+OpenMP job hangs or hits `TIMEOUT`, reproduce on a small debug allocation (`salloc -N 1 -n 4 -c 2`) and inspect collective alignment, rank divergence, and thread barriers in GridLock's **MPI Diagnostics**, **MPI Message Queue**, and **OpenMP Inspector** panels.
* **Practice Locally Without a Cluster:** GridLock includes a self-contained, local-only 2-container Slurm + MPI Docker Compose test harness (`slurmctld` controller + `slurmd` compute node with MUNGE and Open MPI) under `tests/scripts/`:
  ```bash
  # Build and run the local Slurm + MPI smoke tests, keeping containers up for interactive practice
  node tests/scripts/run_slurm_docker_tests.mjs --build --keep-up

  # Shell into the local controller container to practice sinfo, sbatch, srun, and squeue
  docker compose -p gridlock-slurm-test -f tests/scripts/docker-compose.slurm.yml exec slurmctld bash

  # Tear down the local cluster when finished
  node tests/scripts/run_slurm_docker_tests.mjs --down-only
  ```

---

## 5. Official Documentation & Guides

### Official SchedMD Documentation

* [Slurm Documentation Index](https://slurm.schedmd.com/documentation.html) - complete index of user guides, man pages, topology/GRES docs, and administration references.
* [Quick Start User Guide](https://slurm.schedmd.com/quickstart.html) - official introduction to `sinfo`, `squeue`, `srun`, `sbatch`, `salloc`, and `scancel`.
* [Quick Start Administrator Guide](https://slurm.schedmd.com/quickstart_admin.html) - daemon architecture (`slurmctld`, `slurmd`, `slurmdbd`), MUNGE setup, and `slurm.conf` fundamentals.
* [srun Manual](https://slurm.schedmd.com/srun.html) - full reference for job step execution, `--mpi`, `--cpu-bind`, `--label`, and `--pty`.
* [MPI Users Guide (PMIx, PMI-2, mpirun)](https://slurm.schedmd.com/mpi_guide.html) - detailed guide to launching Open MPI, MPICH, and MVAPICH2 jobs under Slurm.

### University HPC Guides

* [Yale CRC: Run Jobs with Slurm](https://docs.ycrc.yale.edu/clusters-at-yale/job-scheduling/) - clear, practical university cluster guide covering interactive sessions, batch scripts, memory/CPU sizing, and monitoring.

---

## Video Tutorials & Walkthroughs

* [Slurm Basics (CHPC University of Utah)](https://www.youtube.com/watch?v=49DzPT9HFJM) - accounts, partitions, job queue, `sinfo`, running and inspecting jobs.
* [Slurm Training (UW Hyak / Dr. Kristen Finch)](https://www.youtube.com/watch?v=iYM7xpRhp8I) - interactive jobs, batch jobs, array jobs, and scripting.
* [Short Course: Introduction to SLURM Job Scheduling (Fall 2021) (Texas A&M HPRC)](https://www.youtube.com/watch?v=kvYR5FOMu_Q) - 2h 11m deep dive covering `#SBATCH` directives, single-node/multi-node MPI and GPU jobs, job arrays, environment variables, runtime/post-job monitoring (`squeue`, `scontrol`, `seff`, `sacct`), and debugging failed jobs.
