# Reference Manual and Package Manager Search

When you are paused inside an unfamiliar MPI collective, x86-64 instruction, or POSIX system call, switching to a web browser or a second terminal breaks your concentration. GridLock builds an offline **Reference Manual** (Zeal/Dash `.docset` bundles, built-in MPI/ABI/GDB cards, a built-in **`tldr` command-examples viewer**, and live `man` pages) alongside a multi-backend **Package Manager** search panel directly into the bottom tool rail.

> [!TIP]
> **Standalone Language, Runtime & Assembly Reference Manuals (`docs/reference/`):** Browse the [Reference Index](reference/README.md) and GridLock's companion engineering manuals for [C++ (C++17/20/23)](reference/CPP.md), [C (C11/17/23)](reference/C.md), [Fortran (90-2018)](reference/Fortran.md), [GDB](reference/GDB.md), [MPI](reference/MPI.md), [OpenMP](reference/OpenMP.md), [POSIX Threads (Pthreads)](reference/Pthreads.md), [Slurm](reference/Slurm.md), [x86-64 Assembly](reference/ASM-x86_64.md), and [ARMv8-A (AArch64) Assembly](reference/ASM-ARMv8.md) - also accessible offline inside **`Quick Topic (F1)`** via `ref:cpp`, `ref:c`, `ref:fortran`, `ref:mpi`, `ref:openmp`, `ref:pthreads`, `ref:slurm`, `ref:asm-x86_64`, `ref:asm-armv8`, and `ref:gdb`.

---

## Look Up MPI, x86-64, or C/C++ Symbols Offline

**What you will do:** Open the Reference Manual and look up an MPI routine, Dash/Zeal docset symbol, or instruction without leaving your debug session.

Both the **Docset Viewer** and **Man / `tldr` Viewer** render directly with GridLock's native HTML reader (with no embedded web browser or GPU requirement) and automatically adapt to your active Light or Dark theme.

1. Click the **Docs** icon on the left side of the bottom tool rail (or press `F1` while a symbol is focused, or open **Search Everywhere** with `Double Shift` -> `>` -> `Reference Manual`).
2. Make sure **`DOCSETS`** is selected in the top control strip.
3. Choose a bundle from the docset dropdown (**`All Docsets`**, any installed Zeal/Dash docset, or **`Built-in MPI/ABI`**), or pick a common topic from **`Quick Topic (F1)`** (`MPI_Init`, `MPI_Send`, `MPI_Recv`, `MPI_Barrier`, `MPI_Allreduce`, `MPI_Finalize`, `gdb-mi`, `x86_64-abi`).
4. Type a symbol name into the search box to filter results incrementally, then click a result to read its formatted HTML page on the right.
5. **Reader Navigation, Links, Find & Zoom:**
   - **Internal & relative links:** Clicking `#fragment` anchors scrolls smoothly within the current page; clicking relative docset links resolves against the active document directory and loads the target HTML page with bundled images/assets intact.
   - **External links:** `http://` and `https://` links open in your system web browser (hover any link to preview its URL in the reader status strip).
   - **History, Find & Zoom:** Use **Back** / **Forward** (`Alt+Left` / `Alt+Right`), inline **Find in page** (`Ctrl+F` or **Edit -> Find in View...**, `Enter` / `Prev` / `Next`, `Esc`), and **Zoom** (`A-`, `100%`, `A+`, or `Ctrl++`, `Ctrl+-`, `Ctrl+0`), which visually scales headings, prose, and code blocks while preserving your scroll position.

> [!TIP]
> Right-clicking a symbol in the **Source Editor** or **Disassembly** view and looking up its documentation automatically strips dynamic-linker suffixes like `@plt` and `@got` before opening the matching manual card.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/reference_manual_docsets-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/reference_manual_docsets-light.png">
  <img alt="Reference Manual Docsets Tab showing MPI_Send documentation" src="screenshots/reference_manual_docsets-dark.png">
</picture>

---

## Connect Offline Zeal or Dash Docsets

GridLock ships with built-in offline reference cards for MPI-3.1, x86-64 instructions/ABI, and GDB/MI out of the box. To add full C, C++, Fortran, or POSIX Zeal `.docset` bundles:

1. Open **Edit -> Preferences -> Docsets**.
2. Click **`Auto-Detect Zeal Docsets`** to scan standard Zeal directories (`~/.local/share/Zeal/Zeal/docsets`, `~/.config/Zeal/Zeal.conf`, Flatpak `org.zealdocs.Zeal`, and `/usr/share/zeal/docsets`), or click **`Browse...`** to pick a custom folder containing `*.docset` bundles.
3. Optionally click **`Auto-Detect Needs`** to scan your workspace `#include` headers (such as `<mpi.h>` and C++ STL headers) for recommended docsets.
4. Click **`Apply`** or **`OK`**. Discovered SQLite docsets (`docSet.dsidx`) immediately appear in the Reference Manual dropdown.

---

## Read `tldr` Command Examples and Live System `man` Pages

**What you will do:** Look up concise `tldr` command examples or full Linux, POSIX, glibc, MPI, and OpenMP `man` pages inside the same themed reader.

### Choosing `man` vs. `tldr` in Preferences

Open **Edit -> Preferences -> Docsets** to configure your default command-manual source (`docs.manual_provider` in `config.toml`):

* **`man`** *(default)*: Queries system `man` pages directly.
* **`tldr` (fallback to `man`)**: Shows concise `tldr` command examples first and automatically falls back to the full system `man` page (with an inline banner) when a command has no `tldr` entry.
* **`tldr` only**: Shows `tldr` examples exclusively and displays a clear not-found card (with a link to open the full `man` page on demand) when no local page exists.

You can also optionally point GridLock to a custom `tldr` executable (`docs.tldr_executable`, blank = auto-detect on `PATH`) or a local `tldr` pages cache folder (`docs.tldr_cache_dir`, blank = auto-detect standard local caches). GridLock reads local caches offline first and never fetches pages from the network automatically.

### Using the `MAN / TLDR` Tab

1. In the **Reference Manual** header bar, click **`MAN PAGES`** and switch between the inline **`man`** and **`tldr`** buttons at any time.
2. **In `tldr` mode:** Type a command (including multi-word subcommands such as `git rebase` or `mpirun`), optionally pick a platform (`auto`, `linux`, `common`, `osx`, etc.), and press **Enter**. Click **`[Copy]`** beside any example to copy the command with placeholder braces cleaned up, or click **`Open full man page ->`** in the header to switch straight to the full manual page.
3. **In `man` mode:** Optionally pick a manual section (**`All Sections`**, `1` Commands, `2` Syscalls, `3` Library, `3p` POSIX, `5` Formats, `7` Overview, `8` Admin), or type section syntax directly (for example, `printf(3)`, `pthread_create(3p)`, `2 open`, or `MPI_Init`) and press **Enter**. GridLock formats `man` output as themed HTML (falling back cleanly to plain text if `man -Thtml` is unavailable) and turns `name(section)` cross-references into clickable links.
4. Both modes share **Back** / **Forward** (`Alt+Left` / `Alt+Right`), inline **`Ctrl+F`** find-in-page, and **`A-` / `100%` / `A+`** (`Ctrl+-` / `Ctrl+0` / `Ctrl++`) visual zoom scaling. If a host `man` page is missing, GridLock falls back to its built-in offline reference card when available.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/reference_manual_manpage-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/reference_manual_manpage-light.png">
  <img alt="Reference Manual Man Pages Tab rendering pthread_create" src="screenshots/reference_manual_manpage-dark.png">
</picture>

---

## Search Local and Repository HPC Packages

**What you will do:** Check whether MPI toolchains, debuggers, or scientific libraries (`openmpi`, `mpich`, `gdb`, `hypre`, `fftw`, `cmake`) are installed on your workstation or available from Spack and system repositories.

1. Click the **Docs** icon (last vertical tab) on the bottom tool rail (`Alt+7`) and select the **`Package Manager`** tab.
2. Leave the **Backend** selector on **`Auto (<detected>)`** or explicitly pick `spack`, `dnf`, `pacman`, `apt`, `zypper`, or `rpm`.
3. Choose a **Status Filter**:
   * **`All Packages`** merges installed packages with repository results.
   * **`Installed Only`** filters strictly against your local host inventory (instant and offline).
   * **`Available Only`** shows uninstalled packages available from configured repositories.
4. Type a query (such as `mpi` or `fftw`) and click **`Search`** (or press **Enter**) to run the local + asynchronous repository search without mid-keystroke queries.
5. Switch output layouts anytime using **`Table`** (structured columns), **`List`** (compact scannable rows), or **`Raw`** (full backend CLI transcript). Click **`Refresh`** after installing new packages or Spack specs to re-index the local cache.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/hpc_package_manager_search-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/hpc_package_manager_search-light.png">
  <img alt="HPC Package Manager Search in Table View" src="screenshots/hpc_package_manager_search-dark.png">
</picture>

---

## Reference

### Built-In Offline Manual Coverage

* **Bundled Language, Runtime & Assembly Guides (`docs/reference/`):** Full offline Markdown manuals (`ref:cpp`, `ref:c`, `ref:fortran`, `ref:gdb`, `ref:mpi`, `ref:openmp`, `ref:pthreads`, `ref:slurm`, `ref:asm-x86_64`, `ref:asm-armv8`) rendered inside the themed Docset reader.
* **MPI-3.1 Routines:** `MPI_Init`, `MPI_Send`, `MPI_Recv`, `MPI_Isend`, `MPI_Irecv`, `MPI_Wait`, `MPI_Waitall`, `MPI_Barrier`, `MPI_Bcast`, `MPI_Reduce`, `MPI_Allreduce`, `MPI_Gather`, `MPI_Scatter`, `MPI_Comm_rank`, `MPI_Comm_size`, `MPI_Finalize`.
* **x86-64 Instructions & ABI:** Common instructions (`mov`, `add`, `sub`, `xor`, `test`, `cmp`, `lea`, `call`, `ret`, `syscall`) and System V AMD64 calling-convention register roles (`x86_64-abi`).
* **GDB / GDB/MI:** Core command and MI quick reference (`gdb-mi`).

### Supported Package Manager Backends

| Backend | Underlying Command | Scope |
| :--- | :--- | :--- |
| **`Auto (<detected>)`** | First detected host manager | Automatically selects the host's primary HPC or distro manager. |
| **`spack`** | `spack list -d <query>` | Spack HPC recipes and locally installed Spack specs. |
| **`dnf`** | `dnf --quiet search <query>` | Fedora / RHEL / Rocky Linux repositories and RPM database. |
| **`pacman`** | `pacman -Ss <query>` | Arch Linux / Manjaro repositories and local pacman database. |
| **`apt`** | `apt-cache search <query>` | Debian / Ubuntu APT caches and `dpkg-query` local packages. |
| **`zypper`** | `zypper --non-interactive se -s <query>` | openSUSE / SLES repositories. |
| **`rpm`** | Local `rpm` database | Offline query of locally installed RPM packages. |
| **EasyBuild (`eb`)** | `eb` (auto-detected) | Detected automatically on HPC clusters providing EasyBuild modules. |
