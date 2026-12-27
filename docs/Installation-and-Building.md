# Installing and building GridLock

**Bazel is GridLock’s canonical build system** and the default for development and CI. **For most users, we recommend [CMake with the installer](#cmake)**. Both build the same IDE. You only need one build system.

GridLock runs on Linux (`x86_64` and `aarch64`) with Wayland, X11/XWayland, or Qt’s offscreen platform for headless use.

[Install from source](#install-from-source) · [Prebuilt packages](#prebuilt-packages) · [Nix](#nix) · [Manual builds](#manual-builds) · [Troubleshooting](#troubleshooting)

## Install from source

Start with Git installed. Clone the repository and its submodules once, then choose **one** of the commands below.

```bash
git clone --recurse-submodules https://github.com/bnorthern42/GridLock.git
cd GridLock
```

On most Linux distributions, `scripts/install.sh` installs the required dependencies for you. Run it as your regular user. It requests `sudo` only to install system packages or write to a protected directory.

> [!IMPORTANT]
> If the installer misses a required dependency, please [open an issue](https://github.com/bnorthern42/GridLock/issues/new) with your distribution and version, CPU architecture, build system, and the missing package or error message. We’ll add the dependency to the installer in the next release.

### Bazel

> [!IMPORTANT]
> **Prerequisite:** Install **Bazelisk** or **Bazel** on `PATH` before running the Bazel installer path (the installer does not download Bazel automatically).

Use Bazel to match the project’s development and CI builds. In `auto` mode, `scripts/install.sh` checks `BUILD.bazel` first, then `CMakeLists.txt`, then `meson.build` (even though older `--help` text says `auto -> meson`). Note that Bazel compiles fixed targets (`//:gridlock`, `//:libgridlock_pmpi.so`, `//:libgridlock_pthread.so`, `//:libgridlock_lua.so`) using `HOST_COPTS` in `bazel/common.bzl`, which do not map to `--preset lite` feature toggles; use CMake or Meson when you want Lite feature exclusions.

```bash
./scripts/install.sh --yes --preset workstation --build-system bazel --prefix ~/.local
```

### CMake

After [cloning the repository](#install-from-source), run this command for a standard desktop installation. The installer handles the CMake build for you.

```bash
./scripts/install.sh --yes --preset workstation --build-system cmake --prefix ~/.local
```

### Meson

Meson is also fully supported and is used for release packaging.

```bash
./scripts/install.sh --yes --preset workstation --build-system meson --prefix ~/.local
```

### Launch GridLock

After installing with any of the commands above, check the installed version and start the IDE.

```bash
~/.local/bin/gridlock --version
~/.local/bin/gridlock
```

## Customize your installation

To choose a profile, compiler, optional features, install directory, and parallel job count, run the interactive installer in place of a command above.

```bash
./scripts/install.sh --interactive
```

| Preset | When to use it |
| --- | --- |
| `workstation` | Standard desktop setup with MPI/OpenMP debugging, Git, refactoring, offline documentation, and SVG export. Lua and the external terminal are optional. |
| `hpc` | Cluster installations with MPI, OpenMP, Slurm, and remote debugging. The installer detects optional desktop libraries. Use `--spack` for a Spack environment. |
| `lite` | Minimal workstations and containers. With **CMake** or **Meson**, omits the external terminal, SQL docsets, SVG export, Lua, and Plugin Playground (the built-in Qt 6 terminal remains available). Bazel builds fixed `HOST_COPTS` targets and does not apply Lite toggles. |

On memory-constrained systems such as a 6 GB ARM64 board, start with two parallel jobs. For manual builds, use `--jobs=2` with Bazel or `-j 2` with `cmake --build` or `meson compile`.

<details>
<summary><strong>Interactive installer walkthrough (selected prompts)</strong></summary>

These screenshots capture selected prompts from the interactive wizard; prompt counters (such as `2/4`) reflect the sub-step shown rather than the total number of captures below.

**1. Select Install Profile / Preset (`Workstation Full`, `HPC Cluster`, `Headless / Minimal`)**

![GridLock installer step 1 profile selection](screenshots/installer-step1-profile.png)

**2. Select Build System (`2/4` sub-prompt: `bazel` canonical, `cmake` supported, `meson` supported)**

![GridLock installer 2/4 build system selection prompt with Bazel canonical](screenshots/installer-step2-build-system.png)

**3. Optional Feature Toggle Prompt (`Plugin Playground`; followed by separate prompts for `qtermwidget`, `SQL`, and `SVG`)**

![GridLock installer Plugin Playground optional feature toggle prompt](screenshots/installer-step3-features.png)

**4. Select C++23 Compiler Toolchain (`auto`, `g++`, `clang++`, `mpicxx`)**

![GridLock installer step 4 compiler toolchain selection](screenshots/installer-step4-compiler.png)

**5. Installation Prefix (`~/.local` rootless, `/usr/local`, or custom path)**

![GridLock installer step 5 installation prefix selection](screenshots/installer-step5-prefix.png)

**6. Parallel Build Jobs (`nproc`)**

![GridLock installer step 6 parallel build jobs input](screenshots/installer-step6-jobs.png)

**7. Configuration Confirmation (`Proceed with installation?`)**

![GridLock installer step 7 proceed confirmation dialog](screenshots/installer-step7-confirm.png)

**8. Dry-Run Execution & Saved Config Summary (`install-config.env`)**

![GridLock installer step 8 dry-run completion summary](screenshots/installer-step8-summary.png)

</details>

<details>
<summary><strong>Cluster and minimal installation examples</strong></summary>

For a system-wide cluster installation using Spack, run:

```bash
./scripts/install.sh --yes --preset hpc --spack --without-terminal --prefix /opt/gridlock
```

This screenshot shows the cluster build running an 8-rank MPI session with all optional desktop libraries disabled.

![GridLock HPC Cluster minimal install UI overview running with 8 MPI ranks and optional dependencies disabled](screenshots/cluster-install-ui-dark.png)

For a minimal user-local installation with CMake, run:

```bash
./scripts/install.sh --yes --preset lite --build-system cmake --without-playground --prefix ~/.local
```

The Lite interface hides unavailable optional-library controls (Lua menu/action items, SQL docset preferences, SVG export buttons, and qtermwidget6-only terminal color presets) so no dead controls appear.

![GridLock Lite minimal install UI overview showing clean chrome and feature-gated controls](screenshots/light-install-ui-dark.png)

</details>

## Check, update, or remove an installation

Run the command you need from the repository root.

```bash
# Preview the installation without dependency setup:
./scripts/install.sh --interactive --dry-run --no-deps

# Check your toolchain
./scripts/install.sh --doctor

# Identify saved settings (build-cmake/install-config.env or builddir/install-config.env;
# Bazel installs do not save install-config.env automatically), pull updates, then replay:
git pull --ff-only
./scripts/install.sh --upgrade --build-dir build-cmake   # or builddir for Meson

# Remove the user-local installation
./scripts/install.sh --uninstall --prefix ~/.local

# Incremental git pull + rebuild + install (Meson-only; manages builddir/ with Ninja):
./scripts/update.sh --test
```

<details>
<summary><strong>Example diagnostic output</strong></summary>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/installer-doctor-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/installer-doctor-light.png">
  <img alt="GridLock Environment Doctor output" src="screenshots/installer-doctor-dark.png">
</picture>

</details>

## Prebuilt packages

To skip compilation, download **one** package from [GitHub Releases](https://github.com/bnorthern42/GridLock/releases):

*(The filenames below use `v0.18.1` as an example. Run `uname -m` to check your architecture.)*

| Package | x86_64 | ARM64 (aarch64) |
| --- | --- | --- |
| Lite AppImage | `GridLock-0.18.1-x86_64.AppImage` | `GridLock-0.18.1-aarch64.AppImage` |
| Tutorials AppImage | `GridLock-0.18.1-Tutorials-x86_64.AppImage` | `GridLock-0.18.1-Tutorials-aarch64.AppImage` |
| Debian or Ubuntu | `gridlock_0.18.1_amd64.deb` | `gridlock_0.18.1_arm64.deb` |

The **Lite AppImage** bundles GridLock, Qt platform plugins, `libqtadvancedcss`, terminal assets, the SQLite docset driver, and desktop metadata. Choose **Tutorials** for precompiled examples, including the native assembly demo. The **Debian package** installs the IDE, PMPI and Lua libraries, desktop files, icons, and tutorial sources.

### Run an AppImage

From the download directory, substitute the filename you downloaded.

```bash
app=GridLock-0.18.1-Tutorials-x86_64.AppImage
chmod +x "$app"
./"$app"
```

If `libfuse.so.2` is unavailable, use `./"$app" --appimage-extract-and-run` in the same shell.

When both `WAYLAND_DISPLAY` and `DISPLAY` are set, AppRun defaults to `wayland;xcb` unless you set `QT_QPA_PLATFORM`. To force X11/XWayland, run `QT_QPA_PLATFORM=xcb ./"$app"`.

### Install a Debian or Ubuntu package

Run the command for your architecture from the download directory.

```bash
# x86_64
sudo apt install ./gridlock_0.18.1_amd64.deb

# ARM64
sudo apt install ./gridlock_0.18.1_arm64.deb
```

## Nix

The flake supports `x86_64-linux` and `aarch64-linux`. Choose the command for your workflow.

```bash
# Run directly (full or minimal lite edition):
nix run github:bnorthern42/GridLock
nix run github:bnorthern42/GridLock#lite

# Install in your Nix profile:
nix profile install github:bnorthern42/GridLock

# Contributor development shell from the repository root:
nix develop
```

## Manual builds

Use this section to build and test directly from a checkout. If you used the installer, you’re done. Otherwise, clone the repository with submodules as shown [above](#install-from-source) and run the commands from its root as your regular user.

GridLock uses C++23 and Qt 6 Widgets. It requires no QML, Qt WebEngine, or GPU rendering. Dependencies are grouped by role:

- **Required (core IDE):** GCC 13+, Clang 17+, or Intel oneAPI `icpx` 2024+; Qt 6 (`Core`, `Gui`, `Widgets`, `Network`, and `Concurrent`); `tomlplusplus` (system `pkg-config`, bundled `external/tomlplusplus-3.4.0` in CMake, or `external/tomlplusplus.wrap` in Meson); and your chosen build tool (**Bazel/Bazelisk**, **CMake >= 3.25** plus **Ninja** for the `-G Ninja` commands below, or **Meson >= 1.3.0**). Building bundled `Qt-Advanced-Stylesheets` separately also requires CMake and Ninja.
- **Optional (IDE features):** Qt 6 `Svg` (vector export), Qt 6 `Sql` (offline Dash/Zeal docsets), Qt 6 `Test` (unit tests), `qtermwidget6` (install separately if desired; otherwise GridLock uses its built-in Qt 6 fallback terminal), `Capstone`, `elfutils` `libdw`, `Tree-sitter`, and `LuaJIT` / `Lua 5.4` (linked into core for `InitLuaLoader` in CMake/Meson and built into the separate `libgridlock_lua.so` plugin host).
- **Workload / MPI sidecar:** Open MPI or MPICH C development headers (optional at build time; needed to compile `libgridlock_pmpi.so` and run MPI targets), plus `gdb` / `lldb-dap`.

<details>
<summary><strong>Manual package lists by distribution</strong></summary>

These lists include optional development and packaging tools. Install your chosen build system separately if it is missing. Package names and available versions vary by release.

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
  qt6-base-dev qt6-base-dev-tools qt6-tools-dev qt6-tools-dev-tools \
  qt6-wayland qt6-wayland-dev libqt6svg6-dev libqt6sql6-sqlite \
  libsqlite3-dev libluajit-5.1-dev openmpi-bin libopenmpi-dev \
  gdb gdb-multiarch lldb llvm binutils elfutils \
  libcapstone-dev libdw-dev libelf-dev libhwloc-dev \
  libxcb-cursor0 libxcb-cursor-dev dpkg-dev fakeroot patchelf libfuse2 zsync xvfb man-db
```

> [!NOTE]
> On **Debian Bookworm (`aarch64`)**, install `libqt6svg6-dev` (some Ubuntu/Trixie repos also provide `qt6-svg-dev`), and install Meson `>= 1.3.0` in a Python virtualenv if the distro package is older. `qtermwidget6` (`libqtermwidget6-dev`) is optional and omitted from the required command above; install it separately with `sudo apt install -y libqtermwidget6-dev` if available, or let GridLock fall back to its built-in Qt 6 terminal widget.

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

### Build with Bazel

```bash
# 1. Build all targets with Bazel (canonical):
bazel build //...

# 2. Launch directly from bazel-bin:
./bazel-bin/gridlock

# 3. Run all headless offscreen test suites:
QT_QPA_PLATFORM=offscreen bazel test //... --test_output=errors
```

<details>
<summary><strong>Bazel targets and CI configuration</strong></summary>

Root `MODULE.bazel`, `BUILD.bazel` (loading domain macros from `bazel/*.bzl`), `qt_moc.bzl`, and `.bazelrc` define GridLock's canonical Bzlmod build graph (`gridlock`, `libgridlock_pmpi.so`, `libgridlock_pthread.so`, `libgridlock_lua.so`, static `qtadvancedcss`, and **113** headless `cc_test` targets) and drive official release builds in `.github/workflows/release.yml`. `.bazelrc` configures standard Fedora/Arch and Debian/Ubuntu Qt 6, LuaJIT, and OpenMPI search paths plus `QT_QPA_PLATFORM=offscreen` (and `test:ci` forwards `OMPI_ALLOW_RUN_AS_ROOT*`; headless container CI also installs `qt6-svg-plugins`, `fonts-dejavu-core`, and `--cap-add=SYS_PTRACE`).

```bash
# Fail-fast bounded-memory CI profile:
bazel build --config=ci //...
QT_QPA_PLATFORM=offscreen bazel test --config=ci //... --test_output=errors
```

Default `HOST_COPTS` (defined in `bazel/common.bzl`) include `GRIDLOCK_HAS_QT_SVG=1`, `GRIDLOCK_HAS_QT_SQL=1`, `HAVE_QTERMWIDGET6=0`, `GRIDLOCK_HAS_CAPSTONE=0`, `GRIDLOCK_HAS_LIBDW=0`, `GRIDLOCK_HAS_TREESITTER=0`, and `GRIDLOCK_HAS_LUA=0`.

</details>

### Build with CMake

```bash
# 1. Build the bundled Qt-Advanced-Stylesheets submodule once (if not installed system-wide):
cmake -S external/Qt-Advanced-Stylesheets \
      -B external/Qt-Advanced-Stylesheets/build \
      -G Ninja -DQT_VERSION_MAJOR=6 -DCMAKE_BUILD_TYPE=Release
ninja -C external/Qt-Advanced-Stylesheets/build

# 2. Configure and compile GridLock with CMake (as normal user):
cmake -S . -B build-cmake -G Ninja -DBUILD_TESTING=ON
cmake --build build-cmake --parallel

# 3. Launch and run headless CTest suites:
./build-cmake/gridlock
QT_QPA_PLATFORM=offscreen ctest --test-dir build-cmake --output-on-failure
```

<details>
<summary><strong>CMake options and individual tests</strong></summary>

Pass these options to `cmake -S . -B build-cmake`.

| Option | Values |
| --- | --- |
| `BUILD_TESTING` or `GRIDLOCK_BUILD_TESTS` | `ON`, `OFF` |
| `GRIDLOCK_ENABLE_SVG`, `GRIDLOCK_ENABLE_SQL` | `AUTO`, `ON`, `OFF` |
| `GRIDLOCK_ENABLE_LUA`, `GRIDLOCK_ENABLE_QTERMWIDGET` | `AUTO`, `ON`, `OFF` |
| `GRIDLOCK_ENABLE_CAPSTONE`, `GRIDLOCK_ENABLE_ELFUTILS`, `GRIDLOCK_ENABLE_TREESITTER` | `AUTO`, `ON`, `OFF` |
| `GRIDLOCK_PLUGIN_PLAYGROUND` | `ON`, `OFF` |

For example, use `-DGRIDLOCK_ENABLE_LUA=OFF` to disable Lua.

```bash
# Run a single targeted CTest suite:
QT_QPA_PLATFORM=offscreen ctest --test-dir build-cmake -R test_editor_core --output-on-failure
```

</details>

### Build with Meson

```bash
meson setup builddir
meson compile -C builddir
QT_QPA_PLATFORM=offscreen meson test -C builddir --print-errorlogs
```

<details>
<summary><strong>Meson options</strong></summary>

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

For a minimal cluster build, add these flags to `meson setup`.

```text
-Dqtermwidget=disabled -Dsql=disabled -Dsvg=disabled -Dcapstone=disabled -Dlibdw=disabled -Dlua=disabled -Dtreesitter=disabled -Dplugin_playground=false
```

</details>

## Troubleshooting

Start with `./scripts/install.sh --doctor` from the repository root. If the installer missed a dependency, [report it here](https://github.com/bnorthern42/GridLock/issues/new).

* **Root-owned `builddir/` permission errors:** Never run `sudo meson setup` or `sudo meson compile`. If `builddir/` was previously created with `sudo`, reclaim ownership with `sudo chown -R "$USER:$USER" builddir` (or remove and re-run `meson setup builddir` as your normal user).
* **Missing Qt 6 development packages:** Verify `pkg-config --modversion Qt6Widgets` returns `6.x`. Install `qt6-base-dev` (Ubuntu/Debian), `qt6-qtbase-devel` (Fedora), or `qt6-base` (Arch).
* **Headless test failures (`Could not load the Qt platform plugin`):** Always run tests with `QT_QPA_PLATFORM=offscreen` (for example, `QT_QPA_PLATFORM=offscreen meson test -C builddir --print-errorlogs`).
* **Missing `qtermwidget6`:** `qtermwidget6` is optional. Pass `-Dqtermwidget=disabled` (or leave default `auto`) and GridLock automatically uses its built-in Qt 6 terminal widget.
* **`mpicxx` / `mpirun` not found on Fedora:** Export `PATH="/usr/lib64/openmpi/bin:${PATH}"` (or run `module load mpi/openmpi-x86_64`).
* **AppImage fails with `dlopen(): error loading libfuse.so.2`:** Run with `--appimage-extract-and-run` or `APPIMAGE_EXTRACT_AND_RUN=1`.

### Host portal warning when running an uninstalled dev build

When launching an uninstalled development binary on Linux/Wayland (for example directly from Bazel, CMake, or Meson), you may see:

```text
[WARNING] Failed to register with host portal QDBusError("org.freedesktop.portal.Error.Failed", "Could not register app ID: App info not found for 'gridlock'")
```

**Why it happens:** GridLock registers its desktop application ID as `gridlock`, and Qt's XDG Desktop Portal integration looks for a matching `gridlock.desktop` file under `$XDG_DATA_DIRS/applications` or `~/.local/share/applications/`. When running directly from a build directory without installing GridLock first, no desktop file exists yet, so Qt logs this warning; normal editor and debugging features typically still work.

**How to silence it for a local dev checkout:** Run the following from the GridLock repository root to create a hidden user-local desktop entry:

```bash
mkdir -p ~/.local/share/applications
cat > ~/.local/share/applications/gridlock.desktop <<EOF
[Desktop Entry]
Type=Application
Name=GridLock (Dev)
Exec="$PWD/bazel-bin/gridlock" %F
Terminal=false
NoDisplay=true
EOF
update-desktop-database ~/.local/share/applications 2>/dev/null || true
```

If you build with CMake or Meson instead of Bazel, replace `bazel-bin/gridlock` with `build-cmake/gridlock` or `builddir/gridlock`, keeping `%F` unquoted as its own argument per the Desktop Entry Specification.

* `NoDisplay=true` keeps the dev entry hidden from desktop application launchers while still registering the `gridlock` app ID.
* `update-desktop-database` refreshes `mimeinfo.cache` for entries declaring a `MimeType` key, so it is optional and harmless here when you only need to register the app ID (and safe to keep with `|| true` if `desktop-file-utils` is not installed).
* If you later move or delete the checkout, update or remove `~/.local/share/applications/gridlock.desktop`. Packaged or installed builds (`scripts/install.sh`, `.deb`, or `meson install`) already install `gridlock.desktop` automatically.

## Reference

<details>
<summary><strong>Debuggers, profiling, and language tools</strong></summary>

* **LLNL Caliper (Optional Runtime Only):** `libcaliper` is **not** a build dependency in Meson, CMake, or Bazel. At runtime, GridLock injects `CALI_CONFIG` / `CALI_USE_OMPT` / optional `LD_PRELOAD` presets from **Execution Control Center -> PROFILING -> Caliper Profiler** and parses `.cali` files asynchronously via `cali-query` when present on `PATH`. See [LLNL Caliper Integration](Caliper-Integration).
* **Debuggers, MPI & OpenMP:** Uses `gdb` (`10+`, default), `lldb-dap`, `mpirun`/`mpiexec`, `mpicxx`/`mpicc`/`mpifort`, and optional `libompd.so` (with automatic GCC `libgomp` fallback).
* **LSP & Formatting:** Uses `clangd` / `clang-format` for C/C++ and `fortls` / `fprettify` for Fortran when installed on `PATH`.

</details>

<details>
<summary><strong>Installation paths and release packaging</strong></summary>

### User-Prefix or System-Wide Install

Choose one installation prefix and start with a fresh build directory. Configure and compile as your regular user. Use `sudo` **only** for `meson install` when targeting a system prefix such as `/usr/local`:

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

### Building local AppImages and Debian packages

> [!WARNING]
> `scripts/build_appimage.sh` defaults `BUILD_DIR` to `builddir`, deletes `AppDir` and any existing `GridLock-*.AppImage` files in `OUTPUT_DIR`, and runs `meson setup` automatically if `BUILD_DIR` does not exist. Always use fresh, separate build and output directories for AppImage and `.deb` packaging so neither step reuses a stale prefix or overwrites earlier artifacts.

```bash
# 1. Build Lite and Tutorials AppImages in dedicated directories:
BUILD_DIR=build-appimage bash scripts/build_appimage.sh --output-dir dist-appimage

# 2. Build Debian / Ubuntu .deb package (+ .sha256) with prefix /usr:
meson setup build-deb --prefix=/usr --buildtype=release -Dlua=auto -Dplugin_playground=false
meson compile -C build-deb
./scripts/build_deb.sh --build-dir build-deb --out-dir dist-deb
```

For native **ARM64 (6 GB SBCs)**, cap parallelism to two jobs in fresh directories:

```bash
# ARM64 .deb:
meson setup build-deb-arm64 --prefix=/usr --buildtype=release -Dlua=auto -Dplugin_playground=false
meson compile -C build-deb-arm64 -j 2
./scripts/build_deb.sh --build-dir build-deb-arm64 --out-dir dist-deb-arm64

# ARM64 AppImages:
BUILD_DIR=build-appimage-arm64 BUILD_JOBS=2 bash scripts/build_appimage.sh --output-dir dist-appimage-arm64
```

</details>

<details>
<summary><strong>Tested hardware and RISC-V support</strong></summary>

### Verified Hardware Testbenches & RISC-V Policy

* **`x86_64` Workstation (Brad Northern / `@bnorthern42`):** AMD Ryzen 9 5900XT CPU and AMD Radeon RX 7700 XT GPU.
* **`aarch64` Single-Board Computer (Brad Northern / `@bnorthern42`):** Orange Pi 4 Pro / [Orange Pi 4 LTS](http://www.orangepi.org/html/hardWare/computerAndMicrocontrollers/details/orange-pi-4-LTS.html) (6 GB RAM, Debian Bookworm `aarch64`, Linux `5.15.147-sun60iw2`) verified for native runtime parity, AArch64 register/NEON decoding, Capstone CFG, `tutorial/armv8_asm_demo.s`, `arm64` `.deb`, and `aarch64` AppImages.
* **RISC-V (`riscv64`):** Not currently on the official release roadmap; open an issue specifying the desired artifact type if you need `riscv64` support.

![GridLock running natively on Orange Pi 4 Pro (aarch64) showing side-by-side C stencil source, compiled ARMv8-A disassembly, and AArch64 registers at 2x HiDPI](screenshots/arm64-armv8-disassembly.png)

</details>

<details>
<summary><strong>Building tutorials manually</strong></summary>

### Compiling Tutorial Targets Manually

GridLock compiles selected `tutorial/*` sources automatically on **`Run`** or **`Build`** (`Ctrl+B`). To compile these examples manually with `-g -O0`:

```bash
for prog in inspection_demo deadlock_ring collective_mismatch ghost_cell_drift \
            heap_imbalance tag_mismatch_stall simd_struct_watch catchpoint_exceptions \
            register_demo memview_demo memview_diff_demo; do
  mpicxx -g -O0 "tutorial/${prog}.cpp" -o "tutorial/${prog}"
done
mpicc -g -O0 tutorial/deadlock_demo.c -o tutorial/deadlock_demo
mpicc -g -O0 tutorial/mpi_mm.c        -o tutorial/mpi_mm
mpifort -g -O0 -fopenmp tutorial/stencil_omp.f90 -o tutorial/stencil_omp
# x86_64 only
gcc -g -no-pie tutorial/x86_64_asm_demo.s -o tutorial/x86_64_asm_demo
```

</details>

<details>
<summary><strong>Command-line options and environment variables</strong></summary>

See the [CLI and Automation Reference](CLI-and-Automation) for the single authoritative table of GridLock CLI flags (`--config-dir`, `--ranks`, `--batch`, `--batch-script`, `--verify-plugin`, `--no-init-lua`, `--perf-hud`, and more).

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
