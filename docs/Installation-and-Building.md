# Installation and Building

GridLock is a native Linux IDE and parallel debugger built in **pure C++23 and Qt 6 Widgets** (zero QML, no GPU rendering or `QRhiWidget`, and no `QtWebEngine`). It runs on **`x86_64`** and native **`aarch64` (ARM64)** Linux under Wayland, X11/XWayland, and `offscreen` headless modes.

---

## 1. Prebuilt Releases (AppImage & Debian `.deb`)

Download standalone **`v0.18.0`** Linux packages from [GitHub Releases](https://github.com/bnorthern42/GridLock/releases):

| Artifact | Architecture | Contents |
| :--- | :--- | :--- |
| `GridLock-0.18.0-x86_64.AppImage` / `GridLock-0.18.0-aarch64.AppImage` | `x86_64`, `aarch64` | **Lite Edition:** `gridlock`, Qt 6 Wayland/XCB/offscreen plugins, `libqtadvancedcss`, `qtermwidget6` assets, SQLite3 docset driver, desktop/AppStream metadata. |
| `GridLock-0.18.0-Tutorials-x86_64.AppImage` / `GridLock-0.18.0-Tutorials-aarch64.AppImage` | `x86_64`, `aarch64` | **Tutorials Edition:** Lite Edition plus pre-compiled native debug binaries under `usr/share/gridlock/tutorial/` (`x86_64_asm_demo` on `x86_64`, `armv8_asm_demo` on `aarch64`). |
| `gridlock_0.18.0_amd64.deb` / `gridlock_0.18.0_arm64.deb` | `amd64`, `arm64` | **Debian / Ubuntu `.deb`:** Installs `gridlock`, `libgridlock_pmpi.so`, `libgridlock_lua.so`, desktop/AppStream metadata, icons, and tutorial sources. |

### Run an AppImage

```bash
chmod +x GridLock-0.18.0-Tutorials-x86_64.AppImage
./GridLock-0.18.0-Tutorials-x86_64.AppImage

# Without libfuse2 (containers or minimal hosts):
./GridLock-0.18.0-x86_64.AppImage --appimage-extract-and-run
```

### Install a Debian / Ubuntu `.deb`

```bash
sudo apt install ./gridlock_0.18.0_amd64.deb
# ARM64 hosts:
sudo apt install ./gridlock_0.18.0_arm64.deb
```

> [!NOTE]
> **Platform Selection:** When both `WAYLAND_DISPLAY` and `DISPLAY` are set and `QT_QPA_PLATFORM` is unset, `AppRun` exports `QT_QPA_PLATFORM="wayland;xcb"`. Set `QT_QPA_PLATFORM=xcb` to force X11/XWayland.

---

## 2. Canonical Bazel Source Build & Test (Primary Build, CI & Dev Runner)

Bazel (`MODULE.bazel`, `BUILD.bazel`, `qt_moc.bzl`, `.bazelrc`) is GridLock's **canonical** build system for source builds, CI verification, and incremental development (`gridlock`, `libgridlock_pmpi.so`, `libgridlock_pthread.so`, `libgridlock_lua.so`, static `qtadvancedcss`, and 49 headless test targets). **CMake + Ninja** (`CMakeLists.txt`) and **Meson + Ninja** (`meson.build`) remain fully supported alternatives. Run all configure, compile, and test steps as your normal user (never run `sudo` on configure or compile steps).

```bash
git clone --recurse-submodules https://github.com/bnorthern42/GridLock.git
cd GridLock

# 1. Build all targets with Bazel (canonical):
bazel build //...

# 2. Launch directly from bazel-bin:
./bazel-bin/gridlock

# 3. Run all headless offscreen test suites:
QT_QPA_PLATFORM=offscreen bazel test //... --test_output=errors

# 4. Fail-fast bounded-memory CI profile:
bazel build --config=ci //...
QT_QPA_PLATFORM=offscreen bazel test --config=ci //... --test_output=errors
```

### Install Profiles & Build Flags

| Profile | `./scripts/install.sh` Preset | Included / Excluded Components | Build Flags |
| :--- | :--- | :--- | :--- |
| **Workstation Full** | `--preset workstation` | Full desktop IDE, MPI/OpenMP/Caliper debugger, Git workbench, refactoring suite, SQL docsets, SVG export, optional `qtermwidget6` and Lua. | Bazel: `bazel build //...` (default `HOST_COPTS`: `GRIDLOCK_HAS_QT_SVG=1`, `GRIDLOCK_HAS_QT_SQL=1`, `HAVE_QTERMWIDGET6=0`, `GRIDLOCK_HAS_LUA=0`)<br>CMake: `-DBUILD_TESTING=ON`<br>Meson: `-Dplugin_playground=false` |
| **HPC Cluster** | `--preset hpc` | Full MPI/OpenMP/Slurm/Remote Target debugging stack built via Spack (`scripts/spack_env.sh`) with optional desktop libraries auto-detected (`auto`) and cleanly degradable when absent on minimal compute/login nodes. | `./scripts/install.sh --yes --preset hpc --build-system bazel --prefix ~/.local`<br>Minimal cluster node flags (Meson): `-Dqtermwidget=disabled -Dsql=disabled -Dsvg=disabled -Dcapstone=disabled -Dlibdw=disabled -Dlua=disabled -Dtreesitter=disabled -Dplugin_playground=false` |
| **Light (Headless / Minimal)** | `--preset lite` (`--mode lite`) | Minimal pure-Qt6 Widgets footprint: disables `qtermwidget6`, offline `Qt6::Sql` docsets, `Qt6::Svg` export, `Lua` scripting bridge, and `Plugin Playground`. | `./scripts/install.sh --yes --preset lite --prefix ~/.local`<br>Meson: `-Dqtermwidget=disabled -Dsql=disabled -Dsvg=disabled -Dlua=disabled -Dplugin_playground=false`<br>CMake: `-DGRIDLOCK_ENABLE_QTERMWIDGET=OFF -DGRIDLOCK_ENABLE_LUA=OFF -DGRIDLOCK_PLUGIN_PLAYGROUND=OFF` |

### Cluster Install UI Overview

The **HPC Cluster** build (`--preset hpc`) auto-detects optional desktop libraries (`auto` in `scripts/install.sh`) and runs cleanly even on minimal cluster nodes where `qtermwidget6`, `Qt6::Sql`, `Qt6::Svg`, `Capstone`, `libdw`, `Lua`, and `Tree-sitter` are all disabled. The capture below is from a minimal cluster binary built with every optional library disabled (`-Dqtermwidget=disabled -Dsql=disabled -Dsvg=disabled -Dcapstone=disabled -Dlibdw=disabled -Dlua=disabled -Dtreesitter=disabled -Dplugin_playground=false`).

![GridLock HPC Cluster minimal install UI overview running with 8 MPI ranks and optional dependencies disabled](screenshots/cluster-install-ui-dark.png)

### Light Install UI Overview

The **Light** build (`--preset lite`, `-Dqtermwidget=disabled -Dsql=disabled -Dsvg=disabled -Dlua=disabled -Dplugin_playground=false`) trims optional desktop and scripting dependencies for constrained hosts, containers, and minimal workstations. Feature-gated entries (such as Lua `init.lua` triggers) are cleanly disabled with explanatory tooltips rather than exposing broken or empty panels.

![GridLock Light minimal install UI overview showing clean chrome and feature-gated controls](screenshots/light-install-ui-dark.png)

> [!TIP]
> On 6 GB `aarch64` single-board computers (such as Orange Pi 4 Pro or Raspberry Pi 5), pass `--jobs=2` to Bazel (or `-j 2` to `cmake --build` / `meson compile`) to stay within physical RAM.

---

## 3. Supported Alternatives: CMake + Ninja & Meson + Ninja

### CMake + Ninja

```bash
# 1. Build the bundled Qt-Advanced-Stylesheets submodule once (if not installed system-wide):
cmake -S external/Qt-Advanced-Stylesheets \
      -B external/Qt-Advanced-Stylesheets/build \
      -G Ninja -DQT_VERSION_MAJOR=6 -DCMAKE_BUILD_TYPE=Release
ninja -C external/Qt-Advanced-Stylesheets/build

# 2. Configure and compile GridLock with CMake + Ninja (as normal user):
cmake -S . -B build-cmake -G Ninja -DBUILD_TESTING=ON
cmake --build build-cmake -j

# 3. Launch and run headless CTest suites:
./build-cmake/gridlock
QT_QPA_PLATFORM=offscreen ctest --test-dir build-cmake --output-on-failure
```

### Meson + Ninja

```bash
meson setup builddir
meson compile -C builddir
QT_QPA_PLATFORM=offscreen meson test -C builddir --print-errorlogs
```

---

## Reference Sections

<details>
<summary><strong>System Dependencies by Distro (Arch, Ubuntu/Debian, Fedora/RHEL)</strong></summary>

GridLock requires a C++23 compiler (`GCC 13+`, `Clang 17+`, or Intel oneAPI `icpx 2024+`), `Meson >= 1.3.0`, `Ninja`, `CMake` (for building `Qt-Advanced-Stylesheets`), **Qt 6 Widgets** (`Core`, `Gui`, `Widgets`, `Network`, `Concurrent`, optional `Svg`, optional `Sql`, and `Test` for unit tests; zero QML or GPU rendering required by GridLock), `tomlplusplus` (auto-fetched via `external/tomlplusplus.wrap` if absent), and an MPI implementation (`OpenMPI` or `MPICH`). `qtermwidget6` is optional (`-Dqtermwidget=auto`).

### Arch Linux (`pacman`)

```bash
sudo pacman -S --needed \
  base-devel gcc clang meson ninja cmake pkgconf git \
  qt6-base qt6-svg qt6-tools qt6-wayland \
  qtermwidget tomlplusplus sqlite luajit \
  openmpi gdb lldb binutils elfutils man-db zeal patchelf xcb-util-cursor
```

### Ubuntu 24.04+ / Debian Bookworm & Trixie (`x86_64` & `aarch64` `apt`)

```bash
sudo apt update
sudo apt install -y \
  build-essential g++ gfortran clang clangd cmake meson ninja-build pkg-config git \
  qt6-base-dev qt6-base-dev-tools qt6-svg-dev qt6-tools-dev qt6-tools-dev-tools \
  qt6-wayland qt6-wayland-dev libqt6sql6-sqlite libqtermwidget6-dev \
  libsqlite3-dev libluajit-5.1-dev openmpi-bin libopenmpi-dev \
  gdb gdb-multiarch lldb llvm binutils elfutils \
  libcapstone-dev libdw-dev libelf-dev libhwloc-dev \
  libxcb-cursor0 libxcb-cursor-dev dpkg-dev fakeroot patchelf libfuse2 zsync xvfb man-db
```

> [!NOTE]
> On **Debian Bookworm (`aarch64`)**, `qt6-svg-dev` may be named `libqt6svg6-dev`, and Meson `>= 1.3.0` can be installed in a Python virtualenv if the distro package is older. If `libqtermwidget6-dev` is unavailable, GridLock automatically falls back to its built-in Qt 6 terminal widget.

### Fedora 40+ / Ultramarine / RHEL (`dnf`)

```bash
sudo dnf install -y \
  gcc-c++ clang clang-tools-extra cmake meson ninja-build pkgconf-pkg-config git \
  qt6-qtbase-devel qt6-qtsvg-devel qt6-qttools-devel qt6-qtwayland-devel \
  qtermwidget-qt6-devel tomlplusplus-devel sqlite-devel luajit-devel elfutils-devel \
  openmpi openmpi-devel gdb lldb binutils elfutils man-db zeal patchelf xcb-util-cursor
```

On Fedora, add OpenMPI binaries to `PATH` if they live under `/usr/lib64/openmpi/bin`:

```bash
export PATH="/usr/lib64/openmpi/bin:${PATH}"
```

</details>

<details>
<summary><strong>Interactive TUI Installer, CLI Automation &amp; Nix Flake</strong></summary>

### Source Installer (`scripts/install.sh` & `scripts/update.sh`)

`scripts/install.sh` provides an interactive TUI wizard (`gum` / `whiptail` / pure-Bash ANSI fallback) and non-interactive flags. It installs under `$HOME/.local` without root and only invokes `sudo` when installing distro packages or writing to a system prefix.

```bash
# Interactive TUI wizard:
./scripts/install.sh --interactive

# Non-interactive installs (Bazel is canonical default when --build-system is omitted or auto):
./scripts/install.sh --yes --preset workstation --build-system bazel --prefix ~/.local
./scripts/install.sh --yes --preset hpc --spack --without-terminal --prefix /opt/gridlock
./scripts/install.sh --yes --preset lite --build-system cmake --without-playground --prefix ~/.local

# Dry-run preview without modifying the filesystem:
./scripts/install.sh --interactive --dry-run --no-deps

# Toolchain diagnostics, replay saved upgrade, or uninstall:
./scripts/install.sh --doctor
./scripts/install.sh --upgrade
./scripts/install.sh --uninstall --prefix ~/.local

# Incremental git pull + rebuild + install:
./scripts/update.sh --test
```

![GridLock interactive installer step 1 profile selection](screenshots/installer-step1-profile.png)

<details>
<summary><strong>Full <code>./scripts/install.sh</code> Interactive Menu Walkthrough</strong></summary>

**Step 1/4: Select Install Profile / Preset (`Workstation Full`, `HPC Cluster`, `Headless / Minimal`)**

![GridLock installer step 1 profile selection](screenshots/installer-step1-profile.png)

**Step 2/4: Select Build System (`bazel` canonical, `cmake` supported, `meson` supported)**

![GridLock installer step 2 build system selection with Bazel canonical](screenshots/installer-step2-build-system.png)

**Step 3/4: Optional Feature Toggles (`Plugin Playground`, `qtermwidget`, `SQL`, `SVG`)**

![GridLock installer step 3 optional feature toggles](screenshots/installer-step3-features.png)

**Step 4/4: Select C++23 Compiler Toolchain (`auto`, `g++`, `clang++`, `mpicxx`)**

![GridLock installer step 4 compiler toolchain selection](screenshots/installer-step4-compiler.png)

**Installation Prefix (`~/.local` rootless, `/usr/local`, or custom path)**

![GridLock installer step 5 installation prefix selection](screenshots/installer-step5-prefix.png)

**Parallel Build Jobs (`nproc`)**

![GridLock installer step 6 parallel build jobs input](screenshots/installer-step6-jobs.png)

**Configuration Confirmation (`Proceed with installation?`)**

![GridLock installer step 7 proceed confirmation dialog](screenshots/installer-step7-confirm.png)

**Dry-Run Execution & Saved Config Summary (`install-config.env`)**

![GridLock installer step 8 dry-run completion summary](screenshots/installer-step8-summary.png)

</details>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/installer-doctor-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/installer-doctor-light.png">
  <img alt="GridLock Environment Doctor output" src="screenshots/installer-doctor-dark.png">
</picture>

### Nix Flake (`x86_64-linux` & `aarch64-linux`)

```bash
# Run directly (full or minimal lite edition):
nix run github:bnorthern42/GridLock
nix run github:bnorthern42/GridLock#lite

# Imperative profile install:
nix profile install github:bnorthern42/GridLock

# Contributor development shell:
nix develop
```

</details>

<details>
<summary><strong>Bazel Targets &amp; Configuration Details</strong></summary>

Root `MODULE.bazel`, `BUILD.bazel`, `qt_moc.bzl`, and `.bazelrc` define GridLock's canonical Bzlmod build graph (`gridlock`, `libgridlock_pmpi.so`, `libgridlock_pthread.so`, `libgridlock_lua.so`, static `qtadvancedcss`, and 49 headless test targets). `.bazelrc` configures standard Fedora/Arch and Debian/Ubuntu Qt 6, LuaJIT, and OpenMPI search paths plus `QT_QPA_PLATFORM=offscreen` automatically:

```bash
bazel build //...
QT_QPA_PLATFORM=offscreen bazel test //... --test_output=errors

# Fail-fast bounded-memory CI profile:
bazel build --config=ci //...
QT_QPA_PLATFORM=offscreen bazel test --config=ci //... --test_output=errors
```

</details>

<details>
<summary><strong>CMake Options &amp; Meson Build (Supported)</strong></summary>

### CMake Cache Toggles (`CMakeLists.txt`)

Optional CMake cache toggles mirror `meson_options.txt`: `-DBUILD_TESTING=ON|OFF` (or `-DGRIDLOCK_BUILD_TESTS=ON|OFF`), `-DGRIDLOCK_ENABLE_LUA=AUTO|ON|OFF`, `-DGRIDLOCK_ENABLE_QTERMWIDGET=AUTO|ON|OFF`, `-DGRIDLOCK_ENABLE_CAPSTONE=AUTO|ON|OFF`, `-DGRIDLOCK_ENABLE_ELFUTILS=AUTO|ON|OFF`, `-DGRIDLOCK_ENABLE_TREESITTER=AUTO|ON|OFF`, and `-DGRIDLOCK_PLUGIN_PLAYGROUND=ON|OFF`.

```bash
# Run a single targeted CTest suite:
QT_QPA_PLATFORM=offscreen ctest --test-dir build-cmake -R test_editor_core --output-on-failure
```

### Meson + Ninja Build (Supported)

Meson (`meson.build`) remains fully supported for source builds and `.deb`/AppImage release packaging:

```bash
meson setup builddir
meson compile -C builddir
QT_QPA_PLATFORM=offscreen meson test -C builddir --print-errorlogs
```

</details>

<details>
<summary><strong>Optional Integrations (LLNL Caliper, MPI/OpenMP, clangd, Meson Options)</strong></summary>

* **LLNL Caliper (Optional Runtime Only):** `libcaliper` is **not** a build dependency in Meson, CMake, or Bazel. At runtime, GridLock injects `CALI_CONFIG` / `CALI_USE_OMPT` / optional `LD_PRELOAD` presets from **Execution Control Center -> PROFILING -> Caliper Profiler** and parses `.cali` files asynchronously via `cali-query` when present on `PATH`. See [LLNL Caliper Integration](Caliper-Integration).
* **Debuggers, MPI & OpenMP:** Uses `gdb` (`10+`, default), `lldb-dap`, `mpirun`/`mpiexec`, `mpicxx`/`mpicc`/`mpifort`, and optional `libompd.so` (with automatic GCC `libgomp` fallback).
* **LSP & Formatting:** Uses `clangd` / `clang-format` for C/C++ and `fortls` / `fprettify` for Fortran when installed on `PATH`.

### Meson Build Options (`meson_options.txt`)

| Option | Type / Default | Purpose |
| :--- | :--- | :--- |
| `-Dqtermwidget` | `feature` (`auto`) | External `qtermwidget6` embedded terminal (falls back to built-in Qt 6 terminal when absent). |
| `-Dsvg` | `feature` (`auto`) | Optional `Qt6::Svg` vector export support. |
| `-Dsql` | `feature` (`auto`) | Optional `Qt6::Sql` support for offline Dash/Zeal docset indexing. |
| `-Dcapstone` | `feature` (`auto`) | Optional Capstone multi-architecture disassembly decoder (`x86_64`, `aarch64`). |
| `-Dlibdw` | `feature` (`auto`) | Optional `elfutils` `libdw` in-process DWARF 4/5 reader. |
| `-Dtreesitter` | `feature` (`auto`) | Incremental Tree-sitter AST parsing, folding, symbol outline, and sticky scope headers. |
| `-Dlua` | `feature` (`auto`) | Optional LuaJIT / Lua 5.4 scripting host plugin (`libgridlock_lua.so`). |
| `-Dplugin_playground` | `boolean` (`false`) | Opt-in live Plugin Playground sidebar tab for Lua and C99 prototyping. |

</details>

<details>
<summary><strong>System-Wide Install, Tutorial Files &amp; Packaging Scripts</strong></summary>

### User-Prefix or System-Wide Install

Configure and compile as your normal user first; use `sudo` **only** for `meson install` when targeting a system prefix such as `/usr/local`:

```bash
# User-local install (no sudo required):
meson setup builddir --prefix="$HOME/.local" --buildtype=release
meson compile -C builddir
meson install -C builddir

# System-wide install (sudo on install step only):
meson setup builddir --prefix=/usr/local --buildtype=release
meson compile -C builddir
sudo meson install -C builddir
```

`meson install` installs:
* `<prefix>/bin/gridlock`
* `<prefix>/share/applications/gridlock.desktop`
* `<prefix>/share/metainfo/gridlock.metainfo.xml` (AppStream metadata)
* `<prefix>/share/icons/hicolor/<size>x<size>/apps/gridlock.png`
* `<prefix>/share/gridlock/tutorial/` (bundled C, C++, Fortran, and Assembly tutorial sources)

### Building Local AppImages and `.deb` Packages

```bash
# Build both Lite and Tutorials AppImages:
bash scripts/build_appimage.sh --output-dir dist

# Build Debian / Ubuntu .deb package (+ .sha256):
meson setup builddir --prefix=/usr --buildtype=release -Dlua=auto -Dplugin_playground=false
meson compile -C builddir
./scripts/build_deb.sh --build-dir builddir --out-dir dist

# Native ARM64 (6 GB SBCs):
meson compile -C builddir -j 2
./scripts/build_deb.sh --build-dir builddir --out-dir dist
BUILD_JOBS=2 ./scripts/build_appimage.sh --output-dir dist
```

### Verified Hardware Testbenches & RISC-V Policy

* **`x86_64` Workstation (Brad Northern / `@bnorthern42`):** AMD Ryzen 9 5900XT CPU and AMD Radeon RX 7700 XT GPU.
* **`aarch64` Single-Board Computer (Brad Northern / `@bnorthern42`):** Orange Pi 4 Pro / [Orange Pi 4 LTS](http://www.orangepi.org/html/hardWare/computerAndMicrocontrollers/details/orange-pi-4-LTS.html) (6 GB RAM, Debian Bookworm `aarch64`, Linux `5.15.147-sun60iw2`) verified for native runtime parity, AArch64 register/NEON decoding, Capstone CFG, `tutorial/armv8_asm_demo.s`, `arm64` `.deb`, and `aarch64` AppImages.
* **RISC-V (`riscv64`):** Not currently on the official release roadmap; open an issue specifying the desired artifact type if you need `riscv64` support.

![GridLock running natively on Orange Pi 4 Pro (aarch64) showing side-by-side C stencil source, compiled ARMv8-A disassembly, and AArch64 registers at 2x HiDPI](screenshots/arm64-armv8-disassembly.png)

### Compiling Tutorial Targets Manually

GridLock compiles selected `tutorial/*` sources automatically on **`Run`** or **`Build`** (`Ctrl+B`). To compile all bundled tutorials manually with `-g -O0`:

```bash
for prog in inspection_demo deadlock_ring collective_mismatch ghost_cell_drift \
            heap_imbalance tag_mismatch_stall simd_struct_watch catchpoint_exceptions \
            register_demo memview_demo memview_diff_demo; do
  mpicxx -g -O0 "tutorial/${prog}.cpp" -o "tutorial/${prog}"
done
mpicc -g -O0 tutorial/deadlock_demo.c -o tutorial/deadlock_demo
mpicc -g -O0 tutorial/mpi_mm.c        -o tutorial/mpi_mm
mpifort -g -O0 -fopenmp tutorial/stencil_omp.f90 -o tutorial/stencil_omp
gcc -g -no-pie tutorial/x86_64_asm_demo.s -o tutorial/x86_64_asm_demo
```

</details>

<details>
<summary><strong>Command-Line Options &amp; Environment Variables</strong></summary>

### CLI Flags (`src/main.cpp`, `src/core/utils/CliParser.cpp`)

| Option | Description |
| :--- | :--- |
| `-v`, `--version` | Prints `gridlock 0.18.0` to `stdout` and exits `0` before initializing Qt GUI plugins. |
| `--config-dir <path>` | Isolates `config.toml`, `plugins/`, and `init.lua` to `<path>` without touching `~/.config/gridlock`. |
| `-h`, `--help`, `--help-all` | Prints GridLock CLI options (or GridLock + Qt 6 options) and exits `0`. |
| `[target] [-- <args...>]` | Loads `[target]` (ELF binary, source file, or workspace directory) with target-scoped `<args...>`. |
| `--ranks <N>` / `-np <N>` | Sets the initial MPI rank count (`1..256`) at startup. |
| `--attach <pid>` / `--remote <host:port>` / `--core <file>` | Attaches to a local PID, connects to `gdbserver`/`qemu-user`, or opens a core dump. |
| `--session <name>` | Restores `.gridlock/sessions/<name>.toml` on startup. |
| `--export-mi-trace <file>` | Captures a sanitized GDB/MI3 session transcript to `<file>`. |
| `--verify-plugin <path>` | Runs headless `PluginVerifier::verifyBinary(<path>)` (`0` pass, `1` fail). |
| `--batch` / `--mcp-stdio` | Runs headless CI batch mode or stdio JSON-RPC MCP server mode. |
| `--headless` / `--snapshot <file>` | Runs under `QT_QPA_PLATFORM=offscreen` or captures a headless PNG screenshot. |
| `--verbose` / `--log-level <level>` | Adjusts terminal logging verbosity (`off`, `warn`, `info`, `trace`). |

### Environment Variables

| Variable | Effect |
| :--- | :--- |
| `WAYLAND_DISPLAY` / `DISPLAY` | Selects Wayland vs. X11/XCB, or falls back to `offscreen` in headless containers. |
| `QT_QPA_PLATFORM` | Overrides the Qt platform plugin (`wayland`, `xcb`, `wayland;xcb`, `offscreen`). |
| `GRIDLOCK_CONFIG_DIR` | Redirects `ConfigManager`, `plugins/`, and `gridlock_lua` to an isolated config directory. |
| `GRIDLOCK_TEST_CONFIG_DIR` | Redirects `ConfigManager`'s global `config.toml` directory during isolated tests. |
| `GRIDLOCK_MEMTRACK_SO` | Path to the heap-caller interposition `.so` injected via `LD_PRELOAD` in `MemoryProfilerWidget`. |
| `SHELL` | Default login shell executed inside `TerminalDockWidget` (falls back to `/bin/bash`). |

</details>

<details>
<summary><strong>Troubleshooting</strong></summary>

* **Root-owned `builddir/` permission errors:** Never run `sudo meson setup` or `sudo meson compile`. If `builddir/` was previously created with `sudo`, reclaim ownership with `sudo chown -R "$USER:$USER" builddir` (or remove and re-run `meson setup builddir` as your normal user).
* **Missing Qt 6 development packages:** Verify `pkg-config --modversion Qt6Widgets` returns `6.x`. Install `qt6-base-dev` (Ubuntu/Debian), `qt6-qtbase-devel` (Fedora), or `qt6-base` (Arch).
* **Headless test failures (`Could not load the Qt platform plugin`):** Always run tests with `QT_QPA_PLATFORM=offscreen` (for example, `QT_QPA_PLATFORM=offscreen meson test -C builddir --print-errorlogs`).
* **Missing `qtermwidget6`:** `qtermwidget6` is optional. Pass `-Dqtermwidget=disabled` (or leave default `auto`) and GridLock automatically uses its built-in Qt 6 terminal widget.
* **`mpicxx` / `mpirun` not found on Fedora:** Export `PATH="/usr/lib64/openmpi/bin:${PATH}"` (or run `module load mpi/openmpi-x86_64`).
* **AppImage fails with `dlopen(): error loading libfuse.so.2`:** Run with `--appimage-extract-and-run` or `APPIMAGE_EXTRACT_AND_RUN=1`.

</details>
