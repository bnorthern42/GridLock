# Project Scaffolding, Build Registry & Toolchain Discovery (`src/core/project/`)

Core non-GUI engine for detecting build systems, synthesizing trust-gated configure/build/test commands, scaffolding HPC/MPI workspaces, and probing host compilers, MPI launchers, debuggers, and Slurm utilities.

## Contents

- `IBuildSystemProvider.hpp`, `BuildSystemRegistry.hpp`, `BuildSystemRegistry.cpp`, `providers/`:
  - Declarative provider registry unifying project detection, build directory lists, executable/artifact discovery, and structured command generation (`BuildCommandSpec`).
  - Built-in providers under `providers/`: `BazelBuildProvider`, `CMakeBuildProvider`, `MesonBuildProvider`, `MakeAutotoolsBuildProvider`, `CargoBuildProvider` (Rust), `OdinBuildProvider`, `ZigBuildProvider`, and `SingleFileMpiProvider`.
- `BuildProfileManager.hpp`, `BuildProfileManager.cpp`, `CompilerDiagnosticParser.cpp`:
  - `BuildProfile` (`Debug`, `Release`, `RelWithDebInfo`, `Sanitizers`, `FpTrap`) and `BuildToolKind` (`Meson`, `CMake`, `Bazel`, `Make`, `Autotools`, `Cargo`, `Odin`, `Zig`, `SingleFileMPI`).
  - Delegates detection and command synthesis through `BuildSystemRegistry` with custom build directory support (`resolveBuildDirectory`, `configureCommand`, `reconfigureCommand`, `buildCommand`, `cleanCommand`).
  - `CompilerDiagnosticParser` (`CompilerDiagnosticParser.cpp`): streaming line-by-line parser for GCC, Clang, GFortran multi-line blocks, Intel `ifx`, NVIDIA `nvfortran`, CMake, Rust, Odin, Zig, and linker diagnostics.
- `MakeAutotoolsDetector.{hpp,cpp}`, `MakeAutotoolsRunner.{hpp,cpp}`:
  - Inert static Makefile / Autotools (`configure.ac`, `Makefile.am`, VPATH) target/option discovery and trust-gated `autoreconf`/`configure`/`make` + `bear`/`compiledb` integration.
- `PolyglotBuildTypes.hpp`, `PolyglotBuildDetector.{hpp,cpp}`, `PolyglotBuildRunner.{hpp,cpp}`:
  - Cargo/Rust, Odin (`ols.json` / package / single-file), and Zig (`build.zig` / `build.zig.zon`) detection, trust-gated build/test command synthesis, and trust-gated Rust debugger path resolution (`resolveTrustedRustDebuggerPath`).
- `ProjectScaffolder.{hpp,cpp}`, `ProjectScaffolderTemplates.{hpp,cpp}`:
  - `ProjectTemplateId` (`MpiCpp`, `MpiC`, `MpiOpenMpCpp`, `MpiFortran`, `ImportExisting`, `ExistingBinarySlurm`) and host toolchain discovery (`mpicxx`, `mpicc`, `mpifort`, `mpirun`, `mpiexec`, `srun`, `cmake`, `meson`, `ninja`, `make`, `gdb`, `lldb-dap`, `sbatch`).
  - Generates debug-ready (`-g -O0`) starter sources and manifests (`CMakeLists.txt` with `CMAKE_EXPORT_COMPILE_COMMANDS ON`, `meson.build`, `Makefile`, `.gitignore`, `job.sbatch`) and initializes `.gridlock/settings.toml` and `.gridlock/workspace.toml` atomically via `ConfigManager`.

## Invariants

- Keeps zero `QtWidgets` dependencies so project/build providers compile inside `gridlock_core` and headless core unit tests.
- Enforces `ConfigManager::isWorkspaceTrusted()` before executing workspace-configured build tools, custom tool paths, or Rust debugger overrides.
- Never overwrites pre-existing user source or build files in `ImportExisting` or `ExistingBinarySlurm` modes, and rejects conflicting files in creation mode unless `allowNonEmptyDir` is explicitly enabled.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_build_system_registry //:project_scaffolder_tests //:slurm_and_remote_target_tests //:launch_config_tests //:build_profiles_tests //:polyglot_builds_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_build_system_registry|project_scaffolder_tests|slurm_and_remote_target_tests|build_profiles_tests|launch_config_tests|polyglot_builds_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_build_system_registry project_scaffolder_tests slurm_and_remote_target_tests build_profiles_tests launch_config_tests polyglot_builds_tests --print-errorlogs`
