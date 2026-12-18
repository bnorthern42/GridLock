# Installation and Building

GridLock runs on **`x86_64`** and native **`aarch64` (ARM64)** Linux systems under both native Wayland compositors (Niri, Sway, Hyprland, KDE Plasma, GNOME) and X11/XWayland servers. You can install an `amd64` / `arm64` `.deb` package, run a standalone `x86_64` / `aarch64` AppImage from GitHub Releases, or compile from source with Meson and Ninja.

---

## 1. Standalone AppImage & Debian `.deb` Packages (`x86_64` & `aarch64` Linux)

Each release on [GitHub Releases](https://github.com/bnorthern42/GridLock/releases) ships self-contained AppImage editions and Debian/Ubuntu `.deb` packages:

* **`GridLock-<ver>-x86_64.AppImage` / `GridLock-<ver>-aarch64.AppImage` (Lite Edition)**: Bundles the `gridlock` binary, Qt6 Wayland/XCB/offscreen platform plugins, `libqtadvancedcss`, `qtermwidget6` color schemes and keyboard layouts, and SQLite3 docset drivers without tutorial binaries.
* **`GridLock-<ver>-Tutorials-x86_64.AppImage` / `GridLock-<ver>-Tutorials-aarch64.AppImage` (Tutorials Edition)**: Includes everything in the Lite Edition plus pre-compiled native debug binaries under `usr/share/gridlock/tutorial/` (including `x86_64_asm_demo` on `x86_64` and `armv8_asm_demo` on `aarch64`).
* **`gridlock_<ver>_amd64.deb` / `gridlock_<ver>_arm64.deb` (Ubuntu 24.04 / Debian)**: Installable via `sudo apt install ./gridlock_<ver>_<arch>.deb` (built natively via `scripts/build_deb.sh`, which detects `uname -m` / `dpkg --print-architecture` and bundles `libgridlock_pmpi.so` and `libgridlock_lua.so`).

### Building Native ARM64 (`.deb` & `aarch64` AppImage)

On an `aarch64` Linux host (for example, Debian Bookworm/Trixie on Orange Pi 4 Pro or Raspberry Pi 5), use `-j2` or `-j3` on 6 GB single-board computers to stay comfortably within physical RAM during parallel C++23 compilation:

```bash
# 0. Compile cleanly within 6 GB RAM
meson compile -C builddir -j 2

# 1. Build Debian arm64 package (.deb + .sha256)
./scripts/build_deb.sh --build-dir builddir --out-dir dist

# 2. Build native aarch64 AppImages (Lite + Tutorials with armv8_asm_demo)
BUILD_JOBS=2 ./scripts/build_appimage.sh --output-dir dist

# 3. Smoke-test headless version and batch CLI
QT_QPA_PLATFORM=offscreen ./dist/GridLock-*-aarch64.AppImage --appimage-extract-and-run --version
```

### Verified Hardware Testbenches

GridLock's `x86_64` and native `aarch64` builds, runtime features, and packaging scripts are verified directly on physical hardware (in addition to CI and QEMU AArch64):

* **`x86_64` Workstation Testbench (Brad Northern / `@bnorthern42`):** AMD Ryzen 9 5900XT CPU and AMD Radeon RX 7700 XT GPU (also used for preliminary ROCm compatibility testing).
* **`aarch64` Single-Board Computer (Brad Northern / `@bnorthern42`):** Orange Pi 4 Pro / [Orange Pi 4 LTS](http://www.orangepi.org/html/hardWare/computerAndMicrocontrollers/details/orange-pi-4-LTS.html) (6 GB RAM) running Debian Bookworm (`aarch64`) on Linux `5.15.147-sun60iw2` - verified for native runtime parity, AArch64 GPR/NEON/`FPCR`/`FPSR` register decoding, Capstone AArch64 CFG, `tutorial/armv8_asm_demo.s`, native `arm64` `.deb`, `aarch64` AppImage, and `aarch64` Tutorials AppImage builds (alongside QEMU AArch64).

![GridLock running natively on Orange Pi 4 Pro (aarch64) showing side-by-side C stencil source, compiled ARMv8-A disassembly, and AArch64 registers at 2x HiDPI](screenshots/arm64-armv8-disassembly.png)

### RISC-V (`riscv64`) Community-Request Policy

**RISC-V (`riscv64`)** is **not currently on the official release roadmap**, though support may be added if enough community members request it. GitHub Actions does not provide hosted `riscv64` runners; while local **StarFive VisionFive 2** hardware is available on-hand (**Brad Northern / `@bnorthern42`**) for testing, bringing up an official `riscv64` release carries board- and distro-specific packaging and runtime caveats. If you would like `riscv64` support, please open an issue specifying which package artifact type you need (for example, `.deb`, AppImage, or source/tarball build).

### Running the AppImage

```bash
chmod +x GridLock-0.17.5-Tutorials-x86_64.AppImage
./GridLock-0.17.5-Tutorials-x86_64.AppImage
```

* **Wayland and X11 Selection**: `AppRun` configures `QT_PLUGIN_PATH="$APPDIR/usr/plugins"` and `usr/bin/qt.conf`. When both `WAYLAND_DISPLAY` and `DISPLAY` are active and `QT_QPA_PLATFORM` is unset, `AppRun` exports `QT_QPA_PLATFORM="wayland;xcb"` so Qt6 connects over Wayland first and falls back to X11/XCB if needed.
* **Running Without `libfuse2`**: On containers or minimal hosts without FUSE, extract and run on the fly:
  ```bash
  ./GridLock-0.17.5-x86_64.AppImage --appimage-extract-and-run
  # or export APPIMAGE_EXTRACT_AND_RUN=1
  ```
* **External Host Tools Used at Runtime**: The AppImage bundles the GUI and Qt6 runtime. Host debugging, compilation, and LSP features invoke tools from your system `PATH` when present: `gdb` (or `gdb-multiarch`, `lldb-dap`, `cuda-gdb`, `rocgdb`), `mpirun` / `mpiexec`, `mpicxx` / `mpicc` / `g++`, `objdump` (`binutils`), `clangd`, and `man`.

> [!IMPORTANT]
> **Wayland vs. X11 Platform Selection**: When both `WAYLAND_DISPLAY` and `DISPLAY` are active and `QT_QPA_PLATFORM` is unset, `AppRun` exports `QT_QPA_PLATFORM="wayland;xcb"`. Set `QT_QPA_PLATFORM=xcb` if you need to force X11/XWayland.

---

## 2. System Dependencies for Source Builds

GridLock requires a C++23 compiler (`GCC 13+`, `Clang 17+`, or Intel oneAPI `icpx 2024+`), `Meson >= 1.3.0`, `Ninja`, `CMake` (when building `Qt-Advanced-Stylesheets`), `Qt6` (`Core`, `Gui`, `Widgets`, `Network`, `Sql`, `Concurrent`, `Svg`, `OpenGLWidgets`, `Qml`, `Test`), `tomlplusplus` (auto-fetched via `external/tomlplusplus.wrap` if absent), and an MPI implementation (`OpenMPI` or `MPICH`). **`qtermwidget6`** is optional (`-Dqtermwidget=auto`): if unavailable (for example on HPC clusters), GridLock falls back automatically to its built-in Qt6 terminal widget.

### Arch Linux (`pacman`)

```bash
sudo pacman -S --needed \
  base-devel gcc clang meson ninja cmake pkgconf git \
  qt6-base qt6-declarative qt6-svg qt6-tools qt6-wayland \
  qtermwidget tomlplusplus sqlite luajit \
  openmpi gdb lldb binutils elfutils man-db zeal patchelf xcb-util-cursor
```

### Ubuntu 24.04+ / Debian Bookworm & Trixie (`x86_64` & `aarch64` `apt`)

```bash
sudo apt update
sudo apt install -y \
  build-essential g++ gfortran clang clangd cmake meson ninja-build pkg-config git \
  qt6-base-dev qt6-base-dev-tools qt6-declarative-dev qt6-svg-dev qt6-tools-dev qt6-tools-dev-tools \
  qt6-wayland qt6-wayland-dev libgl1-mesa-dev \
  libqt6sql6-sqlite libqtermwidget6-dev libsqlite3-dev libluajit-5.1-dev \
  openmpi-bin libopenmpi-dev gdb gdb-multiarch lldb llvm binutils elfutils \
  libcapstone-dev libdw-dev libelf-dev libhwloc-dev \
  libxcb-cursor0 libxcb-cursor-dev dpkg-dev fakeroot patchelf libfuse2 zsync xvfb man-db
```

> [!NOTE]
> On **Debian Bookworm (`aarch64`)**, `qt6-svg-dev` may be provided as `libqt6svg6-dev`, and Meson `>= 1.3.0` can be run from a Python virtualenv or pure-Python tarball if the distro package is `1.0.x`. On 6 GB ARM64 SBCs, pass `-j 2` or `-j 3` to `meson compile -C builddir` to avoid memory pressure.

> [!NOTE]
> **`qtermwidget6` on Older Debian/Ubuntu Releases**: If `libqtermwidget6-dev` is not in your APT repositories, build `lxqt-build-tools` (`2.0.0`) and `qtermwidget` (`2.0.1`) from source with `-DCMAKE_INSTALL_PREFIX=/usr` (see `.github/workflows/release.yml` for exact commands).

### Fedora 40+ / Ultramarine / RHEL (`dnf`)

```bash
sudo dnf install -y \
  gcc-c++ clang clang-tools-extra cmake meson ninja-build pkgconf-pkg-config git \
  qt6-qtbase-devel qt6-qtdeclarative-devel qt6-qtsvg-devel qt6-qttools-devel qt6-qtwayland-devel \
  qtermwidget-qt6-devel tomlplusplus-devel sqlite-devel luajit-devel elfutils-devel \
  openmpi openmpi-devel gdb lldb binutils elfutils man-db zeal patchelf xcb-util-cursor
```

On Fedora, load the OpenMPI environment module into your shell before building or launching MPI targets if `mpicxx` and `mpirun` are installed under `/usr/lib64/openmpi/bin`:

```bash
export PATH="/usr/lib64/openmpi/bin:${PATH}"
```
(`GdbRankCoordinator` and `MainWindow::ensureTargetBinaryCompiled` also search `/usr/lib64/openmpi/bin`, `/usr/lib/openmpi/bin`, `/usr/lib64/mpich/bin`, and `/usr/lib/mpich/bin` directly.)

---

## 3. Interactive TUI Installer, CLI Automation & Health Diagnostics (`install.sh` / `update.sh`)

GridLock ships a self-contained source installer (`scripts/install.sh`) with an **interactive TUI configuration wizard** (auto-detecting `gum` or `whiptail` with a zero-dependency pure-Bash ANSI fallback) alongside full non-interactive CLI automation. It auto-detects your Linux package manager (`dnf`, `apt-get`, `pacman`, `zypper`) or cluster **Spack** toolchain (`scripts/spack_env.sh`), supports both **Meson** (canonical) and **CMake** builds, exposes granular feature toggles, saves reproducible install state for `--upgrade`, and installs cleanly under `$HOME/.local` without requiring root permissions:

```bash
git clone --recurse-submodules https://github.com/bnorthern42/GridLock.git
cd GridLock

# Launch the interactive TUI wizard (preset, build system, feature toggles, prefix):
./scripts/install.sh --interactive

# Non-interactive installs (CI, containers, workstation, or HPC scripts):
./scripts/install.sh --yes --preset workstation --prefix ~/.local
./scripts/install.sh --yes --build-system cmake --mode lite --without-playground --prefix ~/.local

# HPC cluster using Spack (auto-enabled when SPACK_ROOT is set):
./scripts/spack_env.sh --discover        # Print disambiguated SPACK_SPECS=(...) for multi-version clusters
./scripts/install.sh --yes --preset hpc --spack --prefix /opt/gridlock

# Check host toolchain & Qt6 readiness, replay saved settings, or cleanly uninstall:
./scripts/install.sh --doctor
./scripts/install.sh --upgrade
./scripts/install.sh --uninstall --prefix ~/.local

# Fast incremental pull + submodule sync + rebuild + install (append --test for headless verification):
./scripts/update.sh --test
```

### Interactive TUI Wizard (`./scripts/install.sh --interactive`)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/installer-tui-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/installer-tui-light.png">
  <img alt="GridLock interactive TUI source installer showing preset selection, Meson/CMake choice, feature toggles, and reproducible CLI summary" src="screenshots/installer-tui-dark.png">
</picture>

### Environment & Toolchain Diagnostics (`./scripts/install.sh --doctor`)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/installer-doctor-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/installer-doctor-light.png">
  <img alt="GridLock Environment Doctor output checking Meson, Ninja, CMake, C++23 compilers, OpenMPI, Qt6 modules, GDB/LLDB, and Yama ptrace_scope" src="screenshots/installer-doctor-dark.png">
</picture>

* Pass `--prefix /usr/local` if you prefer a system-wide installation (`install.sh` and `update.sh` invoke `sudo` only when installing system packages or writing outside user-owned prefixes).
* Pass `--no-deps` when using pre-loaded environment modules (`module load ...`), or `--dry-run` to preview every command before making changes.

---

## 4. Nix Flake (NixOS & Linux)

GridLock provides a self-contained root `flake.nix` (`x86_64-linux` and `aarch64-linux`) that pins `Qt-Advanced-Stylesheets` independently so Nix users do not need `?submodules=1`.

1. **One-Shot Execution (`nix run`)**:
   ```bash
   # Full edition (Qt6, qtermwidget6, SVG/SQL docsets, GDB, OpenMPI):
   nix run github:bnorthern42/GridLock

   # Lite minimal edition (-Dsql=disabled -Dsvg=disabled -Dqtermwidget=disabled):
   nix run github:bnorthern42/GridLock#lite
   ```

2. **Imperative Profile Install (`nix profile install`)**:
   ```bash
   nix profile install github:bnorthern42/GridLock
   # Or minimal edition:
   nix profile install github:bnorthern42/GridLock#lite
   ```

3. **Declarative NixOS (`configuration.nix`) & Home Manager (`home.nix`)**:
   ```nix
   # In your system or home flake.nix inputs:
   gridlock.url = "github:bnorthern42/GridLock";

   # In NixOS configuration.nix:
   environment.systemPackages = [
     inputs.gridlock.packages.${pkgs.system}.default # or .lite
   ];

   # Or in Home Manager home.nix:
   home.packages = [
     inputs.gridlock.packages.${pkgs.system}.default # or .lite
   ];
   ```

4. **Contributor Development Shell (`nix develop`)**:
   ```bash
   git clone https://github.com/bnorthern42/GridLock.git
   cd GridLock
   nix develop
   ```
   Enters a shell with the full C++23, Qt6, Meson, Ninja, CMake, OpenMPI, GDB, LLDB, and `clang-tools` toolchain ready for `meson setup builddir`.

---

## 5. Manual Source Build & Packaging Scripts

### 1. Clone With Submodules and Build `Qt-Advanced-Stylesheets`

GridLock links against `Qt-Advanced-Stylesheets` (`libqtadvancedcss`). If `QtAdvancedStylesheets` is not installed system-wide via CMake package config, compile the bundled submodule once:

```bash
git clone --recurse-submodules https://github.com/bnorthern42/GridLock.git
cd GridLock

cmake -S external/Qt-Advanced-Stylesheets \
      -B external/Qt-Advanced-Stylesheets/build \
      -GNinja -DQT_VERSION_MAJOR=6 -DCMAKE_BUILD_TYPE=Release
ninja -C external/Qt-Advanced-Stylesheets/build
```

### 2. Configure and Compile With Meson + Ninja

```bash
meson setup builddir
ninja -C builddir
```

This builds two default targets in `builddir/`:
* `builddir/gridlock`: Main workstation executable (configured with `build_rpath` pointing to `external/Qt-Advanced-Stylesheets/build/lib`).
* `builddir/mpi_mm`: Debug MPI matrix-multiplication binary compiled from `tutorial/mpi_mm.c` via `mpicc -g -O0`.

Launch GridLock directly from the build directory:

```bash
./builddir/gridlock
```

### 3. System-Wide Install, Uninstall, and Packaging Scripts

* **Local System Install (`scripts/build_local.sh`)**: Configures `build/`, compiles with Ninja, and runs `sudo meson install -C build` (installs `gridlock`, `data/gridlock.desktop`, and multi-resolution hicolor application icons `16x16` through `512x512`).
* **Uninstall (`scripts/uninstall_local.sh`)**: Runs `sudo ninja -C build uninstall`.
* **Build Local AppImages (`scripts/build_appimage.sh`)**:
  ```bash
  # Build both Lite and Tutorials AppImages into /tmp:
  OUTPUT_DIR=/tmp bash scripts/build_appimage.sh

  # Build only the Lite AppImage:
  bash scripts/build_appimage.sh --lite --output-dir /tmp

  # Build only the Tutorials AppImage:
  bash scripts/build_appimage.sh --with-tutorials --output-dir /tmp

  # Populate AppDir/ and run the ldd / plugin verification gate without mksquashfs:
  bash scripts/build_appimage.sh --appdir-only
  ```
* **Build Debian `.deb` Package (`scripts/build_deb.sh`)**: Stages `meson install` into a `DEBIAN/` control tree, resolves shared-library dependencies via `dpkg-shlibdeps`, builds `dist/gridlock_<version>_<arch>.deb`, and emits a `.sha256` checksum:
  ```bash
  meson setup builddir --prefix=/usr --buildtype=release -Dlua=auto -Dplugin_playground=false
  ninja -C builddir
  ./scripts/build_deb.sh --build-dir builddir --out-dir dist
  ```

### Meson Build Options (`meson_options.txt`)

| Option | Type / Default | Purpose |
| :--- | :--- | :--- |
| `-Dqtermwidget` | `feature` (`auto`) | External `qtermwidget6` embedded terminal (falls back to built-in Qt6 terminal when unavailable). |
| `-Dsvg` | `feature` (`auto`) | Optional `Qt6::Svg` vector export support. |
| `-Dsql` | `feature` (`auto`) | Optional `Qt6::Sql` support for offline Dash/Zeal docset indexing. |
| `-Dcapstone` | `feature` (`auto`) | Optional Capstone multi-architecture disassembly decoder (`x86_64`, `aarch64`). |
| `-Dlibdw` | `feature` (`auto`) | Optional `elfutils` `libdw` in-process DWARF 4/5 reader. |
| `-Dtreesitter` | `feature` (`auto`) | Incremental Tree-sitter AST parsing, syntax highlighting, `Ctrl+Shift+O` symbol outline, `Alt+Up`/`Alt+Down` AST selection, and sticky scope headers. |
| `-Dlua` | `feature` (`auto`) | Optional Tier-2 LuaJIT / Lua 5.4 scripting host plugin (`plugins/gridlock_lua/libgridlock_lua.so`; zero `liblua` linkage in core `gridlock`). |
| `-Dplugin_playground` | `boolean` (`false`) | Opt-in live **Plugin Playground** sidebar tab (`PLAYGROUND`) for zero-install Lua & C99 plugin prototyping. |

### 4. Building & Testing with CMake (Local / IDE Workflow)

> [!NOTE]
> **Meson (`meson.build`) remains the canonical build, packaging, and CI/release system.** The root `CMakeLists.txt` mirrors `meson.build` (all layered static libraries, `libgridlock_pmpi.so`, optional `libgridlock_lua.so`, `gridlock`, and all offscreen CTest suites) for explicit local development, IDE integration (CLion, VS Code CMake Tools, Qt Creator), and targeted test runs.

```bash
# Configure and build with Ninja
cmake -B build-cmake -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build-cmake

# Run all offscreen CTest suites in parallel
QT_QPA_PLATFORM=offscreen ctest --test-dir build-cmake --output-on-failure -j"$(nproc)"

# Run a single targeted test suite (e.g. headless Qt-free editor core)
ctest --test-dir build-cmake -R test_editor_core --output-on-failure
```

Optional CMake cache toggles mirror `meson_options.txt`: `-DGRIDLOCK_BUILD_TESTS=ON|OFF`, `-DGRIDLOCK_ENABLE_LUA=AUTO|ON|OFF`, `-DGRIDLOCK_ENABLE_QTERMWIDGET=AUTO|ON|OFF`, `-DGRIDLOCK_ENABLE_CAPSTONE=AUTO|ON|OFF`, `-DGRIDLOCK_ENABLE_ELFUTILS=AUTO|ON|OFF`, `-DGRIDLOCK_ENABLE_TREESITTER=AUTO|ON|OFF`, and `-DGRIDLOCK_PLUGIN_PLAYGROUND=ON|OFF`.

### 5. Building & Testing with Bazel

> [!NOTE]
> **Meson (`meson.build`) remains the canonical build and release system.** Root `MODULE.bazel`, `BUILD.bazel`, and `.bazelrc` provide a complete Bzlmod target graph for building the main `gridlock` application, shared plugins, and libraries alongside running the test suite.

```bash
# Build the main gridlock executable (supply system Qt6/ACSS include & lib flags if not in default compiler search paths)
bazel build //:gridlock \
  --copt=-I/usr/include/qt6 \
  --copt=-I/usr/include/qt6/QtCore \
  --copt=-I/usr/include/qt6/QtGui \
  --copt=-I/usr/include/qt6/QtWidgets \
  --copt=-I/usr/include/qt6/QtNetwork \
  --copt=-I/usr/include/qt6/QtConcurrent \
  --copt=-I/usr/include/qt6/QtSvg \
  --copt=-I/usr/include/qt6/QtSql \
  --copt=-Iexternal/Qt-Advanced-Stylesheets/src \
  --linkopt=-Lexternal/Qt-Advanced-Stylesheets/build/lib

# Build all libraries, plugins, executables, and test targets
bazel build //...

# Run all configured Bazel test targets (or a single suite such as //:test_editor_core)
bazel test //...
bazel test //:test_editor_core
```

---

## 6. Building the Included Tutorial Targets

GridLock compiles any selected `tutorial/*` target on demand with `mpicxx`, `mpicc`, `mpifort` (`-g -O0`, automatically adding `-fopenmp` when OpenMP constructs such as `!$omp`, `use omp_lib`, `#pragma omp`, or `<omp.h>` are detected), or `gcc`/`clang` (`-g -no-pie` for `.s`/`.S`/`.asm` assembly files, automatically appending `-nostartfiles` for `_start`-only entrypoints and setting `+x` executable permissions) when you click **`▶ Run`** or **`⚙ Build`** (`Ctrl+B`). To compile all 15 bundled C, C++, Fortran, and x86-64 Assembly tutorials manually from a terminal:

```bash
# C++ MPI tutorials (11 targets)
for prog in inspection_demo deadlock_ring collective_mismatch ghost_cell_drift \
            heap_imbalance tag_mismatch_stall simd_struct_watch catchpoint_exceptions \
            register_demo memview_demo memview_diff_demo; do
  mpicxx -g -O0 "tutorial/${prog}.cpp" -o "tutorial/${prog}"
done

# C MPI tutorials (2 targets)
mpicc -g -O0 tutorial/deadlock_demo.c -o tutorial/deadlock_demo
mpicc -g -O0 tutorial/mpi_mm.c        -o tutorial/mpi_mm

# Fortran MPI + OpenMP tutorial (1 target)
mpifort -g -O0 -fopenmp tutorial/stencil_omp.f90 -o tutorial/stencil_omp

# x86-64 Assembly tutorial (1 target, x86_64 hosts)
gcc -g -no-pie tutorial/x86_64_asm_demo.s -o tutorial/x86_64_asm_demo
```

See [Tutorials Walkthrough](Tutorials-Walkthrough) for line-by-line instructions on reproducing and inspecting each bug.

> [!TIP]
> Always pass `-g -O0` when compiling tutorial or solver debug binaries. Optimization flags (`-O2`, `-O3`) inline STL accessors, eliminate local variables, and reorder loops away from source line numbers.

---

## 7. Command-Line Options and Environment Variables

### CLI Flags (`src/main.cpp`, `src/core/utils/CliParser.cpp`)

| Option | Description |
| :--- | :--- |
| `-v`, `--version` | Prints `gridlock 0.17.5` to `stdout` and exits `0` before initializing Qt/GUI plugins. |
| `--config-dir <path>` | Isolates `config.toml`, `plugins/`, and `init.lua` to `<path>` without reading or modifying `~/.config/gridlock`. |
| `-h`, `--help` | Prints command-line usage options and exits `0`. |
| `--help-all` | Prints GridLock options plus standard Qt6 command-line flags. |
| `[target] [-- <args...>]` *(or `--args <args...>`)* | Loads `[target]` (ELF binary, `.cpp`/`.c`/`.f90` source, or workspace directory) and scopes `<args...>` to that target. |
| `--ranks <N>` / `-np <N>` | Sets the initial MPI rank count (`1..256`) at startup. |
| `--attach <pid>` | Attaches directly to a running local process `<pid>` at startup. |
| `--remote <host:port>` | Connects directly to a `gdbserver` or `qemu-user -g` remote stub at startup. |
| `--core <file>` | Loads a core dump `<file>` for post-mortem inspection alongside `[target]`. |
| `--session <name>` | Restores `.gridlock/sessions/<name>.toml` on startup. |
| `--export-mi-trace <file>` | Captures and exports a sanitized GDB/MI3 session transcript to `<file>`. |
| `--verify-plugin <path>` | Runs headless `PluginVerifier::verifyBinary(<path>)` in an isolated sandbox and exits `0` on `[PASS]` or `1` on `[FAIL]`. |
| `--test-mode [file]` | Runs `GridLockAutomationRunner`. If `[file]` is supplied, compiles it with `mpicc`/`mpic++ -g -O0` to `/tmp/<name>_test_demo` and starts a 2-rank session. |
| `--verbose` | Enables `[DEBUG]` and `[INFO]` diagnostic messages on `stderr`. |
| `--headless` | Runs under `QT_QPA_PLATFORM=offscreen` without showing the splash screen or raising a desktop window. |
| `--snapshot <file>` | Renders `MainWindow` offscreen, saves a PNG screenshot to `<file>`, and exits (`0` on success, `1` on error). |

### Environment Variables

| Variable | Effect |
| :--- | :--- |
| `WAYLAND_DISPLAY` / `DISPLAY` | Inspected at startup to select Wayland vs. X11/XCB, or fall back to `offscreen` in headless containers. |
| `QT_QPA_PLATFORM` | Overrides the Qt platform plugin (`wayland`, `xcb`, `wayland;xcb`, `offscreen`). |
| `GRIDLOCK_LIVE_WAYLAND` | When non-empty, keeps native Wayland active even when `--headless` or `--snapshot` is passed. |
| `GRIDLOCK_CONFIG_DIR` | Redirects `ConfigManager`, `plugins/`, and `gridlock_lua` (`init.lua`, `lua/`) to an isolated config directory (overridden by `--config-dir`). |
| `GRIDLOCK_TEST_CONFIG_DIR` | Redirects `ConfigManager`'s global `config.toml` directory (used by isolated unit tests). |
| `GRIDLOCK_MEMTRACK_SO` | Path to the compiled heap-caller interposition shared library (`/tmp/gridlock_memtrack_v2_<uid>.so`) injected via `LD_PRELOAD` into GDB-launched ranks when `Track Heap Callers (LD_PRELOAD)` is enabled in `MemoryProfilerWidget`. |
| `SHELL` | Default login shell executed inside `TerminalDockWidget` (falls back to `/bin/bash`). |
