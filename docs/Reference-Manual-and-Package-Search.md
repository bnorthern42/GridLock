# Reference Manual & HPC Package Manager Search

GridLock integrates an offline **Reference Manual** (`ReferenceManualWidget`, combining `DocsetViewerWidget` and `ManPageViewerWidget`) and a multi-backend **HPC Package Manager Search** console (`HpcConsoleWidget` / `SpackManager`) directly into the bottom workstation rail so you can look up MPI-3.1, x86-64 ABI, GDB/MI, Zeal `.docset`, and system `man` documentation or query HPC/Linux software repositories without leaving your debugging session.

---

## 1. Reference Manual (`Docset` & `Man` Page Viewer)

### Opening & Navigating the Reference Manual

* **Bottom Tool Rail (`Docs` group):** Click the **Docs** icon on the left side of the bottom tool rail (or press `F1` / use **Search Everywhere** `Double Shift` -> `>` Command Palette -> `Reference Manual`) to open the **Reference Manual** tab.
* **Single-Row Control Strip:** A compact 26 px header bar consolidates:
  * **`DOCSETS`** and **`MAN PAGES`** mode toggle buttons (your last visited mode is persisted under `ui/reference_manual_tab`).
  * **Docset Selector (`All Docsets`, discovered Zeal `.docset` bundles, and `Built-in MPI/ABI`)** when in **DOCSETS** mode.
  * **Quick Topic (`F1`)** dropdown for immediate jumps to core manual cards (`MPI_Init`, `MPI_Send`, `MPI_Recv`, `MPI_Barrier`, `MPI_Allreduce`, `MPI_Finalize`, `gdb-mi`, and `x86_64-abi`).
  * **Live Search Input:** Incremental symbol search in **DOCSETS** mode (`Search Zeal / MPI / C / C++ symbols...`), or `man` query bar in **MAN PAGES** mode (`Search Man Pages (e.g., MPI_Init, printf)...`).

![Reference Manual Docsets Tab showing MPI_Send documentation](screenshots/reference_manual_docsets.png)

### Supported Documentation Sources (`DocsetViewerWidget`)

1. **Zeal / Dash `.docset` SQLite Bundles (`docSet.dsidx`):**
   * `DocsetManager` queries standard Dash/Zeal `searchIndex` SQLite databases (when built with Qt6 SQLite support) and renders bundled HTML pages directly in the themed `QTextBrowser` reader.
2. **Built-In Offline Reference Cards (`Built-in MPI/ABI`):**
   * Always available even with zero external docsets installed:
     * **MPI-3.1 C/Fortran API:** `MPI_Init`, `MPI_Send`, `MPI_Recv`, `MPI_Isend`, `MPI_Irecv`, `MPI_Wait`, `MPI_Waitall`, `MPI_Barrier`, `MPI_Bcast`, `MPI_Reduce`, `MPI_Allreduce`, `MPI_Gather`, `MPI_Scatter`, `MPI_Comm_rank`, `MPI_Comm_size`, `MPI_Finalize`, and related collective/point-to-point routines.
     * **x86-64 Instruction & ABI Reference Cards:** Common instructions (`mov`, `add`, `sub`, `xor`, `test`, `cmp`, `lea`, `call`, `ret`, `syscall`, etc.) and System V AMD64 calling-convention register roles (`x86_64-abi`).
     * **GDB / GDB/MI Command Reference (`gdb-mi`):** Quick reference cards for GDB/MI and interactive debugging commands.
3. **Automatic Symbol Normalization:**
   * Invoking symbol lookup from the **Source Editor** or **Disassembly View** context menus automatically strips dynamic-linker suffixes (`@plt`, `@got`) via `DocsetManager::normalizeSymbolName()` and opens the matching manual card.

### Configuring `.docset` Paths & Auto-Detection

Open **Edit -> Preferences -> Docsets** (`DocsetSettingsPage` in `TerminalDocsetsPages.cpp`) to manage offline docsets:

* **Docset Directory:** Browse to any folder containing `*.docset` bundles (defaults to `~/.local/share/Zeal/Zeal/docsets`).
* **Auto-Detect Zeal Docsets:** Scans standard Zeal locations (`~/.local/share/Zeal/Zeal/docsets`, `~/.config/Zeal/Zeal.conf`, Flatpak `org.zealdocs.Zeal`, and `/usr/share/zeal/docsets`) and previews discovered bundles before committing on **Apply** / **OK**.
* **Auto-Detect Needs:** Scans `#include` directives in the active workspace (such as `<mpi.h>` and C++ STL headers) and recommends relevant HPC/C++ docsets.

### Live System `man` Page Viewer (`ManPageViewerWidget`)

Switch to the **`MAN PAGES`** toggle in the Reference Manual header bar to query Linux, POSIX, glibc, and MPI system manual pages directly inside GridLock:

* Enter any symbol or section query (for example, `pthread_create`, `MPI_Init`, `printf`, or `3 malloc`) and press **Enter**.
* `ManPageViewerWidget` spawns `man -Thtml <query>` asynchronously via `QProcess` and injects theme-aware CSS matching the active dark or light `ThemeManager` palette.
* If a requested system `man` page is not installed on the host, GridLock automatically falls back to its built-in offline manual card when available.

![Reference Manual Man Pages Tab rendering pthread_create](screenshots/reference_manual_manpage.png)

---

## 2. HPC Console & Package Manager Search (`HpcConsoleWidget`)

### Opening & Switching View Modes

* **Bottom Tool Rail (`MPI` group, `Alt+5`):** Select the **Package Manager** tab (`HpcConsoleWidget`, extending `SpackManager`) alongside **MPI Diagnostics**.
* **Three Output Modes:**
  * **`Table` (`⊞ Table`):** Structured multi-column catalog displaying package name, installation status badge, version, backend, and summary.
  * **`List` (`☰ List`):** Compact scannable list layout suited for rapid filtering.
  * **`Raw` (`>_ Raw`):** Monospaced console transcript showing exact backend command output and Spack/SLURM console logs.

![HPC Package Manager Search in Table View](screenshots/hpc_package_manager_search.png)

### Supported Package Manager Backends & Status Filtering

`HpcConsoleWidget` automatically probes host `PATH` executables (`detectAvailablePackageManagers()`) and populates the backend selector (`packageBackendCombo`):

| Backend Option | Underlying Host CLI | Search / Query Behavior |
| :--- | :--- | :--- |
| **`Auto (<detected>)`** | First detected host manager | Uses the primary detected HPC or Linux distro package manager automatically. |
| **`spack`** | `spack list -d <query>` | Searches Spack HPC recipes and locally installed Spack specs. |
| **`dnf`** | `dnf --quiet search <query>` | Searches Fedora / RHEL / Rocky Linux repositories and RPM database. |
| **`pacman`** | `pacman -Ss <query>` | Searches Arch Linux / Manjaro repositories and local pacman database. |
| **`apt`** | `apt-cache search <query>` | Searches Debian / Ubuntu APT caches and `dpkg-query` local packages. |
| **`zypper`** | `zypper --non-interactive se -s <query>` | Searches openSUSE / SLES repositories. |
| **`rpm`** | Local `rpm` database | Queries locally installed RPM packages when no repository frontend is active. |
| **EasyBuild (`eb`)** | `eb` (auto-detected) | Detected automatically on HPC clusters providing EasyBuild modules. |

Use the **Status Filter** dropdown (`packageStatusFilterCombo`) to narrow results immediately:

* **`All Packages`:** Merges locally installed packages with remote repository matches.
* **`Installed Only`:** Filters strictly to packages present on the local host (fast, offline-friendly).
* **`Available Only`:** Shows uninstalled packages available from the configured repositories.

### Two-Stage Local + Repository Search & Cache Refresh

1. **Instant Local Filter:** Typing a query (for example, `openmpi`, `mpich`, `gdb`, `hypre`, `fftw`, or `cmake`) filters the cached local package inventory immediately without blocking the UI thread.
2. **Asynchronous Repository Search:** Pressing **Enter** (or querying an uncached term) runs the active backend's repository search asynchronously and merges status badges (`Installed` vs. `Available`) into the active Table, List, or Raw view.
3. **Refreshing & Clearing:** Click **`⟳ Refresh`** to re-index the local package cache after installing new MPI toolchains or Spack specs, or **`Clear`** to reset the search filter and console output.
4. **Spack & SLURM Workflow Integration:** Pair **Package Manager** (`HpcConsoleWidget`) with **Edit -> Preferences -> HPC Integration** (`#SBATCH` auto-detection and `module load` directives) to verify that required MPI, OpenMP, and debugger packages are available on your workstation or login node before launching multi-rank jobs.
