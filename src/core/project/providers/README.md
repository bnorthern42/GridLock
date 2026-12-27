# Declarative Build-System Providers (`src/core/project/providers/`)

Polymorphic `IBuildSystemProvider` implementations and `BuildSystemRegistry` composition root replacing procedural build-tool switches across detection, ignored build directories, executable output paths, `compile_commands.json` search paths, and shell-free `BuildCommandSpec` generation.

## Contents

- `IBuildSystemProvider.hpp`, `ProjectFileSnapshot.cpp`:
  - Pure-virtual `IBuildSystemProvider` contract, `BuildContext`, `BuildDetectionMatch`, `ToolProbeResult`, and real-disk / virtual-tree `ProjectFileSnapshot` abstraction for fast deterministic testing.
- `BuildSystemRegistry.hpp`, `BuildSystemRegistry.cpp`:
  - Thread-safe singleton composition root registering all built-in providers and ABI v2.2 plugin build providers, performing nearest-manifest walk-up resolution (`detectBest`), and aggregating manifest markers, ignored build directories, output binary directories, and `compile_commands.json` directories.
- `NativeBuildProviders.hpp`, `NativeBuildProviderHelpers.hpp`:
  - Declarations and shared internal helpers for built-in native build providers.
- `MesonCMakeBuildProviders.cpp`:
  - `MesonBuildProvider` (`meson.build` with `project(` validation) and `CMakeBuildProvider` (`CMakeLists.txt` with `CMAKE_EXPORT_COMPILE_COMMANDS=ON`).
- `BazelBuildProvider.cpp`:
  - `BazelBuildProvider` (`MODULE.bazel`, `WORKSPACE*`, `BUILD.bazel`, `BUILD`) with high precedence so Bazel `rules_rust` workspaces are not hijacked by `Cargo.toml`.
- `MakeAutotoolsBuildProviders.cpp`:
  - `AutotoolsBuildProvider` (`configure.ac`, `configure.in`, `config.status`) and `MakeBuildProvider` (`Makefile`, `GNUmakefile`).
- `SingleFileMpiBuildProvider.cpp`:
  - Fallback `SingleFileMpiBuildProvider` for standalone C, C++, Fortran, and Assembly compilation (`mpicxx`/`mpicc`/`mpifort`/`g++`/`gcc`/`gfortran`).
- `ToolchainProviderHelpers.hpp`, `CargoBuildProvider.hpp`, `CargoBuildProvider.cpp`, `OdinBuildProvider.hpp`, `OdinBuildProvider.cpp`, `ZigBuildProvider.hpp`, `ZigBuildProvider.cpp`:
  - Per-language `CargoBuildProvider` (Rust), `OdinBuildProvider`, and `ZigBuildProvider` delegating manifest parsing and command synthesis to `ToolchainProjectDetector` and `ToolchainBuildRunner`.
- `EcosystemBuildProviders.hpp`, `EcosystemBuildProviders.cpp`:
  - Built-in providers for `XmakeBuildProvider`, `FpmBuildProvider` (Fortran Package Manager), `NinjaBuildProvider`, and `SpackBuildProvider`.
- `GenericScriptBuildProvider.hpp`, `GenericScriptBuildProvider.cpp`:
  - Opt-in, trust-gated, argv-only `[build.generic]` provider (`GenericBuildConfig`) configured explicitly in `.gridlock/workspace.toml`.

## Architecture

Arrows below show provider registration and nearest-manifest dispatch through `BuildSystemRegistry`.

```mermaid
flowchart TD
  Callers["BuildProfileManager / Explorer / Search / LSP Sync"] --> Reg["BuildSystemRegistry"]
  Reg --> Snap["ProjectFileSnapshot (Disk or Virtual)"]
  Reg --> Native["Meson / CMake / Bazel / Autotools / Make / SingleFileMPI"]
  Reg --> Poly["Cargo / Odin / Zig"]
  Reg --> Eco["Xmake / FPM / Ninja / Spack / GenericScript"]
  Reg --> Plug["ABI v2.2 Plugin Build Providers"]
```

## Verification

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_build_system_registry //:test_extra_core_build_providers //:build_trust_and_shell_safety_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_build_system_registry|test_extra_core_build_providers|build_trust_and_shell_safety_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_build_system_registry test_extra_core_build_providers build_trust_and_shell_safety_tests --print-errorlogs`
