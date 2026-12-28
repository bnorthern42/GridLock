# Contributing to GridLock

Thank you for your interest in contributing to GridLock (`v0.18.1`). GridLock is an open-source C++23 and Qt6 graphical debugger frontend for GDB (`GDB/MI3`) and LLDB (`DAP`) built for multi-rank MPI debugging, ELF64 binary inspection, and modular C99 / C++23 / Lua plugin extensibility.

---

## 1. Getting Started & Documentation

Before making changes, review the architecture and extension guides on the [GridLock Documentation Site](https://bnorthern42.github.io/GridLock/) or in `docs/`:

* [**Installation and Building**](docs/Installation-and-Building.md): Distro packages (Arch, Ubuntu/Debian, Fedora), LuaJIT/`libdw`, `Qt-Advanced-Stylesheets` submodule setup, `.deb` packaging, and Bazel / CMake / Meson options.
* [**Developer Architecture and Testing**](docs/Developer-Architecture-and-Testing.md): Modular layout, CLI flags (`--config-dir`, `--verify-plugin`), coordinator architecture, and headless test suites + Python script tests.
* [**C++23 Concepts & Qt 6 Developer Reference**](docs/Cpp23-and-Qt6-Developer-Reference.md): Required C++23 idioms (`std::span`, `std::expected`, `deducing this`, `std::as_const`, `std::jthread`), Qt 6 Widgets modules, `QPointer` / `QtConcurrent::run` GUI-thread affinity rules, and DPI-scaled layout standards.
* [**Using Plugins in GridLock**](docs/Plugins.md): End-user `.so` / `init.lua` installation, `--config-dir` sandboxing, `plugins.toml` / `plugins-lock.toml` sync, and workspace `SHA-256` trust.
* [**Plugin Architecture, Lifecycle & Security**](docs/Plugin-Architecture-and-Lifecycle.md): `PluginHostBridge`, `IPluginSubsystem` ownership, `RTLD_GLOBAL`, `PluginVerifier`, and workspace sandboxing.
* [**Plugin API Documentation Hub**](docs/Plugin-API-Hub.md): Canonical references for [C99 Plugin ABI v2.2](docs/Plugin-C99-ABI.md) (pre-1.0), [C++23 Plugin Guide](docs/Plugin-CPP23-API.md), and [Lua / LuaJIT `gl.*` API Hub](docs/Lua-API.md).

---

## 2. Building & Running Tests

GridLock maintains three build systems registered in lockstep (`bazel/*.bzl` loaded by root `BUILD.bazel`, `CMakeLists.txt`, and `meson.build`):

* **Bazel (primary CI, release packaging & fast developer loop):** Canonical Bzlmod build, release build system in `.github/workflows/release.yml`, and headless test runner (**185** `cc_test` targets; default `bazel/common.bzl` `HOST_COPTS`: `GRIDLOCK_HAS_QT_SVG=1`, `GRIDLOCK_HAS_QT_SQL=1`, `HAVE_QTERMWIDGET6=0`, `GRIDLOCK_HAS_CAPSTONE=0`, `GRIDLOCK_HAS_LIBDW=0`, `GRIDLOCK_HAS_TREESITTER=0`, `GRIDLOCK_HAS_LUA=0`). Register libraries in `bazel/libs_core.bzl` or `bazel/libs_ui.bzl`, binaries/plugins in `bazel/apps_and_plugins.bzl`, shared flags in `bazel/common.bzl`, and tests in `bazel/tests_core.bzl` or `bazel/tests_ui.bzl`.
* **CMake (first-class user build):** Recommended source build for workstation users and IDEs (`Qt-Advanced-Stylesheets` submodule built once; **193** CTest targets, covering the CMake/Meson-only targets in CI alongside smoke tests).
* **Meson + Ninja (supported):** Supported source build (`meson >= 1.3.0`; **189** test targets).

Requires **Qt 6** (maintain **Qt 6.8.2** API compatibility; avoid Qt 6.9+ APIs such as `setAccessibleIdentifier()`) and a C++23 compiler (**GCC `13+`**, **Clang `17+`**, or Intel oneAPI **`icpx` `2024+`**).

### Bazel (Primary CI & Fast Developer Loop)

```bash
git clone --recurse-submodules https://github.com/bnorthern42/GridLock.git
cd GridLock

bazel build //...
bazel test //... --test_env=QT_QPA_PLATFORM=offscreen --test_output=errors
```

### CMake (First-Class User Build)

```bash
cmake -S external/Qt-Advanced-Stylesheets -B external/Qt-Advanced-Stylesheets/build \
      -G Ninja -DQT_VERSION_MAJOR=6 -DCMAKE_BUILD_TYPE=Release
cmake --build external/Qt-Advanced-Stylesheets/build

cmake -S . -B build-cmake -G Ninja -DBUILD_TESTING=ON
cmake --build build-cmake -j
QT_QPA_PLATFORM=offscreen ctest --test-dir build-cmake --output-on-failure
```

### Meson + Ninja (Supported)

```bash
meson setup builddir -Dlua=auto -Dplugin_playground=true
ninja -C builddir
QT_QPA_PLATFORM=offscreen meson test -C builddir --print-errorlogs
```

### Additional Verification Commands

All automated test suites run headlessly under `QT_QPA_PLATFORM=offscreen` and isolate configuration into temporary directories automatically. Python packaging and documentation preprocessor tests live under `tests/scripts/`:

```bash
# Run the Python scripts test suite (packaging & Wiki->MkDocs preprocessor):
python3 -m unittest discover -s tests/scripts -v

# Run the monolithic workstation UI test binary directly (sharded as ui_tests_part1..4 in CTest/Meson):
QT_QPA_PLATFORM=offscreen ./builddir/gridlock_ui_tests

# Verify a compiled native C99/C++23 plugin binary (loads native code; trusted binaries only):
QT_QPA_PLATFORM=offscreen ./bazel-bin/gridlock --verify-plugin /path/to/libmy_plugin.so
```

---

## 3. Core Contribution Standards (Human & AI-Assisted PRs)

### 3.1 Reproducer-First Policy for Cluster & Hardware Bugs
Maintainers do not have local access to every HPC cluster configuration (such as NVIDIA H200 / Grace Hopper nodes, Cray PMI, proprietary MPI stacks, custom GPU `rocgdb` / `cuda-gdb` builds, or site-specific Slurm setups). Bug reports and PRs targeting environments that cannot be reproduced locally **must** attach:

1. An exported **Sanitized GDB/MI Trace** generated via **Tools -> Export Sanitized GDB/MI Trace...** (or `./gridlock --export-mi-trace /path/to/trace.mi.log`), which automatically redacts home/work/scratch paths, usernames, hostnames, and `-gdb-set environment` values while preserving exact MI syntax.
2. Exact debugger version output (`gdb --version`, `rocgdb --version`, or `lldb-dap --version`).
3. MPI implementation, version, and launcher command line (for example, `mpirun --version` / `srun --version` and relevant flags).

This allows maintainers to replay the exact wire sequence deterministically inside `GdbMiParser` and launcher unit tests.

### 3.2 Red-Green TDD & Mandatory Regression Test Coverage
Follow **Red-Green TDD** for every bug fix, parser change, or new capability:
1. **Red:** Write a focused, deterministic unit test (`tests/core/`, `tests/hpc/`, `tests/dap/`, `tests/scripts/`) or substantive headless UI workflow test (`tests/ui/`) that fails before the fix.
2. **Green:** Implement the minimal, cohesive change until all configured test suites (Bazel CI, plus CMake/Meson as applicable) and `tests/scripts/` pass with zero warnings.
3. **UI Testing Scope:** Test substantive features, multi-component workflows, and crash/data-loss/security regressions; avoid brittle micro-UI tests for static labels or minor cosmetic tweaks.

### 3.3 Small, Auditable Diffs & Architectural Boundaries
* Keep each pull request focused on a single concern; avoid sprawling multi-subsystem rewrites or speculative refactors.
* Preserve subsystem boundaries: keep GDB/MI parsing inside `src/core/hpc/gdb/GdbMiParser.*`, JSON-RPC framing inside `src/core/utils/JsonRpcFramer.hpp`, external subprocesses on `IProcessRunner` / `TrustedProcessRunner` (never `/bin/sh -c`), build-system implementations on `IBuildSystemProvider` / `BuildSystemRegistry` under `src/core/project/providers/`, debugger backends behind `IBackendCoordinator` (no concrete downcasts outside `src/core/hpc/gdb/`), and plugin subsystem state inside `src/core/plugins/<subsystem>/`.
* **Security & Trust Invariants:** Never inject `::geteuid() == 0` or `OMPI_ALLOW_RUN_AS_ROOT*` / `PRTE_ALLOW_RUN_AS_ROOT*` in `src/`; gate automatic builds, probes, LSP servers, formatters, workspace env vars, and plugin sync behind `ConfigManager::isWorkspaceTrusted()`.
* Verify root cause before proposing a fix; do not submit blind or unverified patches.

### 3.4 Code Hygiene & Strict File-Length Ceiling (`< 950` Lines)
* **Google C++ Style Guide**: Core and UI code uses **C++23** (`-Wall -Wextra -Wpedantic`), `#pragma once`, strict `const` correctness, `override` on virtual overrides, in-class scalar initialization, and Qt parent-child or `std::unique_ptr` ownership.
* **Strict `< 950`-Line Ceiling (`agent.md`)**: Every `.h`, `.hpp`, `.cpp`, and `.c` file under `include/`, `src/`, `plugins/`, and `tests/` must stay strictly under `950` lines (targeting `< 500` lines per cohesive module). Before adding code to a file approaching `950` lines, extract cohesive helpers into a dedicated translation unit or header.
* **Zero Compiler Warnings**: All targets (`gridlock`, `libgridlock_lua.so`, and every test suite) must build cleanly under `-Wall -Wextra -Wpedantic`.
* **Documentation Prose Rules**: Write clear, direct technical prose without em-dashes, en-dashes, or marketing filler in `CHANGELOG.md`. Update the corresponding `docs/` guide and per-directory `README.md` whenever adding, moving, or splitting files.

### 3.5 Pure-C99 Plugin ABI v2.2 (`include/gridlock/plugin_*.h`, Pre-1.0)
* Native plugin ABI headers (`include/gridlock/plugin_api.h` and its 10 sub-table headers: `plugin_core_api.h`, `plugin_buf_api.h`, `plugin_keymap_api.h`, `plugin_autocmd_api.h`, `plugin_dbg_api.h`, `plugin_ui_api.h`, `plugin_editor_extras_api.h`, `plugin_mcp_api.h`, `plugin_lang_api.h`, and `plugin_ide_api.h`) use strict **C99** with zero C++ standard library, Qt 6, or `liblua` dependencies. C++23 authors can optionally include the header-only wrapper `include/gridlock/plugin_cpp_helpers.hpp` layered strictly on top of `<gridlock/plugin_api.h>` (not a separate C++ ABI).
* Every callback uses `GRIDLOCK_CALL`, fixed-width integers (`int32_t`, `uint32_t`, `uint64_t`), and `struct_size` / `api_version` (`GRIDLOCK_PLUGIN_API_VERSION = 0x00020002u`, `MAJOR == 2`, `MINOR == 2`) handshake headers. Because GridLock is pre-1.0, newly added `v2.2` hooks (`lang` and `ide`) may still be refined before `1.0`.
* **Never reorder, remove, or change the signature of existing v2.0/v2.1 function pointers** in `gridlock_host_api_t`, `gridlock_plugin_descriptor_t`, or existing sub-tables (`core`, `buf`, `keymap`, `autocmd`, `dbg`, `ui`, `marks_regs`, `diag`, `mcp`, `lang`, `ide`). Lock struct layouts with `static_assert` in `tests/core/test_plugin_abi.cpp`.
* Extensions for external languages, deferred build systems, or domain-specific visualizers should target `gridlock_plugin_init` (ABI v2.2, `MAJOR == 2`, starter template in `plugins/examples/lang_pack_template/`) rather than adding heavy language runtimes or niche build tools to core `gridlock`.

---

## 4. Pull Request Workflow

1. **Branch off `master`** with a descriptive branch name (for example, `feat/...` or `fix/...`) and keep commits focused and atomic.
2. **Verify locally before opening a PR**: Run `bazel build //... && bazel test //... --test_env=QT_QPA_PLATFORM=offscreen --test_output=errors` (and CMake/Meson checks when modifying build files) plus `python3 -m unittest discover -s tests/scripts -v`, confirming zero warnings and zero test failures.
3. **Complete the PR template**: Fill out `.github/pull_request_template.md`, including root cause, sanitized GDB/MI trace or reproducer (for debugger/cluster changes), regression tests, and `.png` screenshots (`bash scripts/capture_ui.sh`) for UI changes.
4. **Bug reports**: Open an issue using `.github/ISSUE_TEMPLATE/bug_report.yml` with your GridLock version, cluster/OS environment, `gdb --version`, MPI launcher details, and an attached **Sanitized GDB/MI Trace**.

Thank you for helping improve GridLock.
