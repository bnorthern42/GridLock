# Project Scaffolding, Build Registry & Toolchain Discovery (`src/core/project/`)

Core non-GUI engine for detecting build systems, synthesizing trust-gated configure/build/test commands, parsing streaming compiler diagnostics, scaffolding HPC/MPI workspaces, and probing host toolchains.

## Contents

- [providers/](providers/README.md):
  - Declarative `IBuildSystemProvider` + `BuildSystemRegistry` composition root registering built-in providers (`Meson`, `Bazel`, `CMake`, `Autotools`, `Make`, `Cargo`, `Odin`, `Zig`, `Ninja`, `FPM`, `Spack`, `Xmake`, `GenericScript`, `SingleFileMPI`) plus ABI v2.2 plugin build providers.
- `BuildProfileManager.hpp`, `BuildProfileManager.cpp`:
  - `BuildProfile` (`Debug`, `Release`, `RelWithDebInfo`, `Sanitizers`, `FpTrap`), `FortranToolchain`, `BuildToolKind`, `BuildCommandSpec`, and `BuildProfileManager` delegating detection, build directory resolution, and trust-gated command synthesis through `BuildSystemRegistry`.
- `ProjectBuildFileResolver.hpp`, `ProjectBuildFileResolver.cpp`:
  - Dynamic `QFileDialog` build-file filter generation (`buildProjectFileNameFilter`) from `BuildSystemRegistry` (including C99 ABI v2.2 plugin `manifest_markers[]` and `.gridlock/workspace.toml`) and safe project-root resolution (`resolveProjectFromBuildFile`).
- `CompilerDiagnosticParser.cpp`:
  - Streaming line-by-line `CompilerDiagnosticParser` (declared in `BuildProfileManager.hpp`) parsing GCC, Clang, GNU `as`, GFortran multi-line blocks, Intel `ifx`/`ifort`, NVIDIA `nvfortran`, CMake, Rust, Odin, Zig, linker diagnostics, recursive `make[N]` directory stacks, and ABI v2.2 plugin diagnostic parsers (`PluginDiagnosticParserStore`).
- `MakeAutotoolsTypes.hpp`, `MakeAutotoolsDetector.hpp`, `MakeAutotoolsDetector.cpp`, `MakeAutotoolsRunner.hpp`, `MakeAutotoolsRunner.cpp`:
  - Inert static Makefile / GNU Autotools (`configure.ac`, `Makefile.am`, VPATH) target/option discovery and trust-gated `make -rRp -n` / `autoreconf` / `./configure` / `config.status` + `bear`/`compiledb` command synthesis.
- `ExternalToolchainTypes.hpp`, `ToolchainProjectDetector.hpp`, `ToolchainProjectDetector.cpp`, `ToolchainOutputParsers.cpp`, `ToolchainWorkspaceSettings.cpp`, `ToolchainBuildRunner.hpp`, `ToolchainRunnerCommon.hpp`, `ToolchainRunnerCommon.cpp`, `CargoBuildRunner.cpp`, `OdinBuildRunner.cpp`, `ZigBuildRunner.cpp`:
  - Cargo/Rust, Odin (`ols.json`, package, single-file), and Zig (`build.zig`, `build.zig.zon`) detection, output/JSON parsers (`rustup`, `cargo metadata`, Odin JSON), atomic `.gridlock/settings.toml` `[toolchain_build]` persistence, and per-language trust-gated build/test/debugger command runners.
- `ZigZonParser.hpp`, `ZigZonParser.cpp`:
  - Inert Zig Object Notation (`build.zig.zon`) tokenizer and parser requiring zero external subprocesses.
- `ProjectScaffolder.hpp`, `ProjectScaffolder.cpp`, `ProjectScaffolderCatalog.cpp`, `ProjectScaffolderRunEnvTemplates.hpp`, `ProjectScaffolderRunEnvTemplates.cpp`, `ProjectScaffolderTemplates.hpp`, `ProjectScaffolderTemplates.cpp`, `ProjectScaffolderToolchainTemplates.cpp`:
  - `ProjectTemplateId` (`MpiCpp`, `MpiC`, `MpiOpenMpCpp`, `MpiOpenMpC`, `MpiFortran`, `MpiOpenMpFortran`, `OpenMpCpp`, `OpenMpC`, `OpenMpFortran`, `PthreadsCpp`, `PthreadsC`, `Cpp23`, `CApp`, `FortranFpm`, `RustCargo`, `OdinApp`, `ZigApp`, `AsmX86_64`, `AsmArm64`, `Custom`, `ImportExisting`, `ExistingBinarySlurm`), selectable language standard support (`C++11..23`, `C99..23`, `Fortran 95..2018`), declarative template-to-build-system compatibility matrix (`CMake`, `Meson`, `Bazel`, `Ninja`, `Xmake`, `Fpm`, `Autotools`, `Make`, `SingleFile`, `Cargo`, `Odin`, `Zig`, `GenericScript`), `ProjectRunEnvironment` scaffolding (`LocalHost`, `Docker`, `Podman`, `LxdLxc`, `QemuVm` generating `Dockerfile`/`Containerfile`, `docker-compose.yml`/`compose.yaml`, `scripts/lxd-setup.sh`, `remote.toml`/`scripts/run-qemu.sh`, and persisted `[[launch_config]]` execution targets), optional `spack.yaml` environment overlay, host toolchain discovery, and atomic `.gridlock/` initialization.
- `CustomProjectTemplateLoader.hpp`, `CustomProjectTemplateLoader.cpp`:
  - Global TOML and optional sandboxed Lua custom project template loader and renderer (`CustomTemplateFormat`, `CustomProjectTemplate`).

## Architecture

Arrows below show build detection, command synthesis, and streaming diagnostic parsing flow.

```mermaid
flowchart LR
  BPM["BuildProfileManager"] --> BSR["BuildSystemRegistry (providers/)"]
  BSR --> Make["MakeAutotoolsDetector & Runner"]
  BSR --> Toolchain["ToolchainProjectDetector & Cargo/Odin/Zig Runners + ZigZonParser"]
  BSR --> Runner["IProcessRunner (src/core/process)"]
  BuildOut["Build Subprocess Output"] --> CDP["CompilerDiagnosticParser"]
  PlugDiag["PluginDiagnosticParserStore"] --> CDP
  Scaff["ProjectScaffolder & CustomProjectTemplateLoader"] --> Templates["ProjectScaffolderTemplates"]
```

## Invariants

- Keeps zero `QtWidgets` dependencies so project and build providers compile inside `gridlock_core` and headless core unit tests.
- Enforces `ConfigManager::isWorkspaceTrusted()` before executing workspace-configured build tools, custom tool paths, or Rust debugger overrides.
- Never overwrites pre-existing user source or build files in `ImportExisting` or `ExistingBinarySlurm` modes unless explicitly allowed.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_build_system_registry //:project_scaffolder_tests //:slurm_and_remote_target_tests //:launch_config_tests //:build_profiles_tests //:toolchain_builds_tests //:make_autotools_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_build_system_registry|project_scaffolder_tests|slurm_and_remote_target_tests|build_profiles_tests|launch_config_tests|toolchain_builds_tests|make_autotools_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_build_system_registry project_scaffolder_tests slurm_and_remote_target_tests build_profiles_tests launch_config_tests toolchain_builds_tests make_autotools_tests --print-errorlogs`
