# GridLock Developer, Packaging & Scaffolding Scripts (`scripts/`)

This directory contains developer automation, plugin scaffolding, packaging, UI screenshot capture, code coverage, and GitHub Wiki synchronization scripts for GridLock.

---

## Script Inventory

| Script | Runtime | Purpose |
| :--- | :---: | :--- |
| [`install.sh`](install.sh) | `bash` | Auto-detecting cross-distro (`dnf`, `apt-get`, `pacman`, `zypper`) and Spack installer (`--mode full\|lite`, `--prefix`, `--spack`, `--no-deps`, `--dry-run`). |
| [`update.sh`](update.sh) | `bash` | Safe incremental updater (`git pull --ff-only`, submodule sync, rebuild, optional `--test`, and install into `--prefix`). |
| [`spack_env.sh`](spack_env.sh) | `bash` | Sourceable and executable cluster Spack helper (`--discover`, `--check`, `--install-missing`, editable `SPACK_SPECS=( ... )` array). |
| [`init_plugin.lua`](init_plugin.lua) | Lua 5.1 / 5.3 / 5.4 / LuaJIT | Interactive and CLI-flag generator for out-of-tree C++23 (`plugin_cpp_helpers.hpp`), C99 (ABI v2.1), or Tier-2 Lua (`gl.*`) GridLock plugin repositories. |
| [`build_local.sh`](build_local.sh) | `bash` | Configures, compiles, and installs GridLock locally on a developer workstation. |
| [`uninstall_local.sh`](uninstall_local.sh) | `bash` | Removes files installed by `build_local.sh`. |
| [`build_appimage.sh`](build_appimage.sh) | `bash` | Stages a self-contained `AppDir` + `AppRun` wrapper (with Wayland/XCB Qt6 plugins and `LD_LIBRARY_PATH`) from Bazel (`--bazel --bin-dir bazel-bin`) or Meson builds and packages `GridLock-<ver>-<arch>.AppImage` and `GridLock-<ver>-Tutorials-<arch>.AppImage` via `appimagetool`. |
| [`build_deb.sh`](build_deb.sh) | `bash` | Stages and builds a Debian/Ubuntu `.deb` package from a Bazel (`--bazel`) or Meson build directory into `dist/`. |
| [`build_toolpak.sh`](build_toolpak.sh) | `bash` | Builds auxiliary HPC toolchain/tutorial bundles. |
| [`capture_ui.sh`](capture_ui.sh) | `bash` | Headless UI screenshot generator (`--docs`) driving `gridlock --snapshot`. |
| [`run_caliper.mjs`](run_caliper.mjs) | Node.js | Local-only Caliper profiling and `.cali` verification runner (auto-skips when `CI` or `GITHUB_ACTIONS` is set). |
| [`run_coverage.sh`](run_coverage.sh) | `bash` | Reconfigures with coverage instrumentation, runs Meson tests, and emits HTML line/branch reports. |
| [`stress_soak.sh`](stress_soak.sh) | `bash` | Manual user-initiated ASan/UBSan + TSan multi-rank randomized soak-test runner (`builddir-asan`, `builddir-tsan`, `lsan_qt.supp`, `tsan_qt.supp`). |
| [`sync_wiki.sh`](sync_wiki.sh) | `bash` | Mirrors `docs/*.md` into a GitHub Wiki checkout with rewritten wiki links and sidebar navigation. |
| [`prepare_mkdocs_from_wiki.py`](prepare_mkdocs_from_wiki.py) | Python 3 | Stages GitHub Wiki pages, plugin docs, and screenshots into a clean MkDocs `docs_dir`. |
| [`validate_docs.py`](validate_docs.py) | Python 3 | Zero-dependency validator for `docs/` (GFM table columns, case-exact internal links, screenshot paths, TOML blocks via `tomllib`, zero em-dashes). |
| [`e2e_cli_suite.mjs`](e2e_cli_suite.mjs) | Node.js | Manual local developer CLI and live `mpicxx`/`mpicc` tutorial verification runner (`lib/` holds helper modules). |

---

## Scaffolding Out-of-Tree Plugins (`init_plugin.lua`)

`scripts/init_plugin.lua` generates a self-contained GridLock **C99 ABI v2.1** (`0x00020001u`, `gridlock_plugin_init`) native plugin repository (`--lang c++23` using `include/gridlock/plugin_cpp_helpers.hpp`, or `--lang c99`) or a Tier-2 Lua (`gl.*`, `--lang lua`) plugin repository. Native templates include a `plugin.map` GNU/LLVM linker version script (exporting only `gridlock_plugin_init` so in-place **Hot-Reload Now** unmaps cleanly without `STB_GNU_UNIQUE` symbol pinning), build files (`meson.build` + `meson_options.txt`, `CMakeLists.txt`, or `Makefile`), `README.md`, `LICENSE`, and `.gitignore`.

```bash
# Interactive mode (prompts for 9 fields with sensible defaults in [brackets]):
lua scripts/init_plugin.lua

# Non-interactive scripted / CI mode:
lua scripts/init_plugin.lua --yes \
  --name "Domain Mesh Inspector" \
  --author "gridlock" \
  --lang c++23 \
  --build meson \
  --license MIT \
  --dir /tmp/domain-mesh-inspector

# Build and verify conformance headlessly:
meson setup /tmp/domain-mesh-inspector/build /tmp/domain-mesh-inspector -Dgridlock_include_dir="$PWD/include"
ninja -C /tmp/domain-mesh-inspector/build
./builddir/gridlock --verify-plugin /tmp/domain-mesh-inspector/build/libgridlock_domain_mesh_inspector.so
```

### Supported `init_plugin.lua` Flags

* `-y`, `--yes`: Accept defaults for any unspecified prompt without reading stdin.
* `--name <title>`: Human-readable plugin title (`plugin_name_utf8`).
* `--slug <kebab-slug>`: Repository/identifier slug (derived from `--name` when omitted).
* `--id <reverse.dns>`: Globally unique plugin ID (defaults to `io.github.<author>.<slug>`).
* `--version <semver>`: Initial semantic version string (defaults to `0.1.0`).
* `--description <text>` / `--desc <text>`: One-line summary (`description_utf8`).
* `--author <name>`: Author or organization (defaults to `git config user.name` or `$USER`).
* `--license <spdx>`: `MIT` (default), `Apache-2.0`, `BSD-3-Clause`, `GPL-3.0-or-later`, or `Unlicense`.
* `--lang <std>`: `c++23` (default), `c99`, or `lua`.
* `--build <sys>`: `meson` (default), `cmake`, or `make`.
* `--dir <path>`: Output directory (defaults to `./<slug>`).
* `-h`, `--help`: Print CLI help and exit.

> [!TIP]
> See [Plugin Authoring, UI Surfaces & Build Recipes](../docs/Plugin-Authoring-and-UI-Surfaces.md) and [C99 Plugin ABI & C++23 Wrapper Specification](../docs/Plugin-C99-ABI-Reference.md) for complete callback, struct layout, and UI integration details.

---

## Manual Sanitizer Stress-Soak Harness (`stress_soak.sh`)

`scripts/stress_soak.sh` configures isolated `builddir-asan` (`-Db_sanitize=address,undefined`) and `builddir-tsan` (`-Db_sanitize=thread`) Meson directories without touching `./builddir`, runs seeded Meson test fuzzing, and drives `gridlock_stress_soak` + `mpi_chaos_target` across randomized multi-rank GDB/MI, LLDB-DAP, `clangd` LSP, Slurm/process-scanner, and Qt6 UI lifecycles.

```bash
# Quick 20-second ASan/UBSan smoke run with deterministic seed:
bash scripts/stress_soak.sh --mode asan --duration 20 --ranks 8 --seed 42

# Full 5-minute dual ASan/UBSan + TSan soak across 64 ranks:
bash scripts/stress_soak.sh --mode all --duration 300 --ranks 64
```

Timestamped iteration logs, `VmHWM` peak RSS readings, and any sanitizer stack traces are written to `builddir-soak-logs/soak_<timestamp>_seed<seed>.log`.

---

## Packaging & Manual E2E Policy

> [!IMPORTANT]
> * **Workstation & Cluster Installers (`install.sh`, `update.sh`, `spack_env.sh`)**: Run `./scripts/spack_env.sh --discover` on shared HPC clusters to pin exact multi-version specs (`@version%compiler` or `/hash`) in `SPACK_SPECS=( ... )` before running `./scripts/install.sh --spack`.
> * **AppImage Packaging (`build_appimage.sh`)**: Stages a self-contained `AppDir` + `AppRun` wrapper (Qt6 Wayland/XCB plugins, libraries, `.desktop`, icon, metainfo) and packages with `appimagetool`. Release CI invokes `bash scripts/build_appimage.sh --bazel --bin-dir bazel-bin`.
> * **Manual E2E Runner (`e2e_cli_suite.mjs`)**: Strictly a manual local developer verification tool. Never register `scripts/e2e_cli_suite.mjs` in `meson.build` (`meson test`) and never add it to `.github/workflows/release.yml` or any automated CI workflow.
> * **Manual Stress-Soak Harness (`stress_soak.sh`, `tests/stress/`)**: Strictly user-initiated local developer tooling. `gridlock_stress_soak` and `mpi_chaos_target` are marked `build_by_default : false` and `install : false` in `meson.build` and must never be registered in `meson test`, bundled by `scripts/build_appimage.sh` or `scripts/build_toolpak.sh`, or added to `.github/workflows/release.yml` or `.github/workflows/ci.yml`.

## Verification

Verify repository build health across all supported build systems (and run packaging Python checks with `python3 -m unittest discover -s tests/scripts`):

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //... --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir --print-errorlogs`
