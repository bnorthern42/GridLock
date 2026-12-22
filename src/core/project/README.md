# Project Scaffolding & Toolchain Discovery (`src/core/project/`)

Core non-GUI engine for creating, importing, and validating HPC/MPI workspaces and probing host compilers, MPI launchers, build tools, debuggers, and Slurm utilities.

## Contents

- `BuildProfileManager.hpp`, `BuildProfileManager.cpp`, `CompilerDiagnosticParser.cpp`:
  - `BuildProfile` (`Debug`, `Release`, `RelWithDebInfo`, `Sanitizers`, `FpTrap`) and `BuildToolKind` (`Meson`, `CMake`, `Make`, `SingleFileMPI`).
  - Synthesizes configure, reconfigure, build, and clean commands with custom build directory support (`resolveBuildDirectory`, `configureCommand`, `reconfigureCommand`, `buildCommand`, `cleanCommand`).
  - `CompilerDiagnosticParser` (`CompilerDiagnosticParser.cpp`): streaming line-by-line parser for GCC, Clang, GFortran multi-line blocks, Intel `ifx`, NVIDIA `nvfortran`, CMake errors/warnings, and linker diagnostics.
- `ProjectScaffolder.hpp`, `ProjectScaffolder.cpp`, `ProjectScaffolderTemplates.hpp`, `ProjectScaffolderTemplates.cpp`:
  - `ProjectTemplateId` (`MpiCpp`, `MpiC`, `MpiOpenMpCpp`, `MpiFortran`, `ImportExisting`, `ExistingBinarySlurm`) and `BuildSystemKind` (`CMake`, `Meson`, `Make`, `SingleFile`).
  - `HostToolchainInfo` and `ProjectScaffolder::detectHostToolchain()`: discovers `mpicxx`, `mpicc`, `mpifort`, `mpirun`, `mpiexec`, `srun`, `cmake`, `meson`, `ninja`, `make`, `gdb`, `lldb-dap`, and `sbatch`.
  - `ProjectScaffolder::generatedFilePreview()` and `ProjectScaffolder::scaffoldProject()`: validates target paths, generates debug-ready (`-g -O0`) starter sources and build manifests (`CMakeLists.txt` with `CMAKE_EXPORT_COMPILE_COMMANDS ON`, `meson.build`, `Makefile`, `.gitignore`, `job.sbatch`), and initializes `.gridlock/settings.toml` and `.gridlock/workspace.toml` atomically via `ConfigManager`.

## Invariants

- Keeps zero `QtWidgets` dependencies so `ProjectScaffolder` compiles inside `gridlock_core_lib` and headless core unit tests.
- Never overwrites pre-existing user source or build files in `ImportExisting` or `ExistingBinarySlurm` modes, and rejects conflicting files in creation mode unless `allowNonEmptyDir` is explicitly enabled.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:project_scaffolder_tests //:slurm_and_remote_target_tests --test_output=errors` (`build_profiles_tests` and `launch_config_tests` are registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(project_scaffolder_tests|slurm_and_remote_target_tests|build_profiles_tests|launch_config_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir project_scaffolder_tests slurm_and_remote_target_tests build_profiles_tests launch_config_tests --print-errorlogs`
